#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <score_plugin_scenario_export.h>

#include <span>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
namespace Command
{
class Macro;
}

/**
 * @brief Completes, in the same undo step, the processes put in an interval.
 *
 * For what holds intervals, when what plays in them needs something from it.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ProcessAddedHandler : public score::InterfaceBase
{
  SCORE_INTERFACE(ProcessAddedHandler, "5e0c7f57-98b4-4b3c-8d0e-0f3d1b6a9c42")
public:
  ~ProcessAddedHandler() override;

  //! New, copied or moved there
  virtual void added(
      Command::Macro& macro, const IntervalModel& interval,
      std::span<const Process::ProcessModel* const> processes) const;

  //! Only new ones, before added
  virtual void created(
      Command::Macro& macro, const IntervalModel& interval,
      std::span<const Process::ProcessModel* const> processes) const;
};

class SCORE_PLUGIN_SCENARIO_EXPORT ProcessAddedHandlerList final
    : public score::InterfaceList<ProcessAddedHandler>
{
public:
  ~ProcessAddedHandlerList() override;
};
}
