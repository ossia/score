#pragma once
#include <score/command/AggregateCommand.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <QDebug>

#include <exception>
#include <functional>
#include <memory>
#include <vector>

namespace score
{
/**
 * @brief The commands pushed while another one was applied, in order
 *
 * The other one can be updated and applied several times, during a drag. It is
 * always undone last, as its old state is that of before the first time.
 */
struct NestedCommands
{
  std::vector<std::unique_ptr<Command>> commands;

  //! How many of `commands` were there the last time the other one was applied
  int before{};

  //! Whether the other one was applied yet, and is being applied
  bool applied{};
  bool applying{};
};

//! What an edit caused may be about an object that this edit deleted afterwards.
//! It has nothing to restore then: undoing the edit brings back the object of before.
template <typename F>
void ifStillThere(F&& f)
{
  try
  {
    f();
  }
  catch(const std::exception& e)
  {
    qDebug() << "Nested edit skipped:" << e.what();
  }
}

//! Takes each command as it is pushed
using NestedSink = std::function<void(Command*)>;

/**
 * @brief An edit, and those that were made while it was applied
 *
 * E.g. by a script that follows the control that the edit changes. Named as the
 * edit that caused the others.
 *
 * Redo goes through what was seen: the edit, what it caused before its last
 * update, the edit once more, what this caused.
 */
class NestedEdits final : public AggregateCommand
{
public:
  NestedEdits() noexcept = default;
  NestedEdits(Command* cause, NestedCommands&& nested)
  {
    addCommand(cause);
    for(auto& cmd : nested.commands)
      addCommand(cmd.release());
    m_before = nested.before;
    nested = {};
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    undoCaused(ctx);
    if(!m_cmds.empty())
      m_cmds.front()->undo(ctx);
  }

  //! The edit that caused the others, null in an empty one
  const Command* cause() const noexcept
  {
    return m_cmds.empty() ? nullptr : m_cmds.front();
  }

  //! Undoes the others only, for an owner that does not need to undo the cause
  void undoCaused(const score::DocumentContext& ctx) const
  {
    for(auto it = m_cmds.rbegin(); it != m_cmds.rend() && *it != m_cmds.front(); ++it)
      ifStillThere([&] { (*it)->undo(ctx); });
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    int done = 0;
    for(const auto* cmd : m_cmds)
    {
      if(done == 0)
        cmd->redo(ctx);
      else
        ifStillThere([&] { cmd->redo(ctx); });
      if(done > 0 && done == m_before)
        m_cmds.front()->redo(ctx);
      done++;
    }
  }

  static const CommandGroupKey& static_parentKey() noexcept
  {
    static const CommandGroupKey var{"Core"};
    return var;
  }
  static const CommandKey& static_key() noexcept
  {
    static const CommandKey var{"NestedEdits"};
    return var;
  }

  const CommandGroupKey& parentKey() const noexcept override
  {
    return static_parentKey();
  }
  const CommandKey& key() const noexcept override { return static_key(); }
  QString description() const override
  {
    return m_cmds.empty() ? QString{} : m_cmds.front()->description();
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    AggregateCommand::serializeImpl(s);
    s << m_before;
  }
  void deserializeImpl(DataStreamOutput& s) override
  {
    AggregateCommand::deserializeImpl(s);
    s >> m_before;
  }

private:
  int m_before{};
};
}
