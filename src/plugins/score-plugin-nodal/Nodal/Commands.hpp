#pragma once
#include <Process/ProcessList.hpp>

#include <Scenario/Document/ScenarioDocument/SavedBuses.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>
#include <Nodal/CommandFactory.hpp>
#include <Nodal/Process.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/AggregateCommand.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <score_plugin_deviceexplorer_export.h>
#include <score_plugin_nodal_export.h>

namespace Nodal
{
class Model;

class DropNodesMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), DropNodesMacro, "Drop nodes")
};

class SCORE_PLUGIN_NODAL_TEST_EXPORT CreateNode final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), CreateNode, "Create a node")
public:
  CreateNode(
      const Nodal::Model& process, QPointF position,
      const UuidKey<Process::ProcessModel>& uuid, const QString& dat,
      Id<Process::ProcessModel>);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Id<Process::ProcessModel>& nodeId() const noexcept { return m_createdNodeId; }

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Nodal::Model> m_path;
  QPointF m_pos;
  UuidKey<Process::ProcessModel> m_uuid;
  QString m_data;

  Id<Process::ProcessModel> m_createdNodeId;
};

class SCORE_PLUGIN_NODAL_EXPORT RemoveNode final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveNode, "Remove a node")
public:
  RemoveNode(const Nodal::Model& p, const Process::ProcessModel& n);

private:
  void undo(const score::DocumentContext& ctx) const override;

  void redo(const score::DocumentContext& ctx) const override;

  void serializeImpl(DataStreamInput& s) const override;

  void deserializeImpl(DataStreamOutput& s) override;

  Path<Nodal::Model> m_path;
  Id<Process::ProcessModel> m_id;
  QByteArray m_block;
  Dataflow::SerializedCables m_cables;
  Scenario::SavedBuses m_buses;
};

class RemoveNodes final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveNodes, "Remove nodes")
public:
  void undo(const score::DocumentContext& ctx) const override
  {
    const Scenario::SoloMuteScope solos{ctx};
    AggregateCommand::undo(ctx);
  }
};

class ReplaceAllNodes final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ReplaceAllNodes, "Replace all nodes")
public:
  // Expected data format: see Nodal::Model::savePreset
  ReplaceAllNodes(const Nodal::Model& p, const QByteArray& new_data);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Nodal::Model> m_path;
  QByteArray m_old_block, m_new_block;
  Dataflow::SerializedCables m_old_cables, m_new_cables;
};

//! Adds copied processes, with the cables between them, as nodes: the copy of
//! copyProcesses, under new identifiers, their layout kept and moved by
//! `offset`.
class SCORE_PLUGIN_NODAL_TEST_EXPORT PasteNodes final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), PasteNodes, "Paste nodes")
public:
  PasteNodes(const Nodal::Model& p, const rapidjson::Value& copy, QPointF offset);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const std::vector<Id<Process::ProcessModel>>& nodeIds() const noexcept
  {
    return m_ids;
  }

  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Nodal::Model> m_path;
  std::vector<QByteArray> m_nodes;
  std::vector<Id<Process::ProcessModel>> m_ids;
  Dataflow::SerializedCables m_cables;
};
}
