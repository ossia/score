#pragma once
#include <ossia/detail/hash_map.hpp>
#include <ossia/network/value/value.hpp>

#include <QPointer>

#include <score_plugin_js_export.h>

#include <atomic>
#include <memory>
#include <vector>

namespace Process
{
class Port;
}
namespace Execution
{
struct EditionCommandQueue;
struct ExecutionCommandQueue;
}

namespace JS
{
struct ExecTreePort;

/**
 * @brief The controls the execution scripts of a document set, on their way to
 * the interface.
 *
 * The scripts share it, so that what they set arrives in the order they set it
 * in: of two that set one control, the last one wins. The GUI thread reads. A
 * control that waits is written over, so that the interface gets its latest
 * value and what waits is bounded by the number of controls. Impulses and
 * buttons are events: each is kept, up to `extraWrites`, in order with the
 * values around it. Past that the latest event of a control replaces the one
 * before.
 *
 * The storage is made on the GUI thread: writing a number does not allocate.
 */
class SCORE_PLUGIN_JS_TEST_EXPORT ControlWrites final
    : public std::enable_shared_from_this<ControlWrites>
{
public:
  static constexpr std::size_t extraWrites = 512;

  explicit ControlWrites(std::size_t controls);
  ~ControlWrites();
  ControlWrites(const ControlWrites&) = delete;
  ControlWrites& operator=(const ControlWrites&) = delete;

  //! @name On the threads of the scripts
  //! @{
  //! Also makes it the value that scripts read of the control.
  void write(const ExecTreePort& port, const ossia::value& v);
  //! What scripts read of a control
  ossia::value read(const ExecTreePort& port);
  //! Tells the interface that something waits, unless it was already told. When
  //! its queue is full, the next call tries again.
  void announce(
      const std::weak_ptr<Execution::EditionCommandQueue>& edition,
      const std::weak_ptr<Execution::ExecutionCommandQueue>& execution);
  //! @}

  //! @name On the GUI thread
  //! @{
  //! Sets the controls, then lets the scripts follow their other changes again.
  void apply(const std::weak_ptr<Execution::ExecutionCommandQueue>& execution);
  //! Makes room for that many different controls. Applies what waits.
  void grow(
      std::size_t controls,
      const std::weak_ptr<Execution::ExecutionCommandQueue>& execution);
  //! @}

private:
  struct Write
  {
    QPointer<Process::Port> port;
    ossia::value value;
    std::shared_ptr<int> pending;
    //! How many calls of the script it stands for
    int count{};
    bool event{};
  };
  struct Batch
  {
    std::vector<Write> writes;
    //! Of each control, by its pending mark, its last entry in `writes`
    ossia::hash_map<const int*, std::size_t> latest;
    //! After the last event: what is before it is not written over.
    std::size_t open{};
    std::size_t lost{};
    //! For how many different controls there is always room
    std::size_t controls{};

    void reserve(std::size_t controls);
    void clear();
  };

  static bool add(Batch& b, Write&& w);
  //! The scripts only meet here when the graph runs on several threads, each
  //! for the time of one write; the GUI thread never holds it.
  Batch& hold() noexcept;
  void applyBatch(
      Batch& b, const std::weak_ptr<Execution::ExecutionCommandQueue>& execution);

  Batch m_batches[2];
  //! What waits. Null only while a script holds it.
  std::atomic<Batch*> m_ready{&m_batches[0]};
  //! The empty one, of the GUI thread
  Batch* m_spare{&m_batches[1]};
  //! Of the GUI thread: the room its next batches have
  std::size_t m_controls{};
  std::atomic_bool m_announced{};
  //! Something was written since the interface was last told.
  std::atomic_bool m_unannounced{};
  bool m_applying{};
  bool m_again{};
};
}
