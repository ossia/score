#include "DataView.hpp"

#include <Dataset/Model.hpp>
#include <Dataset/Groups.hpp>
#include <Dataset/Units.hpp>

#include <Process/Monitoring/Paint.hpp>

#include <score/model/Skin.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value.hpp>

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Dataset
{
namespace M = Process::Monitoring;
namespace
{
constexpr double lanePad = 2.;
constexpr double pillHeight = 12.;

QString viewTr(const char* s)
{
  return QCoreApplication::translate("Dataset::DataView", s);
}

QString viewNumber(double v)
{
  if(!ossia::safe_isfinite(v))
    return viewTr("missing");
  return QString::number(v, 'g', 4);
}

//! The value with as many digits as fit in `width`, from `most` down to 2;
//! empty when none fits.
QString fitted(
    double v, const QString& prefix, const QFontMetricsF& fm, double width, int most = 4)
{
  for(int digits = most; digits >= 2; digits--)
  {
    QString s = prefix + QString::number(v, 'g', digits);
    if(digits < most && s.contains(QLatin1Char('e')))
      break;
    if(fm.horizontalAdvance(s) <= width)
      return s;
  }
  return {};
}

QString seconds(double s)
{
  return QString::number(s, 'g', std::abs(s) >= 100. ? 5 : 3);
}

const char* const componentNames[]{"x", "y", "z", "w"};
QString componentName(int k)
{
  return k < 4 ? QString::fromLatin1(componentNames[k]) : QString::number(k);
}

//! Dark text on light colours, light text on dark ones
QColor textOn(QColor bg)
{
  const double l = 0.2126 * bg.redF() + 0.7152 * bg.greenF() + 0.0722 * bg.blueF();
  return l > 0.5 ? QColor(18, 18, 20) : QColor(235, 235, 238);
}

//! A value past the categories of its lane: a colour from its text
QColor hashedCategoryColor(const QString& s)
{
  return DataView::categoryColor(int(qHash(s) % 8u));
}

//! `c` over the background, opaque
QColor over(QColor c, double alpha)
{
  const QColor bg = M::background();
  return QColor::fromRgbF(
      float(bg.redF() + (c.redF() - bg.redF()) * alpha),
      float(bg.greenF() + (c.greenF() - bg.greenF()) * alpha),
      float(bg.blueF() + (c.blueF() - bg.blueF()) * alpha));
}

void appendRun(std::vector<std::pair<uint32_t, uint32_t>>& chains, std::size_t n, auto&& finite)
{
  chains.clear();
  std::size_t i = 0;
  while(i < n)
  {
    while(i < n && !finite(i))
      i++;
    const std::size_t begin = i;
    while(i < n && finite(i))
      i++;
    if(i > begin)
      chains.emplace_back(uint32_t(begin), uint32_t(i));
  }
}
}

QString shortText(const ossia::value& v)
{
  QString s;
  if(auto str = v.target<std::string>())
    s = QString::fromStdString(*str);
  else if(v.valid())
    s = QString::fromStdString(ossia::value_to_pretty_string(v));
  if(s.size() > 32)
    s = s.left(31) + QChar(0x2026);
  return s;
}

QColor DataView::categoryColor(int index) noexcept
{
  // Each new hue halves the largest gap left between the ones before: two
  // values are opposite, four a quarter turn apart, eight 45°.
  static constexpr double hues[8]{0., 180., 90., 270., 45., 225., 135., 315.};
  constexpr double base = 200.;
  const int k = index < 0 ? 0 : index;
  const double h = std::fmod(base + hues[k % 8], 360.) / 360.;
  const double v = (k / 8) % 2 ? 0.48 : 0.66;
  return QColor::fromHsvF(float(h), 0.58f, float(v));
}

int DataView::category(std::size_t lane, const ossia::value& v) const noexcept
{
  if(lane >= m_lanes.size())
    return -1;
  const auto& cats = m_lanes[lane].categories;
  for(std::size_t i = 0; i < cats.size(); i++)
    if(cats[i] == v)
      return int(i);
  return -1;
}

QRectF DataView::rowTextRect(const RowColumn& col, double y) noexcept
{
  return QRectF{col.rect.left() + 4., y, std::max(0., col.rect.width() - 8.), rowHeight};
}

Qt::Alignment DataView::rowAlignment(std::size_t lane) const noexcept
{
  const bool text = lane < m_lanes.size() && m_lanes[lane].storage == Storage::Generic;
  return (text ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter;
}

DataView::DataView() = default;
DataView::~DataView() = default;

void DataView::clear()
{
  m_table.reset();
  m_stream.reset();
  m_span = {};
  m_ns.clear();
  m_lanes.clear();
  m_bucketRows = 0;
  m_firstBucket = 0;
}

Rows DataView::rows() const noexcept
{
  if(m_stream)
    return m_stream->rows(nullptr, 0);
  if(m_table)
    return Rows{*m_table};
  return {};
}

int DataView::components(std::size_t lane) const noexcept
{
  return m_lanes[lane].width;
}

std::size_t DataView::runCount(std::size_t lane) const noexcept
{
  return m_lanes[lane].runs.size();
}

int64_t DataView::missingCount(std::size_t lane) const noexcept
{
  return m_lanes[lane].missingCount;
}

QColor DataView::color(std::size_t lane, int component) const noexcept
{
  const QColor c = M::channelColor(int(lane));
  switch(component)
  {
    case 0:
      return c;
    case 1:
      return c.lighter(140);
    case 2:
      return c.darker(150);
    default:
      return c.lighter(180);
  }
}

int DataView::heightUnits() const noexcept
{
  int u = 0;
  for(const auto& l : m_lanes)
    u += l.width;
  return u;
}

double DataView::rowNs(int64_t r) const noexcept
{
  const int64_t n = m_span.last - m_span.first + 1;
  if(r >= n)
    return double(m_span.dataNs);
  return double(Playback::rowTime(rows(), m_span, m_span.first + r));
}

void DataView::build(const Source& src)
{
  clear();
  m_table = src.table;
  m_stream = src.stream;
  if(m_stream)
    m_table.reset();
  const Rows r = rows();
  if(!r.columns || r.rows <= 0)
    return;
  m_span = Playback::computeSpan(r, src.range);
  if(m_span.empty())
    return;

  if(m_stream)
  {
    // Two points per bucket, its lowest and highest values, at its first row
    const auto& ov = m_stream->overview;
    m_bucketRows = std::max<int64_t>(1, ov.bucketRows);
    const int64_t b0 = m_span.first / m_bucketRows;
    const int64_t b1 = std::min(m_span.last / m_bucketRows, ov.buckets() - 1);
    m_firstBucket = b0;
    if(b1 >= b0)
    {
      m_ns.reserve(2 * (b1 - b0 + 1));
      for(int64_t k = b0; k <= b1; k++)
      {
        const double ns = double(
            Playback::rowTime(r, m_span, std::max(k * m_bucketRows, m_span.first)));
        m_ns.push_back(ns);
        m_ns.push_back(ns);
      }
    }
    buildLanes(src, b0, b1);
    return;
  }

  const int64_t n = m_span.last - m_span.first + 1;
  m_ns.resize(n);
  for(int64_t i = 0; i < n; i++)
    m_ns[i] = double(Playback::rowTime(r, m_span, m_span.first + i));
  buildLanes(src, 0, -1);
}

void DataView::buildLanes(const Source& src, int64_t b0, int64_t b1)
{
  // A group is a lane where its first column played is
  std::vector<const Source::Group*> placed;
  placed.reserve(src.groups.size());
  m_lanes.reserve(src.columns.size());
  for(int c : src.columns)
  {
    const Source::Group* g = nullptr;
    for(const auto& gr : src.groups)
      if(std::find(gr.columns.begin(), gr.columns.end(), c) != gr.columns.end())
      {
        g = &gr;
        break;
      }
    if(g && g->columns.size() >= 2 && g->columns.size() <= 4)
    {
      if(std::find(placed.begin(), placed.end(), g) != placed.end())
        continue;
      placed.push_back(g);
      buildGroupLane(m_lanes.emplace_back(), *g, b0, b1);
    }
    else if(m_stream)
      buildOverviewLane(m_lanes.emplace_back(), c, b0, b1);
    else
      buildTableLane(m_lanes.emplace_back(), c);
  }
}

void DataView::buildGroupLane(Lane& lane, const Source::Group& g, int64_t b0, int64_t b1)
{
  const int n = int(g.columns.size());
  for(int k = 0; k < n; k++)
  {
    Lane part;
    if(m_stream)
      buildOverviewLane(part, g.columns[k], b0, b1);
    else
      buildTableLane(part, g.columns[k]);
    if(k == 0)
    {
      lane = std::move(part);
      lane.series.resize(std::min<std::size_t>(lane.series.size(), 1));
    }
    else if(!part.series.empty())
    {
      lane.series.push_back(std::move(part.series[0]));
    }
    lane.unknown = lane.unknown || part.unknown;
  }
  if(std::ssize(lane.series) != n)
  {
    lane.unknown = true;
    lane.series.clear();
  }
  lane.width = int(lane.series.size());
  lane.members = g.columns;
  lane.name = g.name;
  lane.unit = g.unit;

  // A sub-lane is named after its column, less the group's name: "x" for
  // "pos_x" in "pos"
  const auto& cols = m_stream ? m_stream->schema.columns : m_table->columns;
  lane.parts.reserve(n);
  for(int c : g.columns)
  {
    QString name = QString::fromStdString(cols[c].name);
    if(name.size() > g.name.size() && name.startsWith(g.name, Qt::CaseInsensitive))
    {
      QString rest = name.mid(g.name.size());
      while(!rest.isEmpty()
            && (rest[0] == '_' || rest[0] == '.' || rest[0] == '-' || rest[0] == ' '))
        rest.remove(0, 1);
      if(!rest.isEmpty())
        name = rest;
    }
    lane.parts.push_back(name);
  }

  // A row is missing where one of the columns is: the vector is not whole
  if(!m_stream)
  {
    const Rows rows{*m_table};
    const std::size_t count = m_ns.size();
    const auto absent = [&](std::size_t i) {
      for(int c : g.columns)
        if(Playback::missing(rows, c, m_span.first + int64_t(i)))
          return true;
      return false;
    };
    lane.missing.clear();
    lane.missingCount = 0;
    uint32_t i = 0;
    while(i < count)
    {
      while(i < count && !absent(i))
        i++;
      const uint32_t begin = i;
      while(i < count && absent(i))
        i++;
      if(i > begin)
      {
        lane.missing.push_back({begin, i});
        lane.missingCount += i - begin;
      }
    }
  }
}

QString DataView::partName(const Lane& l, int k)
{
  if(k >= 0 && k < std::ssize(l.parts))
    return l.parts[k];
  return componentName(k);
}

void DataView::buildTableLane(Lane& lane, int column)
{
  const Table& t = *m_table;
  const auto& info = t.columns[column];
  const int64_t first = m_span.first;
  const std::size_t n = m_ns.size();
  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  lane.unit = QString::fromStdString(info.unit);

  // The runs of missing cells, as playback sees them
  {
    const Rows rows{t};
    uint32_t i = 0;
    while(i < n)
    {
      while(i < n && !Playback::missing(rows, column, first + i))
        i++;
      const uint32_t begin = i;
      while(i < n && Playback::missing(rows, column, first + i))
        i++;
      if(i > begin)
      {
        lane.missing.push_back({begin, i});
        lane.missingCount += i - begin;
      }
    }
  }

  switch(info.storage)
  {
    case Storage::Numeric: {
      lane.width = int(info.width);
      lane.series.resize(info.width);
      for(uint32_t k = 0; k < info.width; k++)
      {
        auto& s = lane.series[k];
        const float* base = t.numericBlocks[info.offset].data() + first * info.width + k;
        float lo = std::numeric_limits<float>::max();
        float hi = std::numeric_limits<float>::lowest();
        s.pyramid.build(n, [&](std::size_t i) {
          const float v = base[i * info.width];
          if(ossia::safe_isfinite(v))
          {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
          }
          return v;
        });
        appendRun(s.chains, n, [&](std::size_t i) {
          return ossia::safe_isfinite(s.pyramid.value(i));
        });
        s.lo = lo <= hi ? lo : 0.f;
        s.hi = lo <= hi ? hi : 0.f;
      }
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
      appendRun(s.chains, n, [&](std::size_t i) {
        return ossia::safe_isfinite(s.pyramid.value(i));
      });
      s.lo = lo <= hi ? lo : 0.f;
      s.hi = lo <= hi ? hi : 0.f;
      break;
    }
    case Storage::Generic: {
      // Runs of equal values; a missing cell ends one
      const auto& values = t.generic[info.offset];
      uint32_t i = 0;
      while(i < n)
      {
        const ossia::value& v = values[first + i];
        if(!v.valid())
        {
          i++;
          continue;
        }
        const uint32_t begin = i++;
        while(i < n && values[first + i] == v)
          i++;
        int cat = -1;
        for(std::size_t k = 0; k < lane.categories.size(); k++)
          if(lane.categories[k] == v)
          {
            cat = int(k);
            break;
          }
        if(cat < 0 && std::ssize(lane.categories) < maxCategories)
        {
          cat = int(lane.categories.size());
          lane.categories.push_back(v);
        }
        lane.runs.push_back({begin, i, cat});
      }
      break;
    }
  }
}

void DataView::buildOverviewLane(Lane& lane, int column, int64_t b0, int64_t b1)
{
  const auto& info = m_stream->schema.columns[column];
  const auto& ov = m_stream->overview;
  const std::size_t n = m_ns.size();
  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  lane.unit = QString::fromStdString(info.unit);
  lane.missingCount = info.nonFinite;

  const int32_t s0 = column < std::ssize(ov.firstSeries) ? ov.firstSeries[column] : -1;
  if(info.storage == Storage::Generic || s0 < 0 || n == 0)
  {
    lane.unknown = true;
    return;
  }

  const int count = info.storage == Storage::Numeric ? int(info.width) : 1;
  lane.width = info.storage == Storage::Numeric ? count : 1;
  lane.series.resize(count);
  for(int k = 0; k < count; k++)
  {
    const auto& src = ov.series[s0 + k];
    auto& s = lane.series[k];
    s.pyramid.build(n, [&](std::size_t i) {
      const auto bucket = std::size_t(b0) + i / 2;
      return (i % 2 == 0) ? src.min[bucket] : src.max[bucket];
    });
    float lo = std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::lowest();
    for(int64_t q = b0; q <= b1; q++)
    {
      if(ossia::safe_isfinite(src.min[q]))
        lo = std::min(lo, src.min[q]);
      if(ossia::safe_isfinite(src.max[q]))
        hi = std::max(hi, src.max[q]);
    }
    s.lo = lo <= hi ? lo : 0.f;
    s.hi = lo <= hi ? hi : 0.f;
    appendRun(s.chains, n, [&](std::size_t i) {
      return ossia::safe_isfinite(s.pyramid.value(i));
    });
  }

  // Buckets without a finite value: missing, as far as the overview tells
  const auto& first = ov.series[s0];
  int64_t q = b0;
  while(q <= b1)
  {
    while(q <= b1 && ossia::safe_isfinite(first.min[q]))
      q++;
    const int64_t begin = q;
    while(q <= b1 && !ossia::safe_isfinite(first.min[q]))
      q++;
    if(q > begin)
    {
      const auto r0 = std::max<int64_t>(0, begin * m_bucketRows - m_span.first);
      const auto r1 = std::min<int64_t>(
          m_span.last - m_span.first + 1, q * m_bucketRows - m_span.first);
      if(r1 > r0)
        lane.missing.push_back({uint32_t(r0), uint32_t(r1)});
    }
  }
}

DataView::Layout DataView::layout(QRectF b, const Options& o) const
{
  Layout l;
  l.header = QRectF{b.left(), b.top(), b.width(), headerHeight};
  const double footer
      = o.extraOutlets > 0 ? o.extraOutlets * extraOutletHeight + 4. : 0.;
  l.body = QRectF{
      b.left(), b.top() + headerHeight, std::max(0., b.width() - o.rightMargin),
      std::max(0., b.height() - headerHeight - footer - o.bottomMargin)};
  if(footer > 0.)
    l.footer = QRectF{b.left(), l.body.bottom(), b.width(), footer};
  {
    double vl = b.left(), vr = l.body.right();
    if(!o.visible.isEmpty())
    {
      vl = std::clamp(o.visible.left(), b.left(), l.body.right());
      vr = std::clamp(o.visible.right(), vl, l.body.right());
    }
    l.visible = QRectF{vl, b.top(), vr - vl, b.height()};
  }

  // Each lane takes its share of the height, at least its minimum in Curves
  double minimum = 0.;
  std::vector<double> weights;
  weights.reserve(m_lanes.size());
  for(const auto& lane : m_lanes)
  {
    const double w = std::max(minLaneHeight, lane.width * minSubLaneHeight);
    weights.push_back(w);
    minimum += w;
  }

  l.shown = o.mode;
  if(o.mode == ViewMode::Curves && minimum > l.body.height() + 0.5)
  {
    l.shown = ViewMode::Strip;
    l.collapsed = true;
  }

  // Strip: one row per float; Curves: by the minimum heights
  double total = 0.;
  if(l.shown == ViewMode::Curves)
    total = minimum;
  else
    for(const auto& lane : m_lanes)
      total += lane.width;

  l.lanes.reserve(m_lanes.size());
  double y = l.body.top();
  for(std::size_t i = 0; i < m_lanes.size(); i++)
  {
    const double share = l.shown == ViewMode::Curves ? weights[i] : m_lanes[i].width;
    const double h = total > 0. ? l.body.height() * share / total : 0.;
    LaneBox box;
    box.rect = QRectF{l.body.left(), y, l.body.width(), h};
    const int w = m_lanes[i].width;
    box.sub.reserve(w);
    for(int k = 0; k < w; k++)
      box.sub.emplace_back(l.body.left(), y + k * h / w, l.body.width(), h / w);
    l.lanes.push_back(std::move(box));
    y += h;
  }

  if(l.shown == ViewMode::Rows)
  {
    const QFontMetricsF fm{M::smallFont()};
    const double indexW
        = fm.horizontalAdvance(QString::number(std::max<int64_t>(m_span.last, 0))) + 10.;
    // In the visible part: the table stays in view while the timeline scrolls
    const int n = heightUnits();
    const double avail = std::max(0., l.visible.width() - indexW);
    const double colW = n > 0 ? std::clamp(avail / n, 36., 120.) : 0.;
    double x = l.visible.left() + indexW;
    for(std::size_t i = 0; i < m_lanes.size(); i++)
      for(int k = 0; k < m_lanes[i].width; k++)
      {
        l.columns.push_back(
            {int(i), k, QRectF{x, l.body.top(), colW, l.body.height()}});
        x += colW;
      }
    l.nowY = l.body.top() + rowHeight + (l.body.height() - rowHeight) / 3.;
  }
  return l;
}

double DataView::dataTimeAt(double x, const TimeMap& map) const noexcept
{
  if(!(map.pxPerNs > 0.) || x < 0.)
    return -1.;
  if(map.periodPx > 0.)
    x -= std::floor(x / map.periodPx) * map.periodPx;
  return x / map.pxPerNs;
}

QString DataView::status(const Options& o, bool collapsed) const
{
  QStringList parts;
  if(!o.name.isEmpty())
    parts << o.name;
  const Rows r = rows();
  if(hasRows())
  {
    const int64_t n = m_span.last - m_span.first + 1;
    parts << viewTr("%1 rows").arg(n);
    double t0{}, t1{};
    if(!r.time.empty())
    {
      t0 = double(r.time[m_span.first]) * 1e-9;
      t1 = double(r.time[m_span.last]) * 1e-9;
    }
    else
    {
      t0 = double(m_span.first) * m_span.nsPerRow * 1e-9;
      t1 = t0 + double(m_span.dataNs) * 1e-9;
    }
    parts << QStringLiteral("%1–%2 s").arg(seconds(t0), seconds(t1));
  }
  if(m_stream)
  {
    QString s = viewTr("streaming");
    if(o.misses > 0)
      s += QStringLiteral(" · ") + viewTr("%1 missed").arg(o.misses);
    parts << s;
  }
  if(collapsed)
    parts << viewTr("%1 columns, showing as strips").arg(m_lanes.size());
  return parts.join(QStringLiteral(" · "));
}

double DataView::paintPill(
    QPainter& p, QPointF at, const QString& text, QColor color, QColor background,
    double maxWidth) const
{
  const QFontMetricsF fm{M::smallFont()};
  QString shown = text;
  if(maxWidth > 0. && fm.horizontalAdvance(text) + 8. > maxWidth)
    shown = fm.elidedText(text, Qt::ElideRight, std::max(0., maxWidth - 8.));
  if(shown.isEmpty())
    return 0.;
  const QRectF r{at, QSizeF{fm.horizontalAdvance(shown) + 8., pillHeight}};
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(background);
  p.drawRoundedRect(r, 3., 3.);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.setFont(M::smallFont());
  p.setPen(color);
  p.drawText(r, Qt::AlignCenter, shown);
  return r.width();
}

void DataView::paintHeader(QPainter& p, const Layout& l, const Options& o) const
{
  const double x0 = l.visible.left() + o.chipWidth + 6.;
  const QRectF text{x0, l.header.top(), l.visible.right() - 4. - x0, l.header.height()};
  if(text.width() < 8.)
    return;
  p.setFont(M::smallFont());
  p.setPen(M::textColor());
  const QFontMetricsF fm{M::smallFont()};
  const QString s = fm.elidedText(status(o, l.collapsed), Qt::ElideRight, text.width());
  p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, s);
}

void DataView::paint(
    QPainter& p, QRectF bounds, QRectF exposed, const Options& o, const TimeMap& map,
    const Emit& em, std::span<const double> grid, const Playhead& ph) const
{
  exposed = exposed.intersected(bounds);
  if(exposed.isEmpty())
    return;
  const Layout l = layout(bounds, o);
  p.save();

  if(l.header.intersects(exposed))
    paintHeader(p, l, o);

  if(hasRows() && !m_lanes.empty())
  {
    p.setClipRect(l.body.intersected(exposed), Qt::IntersectClip);
    switch(l.shown)
    {
      case ViewMode::Curves:
        paintCurves(p, l, bounds, exposed, map);
        break;
      case ViewMode::Strip:
        paintStrip(p, l, bounds, exposed, o, map, em, grid);
        break;
      case ViewMode::Rows:
        paintRows(p, l, ph);
        break;
    }
    p.setClipping(false);
  }

  if(!l.footer.isEmpty() && l.footer.intersects(exposed))
  {
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(M::majorGridColor());
    p.drawLine(
        QPointF{l.footer.left() + 4., l.footer.top() + 1.5},
        QPointF{l.footer.right() - 4., l.footer.top() + 1.5});
  }
  p.restore();
}

void DataView::paintCurves(
    QPainter& p, const Layout& l, QRectF bounds, QRectF exposed, const TimeMap& map) const
{
  if(!(map.pxPerNs > 0.))
    return;
  const double device = std::max(1e-6, std::abs(p.deviceTransform().m11()));
  // Decided for the whole data and not for what is exposed, so that a
  // partial repaint draws as the full one does
  const double dataPx = std::max(1., double(m_span.dataNs) * map.pxPerNs * device);
  const bool columns = double(m_ns.size()) > 2. * dataPx;

  // The copies of the data in the exposed part: one, or one per loop
  int firstCopy = 0, lastCopy = 0;
  if(map.periodPx > 0.)
  {
    firstCopy = int(std::max(0., std::floor((exposed.left() - bounds.left()) / map.periodPx)));
    lastCopy = int(std::max(0., std::floor((exposed.right() - bounds.left()) / map.periodPx)));
    lastCopy = std::min(lastCopy, firstCopy + 100000);
  }

  // Where the data is drawn: from its start to its last row's end, or
  // everywhere when it loops
  const double dataLeft = std::max(exposed.left(), bounds.left());
  const double dataRight
      = map.periodPx > 0.
            ? exposed.right()
            : std::min(exposed.right(), bounds.left() + double(m_span.loopNs) * map.pxPerNs);

  for(std::size_t li = 0; li < m_lanes.size(); li++)
  {
    const auto& lane = m_lanes[li];
    const auto& box = l.lanes[li];
    if(!box.rect.intersects(exposed))
      continue;

    // Grid lines at the min, the middle and the max of each float, where
    // there is data
    p.setRenderHint(QPainter::Antialiasing, false);
    if(lane.storage != Storage::Generic && dataRight > dataLeft)
    {
      p.setPen(M::gridColor());
      for(const auto& sub : box.sub)
      {
        const double top = sub.top() + lanePad + pillHeight * 0.5;
        const double bottom = sub.bottom() - lanePad;
        for(double y : {top, (top + bottom) / 2., bottom})
          p.drawLine(QPointF{dataLeft, y}, QPointF{dataRight, y});
      }
    }

    for(int k = firstCopy; k <= lastCopy; k++)
    {
      const double offset = bounds.left() + k * map.periodPx;
      double left = exposed.left(), right = exposed.right();
      if(map.periodPx > 0.)
      {
        left = std::max(left, offset);
        right = std::min(right, offset + map.periodPx);
      }
      if(right <= left)
        continue;

      paintMissing(p, lane, box.rect, left, right, offset, map);
      if(lane.storage == Storage::Generic)
      {
        paintRuns(p, lane, box.rect, l.visible, left, right, offset, map);
      }
      else
      {
        for(std::size_t s = 0; s < lane.series.size(); s++)
        {
          QPen pen{color(li, int(s)), 0.};
          pen.setCosmetic(true);
          p.setPen(pen);
          paintSeries(
              p, lane.series[s], box.sub[std::min(s, box.sub.size() - 1)], left, right,
              offset, map, device, columns);
        }
      }
    }

    if(li > 0 && dataRight > dataLeft)
    {
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(M::majorGridColor());
      p.drawLine(QPointF{dataLeft, box.rect.top()}, QPointF{dataRight, box.rect.top()});
    }
    // Last: nothing draws over the labels. The ticks at the right of the data
    // on screen.
    const double dataEnd = map.periodPx > 0.
                               ? l.visible.right()
                               : bounds.left() + double(m_span.loopNs) * map.pxPerNs;
    paintLaneLabels(p, lane, li, box, l.visible, std::min(l.visible.right(), dataEnd));
  }
}

void DataView::paintSeries(
    QPainter& p, const Series& s, QRectF rect, double left, double right, double offset,
    const TimeMap& map, double device, bool columns) const
{
  const double a = map.pxPerNs;
  // Under the name: the max is drawn below the label's middle
  const double top = rect.top() + lanePad + pillHeight * 0.5;
  const double h = std::max(1., rect.bottom() - lanePad - top);
  double lo = s.lo, range = double(s.hi) - double(s.lo);
  if(!(range > 0.))
  {
    // A constant: a line across the middle
    lo -= 1.;
    range = 2.;
  }
  const auto X = [&](double ns) { return a * ns + offset; };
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
          n, cx, cy, s.pyramid, c0, (cols.first - offset) / a, cols.width / a, cols.count,
          m_lines);
      for(auto& line : m_lines)
        line = {X(line.x1()), Y(line.y1()), X(line.x2()), Y(line.y2())};
      p.drawLines(m_lines.data(), int(m_lines.size()));
    }
    else
    {
      const auto cols = score::pixelColumns(left, right, device);
      if(cols.count <= 0)
        continue;
      score::envelope(
          n, cx, cy, s.pyramid, c0, (left - offset) / a, (right - offset) / a, cols.count,
          m_points);
      for(auto& pt : m_points)
        pt = {X(pt.x()), Y(pt.y())};
      if(m_points.size() == 1)
        p.drawPoint(m_points.front());
      else
        p.drawPolyline(m_points.data(), int(m_points.size()));
    }
  }
}

void DataView::paintMissing(
    QPainter& p, const Lane& lane, QRectF rect, double left, double right, double offset,
    const TimeMap& map) const
{
  if(lane.missing.empty())
    return;
  const double a = map.pxPerNs;
  const auto X = [&](double ns) { return a * ns + offset; };
  auto it = std::partition_point(lane.missing.begin(), lane.missing.end(), [&](const Run& r) {
    return X(rowNs(r.end)) < left - 1.;
  });

  // Gaps closer than a pixel are one
  m_rects.clear();
  for(; it != lane.missing.end(); ++it)
  {
    double x0 = X(rowNs(it->first));
    if(x0 > right + 1.)
      break;
    double x1 = std::max(X(rowNs(it->end)), x0 + 2.);
    if(!m_rects.empty() && x0 <= m_rects.back().right() + 1.)
      m_rects.back().setRight(std::max(m_rects.back().right(), x1));
    else
      m_rects.emplace_back(x0, rect.top() + 1., x1 - x0, rect.height() - 2.);
  }
  if(m_rects.empty())
    return;
  QColor hatch = M::textColor();
  hatch.setAlpha(70);
  p.setRenderHint(QPainter::Antialiasing, false);
  QColor fill = M::background();
  fill.setAlpha(160);
  for(const auto& r : m_rects)
  {
    p.fillRect(r, fill);
    p.fillRect(r, QBrush{hatch, Qt::BDiagPattern});
  }
}

void DataView::paintRuns(
    QPainter& p, const Lane& lane, QRectF rect, QRectF vis, double left, double right,
    double offset, const TimeMap& map) const
{
  if(!m_table)
    return;
  const double a = map.pxPerNs;
  const auto X = [&](double ns) { return a * ns + offset; };
  const auto& values = m_table->generic[m_table->columns[lane.column].offset];
  auto it = std::partition_point(lane.runs.begin(), lane.runs.end(), [&](const Run& r) {
    return X(rowNs(r.end)) < left - 1.;
  });

  const QFontMetricsF fm{M::smallFont()};
  const QRectF band = rect.adjusted(0., pillHeight + lanePad + 1., 0., -lanePad);
  const bool text = band.height() >= fm.height();
  p.setFont(M::smallFont());
  p.setRenderHint(QPainter::Antialiasing, false);

  double drawnTo = -1e300;
  for(; it != lane.runs.end(); ++it)
  {
    double x0 = X(rowNs(it->first));
    if(x0 > right + 1.)
      break;
    // At the end of the data, a run as wide as one row interval
    double x1 = it->end >= m_ns.size()
                    ? X(double(m_span.loopNs))
                    : X(rowNs(it->end));
    x1 = std::max(x1, x0 + 1.);
    // Many runs in one pixel: one block
    if(x1 <= drawnTo)
      continue;
    x0 = std::max(x0, drawnTo);
    const QString key
        = it->category < 0 ? shortText(values[m_span.first + it->first]) : QString{};
    const QColor bg = it->category >= 0 ? categoryColor(it->category)
                                        : hashedCategoryColor(key);
    // A pixel apart from the next run, when there is room
    const double gap = x1 - x0 >= 4. ? 1. : 0.;
    const QRectF r{x0, band.top(), x1 - x0 - gap, band.height()};
    p.fillRect(r, bg);
    drawnTo = x1;

    if(text && r.width() > 12.)
    {
      // From where the run is on screen: its start may be scrolled away.
      // Decided from the visible part and not from what is repainted, so
      // that a partial repaint places it as the full one does.
      const double tx = std::max(r.left() + 3., vis.left() + 3.);
      const double tr = std::min(r.right() - 2., vis.right() - 2.);
      if(tr - tx > 8.)
      {
        const QString s = key.isEmpty() ? shortText(values[m_span.first + it->first]) : key;
        if(fm.horizontalAdvance(s) <= tr - tx)
        {
          p.setPen(textOn(bg));
          p.drawText(
              QRectF{tx, r.top(), tr - tx, r.height()}, Qt::AlignLeft | Qt::AlignVCenter, s);
        }
      }
    }
  }
}

QRectF DataView::nameRect(const Layout& l, std::size_t lane, QRectF bounds) const
{
  if(lane >= l.lanes.size())
    return {};
  const QFontMetricsF fm{M::smallFont()};
  if(l.shown == ViewMode::Strip)
  {
    const QRectF row = l.lanes[lane].sub.front();
    QString name = m_lanes[lane].name;
    if(m_lanes[lane].width > 1)
      name += QStringLiteral(" ") + partName(m_lanes[lane], 0);
    const double gutter = labelGutter(l);
    double w = fm.horizontalAdvance(name) + 8.;
    if(gutter > 0.)
      w = std::min(w, gutter - 6.);
    return {l.visible.left() + 3., row.top() + (row.height() - pillHeight) / 2., w, pillHeight};
  }
  (void)bounds;
  return {
      l.visible.left() + 3., l.lanes[lane].rect.top() + lanePad,
      fm.horizontalAdvance(m_lanes[lane].name) + 8., pillHeight};
}

void DataView::paintLaneLabels(
    QPainter& p, const Lane& lane, std::size_t li, const LaneBox& box, QRectF vis,
    double tickRight) const
{
  const QFontMetricsF fm{M::smallFont()};
  const QColor bg = M::background();
  const QColor veil(bg.red(), bg.green(), bg.blue(), 170);
  // On the left of the visible part the names, on its right the ticks
  const double x0 = vis.left() + 3.;
  const double xr = std::min(vis.right(), box.rect.right()) - 3.;
  std::vector<QRectF> taken;
  taken.reserve(4 + 3 * box.sub.size());

  // The name, and what is missing
  const QPointF namePos{x0, box.rect.top() + lanePad};
  double x = x0 + paintPill(p, namePos, lane.name, color(li), bg, xr - x0) + 4.;
  taken.emplace_back(x0, namePos.y(), x - x0, pillHeight);
  if(lane.missingCount > 0)
  {
    const QString s = viewTr("%1 missing").arg(lane.missingCount);
    const double w = fm.horizontalAdvance(s) + 8.;
    if(x + w < xr)
    {
      paintPill(p, QPointF{x, namePos.y()}, s, M::warnColor(), bg);
      taken.emplace_back(x, namePos.y(), w, pillHeight);
      x += w + 4.;
    }
  }

  // The unit and the range, under the name, when there is room
  if(box.rect.height() >= detailHeight && lane.storage != Storage::Generic
     && !lane.series.empty() && (lane.width == 1 || !lane.unit.isEmpty()))
  {
    float lo = lane.series[0].lo, hi = lane.series[0].hi;
    for(const auto& s : lane.series)
    {
      lo = std::min(lo, s.lo);
      hi = std::max(hi, s.hi);
    }
    // A vecN column: each float has its own scale, with its ticks
    QString s = lane.unit;
    if(lane.width == 1)
    {
      if(!s.isEmpty())
        s += QStringLiteral(" · ");
      if(lane.storage == Storage::Ragged)
        s += viewTr("mean") + QChar(' ');
      s += QStringLiteral("%1 … %2").arg(viewNumber(lo), viewNumber(hi));
    }
    s = fm.elidedText(s, Qt::ElideRight, std::max(0., xr - x0 - 4.));
    if(!s.isEmpty())
    {
      const QRectF r{
          x0 + 2., namePos.y() + pillHeight + 1., fm.horizontalAdvance(s) + 2., fm.height()};
      p.setFont(M::smallFont());
      p.setPen(QColor(130, 130, 136));
      p.fillRect(r, veil);
      p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, s);
      taken.push_back(r);
    }
  }
  else if(lane.storage == Storage::Generic && lane.unknown)
  {
    p.setFont(M::smallFont());
    p.setPen(M::textColor());
    p.drawText(
        QRectF{x, box.rect.top(), std::max(0., xr - x), box.rect.height()},
        Qt::AlignLeft | Qt::AlignVCenter, viewTr("loaded on playback"));
  }

  if(lane.storage == Storage::Generic)
    return;

  // Component letters, in their colour
  if(lane.width > 1)
  {
    for(std::size_t k = 0; k < lane.series.size() && k < box.sub.size(); k++)
    {
      const QString letter = partName(lane, int(k));
      const QPointF at{k == 0 ? x : x0, k == 0 ? namePos.y() : box.sub[k].top() + lanePad};
      const double w = fm.horizontalAdvance(letter) + 8.;
      if(at.x() + w >= xr)
        continue;
      paintPill(p, at, letter, color(li, int(k)), bg);
      taken.emplace_back(at.x(), at.y(), w, pillHeight);
    }
  }

  // The max, the middle and the min of each float, right-aligned at the
  // right of the data on screen: never under a name. Left out where they
  // would cover a label or each other, or leave their lane.
  const double tx = std::min(xr, tickRight - 3.);
  const auto place = [&](QRectF r, const QString& s, const QRectF& lim) {
    if(r.left() < x0)
      return;
    for(const auto& t : taken)
      if(r.adjusted(-2., -1., 2., 1.).intersects(t))
        return;
    if(r.top() < lim.top() - 0.5 || r.bottom() > lim.bottom() + 0.5)
      return;
    taken.push_back(r);
    p.fillRect(r, veil);
    p.setPen(M::textColor());
    p.drawText(r, Qt::AlignRight | Qt::AlignVCenter, s);
  };
  p.setFont(M::smallFont());
  const double lh = fm.height() - 2.;
  for(std::size_t k = 0; k < lane.series.size() && k < box.sub.size(); k++)
  {
    const auto& s = lane.series[k];
    const auto& sub = box.sub[k];
    const double top = sub.top() + lanePad + pillHeight * 0.5;
    const double bottom = sub.bottom() - lanePad;
    const auto at = [&](double y, const QString& t) {
      const double w = fm.horizontalAdvance(t) + 4.;
      const double ty = std::clamp(y - lh / 2., sub.top() + 1., sub.bottom() - lh - 1.);
      return QRectF{tx - w, ty, w, lh};
    };
    const QString lo = viewNumber(s.lo);
    if(s.hi > s.lo)
    {
      const QString hi = viewNumber(s.hi),
                    mid = viewNumber((double(s.lo) + double(s.hi)) / 2.);
      place(at(top, hi), hi, sub);
      place(at(bottom, lo), lo, sub);
      place(at((top + bottom) / 2., mid), mid, sub);
    }
    else
    {
      place(at((top + bottom) / 2., lo), lo, sub);
    }
  }
}

void DataView::stripCells(
    std::size_t li, int component, double left, std::span<const double> grid,
    const TimeMap& map, const Emit& em, bool delta, std::vector<Cell>& out) const
{
  out.clear();
  if(grid.size() < 2 || li >= m_lanes.size() || !hasRows())
    return;
  const auto& lane = m_lanes[li];
  const Rows r = rows();
  // Of a group: the column of the sub-lane
  const int column = sourceColumn(lane, component);
  const int part = sourceComponent(lane, component);
  const auto& info = r.column(column);
  out.reserve(grid.size() - 1);
  m_scratch.resize(std::max<std::size_t>(1, info.width));

  const Cell* prev = nullptr;
  for(std::size_t i = 0; i + 1 < grid.size(); i++)
  {
    Cell c;
    c.x0 = grid[i];
    c.x1 = grid[i + 1];
    c.ns = dataTimeAt(c.x0 - left, map);
    // Past the last row's interval nothing more is emitted
    if(c.ns > double(m_span.loopNs))
      c.ns = -1.;
    if(c.ns >= 0.)
    {
      const int64_t row = Playback::rowAt(r, m_span, c.ns);
      if(m_stream)
      {
        // The overview: the middle of the bucket played there
        const auto& ov = m_stream->overview;
        const int32_t s0
            = column < std::ssize(ov.firstSeries) ? ov.firstSeries[column] : -1;
        if(s0 >= 0 && row >= m_span.first && m_bucketRows > 0)
        {
          const auto& src = ov.series[s0 + std::min(part, std::max(1, int(info.width)) - 1)];
          const auto q = std::min<int64_t>(row / m_bucketRows, ov.buckets() - 1);
          const float lo = src.min[q], hi = src.max[q];
          if(ossia::safe_isfinite(lo) && ossia::safe_isfinite(hi))
          {
            c.valid = true;
            c.value = (lo + hi) * 0.5f;
            c.approximate = true;
            c.row = q * m_bucketRows;
            c.next = std::min((q + 1) * m_bucketRows - 1, m_span.last);
          }
        }
      }
      else if(info.storage == Storage::Numeric)
      {
        if(Playback::sample(
               r, m_span, column, c.ns, em.interpolation, em.missing,
               {m_scratch.data(), info.width}))
        {
          c.valid = true;
          c.value = m_scratch[std::min<std::size_t>(part, info.width - 1)];
          c.row = row;
          const bool step = em.interpolation == Interpolation::Step
                            || info.type == ossia::val_type::BOOL || row >= m_span.last;
          c.next = step ? row : row + 1;
          if(info.type == ossia::val_type::INT)
            c.value = std::nearbyint(c.value);
        }
      }
      else
      {
        const int64_t held = Playback::heldRow(r, m_span, column, row, em.missing);
        if(held >= 0)
        {
          c.row = c.next = held;
          if(info.storage == Storage::Ragged)
          {
            const auto l = r.list(column, held);
            double sum = 0.;
            int count = 0;
            for(float v : l)
              if(ossia::safe_isfinite(v))
              {
                sum += v;
                count++;
              }
            c.valid = count > 0;
            c.value = count > 0 ? float(sum / count) : 0.f;
          }
          else if(const auto* v = r.any(column, held))
          {
            c.text = shortText(*v);
            c.category = category(li, *v);
          }
        }
      }
    }
    if(delta && prev && c.valid && prev->valid)
    {
      c.hasDelta = true;
      c.delta = c.value - prev->value;
    }
    out.push_back(std::move(c));
    prev = &out.back();
  }
}

double DataView::labelGutter(const Layout& l) const
{
  // Narrow: the names go over the first cells
  if(l.visible.width() < 160.)
    return 0.;
  // Rows too low for any name: no column of names hides the data
  if(std::ranges::none_of(l.lanes, [](const LaneBox& b) {
       return std::ranges::any_of(
           b.sub, [](const QRectF& r) { return r.height() >= pillHeight - 1.; });
     }))
    return 0.;
  const QFontMetricsF fm{M::smallFont()};
  double w = 0.;
  for(const auto& lane : m_lanes)
  {
    w = std::max(w, fm.horizontalAdvance(lane.name));
    if(lane.width > 1)
      w = std::max(w, fm.horizontalAdvance(lane.name + QStringLiteral(" ") + partName(lane, 0)));
  }
  // Longer names are elided: the data stays wider than the names
  constexpr double maxGutter = 140.;
  return std::min({w + 8. + 6., maxGutter, std::floor(l.visible.width() * 0.25)});
}

void DataView::paintStrip(
    QPainter& p, const Layout& l, QRectF bounds, QRectF exposed, const Options& o,
    const TimeMap& map, const Emit& em, std::span<const double> grid) const
{
  const auto& lut = M::colorMap(M::ColorMap::Viridis);
  const QFontMetricsF fm{M::smallFont()};
  p.setFont(M::smallFont());
  p.setRenderHint(QPainter::Antialiasing, false);
  const QColor sep = M::background();
  // The names in a column of their own at the left of what is on screen: the
  // cells under it show their value right of it, where they still fit
  const double gutter = labelGutter(l);
  const double textLeft = l.visible.left() + gutter;

  for(std::size_t li = 0; li < m_lanes.size(); li++)
  {
    const auto& lane = m_lanes[li];
    const auto& box = l.lanes[li];
    if(!box.rect.intersects(exposed))
      continue;
    for(int k = 0; k < lane.width && k < int(box.sub.size()); k++)
    {
      const QRectF row = box.sub[k];
      if(!row.intersects(exposed))
        continue;
      stripCells(li, k, bounds.left(), grid, map, em, o.delta, m_cells);
      const bool numeric = lane.storage != Storage::Generic;
      float lo = 0.f, hi = 0.f;
      if(numeric && k < int(lane.series.size()))
      {
        lo = lane.series[k].lo;
        hi = lane.series[k].hi;
      }
      const float range = hi > lo ? hi - lo : 1.f;
      const bool textFits = row.height() >= fm.height() - 1.;

      QString lastText;
      for(const auto& c : m_cells)
      {
        const QRectF r{c.x0, row.top(), c.x1 - c.x0, row.height()};
        if(r.right() < exposed.left() || r.left() > exposed.right())
          continue;
        const QRectF tbox{
            std::max(r.left(), textLeft) + 2., r.top(),
            r.right() - 2. - (std::max(r.left(), textLeft) + 2.), r.height()};
        const double textW = tbox.width();
        constexpr double arrowW = 8.;
        QColor bg;
        QString text;
        int arrow = 0;
        if(numeric && c.valid)
        {
          if(o.delta)
          {
            if(c.hasDelta)
            {
              const double mag = std::clamp(std::abs(c.delta) / range, 0.f, 1.f);
              const QColor tint = c.delta > 0.f   ? QColor(76, 175, 80)
                                  : c.delta < 0.f ? QColor(229, 80, 100)
                                                  : QColor(90, 90, 96);
              bg = M::background();
              bg = QColor::fromRgbF(
                  bg.redF() + (tint.redF() - bg.redF()) * (0.25 + 0.75 * mag),
                  bg.greenF() + (tint.greenF() - bg.greenF()) * (0.25 + 0.75 * mag),
                  bg.blueF() + (tint.blueF() - bg.blueF()) * (0.25 + 0.75 * mag));
              // A triangle drawn before the number: up or down
              arrow = c.delta > 0.f ? 1 : c.delta < 0.f ? -1 : 0;
              text = arrow != 0 ? fitted(std::abs(c.delta), {}, fm, textW - arrowW)
                                : QStringLiteral("=");
            }
            else
            {
              bg = QColor(40, 40, 44);
              text = fitted(c.value, {}, fm, textW);
            }
          }
          else
          {
            const int idx = std::clamp(int((c.value - lo) / range * 255.f), 0, 255);
            bg = QColor::fromRgb(lut[idx]);
            text = fitted(c.value, {}, fm, textW);
          }
        }
        else if(!c.text.isEmpty())
        {
          bg = c.category >= 0 ? categoryColor(c.category) : hashedCategoryColor(c.text);
          const bool same = c.text == lastText;
          if(o.delta && same)
            bg = over(bg, 0.3);
          text = (o.delta && same) ? QString{} : c.text;
          lastText = c.text;
        }
        else
        {
          // Nothing emitted there: missing, or before the data
          if(c.ns >= 0.)
          {
            QColor hatch = M::textColor();
            hatch.setAlpha(60);
            p.fillRect(r.adjusted(0., 0.5, 0., -0.5), QBrush{hatch, Qt::BDiagPattern});
          }
          continue;
        }
        p.fillRect(r.adjusted(0., 0.5, 0., -0.5), bg);
        if(textFits && !text.isEmpty() && tbox.width() > 0.)
        {
          const double tw = fm.horizontalAdvance(text) + (arrow != 0 ? arrowW : 0.);
          if(tw <= tbox.width())
          {
            const QColor fg = textOn(bg);
            double x = tbox.center().x() - tw / 2.;
            if(arrow != 0)
            {
              const double cy = tbox.center().y();
              const QPointF tri[3]{
                  {x, cy + arrow * 2.5}, {x + 6., cy + arrow * 2.5}, {x + 3., cy - arrow * 2.5}};
              p.setRenderHint(QPainter::Antialiasing, true);
              p.setPen(Qt::NoPen);
              p.setBrush(fg);
              p.drawPolygon(tri, 3);
              p.setRenderHint(QPainter::Antialiasing, false);
              x += arrowW;
            }
            p.setPen(fg);
            p.drawText(
                QRectF{x, tbox.top(), tbox.right() - x, tbox.height()},
                Qt::AlignLeft | Qt::AlignVCenter, text);
          }
        }
      }
      // The cells apart
      p.setPen(sep);
      for(const auto& c : m_cells)
        if(c.x0 >= exposed.left() - 1. && c.x0 <= exposed.right() + 1.)
          p.drawLine(QPointF{c.x0, row.top()}, QPointF{c.x0, row.bottom()});

      // Its label: in the column of names, or over the first cells
      QString name = k == 0 ? lane.name : QString{};
      if(lane.width > 1)
        name += (k == 0 ? QStringLiteral(" ") : QString{}) + partName(lane, k);
      if(gutter > 0.)
        p.fillRect(QRectF{l.visible.left(), row.top(), gutter, row.height()}, sep);
      if(row.height() >= pillHeight - 1.)
        paintPill(
            p, QPointF{l.visible.left() + 3., row.top() + (row.height() - pillHeight) / 2.},
            name, color(li, k), M::background(), gutter > 0. ? gutter - 6. : 0.);
    }
    if(li > 0)
    {
      p.setPen(M::majorGridColor());
      p.drawLine(
          QPointF{exposed.left(), box.rect.top()}, QPointF{exposed.right(), box.rect.top()});
    }
  }
  if(gutter > 0.)
  {
    p.setPen(M::majorGridColor());
    const double gx = l.visible.left() + gutter - 0.5;
    p.drawLine(QPointF{gx, l.body.top()}, QPointF{gx, l.body.bottom()});
  }
  (void)bounds;
}

std::pair<int64_t, int> DataView::rowsShown(const Layout& l, const Playhead& ph) const noexcept
{
  if(!hasRows())
    return {0, 0};
  const int count = int(std::ceil((l.body.bottom() - (l.body.top() + rowHeight)) / rowHeight)) + 1;
  // Nothing played yet: from the first row, at the top
  if(ph.row < 0 && ph.lastRow < 0)
    return {m_span.first, std::max(0, count)};
  const int64_t anchor = ph.row >= 0 ? ph.row : ph.lastRow;
  const double above = l.nowY - (l.body.top() + rowHeight);
  const int64_t top = anchor - int64_t(std::floor(above / rowHeight));
  return {top, std::max(0, count)};
}

void DataView::paintRows(QPainter& p, const Layout& l, const Playhead& ph) const
{
  const QFontMetricsF fm{M::smallFont()};
  p.setFont(M::smallFont());
  p.setRenderHint(QPainter::Antialiasing, false);
  const Rows r = rows();
  // The table is in the visible part
  const QRectF body{l.visible.left(), l.body.top(), l.visible.width(), l.body.height()};
  const double indexRight = l.columns.empty() ? body.right() : l.columns.front().rect.left();
  const double tableRight = l.columns.empty() ? body.right()
                                              : std::min(body.right(), l.columns.back().rect.right());
  const QColor dim(120, 120, 125);

  // Header: each name where the values of its column are, aligned as they are
  p.setPen(dim);
  p.drawText(
      QRectF{body.left(), body.top(), indexRight - body.left() - 4., rowHeight},
      Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("#"));
  for(const auto& col : l.columns)
  {
    const auto& lane = m_lanes[col.lane];
    QString name = lane.width > 1 ? (col.component == 0 ? lane.name + QChar(' ') : QString{})
                                        + partName(lane, col.component)
                                  : lane.name;
    const QRectF t = rowTextRect(col, body.top());
    p.setPen(color(col.lane, col.component));
    p.drawText(t, rowAlignment(col.lane), fm.elidedText(name, Qt::ElideRight, t.width()));
  }
  p.setPen(M::majorGridColor());
  p.drawLine(
      QPointF{body.left(), body.top() + rowHeight}, QPointF{tableRight, body.top() + rowHeight});

  const auto [top, count] = rowsShown(l, ph);
  const double y0 = body.top() + rowHeight;
  p.save();
  p.setClipRect(QRectF{body.left(), y0, body.width(), body.bottom() - y0}, Qt::IntersectClip);

  // The rows of the last tick that played some, as one group
  if(ph.row >= 0 && ph.groupFirst >= 0 && ph.groupLast >= ph.groupFirst)
  {
    const double gy0 = y0 + double(ph.groupFirst - top) * rowHeight;
    const double gy1 = y0 + double(ph.groupLast - top + 1) * rowHeight;
    QColor g = score::Skin::instance().Base4.main.brush.color();
    g.setAlpha(38);
    p.fillRect(QRectF{body.left(), gy0, tableRight - body.left(), gy1 - gy0}, g);
    g.setAlpha(220);
    p.fillRect(QRectF{body.left(), gy0, 2., gy1 - gy0}, g);
  }

  for(int i = 0; i < count; i++)
  {
    const int64_t row = top + i;
    if(row < m_span.first || row > m_span.last)
      continue;
    const double y = y0 + i * rowHeight;
    if(row % 2)
      p.fillRect(QRectF{body.left(), y, tableRight - body.left(), rowHeight}, QColor(255, 255, 255, 8));
    p.setPen(dim);
    p.drawText(
        QRectF{body.left(), y, indexRight - body.left() - 4., rowHeight},
        Qt::AlignRight | Qt::AlignVCenter, QString::number(row));

    const bool loaded = r.available(row);
    for(const auto& col : l.columns)
    {
      const auto& lane = m_lanes[col.lane];
      const int column = sourceColumn(lane, col.component);
      const auto& info = r.column(column);
      const QRectF cell{col.rect.left() + 2., y + 1., col.rect.width() - 4., rowHeight - 2.};
      const QRectF t = rowTextRect(col, y);
      const auto align = rowAlignment(col.lane);
      if(!loaded)
      {
        p.setPen(QColor(90, 90, 96));
        p.drawText(t, align, QStringLiteral("…"));
        continue;
      }
      QString text;
      if(info.storage == Storage::Numeric)
      {
        const float v = r.numeric(column, row)[sourceComponent(lane, col.component)];
        if(ossia::safe_isfinite(v))
        {
          const auto& s = lane.series[col.component];
          const double u
              = s.hi > s.lo ? std::clamp((double(v) - s.lo) / (double(s.hi) - s.lo), 0., 1.) : 1.;
          QColor bar = color(col.lane, col.component);
          bar.setAlpha(48);
          p.fillRect(QRectF{cell.left(), cell.top(), std::max(1., cell.width() * u), cell.height()}, bar);
          text = info.type == ossia::val_type::INT
                     ? QString::number(qint64(v))
                     : fitted(v, {}, fm, t.width(), 6);
          if(text.isEmpty())
            text = QStringLiteral("…");
        }
      }
      else if(info.storage == Storage::Ragged)
      {
        const auto list = r.list(lane.column, row);
        if(!list.empty())
          text = QStringLiteral("[%1]").arg(list.size());
      }
      else if(const auto* v = r.any(lane.column, row); v && v->valid())
      {
        text = shortText(*v);
      }
      if(text.isEmpty())
      {
        QColor hatch = M::textColor();
        hatch.setAlpha(60);
        p.fillRect(cell, QBrush{hatch, Qt::BDiagPattern});
        continue;
      }
      p.setPen(M::textColor());
      p.drawText(t, align, fm.elidedText(text, Qt::ElideRight, t.width()));
    }
  }

  // Now: the top of the row playing, or of the last one played
  if(ph.row >= 0 || ph.lastRow >= 0)
  {
    const double y = y0 + double((ph.row >= 0 ? ph.row : ph.lastRow) - top) * rowHeight;
    QColor c = ph.row >= 0 ? score::Skin::instance().Light.main.brush.color()
                           : QColor(120, 120, 125);
    p.setPen(QPen{c, 1.});
    p.drawLine(QPointF{body.left(), y}, QPointF{tableRight, y});
  }
  p.restore();

  // The columns apart
  p.setPen(M::majorGridColor());
  for(const auto& col : l.columns)
    p.drawLine(
        QPointF{col.rect.left() + 0.5, body.top()}, QPointF{col.rect.left() + 0.5, body.bottom()});
}

QString DataView::describe(
    QPointF pos, QRectF bounds, const Options& o, const TimeMap& map, const Emit& em,
    std::span<const double> grid, const Playhead& ph) const
{
  if(!hasRows())
    return {};
  const Layout l = layout(bounds, o);
  if(!l.body.contains(pos))
    return {};

  const auto interpName = [&] {
    switch(em.interpolation)
    {
      case Interpolation::Step:
        return viewTr("step");
      case Interpolation::Linear:
        return viewTr("linear");
      case Interpolation::Cubic:
        return viewTr("cubic");
    }
    return QString{};
  };

  if(l.shown == ViewMode::Rows)
  {
    const auto [top, count] = rowsShown(l, ph);
    const double y0 = l.body.top() + rowHeight;
    if(pos.y() < y0)
      return {};
    const int64_t row = top + int64_t((pos.y() - y0) / rowHeight);
    if(row < m_span.first || row > m_span.last)
      return {};
    for(const auto& col : l.columns)
      if(pos.x() >= col.rect.left() && pos.x() < col.rect.right())
      {
        const auto& lane = m_lanes[col.lane];
        const Rows r = rows();
        if(!r.available(row))
          return viewTr("Row %1: not loaded").arg(row);
        QString v;
        const int column = sourceColumn(lane, col.component);
        const auto& info = r.column(column);
        if(info.storage == Storage::Numeric)
          v = viewNumber(r.numeric(column, row)[sourceComponent(lane, col.component)]);
        else
          v = shortText(r.value(lane.column, row));
        return viewTr("%1, row %2: %3 at %4 s")
            .arg(lane.name)
            .arg(row)
            .arg(v)
            .arg(seconds(double(Playback::rowTime(r, m_span, row)) * 1e-9));
      }
    return viewTr("Row %1").arg(row);
  }

  for(std::size_t li = 0; li < m_lanes.size(); li++)
  {
    const auto& box = l.lanes[li];
    if(!box.rect.contains(pos))
      continue;
    const auto& lane = m_lanes[li];
    int k = 0;
    for(int s = 0; s < int(box.sub.size()); s++)
      if(box.sub[s].contains(pos))
        k = s;
    const QString name
        = lane.width > 1 ? lane.name + QChar('.') + partName(lane, k) : lane.name;

    // The cell under the mouse in Strip; in Curves the value at that time
    std::vector<double> local;
    std::span<const double> g = grid;
    if(l.shown != ViewMode::Strip || grid.size() < 2)
    {
      local = {pos.x(), pos.x() + 1.};
      g = local;
    }
    std::vector<Cell> cells;
    stripCells(li, k, bounds.left(), g, map, em, false, cells);
    for(const auto& c : cells)
    {
      if(pos.x() < c.x0 || pos.x() >= c.x1)
        continue;
      if(c.ns < 0.)
        return viewTr("%1: before the data").arg(name);
      QString value = !c.text.isEmpty() ? c.text
                      : c.valid         ? viewNumber(c.value)
                                        : viewTr("missing");
      if(!lane.unit.isEmpty() && c.valid && lane.members.empty())
        value += QChar(' ') + lane.unit;
      QString s = viewTr("%1 = %2 at %3 s").arg(name, value, seconds(c.ns * 1e-9));
      if(c.approximate)
        s += QChar('\n') + viewTr("rows %1-%2 (overview)").arg(c.row).arg(c.next);
      else if(c.row >= 0 && c.next > c.row)
        s += QChar('\n')
             + viewTr("rows %1-%2, %3").arg(c.row).arg(c.next).arg(interpName());
      else if(c.row >= 0)
        s += QChar('\n') + viewTr("row %1").arg(c.row);
      return s;
    }
  }
  return {};
}

DataView::Source viewSource(const ProcessModel& p)
{
  DataView::Source src;
  src.range = p.range();
  if(const auto& s = p.stream())
    src.stream = s;
  else
    src.table = p.table();
  src.columns = p.outputColumns();
  for(const auto& o : p.columnOutputs())
  {
    if(o.group < 0)
      continue;
    const auto& g = p.groups()[o.group];
    // Named as the user knows it ("Position (x y z)"), not as ossia does
    src.groups.push_back(
        {o.columns, QString::fromStdString(g.name),
         groupUnitName(groupUnit(g) ? g.unit : std::string{}, int(o.columns.size()))});
  }
  return src;
}
}
