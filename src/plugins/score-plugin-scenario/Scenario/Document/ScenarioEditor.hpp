#pragma once
#include <Process/Preset.hpp>
#include <Process/Dataflow/PortType.hpp>

#include <Scenario/Palette/ScenarioPoint.hpp>

#include <score/model/EntityMap.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/model/path/ObjectPath.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score_plugin_scenario_export.h>

#include <optional>
#include <span>
#include <vector>
namespace Process
{
class Inlet;
class Outlet;
class ProcessModel;
}
namespace score
{
class Command;
}
namespace Scenario
{
class StateModel;
class TimeSyncModel;
class ProcessModel;

namespace Command
{
class Macro;
}
class IntervalModel;

//! Loads copied processes in the interval, moving anchors between them to the
//! copies; fills the old to new id mapping and returns the copies' paths.
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<ObjectPath> loadCopiedProcesses(
    Command::Macro& m, const IntervalModel& interval, const rapidjson::Value& copy,
    std::vector<std::pair<int32_t, int32_t>>& proc_id_map,
    const score::DocumentContext& ctx);

//! The copy of the processes of a box, `processes`, whose interval was at `from`
SCORE_PLUGIN_SCENARIO_EXPORT
rapidjson::Document
copyOfProcesses(const rapidjson::Value& processes, const ObjectPath& from);

//! Loads the processes of a box, `processes`, copied from the interval at
//! `from`, in `interval`: the anchors between them move to the copies.
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<ObjectPath> loadIntervalProcesses(
    Command::Macro& m, const IntervalModel& interval, const rapidjson::Value& processes,
    const ObjectPath& from, std::vector<std::pair<int32_t, int32_t>>& proc_id_map,
    const score::DocumentContext& ctx);

//! Copies the process in its interval; references to its own objects move to the copy's
SCORE_PLUGIN_SCENARIO_EXPORT
void duplicateProcess(
    const IntervalModel& interval, const Process::ProcessModel& proc,
    const score::DocumentContext& ctx);

//! Pastes processes copied by copySelectedProcesses in a new interval at origin;
//! startsOnPlay gives its start the trigger a double-click gives
SCORE_PLUGIN_SCENARIO_EXPORT
bool pasteProcessesInNewBox(
    const Scenario::ProcessModel& sm, Scenario::Point origin, rapidjson::Value& obj,
    const score::DocumentContext& ctx, bool startsOnPlay = false);

//! The same in a new interval that starts at a sync: from the state if one is given
//! and nothing follows it, else from a new state.
SCORE_PLUGIN_SCENARIO_EXPORT
bool pasteProcessesAfter(
    const Scenario::ProcessModel& sm, const TimeSyncModel& sync, const StateModel* state,
    const rapidjson::Value& obj, const score::DocumentContext& ctx);

//! Where a paste starts looking for what takes it: whichever of the focused
//! layer's process and the one selected object changed last. Every editor
//! that pastes processes starts from it, so that the closest container that
//! takes them gets them, whatever order the editors are tried in.
SCORE_PLUGIN_SCENARIO_EXPORT
QObject* pasteStart(QObject* focusedObject, const score::DocumentContext& ctx);

using score::RemovalLinks;

//! Removes processes from their intervals or from the processes hosting them
//! (Nodal, Javascript), in one undo step; one nested in another removed one
//! goes with it.
//!
//! A process sits in a chain through its first inlet and first outlet when
//! they carry the same kind of data. With Reconnect, the removed processes
//! that follow each other in a chain go as one sub-chain: what fed its first
//! process feeds what its last one fed, without adding a cable that already
//! exists, and a sub-chain fed by nothing gives the address of its first inlet
//! to what it fed. With Disconnect, their cables go with them.
//!
//! In both modes, the tail of a chain, a removed process whose chain outlet has
//! no cable, hands the propagation of its audio outlet back to every outlet
//! that fed its sub-chain and is left with no cable: each of them was heard
//! through it, and one that still feeds something stays heard there. With
//! Reconnect, the address of the tail goes back to them as well; it does not
//! with Disconnect, where a raw source must not start writing to the address
//! a mapping or a filter was writing to.
SCORE_PLUGIN_SCENARIO_EXPORT
void removeIntervalProcesses(
    const std::vector<const Process::ProcessModel*>& procs, RemovalLinks links,
    const score::DocumentContext& ctx);

//! What to submit before the removal of a process that is alone between two
//! others in the way of what comes to its host (ProcessHost::chainedSignals), so
//! that these are linked: one cable, for one type of port. To be asked again once
//! it is submitted, null when there is nothing more to do. Only for one type if
//! there is one.
SCORE_PLUGIN_SCENARIO_EXPORT
score::Command* closeChain(
    const Process::ProcessModel& removed, const score::DocumentContext& ctx,
    std::optional<Process::PortType> only = {});

//! What is added to a graph is cabled by itself to its inputs or to its outputs
//! only there: nothing has the port yet, or only the one at the other end of the
//! graph, which is the way with nothing on it. True without a port.
SCORE_PLUGIN_SCENARIO_EXPORT
bool isPortFree(
    const Process::Port* end, const Process::Port* other,
    const score::DocumentContext& ctx);

enum class ChainPlace
{
  //! Cabled to the input and to the output of its host, each only when it
  //! is free, see isPortFree().
  IfFree,
  //! The last of them, whatever they are.
  End
};

//! Puts a process that was just added to a host in the way of what comes to it
//! (ProcessHost::chainedSignals), for each type of its ports that are not
//! controls. One that only makes a type is added to what goes out; one that only
//! takes it is given what the others make. False when nothing is cabled.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertInChain(
    Command::Macro& m, const Process::ProcessModel& added,
    const score::DocumentContext& ctx, ChainPlace place = ChainPlace::IfFree);

//! The port of this type through which a process is in the chain of its host:
//! the one that is cabled, else the first one. Never a control. Outside of such
//! a host its first ports, if both are of this type.
//! @{
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::Inlet*
chainInlet(const Process::ProcessModel& p, Process::PortType type) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::Outlet*
chainOutlet(const Process::ProcessModel& p, Process::PortType type) noexcept;
//! @}

//! What the node of a process that was just added covers, from its position:
//! the size in the model is only known once a node was shown. An estimate for a
//! document without a view.
SCORE_PLUGIN_SCENARIO_EXPORT
QRectF nodeRect(const Process::ProcessModel& added, const score::DocumentContext& ctx);

//! What Process::ProcessModel::size() is from its constructor on, until its node
//! is shown
inline constexpr QSizeF constructedSize{200., 100.};

//! Moves the nodes of the ports, which their parent made, away from the
//! processes that were just added beside them: they cover none and none covers
//! them.
SCORE_PLUGIN_SCENARIO_EXPORT
void clearPortNodes(
    Command::Macro& m, const score::EntityMap<Process::ProcessModel, true>& siblings,
    std::span<const Process::ProcessModel* const> added, const score::DocumentContext& ctx);

//! In a host with a chain, moves what a process that was just added covers, and
//! all that is on the right of it. In any host, see clearPortNodes.
SCORE_PLUGIN_SCENARIO_EXPORT
void makeRoom(
    Command::Macro& m, const Process::ProcessModel& added,
    const score::DocumentContext& ctx);

//! A new process in one that holds others, with its place among them, selected;
//! from the preset if there is one. One undoable step. Null if it cannot be made.
SCORE_PLUGIN_SCENARIO_EXPORT
const Process::ProcessModel* addChildProcess(
    const score::DocumentContext& ctx, const Process::ProcessModel& host,
    const UuidKey<Process::ProcessModel>& key, const QString& data, QPointF pos,
    const Process::Preset* preset = nullptr, const QString& pickedName = {});

class ScenarioEditor final : public score::ObjectEditor
{
  SCORE_CONCRETE("90265073-0aae-4628-834a-f44048664476")

  bool
  copy(JSONReader& r, const Selection& s, const score::DocumentContext& ctx) override;
  bool paste(
      QPoint pos, QObject* focusedObject, const QMimeData& mime,
      const score::DocumentContext& ctx) override;
  bool remove(
      const Selection& s, const score::DocumentContext& ctx,
      RemovalLinks links) override;
};

}
