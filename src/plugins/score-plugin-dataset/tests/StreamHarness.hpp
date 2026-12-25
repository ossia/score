#pragma once
// Playing and comparing streamed tables, shared by the stream tests of the
// Dataset process and of the add-ons that stream their formats. Replaces
// operator new (AllocCounter.hpp): include it in one file of a test.

#include <score/graphics/Envelope.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <Dataset/Node.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/StreamWindow.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AllocCounter.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace Dataset::test
{
inline constexpr int64_t flicksPerSecond = 705'600'000;
inline constexpr int sampleRate = 48000;
inline constexpr int64_t flicksPerSample = flicksPerSecond / sampleRate;
inline constexpr int bufferSize = 512;
//! One row per millisecond: a row every 48 samples, exactly.
inline constexpr int64_t samplesPerRow = 48;

inline int64_t residentBytes()
{
#if defined(__linux__)
  FILE* f = std::fopen("/proc/self/statm", "r");
  if(!f)
    return -1;
  long size{}, resident{};
  const int n = std::fscanf(f, "%ld %ld", &size, &resident);
  std::fclose(f);
  return n == 2 ? int64_t(resident) * sysconf(_SC_PAGESIZE) : -1;
#else
  return -1;
#endif
}

inline double seconds(std::chrono::steady_clock::duration d)
{
  return std::chrono::duration<double>(d).count();
}

/// Running the node ///
struct Fixture
{
  ossia::execution_state st;
  Fixture()
  {
    st.sampleRate = sampleRate;
    st.bufferSize = bufferSize;
    st.modelToSamplesRatio = double(sampleRate) / flicksPerSecond;
    st.samplesToModelRatio = double(flicksPerSecond) / sampleRate;
  }
  static ossia::token_request tick(int64_t prevSample, int64_t dateSample)
  {
    return {
        ossia::time_value{prevSample * flicksPerSample},
        ossia::time_value{dateSample * flicksPerSample},
        // No parent duration: the rows play at their own pace, at the
        // samples their times give, whatever the ticks before
        ossia::time_value{0},
        ossia::time_value{0},
        1.,
        ossia::time_signature{4, 4},
        120.};
  }
  static void clear(dataset_node& n)
  {
    for(auto* o : n.root_outputs())
      o->target<ossia::value_port>()->clear();
  }
  void run(dataset_node& n, const ossia::token_request& t)
  {
    static_cast<ossia::graph_node&>(n).run(t, ossia::exec_state_facade{&st});
  }
  static const auto& out(dataset_node& n, int i)
  {
    return n.root_outputs()[i]->target<ossia::value_port>()->get_data();
  }
};

inline std::shared_ptr<dataset_node>
streamNode(std::shared_ptr<StreamWindow> w)
{
  const std::vector<NodeOutput> outs{{NodeOutput::Column, 0}, {NodeOutput::Column, 1}};
  return std::make_shared<dataset_node>(
      nullptr, outs, Timing::FollowsParent, RowRange{}, NodeParams{}, 1.f, false, bufferSize,
      std::move(w));
}

//! The row of the data that two outlet values come from; -1 when none.
using RowOf = int64_t (*)(const ossia::value& a, const ossia::value& b);

//! The rows a tick wrote: each must be the row whose time is its sample, with
//! both columns; on the first tick of a jump, @p jump, the row in force at
//! its first sample may come first, on that sample, and is not counted.
//! Returns how many, -1 on a mismatch.
inline int64_t checkTick(dataset_node& n, int64_t tickStart, RowOf rowOf, bool jump = false)
{
  const auto& a = Fixture::out(n, 0);
  const auto& b = Fixture::out(n, 1);
  if(a.size() != b.size())
    return -1;
  int64_t inForce = 0;
  for(std::size_t i = 0; i < a.size(); i++)
  {
    if(a[i].timestamp != b[i].timestamp)
      return -1;
    const int64_t r = rowOf(a[i].value, b[i].value);
    if(jump && i == 0 && a[i].timestamp == 0 && r >= 0 && r == tickStart / samplesPerRow
       && r * samplesPerRow != tickStart)
    {
      if(b[i].value.get_type() != ossia::val_type::INT)
        return -1;
      inForce = 1;
      continue;
    }
    if(r < 0 || r * samplesPerRow != tickStart + a[i].timestamp)
    {
      UNSCOPED_INFO(
          "row " << r << " at " << tickStart + a[i].timestamp << " instead of "
                 << r * samplesPerRow);
      return -1;
    }
    if(b[i].value.get_type() != ossia::val_type::INT)
      return -1;
  }
  return int64_t(a.size()) - inForce;
}

//! The rows of a tick from @p s, as they are in the data.
inline int64_t expectedRows(int64_t s)
{
  // Rows at samples [s, s + 512)
  return (s + bufferSize - 1) / samplesPerRow - (s + samplesPerRow - 1) / samplesPerRow + 1;
}

struct RunTimes
{
  std::vector<double> runs;
  void report(const char* what)
  {
    if(runs.empty())
      return;
    std::sort(runs.begin(), runs.end());
    std::printf(
        "%s: node.run over %zu ticks: median %.2f µs, p99 %.2f µs, max %.2f µs\n", what,
        runs.size(), runs[runs.size() / 2] * 1e6, runs[runs.size() * 99 / 100] * 1e6,
        runs.back() * 1e6);
  }
};

/**
 * Plays @p w, of @p rows rows 1 ms apart, through a node: from the start, at the pace of a 512-frame
 * buffer at 48 kHz, then after a jump to 90 % of the data. Every row is
 * checked at its sample; misses only right after the jump.
 */
inline void
playThrough(std::shared_ptr<StreamWindow> w, const char* what, int64_t rows, RowOf rowOf)
{
  auto n = streamNode(w);
  Fixture f;
  using clock = std::chrono::steady_clock;
  const auto period = std::chrono::microseconds(1'000'000 * bufferSize / sampleRate);

  // The window starts filling around the first row when it is made
  REQUIRE(waitForRow(*w, 0, 10000));

  RunTimes timing;
  timing.runs.reserve(400);
  int allocations = 0;
  int64_t s = 0;
  auto next = clock::now();
  // 4 s: across several chunks of 1024 rows
  for(int k = 0; k < 375; k++, s += bufferSize)
  {
    Fixture::clear(*n);
    const auto t = Fixture::tick(s, s + bufferSize);
    const auto t0 = clock::now();
    {
      alloc_counter::scope count;
      f.run(*n, t);
      allocations += count.allocations();
    }
    timing.runs.push_back(seconds(clock::now() - t0));
    REQUIRE(checkTick(*n, s, rowOf) == expectedRows(s));
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(allocations == 0);
  CHECK(n->misses() == 0);
  CHECK(w->misses() == 0);
  timing.report(what);

  // A jump to where nothing is loaded: no row is played until its chunk is
  const int64_t jumpRow = rows * 9 / 10 + 123;
  s = jumpRow * samplesPerRow + 7;
  int ticks = 0;
  bool recovered = false;
  next = clock::now();
  for(; ticks < 100 && !recovered; ticks++, s += bufferSize)
  {
    Fixture::clear(*n);
    // The first tick of the jump starts elsewhere than the last one ended
    f.run(*n, Fixture::tick(s, s + bufferSize));
    const auto played = checkTick(*n, s, rowOf, ticks == 0);
    REQUIRE(played >= 0);
    // Rows not loaded are skipped; those played are at their sample
    recovered = played == expectedRows(s);
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(recovered);
  CHECK(n->misses() > 0);
  std::printf(
      "%s: after a jump, %d tick(s) without rows, %lld rows missed, chunk filled %.2f ms "
      "after asked for\n",
      what, ticks - 1, (long long)n->misses(), double(w->lastLatencyNs()) * 1e-6);

  // And plays on without missing anything
  const int64_t missed = n->misses();
  allocations = 0;
  for(int k = 0; k < 100; k++, s += bufferSize)
  {
    Fixture::clear(*n);
    {
      alloc_counter::scope count;
      f.run(*n, Fixture::tick(s, s + bufferSize));
      allocations += count.allocations();
    }
    REQUIRE(checkTick(*n, s, rowOf) == expectedRows(s));
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(n->misses() == missed);
  CHECK(allocations == 0);
}

inline void requireSameColumns(const Table& stream, const Table& full)
{
  REQUIRE(stream.columns.size() == full.columns.size());
  for(std::size_t c = 0; c < full.columns.size(); c++)
  {
    const auto& a = stream.columns[c];
    const auto& b = full.columns[c];
    INFO("column " << b.name);
    CHECK(a.name == b.name);
    CHECK(a.unit == b.unit);
    CHECK(a.storage == b.storage);
    CHECK(a.type == b.type);
    CHECK(a.width == b.width);
    CHECK(a.offset == b.offset);
    CHECK(a.min == b.min);
    CHECK(a.max == b.max);
    CHECK(a.nonFinite == b.nonFinite);
    CHECK(std::abs(a.mean - b.mean) <= 1e-9 * std::max(1., std::abs(b.mean)));
    // Integers float32 does not hold, kept exactly in both
    CHECK((a.exact >= 0) == (b.exact >= 0));
  }
}

//! Rows read by ranges, of every size and place, are those of the full table.
inline void requireSameRows(const Stream& s, const Table& full)
{
  REQUIRE(s.schema.rows == full.rows);
  CHECK(s.schema.time.get() == full.time.get());
  Table chunk;
  const int64_t n = full.rows;
  const int64_t ranges[][2]{
      {0, std::min<int64_t>(n, 10)}, {0, n}, {n / 3, std::min<int64_t>(n - n / 3, 1500)},
      {n - 1, 1}, {std::max<int64_t>(0, n - 2049), std::min<int64_t>(n, 2049)}};
  for(auto [first, count] : ranges)
  {
    INFO("rows " << first << " + " << count);
    QString error;
    REQUIRE(s.source->read(first, count, chunk, error));
    REQUIRE(chunk.rows == count);
    for(int64_t r = 0; r < count; r++)
      for(std::size_t c = 0; c < full.columns.size(); c++)
      {
        const auto& info = full.columns[c];
        switch(info.storage)
        {
          case Storage::Numeric: {
            const auto x = chunk.numeric(c, r), y = full.numeric(c, first + r);
            REQUIRE(x.size() == y.size());
            REQUIRE(std::memcmp(x.data(), y.data(), x.size_bytes()) == 0);
            if(const int64_t* e = full.exact(c, first + r))
            {
              const int64_t* f = chunk.exact(c, r);
              REQUIRE(f);
              REQUIRE(*f == *e);
            }
            break;
          }
          case Storage::Ragged: {
            const auto x = chunk.list(c, r), y = full.list(c, first + r);
            REQUIRE(std::ranges::equal(x, y));
            break;
          }
          case Storage::Generic:
            REQUIRE(chunk.any(c, r) == full.any(c, first + r));
            break;
        }
      }
  }
}

//! The overview of the stream is the lowest and highest value of the full
//! table in each bucket, as a pyramid over all its rows gives them.
inline void requireOverview(const Stream& s, const Table& full)
{
  const auto& ov = s.overview;
  REQUIRE(ov.rows == full.rows);
  const int64_t B = ov.bucketRows;
  REQUIRE(ov.buckets() == (full.rows + B - 1) / B);
  for(std::size_t c = 0; c < full.columns.size(); c++)
  {
    const auto& info = full.columns[c];
    if(info.storage == Storage::Generic)
    {
      CHECK(ov.firstSeries[c] < 0);
      continue;
    }
    if(info.storage == Storage::Ragged)
    {
      // One series: the mean of the finite values of each list
      REQUIRE(ov.firstSeries[c] >= 0);
      const auto& series = ov.series[ov.firstSeries[c]];
      for(int64_t b = 0; b < ov.buckets(); b++)
      {
        bool any = false;
        float lo{}, hi{};
        for(int64_t r = b * B; r < std::min(full.rows, (b + 1) * B); r++)
        {
          double sum = 0.;
          int64_t n = 0;
          for(float f : full.list(c, r))
            if(ossia::safe_isfinite(f))
            {
              sum += f;
              n++;
            }
          if(n == 0)
            continue;
          const float mean = float(sum / double(n));
          lo = any ? std::min(lo, mean) : mean;
          hi = any ? std::max(hi, mean) : mean;
          any = true;
        }
        INFO("column " << info.name << ", bucket " << b);
        if(!any)
        {
          CHECK(ossia::safe_isnan(series.min[b]));
          continue;
        }
        REQUIRE(series.min[b] == lo);
        REQUIRE(series.max[b] == hi);
      }
      continue;
    }
    for(uint32_t k = 0; k < info.width; k++)
    {
      const auto& series = ov.series[ov.firstSeries[c] + k];
      score::MinMaxPyramid pyramid;
      pyramid.build(std::size_t(full.rows), [&](std::size_t r) {
        return full.numeric(c, int64_t(r))[k];
      });
      for(int64_t b = 0; b < ov.buckets(); b++)
      {
        const auto first = std::size_t(b * B);
        const auto last = std::size_t(std::min(full.rows, (b + 1) * B));
        bool any = false, all = true;
        float lo{}, hi{};
        for(auto r = first; r < last; r++)
        {
          const float v = full.numeric(c, int64_t(r))[k];
          if(!ossia::safe_isfinite(v))
          {
            all = false;
            continue;
          }
          lo = any ? std::min(lo, v) : v;
          hi = any ? std::max(hi, v) : v;
          any = true;
        }
        INFO("column " << info.name << "." << k << ", bucket " << b);
        if(!any)
        {
          CHECK(ossia::safe_isnan(series.min[b]));
          continue;
        }
        REQUIRE(series.min[b] == lo);
        REQUIRE(series.max[b] == hi);
        // Where nothing is missing, as a pyramid over all the rows has it
        if(all)
        {
          const auto [plo, phi] = pyramid.range(first, last);
          REQUIRE(series.min[b] == plo);
          REQUIRE(series.max[b] == phi);
        }
      }
    }
  }
}

template <typename F>
inline bool waitFor(F&& pred, int ms = 20000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}
}
