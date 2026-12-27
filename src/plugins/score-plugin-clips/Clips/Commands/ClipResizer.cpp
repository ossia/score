#include "ClipResizer.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/ClipModel.hpp>
#include <Clips/Commands/ClipCommands.hpp>

namespace Clips
{
bool ClipResizer::matches(const Scenario::IntervalModel& itv) const noexcept
{
  return qobject_cast<const ClipModel*>(itv.parent());
}

score::Command* ClipResizer::make(
    const Scenario::IntervalModel& itv, TimeVal duration, ExpandMode mode,
    LockMode lock) const noexcept
{
  auto clip = qobject_cast<const ClipModel*>(itv.parent());
  if(!clip)
    return nullptr;
  return new Command::ResizeClipContent{
      *clip, duration, itv.heightPercentage(), mode, lock};
}

void ClipResizer::update(
    score::Command& cmd, const Scenario::IntervalModel& itv, TimeVal duration,
    ExpandMode mode, LockMode lock) const noexcept
{
  auto clip = qobject_cast<const ClipModel*>(itv.parent());
  if(auto resize = dynamic_cast<Command::ResizeClipContent*>(&cmd); resize && clip)
    resize->update(*clip, duration, itv.heightPercentage(), mode, lock);
}
}
