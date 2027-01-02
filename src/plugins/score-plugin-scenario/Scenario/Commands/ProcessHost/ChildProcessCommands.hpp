#pragma once
#include <Process/Dataflow/Cable.hpp>
#include <Process/LoadedName.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>
#include <State/Address.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/ScenarioDocument/SavedBuses.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/ColorReference.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/ObjectPath.hpp>
#include <score/model/path/Path.hpp>

#include <ossia/detail/json.hpp>

#include <QByteArray>
#include <QPointF>

#include <optional>
#include <vector>

#include <score_plugin_scenario_export.h>

/**
 * Commands acting on the children of a Process::ProcessHost (Nodal, a JS
 * process...). They find the host by path and go through `asHost()`, so they
 * work for any process implementing it.
 */
namespace Scenario::Command
{
//! Creates a child process from a factory key and its creation data.
class SCORE_PLUGIN_SCENARIO_EXPORT AddChildProcess final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddChildProcess, "Add a child process")
public:
  AddChildProcess(
      const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
      const QString& data, QPointF position);
  AddChildProcess(
      const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
      const QString& data, QPointF position, Id<Process::ProcessModel> id);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Id<Process::ProcessModel>& processId() const noexcept { return m_id; }

  //! Until a node shows it.
  static constexpr QSizeF unshownSize() noexcept { return {100., 100.}; }

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Process::ProcessModel> m_path;
  QPointF m_pos;
  UuidKey<Process::ProcessModel> m_key;
  QString m_data;
  Id<Process::ProcessModel> m_id;
};

//! Pastes copied processes and the cables between them into a host, around
//! @p center in its node view.
class SCORE_PLUGIN_SCENARIO_EXPORT PasteChildProcesses final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteChildProcesses, "Paste processes")
public:
  //! @p copy: what the copy of processes writes ("Processes", "Cables").
  //! Only what loads here is pasted, with the cables between those.
  PasteChildProcesses(
      rapidjson::Value& copy, const Process::ProcessModel& host, QPointF center);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const std::vector<Id<Process::ProcessModel>>& processIds() const noexcept
  {
    return m_ids;
  }
  const Path<Process::ProcessModel>& host() const noexcept { return m_path; }
  //! In the copy, and as pasted; not known by a command that was reloaded
  const std::vector<std::pair<int32_t, int32_t>>& copiedIds() const noexcept
  {
    return m_copiedIds;
  }

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Process::ProcessModel> m_path;
  std::vector<Id<Process::ProcessModel>> m_ids;
  std::vector<std::pair<int32_t, int32_t>> m_copiedIds;
  std::vector<QByteArray> m_processes;
  Dataflow::SerializedCables m_cables;
};

//! Removes a child process with its cables.
class SCORE_PLUGIN_SCENARIO_EXPORT RemoveChildProcess final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveChildProcess, "Remove a child process")
public:
  RemoveChildProcess(
      const Process::ProcessModel& host, const Process::ProcessModel& child);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Process::ProcessModel> m_path;
  Id<Process::ProcessModel> m_id;
  //! Among its siblings: undo puts it back there.
  int m_index{-1};
  QByteArray m_block;
  std::vector<std::pair<Id<Process::Cable>, Process::CableData>> m_cables;
  SavedBuses m_buses;
};

//! What a process, and those inside of it, have in the scenes around it, by
//! where they are below it: see Process::ProcessModel::scenePlacement
using ScenePlacements
    = std::vector<std::pair<std::vector<ObjectIdentifier>, QByteArray>>;
[[nodiscard]] ScenePlacements scenePlacements(const Process::ProcessModel& proc);

//! Where a moved process goes in its new parent, and how big. What is empty is
//! kept.
struct ProcessPlacement
{
  //! In a host, or in an interval's node view
  std::optional<QPointF> position;
  std::optional<QSizeF> size;
  std::optional<TimeVal> duration;
  //! Among its new siblings; the last one if -1.
  int index{-1};
  //! Those of now if null
  const ScenePlacements* scenes{};
};

//! From and to an interval or a host, with its cables. The slots left empty go
//! away.
void moveProcess(
    QObject& src, QObject& tgt, Process::ProcessModel& proc,
    const Id<Process::ProcessModel>& newId, const ProcessPlacement& place, bool addSlot,
    const score::DocumentContext& ctx);

/**
 * @brief Moves a process to another parent: into a host, out of one, or
 * between an interval and a host. It keeps its cables and its content.
 *
 * In an interval it gets a slot of its own; in a host, or in an interval's
 * node view if it has no time axis, it goes at @p position, or stays where it
 * was in its node view if there is none. It takes the duration of its new
 * parent; undo gives it back its own, its place, its size and the slots of
 * both parents.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ReparentProcess final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ReparentProcess, "Move a process")
public:
  //! @p target: an IntervalModel or a process that is a host.
  ReparentProcess(
      const Process::ProcessModel& proc, const QObject& target,
      std::optional<QPointF> position);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Id<Process::ProcessModel>& newProcessId() const noexcept { return m_newId; }
  const ObjectPath& target() const noexcept { return m_tgt; }
  //! Until it has moved
  Process::ProcessModel* process(const score::DocumentContext& ctx) const;

  //! Whether @p proc can go into @p target: from and to an interval or a
  //! host, not into itself or what it holds.
  static bool canMove(const Process::ProcessModel& proc, const QObject& target) noexcept;
  //! Whether `object` is `container`, or somewhere in it
  static bool isInside(const QObject& object, const QObject& container) noexcept;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  ObjectPath m_src, m_tgt;
  Id<Process::ProcessModel> m_oldId, m_newId;
  //! Among its siblings
  int m_oldIndex{-1};
  ScenePlacements m_oldScenes;
  QString m_oldName;
  score::ColorRef m_oldColor;
  QPointF m_oldPos, m_newPos;
  QSizeF m_oldSize;
  TimeVal m_oldDuration;
  //! Of the processes inside it, parents first.
  std::vector<TimeVal> m_innerDurations;
  Scenario::Rack m_oldSmall, m_tgtSmall;
  Scenario::FullRack m_oldFull, m_tgtFull;
  bool m_oldVisible{}, m_tgtVisible{};
};

class DropChildProcesses final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DropChildProcesses, "Drop child processes")
};

/**
 * @brief Replaces every child of a host and the cables inside it.
 *
 * @p data is a JSON object: `"Children"` (an array of processes; `"Nodes"` in
 * Nodal presets) and `"Cables"` (as written by Process::cablesToCopy).
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ReplaceAllChildProcesses final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), ReplaceAllChildProcesses, "Replace all child processes")
public:
  ReplaceAllChildProcesses(const Process::ProcessModel& host, const QByteArray& data);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Process::ProcessModel> m_path;
  QByteArray m_oldBlock, m_newBlock;
  std::vector<std::pair<Id<Process::Cable>, Process::CableData>> m_oldCables,
      m_newCables;
};

//! What a host that has a preset loaded has in time: see LoadHostPreset.
class HostPresetContent final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), HostPresetContent, "Load a preset")
};

/**
 * @brief Loads on a host a preset whose children are not the ones it has.
 *
 * At every level, a child that is the same in the preset is left alone, and
 * goes on playing; one of the same kind with the same ports is edited; the
 * others are removed and made. The same goes for what tracks, launchers and
 * scenarios have, and for the cables inside the host. The host's part of the
 * preset (script, controls) is loaded if it is not the same, as
 * LoadPresetWithCablesBackup does, its cables matched again on its new ports.
 * Undo gives back everything that was there, with every cable, inside and to
 * the rest of the document.
 *
 * A preset that keeps the children (hostPresetKeepsChildren) does not need
 * this: see loadHostPresetChildren.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT LoadHostPreset final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), LoadHostPreset, "Load a preset")
public:
  LoadHostPreset(
      const Process::ProcessModel& host, Process::Preset preset,
      const score::DocumentContext& ctx);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  using SavedProcesses = std::vector<std::pair<Id<Process::ProcessModel>, QByteArray>>;
  //! Of a host, at any level
  struct Children
  {
    Path<Process::ProcessModel> host;
    SavedProcesses removed, added;
    std::vector<Id<Process::ProcessModel>> before, after;
  };
  //! A port without its cables
  struct PortState
  {
    int32_t id{};
    QString name;
    State::AddressAccessor address;
    QByteArray data;
    double gain{};
    Process::pan_weight pan;
    int32_t upmixMode{}, upmixChannels{};
    //! Those of the gain and of the pan
    std::vector<PortState> inner;
    bool operator==(const PortState&) const noexcept = default;
  };
  struct ProcessState
  {
    QByteArray metadata;
    QPointF position;
    TimeVal startOffset, loopDuration;
    int32_t nodeState{};
    bool loops{}, scriptable{};
    std::vector<PortState> inlets, outlets;
    std::optional<Process::Preset> preset;
  };
  struct EditedProcess
  {
    Path<Process::ProcessModel> process;
    ProcessState before, after;
  };
  struct EditedCable
  {
    Id<Process::Cable> id;
    int32_t orderBefore{}, orderAfter{};
    bool enabledBefore{}, enabledAfter{};
  };

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  struct Plan;
  void setCables(const score::DocumentContext& ctx, bool after) const;

  Path<Process::ProcessModel> m_path;
  //! The host's own part of both presets: without children.
  Process::Preset m_old, m_new;
  Process::SavedName m_oldName;
  SavedBuses m_buses;
  bool m_ownChanges{};
  //! Hosts before those they have
  std::vector<Children> m_children;
  std::vector<EditedProcess> m_edited;
  std::vector<EditedCable> m_editedCables;
  HostPresetContent m_content;
  std::vector<Dataflow::SavedPort> m_oldInlets, m_oldOutlets;
  //! Of what goes away or changes. On the host's own ports, to the rest of the
  //! document.
  Dataflow::SerializedCables m_oldOwnCables;
  //! Between the host's own ports and its children.
  Dataflow::SerializedCables m_oldInnerCables;
  //! On the children only: between them and to the rest of the document.
  Dataflow::SerializedCables m_oldChildCables;
  Dataflow::SerializedCables m_newCables;
  //! Those of m_oldChildCables that go out of the host, when the preset has
  //! the same children: they stay where their ports are still there.
  Dataflow::SerializedCables m_keptCables;
};

/**
 * @brief Whether loading @p preset keeps the children of @p host.
 *
 * It does when it has no children (they are then left alone), or the same
 * ones: same ids and kinds of process at every level, same ports, same cables
 * inside the host, and nothing with a timeline, whose preset is not made of
 * values. Only values change then, those of the cables included: nothing is
 * removed or created, and cables stay.
 */
SCORE_PLUGIN_SCENARIO_EXPORT
bool hostPresetKeepsChildren(
    const Process::ProcessModel& host, const Process::Preset& preset);

//! The host's own part of a preset: without what it says of children.
SCORE_PLUGIN_SCENARIO_EXPORT
Process::Preset hostPresetOwnPart(Process::Preset preset);

/**
 * @brief What a host's loadPreset does with the children of a preset.
 *
 * Without children in @p data, nothing. With the same children as the host
 * has (hostPresetKeepsChildren), each one is given the values of its
 * counterpart through its own preset. Else they are replaced, as
 * ReplaceAllChildProcesses does; LoadHostPreset is the undoable way.
 */
SCORE_PLUGIN_SCENARIO_EXPORT
void loadHostPresetChildren(Process::ProcessModel& host, const QByteArray& data);

//! The children of @p host and the cables between them, in the format
//! ReplaceAllChildProcesses reads.
SCORE_PLUGIN_SCENARIO_EXPORT
void writeHostContent(JSONReader& r, const Process::ProcessModel& host);

//! Reads children written by writeHostContent (or a Nodal preset's "Nodes")
//! into @p host, outside of any command.
SCORE_PLUGIN_SCENARIO_EXPORT
void loadHostChildren(
    const rapidjson::Value& obj, Process::ProcessModel& host,
    const score::DocumentContext& ctx);
}
