#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace score::gfx
{
/**
 * @brief What a RetireQueue does when it goes away with objects still in it.
 *
 * The queue cannot destroy them itself: it has no device, and it does not
 * know whether the frames that used them have completed. Whoever owns it has
 * to drain() it first, with the device idle. Not doing so leaks every object
 * left, so it is reported: on stderr, and by an assertion in debug builds.
 * Tests replace the handler to observe it.
 */
struct RetireQueueLeak
{
  using Handler = void (*)(std::size_t pending);

  static void report(std::size_t pending)
  {
    std::fprintf(
        stderr,
        "score: a RetireQueue was destroyed with %zu object(s) it never destroyed; "
        "drain() it while the device is idle.\n",
        pending);
    assert(!"RetireQueue destroyed while not empty: drain() it first");
  }

  static inline Handler handler = &RetireQueueLeak::report;
};

/**
 * @brief Deferred destruction of GPU objects a node owns outside QRhi.
 *
 * QRhi never destroys a native object while a submitted frame may still use
 * it: a released resource goes into a queue with the frame slot it was last
 * used in, and is destroyed when that slot begins again, i.e. after the fence
 * of the frame that used it has been waited on (qrhivulkan.cpp,
 * executeDeferredReleases: `currentFrameSlot == e.lastActiveFrameSlot ||
 * e.lastActiveFrameSlot < 0`, called from prepareNewFrame). Acceleration
 * structures, ray tracing pipelines, buffers and image views created through
 * the native API need the same discipline, with the same clock.
 *
 * The owner calls beginFrame(rhi.currentFrameSlot(), frame, destroy) first
 * thing in every frame it records, swapchain or offscreen alike: both begin by
 * waiting for the slot's previous commands and both advance the slot when they
 * end. One queue per QRhi: frame slots are per QRhi, even for QRhis that share
 * a VkDevice.
 *
 * `frame` identifies the frame: a counter the owner increments where the
 * QRhi's frame begins. The slot alone does not: several users of one queue
 * each calling beginFrame in the same frame would otherwise each "begin" the
 * slot again, and the second call would destroy what the first user retired
 * in between, in the frame that still uses it. A call with the frame of the
 * previous call does nothing.
 *
 * T is whatever identifies the object to `destroy` (a handle, a small struct
 * of handles); it is moved in and handed back to the callable exactly once.
 */
template <typename T>
class RetireQueue
{
public:
  /// Last use unknown: wait until every frame slot has begun again.
  static constexpr int AllSlots = -2;
  /// Never used by a submitted frame: destroyed when the next frame begins,
  /// whatever its slot.
  static constexpr int NoSlot = -1;

  /// @param frameSlots frames in flight: QVK_FRAMES_IN_FLIGHT, 2 in QRhi.
  explicit RetireQueue(int frameSlots = 2) noexcept
      : m_slots{frameSlots < 1 ? 1 : (frameSlots > 32 ? 32 : frameSlots)}
  {
  }

  RetireQueue(const RetireQueue&) = delete;
  RetireQueue& operator=(const RetireQueue&) = delete;
  // The objects move to the new queue. Not assignable: that would drop
  // whatever the assigned-to queue holds.
  RetireQueue(RetireQueue&& other) noexcept
      : m_slots{other.m_slots}
      , m_entries{std::move(other.m_entries)}
      , m_current{}
      , m_frame{other.m_frame}
      , m_inFrame{other.m_inFrame}
  {
    other.m_entries.clear();
  }
  RetireQueue& operator=(RetireQueue&&) = delete;

  /// A queue is drained before it is destroyed; see RetireQueueLeak.
  ~RetireQueue()
  {
    if(!m_entries.empty() && RetireQueueLeak::handler)
      RetireQueueLeak::handler(m_entries.size());
  }

  int frameSlots() const noexcept { return m_slots; }
  std::size_t pending() const noexcept { return m_entries.size(); }
  bool empty() const noexcept { return m_entries.empty(); }

  /**
   * @param lastUsedSlot the frame slot of the last frame whose commands refer
   *        to the object: the current slot when it is replaced while a frame
   *        is being recorded. NoSlot when no submitted frame refers to it.
   *        AllSlots, or any other value that is not a slot of this queue,
   *        when the last use is unknown.
   */
  void retire(T object, int lastUsedSlot)
  {
    uint32_t mask = allSlotsMask();
    if(lastUsedSlot == NoSlot)
      mask = 0;
    else if(lastUsedSlot >= 0 && lastUsedSlot < m_slots)
      mask = uint32_t(1) << lastUsedSlot;
    m_entries.push_back(Entry{std::move(object), mask});
  }

  /**
   * Frame @p frame begins in frame slot @p slot: the frame that last used the
   * slot has completed. Destroys what was waiting for that slot only, in the
   * order it was retired. What is retired from inside @p destroy waits for a
   * later frame.
   *
   * @param frame any number that differs from the one of the previous frame.
   *        A second call for the same frame destroys nothing, whatever its
   *        slot: what was retired since the first is used by this frame.
   */
  template <typename Destroy>
  void beginFrame(int slot, uint64_t frame, Destroy&& destroy)
  {
    if(slot < 0 || slot >= m_slots)
      return;
    if(m_inFrame && m_frame == frame)
      return;
    m_inFrame = true;
    m_frame = frame;
    if(m_entries.empty())
      return;

    const uint32_t bit = uint32_t(1) << slot;
    // m_entries is emptied for what `destroy` retires; what stays is moved to
    // the front of the list it was in. The two lists trade places every
    // time, so neither is allocated again once it has grown.
    m_current.clear();
    m_current.swap(m_entries);

    std::size_t kept = 0;
    for(std::size_t i = 0; i < m_current.size(); i++)
    {
      Entry& e = m_current[i];
      e.waiting &= ~bit;
      if(e.waiting == 0)
        destroy(std::move(e.object));
      else
      {
        if(kept != i)
          m_current[kept] = std::move(e);
        kept++;
      }
    }
    m_current.erase(m_current.begin() + std::ptrdiff_t(kept), m_current.end());

    // m_entries now holds what `destroy` retired: after what was there before.
    for(auto& e : m_entries)
      m_current.push_back(std::move(e));
    m_entries.clear();
    m_entries.swap(m_current);
  }

  /**
   * The device is idle (QRhi::finish(), or the QRhi is going away): destroys
   * everything, including what @p destroy retires while it runs.
   */
  template <typename Destroy>
  void drain(Destroy&& destroy)
  {
    while(!m_entries.empty())
    {
      std::vector<Entry> current;
      current.swap(m_entries);
      for(auto& e : current)
        destroy(std::move(e.object));
    }
  }

private:
  struct Entry
  {
    T object;
    uint32_t waiting; // one bit per frame slot that still has to begin
  };

  uint32_t allSlotsMask() const noexcept
  {
    return m_slots >= 32 ? ~uint32_t(0) : ((uint32_t(1) << m_slots) - 1);
  }

  int m_slots;
  std::vector<Entry> m_entries;
  // beginFrame's working list; empty between calls.
  std::vector<Entry> m_current;
  // The frame of the last beginFrame, once there has been one.
  uint64_t m_frame{0};
  bool m_inFrame{false};
};
}
