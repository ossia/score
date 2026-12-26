#pragma once
#include <atomic>
#include <cstddef>
#include <deque>
#include <mutex>
#include <utility>

namespace oscr
{
//! The results of runs that may happen on several threads at once, published
//! one run at a time and in the order of the runs, with no lock held while
//! publishing: a listener may start a run again. A thread that finds another
//! one publishing leaves its run to it; past max_pending waiting runs the
//! oldest are dropped.
template <typename Results>
class run_publisher
{
public:
  static constexpr std::size_t max_pending = 256;

  //! Under the caller's lock, right after the run
  void add(Results r)
  {
    if(m_pending.size() >= max_pending)
      m_pending.pop_front();
    m_pending.push_back(std::move(r));
  }

  //! Without the caller's lock; publish_run(Results&) is called for each run
  template <typename Mutex, typename F>
  void publish(Mutex& mutex, F&& publish_run)
  {
    for(;;)
    {
      if(m_publishing.exchange(true))
        return;
      {
        struct release
        {
          std::atomic_bool& flag;
          ~release() { flag = false; }
        } guard{m_publishing};

        for(;;)
        {
          Results r;
          {
            std::lock_guard lck{mutex};
            if(m_pending.empty())
              break;
            r = std::move(m_pending.front());
            m_pending.pop_front();
          }
          publish_run(r);
        }
      }

      std::lock_guard lck{mutex};
      if(m_pending.empty())
        return;
    }
  }

private:
  std::deque<Results> m_pending;
  std::atomic_bool m_publishing{};
};
}
