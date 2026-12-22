#pragma once
#include <ossia/detail/lockfree_queue.hpp>

#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <utility>

namespace Threedim
{
//! The result of a job on the worker. What it throws becomes a result with a
//! "Failed" status: a job that never finishes leaves its process busy.
template <typename F>
auto calibrationJobResult(F&& job) -> decltype(job())
{
  std::string error;
  try
  {
    return std::forward<F>(job)();
  }
  catch(const std::exception& e)
  {
    error = e.what();
  }
  catch(...)
  {
    error = "unknown error";
  }
  decltype(job()) r{};
  if constexpr(requires { r.status = error; })
    r.status = "Failed: " + error;
  return r;
}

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

  //! True once per result: for the first object that shows it, not for the ones
  //! created later, which show it too. `seen` as fresh() left it.
  bool announce(uint64_t seen) noexcept
  {
    if(seen <= m_announced)
      return false;
    m_announced = seen;
    return true;
  }

private:
  struct Finished
  {
    uint64_t id{};
    std::shared_ptr<const Result> result;
  };
  const void* m_owner{};
  uint64_t m_announced{};
  std::atomic<uint64_t> m_started{}, m_finished{};
  ossia::mpmc_queue<Finished> m_results;
  ossia::mpmc_queue<std::shared_ptr<const Result>> m_replaced;
  Finished m_latest;
};
}
