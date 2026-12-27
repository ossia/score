#include "Triggers.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>

namespace Clips
{
QVector<Id<Scenario::IntervalModel>>
intervalsBeforeTimeSync(const ClipModel& clip, const Id<Scenario::TimeSyncModel>& sync)
{
  if(sync == clip.endTimeSync().id())
    return {clip.content().id()};
  return {};
}

bool TriggerCommands::matches(const Scenario::TimeSyncModel& sync) const
{
  return qobject_cast<const ClipModel*>(sync.parent());
}

score::Command*
TriggerCommands::make_addTriggerCommand(const Scenario::TimeSyncModel& sync) const
{
  return new Scenario::Command::AddTrigger<ClipModel>{sync};
}

score::Command*
TriggerCommands::make_removeTriggerCommand(const Scenario::TimeSyncModel& sync) const
{
  return new Scenario::Command::RemoveTrigger<ClipModel>{sync};
}
}
