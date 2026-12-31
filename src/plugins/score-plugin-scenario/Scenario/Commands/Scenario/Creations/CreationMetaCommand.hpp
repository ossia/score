#pragma once
#include "CreateEvent_State.hpp"
#include "CreateTimeSync_Event_State.hpp"
#include "CreateInterval.hpp"
#include "CreateInterval_State.hpp"
#include "CreateInterval_State_Event.hpp"
#include "CreateInterval_State_Event_TimeSync.hpp"
#include "CreateSequence.hpp"
#include "CreateState.hpp"

#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveNewEvent.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveNewState.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/NestedEdits.hpp>

#include <boost/range/adaptor/reversed.hpp>
namespace Scenario
{
namespace Command
{
class CreationMetaCommand final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), CreationMetaCommand, "Create elements in scenario")
public:
  void undo(const score::DocumentContext& ctx) const override
  {
    for(auto& cmd : boost::adaptors::reverse(m_cmds))
      undoStep(*cmd, ctx);
  }

  //! Undoes a command of the drag that creates the elements. The moves and the
  //! messages are about these elements only, which go away: undoing them is slow
  //! and changes nothing. What was edited in answer to them can be about anything.
  static void undoStep(const score::Command& cmd, const score::DocumentContext& ctx)
  {
    const auto nested = cmd.key() == score::NestedEdits::static_key()
                            ? static_cast<const score::NestedEdits*>(&cmd)
                            : nullptr;
    const auto step = nested ? nested->cause() : &cmd;
    if(!step || !isAboutCreated(step->key()))
      cmd.undo(ctx);
    else if(nested)
      nested->undoCaused(ctx);
  }

private:
  static bool isAboutCreated(const CommandKey& key) noexcept
  {
    return key == MoveNewEvent::static_key() || key == MoveNewState::static_key()
           || key == MoveEventMeta::static_key()
           || key == AddMessagesToState::static_key();
  }
};
}
}
