#pragma once
#include <Gfx/Graph/rt/RetireQueue.hpp>
#include <Gfx/Graph/rt/RtBuffer.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <type_traits>
#include <utility>

namespace score::gfx
{
/**
 * @brief One retired object of any type with `destroy(const RtDevice&)`.
 *
 * The object is moved into a block of its own size and handed to its
 * destroy() once. It is never copied, so the objects need not be copyable,
 * and no copy of their handles is ever left behind to be destroyed twice.
 */
class RtRetired
{
public:
  template <typename T>
    requires(!std::is_reference_v<T> && !std::is_same_v<std::remove_cv_t<T>, RtRetired>)
  explicit RtRetired(T&& object)
      : m_object{new T(std::move(object))}
      , m_run{[](void* o, const RtDevice* d) {
        T* typed = static_cast<T*>(o);
        if(d)
          typed->destroy(*d);
        delete typed;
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

  /// Destroys the object on @p d; once.
  void operator()(const RtDevice& d)
  {
    if(void* o = std::exchange(m_object, nullptr))
      m_run(o, &d);
  }

private:
  void reset() noexcept
  {
    if(void* o = std::exchange(m_object, nullptr))
      m_run(o, nullptr);
  }

  void* m_object{};
  void (*m_run)(void*, const RtDevice*){};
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
    m_queue.beginFrame(slot, frame, [&d](auto&& destroy) { destroy(d); });
  }

  void drain(const RtDevice& d)
  {
    m_queue.drain([&d](auto&& destroy) { destroy(d); });
  }

  std::size_t pending() const noexcept { return m_queue.pending(); }
  bool empty() const noexcept { return m_queue.empty(); }

private:
  RetireQueue<RtRetired> m_queue;
};
}

#endif
