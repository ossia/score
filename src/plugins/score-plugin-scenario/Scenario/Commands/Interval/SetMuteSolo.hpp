#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/PropertyCommand.hpp>

namespace Scenario::Command
{
using IntervalModel = Scenario::IntervalModel;
}

PROPERTY_COMMAND_T(
    Scenario::Command, SetIntervalMuted, IntervalModel::p_muted, "Mute an interval")
SCORE_COMMAND_DECL_T(Scenario::Command::SetIntervalMuted)

PROPERTY_COMMAND_T(
    Scenario::Command, SetIntervalSoloed, IntervalModel::p_soloed, "Solo an interval")
SCORE_COMMAND_DECL_T(Scenario::Command::SetIntervalSoloed)

namespace Scenario
{
//! What a mute button does: an undoable change, unless the document already has
//! it and only the live mute differs.
inline void toggleMute(
    const IntervalModel& itv, bool muted, const score::CommandStackFacade& stack)
{
  if(itv.muted() == muted)
    const_cast<IntervalModel&>(itv).setLiveMuted(muted);
  else
    CommandDispatcher<>{stack}.submit<Command::SetIntervalMuted>(itv, muted);
}
}
