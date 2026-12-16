#pragma once
#include <Recording/Engine/TakeClock.hpp>
#include <Recording/Engine/Take.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/network/value/value.hpp>

#include <score_plugin_recording_export.h>

#include <atomic>
#include <bit>
#include <cstdint>
#include <memory>

namespace Recording
{
//! The most values a value take holds between two drains of the session's
//! writer (every 5 ms): an address updated at 1 kHz fills it in 8 s of a
//! stalled writer. Its queue is allocated up front for every source; past it,
//! values are counted as dropped and the user is told. A number or a vector
//! is copied into it as is; a string or a list is copied with an allocation
//! of its own, on the execution thread.
inline constexpr std::size_t valueTakeMaxCapacity = 8192;
//! The fewest, however many addresses share the memory: one block of 256
//! slots, a slot spare. 255 values are 51 ms of a 5 kHz address between two
//! drains, or a writer late by a quarter of a second at 1 kHz.
inline constexpr std::size_t valueTakeMinCapacity = 255;

//! The slots the queue of a value take of `capacity` values allocates, as
//! moodycamel's ReaderWriterQueue (ossia::spsc_queue) makes them: one block of
//! the next power of two above `capacity`, or blocks of 512 slots.
constexpr std::size_t valueTakeSlots(std::size_t capacity) noexcept
{
  if(capacity < 1024)
    return std::bit_ceil(capacity + 1);
  return 512 * ((capacity + 1021) / 511);
}

/**
 * The values each of `takes` value takes holds when they share `budget`
 * bytes: as many as fit in an equal share, between valueTakeMinCapacity and
 * valueTakeMaxCapacity. Past the minimum, many addresses use more than the
 * budget: each keeps that many values.
 */
SCORE_PLUGIN_RECORDING_EXPORT
std::size_t valueTakeCapacity(std::size_t takes, std::size_t budget) noexcept;

/**
 * What a value recorder and its session share, as MidiTake: the values are
 * pushed with their date in the box into a queue the session drains.
 */
struct SCORE_PLUGIN_RECORDING_EXPORT ValueTake : TakeState
{
  struct Event
  {
    //! Date in the box, in flicks
    int64_t date{};
    ossia::value value;
  };

  explicit ValueTake(std::size_t capacity);
  ~ValueTake();

  // GUI thread -> audio thread
  std::atomic<bool> startOnFirstEvent{false};

  // Audio thread -> GUI thread
  std::atomic<int64_t> events{0};
  //! The date in the box of the last value recorded
  std::atomic<int64_t> lastEventDate{0};
  std::atomic<int64_t> droppedEvents{0};

  ossia::spsc_queue<Event> queue;
};

/**
 * Records the values reaching its inlet, each with its date in the box (see
 * audio_record_node for the clock and the start / stop rules). A value
 * without a timestamp is dated at the start of the tick it came in.
 */
class SCORE_PLUGIN_RECORDING_EXPORT value_record_node final : public ossia::graph_node
{
public:
  value_record_node(std::shared_ptr<ValueTake> take, std::shared_ptr<ossia::graph_node> clock);
  ~value_record_node() override;

  std::string label() const noexcept override { return "value recorder"; }
  void run(const ossia::token_request&, ossia::exec_state_facade e) noexcept override;

private:
  std::shared_ptr<ValueTake> m_take;
  std::shared_ptr<ossia::graph_node> m_clock;
  TakeClock m_clockRun;
};
}
