#include "Node.hpp"

#include <Dataset/GpuOutputs.hpp>
#include <Dataset/Groups.hpp>

#include <Dataset/Reader.hpp>
#include <Dataset/StreamWindow.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <cmath>
#include <cstdint>

#include <algorithm>
#include <limits>
#include <ranges>
#include <utility>

namespace Dataset
{
RawTime rawTimeFormat(const Recipe& r, std::span<const int64_t> times) noexcept
{
  RawTime f;
  // Rows at the rate: seconds, as floats
  if(r.timeColumn < 0 || atRate(r.order) || times.empty())
    return f;
  switch(r.timeUnit)
  {
    case TimeUnit::Milliseconds:
    case TimeUnit::EpochMilliseconds:
      f.nsPerUnit = 1e6;
      break;
    case TimeUnit::Microseconds:
    case TimeUnit::EpochMicroseconds:
      f.nsPerUnit = 1e3;
      break;
    case TimeUnit::Nanoseconds:
    case TimeUnit::EpochNanoseconds:
      f.nsPerUnit = 1.;
      break;
    case TimeUnit::SampleIndex:
      f.nsPerUnit = r.rate > 0. && ossia::safe_isfinite(r.rate) ? 1e9 / r.rate : 1e9;
      break;
    default:
      // Seconds; dates written as text: seconds since 1970
      f.nsPerUnit = 1e9;
      break;
  }
  constexpr double lo = std::numeric_limits<int32_t>::min();
  constexpr double hi = std::numeric_limits<int32_t>::max();
  if(f.nsPerUnit == std::floor(f.nsPerUnit))
  {
    // Exact: a whole number of nanoseconds per unit
    const auto u = int64_t(f.nsPerUnit);
    f.isInt = std::ranges::all_of(times, [u, lo, hi](int64_t t) {
      return t % u == 0 && double(t / u) >= lo && double(t / u) <= hi;
    });
  }
  else
  {
    // Sample indices: their times were rounded to the nanosecond
    f.isInt = std::ranges::all_of(times, [&](int64_t t) {
      const double q = double(t) / f.nsPerUnit;
      return std::abs(q - std::round(q)) < 1e-3 && q >= lo && q <= hi;
    });
  }
  return f;
}

using namespace Playback;
namespace
{
//! The first row of [first, last + 1) due at or after @p at, from @p guess:
//! the rows are due in their order, so in O(log) of the distance to the guess.
template <typename Due>
int64_t firstDueFrom(int64_t guess, int64_t first, int64_t last, int64_t at, Due due) noexcept
{
  const auto notYet = [&](int64_t row) { return due(row) < at; };
  const auto search = [&](int64_t lo, int64_t hi) {
    return *std::ranges::partition_point(std::views::iota(lo, hi), notYet);
  };
  guess = std::clamp(guess, first, last + 1);
  if(guess > first && !notYet(guess - 1))
  {
    // Earlier: due(b) >= at, the answer is in (b - step, b]
    int64_t b = guess - 1, step = 1;
    while(b - step >= first && !notYet(b - step))
    {
      b -= step;
      step *= 2;
    }
    return search(std::max(first, b - step + 1), b);
  }
  if(guess <= last && notYet(guess))
  {
    // Later: due(b) < at, the answer is in (b, b + step]
    int64_t b = guess, step = 1;
    while(b + step <= last && notYet(b + step))
    {
      b += step;
      step *= 2;
    }
    return search(b + 1, std::min(b + step, last + 1));
  }
  return guess;
}

bool allNaN(std::span<const float> v) noexcept
{
  for(float f : v)
    if(!ossia::safe_isnan(f))
      return false;
  return true;
}
}

dataset_node::dataset_node(
    TablePtr table, std::span<const NodeOutput> outputs, Timing timing, RowRange range,
    NodeParams params, float speed, bool loop, int bufferSize,
    std::shared_ptr<StreamWindow> window, Calendar calendar)
    : m_table{std::move(table)}
    , m_window{std::move(window)}
    , m_timing{timing}
    , m_params{params}
    , m_calendar{calendar}
    , m_loop{loop}
{
  set_speed(speed);
  m_inlets.push_back(&speed_in);
  m_inlets.push_back(&loop_in);
  m_inlets.push_back(&position_in);
  m_inlets.push_back(&max_gap_in);

  if(m_window)
    m_rows = m_window->rows();
  else if(m_table)
    m_rows = Rows{*m_table};
  m_rows.calendar = m_calendar;
  if(m_rows.columns)
    m_span = computeSpan(m_rows, range);

  // The values written in a buffer are on distinct frames: one per frame of
  // the largest buffer, whatever maxEventsPerTick, the loop and the controls
  // become while playing.
  const int64_t reserved = std::max(bufferSize, 1);

  uint32_t width = 1;
  m_outs.reserve(outputs.size());
  m_outlets.reserve(outputs.size());
  for(const auto& o : outputs)
  {
    Out out;
    out.port = std::make_unique<ossia::value_outlet>();
    out.kind = o.kind;
    if(o.kind == NodeOutput::Column)
    {
      if(m_rows.columns && o.column >= 0 && o.column < std::ssize(*m_rows.columns))
      {
        const auto& c = m_rows.column(o.column);
        out.column = o.column;
        width = std::max(width, c.width);
        if(c.storage == Storage::Numeric)
          out.width = c.width;
      }
    }
    else if(o.kind == NodeOutput::Group && m_rows.columns)
    {
      const int n = std::ssize(*m_rows.columns);
      bool ok = o.members.size() >= 2 && std::ssize(o.members) <= maxGroupMembers;
      for(int c : o.members)
        ok = ok && c >= 0 && c < n && m_rows.column(c).storage == Storage::Numeric
             && m_rows.column(c).width == 1;
      if(ok)
      {
        out.members = o.members;
        width = std::max(width, uint32_t(o.members.size()));
      }
    }
    // Sized here: running the node never allocates them
    out.lookback.resize(out.kind == NodeOutput::Group ? std::max<std::size_t>(out.members.size(), 1) : 1);
    (*out.port)->get_data().reserve(reserved);
    m_outlets.push_back(out.port.get());
    m_outs.push_back(std::move(out));
  }
  m_scratch.resize(std::max<uint32_t>(width, 4));

  // The cells of a row or flags value
  for(const auto& o : m_outs)
  {
    if(o.kind == NodeOutput::Column && o.column >= 0)
      m_cellColumns.push_back(o.column);
    else if(o.kind == NodeOutput::Group)
      m_cellColumns.insert(m_cellColumns.end(), o.members.begin(), o.members.end());
  }
  m_cellNames.reserve(m_cellColumns.size());
  m_flagNames.reserve(m_cellColumns.size());
  for(int c : m_cellColumns)
  {
    m_cellNames.push_back(m_rows.column(c).name);
    m_flagNames.emplace_back(m_cellNames.back());
  }
}

dataset_node::~dataset_node() = default;

std::string dataset_node::label() const noexcept
{
  return "Dataset";
}

void dataset_node::set_speed(float s) noexcept
{
  m_speedControl = (ossia::safe_isfinite(s) && s > 0.f) ? s : 0.f;
  m_speed = dataPerScore(m_speedControl, m_timeScale);
}

void dataset_node::set_time_scale(double ratio) noexcept
{
  m_timeScale = (ossia::safe_isfinite(ratio) && ratio > 0.) ? ratio : 1.;
  m_speed = dataPerScore(m_speedControl, m_timeScale);
}

void dataset_node::scrub(double position) noexcept
{
  m_scrubTarget = std::clamp(position, 0., 1.) * double(m_span.dataNs);
  m_scrubPending = true;
}

void dataset_node::begin_execution() noexcept
{
  m_controlsFrom = std::numeric_limits<int64_t>::min();
}

namespace
{
//! The values of a control inlet received for [lower, end) of the buffer, at
//! their sample, not before `start`.
template <typename F>
void forEachControl(
    const ossia::value_inlet& in, int64_t lower, int64_t end, int64_t start, F&& f)
{
  for(const auto& v : in->get_data())
    if(v.timestamp >= lower && v.timestamp < end)
      f(std::max<int64_t>(v.timestamp, start), v.value);
}

//! The first date of a forward request that falls on `frame` or after.
int64_t dateAtFrame(const ossia::token_request& t, double ratio, int64_t frame) noexcept
{
  int64_t lo = t.prev_date.impl, hi = t.date.impl;
  while(hi - lo > 1)
  {
    const int64_t mid = lo + (hi - lo) / 2;
    if(t.to_physical_time_in_tick(mid, ratio) >= frame)
      hi = mid;
    else
      lo = mid;
  }
  return hi;
}

bool position(const ossia::value& v, float& p) noexcept
{
  if(!v.valid())
    return false;
  p = ossia::convert<float>(v);
  return ossia::safe_isfinite(p) && p >= 0.f && p <= 1.f;
}
}

void dataset_node::applyControls(int64_t from, int64_t to) noexcept
{
  // The last of each, in the order of the samples; at one sample, the last
  // received
  constexpr int64_t none = std::numeric_limits<int64_t>::min();
  const auto latest = [&](const ossia::value_inlet& in, auto&& accept) {
    int64_t at = none;
    forEachControl(
        in, m_controlsFrom, m_controlsTo, m_tickStart,
        [&](int64_t f, const ossia::value& v) {
      if(f >= from && f <= to && f >= at && accept(v))
        at = f;
    });
    return at;
  };
  float speed{};
  if(latest(speed_in, [&](const ossia::value& v) {
       speed = ossia::convert<float>(v);
       return true;
     }) != none)
    set_speed(speed);
  bool loop{};
  if(latest(loop_in, [&](const ossia::value& v) {
       loop = ossia::convert<bool>(v);
       return true;
     }) != none)
    m_loop = loop;
  int gap{};
  if(latest(max_gap_in, [&](const ossia::value& v) {
       if(!v.valid())
         return false;
       gap = ossia::convert<int>(v);
       return true;
     }) != none)
    set_max_gap(gap);
  float p{};
  float accepted{};
  if(latest(position_in, [&](const ossia::value& v) {
       if(!position(v, p))
         return false;
       accepted = p;
       return true;
     }) != none)
    scrub(accepted);
}

int64_t dataset_node::nextControl(int64_t after) const noexcept
{
  int64_t next = m_controlsTo;
  const auto earliest = [&](const ossia::value_inlet& in, bool positions) {
    forEachControl(
        in, m_controlsFrom, m_controlsTo, m_tickStart,
        [&](int64_t f, const ossia::value& v) {
      float p;
      if(f > after && f < next && (!positions || position(v, p)))
        next = f;
    });
  };
  earliest(speed_in, false);
  earliest(loop_in, false);
  earliest(max_gap_in, false);
  earliest(position_in, true);
  return next;
}

void dataset_node::run(
    const ossia::token_request& t, ossia::exec_state_facade e) noexcept
{
  const auto [tick_start, len] = e.timings(t);
  m_tickStart = tick_start;
  m_tickLength = len;
  const int64_t tick_end = tick_start + std::max<int64_t>(len, 1);
  // The controls received for this request's samples; those received before
  // them that no request of this buffer took yet, on its first sample
  m_controlsTo = tick_end;

  const bool transport_jump
      = !m_started || t.start_discontinuous || t.prev_date != m_lastDate;
  m_lastDate = t.date;
  m_started = true;

  if(!m_rows.columns || m_span.empty())
  {
    applyControls(tick_start, tick_end - 1);
    m_controlsFrom = tick_end;
    return;
  }

  const double ratio = e.modelToSamples();
  const int64_t missesBefore = m_misses;
  m_tickFirst = m_tickLast = -1;

  // Forward, a control applies from its sample on: the request is played in
  // parts that start on each. Otherwise all of them apply at its start.
  int64_t frame = tick_start;
  int64_t prev = t.prev_date.impl;
  bool jump = transport_jump;
  for(;;)
  {
    int64_t next = tick_end;
    if(t.forward())
    {
      applyControls(frame, frame);
      next = nextControl(frame);
    }
    else
    {
      applyControls(tick_start, tick_end - 1);
    }
    const int64_t date = next < tick_end ? dateAtFrame(t, ratio, next) : t.date.impl;
    runSegment(t, ratio, prev, date, frame, next - 1, jump, next == tick_end);
    if(next >= tick_end)
      break;
    frame = next;
    prev = date;
    jump = false;
  }
  m_controlsFrom = tick_end;

  if(m_window && m_misses != missesBefore)
    m_window->miss(m_misses - missesBefore);

  if(m_tickFirst >= 0)
  {
    m_groupFirst = m_tickFirst;
    m_groupLast = m_tickLast;
  }
  const bool follows = m_timing == Timing::FollowsParent;
  const int64_t row = rowAt(m_rows, m_span, m_end);
  if(m_gpu)
    m_gpu->playhead.store(row >= m_span.first ? row : -1, std::memory_order_relaxed);
  shown.produce(Shown{
      .row = row >= m_span.first ? row : -1,
      .time = std::llround(m_end),
      .groupFirst = m_groupFirst,
      .groupLast = m_groupLast});
  m_repetition = (!follows && m_loop) ? m_loops : 0;
}

void dataset_node::runSegment(
    const ossia::token_request& t, double ratio, int64_t prev, int64_t date,
    int64_t frameLo, int64_t frameHi, bool transport_jump, bool last) noexcept
{
  m_frameLo = frameLo;
  m_frameHi = std::max(frameLo, frameHi);
  const bool scrubbed = std::exchange(m_scrubPending, false);
  const bool follows = m_timing == Timing::FollowsParent;
  const double flicks_per_ns
      = follows ? followsParentFlicksPerNs(m_span, t.parent_duration.impl)
                : internalFlicksPerNs(m_speedControl, m_timeScale);
  const int64_t loop_ns = m_span.loopNs;
  const bool looping = !follows && m_loop;

  // Data time at the start of the part. FollowsParent is a function of the
  // date; Internal maps the date from an anchor that a speed change moves.
  double from{};
  // Loop turned on past the end of the rows: they go on elsewhere
  bool wrapped = false;
  if(follows)
  {
    if(scrubbed)
      m_offset = m_scrubTarget - toData(prev, flicks_per_ns);
    else if(transport_jump)
      m_offset = 0.;
    from = toData(prev, flicks_per_ns) + m_offset;
  }
  else
  {
    // Each date maps to the data from the clock's anchor: a row due on a
    // tick boundary is in the tick that starts there, however long it plays.
    if(scrubbed)
    {
      m_clock.reset(prev, std::llround(m_scrubTarget), m_speed);
      m_cursorValid = false;
    }
    else if(transport_jump)
    {
      // As if it had played from date 0 at this speed
      m_clock.reset(0, 0, m_speed);
      m_loops = 0;
      m_cursorValid = false;
    }
    else if(m_clock.speed != m_speed)
    {
      m_clock.reanchorAtDate(prev, m_speed);
    }
    if(looping && !wrapLoops(prev))
    {
      m_cursorValid = false;
      wrapped = true;
    }
    from = m_clock.dataAt(prev);
  }
  const bool jump = transport_jump || scrubbed || wrapped;
  if(jump)
    m_groupFirst = m_groupLast = -1;
  m_jumpPending = jump && t.forward() && flicks_per_ns > 0.;
  m_jumpFrom = from;
  if(jump || t.backward())
    m_late = false;

  if(m_window)
  {
    double at = from;
    if(t.backward())
      at = toData(t.date.impl, flicks_per_ns) + (follows ? m_offset : 0.);
    const int dir = t.forward() ? 1 : t.backward() ? -1 : 0;
    // Rows per second of the timeline, for how far ahead to read
    const double rowsPerNs = m_span.dataNs > 0 ? double(m_span.last - m_span.first)
                                                     / double(m_span.dataNs)
                                               : 0.;
    const double rowsPerSecond
        = flicks_per_ns > 0. ? rowsPerNs * 705'600'000. / flicks_per_ns : 0.;
    StreamWindow::Request r;
    r.row = std::max(rowAt(m_rows, m_span, at), m_span.first);
    r.dir = dir;
    r.rowsPerSecond = rowsPerSecond;
    if(looping)
    {
      r.loopFirst = m_span.first;
      r.loopLast = m_span.last;
    }
    else
    {
      r.loopFirst = r.loopLast = -1;
    }
    m_window->update(r);
    m_rows = m_window->rows();
    m_rows.calendar = m_calendar;
  }

  int64_t rows = 0;
  double end = from;
  if(t.forward() && flicks_per_ns > 0.)
  {
    if(follows)
    {
      // The last row sits on the end of the parent: the tick that reaches it
      // plays it.
      const bool inclusive = last && m_offset == 0. && t.parent_duration.impl > 0
                             && t.date >= t.parent_duration;
      rows += playSegment(t, ratio, from, prev, date, inclusive, flicks_per_ns, jump);
      // From the date and not from + advance: the next tick starts exactly
      // where this one ends.
      end = toData(date, flicks_per_ns) + m_offset;
    }
    else
    {
      bool search = jump;
      // Each repetition starts in a later bucket than the one before
      // (skipLoops): at most one piece per frame, and one more.
      const int64_t maxPieces = m_frameHi - m_frameLo + 2;
      for(int64_t pieces = 0;; pieces++)
      {
        if(looping && loop_ns > 0 && !search && m_cursorValid
           && m_cursor == m_span.first)
          skipLoops(t, ratio, date);
        // The loop ends within the tick: its rows, then the next repetition's
        const bool wraps = looping && loop_ns > 0 && m_clock.dueFlick(loop_ns) < date;
        rows += playDue(t, ratio, prev, date, search);
        search = false;
        if(!wraps)
          break;
        if(pieces == maxPieces)
        {
          wrapLoops(date);
          m_cursorValid = false;
          break;
        }
        m_clock.shiftLoops(1, loop_ns);
        m_loops++;
        m_cursor = m_span.first;
      }
      end = m_clock.dataAt(date);
    }
  }
  else if(t.backward())
  {
    // No rows are played backwards: the state where the tick ends
    if(follows)
      from = toData(t.date.impl, flicks_per_ns) + m_offset;
    else
    {
      m_clock.reset(0, 0, m_speed);
      m_loops = 0;
      if(looping)
        wrapLoops(t.date.impl);
      from = m_clock.dataAt(t.date.impl);
    }
    end = from;
    m_lastTo = -1.;
    m_cursorValid = false;
    // The rows of the last forward tick are now ahead of the playhead
    m_groupFirst = m_groupLast = -1;
  }
  flushAll();

  // Jumped and no row played: the state there
  if(std::exchange(m_jumpPending, false))
    emitAt(from, frameLo, false);
  else if(rows == 0)
  {
    if(jump || t.backward())
      emitAt(from, frameLo, false);
    else if(m_late && lateRowRead(from))
      emitAt(from, frameLo, false);
    else if(m_params.interpolation != Interpolation::Step && t.forward())
      emitAt(from, frameLo, true);
  }
  m_end = end;
}

bool dataset_node::wrapLoops(int64_t date) noexcept
{
  const int64_t loop_ns = m_span.loopNs;
  if(loop_ns <= 0)
    return true;
  int64_t n = 0;
  if(m_clock.speed <= 0.)
  {
    // Stopped: the data time does not depend on the date, and no data time
    // is ever reached. Into the loop, by whole loops.
    n = int64_t(std::floor(m_clock.dataAt(date) / double(loop_ns)));
    m_clock.shiftLoops(n, loop_ns);
  }
  else
  {
    // Far away (a jump): estimated, then settled exactly below
    const double d = m_clock.dataAt(date) / double(loop_ns);
    if(d >= 2. || d < -1.)
    {
      const auto k = int64_t(std::floor(d));
      m_clock.shiftLoops(k, loop_ns);
      n += k;
    }
    for(int i = 0; i < 4 && m_clock.reached(date, loop_ns); i++)
    {
      m_clock.shiftLoops(1, loop_ns);
      n++;
    }
    for(int i = 0; i < 4 && !m_clock.reached(date, 0); i++)
    {
      m_clock.shiftLoops(-1, loop_ns);
      n--;
    }
  }
  if(n == 0)
    return true;
  m_loops += n;
  // Into the next repetition: its first row comes next, unless the date is
  // already past its start
  m_cursor = m_span.first;
  return n == 1 && m_clock.speed > 0. && m_clock.dueFlick(0) >= date;
}

int64_t dataset_node::frameAt(
    const ossia::token_request& t, double ratio, int64_t flicks) const noexcept
{
  return std::clamp<int64_t>(t.to_physical_time_in_tick(flicks, ratio), m_frameLo, m_frameHi);
}

int64_t dataset_node::bucketOf(int64_t frame) const noexcept
{
  return m_params.maxEventsPerTick > 0 ? (frame - m_tickStart) * m_params.maxEventsPerTick
                                             / std::max<int64_t>(m_tickLength, 1)
                                       : frame;
}

void dataset_node::skipLoops(
    const ossia::token_request& t, double ratio, int64_t date) noexcept
{
  const int64_t loop_ns = m_span.loopNs;
  const int64_t first = rowTime(m_rows, m_span, m_span.first);
  const auto start = [&](int64_t j) { return m_clock.dueFlick(first + j * loop_ns); };
  const int64_t s0 = start(0);
  if(s0 >= date)
    return;
  const int64_t bucket = bucketOf(frameAt(t, ratio, s0));
  const auto same = [&](int64_t j) {
    const int64_t f = start(j);
    return f < date && bucketOf(frameAt(t, ratio, f)) == bucket;
  };
  // The last repetition that starts in this bucket: those before it start
  // and end there, and the rows it plays there come after theirs.
  int64_t lo = 0, hi = -1;
  for(int64_t step = 1; step <= (int64_t(1) << 40); step *= 2)
  {
    if(!same(lo + step))
    {
      hi = lo + step;
      break;
    }
    lo += step;
  }
  if(hi < 0)
    return;
  while(hi - lo > 1)
  {
    const int64_t mid = lo + (hi - lo) / 2;
    if(same(mid))
      lo = mid;
    else
      hi = mid;
  }
  if(lo > 0)
  {
    m_clock.shiftLoops(lo, loop_ns);
    m_loops += lo;
  }
}

template <typename Due>
int64_t dataset_node::playRows(
    const ossia::token_request& t, double ratio, int64_t r, int64_t to,
    bool inclusive, Due due) noexcept
{
  const auto in = [&](int64_t flicks) {
    return flicks < to || (inclusive && flicks == to);
  };
  const auto frameOf = [&](int64_t row) { return frameAt(t, ratio, due(row)); };
  int64_t n = 0;
  while(r <= m_span.last)
  {
    const int64_t f0 = due(r);
    if(!in(f0))
      break;
    // The rows due in the bucket of this one: the last of them, found in
    // O(log) of their count. The times are sorted, so the buckets too.
    const int64_t bucket = bucketOf(frameAt(t, ratio, f0));
    // Jumped: the state where it lands first, unless this row replaces it
    if(std::exchange(m_jumpPending, false) && bucket != bucketOf(m_frameLo))
      emitAt(m_jumpFrom, m_frameLo, false);
    const auto same = [&](int64_t row) {
      const int64_t f = due(row);
      return in(f) && bucketOf(frameAt(t, ratio, f)) == bucket;
    };
    int64_t lo = r, hi = m_span.last + 1;
    for(int64_t step = 1; lo + step <= m_span.last; step *= 2)
    {
      if(!same(lo + step))
      {
        hi = lo + step;
        break;
      }
      lo += step;
    }
    while(hi - lo > 1)
    {
      const int64_t mid = lo + (hi - lo) / 2;
      if(same(mid))
        lo = mid;
      else
        hi = mid;
    }
    playBucket(r, lo, bucket, frameOf);
    n += lo - r + 1;
    r = lo + 1;
  }
  m_cursor = r;
  return n;
}

int64_t dataset_node::playDue(
    const ossia::token_request& t, double ratio, int64_t from, int64_t to,
    bool search) noexcept
{
  const Rows& table = m_rows;
  const auto due = [&](int64_t row) {
    m_lookups++;
    return m_clock.dueFlick(rowTime(table, m_span, row));
  };
  int64_t r = m_cursor;
  if(search || !m_cursorValid)
  {
    // Found in double, settled on the exact due dates
    r = firstDueFrom(
        lowerBound(table, m_span, m_clock.dataAt(from)), m_span.first, m_span.last, from,
        due);
    m_searches++;
  }
  const int64_t n = playRows(t, ratio, r, to, false, due);
  m_cursorValid = true;
  return n;
}

int64_t dataset_node::playSegment(
    const ossia::token_request& t, double ratio, double from, int64_t prev, int64_t date,
    bool inclusive, double flicksPerNs, bool search) noexcept
{
  const Rows& table = m_rows;
  // Each row is due on the flick nearest to its date: the ticks are told
  // apart in flicks, as Internal does, not in data time.
  const double offset = m_offset;
  const auto due = [&](int64_t row) {
    m_lookups++;
    return std::llround((double(rowTime(table, m_span, row)) - offset) * flicksPerNs);
  };
  int64_t r = m_cursor;
  if(search || from != m_lastTo)
  {
    r = firstDueFrom(lowerBound(table, m_span, from), m_span.first, m_span.last, prev, due);
    m_searches++;
  }
  const int64_t n = playRows(t, ratio, r, date, inclusive, due);
  m_lastTo = toData(date, flicksPerNs) + offset;
  return n;
}

bool dataset_node::anyMissing(int64_t row) const noexcept
{
  for(const auto& o : m_outs)
  {
    if(o.kind == NodeOutput::Column && o.column >= 0 && missing(m_rows, o.column, row))
      return true;
    if(o.kind == NodeOutput::Group)
      for(int k = 0; k < std::ssize(o.members); k++)
        if(missing(m_rows, o.members[k], row))
          return true;
  }
  return false;
}

template <typename FrameOf>
void dataset_node::playBucket(
    int64_t first, int64_t last, int64_t bucket, FrameOf frameOf) noexcept
{
  // Streamed: the rows that play must be loaded
  const auto loaded = [&](int64_t row) { return !m_window || m_rows.available(row); };
  if(!loaded(last))
  {
    m_misses += last - first + 1;
    m_late = true;
    return;
  }
  m_late = false;
  if(m_tickFirst < 0)
    m_tickFirst = first;
  m_tickLast = last;

  // Skip and Flag: the last row of the bucket whose cell is there
  const bool skip = m_params.missing == MissingPolicy::Skip
                    || m_params.missing == MissingPolicy::Flag;
  const int64_t lowest = std::max(first, last - maxBucketScan + 1);
  const auto lastWhere = [&](auto&& pred) -> int64_t {
    for(int64_t row = last; row >= lowest; row--)
      if(loaded(row) && pred(row))
        return row;
    return -1;
  };
  const auto pendAt = [&](Out& o, int64_t row) {
    if(row >= 0)
      pend(o, row, frameOf(row), bucket);
  };

  bool flags = false;
  for(auto& o : m_outs)
  {
    switch(o.kind)
    {
      case NodeOutput::Column:
        if(o.column < 0)
          break;
        if(!skip)
          pendAt(o, last);
        else
          pendAt(o, lastWhere([&](int64_t row) { return !missing(m_rows, o.column, row); }));
        break;
      case NodeOutput::Group:
        if(o.members.empty())
          break;
        if(!skip)
          pendAt(o, last);
        else
          pendAt(o, lastWhere([&](int64_t row) {
            for(int k = 0; k < std::ssize(o.members); k++)
              if(missing(m_rows, o.members[k], row))
                return false;
            return true;
          }));
        break;
      case NodeOutput::Row:
      case NodeOutput::Time:
      case NodeOutput::RowIndex:
        pendAt(o, last);
        break;
      case NodeOutput::Flags:
        flags = true;
        break;
    }
  }

  // The last row of the bucket where a cell played is missing
  if(flags)
  {
    const int64_t row = lastWhere([&](int64_t row) { return anyMissing(row); });
    for(auto& o : m_outs)
      if(o.kind == NodeOutput::Flags)
        pendAt(o, row);
  }
}

void dataset_node::pend(Out& o, int64_t row, int64_t frame, int64_t bucket) noexcept
{
  if(o.pending.row >= 0 && o.pending.bucket != bucket)
    flush(o);
  o.pending = {row, frame, bucket};
}

void dataset_node::flush(Out& o) noexcept
{
  const auto [row, frame, bucket] = std::exchange(o.pending, Pending{});
  if(row < 0)
    return;
  switch(o.kind)
  {
    case NodeOutput::Column:
      writeColumn(o, row, frame);
      break;
    case NodeOutput::Row:
      (*o.port)->write_value(rowValue(row), frame);
      break;
    case NodeOutput::Flags:
      (*o.port)->write_value(flagsValue(row), frame);
      break;
    case NodeOutput::Time:
      (*o.port)->write_value(timeValue(row), frame);
      break;
    case NodeOutput::RowIndex:
      (*o.port)->write_value(int(std::min<int64_t>(row, INT32_MAX)), frame);
      break;
    case NodeOutput::Group:
      writeGroup(o, row, frame);
      break;
  }
}

void dataset_node::writeGroup(Out& o, int64_t row, int64_t frame) noexcept
{
  for(int k = 0; k < std::ssize(o.members); k++)
  {
    const auto v = m_rows.numeric(o.members[k], row);
    if(!v.empty() && !ossia::safe_isnan(v[0]))
      m_scratch[k] = v[0];
    else if(!cell(
                 m_rows, m_span, o.members[k], row, m_params.missing, {&m_scratch[k], 1},
                 m_params.maxGap, lookback(o, k)))
      return;
  }
  writeVector(o, frame);
}

void dataset_node::writeVector(Out& o, int64_t frame) noexcept
{
  const float* v = m_scratch.data();
  switch(o.members.size())
  {
    case 2:
      (*o.port)->write_value(ossia::vec2f{v[0], v[1]}, frame);
      break;
    case 3:
      (*o.port)->write_value(ossia::vec3f{v[0], v[1], v[2]}, frame);
      break;
    case 4:
      (*o.port)->write_value(ossia::vec4f{v[0], v[1], v[2], v[3]}, frame);
      break;
    default: {
      // More than 4: a list, which allocates as the Row outlet's does
      if(o.members.size() <= std::size_t(maxVectorMembers))
        break;
      std::vector<ossia::value> l;
      l.reserve(o.members.size());
      for(std::size_t k = 0; k < o.members.size(); k++)
        l.emplace_back(v[k]);
      (*o.port)->write_value(std::move(l), frame);
      break;
    }
  }
}

int64_t dataset_node::scanned() const noexcept
{
  int64_t n = 0;
  for(const auto& o : m_outs)
    for(const auto& lb : o.lookback)
      n += lb.scanned;
  return n;
}

void dataset_node::flushAll() noexcept
{
  for(auto& o : m_outs)
    flush(o);
}

void dataset_node::writeNumeric(
    Out& o, std::span<const float> v, int64_t frame, int64_t row) noexcept
{
  const auto type = m_rows.column(o.column).type;
  // Integers float32 does not hold: as exact as a value can be
  if(row >= 0)
    if(const int64_t* e = m_rows.exact(o.column, row); e && *e != missingInteger)
    {
      (*o.port)->write_value(exactValue(*e, type), frame);
      return;
    }
  ossia::value val;
  if(type == ossia::val_type::INT)
  {
    const float r = std::nearbyint(v[0]);
    val = numericValue({&r, 1}, type);
  }
  else
  {
    val = numericValue(v, type);
  }
  if(val.valid())
    (*o.port)->write_value(std::move(val), frame);
}

void dataset_node::writeColumn(Out& o, int64_t row, int64_t frame) noexcept
{
  const Rows& table = m_rows;
  if(o.width > 0)
  {
    if(const auto v = table.numeric(o.column, row); !allNaN(v))
    {
      writeNumeric(o, v, frame, row);
      return;
    }
    // Missing: the policy decides, the row it holds exactly
    const std::span<float> out{m_scratch.data(), o.width};
    int64_t held{-1};
    if(cell(
           table, m_span, o.column, row, m_params.missing, out, m_params.maxGap,
           lookback(o), &held))
      writeNumeric(o, out, frame, held);
  }
  else if(
      const int64_t r
      = heldRow(table, m_span, o.column, row, m_params.missing, lookback(o));
      r >= 0)
  {
    (*o.port)->write_value(table.value(o.column, r), frame);
  }
}

void dataset_node::emitAt(double ns, int64_t frame, bool interpolatedOnly) noexcept
{
  const Rows& table = m_rows;
  const int64_t i = rowAt(table, m_span, ns);
  if(interpolatedOnly && (i < m_span.first || i >= m_span.last))
    return;
  if(m_window && i >= m_span.first && unavailable(i))
  {
    m_late = m_late || !interpolatedOnly;
    return;
  }
  if(!interpolatedOnly)
    m_late = false;

  for(auto& o : m_outs)
  {
    switch(o.kind)
    {
      case NodeOutput::Column: {
        if(o.column < 0)
          break;
        const auto& c = table.column(o.column);
        if(c.storage == Storage::Numeric)
        {
          if(interpolatedOnly && c.type == ossia::val_type::BOOL)
            break;
          // A row's cell, as a step or held: exact when the column has them
          const std::span<float> out{m_scratch.data(), c.width};
          int64_t copied{-1};
          if(sample(
                 table, m_span, o.column, ns, m_params.interpolation, m_params.missing,
                 out, m_params.maxGap, lookback(o), &copied))
            writeNumeric(o, out, frame, copied);
        }
        else if(!interpolatedOnly)
        {
          if(const int64_t r
             = heldRow(table, m_span, o.column, i, m_params.missing, lookback(o));
             r >= 0)
            (*o.port)->write_value(table.value(o.column, r), frame);
        }
        break;
      }
      case NodeOutput::Row:
        if(!interpolatedOnly && i >= m_span.first)
          (*o.port)->write_value(rowValue(i), frame);
        break;
      case NodeOutput::Group: {
        if(o.members.empty())
          break;
        bool ok = true;
        for(int k = 0; ok && k < std::ssize(o.members); k++)
          ok = sample(
              table, m_span, o.members[k], ns, m_params.interpolation, m_params.missing,
              {&m_scratch[k], 1}, m_params.maxGap, lookback(o, k));
        if(ok)
          writeVector(o, frame);
        break;
      }
      case NodeOutput::Time:
        if(!interpolatedOnly && i >= m_span.first)
          (*o.port)->write_value(timeValue(i), frame);
        break;
      case NodeOutput::RowIndex:
        if(!interpolatedOnly && i >= m_span.first)
          (*o.port)->write_value(int(std::min<int64_t>(i, INT32_MAX)), frame);
        break;
      case NodeOutput::Flags:
        break;
    }
  }
}

ossia::value dataset_node::timeValue(int64_t row) const noexcept
{
  if(m_params.timeOutput == TimeOutput::Raw)
  {
    if(m_rows.time.empty())
      return float(m_rows.rate > 0. ? double(row) / m_rows.rate : 0.);
    const double v = double(m_rows.time[row]) / m_params.rawNsPerUnit;
    if(m_params.rawInt)
      return int(std::llround(v));
    return float(v);
  }
  double ns{};
  if(!m_rows.time.empty())
  {
    // Dates far apart: their distance may not be an int64
    const int64_t origin = m_params.timeFromFirstRow ? m_rows.time[0] : 0;
    int64_t d{};
    ns = subOverflows(m_rows.time[row], origin, d)
             ? double(m_rows.time[row]) - double(origin)
             : double(d);
  }
  else if(m_rows.rate > 0.)
    ns = double(row) * 1e9 / m_rows.rate;
  return float(ns * (m_params.timeOutput == TimeOutput::Seconds ? 1e-9 : 1e-6));
}

ossia::value dataset_node::rowValue(int64_t row) const
{
  const Rows& table = m_rows;
  const std::size_t n = m_cellColumns.size();
  if(m_params.rowOutput == RowOutput::Map)
  {
    ossia::value_map_type m;
    m.reserve(n);
    for(std::size_t i = 0; i < n; i++)
      m.emplace_back(m_cellNames[i], table.value(m_cellColumns[i], row));
    return m;
  }

  std::vector<ossia::value> l;
  l.reserve(n);
  for(int c : m_cellColumns)
    l.push_back(table.value(c, row));
  return l;
}

ossia::value dataset_node::flagsValue(int64_t row) const
{
  std::vector<ossia::value> l;
  l.reserve(m_cellColumns.size());
  for(std::size_t i = 0; i < m_cellColumns.size(); i++)
    if(missing(m_rows, m_cellColumns[i], row))
      l.push_back(m_flagNames[i]);
  return l;
}

bool dataset_node::lateRowRead(double ns) const noexcept
{
  const int64_t i = rowAt(m_rows, m_span, ns);
  return i >= m_span.first && m_rows.available(i);
}

bool dataset_node::unavailable(int64_t row) noexcept
{
  if(m_rows.available(row))
    return false;
  m_misses++;
  return true;
}
}
