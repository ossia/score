#include "DataView.hpp"

#include <Dataset/Model.hpp>
#include <Dataset/Groups.hpp>
#include <Dataset/Units.hpp>

#include <Process/Monitoring/Paint.hpp>

#include <score/model/Skin.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value.hpp>

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Dataset
{
namespace M = Process::Monitoring;
namespace
{
/**
 * @brief What the views made of cells, by the storage of those cells.
 *
 * The layer, the node and the editor of a process show the same table: they
 * share one prepared series per column instead of one each. A table edited
 * shares its other blocks with the one before: only the series of the
 * columns changed are made again. GUI thread only.
 */
struct PreparedKey
{
  const void* storage{};
  const void* other{};
  int64_t first{};
  int64_t count{};
  int64_t extra{};
  int32_t component{};
  int32_t kind{};
  bool operator==(const PreparedKey&) const noexcept = default;
};
struct PreparedKeyHash
{
  std::size_t operator()(const PreparedKey& k) const noexcept
  {
    std::size_t h = std::hash<const void*>{}(k.storage);
    for(std::size_t v :
        {std::hash<const void*>{}(k.other), std::size_t(k.first), std::size_t(k.count),
         std::size_t(k.extra), std::size_t(k.component), std::size_t(k.kind)})
      h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h;
  }
};

template <typename T>
class PreparedCache
{
public:
  //! The prepared data of `key`, made by `make` when no view holds it.
  template <typename F>
  std::shared_ptr<const T> get(const PreparedKey& key, F&& make)
  {
    if(auto it = m_map.find(key); it != m_map.end())
      if(auto p = it->second.lock())
        return p;
    std::shared_ptr<const T> p = make();
    // What no view holds any more goes, now and then
    if(++m_inserts % 64 == 0)
    {
      m_expired.clear();
      for(const auto& [k, v] : m_map)
        if(v.expired())
          m_expired.push_back(k);
      for(const auto& k : m_expired)
        m_map.erase(k);
    }
    m_map.insert_or_assign(key, p);
    return p;
  }

private:
  ossia::hash_map<PreparedKey, std::weak_ptr<const T>, PreparedKeyHash> m_map;
  std::vector<PreparedKey> m_expired;
  uint64_t m_inserts{};
};

struct PreparedTimes
{
  std::vector<double> ns;
  std::shared_ptr<const void> source;
};

PreparedCache<DataViewSeries>& seriesCache()
{
  static PreparedCache<DataViewSeries> c;
  return c;
}
PreparedCache<PreparedTimes>& timesCache()
{
  static PreparedCache<PreparedTimes> c;
  return c;
}

constexpr double lanePad = 2.;
constexpr double pillHeight = 12.;
//! Loops shorter than this, in device pixels, are a band
constexpr double minLoopPixels = 4.;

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

//! fitted(), else in the shortest scientific form, "5e-4", that fits: a
//! cell of Strip as narrow as its widest text always shows one
QString compact(double v, const QFontMetricsF& fm, double width)
{
  if(auto s = fitted(v, {}, fm, width); !s.isEmpty())
    return s;
  for(int digits = 2; digits >= 1; digits--)
  {
    QString s = QString::number(v, 'e', digits - 1);
    // 1.2e-05 -> 1.2e-5, 3e+07 -> 3e7
    const auto e = s.indexOf(QLatin1Char('e'));
    if(e >= 0)
    {
      QString exp = s.mid(e + 1);
      const bool negative = exp.startsWith(QLatin1Char('-'));
      exp.remove(0, (negative || exp.startsWith(QLatin1Char('+'))) ? 1 : 0);
      while(exp.size() > 1 && exp.startsWith(QLatin1Char('0')))
        exp.remove(0, 1);
      s = s.left(e + 1) + (negative ? QStringLiteral("-") : QString{}) + exp;
    }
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

namespace
{
//! The value alone, without ossia's "int: " / "float: " prefix
struct PlainText
{
  QString& out;
  void number(double v) const
  {
    out += ossia::safe_isfinite(v) ? QString::number(v, 'g', 6) : viewTr("missing");
  }
  void operator()(int v) const { out += QString::number(v); }
  void operator()(float v) const { number(v); }
  void operator()(bool v) const
  {
    out += v ? QStringLiteral("true") : QStringLiteral("false");
  }
  void operator()(const std::string& v) const { out += QString::fromStdString(v); }
  template <std::size_t N>
  void operator()(const std::array<float, N>& v) const
  {
    for(std::size_t i = 0; i < N; i++)
    {
      if(i > 0)
        out += QStringLiteral(", ");
      number(v[i]);
    }
  }
  void operator()(const std::vector<ossia::value>& v) const
  {
    out += QChar('[');
    for(std::size_t i = 0; i < v.size() && out.size() <= 32; i++)
    {
      if(i > 0)
        out += QStringLiteral(", ");
      v[i].apply(*this);
    }
    out += QChar(']');
  }
  void operator()(const ossia::impulse&) const { out += QStringLiteral("impulse"); }
  void operator()() const { }
  template <typename T>
  void operator()(const T& v) const
  {
    out += QString::fromStdString(ossia::value_to_pretty_string(ossia::value{v}));
  }
};
}

QString shortText(const ossia::value& v)
{
  QString s;
  v.apply(PlainText{s});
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
  m_calendar = Calendar::None;
  m_span = {};
  m_ns.reset();
  m_lanes.clear();
  m_bucketRows = 0;
  m_firstBucket = 0;
}

Rows DataView::rows() const noexcept
{
  Rows r;
  if(m_stream)
    r = m_stream->rows(nullptr, 0);
  else if(m_table)
    r = Rows{*m_table};
  r.calendar = m_calendar;
  return r;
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
  // What the build before prepared is held until this one is made: the
  // caches give it back for cells that did not change, rather than preparing
  // all of it again (seconds for millions of rows) when only the outlets did
  const auto previousLanes = std::move(m_lanes);
  const auto previousTimes = m_ns;
  clear();
  m_table = src.table;
  m_stream = src.stream;
  m_calendar = src.calendar;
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
    // Two points per bucket: small, not shared
    auto ns = std::make_shared<std::vector<double>>();
    if(b1 >= b0)
    {
      ns->reserve(2 * (b1 - b0 + 1));
      for(int64_t k = b0; k <= b1; k++)
      {
        const double t = double(
            Playback::rowTime(r, m_span, std::max(k * m_bucketRows, m_span.first)));
        ns->push_back(t);
        ns->push_back(t);
      }
    }
    m_ns = std::move(ns);
    buildLanes(src, b0, b1);
    return;
  }

  // The times of the rows, shared by the views of the same rows
  const int64_t n = m_span.last - m_span.first + 1;
  const auto& time = m_table->time;
  const double rate = m_table->rate;
  int64_t rateBits{};
  std::memcpy(&rateBits, &rate, sizeof(rate));
  const PreparedKey key{
      .storage = time.identity(),
      .first = m_span.first,
      .count = n,
      .extra = time.empty() ? rateBits : int64_t(m_calendar),
      .kind = 1};
  auto times = timesCache().get(key, [&] {
    auto t = std::make_shared<PreparedTimes>();
    t->ns.resize(n);
    for(int64_t i = 0; i < n; i++)
      t->ns[i] = double(Playback::rowTime(r, m_span, m_span.first + i));
    t->source = time.owner();
    return t;
  });
  m_ns = std::shared_ptr<const std::vector<double>>{times, &times->ns};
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
    const std::size_t count = ns().size();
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
  const std::size_t n = ns().size();
  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  lane.unit = unitLabel(info.unit);

  // The runs of missing cells as playback sees them, and those of equal
  // values of a column of values: once for the views of the same cells
  {
    static PreparedCache<LaneCells> cache;
    const void* storage{};
    const void* other{};
    std::shared_ptr<const void> source;
    switch(info.storage)
    {
      case Storage::Numeric:
        storage = t.numericBlocks[info.offset].identity();
        source = t.numericBlocks[info.offset].owner();
        break;
      case Storage::Ragged: {
        const auto& rc = t.ragged[info.offset];
        storage = rc.values.identity();
        other = rc.offsets.identity();
        using Owners = std::pair<std::shared_ptr<const void>, std::shared_ptr<const void>>;
        source = std::make_shared<Owners>(rc.values.owner(), rc.offsets.owner());
        break;
      }
      case Storage::Generic:
        storage = t.generic[info.offset].identity();
        source = t.generic[info.offset].owner();
        break;
    }
    const PreparedKey key{
        .storage = storage,
        .other = other,
        .first = first,
        .count = int64_t(n),
        .extra = info.width,
        .kind = 4 + int(info.storage)};
    const auto cells = cache.get(key, [&] {
      auto c = std::make_shared<LaneCells>();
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
          c->missing.push_back({begin, i});
          c->missingCount += i - begin;
        }
      }
      if(info.storage == Storage::Generic)
        textRuns(t.generic[info.offset], first, n, c->runs, c->categories);
      c->source = std::move(source);
      return c;
    });
    lane.missing = cells->missing;
    lane.missingCount = cells->missingCount;
    lane.runs = cells->runs;
    lane.categories = cells->categories;
    lane.cells = cells;
  }

  switch(info.storage)
  {
    case Storage::Numeric: {
      lane.width = int(info.width);
      lane.series.resize(info.width);
      const auto& block = t.numericBlocks[info.offset];
      for(uint32_t k = 0; k < info.width; k++)
      {
        const PreparedKey key{
            .storage = block.identity(),
            .first = first,
            .count = int64_t(n),
            .extra = info.width,
            .component = int32_t(k),
            .kind = 2};
        lane.series[k].d = seriesCache().get(key, [&] {
          auto s = std::make_shared<SeriesData>();
          const float* base = block.data() + first * info.width + k;
          float lo = std::numeric_limits<float>::max();
          float hi = std::numeric_limits<float>::lowest();
          s->pyramid.build(n, [&](std::size_t i) {
            const float v = base[i * info.width];
            if(ossia::safe_isfinite(v))
            {
              lo = std::min(lo, v);
              hi = std::max(hi, v);
            }
            return v;
          });
          appendRun(s->chains, n, [&](std::size_t i) {
            return ossia::safe_isfinite(s->pyramid.value(i));
          });
          s->lo = lo <= hi ? lo : 0.f;
          s->hi = lo <= hi ? hi : 0.f;
          s->source = block.owner();
          return s;
        });
      }
      break;
    }
    case Storage::Ragged: {
      // The mean of each row's list
      const auto& rc = t.ragged[info.offset];
      const PreparedKey key{
          .storage = rc.values.identity(),
          .other = rc.offsets.identity(),
          .first = first,
          .count = int64_t(n),
          .kind = 3};
      lane.series.push_back({seriesCache().get(key, [&] {
        auto s = std::make_shared<SeriesData>();
        float lo = std::numeric_limits<float>::max();
        float hi = std::numeric_limits<float>::lowest();
        s->pyramid.build(n, [&](std::size_t i) {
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
        appendRun(s->chains, n, [&](std::size_t i) {
          return ossia::safe_isfinite(s->pyramid.value(i));
        });
        s->lo = lo <= hi ? lo : 0.f;
        s->hi = lo <= hi ? hi : 0.f;
        // Both blocks: the values and their offsets
        using Owners = std::pair<std::shared_ptr<const void>, std::shared_ptr<const void>>;
        s->source = std::make_shared<Owners>(rc.values.owner(), rc.offsets.owner());
        return s;
      })});
      break;
    }
    case Storage::Generic:
      // Its runs: above
      break;
  }
}

void DataView::textRuns(
    std::span<const ossia::value> values, int64_t first, std::size_t n,
    std::vector<Run>& runs, std::vector<ossia::value>& categories)
{
  // Runs of equal values; a missing cell ends one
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
    for(std::size_t k = 0; k < categories.size(); k++)
      if(categories[k] == v)
      {
        cat = int(k);
        break;
      }
    if(cat < 0 && std::ssize(categories) < maxCategories)
    {
      cat = int(categories.size());
      categories.push_back(v);
    }
    runs.push_back({begin, i, cat});
  }
}

void DataView::buildOverviewLane(Lane& lane, int column, int64_t b0, int64_t b1)
{
  const auto& info = m_stream->schema.columns[column];
  const auto& ov = m_stream->overview;
  const std::size_t n = ns().size();
  lane.column = column;
  lane.storage = info.storage;
  lane.name = QString::fromStdString(info.name);
  lane.unit = unitLabel(info.unit);
  // Counted over the whole file: of some of its rows, it is not known
  if(m_span.first == 0 && m_span.last + 1 >= ov.rows)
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
    // Two points per bucket: small, not shared
    auto s = std::make_shared<SeriesData>();
    s->pyramid.build(n, [&](std::size_t i) {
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
    s->lo = lo <= hi ? lo : 0.f;
    s->hi = lo <= hi ? hi : 0.f;
    appendRun(s->chains, n, [&](std::size_t i) {
      return ossia::safe_isfinite(s->pyramid.value(i));
    });
    lane.series[k].d = std::move(s);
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
    l.rowsTop = o.rowsTop;
    l.selection = o.selection;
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
  // The mode switch, the box and the inspector say what is shown: the
  // header only warns
  (void)collapsed;
  if(m_stream && o.misses > 0)
    return viewTr("%1 rows missed while streaming").arg(o.misses);
  return {};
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
  const QString what = o.notice.isEmpty() ? status(o, l.collapsed) : o.notice;
  if(what.isEmpty())
    return;
  // Only warnings: a refused edit, rows missed
  p.setFont(M::smallFont());
  p.setPen(M::warnColor());
  const QFontMetricsF fm{M::smallFont()};
  p.drawText(
      text, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(what, Qt::ElideRight, text.width()));
}

void DataView::paint(
    QPainter& p, QRectF bounds, QRectF exposed, const Options& o, const TimeMap& map,
    const Emit& em, std::span<const double> grid, const Playhead& ph) const
{
  exposed = exposed.intersected(bounds);
  if(exposed.isEmpty() || !p.isActive())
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
  const bool columns = double(ns().size()) > 2. * dataPx;

  // Repetitions of a few pixels: each lane is the band they fill, drawn once
  const bool band = map.periodPx > 0. && map.periodPx * device < minLoopPixels;
  // The copies of the data in the exposed part: one, or one per loop
  int firstCopy = 0, lastCopy = 0;
  if(band)
    lastCopy = -1;
  else if(map.periodPx > 0.)
  {
    firstCopy = int(std::max(0., std::floor((exposed.left() - bounds.left()) / map.periodPx)));
    lastCopy = int(std::max(0., std::floor((exposed.right() - bounds.left()) / map.periodPx)));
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

    if(band && dataRight > dataLeft)
      paintBand(p, lane, li, box, dataLeft, dataRight, device);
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

void DataView::paintBand(
    QPainter& p, const Lane& lane, std::size_t li, const LaneBox& box, double left,
    double right, double device) const
{
  p.setRenderHint(QPainter::Antialiasing, false);
  bool any = false;
  if(lane.storage == Storage::Generic)
  {
    if(m_table && !lane.runs.empty())
    {
      // As the runs in one pixel: one block, of the first
      const auto& run = lane.runs.front();
      const auto& values = m_table->generic[m_table->columns[lane.column].offset];
      const QRectF r = box.rect.adjusted(0., pillHeight + lanePad + 1., 0., -lanePad);
      p.fillRect(
          QRectF{left, r.top(), right - left, r.height()},
          run.category >= 0 ? categoryColor(run.category)
                            : hashedCategoryColor(shortText(values[m_span.first + run.first])));
      any = true;
    }
  }
  else
  {
    // From the min to the max, where paintSeries draws them
    for(std::size_t s = 0; s < lane.series.size(); s++)
    {
      const auto& d = *lane.series[s].d;
      if(d.chains.empty())
        continue;
      const QRectF rect = box.sub[std::min(s, box.sub.size() - 1)];
      const double top = rect.top() + lanePad + pillHeight * 0.5;
      const double h = std::max(1., rect.bottom() - lanePad - top);
      const bool constant = !(d.hi > d.lo);
      p.fillRect(
          constant ? QRectF{left, top + h / 2., right - left, 1. / device}
                   : QRectF{left, top, right - left, h},
          color(li, int(s)));
      any = true;
    }
  }
  if(!any && !lane.missing.empty())
    hatchMissing(p, {left, box.rect.top() + 1., right - left, box.rect.height() - 2.});
}

void DataView::hatchMissing(QPainter& p, QRectF r)
{
  QColor hatch = M::textColor();
  hatch.setAlpha(70);
  QColor fill = M::background();
  fill.setAlpha(160);
  p.fillRect(r, fill);
  p.fillRect(r, QBrush{hatch, Qt::BDiagPattern});
}

void DataView::paintSeries(
    QPainter& p, const Series& s, QRectF rect, double left, double right, double offset,
    const TimeMap& map, double device, bool columns) const
{
  const double a = map.pxPerNs;
  // Under the name: the max is drawn below the label's middle
  const double top = rect.top() + lanePad + pillHeight * 0.5;
  const double h = std::max(1., rect.bottom() - lanePad - top);
  double lo = s.d->lo, range = double(s.d->hi) - double(s.d->lo);
  if(!(range > 0.))
  {
    // A constant: a line across the middle
    lo -= 1.;
    range = 2.;
  }
  const auto X = [&](double ns) { return a * ns + offset; };
  const auto Y = [&](double v) { return top + (1. - (v - lo) / range) * h; };

  // The first run that ends in the exposed part
  auto it = std::partition_point(s.d->chains.begin(), s.d->chains.end(), [&](const auto& c) {
    return X(ns()[c.second - 1]) < left - 1.;
  });

  p.setRenderHint(QPainter::Antialiasing, !columns);
  for(; it != s.d->chains.end(); ++it)
  {
    const auto [c0, c1] = *it;
    const double start = X(ns()[c0]);
    if(start > right + 1.)
      break;
    const std::size_t n = c1 - c0;
    const auto cx = [&](std::size_t i) { return ns()[c0 + i]; };
    const auto cy = [&](std::size_t i) { return double(s.d->pyramid.value(c0 + i)); };

    if(columns)
    {
      const auto cols = score::pixelColumns(
          std::max(left, start), std::min(right, X(ns()[c1 - 1]) + 1.), device);
      if(cols.count <= 0)
        continue;
      score::envelopeColumns(
          n, cx, cy, s.d->pyramid, c0, (cols.first - offset) / a, cols.width / a, cols.count,
          m_lines);
      // A column of one value is a line of no length, which a paint engine
      // may leave out (OpenGL does): a device pixel high
      const double px = 1. / device;
      for(auto& line : m_lines)
      {
        const double y1 = Y(line.y1()), y2 = Y(line.y2());
        line = {X(line.x1()), y1, X(line.x2()), std::abs(y2 - y1) < px ? y1 + px : y2};
      }
      p.drawLines(m_lines.data(), int(m_lines.size()));
    }
    else
    {
      const auto cols = score::pixelColumns(left, right, device);
      if(cols.count <= 0)
        continue;
      score::envelope(
          n, cx, cy, s.d->pyramid, c0, (left - offset) / a, (right - offset) / a, cols.count,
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
  p.setRenderHint(QPainter::Antialiasing, false);
  for(const auto& r : m_rects)
    hatchMissing(p, r);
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
    double x1 = it->end >= ns().size()
                    ? X(double(m_span.loopNs))
                    : X(rowNs(it->end));
    // Many runs in one pixel: one block. Before the run is widened to a
    // pixel, or each of a hundred thousand runs is one, drawn and labelled
    if(x1 <= drawnTo)
      continue;
    x1 = std::max(x1, x0 + 1.);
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

QString DataView::detailText(const Lane& lane)
{
  // Lists: their mean is drawn
  if(lane.storage == Storage::Ragged)
    return lane.unit.isEmpty() ? viewTr("mean") : viewTr("%1, mean").arg(lane.unit);
  return lane.unit;
}

QString DataView::laneDetail(std::size_t lane) const
{
  return lane < m_lanes.size() ? detailText(m_lanes[lane]) : QString{};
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

bool DataView::labelsApart(QRectF a, QRectF b, double textHeight) noexcept
{
  // The glyphs are a line high, past each box shorter than that by half the
  // difference: 2 px between them, 2 px aside
  const double over = std::max(0., textHeight - a.height()) + 2.;
  return !a.adjusted(-2., -over, 2., over).intersects(b);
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

  // The unit under the name, when there is room: the range is in the ticks
  if(box.rect.height() >= detailHeight && lane.storage != Storage::Generic
     && !lane.series.empty())
  {
    const QString s = fm.elidedText(detailText(lane), Qt::ElideRight, std::max(0., xr - x0 - 4.));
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
      if(!labelsApart(r, t, fm.height()))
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
    const auto& s = *lane.series[k].d;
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
  // The cells are in the order of the rows: a missing one looks back only
  // as far as the one before it
  Playback::Lookback lookback;
  for(std::size_t i = 0; i + 1 < grid.size(); i++)
  {
    Cell c;
    c.x0 = grid[i];
    c.x1 = grid[i + 1];
    c.ns = dataTimeAt(c.x0 - left, map);
    // Past the last row's interval nothing more is emitted
    if(c.ns > double(m_span.loopNs))
    {
      c.ns = -1.;
      c.after = true;
    }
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
               {m_scratch.data(), info.width}, em.maxGap, &lookback))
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

double DataView::stripCellWidth()
{
  // A number of 4 digits, its sign and point: what a cell shows at most
  const QFontMetricsF fm{M::smallFont()};
  return std::ceil(fm.horizontalAdvance(QStringLiteral("-0.0000"))) + 6.;
}

bool DataView::stripShowsText(const TimeMap& map) const noexcept
{
  const int64_t rows = m_span.last - m_span.first + 1;
  if(rows <= 1 || m_span.dataNs <= 0 || !(map.pxPerNs > 0.))
    return true;
  const double rowPx = map.pxPerNs * double(m_span.dataNs) / double(rows - 1);
  return rowPx * double(maxRowsPerTextCell) >= stripCellWidth();
}

void DataView::stripEdges(
    double left, std::span<const double> grid, std::vector<double>& out, bool text) const
{
  out.clear();
  if(grid.size() < 2 || !text)
  {
    // Colour only: every tick, the data start among them
    out.assign(grid.begin(), grid.end());
    if(!text && out.size() >= 2 && left > out.front() && left < out.back())
      out.insert(std::upper_bound(out.begin(), out.end(), left), left);
    return;
  }
  // The step of the grid
  double s = std::numeric_limits<double>::infinity();
  for(std::size_t i = 0; i + 1 < grid.size(); i++)
    if(const double d = grid[i + 1] - grid[i]; d > 0.25)
      s = std::min(s, d);
  if(!ossia::safe_isfinite(s))
  {
    out.assign(grid.begin(), grid.end());
    return;
  }
  // Every n-th tick, counted from the one at the data start, so that no cell
  // is narrower than the text it shows: zooming in then never hides a text
  // that was shown. n is the same for every part painted at this scale.
  const double minimum = stripCellWidth();
  int64_t n = 1;
  while(double(n) * s < minimum - 0.5 && n < (int64_t(1) << 40))
    n *= 2;
  const double step = double(n) * s;
  const double ref = grid.front() + s * std::round((left - grid.front()) / s);
  out.reserve(grid.size() / std::size_t(n) + 4);
  for(double x : grid)
  {
    const auto k = std::llround((x - ref) / s);
    if(k % n == 0)
      out.push_back(x);
  }
  // A tick before and after the grid: the cells over its ends
  const double first = ref + std::floor((grid.front() - ref) / step + 1e-9) * step;
  const double last = ref + std::ceil((grid.back() - ref) / step - 1e-9) * step;
  if(out.empty() || out.front() > first + 0.5)
    out.insert(out.begin(), first);
  if(out.back() < last - 0.5)
    out.push_back(last);

  // The first cell starts with the data, as wide as the others at least
  if(left > out.front() && left < out.back())
  {
    std::erase_if(out, [&](double x) { return x > left - 0.5 && x < left + minimum; });
    out.insert(std::upper_bound(out.begin(), out.end(), left), left);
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
  const double minimum = stripCellWidth();
  // Below the zoom threshold, thin cells of colour only: no text appears and
  // goes as the grid subdivides; above it, text in every cell
  const bool showText = stripShowsText(map);
  stripEdges(bounds.left(), grid, m_edges, showText);
  // A cell whose part right of the names is narrower than a cell: under them
  double textLeft = l.visible.left() + gutter;
  if(gutter > 0.)
    for(std::size_t i = 0; i + 1 < m_edges.size(); i++)
      if(m_edges[i] < textLeft && m_edges[i + 1] > textLeft
         && m_edges[i + 1] - textLeft < minimum)
        textLeft = m_edges[i + 1];
  const double covered = textLeft - l.visible.left();
  // The same text at every scale: what fits in the narrowest cell
  const double budget = minimum - 4.;

  // Hundreds of columns share a few hundred pixels: a row that adds no line
  // of pixels to those already painted is not drawn, nor its cells sampled
  const QTransform& toDevice = p.deviceTransform();
  double paintedTo = -std::numeric_limits<double>::infinity();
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
      const QRectF onDevice = toDevice.mapRect(row);
      if(std::round(onDevice.bottom()) <= paintedTo)
        continue;
      paintedTo = std::max(std::round(onDevice.bottom()), std::round(onDevice.top()) + 1.);
      stripCells(li, k, bounds.left(), m_edges, map, em, o.delta, m_cells);
      const bool numeric = lane.storage != Storage::Generic;
      float lo = 0.f, hi = 0.f;
      if(numeric && k < int(lane.series.size()))
      {
        lo = lane.series[k].d->lo;
        hi = lane.series[k].d->hi;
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
              text = arrow != 0 ? compact(std::abs(c.delta), fm, budget - arrowW)
                                : QStringLiteral("=");
            }
            else
            {
              bg = QColor(40, 40, 44);
              text = compact(c.value, fm, budget);
            }
          }
          else
          {
            const int idx = std::clamp(int((c.value - lo) / range * 255.f), 0, 255);
            bg = QColor::fromRgb(lut[idx]);
            text = compact(c.value, fm, budget);
          }
        }
        else if(!c.text.isEmpty())
        {
          bg = c.category >= 0 ? categoryColor(c.category) : hashedCategoryColor(c.text);
          const bool same = c.text == lastText;
          if(o.delta && same)
            bg = over(bg, 0.3);
          text = (o.delta && same) ? QString{}
                                   : fm.elidedText(c.text, Qt::ElideRight, budget);
          lastText = c.text;
        }
        else
        {
          // Nothing emitted there: missing, or before the data. A text column
          // of a streamed file is not known before it plays.
          if(c.ns >= 0. && !lane.unknown)
          {
            QColor hatch = M::textColor();
            hatch.setAlpha(60);
            p.fillRect(r.adjusted(0., 0.5, 0., -0.5), QBrush{hatch, Qt::BDiagPattern});
          }
          continue;
        }
        p.fillRect(r.adjusted(0., 0.5, 0., -0.5), bg);
        if(showText && textFits && !text.isEmpty() && tbox.width() > 0.)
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
        p.fillRect(QRectF{l.visible.left(), row.top(), covered, row.height()}, sep);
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
    const double gx = l.visible.left() + covered - 0.5;
    p.drawLine(QPointF{gx, l.body.top()}, QPointF{gx, l.body.bottom()});
  }
  (void)bounds;
}

std::pair<int64_t, int> DataView::rowsShown(const Layout& l, const Playhead& ph) const noexcept
{
  if(!hasRows())
    return {0, 0};
  const int count = int(std::ceil((l.body.bottom() - (l.body.top() + rowHeight)) / rowHeight)) + 1;
  if(l.rowsTop >= 0)
    return {l.rowsTop, std::max(0, count)};
  // Nothing played yet: from the first row, at the top
  if(ph.row < 0 && ph.lastRow < 0)
    return {m_span.first, std::max(0, count)};
  const int64_t anchor = ph.row >= 0 ? ph.row : ph.lastRow;
  const double above = l.nowY - (l.body.top() + rowHeight);
  const int64_t top = anchor - int64_t(std::floor(above / rowHeight));
  return {top, std::max(0, count)};
}

int DataView::rowsFullyShown(const Layout& l) const noexcept
{
  return std::max(0, int(std::floor((l.body.height() - rowHeight) / rowHeight + 1e-9)));
}

bool DataView::rowsCellAt(
    const Layout& l, const Playhead& ph, QPointF pos, int64_t& row, int& column) const
{
  if(l.shown != ViewMode::Rows || !hasRows() || !l.body.contains(pos))
    return false;
  const double y0 = l.body.top() + rowHeight;
  if(pos.y() < y0)
    return false;
  const int64_t r = rowsShown(l, ph).first + int64_t((pos.y() - y0) / rowHeight);
  if(r < m_span.first || r > m_span.last)
    return false;
  for(std::size_t i = 0; i < l.columns.size(); i++)
  {
    const auto& c = l.columns[i].rect;
    if(pos.x() >= c.left() && pos.x() < c.right())
    {
      row = r;
      column = int(i);
      return true;
    }
  }
  return false;
}

QRectF DataView::rowsCellRect(
    const Layout& l, const Playhead& ph, int64_t row, int column) const
{
  if(l.shown != ViewMode::Rows || column < 0 || column >= std::ssize(l.columns))
    return {};
  const double y0 = l.body.top() + rowHeight;
  const double y = y0 + double(row - rowsShown(l, ph).first) * rowHeight;
  if(y < y0 - 0.5 || y + rowHeight > l.body.bottom() + 0.5)
    return {};
  const auto& c = l.columns[column].rect;
  return QRectF{c.left(), y, c.width(), rowHeight};
}

std::pair<int, int> DataView::cellSource(std::size_t lane, int component) const noexcept
{
  if(lane >= m_lanes.size())
    return {-1, -1};
  const auto& l = m_lanes[lane];
  if(!l.members.empty())
    return {sourceColumn(l, component), -1};
  return {l.column, l.width > 1 ? component : -1};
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
          const auto& s = *lane.series[col.component].d;
          const double u
              = s.hi > s.lo ? std::clamp((double(v) - s.lo) / (double(s.hi) - s.lo), 0., 1.) : 1.;
          QColor bar = color(col.lane, col.component);
          bar.setAlpha(48);
          p.fillRect(QRectF{cell.left(), cell.top(), std::max(1., cell.width() * u), cell.height()}, bar);
          // Integers float32 does not hold: as stored, exactly
          if(const int64_t* e = r.exact(column, row); e && *e != missingInteger)
            text = QString::number(qint64(*e));
          else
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

  // The cells selected, the current one framed
  if(const auto& sel = l.selection; sel.col0 >= 0 && !l.columns.empty())
  {
    const auto& skin = score::Skin::instance();
    const int c0
        = std::clamp(std::min(sel.col0, sel.col1), 0, int(l.columns.size()) - 1);
    const int c1
        = std::clamp(std::max(sel.col0, sel.col1), 0, int(l.columns.size()) - 1);
    const int64_t r0 = std::min(sel.row0, sel.row1), r1 = std::max(sel.row0, sel.row1);
    const double sy0 = y0 + double(r0 - top) * rowHeight;
    const double sy1 = y0 + double(r1 - top + 1) * rowHeight;
    const QRectF area{
        l.columns[c0].rect.left() + 1., sy0,
        l.columns[c1].rect.right() - l.columns[c0].rect.left() - 1., sy1 - sy0};
    // The colour of what is selected in the score
    QColor fill = skin.Base2.color();
    fill.setAlpha(60);
    p.fillRect(area, fill);
    if(r1 > r0 || c1 > c0)
    {
      QColor edge = skin.Base2.color();
      edge.setAlpha(200);
      p.setPen(QPen{edge, 1.});
      p.setBrush(Qt::NoBrush);
      p.drawRect(area.adjusted(0.5, 0.5, -0.5, -0.5));
    }
    if(sel.col >= 0 && sel.col < std::ssize(l.columns))
    {
      const QRectF cur{
          l.columns[sel.col].rect.left() + 1., y0 + double(sel.row - top) * rowHeight,
          l.columns[sel.col].rect.width() - 1., rowHeight};
      p.setPen(QPen{skin.Light.main.brush.color(), 1.});
      p.setBrush(Qt::NoBrush);
      p.drawRect(cur.adjusted(0.5, 0.5, -0.5, -0.5));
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
        {
          const int64_t* e = r.exact(column, row);
          v = e && *e != missingInteger
                  ? QString::number(qint64(*e))
                  : viewNumber(r.numeric(column, row)[sourceComponent(lane, col.component)]);
        }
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
    else
    {
      stripEdges(bounds.left(), grid, local, stripShowsText(map));
      g = local;
    }
    std::vector<Cell> cells;
    stripCells(li, k, bounds.left(), g, map, em, false, cells);
    for(const auto& c : cells)
    {
      if(pos.x() < c.x0 || pos.x() >= c.x1)
        continue;
      if(c.ns < 0.)
        return (c.after ? viewTr("%1: after the data") : viewTr("%1: before the data"))
            .arg(name);
      if(lane.unknown)
        return viewTr("%1: loaded on playback").arg(name);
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
