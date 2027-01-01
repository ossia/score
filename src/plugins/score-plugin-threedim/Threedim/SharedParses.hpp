#pragma once
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace Threedim
{
/**
 * @brief The parses that are used somewhere, or being made.
 *
 * A node has one object per output it is seen on, and each asks for the same
 * file: it is parsed for the first one, and the others get the same result for
 * as long as somebody holds it. Nothing is kept alive here.
 *
 * For worker threads: a parse that another thread is making is waited for.
 */
template <typename Key, typename T>
class SharedParses
{
public:
  // `parse` returns a shared_ptr<const T>, null when it failed or was given
  // up: whoever was waiting for it then tries for itself.
  template <typename F>
  std::shared_ptr<const T> get(const Key& key, F&& parse)
  {
    for(;;)
    {
      std::shared_ptr<Job> other;
      Running mine{*this, key};
      {
        std::lock_guard lock{m_mutex};
        std::erase_if(
            m_entries, [](const Entry& e) { return !e.job && e.data.expired(); });
        auto it = find(key);
        if(it == m_entries.end())
          it = m_entries.insert(m_entries.end(), Entry{key, {}, {}});
        if(auto data = it->data.lock())
          return data;
        other = it->job;
        if(!other)
          it->job = mine.job = std::make_shared<Job>();
      }

      if(mine.job)
      {
        mine.job->result = parse();
        return mine.job->result;
      }

      other->done.wait(false, std::memory_order_acquire);
      if(other->result)
        return other->result;
    }
  }

private:
  struct Job
  {
    // Written before `done` is.
    std::shared_ptr<const T> result;
    std::atomic<bool> done{false};
  };
  struct Entry
  {
    Key key;
    std::weak_ptr<const T> data;
    std::shared_ptr<Job> job;
  };

  // Ends the job of this thread, also when the parse throws.
  struct Running
  {
    SharedParses& self;
    const Key& key;
    std::shared_ptr<Job> job;
    ~Running()
    {
      if(!job)
        return;
      {
        std::lock_guard lock{self.m_mutex};
        if(auto it = self.find(key); it != self.m_entries.end())
        {
          it->data = job->result;
          it->job.reset();
        }
      }
      job->done.store(true, std::memory_order_release);
      job->done.notify_all();
    }
  };

  auto find(const Key& key)
  {
    return std::find_if(
        m_entries.begin(), m_entries.end(), [&](const Entry& e) { return e.key == key; });
  }

  std::mutex m_mutex;
  std::vector<Entry> m_entries;
};
}
