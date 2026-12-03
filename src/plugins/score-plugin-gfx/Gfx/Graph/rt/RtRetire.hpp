#pragma once
#include <Gfx/Graph/rt/RetireQueue.hpp>
#include <Gfx/Graph/rt/RtBuffer.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <type_traits>
#include <utility>
#include <vector>

namespace score::gfx
{
/**
 * @brief One retired object of any type with `destroy(const RtDevice&)`.
 *
 * The object is moved into a block of its own size and handed to its
 * destroy() until that has destroyed it: a destroy() that returns false kept
 * its handles (RtBuffer::destroy: the device cannot destroy them), and the
 * object stays. It is never copied, so the objects need not be copyable, and
 * no copy of their handles is ever left behind to be destroyed twice.
 */
class RtRetired
{
public:
  template <typename T>
    requires(!std::is_reference_v<T> && !std::is_same_v<std::remove_cv_t<T>, RtRetired>)
  explicit RtRetired(T&& object)
      : m_object{new T(std::move(object))}
      , m_run{[](void* o, const RtDevice* d) -> bool {
        T* typed = static_cast<T*>(o);
        if(d)
        {
          if constexpr(std::is_void_v<decltype(typed->destroy(*d))>)
            typed->destroy(*d);
          else if(!typed->destroy(*d))
            return false;
        }
        delete typed;
        return true;
      }}
  {
  }
  RtRetired(RtRetired&& other) noexcept
      : m_object{std::exchange(other.m_object, nullptr)}
      , m_run{other.m_run}
  {
  }
  RtRetired& operator=(RtRetired&& other) noexcept
  {
    if(this != &other)
    {
      reset();
      m_object = std::exchange(other.m_object, nullptr);
      m_run = other.m_run;
    }
    return *this;
  }
  RtRetired(const RtRetired&) = delete;
  RtRetired& operator=(const RtRetired&) = delete;
  // An object that was never handed to a device (the queue went away with
  // it: RetireQueueLeak) frees its own memory, not what its handles name.
  ~RtRetired() { reset(); }

  /// Destroys the object on @p d. False when its destroy() could not and
  /// kept the handles: the object is still here, for a device that can.
  [[nodiscard]] bool operator()(const RtDevice& d)
  {
    if(m_object && !m_run(m_object, &d))
      return false;
    m_object = nullptr;
    return true;
  }

private:
  void reset() noexcept
  {
    if(void* o = std::exchange(m_object, nullptr))
      m_run(o, nullptr);
  }

  void* m_object{};
  // With a device: destroys, and frees unless the object kept its handles
  // (false). Without one: frees.
  bool (*m_run)(void*, const RtDevice*){};
};

/**
 * @brief The retire queue of the native ray tracing objects of one QRhi.
 *
 * Holds, for each retired object, what destroys it: buffers, acceleration
 * structures, pipelines and descriptor pools go through the same queue, in
 * the order they were retired.
 *
 * One per QRhi (frame slots are per QRhi). Its owner calls beginFrame() where
 * the QRhi frame begins, with a number that changes every frame, and drain()
 * with the device idle (QRhi::finish()) before the QRhi goes away.
 *
 * An object the device given to beginFrame() or drain() cannot destroy (no
 * device, a missing entry point) is not lost: it stays in the queue, and the
 * next frame or drain tries again. A queue that goes away with such objects
 * reports them like any other it never destroyed (RetireQueueLeak).
 */
class RtRetireQueue
{
public:
  static constexpr int AllSlots = RetireQueue<int>::AllSlots;
  static constexpr int NoSlot = RetireQueue<int>::NoSlot;

  explicit RtRetireQueue(int frameSlots = 2)
      : m_queue{frameSlots}
  {
  }

  /// @p object is anything with `destroy(const RtDevice&)`; it is moved into
  /// the queue and the caller's is left empty.
  /// @param lastUsedSlot see RetireQueue::retire.
  template <typename T>
  void retire(T& object, int lastUsedSlot)
  {
    if(!object)
      return;
    m_queue.retire(RtRetired{std::move(object)}, lastUsedSlot);
    object = T{};
  }

  void beginFrame(const RtDevice& d, int slot, uint64_t frame)
  {
    // The frames an object waited for are over: one that could not be
    // destroyed waits for no slot any more.
    m_queue.beginFrame(slot, frame, [&](RtRetired&& object) {
      if(!object(d))
        m_queue.retire(std::move(object), NoSlot);
    });
  }

  void drain(const RtDevice& d)
  {
    // Put back once the queue is empty: drain() goes on for as long as
    // something is retired.
    std::vector<RtRetired> kept;
    m_queue.drain([&](RtRetired&& object) {
      if(!object(d))
        kept.push_back(std::move(object));
    });
    for(auto& object : kept)
      m_queue.retire(std::move(object), NoSlot);
  }

  std::size_t pending() const noexcept { return m_queue.pending(); }
  bool empty() const noexcept { return m_queue.empty(); }

private:
  RetireQueue<RtRetired> m_queue;
};
}

#endif
