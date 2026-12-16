#include "ValueRecorder.hpp"

#include <Process/Execution/TapLink.hpp>

#include <ossia/dataflow/value_port.hpp>

#include <cmath>

#include <algorithm>

namespace Recording
{
std::size_t valueTakeCapacity(std::size_t takes, std::size_t budget) noexcept
{
  if(takes == 0)
    return valueTakeMaxCapacity;
  const std::size_t share = budget / takes / sizeof(ValueTake::Event);
  if(share >= valueTakeSlots(valueTakeMaxCapacity))
    return valueTakeMaxCapacity;
  // The most values whose slots fit the share: one block, or blocks of 512
  std::size_t capacity = share > 0 ? std::bit_floor(std::min<std::size_t>(share, 1024)) - 1 : 0;
  if(share >= 1024)
    capacity = std::max<std::size_t>(capacity, 511 * (share / 512 - 1));
  return std::clamp(capacity, valueTakeMinCapacity, valueTakeMaxCapacity);
}

ValueTake::ValueTake(std::size_t capacity)
    : queue(std::max<std::size_t>(16, capacity))
{
}

ValueTake::~ValueTake() = default;

value_record_node::value_record_node(
    std::shared_ptr<ValueTake> take, std::shared_ptr<ossia::graph_node> clock)
    : m_take{std::move(take)}
    , m_clock{std::move(clock)}
{
  // From an address, only the values it receives, not the one it holds
  auto* in = new ossia::value_inlet;
  (*in)->is_event = true;
  m_inlets.push_back(in);
}

value_record_node::~value_record_node() = default;

void value_record_node::run(
    const ossia::token_request&, ossia::exec_state_facade e) noexcept
{
  auto& take = *m_take;
  const auto& values = m_inlets.front()->target<ossia::value_port>()->get_data();
  // Where a value is in a span, or outside of [0; length) when it is in
  // another span's. One dated before the tick's first span is at its start,
  // one after its last at its end.
  const auto at_of = [](const TakeSpan& span, const ossia::timed_value& v) -> int64_t {
    const int64_t at = int64_t(v.timestamp) - span.start;
    if(at < 0)
      return span.first ? 0 : -1;
    if(at >= span.length)
      return span.last ? span.length - 1 : span.length;
    return at;
  };
  m_clockRun.run(
      take, m_clock.get(), e.modelToSamples(),
      take.startOnFirstEvent.load(std::memory_order_relaxed), [&](const TakeSpan& span) {
    int64_t first = span.length;
    for(const auto& v : values)
      if(const int64_t at = at_of(span, v); at >= span.from)
        first = std::min(first, at);
    return first;
  }, [&](const TakeSpan& span) {
    for(const auto& v : values)
    {
      const int64_t at = at_of(span, v);
      if(at < span.from || at >= span.until)
        continue;
      if(take.queue.try_enqueue(ValueTake::Event{span.dateAt(at), v.value}))
      {
        take.lastEventDate.store(span.dateAt(at), std::memory_order_relaxed);
        take.events.fetch_add(1, std::memory_order_relaxed);
      }
      else
        take.droppedEvents.fetch_add(1, std::memory_order_relaxed);
    }
  }, [] { });
}
}
