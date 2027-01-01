#pragma once
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_scenario_export.h>

namespace Dataflow
{
//! Adds a port to a process that has UserPortList for userPorts().
class SCORE_PLUGIN_SCENARIO_EXPORT AddUserPort final : public score::Command
{
  SCORE_COMMAND_DECL(Scenario::Command::CommandFactoryName(), AddUserPort, "Add a port")
public:
  //! \p position: among those that the user gave, at the end by default.
  AddUserPort(
      const Process::ProcessModel& proc, bool input, Process::PortType type, QString name,
      Id<Process::Port> id, int position = -1);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Id<Process::Port>& portId() const noexcept { return m_id; }

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::ProcessModel> m_path;
  QString m_name;
  Id<Process::Port> m_id;
  int32_t m_position{-1};
  Process::PortType m_type{};
  bool m_input{};
};

//! Removes such a port, with its cables on both sides.
class SCORE_PLUGIN_SCENARIO_EXPORT RemoveUserPort final : public score::Command
{
  SCORE_COMMAND_DECL(
      Scenario::Command::CommandFactoryName(), RemoveUserPort, "Remove a port")
public:
  RemoveUserPort(
      const Process::ProcessModel& proc, const Process::Port& port,
      const score::DocumentContext& ctx);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::ProcessModel> m_path;
  Id<Process::Port> m_id;
  QByteArray m_port;
  SerializedCables m_cables;
  QByteArray m_counterpart;
  //! What was cabled to this output of clips: it propagates when they have none.
  std::vector<Path<Process::Outlet>> m_propagated;
  int32_t m_position{};
  bool m_input{};
};

//! Shows, in the node of the inputs or of the outputs, the port for the audio that the
//! process has by itself: UserPortList::setOwnPortInside.
class SCORE_PLUGIN_SCENARIO_EXPORT AddOwnPortInside final : public score::Command
{
  SCORE_COMMAND_DECL(
      Scenario::Command::CommandFactoryName(), AddOwnPortInside, "Add a port")
public:
  AddOwnPortInside(const Process::ProcessModel& proc, bool input);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::ProcessModel> m_path;
  bool m_input{};
};
}
