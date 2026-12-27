#pragma once
#include <Process/Preset.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Process/Scene/ScenePatterns.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <EffectSequencer/Commands/CommandFactory.hpp>
#include <EffectSequencer/Model.hpp>

#include <memory>
#include <span>

namespace Library
{
struct PickedProcess;
}
namespace Scenario::Command
{
class Macro;
class PasteChildProcesses;
}
namespace EffectSequencer
{
//! Everything a sequencer has besides its processes, before and after.
class SCORE_PLUGIN_NODAL_EXPORT EditLanes final : public score::Command
{
  SCORE_COMMAND_DECL_KEY(CommandFactoryName(), EditLanes)
public:
  QString description() const override;
  EditLanes(const Model& model, std::vector<Lane> lanes);
  EditLanes(const Model& model, std::vector<Lane> lanes, std::vector<Pattern> patterns);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void update(const Model&, std::vector<Lane> lanes) { m_newLanes = std::move(lanes); }

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Model> m_model;
  std::vector<Lane> m_oldLanes, m_newLanes;
  std::vector<Pattern> m_oldPatterns, m_newPatterns;
  int32_t m_oldGrown{};
};

//! Edits patterns, and which one is current.
class SCORE_PLUGIN_NODAL_EXPORT EditPatterns final : public score::Command
{
  SCORE_COMMAND_DECL_KEY(CommandFactoryName(), EditPatterns)
public:
  QString description() const override;
  EditPatterns(const Model& model, std::vector<Pattern> patterns);
  EditPatterns(const Model& model, std::vector<Pattern> patterns, int current);
  //! With the ids and the scenes that go with it
  EditPatterns(const Model& model, const Process::PatternsEdit& edit);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void update(const Model& model, std::vector<Pattern> patterns);

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  void setNew(const Model& model, std::vector<Pattern> patterns);

  Path<Model> m_model;
  std::vector<Pattern> m_old, m_new;
  //! Only if the scenes have to be held to what they play.
  std::optional<Process::SceneFollow> m_oldFollow, m_newFollow;
  int m_oldCurrent{}, m_newCurrent{}, m_oldGrown{};
};

//! Selecting past the end makes patterns, coming back takes those away that
//! were not edited: see Model::setCurrentPattern
class SCORE_PLUGIN_NODAL_EXPORT SetCurrentPattern final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetCurrentPattern, "Change pattern")
public:
  SetCurrentPattern(const Model& model, int pattern);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void update(const Model&, int pattern) { m_new = pattern; }

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Model> m_model;
  std::vector<Pattern> m_patterns;
  int m_old{}, m_new{}, m_grown{};
};

class AddLaneMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddLaneMacro, "Add an effect lane")
};
class RemoveLaneMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveLaneMacro, "Remove an effect lane")
};
class DropEffectsMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DropEffectsMacro, "Drop effects")
};
class InsertEffectMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), InsertEffectMacro, "Add an effect")
};
class LoadLaneMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), LoadLaneMacro, "Load an effect lane")
};

class DuplicateLaneMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DuplicateLaneMacro, "Duplicate an effect lane")
};

class AddLanePortsMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddLanePortsMacro, "Add a port")
};

/**
 * One undo step each, or part of a macro. The index is the place of the lane, or -1 for the end.
 */
//! A lane made of a new process. Returns the id of the lane, 0 if there is no
//! room for it.
SCORE_PLUGIN_NODAL_EXPORT int32_t addLane(
    const Model& model, int index, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx);
//! A lane made of the process of a preset, with it.
SCORE_PLUGIN_NODAL_EXPORT int32_t addLane(
    const Model& model, int index, const Process::Preset& preset,
    const score::DocumentContext& ctx);
//! A lane made of what was chosen in the library.
SCORE_PLUGIN_NODAL_EXPORT int32_t addLane(
    const Model& model, int index, const Library::PickedProcess& picked,
    const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT int32_t addLane(
    Scenario::Command::Macro& m, const Model& model, int index,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT void
removeLane(const Model& model, int32_t id, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT void
removeLane(Scenario::Command::Macro& m, const Model& model, int32_t id);
SCORE_PLUGIN_NODAL_EXPORT void
moveLane(const Model& model, int32_t id, int index, const score::DocumentContext& ctx);
//! The lanes with this one at another place; the same if it is not there.
SCORE_PLUGIN_NODAL_EXPORT std::vector<Lane>
movedLane(const Model& model, int32_t id, int index);

//! A port in and out of this type for all the lanes; what is dragged from
//! `port`, a new cable or the ends of `moved`, goes to that of the lane that
//! hosts it. One undo step.
SCORE_PLUGIN_NODAL_EXPORT void
addLanePorts(const Model& model, Process::PortType type, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT void cableToLane(
    const Process::ProcessModel& graph, const Process::Port& port,
    std::span<Process::Cable* const> moved, const score::DocumentContext& ctx);

//! A graph among those of a preset of the sequencer or of a rack, as a new child
//! of `model`. Null if it is not there.
[[nodiscard]] std::unique_ptr<Scenario::Command::PasteChildProcesses> pasteGraph(
    const Process::ProcessModel& model, const rapidjson::Value& preset,
    const Id<Process::ProcessModel>& graph);

//! A preset of the sequencer with this lane only and without patterns: its
//! settings, its process and the cables in it.
SCORE_PLUGIN_NODAL_EXPORT Process::Preset
saveLane(const Model& model, int32_t id, const score::DocumentContext& ctx);
SCORE_PLUGIN_NODAL_EXPORT bool isLanePreset(const Process::Preset& preset);
//! The steps of a lane in each pattern: for a copy, as presets have none.
SCORE_PLUGIN_NODAL_EXPORT QByteArray saveLaneSteps(const Model& model, int32_t id);
//! Adds the first lane of a preset, of one lane or not, with the steps that were
//! saved in the patterns that are there. Returns its id, or 0 if there is none.
SCORE_PLUGIN_NODAL_EXPORT int32_t loadLane(
    const Model& model, int index, const Process::Preset& preset,
    const score::DocumentContext& ctx, const QByteArray& steps = {});
//! The same lane under it, with its steps in all the patterns. Returns its id,
//! or 0 if there is no room for it.
SCORE_PLUGIN_NODAL_EXPORT int32_t
duplicateLane(const Model& model, int32_t id, const score::DocumentContext& ctx);
}

SCORE_COMMAND_DECL_T(EffectSequencer::EditLanes)
SCORE_COMMAND_DECL_T(EffectSequencer::EditPatterns)
PROPERTY_COMMAND_T(EffectSequencer, SetRouting, Model::p_routing, "Change the routing")
SCORE_COMMAND_DECL_T(EffectSequencer::SetRouting)
