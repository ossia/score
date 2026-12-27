#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_scenario_export.h>

struct DataStreamInput;
struct DataStreamOutput;

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
class StateModel;
namespace Command
{
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT PutProcessBefore final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PutProcessBefore, "Set process position")

public:
  // Put proc2 before proc
  PutProcessBefore(
      const IntervalModel& cst, std::optional<Id<Process::ProcessModel>> proc,
      Id<Process::ProcessModel> proc2);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Scenario::IntervalModel> m_path;
  std::optional<Id<Process::ProcessModel>> m_proc;
  Id<Process::ProcessModel> m_proc2;
  int m_oldPosition{};
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT PutStateProcessBefore final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PutStateProcessBefore, "Set process position")

public:
  // Put proc2 before proc
  PutStateProcessBefore(
      const StateModel& cst, std::optional<Id<Process::ProcessModel>> proc,
      Id<Process::ProcessModel> proc2);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Scenario::StateModel> m_path;
  std::optional<Id<Process::ProcessModel>> m_proc;
  Id<Process::ProcessModel> m_proc2;
  int m_oldPosition{};
};
}
}
