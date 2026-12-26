#pragma once
#include <score/command/CommandStackFacade.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/Dispatchers/OpenGesture.hpp>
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
      , m_gesture{stack}
  {
  }

  template <typename... Args>
  void submit(Args&&... args)
  {
    if(const auto cmd = m_gesture.last())
    {
      static_cast<TheCommand*>(cmd)->update(std::forward<Args>(args)...);
    }
    else
    {
      stack().disableActions();
      m_gesture.begin(std::make_unique<TheCommand>(std::forward<Args>(args)...));
    }

    m_gesture.apply();
  }

  void commit()
  {
    // What is submitted while the command is applied does not end it
    m_gesture.commit();
  }

  void rollback()
  {
    // What the undo causes may submit here
    auto edits = m_gesture.take();
    if(edits.empty())
      return;
    auto& [cmd, nested] = edits.front();
    stack().revert(std::move(nested), [&] { cmd->undo(stack().context()); });
    stack().enableActions();
  }

private:
  score::OpenGesture m_gesture;
};
