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

  // In the dates of the clips, which the offset and the loop of the track move
  if(track.loops() && track.loopDuration() > TimeVal::zero())
  {
    take.start.impl %= track.loopDuration().impl;
    // The track never plays what goes past its loop: beside it, it is as it was played
    if(take.start + take.length > track.loopDuration())
      return nullptr;
  }
  take.start += track.startOffset();
  if(take.start + take.length <= TimeVal::zero())
    return nullptr;
  // What was played before the first date that a clip can have
  TimeVal hidden{};
  if(take.start < TimeVal::zero())
  {
    hidden = TimeVal::zero() - take.start;
    take.start = TimeVal::zero();
    take.length = take.length - hidden;
  }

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
  p.settings.contentStart = hidden;
  p.settings.length = take.length;
  if(take.content < take.length + hidden)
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
