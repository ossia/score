#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/Slot.hpp>

#include <score/command/Command.hpp>
#include <score/model/ColorReference.hpp>
#include <score/model/path/ObjectPath.hpp>

#include <QByteArray>

#include <utility>
#include <vector>

#include <score_plugin_scenario_export.h>

#include <QPointF>

#include <score_plugin_scenario_export.h>

#include <optional>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
}
namespace Scenario::Command
{
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MoveProcess final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), MoveProcess, "Move a process")
public:
  MoveProcess(
      const IntervalModel& src, const IntervalModel& tgt,
      Id<Process::ProcessModel> processId, bool addSlot = true);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Path<IntervalModel>& source() const { return m_src; }
  const Path<IntervalModel>& target() const { return m_tgt; }
  const Id<Process::ProcessModel>& oldProcessId() const { return m_oldId; }
  const Id<Process::ProcessModel>& newProcessId() const { return m_newId; }

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<IntervalModel> m_src, m_tgt;
  Id<Process::ProcessModel> m_oldId, m_newId;
  int m_oldIndex{-1};
  std::vector<std::pair<std::vector<ObjectIdentifier>, QByteArray>> m_oldScenes;
  score::ColorRef m_oldColor;
  Scenario::Rack m_oldSmall, m_tgtSmall;
  Scenario::FullRack m_oldFull, m_tgtFull;
  std::optional<QPointF> m_oldCenter, m_tgtCenter;
  double m_oldScale{1.}, m_tgtScale{1.};
  bool m_addedSlot{};
  bool m_oldVisible{}, m_tgtVisible{};
};
}
