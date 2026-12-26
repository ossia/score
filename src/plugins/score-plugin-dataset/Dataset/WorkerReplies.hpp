#pragma once
#include <QMetaObject>
#include <QObject>

#include <memory>
#include <mutex>
#include <utility>

namespace Dataset
{
//! Where a job of score's TaskPool posts its result: an object of the GUI
//! thread, and only while it exists. The object holds the gate and closes it
//! when it is destroyed; a job that ends later posts nothing, so it touches
//! neither the object nor an application destroyed after it (qApp as the
//! receiver races with ~QCoreApplication). The lock is held to post one event,
//! never while a job runs: closing never waits for a job.
class WorkerReplies
{
  struct State
  {
    std::mutex mutex;
    QObject* target{};
  };

public:
  //! What a job keeps to post its result
  class Handle
  {
  public:
    Handle() = default;

    //! Runs @p f on the target's thread, if the target is still there.
    template <typename F>
    bool post(F&& f) const
    {
      if(!m_state)
        return false;
      std::lock_guard lock{m_state->mutex};
      if(!m_state->target)
        return false;
      QMetaObject::invokeMethod(m_state->target, std::forward<F>(f), Qt::QueuedConnection);
      return true;
    }

  private:
    friend class WorkerReplies;
    explicit Handle(std::shared_ptr<State> s) noexcept
        : m_state{std::move(s)}
    {
    }
    std::shared_ptr<State> m_state;
  };

  explicit WorkerReplies(QObject* target)
      : m_state{std::make_shared<State>()}
  {
    m_state->target = target;
  }
  WorkerReplies(const WorkerReplies&) = delete;
  WorkerReplies& operator=(const WorkerReplies&) = delete;
  ~WorkerReplies() { close(); }

  //! No result is posted after this returns; one posted before and not yet
  //! delivered is dropped with its receiver.
  void close() noexcept
  {
    std::lock_guard lock{m_state->mutex};
    m_state->target = nullptr;
  }

  Handle handle() const noexcept { return Handle{m_state}; }

private:
  std::shared_ptr<State> m_state;
};
}
