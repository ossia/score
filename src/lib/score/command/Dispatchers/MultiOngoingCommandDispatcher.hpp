#pragma once
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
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
  {
  }

  ~MultiOngoingCommandDispatcher() { cleanup(m_cmds); }

  void submit(score::Command* cmd)
  {
    stack().disableActions();
    submitNew(cmd);
  }

  void submitQuiet(score::Command* cmd)
  {
    if(applying())
    {
      stack().push(cmd);
      return;
    }
    stack().disableActions();
    m_cmds.push_back({cmd, {}});
  }

  template <typename TheCommand, typename... Args>
  void submit(Args&&... args)
  {
    if(m_cmds.empty())
    {
      stack().disableActions();
      submitNew(new TheCommand(std::forward<Args>(args)...));
    }
    else
    {
      auto& [last, nested] = m_cmds.back();
      if(last->key() == TheCommand::static_key())
      {
        auto cmd = safe_cast<TheCommand*>(last);
        if constexpr(requires { bool(cmd->compatible(std::forward<Args>(args)...)); })
        {
          if(cmd->compatible(std::forward<Args>(args)...))
          {
            cmd->update(std::forward<Args>(args)...);
            stack().apply(*cmd, nested);
          }
          else
          {
            submitNew(new TheCommand(std::forward<Args>(args)...));
          }
        }
        else
        {
          cmd->update(std::forward<Args>(args)...);
          stack().apply(*cmd, nested);
        }
      }
      else
      {
        submitNew(new TheCommand(std::forward<Args>(args)...));
      }
    }
  }

  // Give it something that behaves like AggregateCommand
  template <typename CommitCommand>
  void commit()
  {
    // What is submitted while a command is applied does not end the edition
    if(!m_cmds.empty() && !applying())
    {
      auto theCmd = new CommitCommand;
      for(auto& [cmd, nested] : m_cmds)
      {
        if(nested.commands.empty())
          theCmd->addCommand(cmd);
        else
          theCmd->addCommand(new score::NestedEdits{cmd, std::move(nested)});
      }
      m_cmds.clear();

      stack().push(theCmd, {});

      stack().enableActions();
    }
  }

  template <typename RollbackStrategy = RollbackStrategy::Simple>
  void rollback()
  {
    // What the undo causes may submit here
    auto cmds = std::exchange(m_cmds, {});
    stack().revert({}, [&] {
      for(auto it = cmds.rbegin(); it != cmds.rend(); ++it)
      {
        stack().revert(std::move(it->nested), [&] {
          RollbackStrategy::rollback(stack().context(), {it->cmd});
        });
      }
    });

    cleanup(cmds);

    stack().enableActions();
  }

private:
  struct Edit
  {
    score::Command* cmd{};
    score::NestedCommands nested;
  };

  bool applying() const noexcept
  {
    return !m_cmds.empty() && m_cmds.back().nested.applying;
  }

  void submitNew(score::Command* cmd)
  {
    // Submitted while the last one is applied: an edit that this one causes
    if(applying())
    {
      stack().redoAndPush(cmd);
      return;
    }

    m_cmds.push_back({cmd, {}});
    try
    {
      stack().apply(*cmd, m_cmds.back().nested);
    }
    catch(...)
    {
      const std::unique_ptr<score::Command> failed{cmd};
      auto made = std::move(m_cmds.back().nested.commands);
      m_cmds.pop_back();
      for(auto& edit : made)
        m_cmds.push_back({edit.release(), {}});
      throw;
    }
  }

  static void cleanup(std::vector<Edit>& cmds)
  {
    std::for_each(cmds.rbegin(), cmds.rend(), [](auto& e) { delete e.cmd; });
  }

  std::vector<Edit> m_cmds;
};
