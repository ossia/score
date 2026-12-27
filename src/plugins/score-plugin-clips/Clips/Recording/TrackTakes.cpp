#include "TrackTakes.hpp"

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

namespace Clips
{
bool TrackTakes::matches(const Process::ProcessModel& proc) const noexcept
{
  return qobject_cast<const Track::Model*>(&proc);
}

bool TrackTakes::accepts(
    const Process::ProcessModel& proc, Process::PortType) const noexcept
{
  auto track = qobject_cast<const Track::Model*>(&proc);
  return track && track->armed();
}

void TrackTakes::arm(
    const Process::ProcessModel& proc, bool armed, const score::DocumentContext& ctx) const
{
  const auto track = qobject_cast<const Track::Model*>(&proc);
  if(track && track->armed() != armed)
    CommandDispatcher<>{ctx.commandStack}.submit(new SetTrackArmed{*track, armed});
}

const Scenario::IntervalModel* TrackTakes::makeInterval(
    Scenario::Command::Macro& macro, const Process::ProcessModel& proc, Take take) const
{
  auto& track = safe_cast<const Track::Model&>(proc);
  if(take.length <= TimeVal::zero() || take.content <= TimeVal::zero())
    return nullptr;

  // Seen above what was there
  int32_t layer = 0;
  for(const auto& clip : track.clips)
    if(clip.start() < take.start + take.length && take.start < clip.end())
      layer = std::max(layer, clip.layer() + 1);

  EditBuilder edit{track.context()};
  const auto id = edit.create(
      track, take.start, take.content, [&](TrackClip& clip) {
        if(!take.source.isEmpty())
          clip.metadata().setName(take.source);
      });
  auto p = edit.placementOf(track, id);
  p.settings.length = take.length;
  if(take.content < take.length)
    p.settings.end = EndMode::Loop;
  p.layer = layer;
  edit.place(track, id, p);
  macro.submit(new Command::RecordClip{edit.finish()});
  return &track.clips.at(id).content();
}

void TrackTakes::filled(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval) const
{
  forwardOutlets(macro, interval);
}
}
