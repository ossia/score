#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/ScenarioDocument/SavedBuses.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>
#include <score/tools/std/Optional.hpp>

#include <QByteArray>
struct DataStreamInput;
struct DataStreamOutput;
namespace Process
{
class ProcessModel;
}

#include <score_plugin_scenario_export.h>

namespace Scenario
{
class IntervalModel;
namespace Command
{
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT RemoveProcessFromInterval final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveProcessFromInterval, "Remove a process")
public:
  RemoveProcessFromInterval(
      const IntervalModel& cst, Id<Process::ProcessModel> processId);
  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<IntervalModel> m_path;
  Id<Process::ProcessModel> m_processId;
  //! Among the processes
  int m_position{-1};
  QByteArray m_serializedProcessData;
  Dataflow::SerializedCables m_cables;
  SavedBuses m_buses;

  Rack m_smallView;
  std::optional<QPointF> m_nodalCenter;
  double m_nodalScale{1.};
  FullRack m_fullView;
  bool m_smallViewVisible{};
};

class RemoveProcessAndKeepLinked final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), RemoveProcessAndKeepLinked, "Remove process from chain")
public:
  void undo(const score::DocumentContext& ctx) const override
  {
    const SoloMuteScope solos{ctx};
    AggregateCommand::undo(ctx);
  }
};

class RemoveMultipleProcessesFromInterval final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), RemoveMultipleProcessesFromInterval, "Remove processes")
public:
  void undo(const score::DocumentContext& ctx) const override
  {
    const SoloMuteScope solos{ctx};
    AggregateCommand::undo(ctx);
  }
};
}
}
