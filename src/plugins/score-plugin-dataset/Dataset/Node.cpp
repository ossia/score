#include "Node.hpp"

#include <Dataset/StreamWindow.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <cmath>
#include <cstdint>

#include <algorithm>
#include <utility>

namespace Dataset
{
using namespace Playback;
namespace
{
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
    std::shared_ptr<StreamWindow> window)
    : m_table{std::move(table)}
    , m_window{std::move(window)}
    , m_timing{timing}
    , m_params{params}
    , m_loop{loop}
{
  set_speed(speed);
  m_inlets.push_back(&speed_in);
  m_inlets.push_back(&loop_in);
  m_inlets.push_back(&position_in);

  if(m_window)
    m_rows = m_window->rows();
  else if(m_table)
    m_rows = Rows{*m_table};
  if(m_rows.columns)
    m_span = computeSpan(m_rows, range);

  // One value per frame at most: enough room for a tick of dense data, so
  // that writing a tick of scalars does not allocate.
  int64_t reserved = std::clamp<int64_t>(bufferSize, 1, 1024);
  if(params.maxEventsPerTick > 0)
    reserved = std::min<int64_t>(reserved, params.maxEventsPerTick);
  if(!m_span.empty())
    reserved = std::min<int64_t>(reserved, m_span.last - m_span.first + 1);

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
      bool ok = o.count >= 2 && o.count <= 4;
      for(int k = 0; ok && k < o.count; k++)
        ok = o.members[k] >= 0 && o.members[k] < n
             && m_rows.column(o.members[k]).storage == Storage::Numeric
             && m_rows.column(o.members[k]).width == 1;
      if(ok)
      {
        out.members = o.members;
        out.count = o.count;
      }
    }
    (*out.port)->get_data().reserve(reserved);
    m_outlets.push_back(out.port.get());
    m_outs.push_back(std::move(out));
  }
  m_scratch.resize(std::max<uint32_t>(width, 4));
}

dataset_node::~dataset_node() = default;

std::string dataset_node::label() const noexcept
{
  return "Dataset";
}

void dataset_node::set_speed(float s) noexcept
{
  m_speed = (ossia::safe_isfinite(s) && s > 0.f) ? s : 0.f;
}

void dataset_node::scrub(double position) noexcept
{
  m_scrubTarget = std::clamp(position, 0., 1.) * double(m_span.dataNs);
  m_scrubPending = true;
}

void dataset_node::readControls() noexcept
{
  if(auto& d = speed_in->get_data(); !d.empty())
    set_speed(ossia::convert<float>(d.back().value));
  if(auto& d = loop_in->get_data(); !d.empty())
    m_loop = ossia::convert<bool>(d.back().value);
  for(auto& v : position_in->get_data())
  {
    if(!v.value.valid())
      continue;
    const float p = ossia::convert<float>(v.value);
    if(ossia::safe_isfinite(p) && p >= 0.f && p <= 1.f)
      scrub(p);
  }
}

void dataset_node::run(
    const ossia::token_request& t, ossia::exec_state_facade e) noexcept
{
  readControls();

  const bool scrubbed = std::exchange(m_scrubPending, false);
  const bool transport_jump
      = !m_started || t.start_discontinuous || t.prev_date != m_lastDate;
  m_lastDate = t.date;
  m_started = true;

  if(!m_rows.columns || m_span.empty())
    return;

  const auto [tick_start, len] = e.timings(t);
  m_tickStart = tick_start;
  m_tickLength = len;
  const double ratio = e.modelToSamples();
  const bool follows = m_timing == Timing::FollowsParent;
  const double flicks_per_ns
      = follows ? followsParentFlicksPerNs(m_span, t.parent_duration.impl)
                : internalFlicksPerNs(m_speed);
  const int64_t loop_ns = m_span.loopNs;
  const bool looping = !follows && m_loop;

  // Data time at the start of the tick. FollowsParent is a function of the
  // date; Internal maps the date from an anchor that a speed change moves.
  double from{};
  if(follows)
  {
    if(scrubbed)
      m_offset = m_scrubTarget - toData(t.prev_date.impl, flicks_per_ns);
    else if(transport_jump)
      m_offset = 0.;
    from = toData(t.prev_date.impl, flicks_per_ns) + m_offset;
  }
  else
  {
    // Each date maps to the data from the clock's anchor: a row due on a
    // tick boundary is in the tick that starts there, however long it plays.
    const int64_t prev = t.prev_date.impl;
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
    else if(m_clock.speed != double(m_speed))
    {
      m_clock.reanchorAtDate(prev, m_speed);
    }
    if(looping && !wrapLoops(prev))
      m_cursorValid = false;
    from = m_clock.dataAt(prev);
  }
  const bool jump = transport_jump || scrubbed;
  if(jump)
    m_groupFirst = m_groupLast = -1;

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
  }
  const int64_t missesBefore = m_misses;
  m_tickFirst = m_tickLast = -1;

  int64_t rows = 0;
  double end = from;
  if(t.forward() && flicks_per_ns > 0.)
  {
    if(follows)
    {
      // From the date and not from + advance: the next tick starts exactly
      // where this one ends.
      const double to = toData(t.date.impl, flicks_per_ns) + m_offset;
      // The last row sits on the end of the parent: the tick that reaches it
      // plays it.
      const bool inclusive
          = m_offset == 0. && t.parent_duration.impl > 0 && t.date >= t.parent_duration;
      rows += playSegment(
          t, ratio, from, to, inclusive, double(t.prev_date.impl), flicks_per_ns, jump);
      end = to;
    }
    else
    {
      const int64_t prev = t.prev_date.impl;
      const int64_t date = t.date.impl;
      bool search = jump;
      for(int pieces = 0;; pieces++)
      {
        // The loop ends within the tick: its rows, then the next repetition's
        const bool wraps = looping && loop_ns > 0 && m_clock.dueFlick(loop_ns) < date;
        rows += playDue(t, ratio, prev, date, search);
        search = false;
        if(!wraps)
          break;
        if(pieces == 16)
        {
          // A loop much shorter than a tick: the rest is not played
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

  if(rows == 0)
  {
    if(jump || t.backward())
      emitAt(from, tick_start, false);
    else if(m_params.interpolation != Interpolation::Step && t.forward())
      emitAt(from, tick_start, true);
  }

  if(m_window && m_misses != missesBefore)
    m_window->miss(m_misses - missesBefore);

  if(m_tickFirst >= 0)
  {
    m_groupFirst = m_tickFirst;
    m_groupLast = m_tickLast;
  }
  const int64_t row = rowAt(m_rows, m_span, end);
  shown.produce(Shown{
      .row = row >= m_span.first ? row : -1,
      .time = std::llround(end),
      .groupFirst = m_groupFirst,
      .groupLast = m_groupLast});
  m_repetition = looping ? m_loops : 0;
}

bool dataset_node::wrapLoops(int64_t date) noexcept
{
  const int64_t loop_ns = m_span.loopNs;
  if(loop_ns <= 0)
    return true;
  int64_t n = 0;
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
  if(n == 0)
    return true;
  m_loops += n;
  // Into the next repetition: its first row comes next
  m_cursor = m_span.first;
  return n == 1;
}

int64_t dataset_node::playDue(
    const ossia::token_request& t, double ratio, int64_t from, int64_t to,
    bool search) noexcept
{
  const Rows& table = m_rows;
  const auto due = [&](int64_t row) {
    return m_clock.dueFlick(rowTime(table, m_span, row));
  };
  int64_t r = m_cursor;
  if(search || !m_cursorValid)
  {
    // Found in double, settled on the exact due dates
    r = lowerBound(table, m_span, m_clock.dataAt(from));
    while(r > m_span.first && due(r - 1) >= from)
      r--;
    while(r <= m_span.last && due(r) < from)
      r++;
    m_searches++;
  }

  const int64_t last_frame = m_tickStart + std::max<int64_t>(m_tickLength, 1) - 1;
  int64_t n = 0;
  for(; r <= m_span.last; ++r)
  {
    const int64_t flicks = due(r);
    if(flicks >= to)
      break;
    const int64_t frame = std::clamp<int64_t>(
        t.to_physical_time_in_tick(flicks, ratio), m_tickStart, last_frame);
    onRow(r, frame);
    n++;
  }
  m_cursor = r;
  m_cursorValid = true;
  return n;
}

int64_t dataset_node::playSegment(
    const ossia::token_request& t, double ratio, double from, double to, bool inclusive,
    double flicksAtFrom, double flicksPerNs, bool search) noexcept
{
  const Rows& table = m_rows;
  int64_t r = m_cursor;
  if(search || from != m_lastTo)
  {
    r = lowerBound(table, m_span, from);
    m_searches++;
  }

  const int64_t last_frame = m_tickStart + std::max<int64_t>(m_tickLength, 1) - 1;
  int64_t n = 0;
  for(; r <= m_span.last; ++r)
  {
    const double rt = double(rowTime(table, m_span, r));
    if(rt > to || (rt == to && !inclusive))
      break;
    const int64_t flicks = std::llround(flicksAtFrom + (rt - from) * flicksPerNs);
    const int64_t frame = std::clamp<int64_t>(
        t.to_physical_time_in_tick(flicks, ratio), m_tickStart, last_frame);
    onRow(r, frame);
    n++;
  }
  m_cursor = r;
  m_lastTo = to;
  return n;
}

void dataset_node::onRow(int64_t row, int64_t frame) noexcept
{
  const int64_t bucket = m_params.maxEventsPerTick > 0
                             ? (frame - m_tickStart) * m_params.maxEventsPerTick
                                   / std::max<int64_t>(m_tickLength, 1)
                             : frame;
  const bool skip = m_params.missing == MissingPolicy::Skip
                    || m_params.missing == MissingPolicy::Flag;
  if(m_window && unavailable(row))
    return;
  if(m_tickFirst < 0)
    m_tickFirst = row;
  m_tickLast = row;

  bool any_missing = false;
  for(auto& o : m_outs)
  {
    switch(o.kind)
    {
      case NodeOutput::Column:
        if(o.column < 0)
          break;
        if(missing(m_rows, o.column, row))
        {
          any_missing = true;
          if(skip)
            break;
        }
        pend(o, row, frame, bucket);
        break;
      case NodeOutput::Group: {
        if(o.count == 0)
          break;
        bool absent = false;
        for(int k = 0; k < o.count; k++)
          absent = absent || missing(m_rows, o.members[k], row);
        if(absent)
        {
          any_missing = true;
          if(skip)
            break;
        }
        pend(o, row, frame, bucket);
        break;
      }
      case NodeOutput::Row:
      case NodeOutput::Time:
      case NodeOutput::RowIndex:
        pend(o, row, frame, bucket);
        break;
      case NodeOutput::Flags:
        break;
    }
  }

  if(any_missing)
    for(auto& o : m_outs)
      if(o.kind == NodeOutput::Flags)
        pend(o, row, frame, bucket);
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
  for(int k = 0; k < o.count; k++)
  {
    const auto v = m_rows.numeric(o.members[k], row);
    if(!v.empty() && !ossia::safe_isnan(v[0]))
      m_scratch[k] = v[0];
    else if(!cell(m_rows, m_span, o.members[k], row, m_params.missing, {&m_scratch[k], 1}))
      return;
  }
  writeVector(o, frame);
}

void dataset_node::writeVector(Out& o, int64_t frame) noexcept
{
  const float* v = m_scratch.data();
  switch(o.count)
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
    default:
      break;
  }
}

void dataset_node::flushAll() noexcept
{
  for(auto& o : m_outs)
    flush(o);
}

void dataset_node::writeNumeric(Out& o, std::span<const float> v, int64_t frame) noexcept
{
  const auto type = m_rows.column(o.column).type;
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
      writeNumeric(o, v, frame);
      return;
    }
    // Missing: the policy decides
    const std::span<float> out{m_scratch.data(), o.width};
    if(cell(table, m_span, o.column, row, m_params.missing, out))
      writeNumeric(o, out, frame);
  }
  else if(
      const int64_t r = heldRow(table, m_span, o.column, row, m_params.missing); r >= 0)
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
    return;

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
          const std::span<float> out{m_scratch.data(), c.width};
          if(sample(
                 table, m_span, o.column, ns, m_params.interpolation, m_params.missing,
                 out))
            writeNumeric(o, out, frame);
        }
        else if(!interpolatedOnly)
        {
          if(const int64_t r = heldRow(table, m_span, o.column, i, m_params.missing);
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
        if(o.count == 0)
          break;
        bool ok = true;
        for(int k = 0; ok && k < o.count; k++)
          ok = sample(
              table, m_span, o.members[k], ns, m_params.interpolation, m_params.missing,
              {&m_scratch[k], 1});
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

float dataset_node::timeValue(int64_t row) const noexcept
{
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
  if(m_params.rowOutput == RowOutput::Map)
  {
    ossia::value_map_type m;
    m.reserve(m_outs.size() + 3);
    for(const auto& o : m_outs)
    {
      if(o.kind == NodeOutput::Column && o.column >= 0)
        m.emplace_back(table.column(o.column).name, table.value(o.column, row));
      else if(o.kind == NodeOutput::Group)
        for(int k = 0; k < o.count; k++)
          m.emplace_back(
              table.column(o.members[k]).name, table.value(o.members[k], row));
    }
    return m;
  }

  std::vector<ossia::value> l;
  l.reserve(m_outs.size() + 3);
  for(const auto& o : m_outs)
  {
    if(o.kind == NodeOutput::Column && o.column >= 0)
      l.push_back(table.value(o.column, row));
    else if(o.kind == NodeOutput::Group)
      for(int k = 0; k < o.count; k++)
        l.push_back(table.value(o.members[k], row));
  }
  return l;
}

ossia::value dataset_node::flagsValue(int64_t row) const
{
  std::vector<ossia::value> l;
  for(const auto& o : m_outs)
  {
    if(o.kind == NodeOutput::Column && o.column >= 0 && missing(m_rows, o.column, row))
      l.emplace_back(m_rows.column(o.column).name);
    else if(o.kind == NodeOutput::Group)
      for(int k = 0; k < o.count; k++)
        if(missing(m_rows, o.members[k], row))
          l.emplace_back(m_rows.column(o.members[k]).name);
  }
  return l;
}

bool dataset_node::unavailable(int64_t row) noexcept
{
  if(m_rows.available(row))
    return false;
  m_misses++;
  return true;
}
}
