#pragma once
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/Dispatchers/OpenGesture.hpp>
#include <score/command/Dispatchers/SendStrategy.hpp>
#include <score/selection/SelectionStack.hpp>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

// Creates commands on a list and keep updating the latest command
// up to the next new command.
namespace RollbackStrategy
{
struct Simple
{
  static void
  rollback(const score::DocumentContext& ctx, const std::vector<score::Command*>& cmds)
  {
    if(cmds.empty())
      return;

    for(int i = cmds.size() - 1; i >= 0; --i)
    {
      cmds[i]->undo(ctx);
    }
  }
};
}

/**
 * @brief The MultiOngoingCommandDispatcher class
 *
 * Used for complex real-time editing.
 * This dispatcher has an array of commands :
 * as long as the commands sent through submit
 * are mergeable, they will be merged with the latest command on the array.
 *
 * When a new command is encountered, it is put in a new place in the array.
 */
class MultiOngoingCommandDispatcher final : public ICommandDispatcher
{
public:
  MultiOngoingCommandDispatcher(const score::CommandStackFacade& stack)
      : ICommandDispatcher{stack}
      , m_gesture{stack}
  {
  }

  void submit(score::Command* cmd) { submitNew(cmd); }

  void submitQuiet(score::Command* cmd)
  {
    if(m_gesture.applying())
    {
      stack().push(cmd);
      return;
    }
    stack().disableActions();
    m_gesture.begin(std::unique_ptr<score::Command>{cmd});
  }

  template <typename TheCommand, typename... Args>
  void submit(Args&&... args)
  {
    const auto last = m_gesture.last();
    if(!last || last->key() != TheCommand::static_key())
    {
      submitNew(new TheCommand(std::forward<Args>(args)...));
      return;
    }

    auto cmd = safe_cast<TheCommand*>(last);
    if constexpr(requires { bool(cmd->compatible(std::forward<Args>(args)...)); })
    {
      if(!cmd->compatible(std::forward<Args>(args)...))
      {
        submitNew(new TheCommand(std::forward<Args>(args)...));
        return;
      }
    }
    cmd->update(std::forward<Args>(args)...);
    m_gesture.apply();
  }

  // Give it something that behaves like AggregateCommand
  template <typename CommitCommand>
  void commit()
  {
    // What is submitted while a command is applied does not end the edition
    if(m_gesture.last() && !m_gesture.applying())
    {
      auto theCmd = new CommitCommand;
      for(auto& [cmd, nested] : m_gesture.take())
      {
        if(nested.commands.empty())
          theCmd->addCommand(cmd.release());
        else
          theCmd->addCommand(new score::NestedEdits{cmd.release(), std::move(nested)});
      }

      stack().push(theCmd, {});

      stack().enableActions();
    }
  }

  template <typename RollbackStrategy = RollbackStrategy::Simple>
  void rollback()
  {
    // What the undo causes may submit here
    auto cmds = m_gesture.take();
    stack().revert({}, [&] {
      for(auto it = cmds.rbegin(); it != cmds.rend(); ++it)
      {
        stack().revert(std::move(it->nested), [&] {
          RollbackStrategy::rollback(stack().context(), {it->cmd.get()});
        });
      }
    });

    stack().enableActions();
  }

private:
  void submitNew(score::Command* cmd)
  {
    // Submitted while the last one is applied: an edit that this one causes
    if(m_gesture.applying())
    {
      stack().redoAndPush(cmd);
      return;
    }

    stack().disableActions();
    m_gesture.begin(std::unique_ptr<score::Command>{cmd});
    m_gesture.applyNew();
  }

  score::OpenGesture m_gesture;
};
