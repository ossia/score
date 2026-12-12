#pragma once
#include <Scenario/Commands/ScriptEditCommand.hpp>

#include <JS/Commands/JSCommandFactory.hpp>
#include <JS/JSProcessModel.hpp>
#include <score/command/AggregateCommand.hpp>
namespace JS
{
class EditScript
    : public Scenario::EditScript<JS::ProcessModel, JS::ProcessModel::p_program>
{
  SCORE_COMMAND_DECL(CommandFactoryName(), EditScript, "Edit a JS script")
public:
  using Scenario::EditScript<JS::ProcessModel, JS::ProcessModel::p_program>::EditScript;
};

//! Takes the current version of the file a script came from. Undoing it goes
//! back to the version the script was taken from before, as well as to its
//! text, so that the update is offered again.
class UpdateScriptFromFile final
    : public Scenario::EditScript<JS::ProcessModel, JS::ProcessModel::p_program>
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), UpdateScriptFromFile, "Update a JS script from its file")
  using base_type = Scenario::EditScript<JS::ProcessModel, JS::ProcessModel::p_program>;

public:
  UpdateScriptFromFile(
      const JS::ProcessModel& model, const JS::QmlSource& fromFile,
      const score::DocumentContext& ctx)
      : base_type{model, fromFile, ctx}
      , m_path{model}
      , m_oldRootHash{model.rootHash()}
      , m_newRootHash{JS::ProcessModel::sourceHash(fromFile)}
  {
  }

private:
  void undo(const score::DocumentContext& ctx) const override
  {
    m_path.find(ctx).setRootHash(m_oldRootHash);
    base_type::undo(ctx);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    m_path.find(ctx).setRootHash(m_newRootHash);
    base_type::redo(ctx);
  }

  void serializeImpl(DataStreamInput& s) const override
  {
    base_type::serializeImpl(s);
    s << m_path << m_oldRootHash << m_newRootHash;
  }

  void deserializeImpl(DataStreamOutput& s) override
  {
    base_type::deserializeImpl(s);
    s >> m_path >> m_oldRootHash >> m_newRootHash;
  }

  Path<JS::ProcessModel> m_path;
  uint64_t m_oldRootHash{};
  uint64_t m_newRootHash{};
};
}

namespace score
{
template <>
struct StaticPropertyCommand<JS::ProcessModel::p_program> : JS::EditScript
{
  using EditScript::EditScript;
};
}

// State commands
namespace JS
{
class UpdateStateElement : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), UpdateStateElement, "Update a JS state element")
public:
  using score::Command::Command;
  UpdateStateElement(const JS::ProcessModel& obj, const QString& k, const ossia::value& v)
      : m_path{obj}
      , m_k{k}
      , m_new{v}
  {
    const auto& cur = obj.state();
    if(auto it = cur.find(k); it != cur.end()) {
      m_old = it->second;
    }
  }

  ~UpdateStateElement() override { }

  bool compatible(const JS::ProcessModel& obj, const QString& k, const ossia::value& v) const noexcept
  {
    return m_k == k;
  }

  void update(const JS::ProcessModel& obj, const QString& k, const ossia::value& v)
  {
    m_new = v;
  }

  void undo(const score::DocumentContext& ctx) const final override
  {
    m_path.find(ctx).updateState(m_k, m_old);
  }

  void redo(const score::DocumentContext& ctx) const final override
  {
    m_path.find(ctx).updateState(m_k, m_new);
  }

private:
  void serializeImpl(DataStreamInput& s) const final override
  {
    s << m_path << m_k << m_old << m_new;
  }

  void deserializeImpl(DataStreamOutput& s) final override
  {
    s >> m_path >> m_k >> m_old >> m_new;
  }

  Path<JS::ProcessModel> m_path;
  QString m_k;
  ossia::value m_old;
  ossia::value m_new;
};

class UpdateStateMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), UpdateStateMacro, "Update JS state")
};
}

PROPERTY_COMMAND_T(JS, ReplaceState, ProcessModel::p_state, "Replace JS state")
SCORE_COMMAND_DECL_T(JS::ReplaceState)
