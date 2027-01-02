#include "Performance.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/clip.hpp>

#include <QUuid>

#include <algorithm>
#include <cmath>

namespace Clips::Launcher
{
namespace
{
constexpr auto zero = TimeVal::zero();

//! One that cannot be made so is only written once under this
constexpr auto min_loop = TimeVal::fromMsecs(1.);
//! Under this, the passes of a window are not written one by one: the content of
//! the clip becomes the window.
constexpr auto short_loop = TimeVal{ossia::clip::short_loop.impl};

//! The window, in the time of the content.
TimeVal windowIn(const ClipModel& clip, const ClipSettings& s)
{
  return TimeVal{
      std::llround(double(s.length.impl) * clip.content().duration.speed())};
}

//! Whether the content starting later and lasting less is the same as the window.
bool canTrim(const ClipModel& clip, const ClipSettings& s)
{
  const auto window = windowIn(clip, s);
  const auto& content = clip.content();
  if(s.end != EndMode::Loop || s.hasLoop() || window <= zero || window >= short_loop
     || s.contentStart < zero || s.contentStart + window > clip.contentDuration()
     || content.tempoCurve())
    return false;
  // One that loops must not do so inside
  return ossia::all_of(content.processes, [&](const Process::ProcessModel& p) {
    const auto loop = p.loopDuration();
    return !p.loops() || loop <= zero
           || TimeVal{s.contentStart.impl % loop.impl} + window <= loop;
  });
}

void trim(ClipModel& clip, TimeVal start, TimeVal window)
{
  for(auto& p : clip.content().processes)
  {
    const auto loop = p.loopDuration();
    const TimeVal shift
        = p.loops() && loop > zero ? TimeVal{start.impl % loop.impl} : start;
    if(shift != zero)
      p.setStartOffset(p.startOffset() + shift);
  }
  clip.setContentDuration(window);
}

bool loopsByItself(const ClipModel& clip, const ClipSettings& s)
{
  return s.end == EndMode::Loop
         && (s.hasLoop()
             || (s.contentStart == zero
                 && std::abs((windowIn(clip, s) - clip.contentDuration()).impl) <= 2));
}

//! What was heard as clips of a track: their settings, and where they start.
std::vector<Placement>
cut(const ClipSettings& s, const ClipModel& clip, bool trimmed,
    const Performance::Played& p)
{
  std::vector<Placement> res;
  const TimeVal end = p.length + p.fade;
  const TimeVal content = clip.contentDuration();
  const double speed = clip.content().duration.speed();
  const auto add = [&](TimeVal at, TimeVal position, TimeVal length, bool first) {
    if(length <= zero)
      return;
    Placement c;
    c.start = p.start + at;
    c.settings = s.part(position, position + length);
    c.settings.contentStart = s.contentStart + position * speed;
    if(s.end == EndMode::Loop)
      c.settings.contentStart = s.loop(content).fold(c.settings.contentStart);
    if(!first || position != zero)
      c.settings.setFadeIn(zero);
    c.settings.setFadeOut(at + length >= end ? p.fade : zero);
    c.settings.crossFades();
    res.push_back(c);
  };

  if(trimmed)
  {
    add(zero, TimeVal{p.position.impl % s.length.impl}, end, true);
    if(!res.empty())
      res.back().settings.contentStart
          = res.back().settings.contentStart - s.contentStart;
    return res;
  }
  if(s.end != EndMode::Loop || loopsByItself(clip, s) || s.length < min_loop)
  {
    const bool once = s.end == EndMode::Stop;
    const TimeVal length = once ? std::min(end, s.length - p.position) : end;
    add(zero, p.position, length, true);
    // It went to its own end
    if(once && !res.empty() && p.fade == zero && p.position + length >= s.length)
    {
      const auto own = s.part(p.position, s.length);
      auto& last = res.back().settings;
      last.fadeOut = own.fadeOut;
      last.fadeOutBefore = own.fadeOutBefore;
      last.fadeOutAfter = own.fadeOutAfter;
      last.fadeOutBend = own.fadeOutBend;
    }
    return res;
  }

  TimeVal position{p.position.impl % s.length.impl};
  for(TimeVal at{}; at < end;)
  {
    const TimeVal length = std::min(end - at, s.length - position);
    add(at, position, length, at == zero);
    at = at + length;
    position = zero;
  }
  return res;
}

Track::Model& makeTrack(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const std::vector<Lane>& lanes, const Lane& lane)
{
  auto& track = createTrack(macro, interval, laneName(lanes, lane));
  macro.submit(new Scenario::Command::ChangeElementColor<Process::ProcessModel>{
      track, lane.color});
  return track;
}

int slotOf(const Scenario::IntervalModel& interval, const Process::ProcessModel& p)
{
  const auto& slots = interval.smallView();
  const auto it = ossia::find_if(slots, [&](const Scenario::Slot& s) {
    return !s.nodal && ossia::contains(s.processes, p.id());
  });
  return it != slots.end() ? int(it - slots.begin()) : -1;
}

//! What only this track has, as made for this lane: numbers can be given again,
//! and copies keep what they are copied from.
QString trackPrefix(const Model& launcher, const Id<Lane>& lane, const Track::Model& t)
{
  return QStringLiteral("%1/%2/%3/")
      .arg(launcher.id().val())
      .arg(lane.val())
      .arg(t.id().val());
}

Track::Model* trackOf(
    const Scenario::IntervalModel& interval, const Model& launcher, const Id<Lane>& id)
{
  const auto lane = launcher.lane(id);
  if(!lane || lane->track.isEmpty() || launcher.parent() != &interval)
    return nullptr;
  for(auto& proc : interval.processes)
    if(auto t = qobject_cast<Track::Model*>(&proc); t && t->lane() == lane->track
       && lane->track.startsWith(trackPrefix(launcher, id, *t)))
      return t;
  return nullptr;
}

bool overlaps(const EditBuilder& edit, const Track::Model& track)
{
  const auto clips = edit.clips(track);
  const auto isNew = [&](const auto& c) {
    return track.clips.find(c.id) == track.clips.end();
  };
  return ossia::any_of(clips, [&](const auto& a) {
    return isNew(a) && ossia::any_of(clips, [&](const auto& b) {
      return !isNew(b) && a.placement.start < b.placement.end()
             && b.placement.start < a.placement.end();
    });
  });
}

//! The outlets of the track from \p first on go where those of the lane do.
void routeAs(
    Scenario::Command::Macro& macro, const Model& launcher, const Id<Lane>& lane,
    const Track::Model& track, std::size_t first)
{
  using Process::AudioOutlet;
  const auto& ctx = launcher.context();
  std::vector<Process::CableData> cables;
  for(std::size_t i = first; i < track.outlets().size(); i++)
  {
    const auto& to = *track.outlets()[i];
    // It went there with its clips
    if(isInClips(to))
      continue;
    const auto of_lane = launcher.lanePorts().find(lane, to.type());
    if(!of_lane)
      continue;
    const Process::Outlet& from = *of_lane;

    if(from.address() != to.address())
      macro.setProperty<Process::Port::p_address>(to, from.address());
    if(from.propagate() != to.propagate())
      macro.setProperty<Process::Outlet::p_propagate>(to, from.propagate());
    const auto audio = qobject_cast<const AudioOutlet*>(&from);
    if(const auto other = qobject_cast<const AudioOutlet*>(&to); audio && other)
    {
      if(audio->gain() != other->gain())
        macro.setProperty<AudioOutlet::p_gain>(*other, audio->gain());
      if(audio->pan() != other->pan())
        macro.setProperty<AudioOutlet::p_pan>(*other, audio->pan());
    }
    for(const auto& path : from.cables())
      if(const auto cable = path.try_find(ctx))
      {
        auto data = cable->toCableData();
        data.source = Path<Process::Port>{to};
        cables.push_back(std::move(data));
      }
  }
  if(cables.empty())
    return;

  const auto& doc
      = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(ctx.document);
  const auto ids = getStrongIdRange<Process::Cable>(cables.size(), doc.cables);
  Dataflow::SerializedCables added;
  added.reserve(cables.size());
  for(std::size_t i = 0; i < cables.size(); i++)
    added.emplace_back(ids[i], std::move(cables[i]));
  macro.loadCables({}, added);
}

//! In the track the lane already has if there is room, else in a new one.
template <typename Cmd, typename F>
Track::Model& writeLane(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const Model* launcher, const std::vector<Lane>& lanes, const Lane& lane, F&& fill)
{
  const auto& ctx = score::IDocument::documentContext(interval);
  if(auto track = launcher ? trackOf(interval, *launcher, lane.id) : nullptr)
  {
    EditBuilder edit{ctx};
    fill(edit, *track);
    if(!overlaps(edit, *track))
    {
      const auto had = track->outlets().size();
      macro.submit(new Cmd{edit.finish()});
      routeAs(macro, *launcher, lane.id, *track, had);
      return *track;
    }
  }

  auto& track = makeTrack(macro, interval, lanes, lane);
  EditBuilder edit{ctx};
  fill(edit, track);
  macro.submit(new Cmd{edit.finish()});
  if(launcher)
    routeAs(macro, *launcher, lane.id, track, 0);
  if(launcher && launcher->parent() == &interval && launcher->lane(lane.id))
  {
    const auto link = trackPrefix(*launcher, lane.id, track)
                      + QUuid::createUuid().toString(QUuid::WithoutBraces);
    macro.submit(new SetTrackLane{track, link});
    EditBuilder e{ctx};
    changeLane(e, *launcher, lane.id, [&](Lane& l) { l.track = link; });
    macro.submit(new Command::EditLanes{e.finish()});
  }
  return track;
}
}

std::vector<Track::Model*> writePerformance(
    Scenario::Command::Macro& macro, const Model& launcher, const Performance& perf)
{
  const auto interval = qobject_cast<const Scenario::IntervalModel*>(launcher.parent());
  if(!interval || perf.played.empty())
    return {};

  const auto& ctx = launcher.context();
  // The clips which are not there anymore
  std::vector<std::unique_ptr<LauncherClip>> gone;
  std::vector<const LauncherClip*> sources;
  for(const auto& c : perf.clips)
  {
    if(auto it = launcher.clips.find(c.id); c.saved.isEmpty() && it != launcher.clips.end())
    {
      sources.push_back(&*it);
    }
    else if(!c.saved.isEmpty())
    {
      DataStream::Deserializer s{c.saved};
      gone.push_back(
          std::make_unique<LauncherClip>(s, ctx, const_cast<Model*>(&launcher)));
      sources.push_back(gone.back().get());
    }
    else
      sources.push_back(nullptr);
  }

  std::vector<Track::Model*> res;
  const auto slots = std::ssize(interval->smallView());
  TimeVal end{};
  for(const auto& lane : perf.lanes)
  {
    if(!ossia::any_of(perf.played, [&](const auto& p) {
         return p.lane == lane.id && sources[p.clip];
       }))
      continue;

    const auto fill = [&](EditBuilder& edit, Track::Model& track) {
      for(const auto& p : perf.played)
      {
        const auto source = sources[p.clip];
        if(p.lane != lane.id || !source)
          continue;
        const auto& placement = perf.clips[p.clip].placement;
        const auto& settings = placement.settings;
        const bool trimmed = canTrim(source->clip(), settings)
                             && !loopsByItself(source->clip(), settings);
        for(auto place :
            cut(settings, source->clip(), trimmed, p))
        {
          place.start = place.start + perf.origin;
          place.settings.gain *= p.gain;
          place.muted = placement.muted;
          end = std::max(end, place.end());
          edit.copy(*source, track, place, CopiedCables::All, [&](TrackClip& c) {
            if(!hasOwnColor(c.metadata()))
              c.metadata().setColor(lane.color);
            if(trimmed)
              trim(c.clip(), settings.contentStart, windowIn(source->clip(), settings));
          });
        }
      }
    };
    res.push_back(&writeLane<Command::RecordClip>(
        macro, *interval, &launcher, perf.lanes, lane, fill));
  }

  // The new ones under the launcher, where they are seen
  auto slot = slotOf(*interval, launcher);
  for(auto track : res)
    if(const auto from = slotOf(*interval, *track); slot >= 0 && from >= slots)
      macro.moveSlot(*interval, from, ++slot);

  if(end > interval->duration.defaultDuration())
    macro.resizeInterval(*interval, end);
  return res;
}

std::vector<Track::Model*>
writePerformance(const Model& launcher, const Performance& p)
{
  if(p.played.empty())
    return {};
  Scenario::Command::Macro macro{new Command::WritePerformance, launcher.context()};
  auto res = writePerformance(macro, launcher, p);
  if(!res.empty())
    macro.commit();
  return res;
}

void addMissingTracks(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const rapidjson::Value& copy, std::vector<const Track::Model*>& tracks)
{
  std::vector<Lane> lanes;
  if(auto it = copy.FindMember("Lanes"); it != copy.MemberEnd())
    lanes <<= JsonValue{it->value};
  auto slot = tracks.empty() ? -1 : slotOf(interval, *tracks.back());
  for(int i = tracks.size(), count = copiedRows(copy); i < count; i++)
  {
    const auto& track = ossia::valid_index(i, lanes)
                            ? makeTrack(macro, interval, lanes, lanes[i])
                            : createTrack(macro, interval);
    if(const auto from = slotOf(interval, track); slot >= 0 && from > slot)
      macro.moveSlot(interval, from, ++slot);
    tracks.push_back(&track);
  }
}

Track::Model& createTrack(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const QString& name)
{
  constexpr QSizeF node_size{200., 100.};
  return *safe_cast<Track::Model*>(macro.createProcessInNewSlot(
      interval, Process::ProcessData{Metadata<ConcreteKey_k, Track::Model>::get(), name, {}},
      Scenario::newProcessPositionInColumn(interval, node_size)));
}

//! The edit of a track only has the cables between its own clips.
static void cableLanes(
    Scenario::Command::Macro& macro, const score::DocumentContext& ctx,
    const rapidjson::Value& copy,
    std::span<const std::pair<Path<TrackClip>, int>> places)
{
  const auto paths = copy["Paths"].GetArray();
  std::vector<ObjectPath> from(paths.Size());
  for(rapidjson::SizeType i = 0; i < paths.Size(); i++)
    from[i] <<= JsonValue{paths[i]};

  const auto move = [&](Path<Process::Port>& port) -> std::optional<int> {
    const auto& p = port.unsafePath().vec();
    for(std::size_t i = 0; i < std::min(from.size(), places.size()); i++)
    {
      const auto& q = from[i].vec();
      if(p.size() <= q.size() || !std::equal(q.begin(), q.end(), p.begin()))
        continue;
      const auto& to = places[i].first.unsafePath().vec();
      std::vector<ObjectIdentifier> vec{to.begin(), to.end()};
      vec.insert(vec.end(), p.begin() + q.size(), p.end());
      port = Path<Process::Port>{ObjectPath{std::move(vec)}, {}};
      return places[i].second;
    }
    return {};
  };

  std::vector<Process::CableData> cables;
  for(auto& cable : copiedCables(copy))
  {
    const auto source = move(cable.source), sink = move(cable.sink);
    if(source && sink && *source != *sink)
    {
      cable.place = {};
      cables.push_back(std::move(cable));
    }
  }
  if(cables.empty())
    return;
  const auto ids = getStrongIdRange<Process::Cable>(
      cables.size(), ctx.model<Scenario::ScenarioDocumentModel>().cables);
  Dataflow::SerializedCables added;
  added.reserve(cables.size());
  for(std::size_t i = 0; i < cables.size(); i++)
    added.emplace_back(ids[i], std::move(cables[i]));
  macro.loadCables({}, added);
}

std::vector<Track::Model*> toTracks(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const rapidjson::Value& copy, TimeVal date, const Model* launcher)
{
  std::vector<Track::Model*> res;
  if(!isCopy(copy))
    return res;

  std::vector<Lane> lanes;
  if(auto it = copy.FindMember("Lanes"); it != copy.MemberEnd())
    lanes <<= JsonValue{it->value};
  const auto& ctx = score::IDocument::documentContext(interval);
  if(lanes.empty())
  {
    auto& track = createTrack(macro, interval);
    EditBuilder edit{ctx};
    loadCopy(edit, track, copy, date);
    macro.submit(new Command::PasteClips{edit.finish()});
    return {&track};
  }

  // Where each clip went, for the cables from one lane to another
  std::vector<std::pair<Path<TrackClip>, int>> places(copy["Clips"].Size());
  for(const auto& lane : lanes)
  {
    const int row = int(&lane - lanes.data());
    const auto fill = [&](EditBuilder& edit, Track::Model& track) {
      const auto ids = loadCopy(edit, track, copy, date);
      const auto clips = copy["Clips"].GetArray();
      for(std::size_t i = 0; i < ids.size(); i++)
      {
        Id<Lane> of;
        if(auto it = clips[i].FindMember("Lane"); it != clips[i].MemberEnd())
          of <<= JsonValue{it->value};
        if(of != lane.id)
          edit.remove(track, ids[i]);
        else
        {
          auto p = edit.placementOf(track, ids[i]);
          p.layer = 0;
          edit.place(track, ids[i], p);
          places[i] = {score::IDocument::path(track).extend(ids[i]), row};
        }
      }
    };
    res.push_back(&writeLane<Command::PasteClips>(
        macro, interval, launcher, lanes, lane, fill));
  }
  cableLanes(macro, ctx, copy, places);
  return res;
}
}
