#include "MidiRecorder.hpp"

#include <Process/Execution/TapLink.hpp>

#include <ossia/dataflow/midi_port.hpp>

#include <cmath>

#include <algorithm>

namespace Recording
{
namespace
{
//! Dates further apart than this between two ticks are a jump (flicks: 2 ms)
constexpr int64_t seek_tolerance = 1411200;
}
MidiTake::MidiTake(std::size_t capacity)
    : queue(std::max<std::size_t>(16, capacity))
{
}

MidiTake::~MidiTake() = default;

midi_record_node::midi_record_node(
    std::shared_ptr<MidiTake> take, std::shared_ptr<ossia::graph_node> clock)
    : m_take{std::move(take)}
    , m_clock{std::move(clock)}
{
  m_inlets.push_back(new ossia::midi_inlet);
}

midi_record_node::~midi_record_node() = default;

void midi_record_node::hold(const libremidi::ump& m) noexcept
{
  const auto n = noteEvent(m);
  if(!n || n->channel > 15 || n->pitch > 127)
    return;
  m_isHeld[n->channel][n->pitch] = n->on;
  if(n->on)
    m_held[n->channel][n->pitch] = m;
}

void midi_record_node::run(
    const ossia::token_request&, ossia::exec_state_facade e) noexcept
{
  auto& take = *m_take;
  const auto& messages = m_inlets.front()->target<ossia::midi_port>()->messages;
  // Asked again: what was held before is forgotten
  if(take.state.load(std::memory_order_acquire) == TakeState::Idle && m_heldPlaced)
  {
    m_heldPlaced = false;
    for(auto& c : m_isHeld)
      c.fill(false);
  }
  m_clockRun.run(
      take, m_clock.get(), e.modelToSamples(),
      take.startOnFirstEvent.load(std::memory_order_relaxed), [&](const TakeSpan& span) {
    int64_t first = span.length;
    for(const auto& m : messages)
    {
      const int64_t at = int64_t(m.timestamp) - span.start;
      if(at >= span.from && at < span.length)
        first = std::min(first, at);
    }
    return first;
  }, [&](const TakeSpan& span) {
    if(!m_heldPlaced)
    {
      // The take starts here: the keys held then are its first notes, from
      // its start (what came in this tick before it, too)
      m_heldPlaced = true;
      for(const auto& m : messages)
        if(int64_t(m.timestamp) < span.start + span.from)
          hold(m);
      const int64_t start = span.dateAt(span.from);
      for(int ch = 0; ch < 16; ch++)
        for(int p = 0; p < 128; p++)
          if(m_isHeld[ch][p])
          {
            if(take.queue.try_enqueue(MidiTake::Event{start, m_held[ch][p]}))
              take.events.fetch_add(1, std::memory_order_relaxed);
            else
              take.droppedEvents.fetch_add(1, std::memory_order_relaxed);
          }
    }
    for(const auto& m : messages)
    {
      const int64_t at = int64_t(m.timestamp) - span.start;
      if(at < span.from || at >= span.until)
        continue;
      if(take.queue.try_enqueue(MidiTake::Event{span.dateAt(at), m}))
        take.events.fetch_add(1, std::memory_order_relaxed);
      else
        take.droppedEvents.fetch_add(1, std::memory_order_relaxed);
    }
  }, [] { });
  // Still waiting: the keys held so far
  if(!m_heldPlaced && take.state.load(std::memory_order_acquire) <= TakeState::Waiting)
    for(const auto& m : messages)
      hold(m);
}
}
