#pragma once
#include <Process/Scene/TriggerState.hpp>

#include <ossia/editor/scenario/launch_trigger.hpp>

#include <chrono>
#include <utility>

namespace Execution
{
//! What the interface shows of a trigger which is executed. Interface thread.
class TriggerMonitor
{
public:
  static constexpr std::chrono::milliseconds flash{200};

  //! The expression could be made, or not
  void setWorking(bool b) noexcept { m_working = b; }

  //! True if the state is another one
  bool update(
      const ossia::launch_trigger& trigger,
      std::chrono::steady_clock::time_point now) noexcept
  {
    using enum Process::TriggerState;
    if(const auto fired = trigger.fired(); fired != m_fired)
    {
      m_fired = fired;
      m_until = now + flash;
    }
    const auto state = !m_working ? Broken : now < m_until ? Fired : Armed;
    return std::exchange(m_state, state) != state;
  }
  [[nodiscard]] Process::TriggerState state() const noexcept { return m_state; }

private:
  std::chrono::steady_clock::time_point m_until{};
  uint32_t m_fired{};
  Process::TriggerState m_state{};
  bool m_working{true};
};
}
