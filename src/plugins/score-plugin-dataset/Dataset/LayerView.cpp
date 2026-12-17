#include "LayerView.hpp"

#include <score/model/Skin.hpp>

#include <ossia/math/safe_math.hpp>

#include <QFontMetricsF>
#include <QPainter>

#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>

#include <wobjectimpl.h>

#include <algorithm>
#include <cmath>
W_OBJECT_IMPL(Dataset::LayerView)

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

LayerView::LayerView(
    const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent)
    : Process::LayerView{parent}
    , m_model{m}
{
  setFlag(ItemClipsToShape, true);
  rebuild();
}

LayerView::~LayerView() = default;

void LayerView::rebuild()
{
  m_lanes.clear();
  m_ns.clear();
  m_span = {};
  m_table = m_model.table();
  if(m_table && m_table->rows > 0)
    m_span = Playback::computeSpan(*m_table, m_model.range());

  if(m_table && !m_span.empty())
  {
    const int64_t n = m_span.last - m_span.first + 1;
    m_ns.resize(n);
    for(int64_t i = 0; i < n; i++)
      m_ns[i] = double(Playback::rowTime(*m_table, m_span, m_span.first + i));

    const auto cols = m_model.outputColumns();
    m_lanes.resize(cols.size());
    for(std::size_t i = 0; i < cols.size(); i++)
      buildLane(m_lanes[i], cols[i]);
  }
  update();
}

void LayerView::buildLane(Lane& lane, int column)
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
        const float* base = t.block.data() + first * t.stride + info.offset + k;
        s.pyramid.build(n, [&](std::size_t i) { return base[i * t.stride]; });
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
        const float mean = count > 0 ? float(sum / count)
                                     : std::numeric_limits<float>::quiet_NaN();
        if(count > 0)
        {
          lo = std::min(lo, mean);
          hi = std::max(hi, mean);
        }
        return mean;
      });
      chainsOf(s);
      lane.lo = lo <= hi ? lo : 0.f;
      lane.hi = lo <= hi ? hi : 0.f;
      lane.detail += tr("mean ");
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

void LayerView::setScale(double pxPerNs, double periodPx)
{
  if(pxPerNs == m_pxPerNs && periodPx == m_periodPx)
    return;
  m_pxPerNs = pxPerNs;
  m_periodPx = periodPx;
  update();
}

void LayerView::setPlayhead(double ns)
{
  if(ns == m_playheadNs)
    return;
  m_playheadNs = ns;
  update();
}

void LayerView::setMessage(const QString& msg)
{
  if(msg == m_message)
    return;
  m_message = msg;
  update();
}

void LayerView::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const auto& skin = score::Skin::instance();
  const QRectF bounds = boundingRect();
  const QRectF exposed
      = p.hasClipping() ? p.clipBoundingRect().intersected(bounds) : bounds;
  if(exposed.isEmpty())
    return;

  if(!m_lanes.empty() && m_pxPerNs > 0.)
  {
    const double device = std::max(1e-6, std::abs(p.deviceTransform().m11()));
    const double laneH = bounds.height() / double(m_lanes.size());
    // Decided for the whole data and not for what is exposed, so that a
    // partial repaint draws as the full one does
    const double dataPx = std::max(1., double(m_span.dataNs) * m_pxPerNs * device);
    const bool columns = double(m_ns.size()) > 2. * dataPx;

    // The copies of the data in the exposed part: one, or one per loop
    int firstCopy = 0, lastCopy = 0;
    if(m_periodPx > 0.)
    {
      firstCopy = int(std::max(0., std::floor(exposed.left() / m_periodPx)));
      lastCopy = int(std::max(0., std::floor(exposed.right() / m_periodPx)));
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
        const double offset = k * m_periodPx;
        double left = exposed.left(), right = exposed.right();
        if(m_periodPx > 0.)
        {
          left = std::max(left, offset);
          right = std::min(right, offset + m_periodPx);
        }
        if(right <= left)
          continue;

        if(lane.storage == Storage::Generic)
        {
          drawTicks(p, lane, rect, offset, left, right, device);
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
            drawSeries(p, lane.series[s], lane, rect, offset, left, right, device, columns);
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

    if(m_playheadNs >= 0.)
    {
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(skin.Light.main.pen_cosmetic);
      for(int k = firstCopy; k <= lastCopy; k++)
      {
        const double x = m_playheadNs * m_pxPerNs + k * m_periodPx;
        if(x >= exposed.left() && x <= exposed.right())
          p.drawLine(QPointF{x, bounds.top()}, QPointF{x, bounds.bottom()});
      }
    }
  }

  if(!m_message.isEmpty())
  {
    p.setFont(skin.Medium10Pt);
    p.setPen(
        m_model.status() == ProcessModel::Status::Error ? skin.Warn1.main.pen_cosmetic
                                                        : skin.Gray.main.pen_cosmetic);
    p.drawText(
        bounds.adjusted(4., 4., -4., -4.), Qt::AlignCenter | Qt::TextWordWrap, m_message);
  }
}

void LayerView::drawSeries(
    QPainter& p, const Series& s, const Lane& lane, QRectF rect, double offsetPx,
    double left, double right, double device, bool columns) const
{
  const double a = m_pxPerNs;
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
      const auto cols
          = score::pixelColumns(std::max(left, start), std::min(right, X(m_ns[c1 - 1]) + 1.), device);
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

void LayerView::drawTicks(
    QPainter& p, const Lane& lane, QRectF rect, double offsetPx, double left, double right,
    double device) const
{
  const auto& skin = score::Skin::instance();
  const double a = m_pxPerNs;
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

void LayerView::drawLabel(QPainter& p, const Lane& lane, QRectF rect) const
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
