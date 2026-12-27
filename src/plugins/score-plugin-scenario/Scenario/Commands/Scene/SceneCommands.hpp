#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/State/MessageNode.hpp>

#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Scenario
{
struct SceneSource;
class StateModel;
namespace Command
{
class Macro;

//! What the commands on the scenes of an interval share: the settings of the
//! intervals, the states and the inlets they change, before and after.
class SCORE_PLUGIN_SCENARIO_EXPORT SceneCommand : public score::Command
{
public:
  void undo(const score::DocumentContext& ctx) const final override;
  void redo(const score::DocumentContext& ctx) const final override;

protected:
  SceneCommand() = default;
  explicit SceneCommand(const IntervalModel& interval);

  void serializeImpl(DataStreamInput& s) const final override;
  void deserializeImpl(DataStreamOutput& s) final override;

  Process::SceneSettings& settings() noexcept { return *m_intervals.front().after; }

  //! Same, for what adds a scene: the interval plays them from then on.
  Process::SceneSettings& ownSettings() noexcept;

  //! Once the settings are those after the edit: the sequencers of the interval have
  //! a pattern for each scene. `copies`: see Process::SceneChange
  void editPatterns(
      const IntervalModel& interval,
      ossia::flat_map<Id<Process::Scene>, Id<Process::Scene>> copies = {});
  //! Once what the interval plays is set: what follows scenes in it goes from those of
  //! `from`, which can be nothing, to these, by the names.
  void changeLevel(const IntervalModel& interval, const SceneSource& from);

  struct IntervalEdit
  {
    Path<IntervalModel> path;
    std::optional<Process::SceneSettings> before, after;
    bool ownBefore{}, ownAfter{};
    //! The processes of the scenes that are only there before
    mutable std::vector<std::pair<Id<Process::Scene>, QByteArray>> removed;
  };
  struct StateEdit
  {
    Path<StateModel> path;
    Process::MessageNode before, after;
  };
  struct FollowEdit
  {
    Path<Process::Inlet> path;
    std::optional<Process::SceneFollow> before, after;
  };
  std::vector<IntervalEdit> m_intervals;
  std::vector<StateEdit> m_states;
  std::vector<FollowEdit> m_inlets;
  struct SentEdit
  {
    Path<Process::ProcessModel> path;
    LocalTree::AddressHolder::PlacedValues before, after;
  };
  std::vector<SentEdit> m_sent;
  //! Of the sequencers, and of the other processes that have something for each scene
  std::vector<std::unique_ptr<score::Command>> m_contents;
};

//! Which scenes the interval plays. With Own, it gets back the ones it had, else a copy
//! of those it played, or a first one. With Parent it keeps them, unused.
class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneLevel final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneLevel, "Choose the scenes")
public:
  SetSceneLevel(const IntervalModel& interval, SceneLevel level);
};

class SCORE_PLUGIN_SCENARIO_EXPORT AddScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddScene, "Add a scene")
public:
  //! -1: at the end
  AddScene(const IntervalModel& interval, QString name, int index = -1);
  //! For the timeline: the first scene of the interval starts with it, and lasts
  //! until another one.
  static std::unique_ptr<AddScene> inTime(const IntervalModel& interval, QString name);
  Id<Process::Scene> scene() const noexcept { return m_scene; }

private:
  Id<Process::Scene> m_scene;
};

//! For what is played by scenes, once it is added by hand to an interval: submits
//! the first scene, from its start, if it plays none. Returns whether it did. It goes
//! in Process::ProcessFactory::begin, with the rest of what the process begins with.
SCORE_PLUGIN_SCENARIO_EXPORT
bool addFirstScene(
    const IntervalModel& interval, const std::function<void(score::Command*)>& submit);

//! What a sequencer that is added by hand begins with: a pattern for each scene that it
//! plays in. If there is none, its interval gets a first one.
SCORE_PLUGIN_SCENARIO_EXPORT
void beginPatterns(
    const Process::ProcessModel& sequencer,
    const std::function<void(score::Command*)>& submit);

//! Right after it, under another name. The inlets inside the interval take the
//! same values in both. See duplicateScene for the clips.
class SCORE_PLUGIN_SCENARIO_EXPORT DuplicateScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DuplicateScene, "Duplicate a scene")
public:
  DuplicateScene(const IntervalModel& interval, const Id<Process::Scene>& scene);
  //! Not set if there is no such scene
  const std::optional<Id<Process::Scene>>& copy() const noexcept { return m_copy; }

private:
  std::optional<Id<Process::Scene>> m_copy;
};

class SCORE_PLUGIN_SCENARIO_EXPORT DuplicateSceneMacro final
    : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DuplicateSceneMacro, "Duplicate a scene")
};

//! The scene along with what the processes that play in it have for it: the clips
//! of the launchers... Returns the copy, if there is such a scene.
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<Id<Process::Scene>> duplicateScene(
    Macro& macro, const IntervalModel& interval, const Id<Process::Scene>& scene);

//! With its settings, after the ones that are there. It keeps its name if no other scene
//! has it.
class SCORE_PLUGIN_SCENARIO_EXPORT PasteScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteScene, "Paste a scene")
public:
  //! `index`: where it goes, -1 for the end. `keepId`: if it is free
  PasteScene(
      const IntervalModel& interval, const Process::Scene& scene, int index, bool keepId);

  const Id<Process::Scene>& scene() const noexcept { return m_scene; }

private:
  Id<Process::Scene> m_scene;
};

//! The scene with its settings, and what the processes that play in it have for it: the
//! clips of all the launchers, the pattern of each sequencer. For the clipboard, as score::mime::scene(): a saved scene
//! with "Contents" beside its settings, which it can be without.
//! @{
SCORE_PLUGIN_SCENARIO_EXPORT
void copyScene(
    JSONReader& r, const IntervalModel& interval, const Id<Process::Scene>& scene);
//! Removes all that copyScene() copies.
SCORE_PLUGIN_SCENARIO_EXPORT
void cutScene(
    Macro& macro, const IntervalModel& interval, const Id<Process::Scene>& scene);
//! Each process takes what the one at the same place had: that of the same path in the
//! same document, else the one of the same rank among those of its kind. Empty if it is
//! not a scene.
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<Id<Process::Scene>> pasteScene(
    Macro& macro, const IntervalModel& interval, const rapidjson::Value& copy,
    int index = -1);
//! @}

//! Its markers go with it. What else refers to it is left as it is, and works
//! again on undo.
class SCORE_PLUGIN_SCENARIO_EXPORT RemoveScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveScene, "Remove a scene")
public:
  RemoveScene(const IntervalModel& interval, const Id<Process::Scene>& scene);
};

//! The scene starts by itself at this date of the interval. A marker there gets
//! this scene.
class SCORE_PLUGIN_SCENARIO_EXPORT AddSceneMarker final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddSceneMarker, "Set a scene marker")
public:
  AddSceneMarker(
      const IntervalModel& interval, const TimeVal& date,
      const Id<Process::Scene>& scene);
};

class SCORE_PLUGIN_SCENARIO_EXPORT AddSceneAndMarker final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddSceneAndMarker, "Add a scene and its marker")
public:
  AddSceneAndMarker(
      const IntervalModel& interval, const TimeVal& date, const QString& name);
  Id<Process::Scene> scene() const noexcept { return m_scene; }

private:
  Id<Process::Scene> m_scene;
};

//! The scene that was copied starts at this date. It is that of the interval which
//! has its name, else a new one like it.
class SCORE_PLUGIN_SCENARIO_EXPORT PasteSceneMarker final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteSceneMarker, "Paste a scene")
public:
  PasteSceneMarker(
      const IntervalModel& interval, const TimeVal& date, const Process::Scene& scene);
};

class SCORE_PLUGIN_SCENARIO_EXPORT RemoveSceneMarker final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveSceneMarker, "Remove a scene marker")
public:
  RemoveSceneMarker(const IntervalModel& interval, const TimeVal& date);
};

//! Stays where it is if there is another one at the new date.
class SCORE_PLUGIN_SCENARIO_EXPORT MoveSceneMarker final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MoveSceneMarker, "Move a scene marker")
public:
  MoveSceneMarker(
      const IntervalModel& interval, const TimeVal& from, const TimeVal& to);
  void update(const IntervalModel& interval, const TimeVal& from, const TimeVal& to);

private:
  void place(const TimeVal& from, const TimeVal& to);
};

//! The states and scenes that launch it by its name get the new one.
class SCORE_PLUGIN_SCENARIO_EXPORT RenameScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RenameScene, "Rename a scene")
public:
  RenameScene(
      const IntervalModel& interval, const Id<Process::Scene>& scene, QString name);
};

class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneColor final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneColor, "Set the color of a scene")
public:
  SetSceneColor(
      const IntervalModel& interval, const Id<Process::Scene>& scene,
      score::ColorRef color);
};

class SCORE_PLUGIN_SCENARIO_EXPORT MoveScene final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MoveScene, "Move a scene")
public:
  MoveScene(const IntervalModel& interval, const Id<Process::Scene>& scene, int index);
};

class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneMessages final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneMessages, "Edit the state of a scene")
public:
  SetSceneMessages(
      const IntervalModel& interval, const Id<Process::Scene>& scene,
      State::MessageList messages);
};

class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneComment final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneComment, "Set the comment of a scene")
public:
  SetSceneComment(
      const IntervalModel& interval, const Id<Process::Scene>& scene, QString comment);
};

//! What launches the scene besides the hand, active from then on. An empty
//! expression: nothing.
class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneTrigger final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneTrigger, "Set the trigger of a scene")
public:
  SetSceneTrigger(
      const IntervalModel& interval, const Id<Process::Scene>& scene,
      State::Expression trigger);
};

//! Turns the trigger on or off: it stays as it is meanwhile.
class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneTriggerActive final : public SceneCommand
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), SetSceneTriggerActive,
      "Enable or disable the trigger of a scene")
public:
  SetSceneTriggerActive(
      const IntervalModel& interval, const Id<Process::Scene>& scene, bool active);
};

//! Follows by hand what the addresses of the scenes point to.
class SCORE_PLUGIN_SCENARIO_EXPORT ChangeSceneAddresses final : public SceneCommand
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), ChangeSceneAddresses, "Change addresses in scenes")
public:
  ChangeSceneAddresses(const IntervalModel& interval, Process::SceneSettings scenes);
};

class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneSettings final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneSettings, "Change scene settings")
public:
  SetSceneSettings(
      const IntervalModel& interval, std::optional<double> quantization,
      std::chrono::milliseconds lateTolerance);
};

//! What a scene waits for; empty: as the scenes of the interval.
class SCORE_PLUGIN_SCENARIO_EXPORT SetSceneLaunch final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneLaunch, "Change scene settings")
public:
  SetSceneLaunch(
      const IntervalModel& interval, const Id<Process::Scene>& scene,
      std::optional<double> quantization,
      std::optional<std::chrono::milliseconds> lateTolerance);
};

//! Adds the scenes that the interval does not have yet, by name.
class SCORE_PLUGIN_SCENARIO_EXPORT MergeScenes final : public SceneCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MergeScenes, "Add scenes")
public:
  MergeScenes(const IntervalModel& interval, const Process::SceneSettings& scenes);
  const Process::SceneMapping& mapping() const noexcept { return m_mapping; }

private:
  Process::SceneMapping m_mapping;
};
}
}
