#pragma once
#include <score/model/Identifier.hpp>

#include <score_plugin_scenario_export.h>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
class StateModel;
SCORE_PLUGIN_SCENARIO_EXPORT void
AddProcess(IntervalModel& interval, Process::ProcessModel*);

//! Brings a process back before the first of @p following that is there: see
//! processesAfter(). Their order is the one they are run and drawn in.
SCORE_PLUGIN_SCENARIO_EXPORT void AddProcess(
    IntervalModel& interval, Process::ProcessModel*,
    const std::vector<Id<Process::ProcessModel>>& following);

//! The processes of the interval that come after @p proc, in order.
SCORE_PLUGIN_SCENARIO_EXPORT std::vector<Id<Process::ProcessModel>>
processesAfter(const IntervalModel& interval, const Id<Process::ProcessModel>& proc);

// Does delete the process
SCORE_PLUGIN_SCENARIO_EXPORT void
RemoveProcess(IntervalModel& interval, const Id<Process::ProcessModel>&);

// Does not
SCORE_PLUGIN_SCENARIO_EXPORT void
EraseProcess(IntervalModel& interval, const Id<Process::ProcessModel>&);

SCORE_PLUGIN_SCENARIO_EXPORT void
SetPreviousInterval(StateModel& state, const IntervalModel& interval);
SCORE_PLUGIN_SCENARIO_EXPORT void
SetNextInterval(StateModel& state, const IntervalModel& interval);
SCORE_PLUGIN_SCENARIO_EXPORT void SetNoPreviousInterval(StateModel& state);
SCORE_PLUGIN_SCENARIO_EXPORT void SetNoNextInterval(StateModel& state);
}
