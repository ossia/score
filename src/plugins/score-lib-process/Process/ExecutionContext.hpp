#pragma once
#include <Process/ExecutionCommand.hpp>
#include <Process/TimeValue.hpp>

#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/editor/scenario/time_value.hpp>

#include <score_lib_process_export.h>

#include <atomic>
#include <memory>
#include <vector>
#include <utility>
namespace ossia
{
class graph_node;
class graph_interface;
struct execution_state;

#if __cplusplus > 201703L
// TODO moveme
static const constexpr struct disable_init_key_t
{
} disable_init;
struct disable_init_t
{
  disable_init_t(disable_init_key_t) { }
  disable_init_t() = delete;
  disable_init_t(const disable_init_t&) = delete;
  disable_init_t(disable_init_t&&) = delete;
  disable_init_t& operator=(const disable_init_t&) = delete;
  disable_init_t& operator=(disable_init_t&&) = delete;
};
#endif

namespace net
{
class node_base;
}
}
namespace score
{
struct DocumentContext;
template <typename T, typename U, typename V>
class GenericComponentFactoryList;
}
namespace State
{
struct Address;
}
namespace Process
{
class ProcessModel;
}
namespace Execution
{
class TapLink;
class TelemetryInterface;
}
namespace Execution
{
struct Transaction;
class ProcessComponent;
class ProcessComponentFactory;
class ProcessComponentFactoryList;
struct SetupContext;
namespace Settings
{
class Model;
}

using time_function = smallfun::function<ossia::time_value(const TimeVal&)>;
using reverse_time_function = smallfun::function<TimeVal(const ossia::time_value&)>;

// ossia::spsc_queue is moodycamel::ReaderWriterQueue, except under TSan where
// ossia swaps in ConcurrentQueue (TSan does not model its standalone fences)
// and does not include readerwriterqueue.h at all.
struct ExecutionCommandQueue : private ossia::spsc_queue<ExecutionCommand>
{
  using base_type = ossia::spsc_queue<ExecutionCommand>;

public:
  using base_type::base_type;
  template <typename... Args>
  inline auto enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
    if(m_kept)
    {
      m_kept->emplace_back(std::forward<Args>(args)...);
      return true;
    }
    return base_type::enqueue(std::forward<Args>(args)...);
  }

  //! UI thread: until its end, what is enqueued is kept instead, to be enqueued later.
  class Keep
  {
  public:
    Keep(ExecutionCommandQueue& queue, std::vector<ExecutionCommand>& commands) noexcept
        : m_queue{queue}
        , m_previous{std::exchange(queue.m_kept, &commands)}
    {
    }
    ~Keep() { m_queue.m_kept = m_previous; }
    Keep(const Keep&) = delete;
    Keep& operator=(const Keep&) = delete;

  private:
    ExecutionCommandQueue& m_queue;
    std::vector<ExecutionCommand>* m_previous{};
  };

  template <typename... Args>
  inline auto enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
    return base_type::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
    return base_type::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
    return base_type::enqueue(std::forward<Args>(args)...);
  }

  template <typename... Args>
  inline auto try_dequeue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
    return base_type::try_dequeue(std::forward<Args>(args)...);
  }

private:
  std::vector<ExecutionCommand>* m_kept{};
};

/**
 * Commands from the execution threads to the UI thread.
 *
 * enqueue() allocates a block when the preallocated ones are used up; the
 * try_ variants never allocate once the producing thread has enqueued once,
 * and return false when the preallocated capacity is full.
 */
struct EditionCommandQueue : private moodycamel::ConcurrentQueue<ExecutionCommand>
{
public:
  using ConcurrentQueue<ExecutionCommand>::ConcurrentQueue;
  template <typename... Args>
  inline auto enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<ExecutionCommand>::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<ExecutionCommand>::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<ExecutionCommand>::try_enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<ExecutionCommand>::try_enqueue_bulk(std::forward<Args>(args)...);
  }

  template <typename... Args>
  inline auto try_dequeue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    return ConcurrentQueue<ExecutionCommand>::try_dequeue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_dequeue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    return ConcurrentQueue<ExecutionCommand>::try_dequeue_bulk(
        std::forward<Args>(args)...);
  }
};

struct GCCommandQueue : private moodycamel::ConcurrentQueue<GCCommand>
{
public:
  using ConcurrentQueue<GCCommand>::ConcurrentQueue;
  template <typename... Args>
  inline auto enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<GCCommand>::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<GCCommand>::enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<GCCommand>::try_enqueue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_enqueue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    return ConcurrentQueue<GCCommand>::try_enqueue_bulk(std::forward<Args>(args)...);
  }

  template <typename... Args>
  inline auto try_dequeue(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    return ConcurrentQueue<GCCommand>::try_dequeue(std::forward<Args>(args)...);
  }
  template <typename... Args>
  inline auto try_dequeue_bulk(Args&&... args) -> decltype(auto)
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    return ConcurrentQueue<GCCommand>::try_dequeue_bulk(std::forward<Args>(args)...);
  }
};

//! Useful structures when creating the execution elements.
//!
struct SCORE_LIB_PROCESS_EXPORT Context
{
  std::weak_ptr<void> alias;

  auto acquireExecutionQueue() const noexcept
  {
    return std::shared_ptr<Execution::ExecutionCommandQueue>(
        alias.lock(), &executionQueue);
  }
  auto acquireEditionQueue() const noexcept
  {
    return std::shared_ptr<Execution::EditionCommandQueue>(alias.lock(), &editionQueue);
  }
  auto acquireGCQueue() const noexcept
  {
    return std::shared_ptr<Execution::GCCommandQueue>(alias.lock(), &gcQueue);
  }
  std::weak_ptr<const Context> weakSelf() const noexcept
  {
    return std::shared_ptr<const Context>(alias.lock(), this);
  }
  std::weak_ptr<Execution::ExecutionCommandQueue> weakExecutionQueue() const noexcept
  {
    return std::shared_ptr<Execution::ExecutionCommandQueue>(
        alias.lock(), &executionQueue);
  }
  std::weak_ptr<Execution::EditionCommandQueue> weakEditionQueue() const noexcept
  {
    return std::shared_ptr<Execution::EditionCommandQueue>(alias.lock(), &editionQueue);
  }
  std::weak_ptr<Execution::GCCommandQueue> weakGCQueue() const noexcept
  {
    return std::shared_ptr<Execution::GCCommandQueue>(alias.lock(), &gcQueue);
  }

  const score::DocumentContext& doc;
  const std::atomic_bool& created;

  /** Used to map the "high-level" durations in score to low-level durations
   *
   * For instance, milliseconds to microseconds
   * or milliseconds to samples
   */
  Execution::time_function time;
  Execution::reverse_time_function reverseTime;

  //! \see LiveModification
  ExecutionCommandQueue& executionQueue;
  EditionCommandQueue& editionQueue;
  GCCommandQueue& gcQueue;
  SetupContext& setup;

  const std::shared_ptr<ossia::graph_interface>& execGraph;
  const std::shared_ptr<ossia::execution_state>& execState;
  //! Whether execGraph runs nodes on worker threads.
  const bool& execParallel;

  //! What the execution reports back to the interface.
  TelemetryInterface* telemetry{};

  auto& context() const { return *this; }

#if !defined(_MSC_VER)
#if __cplusplus > 201703L
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-attributes"
  [[no_unique_address]] ossia::disable_init_t disable_copy;
#pragma clang diagnostic pop
#else
  Context() = delete;
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;
  Context(Context&&) = delete;
  Context& operator=(Context&&) = delete;
#endif
#endif

  //! Set when this context's ContextData has been replaced. A replaced
  //! ContextData can outlive its replacement: the tick holds a strong
  //! reference and audio_engine::sync() does not wait for the audio thread
  //! when running() is false. Until it dies it stays subscribed to the cable
  //! signal and to every port it bound, over an execution_state whose devices
  //! may already be gone, so retired contexts must do nothing.
  //!
  //! Declared last: ContextData initialises Context positionally.
  //! UI thread only.
  bool retired = false;

  //! Whether the execution queue may still hold the binding or the removal of a
  //! port, which has a pointer to the node it is bound to. UI thread only.
  mutable bool portsPending = false;

  //! Whether recorders are bound to addresses, by ports that SetupContext does
  //! not have. UI thread only.
  mutable bool portsOutsideSetup = false;

  //! Those that read the address of an inlet: they are bound again after it.
  //! UI thread only.
  mutable std::vector<TapLink*> inletTaps;
};

//! The document plug-in that plays the score
struct SCORE_LIB_PROCESS_EXPORT ContextProvider
{
  virtual ~ContextProvider();
  //! Null while nothing plays
  virtual const Context* runningContext() const noexcept = 0;
};

//! Null while the document does not play
SCORE_LIB_PROCESS_EXPORT
const Context* runningContext(const score::DocumentContext& doc) noexcept;

}

#define in_exec this->system().executionQueue.enqueue
#define in_edit this->system().editionQueue.enqueue
#define weak_exec this->system().weakExecutionQueue()
#define weak_edit this->system().weakEditionQueue()
#define weak_gc this->system().weakGCQueue()
