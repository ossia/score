#pragma once
#include <ossia/detail/lockfree_queue.hpp>

#include <atomic>
#include <cstdint>
#include <memory>

namespace Threedim
{
//! What the objects of one calibration node share (its node_state, or the
//! object's own when it has a single instance): which of them performs the
//! side effects - the jobs it starts, the files they write - and the result of
//! the latest job, which every one of them shows. Jobs run on the worker; the
//! objects poll on the render thread.
template <typename Result>
class CalibrationJobs
{
public:
  //! Whether `who` acts for the node: the first object that asks while no
  //! other does.
  bool claim(const void* who) noexcept
  {
    if(!m_owner)
      m_owner = who;
    return m_owner == who;
  }
  void release(const void* who) noexcept
  {
    if(m_owner == who)
      m_owner = nullptr;
  }

  uint64_t start() noexcept { return ++m_started; }
  bool busy() const noexcept { return m_finished.load() < m_started.load(); }

  //! From the worker. A job finishing after a later one did is dropped.
  void finish(uint64_t id, Result r)
  {
    // The results that were replaced are freed here, not on the render thread.
    for(std::shared_ptr<const Result> old; m_replaced.try_dequeue(old);)
      old.reset();
    m_results.enqueue({id, std::make_shared<const Result>(std::move(r))});
    for(uint64_t last = m_finished.load();
        last < id && !m_finished.compare_exchange_weak(last, id);)
      ;
  }

  //! The latest result, when it is newer than `seen`.
  std::shared_ptr<const Result> fresh(uint64_t& seen)
  {
    for(Finished f; m_results.try_dequeue(f);)
    {
      if(f.id > m_latest.id)
        std::swap(f, m_latest);
      if(f.result)
        m_replaced.enqueue(std::move(f.result));
    }
    if(m_latest.id == seen)
      return {};
    seen = m_latest.id;
    return m_latest.result;
  }

private:
  struct Finished
  {
    uint64_t id{};
    std::shared_ptr<const Result> result;
  };
  const void* m_owner{};
  std::atomic<uint64_t> m_started{}, m_finished{};
  ossia::mpmc_queue<Finished> m_results;
  ossia::mpmc_queue<std::shared_ptr<const Result>> m_replaced;
  Finished m_latest;
};
}
