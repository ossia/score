#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score/command/AggregateCommand.hpp>

#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score_plugin_scenario_export.h>

#include <span>

namespace Process
{
class ProcessHost;
class ProcessModel;
}
namespace Scenario::Command
{
class Macro;
}
/**
 * Where what a process contains has a node of its outputs (UserPortList::hasOutputs),
 * what is in it leaves it by a cable to this node and not by propagation.
 */
namespace Dataflow
{
class UserPortList;

class PropagateOutlet final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      Scenario::Command::CommandFactoryName(), PropagateOutlet, "Set port propagation")
};

//! Of what \p process is directly in, null if this has no node of its outputs
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT const UserPortList*
outputsAround(const Process::ProcessModel& process) noexcept;

//! Whether it is a port of such a node
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT bool
isOfOutputs(const Process::Port& sink) noexcept;

//! Cables it there, the port is made if it is missing. False where there are no
//! outputs: nothing is done.
SCORE_PLUGIN_SCENARIO_EXPORT bool
cableToOutputs(Scenario::Command::Macro& m, const Process::Outlet& outlet);
//! Its cables there, on or off
SCORE_PLUGIN_SCENARIO_EXPORT void
removeFromOutputs(Scenario::Command::Macro& m, const Process::Outlet& outlet);

//! As the user does by hand with Propagate: the cable, or SetPropagate elsewhere.
SCORE_PLUGIN_SCENARIO_EXPORT void setPropagates(
    Scenario::Command::Macro& m, const Process::Outlet& outlet, bool propagates);

//! What goes to a process that gives a sound of its own is heard there and no longer
//! directly, be it propagated or cabled to the outputs.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT bool
replacesOutput(const Process::Outlet& source, const Process::Inlet& sink) noexcept;

//! What \p processes, just added to \p host, propagate is cabled to its outputs, be
//! something there or not. So are their MIDI, textures and geometries when nothing
//! else gives one, but where the host has a chain: this is for insertInChain.
void cableAdded(
    Scenario::Command::Macro& m, const Process::ProcessHost& host,
    std::span<const Process::ProcessModel* const> processes);

//! Before \p process goes elsewhere: what is cabled to the outputs of what it is in
//! propagates instead.
void leaveOutputs(Scenario::Command::Macro& m, const Process::ProcessModel& process);
}
