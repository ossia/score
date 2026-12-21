#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace Device
{
/**
 * @brief Listeners called from any thread while one thread edits them.
 *
 * A device's values arrive on its own threads, or on the audio thread for a
 * value the engine sends, while the GUI connects and disconnects listeners.
 *
 * Calling is wait-free and does not allocate: a call loads the current list,
 * which is never modified once published, and calls each listener, counted in
 * one of two sets of counters while it does. Threads that call at the same
 * time mostly use different counters of a set, not to share a cache line.
 *
 * Connecting and disconnecting publish a new list (owner thread only). The
 * calls that may still see an older list are those already counted: once each
 * set has been seen at zero after the publication, none is running any more.
 * Old lists are freed then, and a disconnected listener may be destroyed.
 * The owner switches the set new calls use, so that the one it waits for only
 * drains; a call that read the set to use before a switch is counted at most
 * once in the other one.
 *
 * Nothing here blocks the calling threads. The owner can check for that point
 * without blocking (quiescent()) or wait for it (synchronize()), which only
 * lasts as long as the calls in flight.
 */
template <typename... Args>
class ListenerList
{
public:
  using function_type = void (*)(void*, Args...);
  struct Listener
  {
    void* object{};
    function_type function{};
    friend bool operator==(const Listener&, const Listener&) noexcept = default;
  };

  template <auto mem_fn, typename T>
  static Listener make(T& obj) noexcept
  {
    return {static_cast<void*>(&obj), [](void* o, Args... args) {
              (static_cast<T*>(o)->*mem_fn)(static_cast<Args>(args)...);
            }};
  }

  ListenerList() = default;
  ListenerList(const ListenerList&) = delete;
  ListenerList& operator=(const ListenerList&) = delete;
  ~ListenerList() { delete m_current.load(std::memory_order_relaxed); }

  //! Any thread.
  void operator()(Args... args) const
  {
    // Any counter is correct; this one is mostly not another thread's, as
    // their stacks are apart
    int here;
    const auto stripe = std::size_t(
        (reinterpret_cast<std::uintptr_t>(&here) >> 16) * 0x9E3779B97F4A7C15ull
        >> (64 - stripe_bits));
    auto& readers
        = m_readers[m_parity.load(std::memory_order_relaxed)][stripe].count;
    // The list is loaded after the count is visible to the owner, which reads
    // the counts after publishing: seq_cst on both sides (store then load).
    readers.fetch_add(1, std::memory_order_seq_cst);
    struct leave
    {
      std::atomic<uint32_t>& readers;
      // What the listeners did happens-before the owner reads zero
      ~leave() { readers.fetch_sub(1, std::memory_order_release); }
    } _{readers};

    if(const List* list = m_current.load(std::memory_order_seq_cst))
      for(const Listener& l : list->items)
        l.function(l.object, static_cast<Args>(args)...);
  }

  //! Owner thread. Whether there are listeners right now.
  bool empty() const noexcept { return !m_current.load(std::memory_order_relaxed); }

  //! Owner thread. Calls from now on reach the listener; false if it already did.
  bool connect(Listener l)
  {
    const List* cur = m_current.load(std::memory_order_relaxed);
    if(cur)
      for(const Listener& x : cur->items)
        if(x == l)
          return false;

    auto next = std::make_unique<List>();
    next->items.reserve((cur ? cur->items.size() : 0) + 1);
    if(cur)
      next->items = cur->items;
    next->items.push_back(l);
    publish(next.release());
    return true;
  }

  /**
   * Owner thread. Calls from now on do not reach the listener; calls in flight
   * may still be running it, until quiescent() or synchronize() say otherwise.
   * False if it was not connected.
   */
  bool disconnect(Listener l)
  {
    const List* cur = m_current.load(std::memory_order_relaxed);
    if(!cur)
      return false;
    // Not std::find: the MSVC STL takes a struct of two pointers with a
    // defaulted == for bitwise comparable, and its vectorized find only
    // accepts elements of 1, 2, 4 or 8 bytes
    auto it = cur->items.begin();
    while(it != cur->items.end() && !(*it == l))
      ++it;
    if(it == cur->items.end())
      return false;

    List* next{};
    if(cur->items.size() > 1)
    {
      next = new List;
      next->items.reserve(cur->items.size() - 1);
      next->items.insert(next->items.end(), cur->items.begin(), it);
      next->items.insert(next->items.end(), it + 1, cur->items.end());
    }
    publish(next);
    return true;
  }

  /**
   * Owner thread, never blocks. Whether every call that started before the
   * last connect / disconnect has returned. Frees the lists no call can see.
   */
  bool quiescent()
  {
    if(m_quiescent == m_published)
      return true;

    if(m_attempt != m_published)
    {
      // Zeroes seen before a publication say nothing of the calls after it
      m_attempt = m_published;
      m_seen = 0;
    }
    for(uint32_t p = 0; p < 2; p++)
      if(!(m_seen & (1u << p)) && idle(m_readers[p]))
        m_seen |= 1u << p;

    if(m_seen == 3)
    {
      m_quiescent = m_attempt;
      reclaim();
      return m_quiescent == m_published;
    }

    // New calls go to a counter already seen at zero: the other one drains
    if(m_seen == 1)
      m_parity.store(0, std::memory_order_relaxed);
    else if(m_seen == 2)
      m_parity.store(1, std::memory_order_relaxed);
    else
      m_parity.store(1 - m_parity.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return false;
  }

  /**
   * Owner thread. Waits until quiescent(): as long as the calls in flight
   * take. Must not be called from a listener, whose own call would never end.
   */
  void synchronize()
  {
    for(int i = 0; !quiescent(); i++)
    {
      if(i < 64)
        std::this_thread::yield();
      else
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
  }

private:
  struct List
  {
    std::vector<Listener> items;
  };

  void publish(List* next)
  {
    const List* prev = m_current.exchange(next, std::memory_order_seq_cst);
    ++m_published;
    if(prev)
      m_retired.push_back({m_published, std::unique_ptr<const List>(prev)});
    // Whatever earlier publications left behind may be freed by now
    quiescent();
  }

  void reclaim()
  {
    std::erase_if(m_retired, [q = m_quiescent](const auto& r) { return r.first <= q; });
  }

  struct alignas(64) Counter
  {
    std::atomic<uint32_t> count{0};
  };
  static constexpr int stripe_bits = 3;
  using Counters = Counter[1 << stripe_bits];

  static bool idle(const Counters& counters) noexcept
  {
    for(const Counter& c : counters)
      if(c.count.load(std::memory_order_seq_cst) != 0)
        return false;
    return true;
  }

  // Read by every call, written by the owner: apart from the counters
  alignas(64) std::atomic<const List*> m_current{nullptr};
  std::atomic<uint32_t> m_parity{0};
  mutable Counters m_readers[2];

  // Owner thread only
  uint64_t m_published{0};
  uint64_t m_quiescent{0};
  uint64_t m_attempt{0};
  uint32_t m_seen{0};
  std::vector<std::pair<uint64_t, std::unique_ptr<const List>>> m_retired;
};
}
