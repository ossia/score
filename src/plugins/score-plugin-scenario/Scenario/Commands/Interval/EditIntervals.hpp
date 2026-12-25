#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score/command/AggregateCommand.hpp>

namespace Scenario
{
namespace Command
{
//! A property given to several intervals at once: one step to undo
class EditIntervals final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), EditIntervals, "Edit several intervals")
};
}
}
