#pragma once
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <libremidi/message.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>

namespace Protocols
{
// One input callback per opened port, one GUI consumer. Stop accepting events
// on overflow until the consumer has delivered the prefix and released held
// controls. In particular a lost release must not leave a modifier latched.
class MCUInput
{
public:
  static constexpr int capacity = 2048;
  static constexpr int batch = 64;

  bool push(const libremidi::message& msg)
  {
    if(m_overrun.load(std::memory_order_acquire))
      return false;
    if(msg.size() > 128)
      return false; // no MCU input command is this long
#if defined(OSSIA_FREESTANDING)
    const bool full = m_queue.size_approx() >= capacity;
    if(!full)
      m_queue.enqueue(libremidi::message{msg});
#else
    const bool full = !m_queue.try_enqueue(msg);
#endif
    if(full)
      m_overrun.store(true, std::memory_order_release);
    return schedule();
  }

  // Return true only if the caller owns the next wake-up. A producer racing
  // with a drain either joins this batch or schedules the following one.
  bool drain(auto&& receive, auto&& recover)
  {
    m_scheduled.exchange(false, std::memory_order_acq_rel);
    libremidi::message msg;
    for(int i = 0; i < batch; ++i)
    {
      const bool overflow = m_overrun.load(std::memory_order_acquire);
      if(!m_queue.try_dequeue(msg))
      {
        if(overflow)
        {
          recover();
          m_overrun.store(false, std::memory_order_release);
        }
        return false;
      }
      receive(msg);
    }
    return schedule();
  }

private:
  bool schedule() { return !m_scheduled.exchange(true, std::memory_order_acq_rel); }
  std::atomic_bool m_scheduled{}, m_overrun{};
#if defined(OSSIA_FREESTANDING)
  ossia::spsc_queue<libremidi::message> m_queue;
#else
  // Under TSan ossia substitutes ConcurrentQueue. Its default implicit index
  // covers only 32 blocks of 32 events, regardless of the initial block pool.
  struct InputTraits : moodycamel::ConcurrentQueueDefaultTraits
  {
    static constexpr std::size_t IMPLICIT_INITIAL_INDEX_SIZE = 128;
  };
  using Queue = ossia::spsc_queue<libremidi::message>;
  std::conditional_t<
      std::is_same_v<Queue, ossia::mpmc_queue<libremidi::message>>,
      moodycamel::ConcurrentQueue<libremidi::message, InputTraits>, Queue>
      m_queue{capacity};
#endif
};

// GUI -> network context. Only an independently replaceable display field can
// overwrite an earlier update. Commands, motor moves and handshakes are FIFO.
// Push an LCD text as whole cells: any other one is a command, which can reach
// the surface after a newer cell.
class MCUFeedback
{
  static constexpr int rings = 8, digits = 10, cells = 16;
  static constexpr int lcd = rings + digits;
  std::array<ossia::triple_buffer<libremidi::message>, lcd + cells> m_display;
  std::atomic_bool m_pending{};
  std::atomic_bool m_overrun{};
#if defined(OSSIA_FREESTANDING)
  ossia::spsc_queue<libremidi::message> m_commands;
#else
  ossia::spsc_queue<libremidi::message> m_commands{128};
#endif

  static int field(const libremidi::message& m)
  {
    if(m.size() == 3 && m[0] == 0xb0)
    {
      if(m[1] >= 0x30 && m[1] < 0x38)
        return m[1] - 0x30;
      if(m[1] >= 0x40 && m[1] < 0x4a)
        return rings + m[1] - 0x40;
    }
    if(m.size() == 15 && m[0] == 0xf0 && m[5] == 0x12 && m[6] < 112 && m[6] % 7 == 0)
      return lcd + m[6] / 7;
    return -1;
  }

public:
  bool push(libremidi::message&& msg)
  {
    const int index = field(msg);
    if(index >= 0)
      m_display[index].produce(std::move(msg));
#if defined(OSSIA_FREESTANDING)
    else if(m_commands.size_approx() < 128)
      m_commands.enqueue(std::move(msg));
    else
#else
    else if(!m_commands.try_enqueue(std::move(msg)))
#endif
      m_overrun.store(true, std::memory_order_release);
    return !m_pending.exchange(true, std::memory_order_acq_rel);
  }

  bool drain(auto&& send, auto&& recover)
  {
    m_pending.exchange(false, std::memory_order_acq_rel);
    libremidi::message msg;
    for(int i = 0; i < 128; ++i)
    {
      if(!m_commands.try_dequeue(msg))
        break;
      send(msg);
    }
    for(auto& field : m_display)
      if(field.consume(msg))
        send(msg);
    if(m_overrun.exchange(false, std::memory_order_acq_rel))
      recover();
    return m_commands.size_approx()
           && !m_pending.exchange(true, std::memory_order_acq_rel);
  }
};
}
