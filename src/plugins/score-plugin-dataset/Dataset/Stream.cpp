#include "Stream.hpp"

#include <Dataset/Reader.hpp>
#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QObject>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>

#if defined(_WIN32)
#if !defined(NOMINMAX)
#define NOMINMAX
#endif
#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif __has_include(<sys/mman.h>)
#include <sys/mman.h>
#endif

namespace Dataset
{
namespace
{
float lower(float a, float b) noexcept
{
  if(ossia::safe_isnan(a))
    return b;
  if(ossia::safe_isnan(b))
    return a;
  return std::min(a, b);
}

float higher(float a, float b) noexcept
{
  if(ossia::safe_isnan(a))
    return b;
  if(ossia::safe_isnan(b))
    return a;
  return std::max(a, b);
}
}

struct StreamStats::Acc
{
  Storage storage{};
  uint32_t width{1};
  float min{}, max{};
  double sum{};
  int64_t count{};
  int64_t nonFinite{};
  int64_t missing{};
  // Ragged: the list of the current row, for its mean
  double rowSum{};
  int64_t rowCount{};

  void add(float f) noexcept
  {
    if(!ossia::safe_isfinite(f))
    {
      nonFinite++;
      return;
    }
    if(count == 0)
      min = max = f;
    else
    {
      min = std::min(min, f);
      max = std::max(max, f);
    }
    sum += f;
    count++;
  }
};

StreamStats::StreamStats(std::span<const ColumnInfo> columns, int64_t maxBuckets)
{
  m_acc.resize(columns.size());
  m_firstSeries.assign(columns.size(), -1);
  // The columns past the most series drawn have no overview, only statistics
  int32_t series = 0;
  for(std::size_t i = 0; i < columns.size(); i++)
  {
    const auto& c = columns[i];
    m_acc[i].storage = c.storage;
    m_acc[i].width = std::max<uint32_t>(1, c.width);
    const int64_t n = c.storage == Storage::Numeric  ? int64_t(m_acc[i].width)
                      : c.storage == Storage::Ragged ? 1
                                                     : 0;
    if(n > 0 && series + n <= maxOverviewSeries)
    {
      m_firstSeries[i] = series;
      series += int32_t(n);
    }
  }
  // Every series shares one budget: a wide table gets coarser buckets
  const int64_t perBucket = std::max<int32_t>(series, 1) * 2 * 2 * int64_t(sizeof(float));
  m_maxBuckets = std::max<int64_t>(
      1, std::min(maxBuckets, std::max<int64_t>(16, overviewBudgetBytes / perBucket)));
  m_series.resize(series);
  for(auto& s : m_series)
  {
    s.min.reserve(2 * m_maxBuckets);
    s.max.reserve(2 * m_maxBuckets);
  }
  resizeMissing(m_bmin, series);
  resizeMissing(m_bmax, series);
}

StreamStats::~StreamStats() = default;

void StreamStats::number(std::size_t col, uint32_t k, float v) noexcept
{
  auto& a = m_acc[col];
  a.add(v);
  const int32_t s0 = m_firstSeries[col];
  if(s0 < 0)
    return;
  if(a.storage == Storage::Ragged)
  {
    if(ossia::safe_isfinite(v))
    {
      a.rowSum += v;
      a.rowCount++;
    }
    return;
  }
  if(ossia::safe_isfinite(v))
  {
    const auto s = std::size_t(s0 + int32_t(k));
    m_bmin[s] = lower(m_bmin[s], v);
    m_bmax[s] = higher(m_bmax[s], v);
  }
}

void StreamStats::missing(std::size_t col) noexcept
{
  m_acc[col].missing++;
}

void StreamStats::endRow() noexcept
{
  for(std::size_t i = 0; i < m_acc.size(); i++)
  {
    auto& a = m_acc[i];
    if(a.storage != Storage::Ragged || m_firstSeries[i] < 0)
      continue;
    if(a.rowCount > 0)
    {
      const float mean = float(a.rowSum / double(a.rowCount));
      const auto s = std::size_t(m_firstSeries[i]);
      m_bmin[s] = lower(m_bmin[s], mean);
      m_bmax[s] = higher(m_bmax[s], mean);
    }
    a.rowSum = 0.;
    a.rowCount = 0;
  }
  m_rows++;
  if(++m_inBucket == m_bucketRows)
  {
    flushBucket();
    if(int64_t(m_series.empty() ? 0 : m_series[0].min.size()) >= 2 * m_maxBuckets)
      halve();
  }
}

void StreamStats::flushBucket() noexcept
{
  for(std::size_t s = 0; s < m_series.size(); s++)
  {
    m_series[s].min.push_back(m_bmin[s]);
    m_series[s].max.push_back(m_bmax[s]);
    ossia::safe_set_nan(m_bmin[s]);
    ossia::safe_set_nan(m_bmax[s]);
  }
  m_inBucket = 0;
}

void StreamStats::halve() noexcept
{
  for(auto& s : m_series)
  {
    const std::size_t n = s.min.size() / 2;
    for(std::size_t i = 0; i < n; i++)
    {
      s.min[i] = lower(s.min[2 * i], s.min[2 * i + 1]);
      s.max[i] = higher(s.max[2 * i], s.max[2 * i + 1]);
    }
    s.min.resize(n);
    s.max.resize(n);
  }
  m_bucketRows *= 2;
}

void StreamStats::add(const Table& chunk)
{
  for(int64_t r = 0; r < chunk.rows; r++)
  {
    for(std::size_t c = 0; c < chunk.columns.size() && c < m_acc.size(); c++)
    {
      const auto& info = chunk.columns[c];
      switch(info.storage)
      {
        case Storage::Numeric: {
          const auto v = chunk.numeric(c, r);
          for(uint32_t k = 0; k < v.size(); k++)
            number(c, k, v[k]);
          break;
        }
        case Storage::Ragged:
          for(float f : chunk.list(c, r))
            number(c, 0, f);
          break;
        case Storage::Generic: {
          const auto& v = chunk.any(c, r);
          switch(v.get_type())
          {
            case ossia::val_type::NONE:
              missing(c);
              break;
            case ossia::val_type::FLOAT:
            case ossia::val_type::INT:
            case ossia::val_type::BOOL:
              number(c, 0, ossia::convert<float>(v));
              break;
            default:
              break;
          }
          break;
        }
      }
    }
    endRow();
  }
}

void StreamStats::finish(std::vector<ColumnInfo>& columns, Overview& overview)
{
  if(m_inBucket > 0)
    flushBucket();

  overview = {};
  overview.rows = m_rows;
  overview.bucketRows = m_bucketRows;
  overview.firstSeries.assign(columns.size(), -1);
  for(std::size_t i = 0; i < columns.size() && i < m_acc.size(); i++)
  {
    auto& c = columns[i];
    const auto& a = m_acc[i];
    // The values counted when the column turned out to be of another
    // storage than when it was given: a text cell in a column of numbers
    switch(c.storage)
    {
      case Storage::Numeric:
        c.nonFinite = a.nonFinite + a.missing * int64_t(c.width);
        break;
      case Storage::Ragged:
        c.nonFinite = a.nonFinite;
        break;
      case Storage::Generic:
        c.nonFinite = a.missing;
        break;
    }
    if(a.count > 0)
    {
      c.min = a.min;
      c.max = a.max;
      c.mean = a.sum / double(a.count);
    }
    else
    {
      c.min = c.max = 0.f;
      c.mean = 0.;
    }

    const int32_t s0 = m_firstSeries[i];
    const bool sameSeries
        = s0 >= 0
          && ((c.storage == Storage::Numeric && a.storage == Storage::Numeric
               && c.width == a.width)
              || (c.storage == Storage::Ragged && a.storage == Storage::Ragged));
    if(!sameSeries)
      continue;
    overview.firstSeries[i] = int32_t(overview.series.size());
    const int32_t n = c.storage == Storage::Numeric ? int32_t(c.width) : 1;
    for(int32_t k = 0; k < n; k++)
      overview.series.push_back(std::move(m_series[s0 + k]));
  }
  m_series.clear();
}

RowSource::~RowSource() = default;

int64_t Stream::rowBytes() const noexcept
{
  int64_t b = 0;
  for(const auto& c : schema.columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
        b += int64_t(c.width) * int64_t(sizeof(float));
        if(c.exact >= 0)
          b += int64_t(sizeof(int64_t));
        break;
      case Storage::Ragged:
        b += int64_t(sizeof(uint64_t)) + 16 * int64_t(sizeof(float));
        break;
      case Storage::Generic:
        b += int64_t(sizeof(ossia::value));
        break;
    }
  }
  return std::max<int64_t>(b + std::max<int64_t>(textBytes, 0), 1);
}

Rows Stream::rows(const Chunk* const* chunks, int count) const noexcept
{
  Rows r;
  r.columns = &schema.columns;
  r.rows = schema.rows;
  r.rate = schema.rate;
  r.time = schema.time.get();
  r.chunks = chunks;
  r.chunkCount = count;
  return r;
}

void assignOffsets(std::vector<ColumnInfo>& columns) noexcept
{
  uint32_t numeric = 0, ragged = 0, generic = 0;
  for(auto& c : columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
        c.offset = numeric++;
        break;
      case Storage::Ragged:
        c.offset = ragged++;
        c.width = 0;
        break;
      case Storage::Generic:
        c.offset = generic++;
        c.width = 0;
        break;
    }
  }
}

void prepareChunk(const Table& schema, int64_t count, Table& out)
{
  if(out.columns.size() != schema.columns.size())
    out.columns = schema.columns;
  out.rows = count;
  out.rate = schema.rate;

  std::size_t numeric = 0, ragged = 0, generic = 0, exact = 0;
  for(const auto& c : schema.columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
        numeric = std::max<std::size_t>(numeric, c.offset + 1);
        if(c.exact >= 0)
          exact = std::max<std::size_t>(exact, std::size_t(c.exact) + 1);
        break;
      case Storage::Ragged:
        ragged = std::max<std::size_t>(ragged, c.offset + 1);
        break;
      case Storage::Generic:
        generic = std::max<std::size_t>(generic, c.offset + 1);
        break;
    }
  }
  out.numericBlocks.resize(numeric);
  out.exactBlocks.resize(exact);
  out.ragged.resize(ragged);
  out.generic.resize(generic);

  for(const auto& c : schema.columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric: {
        auto& v = out.numericBlocks[c.offset].mut();
        v.clear();
        resizeMissing(v, std::size_t(count) * c.width);
        if(c.exact >= 0)
          out.exactBlocks[c.exact].mut().assign(std::size_t(count), missingInteger);
        break;
      }
      case Storage::Ragged: {
        auto& r = out.ragged[c.offset];
        r.values.mut().clear();
        r.offsets.mut().assign(std::size_t(count) + 1, 0);
        break;
      }
      case Storage::Generic: {
        auto& g = out.generic[c.offset].mut();
        g.clear();
        g.resize(std::size_t(count));
        break;
      }
    }
  }
}

namespace
{
//! Two blocks decoded alike: same storage and width for each column.
bool sameLayout(const Table& a, const Table& b) noexcept
{
  if(a.columns.size() != b.columns.size())
    return false;
  for(std::size_t i = 0; i < a.columns.size(); i++)
    if(a.columns[i].storage != b.columns[i].storage
       || a.columns[i].width != b.columns[i].width)
      return false;
  return true;
}
}

BlockRowSource::~BlockRowSource() = default;

TablePtr BlockRowSource::cached(std::size_t block, QString& error) const
{
  for(auto& c : m_cache)
    if(c.table && c.block == block)
      return c.table;
  auto t = decodeBlock(m_blocks[block], error);
  if(!t)
    return {};
  m_cache[m_next] = {block, t};
  m_next = (m_next + 1) % std::size(m_cache);
  return t;
}

TablePtr BlockRowSource::decodeRange(int64_t, int64_t, int64_t, QString&) const
{
  return {};
}

bool BlockRowSource::read(int64_t first, int64_t count, Table& out, QString& error) const
{
  if(m_starts.empty() || first < 0 || count < 0 || first + count > m_starts.back())
  {
    error = QObject::tr("Rows out of the file");
    return false;
  }
  prepareChunk(m_layout, count, out);

  std::lock_guard lock{m_mutex};
  int64_t row = first;
  while(row < first + count)
  {
    const auto b = std::size_t(
        std::upper_bound(m_starts.begin(), m_starts.end(), row) - m_starts.begin() - 1);
    const int64_t blockRows = m_starts[b + 1] - m_starts[b];
    const int64_t at0 = row - m_starts[b];
    const int64_t n = std::min(first + count - row, blockRows - at0);

    // A part of a block not decoded whole: alone, if the format can
    TablePtr t;
    bool ranged = false;
    if(n < blockRows
       && std::ranges::none_of(m_cache, [b](const Cached& c) { return c.table && c.block == b; }))
    {
      t = decodeRange(m_blocks[b], at0, n, error);
      ranged = bool(t);
      if(!t && !error.isEmpty())
        return false;
    }
    if(!t)
    {
      t = cached(b, error);
      if(!t)
        return false;
    }
    // A block decoded again is laid out as when the file was indexed, or the
    // file changed: its cells are not copied by the indexed layout
    const int64_t from = ranged ? 0 : at0;
    if(n <= 0 || t->rows != (ranged ? n : blockRows) || !sameLayout(m_layout, *t))
    {
      error = QObject::tr("The file changed since it was indexed");
      return false;
    }
    const int64_t at = row - first;
    for(std::size_t c = 0; c < m_layout.columns.size(); c++)
    {
      const auto& d = m_layout.columns[c];
      const auto& s = t->columns[c];
      switch(d.storage)
      {
        case Storage::Numeric: {
          const float* p = t->numericBlocks[s.offset].data() + from * s.width;
          std::copy_n(
              p, n * d.width, out.numericBlocks[d.offset].mut().data() + at * d.width);
          if(d.exact >= 0)
          {
            // A block of whole numbers float32 holds has none: they are its floats
            int64_t* e = out.exactBlocks[d.exact].mut().data() + at;
            if(s.exact >= 0)
              std::copy_n(t->exactBlocks[s.exact].data() + from, n, e);
            else
              for(int64_t r = 0; r < n; r++)
                e[r] = ossia::safe_isfinite(p[r]) ? int64_t(p[r]) : missingInteger;
          }
          break;
        }
        case Storage::Ragged: {
          const auto& sr = t->ragged[s.offset];
          auto& dr = out.ragged[d.offset];
          auto& values = dr.values.mut();
          auto& offsets = dr.offsets.mut();
          // Rows are copied in order: the offsets before `at` are set
          for(int64_t r = 0; r < n; r++)
          {
            const auto vb = sr.offsets[from + r], ve = sr.offsets[from + r + 1];
            values.insert(values.end(), sr.values.begin() + vb, sr.values.begin() + ve);
            offsets[at + r + 1] = values.size();
          }
          break;
        }
        case Storage::Generic: {
          const auto& sg = t->generic[s.offset];
          std::copy_n(sg.begin() + from, n, out.generic[d.offset].mut().begin() + at);
          break;
        }
      }
    }
    row += n;
  }
  return true;
}

StreamPtr BlockRowSource::index(
    std::shared_ptr<BlockRowSource> src, int64_t blocks, int64_t maxRows,
    int64_t totalRows, RowOrder order, Progress& progress, QString& error)
{
  if(!streamable(order))
  {
    error = orderNotStreamable();
    return {};
  }
  const int64_t limit = maxRows >= 0 ? maxRows : std::numeric_limits<int64_t>::max();
  auto s = std::make_shared<Stream>();
  auto& schema = s->schema;
  std::optional<StreamStats> stats;
  std::vector<int64_t> times;
  // Rows the file says it has: reserved up to the budget, more as they come.
  // The number is the file's: it stops the growth below, it never makes it.
  if(totalRows > 0)
    times.reserve(std::min(
        {totalRows, limit, detail::decodeLimit() / int64_t(sizeof(int64_t))}));
  std::vector<uint8_t> floats;
  //! Columns with exact integers in a block (Table::exactBlocks)
  std::vector<uint8_t> exact;
  //! Columns with, in a block without exact integers, a number past those
  //! that float32 holds
  std::vector<uint8_t> rounded;
  bool hasTime = false;

  int64_t rows = 0;
  const auto report = [&](int64_t b) {
    if(totalRows > 0)
      progress.set(std::min(rows, totalRows), totalRows);
    else
      progress.set(b, blocks);
  };
  report(0);
  for(int64_t b = 0; b < blocks && rows < limit; b++)
  {
    if(progress.cancelled())
    {
      error = QObject::tr("Cancelled");
      return {};
    }
    TablePtr t;
    {
      std::lock_guard lock{src->m_mutex};
      t = src->decodeBlock(b, error);
    }
    if(!t)
    {
      // A block past the budget: the file can still be read whole
      if(error.contains(QStringLiteral("memory budget")))
        error += QChar('\n')
                 + QObject::tr(
                     "Raise the memory budget in Settings > Data, or choose \"Load the "
                     "whole file anyway\".");
      return {};
    }
    if(t->rows <= 0)
      continue;
    if(rows + t->rows > limit)
    {
      // As read() does: the first rows of the file, before they are sorted
      error = QObject::tr("A row limit within a block of rows cannot be streamed");
      return {};
    }

    if(!stats)
    {
      schema.columns = t->columns;
      schema.rate = t->rate;
      floats.assign(t->columns.size(), 0);
      exact.assign(t->columns.size(), 0);
      rounded.assign(t->columns.size(), 0);
      stats.emplace(schema.columns);
      hasTime = !t->time.empty();
    }
    else if(!sameLayout(schema, *t) || hasTime != !t->time.empty())
    {
      error = QObject::tr("The blocks of rows of the file hold their columns differently");
      return {};
    }
    for(std::size_t c = 0; c < t->columns.size(); c++)
    {
      const auto ty = t->columns[c].type;
      auto& sc = schema.columns[c];
      if(ty == ossia::val_type::FLOAT && sc.storage == Storage::Numeric)
        floats[c] = 1;
      if(t->columns[c].exact >= 0)
        exact[c] = 1;
      else if(
          sc.storage == Storage::Numeric && ossia::safe_isfinite(t->columns[c].min)
          && ossia::safe_isfinite(t->columns[c].max)
          && std::max(std::abs(t->columns[c].min), std::abs(t->columns[c].max))
                 > float(int64_t(1) << 24))
        rounded[c] = 1;
      if(sc.storage == Storage::Generic && ty != sc.type)
        sc.type = ossia::val_type::NONE;
    }
    if(hasTime)
    {
      if(order == RowOrder::Sorted && !times.empty() && t->time.front() < times.back())
      {
        error = rowsNotInTimeOrder();
        return {};
      }
      // The times of every row: what a table may hold at most
      if(t->time.size() > std::size_t(detail::maxIndexedTimes()) - times.size())
      {
        error = detail::timesNotIndexed();
        return {};
      }
      const auto from = times.size();
      // Doubled, not past the rows the file says it has when they are as many
      // as these: an index of the rows it has, not twice them
      if(const auto need = from + t->time.size(); need > times.capacity())
      {
        auto grown = std::max(need, 2 * times.capacity());
        if(totalRows > 0 && std::size_t(totalRows) >= need)
          grown = std::min(grown, std::size_t(totalRows));
        times.reserve(grown);
      }
      times.insert(times.end(), t->time.begin(), t->time.end());
      // As stored, the times of a block play from where the blocks before
      // it end
      if(from > 0)
        playTimesInOrder(std::span{times}.subspan(from - 1));
    }
    stats->add(*t);
    src->m_blocks.push_back(b);
    src->m_starts.push_back(rows);
    rows += t->rows;
    report(b + 1);
  }
  src->m_starts.push_back(rows);
  if(rows == 0 && totalRows > 0 && limit > 0)
  {
    // Rows are only left out for want of a time
    error = QObject::tr("No cell of the time column is a time");
    return {};
  }

  schema.rows = rows;
  if(stats)
  {
    int32_t exactBlocks = 0;
    for(std::size_t c = 0; c < schema.columns.size(); c++)
    {
      auto& sc = schema.columns[c];
      if(floats[c] && sc.type == ossia::val_type::INT)
        sc.type = ossia::val_type::FLOAT;
      // Exact in every block that has them: read() takes the others' floats.
      // Not when those are not exact either (a value past int64 among them),
      // as when the file is read whole.
      sc.exact = exact[c] && !rounded[c] && sc.storage == Storage::Numeric && sc.width == 1 ? exactBlocks++ : -1;
    }
    stats->finish(schema.columns, s->overview);
  }
  if(hasTime)
    schema.time = std::move(times);
  src->m_layout.columns = schema.columns;
  src->m_layout.rate = schema.rate;
  s->source = std::move(src);
  if(totalRows > 0)
    progress.set(totalRows, totalRows);
  else
    progress.set(blocks, blocks);
  return s;
}

namespace detail
{
SCORE_PLUGIN_DATASET_EXPORT void releasePages(const void* ptr, std::size_t size) noexcept
{
  constexpr std::uintptr_t page = 4096;
  auto begin = reinterpret_cast<std::uintptr_t>(ptr);
  auto end = begin + size;
  // Whole pages only: those at the ends may hold bytes still in use
  begin = (begin + page - 1) / page * page;
  end = end / page * page;
  if(end <= begin)
    return;
#if defined(_WIN32)
  // Unlocking pages that are not locked takes them out of the working set
  VirtualUnlock(reinterpret_cast<void*>(begin), end - begin);
#elif defined(__linux__)
  ::madvise(reinterpret_cast<void*>(begin), end - begin, MADV_DONTNEED);
#elif __has_include(<sys/mman.h>) && defined(POSIX_MADV_DONTNEED)
  ::posix_madvise(reinterpret_cast<void*>(begin), end - begin, POSIX_MADV_DONTNEED);
#endif
}
}
}
