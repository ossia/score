#pragma once
#include <ossia/detail/hash_map.hpp>
#include <ossia/sync/clock_endpoint.hpp>

#include <score_lib_process_export.h>

#include <memory>

namespace Process
{
class ProcessModel;
}

namespace Execution
{
/**
 * The clocks the processes of an execution publish, by process: whoever asks
 * first, the process that publishes or an interval that follows it, creates it.
 *
 * UI thread.
 */
class SCORE_LIB_PROCESS_EXPORT ProcessClocks
{
public:
  ProcessClocks();
  ~ProcessClocks();

  std::shared_ptr<ossia::sync::clock_endpoint> clock(const Process::ProcessModel& p);
  //! The process is gone
  void release(const Process::ProcessModel& p);

private:
  ossia::hash_map<const Process::ProcessModel*, std::shared_ptr<ossia::sync::clock_endpoint>>
      m_clocks;
};
}
