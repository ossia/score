#pragma once
#include <score/model/EntityMap.hpp>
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
//! At this place among the processes, for an undo; at the end if it is -1.
SCORE_PLUGIN_SCENARIO_EXPORT void
AddProcess(IntervalModel& interval, Process::ProcessModel*, int position);
//! Same for one which was already in the interval: it keeps its color instead of
//! taking that of the interval.
SCORE_PLUGIN_SCENARIO_EXPORT void
RestoreProcess(IntervalModel& interval, Process::ProcessModel*, int position = -1);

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
