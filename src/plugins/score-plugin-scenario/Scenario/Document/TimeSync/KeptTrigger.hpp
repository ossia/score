#pragma once
#include <ossia/editor/scenario/time_sync.hpp>

#include <atomic>

namespace Execution
{
/**
 * @brief Whether a latched sync holds a trigger until it is reached.
 *
 * Triggers come from the execution thread and from the network; the GUI thread
 * reads the result when it draws. Nothing here waits or allocates.
 */
class KeptTrigger
{
public:
  //! Execution thread, when the latch or the role of the sync changes.
  //! A start point is never reached: it uses at once what it is asked.
  void follow(ossia::time_sync& sync) noexcept
  {
    const bool latched = sync.is_trigger_latched();
    const bool keeps = latched && !sync.is_start();
    m_keeps.store(keeps);
    if(keeps || !m_kept.exchange(false))
      return;
    // Off again before the sync is reached: it would still fire if the latch
    // came back. One being evaluated is about to use the request.
    if(!latched && !sync.is_evaluating())
      sync.end_trigger_request();
  }

  //! Any thread
  void ask(ossia::time_sync& sync) noexcept
  {
    // Before the request: once it is made, it can be used at any time
    if(m_keeps.load())
      m_kept.store(true);
    sync.start_trigger_request();
  }

  //! The request was used, or is gone.
  void clear() noexcept { m_kept.store(false); }

  bool kept() const noexcept { return m_kept.load(); }

private:
  std::atomic_bool m_keeps{};
  std::atomic_bool m_kept{};
};
}
