#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace Scenario::Command
{
//! It runs each time the scene starts.
class SCORE_PLUGIN_SCENARIO_EXPORT AddSceneProcess final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddSceneProcess, "Add a process to a scene")
public:
  AddSceneProcess(
      const SceneModel& scene, UuidKey<Process::ProcessModel> process, QString data);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  const Id<Process::ProcessModel>& processId() const noexcept { return m_id; }

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<SceneModel> m_path;
  UuidKey<Process::ProcessModel> m_process;
  QString m_data;
  Id<Process::ProcessModel> m_id;
};

class SCORE_PLUGIN_SCENARIO_EXPORT RemoveSceneProcess final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), RemoveSceneProcess, "Remove a process from a scene")
public:
  explicit RemoveSceneProcess(const Process::ProcessModel& process);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<SceneModel> m_path;
  Id<Process::ProcessModel> m_id;
  QByteArray m_data;
};

//! As an array
SCORE_PLUGIN_SCENARIO_EXPORT
void saveSceneProcesses(JSONReader& r, const SceneModel& scene);

//! Those which were saved, in a scene that has none.
class SCORE_PLUGIN_SCENARIO_EXPORT LoadSceneProcesses final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), LoadSceneProcesses, "Copy the processes of a scene")
public:
  LoadSceneProcesses(const SceneModel& scene, QByteArray saved);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<SceneModel> m_path;
  QByteArray m_saved;
};
}
