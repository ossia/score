#pragma once

#include <ossia/sync/hub.hpp>

#include <score_lib_process_export.h>

#include <memory>

namespace ossia
{
class time_interval;
}

namespace Execution
{
/**
 * Makes the interval a process is in follow a clock, through the execution's
 * hub, while the process runs and while its follow settings say to.
 *
 * Execution thread, apart from construction.
 */
class SCORE_LIB_PROCESS_EXPORT IntervalDrive
{
public:
  IntervalDrive(
      std::shared_ptr<ossia::sync::hub> hub,
      std::shared_ptr<ossia::sync::endpoint> clock);
  ~IntervalDrive();

  void start(ossia::time_interval* parent);
  void stop();
  //! Execution thread
  void setSettings(const ossia::sync::follow_options& o, bool drive) noexcept;

  [[nodiscard]] const std::shared_ptr<ossia::sync::binding_status>& status() const noexcept
  {
    return m_binding->status;
  }

private:
  void update();

  std::shared_ptr<ossia::sync::hub> m_hub;
  std::shared_ptr<ossia::sync::binding> m_binding;
  ossia::time_interval* m_parent{};
  bool m_drive{};
  bool m_added{};
};
}
