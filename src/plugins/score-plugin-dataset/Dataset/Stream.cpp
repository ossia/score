#include "Stream.hpp"

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QObject>

#include <algorithm>
#include <cstdint>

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
        break;
      case Storage::Ragged:
        b += int64_t(sizeof(uint64_t)) + 16 * int64_t(sizeof(float));
        break;
      case Storage::Generic:
        b += int64_t(sizeof(ossia::value));
        break;
    }
  }
  return std::max<int64_t>(b, 1);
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

  std::size_t numeric = 0, ragged = 0, generic = 0;
  for(const auto& c : schema.columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
        numeric = std::max<std::size_t>(numeric, c.offset + 1);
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
