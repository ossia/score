#include "Plot.hpp"

#include <score/model/Skin.hpp>

#include <ossia/math/safe_math.hpp>

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QPainter>

#include <Dataset/Reader.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Dataset
{
namespace
{
constexpr double lanePad = 2.;

QString number(float v)
{
  return QString::number(v, 'g', 4);
}
}

LanePlot::LanePlot() = default;
LanePlot::~LanePlot() = default;

void LanePlot::clear()
{
  m_lanes.clear();
  m_ns.clear();
  m_span = {};
  m_table.reset();
  m_stream.reset();
}

Rows LanePlot::rows() const noexcept
{
  if(m_stream)
    return m_stream->rows(nullptr, 0);
  if(m_table)
    return Rows{*m_table};
  return {};
}

void LanePlot::build(StreamPtr stream, RowRange range, std::span<const int> columns)
{
  clear();
  m_stream = std::move(stream);
  if(!m_stream || m_stream->schema.rows <= 0)
    return;
  const Rows rows = m_stream->rows(nullptr, 0);
  m_span = Playback::computeSpan(rows, range);
  if(m_span.empty())
    return;

  // Two points per bucket, its lowest and highest values, at its first row
  const auto& ov = m_stream->overview;
  const int64_t b = std::max<int64_t>(1, ov.bucketRows);
  const int64_t b0 = m_span.first / b;
  const int64_t b1 = std::min(m_span.last / b, ov.buckets() - 1);
  if(b1 < b0)
    return;
  m_ns.reserve(2 * (b1 - b0 + 1));
  for(int64_t k = b0; k <= b1; k++)
  {
    const double ns
        = double(Playback::rowTime(rows, m_span, std::max(k * b, m_span.first)));
    m_ns.push_back(ns);
    m_ns.push_back(ns);
  }

  m_lanes.resize(columns.size());
  for(std::size_t i = 0; i < columns.size(); i++)
    buildOverviewLane(m_lanes[i], columns[i], b0, b1);
}

void LanePlot::buildOverviewLane(Lane& lane, int column, int64_t b0, int64_t b1)
{
  const auto& info = m_stream->schema.columns[column];
  const auto& ov = m_stream->overview;
  const std::size_t n = m_ns.size();
  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  if(!info.unit.empty())
    lane.detail = QStringLiteral("(%1) ").arg(QString::fromStdString(info.unit));

  const int32_t s0 = column < std::ssize(ov.firstSeries) ? ov.firstSeries[column] : -1;
  if(info.storage == Storage::Generic || s0 < 0)
  {
    lane.storage = Storage::Generic;
    lane.present.assign(n + 1, 0);
    return;
  }

  const int count = info.storage == Storage::Numeric ? int(info.width) : 1;
  lane.series.resize(count);
  float lo = std::numeric_limits<float>::max();
  float hi = std::numeric_limits<float>::lowest();
  for(int k = 0; k < count; k++)
  {
    const auto& src = ov.series[s0 + k];
    auto& s = lane.series[k];
    s.pyramid.build(n, [&](std::size_t i) {
      const auto bucket = std::size_t(b0) + i / 2;
      return (i % 2 == 0) ? src.min[bucket] : src.max[bucket];
    });
    for(int64_t q = b0; q <= b1; q++)
    {
      if(ossia::safe_isfinite(src.min[q]))
        lo = std::min(lo, src.min[q]);
      if(ossia::safe_isfinite(src.max[q]))
        hi = std::max(hi, src.max[q]);
    }
    s.chains.clear();
    std::size_t i = 0;
    while(i < n)
    {
      while(i < n && !ossia::safe_isfinite(s.pyramid.value(i)))
        i++;
      const std::size_t begin = i;
      while(i < n && ossia::safe_isfinite(s.pyramid.value(i)))
        i++;
      if(i > begin)
        s.chains.emplace_back(uint32_t(begin), uint32_t(i));
    }
  }
  if(info.storage == Storage::Numeric)
  {
    lane.lo = info.min;
    lane.hi = info.max;
  }
  else
  {
    lane.lo = lo <= hi ? lo : 0.f;
    lane.hi = lo <= hi ? hi : 0.f;
    lane.detail += QCoreApplication::translate("Dataset::LayerView", "mean ");
  }
  describe(lane, info);
}

void LanePlot::describe(Lane& lane, const ColumnInfo& info) const
{
  if(info.storage != Storage::Generic)
  {
    lane.detail += QStringLiteral("%1 … %2").arg(number(lane.lo), number(lane.hi));
    if(!(lane.hi > lane.lo))
    {
      // A constant: a line across the middle
      lane.lo -= 1.f;
      lane.hi += 1.f;
    }
  }
}

void LanePlot::build(TablePtr table, RowRange range, std::span<const int> columns)
{
  clear();
  m_table = std::move(table);
  if(m_table && m_table->rows > 0)
    m_span = Playback::computeSpan(*m_table, range);

  if(m_table && !m_span.empty())
  {
    const int64_t n = m_span.last - m_span.first + 1;
    m_ns.resize(n);
    for(int64_t i = 0; i < n; i++)
      m_ns[i] = double(Playback::rowTime(*m_table, m_span, m_span.first + i));

    m_lanes.resize(columns.size());
    for(std::size_t i = 0; i < columns.size(); i++)
      buildLane(m_lanes[i], columns[i]);
  }
}

void LanePlot::buildLane(Lane& lane, int column)
{
  const Table& t = *m_table;
  const auto& info = t.columns[column];
  const int64_t first = m_span.first;
  const std::size_t n = m_ns.size();

  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  if(!info.unit.empty())
    lane.detail = QStringLiteral("(%1) ").arg(QString::fromStdString(info.unit));

  auto chainsOf = [n](Series& s) {
    s.chains.clear();
    std::size_t i = 0;
    while(i < n)
    {
      while(i < n && !ossia::safe_isfinite(s.pyramid.value(i)))
        i++;
      const std::size_t begin = i;
      while(i < n && ossia::safe_isfinite(s.pyramid.value(i)))
        i++;
      if(i > begin)
        s.chains.emplace_back(uint32_t(begin), uint32_t(i));
    }
  };

  switch(info.storage)
  {
    case Storage::Numeric: {
      lane.series.resize(info.width);
      for(uint32_t k = 0; k < info.width; k++)
      {
        auto& s = lane.series[k];
        const float* base
            = t.numericBlocks[info.offset].data() + first * info.width + k;
        s.pyramid.build(n, [&](std::size_t i) { return base[i * info.width]; });
        chainsOf(s);
      }
      lane.lo = info.min;
      lane.hi = info.max;
      break;
    }
    case Storage::Ragged: {
      // The mean of each row's list
      auto& s = lane.series.emplace_back();
      float lo = std::numeric_limits<float>::max();
      float hi = std::numeric_limits<float>::lowest();
      s.pyramid.build(n, [&](std::size_t i) {
        const auto l = t.list(column, first + int64_t(i));
        double sum = 0.;
        int count = 0;
        for(float v : l)
          if(ossia::safe_isfinite(v))
          {
            sum += v;
            count++;
          }
        if(count == 0)
          return missingNumber<float>();
        const float mean = float(sum / count);
        lo = std::min(lo, mean);
        hi = std::max(hi, mean);
        return mean;
      });
      chainsOf(s);
      lane.lo = lo <= hi ? lo : 0.f;
      lane.hi = lo <= hi ? hi : 0.f;
      lane.detail += QCoreApplication::translate("Dataset::LayerView", "mean ");
      break;
    }
    case Storage::Generic: {
      lane.present.resize(n + 1);
      lane.present[0] = 0;
      const auto& values = t.generic[info.offset];
      for(std::size_t i = 0; i < n; i++)
        lane.present[i + 1]
            = lane.present[i] + (values[first + int64_t(i)].valid() ? 1u : 0u);
      break;
    }
  }

  describe(lane, info);
}

void LanePlot::paint(
    QPainter& p, QRectF bounds, QRectF exposed, double pxPerNs, double periodPx,
    double playheadNs, int64_t playheadRepetition) const
{
  if(m_lanes.empty() || !(pxPerNs > 0.) || exposed.isEmpty())
    return;

  const auto& skin = score::Skin::instance();
  const double device = std::max(1e-6, std::abs(p.deviceTransform().m11()));
  const double laneH = bounds.height() / double(m_lanes.size());
  // Decided for the whole data and not for what is exposed, so that a
  // partial repaint draws as the full one does
  const double dataPx = std::max(1., double(m_span.dataNs) * pxPerNs * device);
  const bool columns = double(m_ns.size()) > 2. * dataPx;

  // The copies of the data in the exposed part: one, or one per loop
  int firstCopy = 0, lastCopy = 0;
  if(periodPx > 0.)
  {
    firstCopy = int(std::max(0., std::floor((exposed.left() - bounds.left()) / periodPx)));
    lastCopy = int(std::max(0., std::floor((exposed.right() - bounds.left()) / periodPx)));
    lastCopy = std::min(lastCopy, firstCopy + 100000);
  }

  for(std::size_t li = 0; li < m_lanes.size(); li++)
  {
    const auto& lane = m_lanes[li];
    const QRectF rect{bounds.left(), bounds.top() + li * laneH, bounds.width(), laneH};
    if(!rect.intersects(exposed))
      continue;

    for(int k = firstCopy; k <= lastCopy; k++)
    {
      const double offset = bounds.left() + k * periodPx;
      double left = exposed.left(), right = exposed.right();
      if(periodPx > 0.)
      {
        left = std::max(left, offset);
        right = std::min(right, offset + periodPx);
      }
      if(right <= left)
        continue;

      if(lane.storage == Storage::Generic)
      {
        drawTicks(p, lane, rect, pxPerNs, offset, left, right, device);
      }
      else
      {
        // The floats of a vecN column, each in its colour
        const QColor colors[]{
            skin.Base4.color(), skin.Tender3.color(), skin.Emphasis3.color(),
            skin.Smooth3.color()};
        for(std::size_t s = 0; s < lane.series.size(); s++)
        {
          QPen pen{colors[s % std::size(colors)], 0.};
          pen.setCosmetic(true);
          p.setPen(pen);
          drawSeries(
              p, lane.series[s], lane, rect, pxPerNs, offset, left, right, device,
              columns);
        }
      }
    }

    if(li > 0)
    {
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(skin.DarkGray.main.pen_cosmetic);
      p.drawLine(QPointF{exposed.left(), rect.top()}, QPointF{exposed.right(), rect.top()});
    }
    drawLabel(p, lane, rect);
  }

  if(playheadNs >= 0.)
  {
    const double k = periodPx > 0. ? double(std::max<int64_t>(0, playheadRepetition)) : 0.;
    const double x = bounds.left() + playheadNs * pxPerNs + k * periodPx;
    if(x >= exposed.left() && x <= exposed.right())
    {
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(skin.Light.main.pen_cosmetic);
      p.drawLine(QPointF{x, bounds.top()}, QPointF{x, bounds.bottom()});
    }
  }
}

void LanePlot::drawSeries(
    QPainter& p, const Series& s, const Lane& lane, QRectF rect, double pxPerNs,
    double offsetPx, double left, double right, double device, bool columns) const
{
  const double a = pxPerNs;
  const double top = rect.top() + lanePad;
  const double h = std::max(1., rect.height() - 2. * lanePad);
  const double lo = lane.lo, range = double(lane.hi) - double(lane.lo);
  const auto X = [&](double ns) { return a * ns + offsetPx; };
  const auto Y = [&](double v) { return top + (1. - (v - lo) / range) * h; };

  // The first run that ends in the exposed part
  auto it = std::partition_point(s.chains.begin(), s.chains.end(), [&](const auto& c) {
    return X(m_ns[c.second - 1]) < left - 1.;
  });

  p.setRenderHint(QPainter::Antialiasing, !columns);
  for(; it != s.chains.end(); ++it)
  {
    const auto [c0, c1] = *it;
    const double start = X(m_ns[c0]);
    if(start > right + 1.)
      break;
    const std::size_t n = c1 - c0;
    const auto cx = [&](std::size_t i) { return m_ns[c0 + i]; };
    const auto cy = [&](std::size_t i) { return double(s.pyramid.value(c0 + i)); };

    if(columns)
    {
      const auto cols = score::pixelColumns(
          std::max(left, start), std::min(right, X(m_ns[c1 - 1]) + 1.), device);
      if(cols.count <= 0)
        continue;
      score::envelopeColumns(
          n, cx, cy, s.pyramid, c0, (cols.first - offsetPx) / a, cols.width / a,
          cols.count, m_lines);
      for(auto& l : m_lines)
        l = {X(l.x1()), Y(l.y1()), X(l.x2()), Y(l.y2())};
      p.drawLines(m_lines.data(), int(m_lines.size()));
    }
    else
    {
      const auto cols = score::pixelColumns(left, right, device);
      if(cols.count <= 0)
        continue;
      score::envelope(
          n, cx, cy, s.pyramid, c0, (left - offsetPx) / a, (right - offsetPx) / a,
          cols.count, m_points);
      for(auto& pt : m_points)
        pt = {X(pt.x()), Y(pt.y())};
      if(m_points.size() == 1)
        p.drawPoint(m_points.front());
      else
        p.drawPolyline(m_points.data(), int(m_points.size()));
    }
  }
}

void LanePlot::drawTicks(
    QPainter& p, const Lane& lane, QRectF rect, double pxPerNs, double offsetPx,
    double left, double right, double device) const
{
  const auto& skin = score::Skin::instance();
  const double a = pxPerNs;
  const std::size_t n = m_ns.size();
  const auto x = [&](std::size_t i) { return m_ns[i]; };
  const auto cols = score::pixelColumns(left, right, device);
  if(cols.count <= 0)
    return;

  p.setRenderHint(QPainter::Antialiasing, false);
  p.setFont(skin.Medium7Pt);
  const QFontMetricsF fm{skin.Medium7Pt};
  const bool text = rect.height() >= 2. * fm.height();
  const double tickTop = rect.top() + rect.height() * 0.5;
  const double tickBottom = rect.bottom() - lanePad;

  m_lines.clear();
  double textRight = -1e300;
  std::size_t i = score::detail::seek(x, n, 0, (cols.first - offsetPx) / a);
  for(int c = 0; c < cols.count && i < n; c++)
  {
    const double colEnd = cols.first + (c + 1) * cols.width;
    const std::size_t j = score::detail::seek(x, n, i, (colEnd - offsetPx) / a);
    if(lane.present[j] > lane.present[i])
    {
      // The first row of the column whose cell is there
      const auto q = std::upper_bound(
          lane.present.begin() + i + 1, lane.present.begin() + j + 1, lane.present[i]);
      const std::size_t row = std::size_t(q - lane.present.begin()) - 1;
      const double px = a * m_ns[row] + offsetPx;
      m_lines.emplace_back(px, tickTop, px, tickBottom);

      if(text && px >= textRight + 4.)
      {
        QString s = QString::fromStdString(
            detail::cellText(*m_table, lane.column, m_span.first + int64_t(row)));
        if(s.size() > 32)
          s = s.left(31) + QChar(0x2026);
        const double w = fm.horizontalAdvance(s);
        p.setPen(skin.HalfLight.main.pen_cosmetic);
        p.drawText(QPointF{px + 2., tickTop - 2.}, s);
        textRight = px + 2. + w;
      }
    }
    i = j;
  }
  p.setPen(skin.Base4.main.pen_cosmetic);
  p.drawLines(m_lines.data(), int(m_lines.size()));
}

void LanePlot::drawLabel(QPainter& p, const Lane& lane, QRectF rect) const
{
  const auto& skin = score::Skin::instance();
  const QFontMetricsF fm{skin.Medium8Pt};
  if(rect.height() < fm.height())
    return;
  p.setFont(skin.Medium8Pt);
  const QPointF at{rect.left() + 4., rect.top() + fm.ascent() + 1.};
  p.setPen(skin.Light.main.pen_cosmetic);
  p.drawText(at, lane.name);
  if(!lane.detail.isEmpty())
  {
    p.setPen(skin.Gray.main.pen_cosmetic);
    p.drawText(at + QPointF{fm.horizontalAdvance(lane.name) + 6., 0.}, lane.detail);
  }
}
}
