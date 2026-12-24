#pragma once
#include <score/command/CommandStackFacade.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/Dispatchers/SendStrategy.hpp>
#include <score/selection/SelectionStack.hpp>

#include <memory>
#include <utility>

/**
 * @brief The SingleOngoingCommandDispatcher class
 *
 * Similar to OngoingCommandDispatcher but the entire class
 * is meant to be used with a single command and will fail at compile-time
 * if an incorrect command is sent.
 */
template <typename TheCommand>
class SingleOngoingCommandDispatcher : public ICommandDispatcher
{
public:
  SingleOngoingCommandDispatcher(const score::CommandStackFacade& stack)
      : ICommandDispatcher{stack}
  {
  }

  template <typename... Args>
  void submit(Args&&... args)
  {
    if(!m_cmd)
    {
      stack().disableActions();
      m_cmd = std::make_unique<TheCommand>(std::forward<Args>(args)...);
    }
    else
    {
      m_cmd->update(std::forward<Args>(args)...);
    }

    stack().apply(*m_cmd, m_nested);
  }

  void commit()
  {
    // What is submitted while the command is applied does not end it
    if(m_cmd && !m_nested.applying)
    {
      stack().push(m_cmd.release(), std::move(m_nested));
      stack().enableActions();
    }
  }

  void rollback()
  {
    // What the undo causes may submit here
    if(const auto cmd = std::exchange(m_cmd, {}))
    {
      stack().revert(
          std::move(m_nested), [&] { cmd->undo(stack().context()); });
      stack().enableActions();
    }
  }

protected:
  std::unique_ptr<TheCommand> m_cmd;
  score::NestedCommands m_nested;
};
