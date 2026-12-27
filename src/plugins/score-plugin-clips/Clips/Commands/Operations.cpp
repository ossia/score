#include "Operations.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Clips/FadeLine.hpp>
#include <Clips/Track/Rows.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

namespace Clips
{
namespace
{
bool sendsNothing(const Scenario::StateModel& state)
{
  return !state.messages().rootNode().hasChildren() && state.stateProcesses.empty();
}

void clearState(Scenario::StateModel& state)
{
  state.messages() = Process::MessageNode{};
  state.stateProcesses.clear();
}

//! The fade in makes room for the one at the end, unless it goes on under it.
void shortenFadeIn(ClipSettings& s) noexcept
{
  if(s.fadeInAfter == TimeVal::zero())
    s.fadeIn = std::min(s.fadeIn, s.length - s.fadeOut);
}

//! What is before the date, as it was
Placement before(const Placement& p, TimeVal date) noexcept
{
  auto res = p;
  res.settings = p.settings.part(TimeVal::zero(), date - p.start).bounded();
  return res;
}

Placement after(const Placement& p, TimeVal date, const ClipModel& clip) noexcept
{
  auto res = trimmedStart(p, date, clip);
  const auto contentStart = res.settings.contentStart;
  res.settings = p.settings.part(date - p.start, p.settings.length).bounded();
  res.settings.contentStart = contentStart;
  return res;
}
}

Placement
trimmedStart(const Placement& p, TimeVal date, const ClipModel& clip) noexcept
{
  auto res = p;
  const auto delta = std::clamp(date, TimeVal::zero(), p.end()) - p.start;
  res.start = p.start + delta;
  res.settings.length = p.settings.length - delta;
  res.settings.contentStart
      = p.settings.contentStart + delta * clip.content().duration.speed();
  if(p.settings.end == EndMode::Loop)
    res.settings.contentStart
        = p.settings.loop(clip.contentDuration()).fold(res.settings.contentStart);
  res.settings = res.settings.bounded();
  return res;
}

Placement trimmedEnd(const Placement& p, TimeVal date) noexcept
{
  auto res = p;
  res.settings.length = std::max(date, p.start) - p.start;
  // The fade at the end keeps its length
  if(p.settings.fadeOutBefore == TimeVal::zero())
  {
    res.settings.fadeOut = std::min(p.settings.fadeOut, res.settings.length);
    shortenFadeIn(res.settings);
  }
  res.settings = res.settings.bounded();
  return res;
}

TimeVal withinContent(const ClipModel& clip, const ClipSettings& s, TimeVal by)
{
  const double speed = clip.content().duration.speed();
  if(s.end == EndMode::Loop || !(speed > 0.))
    return by;
  const auto atEnd = clip.contentDuration() - s.length * speed;
  const auto first = std::min({TimeVal::zero(), atEnd, s.contentStart});
  const auto last = std::max({TimeVal::zero(), atEnd, s.contentStart});
  if(const auto start = s.contentStart - by * speed; start >= first && start <= last)
    return by;
  const auto to = by > TimeVal::zero() ? first : last;
  return (s.contentStart - to) * (1. / speed);
}

ClipSettings
slipped(const ClipSettings& s, TimeVal by, const ClipModel& clip) noexcept
{
  auto res = s;
  res.contentStart = s.contentStart - by * clip.content().duration.speed();
  if(s.end == EndMode::Loop)
    res.contentStart = s.loop(clip.contentDuration()).fold(res.contentStart);
  return res;
}

std::optional<Id<TrackClip>>
split(EditBuilder& edit, const Track::Model& track, const Id<TrackClip>& id, TimeVal date)
{
  const auto clips = edit.clips(track);
  const auto it = ossia::find_if(clips, [&](const auto& c) { return c.id == id; });
  if(it == clips.end() || date <= it->placement.start || date >= it->placement.end())
    return std::nullopt;

  const auto& source = *it->source;
  // The states at the ends of the content are sent once, as before
  const auto created
      = edit.copy(
          source, track, after(it->placement, date, source.clip()), CopiedCables::All,
          [](TrackClip& c) {
    clearState(c.clip().startState());
    c.clip().startTimeSync().setActive(false);
  });
  if(!sendsNothing(source.clip().endState()) || source.clip().endEvent().active()
     || source.clip().endTimeSync().active())
    edit.modify(source, [](TrackClip& c) {
      clearState(c.clip().endState());
      c.clip().endEvent().setCondition({});
      c.clip().endTimeSync().setActive(false);
      auto& duration = c.content().duration;
      duration.setRigid(true);
      duration.setMinNull(false);
      duration.setMaxInfinite(false);
      duration.setMinDuration(duration.defaultDuration());
      duration.setMaxDuration(duration.defaultDuration());
    });
  edit.place(track, id, before(it->placement, date));
  return created;
}

void placeAbove(EditBuilder& edit, const Track::Model& track, const ClipIds& ids)
{
  std::vector<Track::RowItem> those, others;
  for(const auto& c : edit.clips(track))
    (ossia::contains(ids, c.id) ? those : others)
        .push_back(Track::rowItem(c.placement, c.id.val()));
  int32_t by = 0;
  for(const auto& a : those)
    for(const auto& b : others)
      if(Track::overlap(a, b) && a.layer + by <= b.layer)
        by = b.layer - a.layer + 1;
  if(by == 0)
    return;
  for(const auto& id : ids)
  {
    auto p = edit.placementOf(track, id);
    p.layer += by;
    edit.place(track, id, p);
  }
}

void placeAbove(EditBuilder& edit, const ClipRefs& clips)
{
  std::vector<std::pair<const Track::Model*, ClipIds>> tracks;
  for(const auto& [track, id] : clips)
  {
    auto it = ossia::find_if(tracks, [&](const auto& t) { return t.first == track; });
    if(it == tracks.end())
      it = tracks.insert(tracks.end(), {track, {}});
    it->second.push_back(id);
  }
  for(const auto& [track, ids] : tracks)
    placeAbove(edit, *track, ids);
}

namespace
{
//! Leaves nothing of a clip between two dates. Returns what comes after, when
//! something is left before it too.
std::optional<Id<TrackClip>> carve(
    EditBuilder& edit, const Track::Model& track,
    const EditBuilder::PlacedClip<Track::Model>& c, TimeVal start, TimeVal end)
{
  const auto& p = c.placement;
  if(p.start >= start && p.end() <= end && (p.start < end || p.end() > start))
  {
    edit.remove(track, c.id);
  }
  else if(p.start < start && p.end() > end)
  {
    if(const auto rest = split(edit, track, c.id, end))
    {
      edit.place(track, c.id, before(edit.placementOf(track, c.id), start));
      return rest;
    }
  }
  else if(p.start < start && p.end() > start)
  {
    edit.place(track, c.id, trimmedEnd(p, start));
  }
  else if(p.start < end && p.end() > end)
  {
    edit.place(track, c.id, trimmedStart(p, end, c.source->clip()));
  }
  return std::nullopt;
}

void placeBelow(EditBuilder& edit, const Track::Model& track, const ClipIds& ids)
{
  std::vector<Track::RowItem> those, others;
  for(const auto& c : edit.clips(track))
    (ossia::contains(ids, c.id) ? those : others)
        .push_back(Track::rowItem(c.placement, c.id.val()));
  int32_t by = 0;
  for(const auto& a : those)
    for(const auto& b : others)
      if(Track::overlap(a, b) && a.layer - by >= b.layer)
        by = a.layer - b.layer + 1;
  if(by == 0)
    return;
  for(const auto& id : ids)
  {
    auto p = edit.placementOf(track, id);
    p.layer -= by;
    edit.place(track, id, p);
  }
}

//! Right above `id`, or right below: the others only move to make room.
void stackNextTo(
    EditBuilder& edit, const Track::Model& track, const ClipIds& moved,
    const Id<TrackClip>& id, bool above)
{
  std::vector<Track::RowItem> those, lower, higher;
  const auto next = Track::rowItem(edit.placementOf(track, id), id.val());
  for(const auto& c : edit.clips(track))
  {
    const auto item = Track::rowItem(c.placement, c.id.val());
    if(ossia::contains(moved, c.id))
      those.push_back(item);
    else if(Track::isBelow(item, next) || (above && c.id == id))
      lower.push_back(item);
    else
      higher.push_back(item);
  }

  // They stay as they are among them
  const auto [low, high]
      = std::ranges::minmax(those, {}, &Track::RowItem::layer);
  const int32_t from = low.layer, height = high.layer - low.layer;
  int32_t layer = next.layer + (above ? 1 : -1 - height);
  const auto crosses = [&](const auto& others, auto inTheWay) {
    return ossia::any_of(others, [&](const auto& o) {
      return inTheWay(o.layer)
             && ossia::any_of(those, [&](const auto& t) { return Track::overlap(t, o); });
    });
  };
  if(crosses(higher, [&](int32_t l) { return l <= layer + height; })
     || crosses(lower, [&](int32_t l) { return l >= layer; }))
  {
    layer = next.layer + 1;
    for(const auto& o : higher)
    {
      auto p = edit.placementOf(track, Id<TrackClip>{o.id});
      p.layer += 2 + height;
      edit.place(track, Id<TrackClip>{o.id}, p);
    }
  }
  for(const auto& m : moved)
  {
    auto p = edit.placementOf(track, m);
    p.layer += layer - from;
    edit.place(track, m, p);
  }
}
}

void placeDropped(
    EditBuilder& edit, const Track::Model& track, const ClipIds& dropped,
    const DropPlace& place)
{
  const auto clips = edit.clips(track);
  const auto on
      = ossia::find_if(clips, [&](const auto& c) { return c.id == place.clip; });
  const bool alone = on == clips.end();
  if(dropped.empty() || (alone && place.mode == DropMode::Replace))
    return;

  switch(place.mode)
  {
    case DropMode::Free:
      return;
    case DropMode::Above:
    case DropMode::Below:
      if(alone)
        return place.mode == DropMode::Above ? placeAbove(edit, track, dropped)
                                             : placeBelow(edit, track, dropped);
      return stackNextTo(
          edit, track, dropped, place.clip, place.mode == DropMode::Above);
    case DropMode::Replace:
      stackNextTo(edit, track, dropped, place.clip, true);
      edit.remove(track, place.clip);
      return;
    case DropMode::Cut:
      break;
  }

  auto start = edit.placementOf(track, dropped.front()).start;
  auto end = start;
  for(const auto& id : dropped)
  {
    const auto p = edit.placementOf(track, id);
    start = std::min(start, p.start);
    end = std::max(end, p.end());
  }
  if(alone)
  {
    for(const auto& c : clips)
      if(end > start && !ossia::contains(dropped, c.id))
        carve(edit, track, c, start, end);
    return;
  }
  stackNextTo(edit, track, dropped, place.clip, true);
  if(end <= start)
    return;
  // What follows it on the track goes too, not what is above it or below
  const auto target = Track::rowItem(on->placement, on->id.val());
  for(const auto& c : edit.clips(track))
    if(!ossia::contains(dropped, c.id)
       && (c.id == place.clip
           || !Track::overlap(target, Track::rowItem(c.placement, c.id.val()))
           || crossfades(on->placement, c.placement)
           || crossfades(c.placement, on->placement)))
      carve(edit, track, c, start, end);
}

void trimBelow(EditBuilder& edit, const Track::Model& track, const ClipIds& above)
{
  // What is left of a clip is where it was.
  std::vector<std::pair<Id<TrackClip>, Track::RowItem>> order;
  for(const auto& c : edit.clips(track))
    order.emplace_back(c.id, Track::rowItem(c.placement, c.id.val()));
  const auto placeOf = [&](const Id<TrackClip>& id) {
    return ossia::find_if(order, [&](const auto& o) { return o.first == id; })->second;
  };

  for(const auto& id : above)
  {
    const auto clips = edit.clips(track);
    const auto it = ossia::find_if(clips, [&](const auto& c) { return c.id == id; });
    if(it == clips.end() || it->placement.settings.length <= TimeVal::zero())
      continue;
    const auto start = it->placement.start;
    const auto end = it->placement.end();
    const auto item = placeOf(id);

    for(const auto& c : clips)
    {
      if(ossia::contains(above, c.id))
        continue;
      const auto place = placeOf(c.id);
      if(Track::isBelow(item, place))
        continue;
      if(const auto rest = carve(edit, track, c, start, end))
        order.emplace_back(*rest, place);
    }
  }
}

void crossfade(EditBuilder& edit, const Track::Model& track, const ClipIds& ids)
{
  auto clips = edit.clips(track);
  ossia::remove_erase_if(clips, [&](const auto& c) {
    return !ossia::contains(ids, c.id) || (c.source && !c.source->clip().canFade());
  });
  std::ranges::stable_sort(clips, {}, [](const auto& c) { return c.placement.start; });

  for(std::size_t i = 0; i < clips.size(); i++)
  {
    for(std::size_t j = i + 1; j < clips.size(); j++)
    {
      auto& a = clips[i].placement;
      auto& b = clips[j].placement;
      if(b.start >= a.end())
        break;
      // One inside of the other: there is no end to cross with
      if(b.end() <= a.end() || b.start == a.start)
        continue;
      const auto overlap = a.end() - b.start;
      a.settings.setFadeOut(overlap);
      shortenFadeIn(a.settings);
      b.settings.setFadeIn(overlap);
      b.settings.crossfade = true;
      if(b.settings.fadeOutBefore == TimeVal::zero())
        b.settings.fadeOut = std::min(b.settings.fadeOut, b.settings.length - overlap);
    }
  }
  for(const auto& c : clips)
    edit.place(track, c.id, c.placement);
}

void makeRoom(
    EditBuilder& edit, const Track::Model& track, TimeVal date, TimeVal length,
    const ClipIds& except)
{
  for(const auto& c : edit.clips(track))
    if(!ossia::contains(except, c.id))
      split(edit, track, c.id, date);
  for(const auto& c : edit.clips(track))
  {
    if(ossia::contains(except, c.id) || c.placement.start < date)
      continue;
    auto p = c.placement;
    p.start = p.start + length;
    edit.place(track, c.id, p);
  }
}

ClipIds duplicate(EditBuilder& edit, const Track::Model& track, const ClipIds& ids)
{
  ClipRefs refs;
  refs.reserve(ids.size());
  for(const auto& id : ids)
    refs.emplace_back(&track, id);
  ClipIds res;
  res.reserve(ids.size());
  for(const auto& [_, id] : duplicate(edit, refs))
    res.push_back(id);
  return res;
}

ClipRefs duplicate(EditBuilder& edit, const ClipRefs& refs)
{
  std::vector<std::pair<const Track::Model*, EditBuilder::PlacedClip<Track::Model>>> clips;
  clips.reserve(refs.size());
  std::vector<const Track::Model*> tracks;
  for(const auto& [track, id] : refs)
    if(!ossia::contains(tracks, track))
      tracks.push_back(track);
  for(auto track : tracks)
    for(auto& c : edit.clips(*track))
      if(ossia::contains(refs, std::pair{track, c.id}))
        clips.emplace_back(track, std::move(c));

  ClipRefs res;
  if(clips.empty())
    return res;

  auto start = clips.front().second.placement.start;
  auto end = clips.front().second.placement.end();
  for(const auto& [_, c] : clips)
  {
    start = std::min(start, c.placement.start);
    end = std::max(end, c.placement.end());
  }
  res.reserve(clips.size());
  for(const auto& [track, c] : clips)
  {
    auto p = c.placement;
    p.start = p.start + (end - start);
    res.emplace_back(track, edit.copy(*c.source, *track, p));
  }
  return res;
}
}
