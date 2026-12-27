#pragma once
#include <Scenario/Commands/TimeSync/AddTrigger.hpp>
#include <Scenario/Commands/TimeSync/RemoveTrigger.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactory.hpp>

#include <Clips/ClipModel.hpp>
#include <Clips/Commands/CommandFactory.hpp>

namespace Clips
{
//! The content has no fixed duration while the end of its clip has a trigger.
[[nodiscard]] QVector<Id<Scenario::IntervalModel>>
intervalsBeforeTimeSync(const ClipModel& clip, const Id<Scenario::TimeSyncModel>& sync);

class TriggerCommands final : public Scenario::Command::TriggerCommandFactory
{
  SCORE_CONCRETE("2c0b8c67-5f7c-4f0e-9d8b-6d0c1b7f3e42")
public:
  bool matches(const Scenario::TimeSyncModel& sync) const override;
  score::Command*
  make_addTriggerCommand(const Scenario::TimeSyncModel& sync) const override;
  score::Command*
  make_removeTriggerCommand(const Scenario::TimeSyncModel& sync) const override;
};
}

SCORE_COMMAND_DECL_T(Scenario::Command::AddTrigger<Clips::ClipModel>)
SCORE_COMMAND_DECL_T(Scenario::Command::RemoveTrigger<Clips::ClipModel>)
