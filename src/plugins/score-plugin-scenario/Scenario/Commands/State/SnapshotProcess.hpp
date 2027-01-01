#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <State/Message.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/model/Identifier.hpp>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace Process
{
class ProcessModel;
class ControlInlet;
struct Scene;
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;
class StateModel;
namespace Command
{
class SnapshotInState final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SnapshotInState, "Snapshot in state")
};

//! One message per control plus one for the internal state, if any;
//! unpublished controls and processes get flagged scriptable.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT void snapshotProcessInState(
    const StateModel& state, const Process::ProcessModel& process,
    const score::DocumentContext& ctx);

class Macro;

//! withState adds the state beyond the controls
SCORE_PLUGIN_SCENARIO_EXPORT State::MessageList snapshotMessages(
    const std::vector<const Process::ProcessModel*>& processes, Macro& m,
    bool withState = true);

SCORE_PLUGIN_SCENARIO_TEST_EXPORT void snapshotProcessesInState(
    const StateModel& state, const std::vector<const Process::ProcessModel*>& processes,
    const score::DocumentContext& ctx, bool withState = true);

SCORE_PLUGIN_SCENARIO_EXPORT void snapshotControlInState(
    const StateModel& state, const Process::ControlInlet& control,
    const score::DocumentContext& ctx);

//! Same, in what a scene sends when it starts
SCORE_PLUGIN_SCENARIO_EXPORT void snapshotProcessesInScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    const std::vector<const Process::ProcessModel*>& processes,
    const score::DocumentContext& ctx);
//! Same, with what else the macro does. False if they have nothing to send.
SCORE_PLUGIN_SCENARIO_EXPORT bool snapshotProcessesInScene(
    Macro& m, const IntervalModel& interval, const Id<Process::Scene>& scene,
    const std::vector<const Process::ProcessModel*>& processes);
SCORE_PLUGIN_SCENARIO_EXPORT void snapshotControlInScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    const Process::ControlInlet& control, const score::DocumentContext& ctx);
}
}
