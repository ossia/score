#pragma once
#include <Process/Dataflow/PortType.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/Style/Level.hpp>

#include <EffectSequencer/Lane.hpp>
#include <NoteRack/PadPorts.hpp>

#include <score_plugin_nodal_export.h>

#include <array>

/**
 * Where an effect sequencer meets the process that is the graph of a lane:
 * everything it assumes of it is here.
 */
namespace score
{
class Command;
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
struct Preset;
class Inlet;
class Outlet;
}
namespace Nodal
{
class Model;
}
namespace EffectSequencer
{
class Model;

//! The types that go through a sequencer are those of NoteRack::outputTypes.
inline constexpr std::size_t signalCount = NoteRack::outputTypes.size();

//! What a lane does with each type
using LaneSignals = Process::Signals;

//! Whether a setting of a lane means something for what it does.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT bool
hasLevel(LaneSignals s, Process::Level level) noexcept;
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT bool hasCut(LaneSignals s) noexcept;
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT bool hasCut(LaneSignals s, CutMode m) noexcept;

struct LanePorts
{
  std::array<Process::Inlet*, signalCount> in{};
  std::array<Process::Outlet*, signalCount> out{};
};

//! The ports that each type goes in and out of the graph of a lane through: the
//! first ones of their type that are not controls; of a Nodal, among those that
//! were added to it. Null for those that it does not have. The audio out of a
//! lane goes to its mixer only: it is not propagated. What propagates inside goes
//! to this mixer too.
SCORE_PLUGIN_NODAL_EXPORT
LanePorts lanePorts(const Process::ProcessModel& graph) noexcept;

//! Of a Nodal, those of its ports that something is cabled to inside, and the
//! audio that propagates in it.
SCORE_PLUGIN_NODAL_EXPORT
LaneSignals laneSignals(const Process::ProcessModel& graph) noexcept;

//! The inputs of a lane made of a Nodal that tell when its steps start and end,
//! whether one is on, and how strong. Their ids say which: the user can rename them.
//! In the order of ossia::lane_event; null for those that it does not have.
using StepPorts = std::array<Process::Inlet*, 4>;
SCORE_PLUGIN_NODAL_EXPORT StepPorts
stepPorts(const Process::ProcessModel& graph) noexcept;
//! The names that they are made with
SCORE_PLUGIN_NODAL_EXPORT const std::array<QString, 4>& stepPortNames() noexcept;
//! The first previews called the intensity "Step velocity".
void renameFormerStepPort(Process::Port& port);
//! The one at \p k in this order; null if the graph has it.
SCORE_PLUGIN_NODAL_EXPORT
score::Command* makeAddStepPort(const Nodal::Model& graph, int k);

//! The output of a lane made of a Nodal which says how much of the lane is heard: its
//! level is times this. Its id says which. Null if it does not have it: it is then heard
//! in full.
SCORE_PLUGIN_NODAL_EXPORT Process::Outlet*
mixPort(const Process::ProcessModel& graph) noexcept;
//! Null if nothing is cabled to it.
SCORE_PLUGIN_NODAL_EXPORT Process::Outlet*
cabledMixPort(const Nodal::Model& graph) noexcept;
SCORE_PLUGIN_NODAL_EXPORT const QString& mixPortName() noexcept;
//! Null if the graph has it.
SCORE_PLUGIN_NODAL_EXPORT score::Command* makeAddMixPort(const Nodal::Model& graph);

//! All the lanes made of a Nodal have a port in and out for each type that one of
//! them uses. What adds the next one for a type, null when they have them.
SCORE_PLUGIN_NODAL_EXPORT
score::Command* nextLanePort(const Model& model, Process::PortType type);

//! Once a lane has its first process: one that is played is only cut at its
//! input, what it plays rings. Null if there is nothing to change.
score::Command* laneStarted(const Model& model, const Process::ProcessModel& graph);

//! An effect dropped on a lane whose graph hosts others: a child of it, the
//! last thing the signals go through. One undo step. Null if it cannot be made.
SCORE_PLUGIN_NODAL_EXPORT Process::ProcessModel* insertEffect(
    const Process::ProcessModel& graph, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx);
//! The process of a preset, with it.
SCORE_PLUGIN_NODAL_EXPORT Process::ProcessModel* insertEffect(
    const Process::ProcessModel& graph, const Process::Preset& preset,
    const score::DocumentContext& ctx);

//! The process a new lane is made of.
SCORE_PLUGIN_NODAL_EXPORT UuidKey<Process::ProcessModel> laneGraphKey() noexcept;
}
