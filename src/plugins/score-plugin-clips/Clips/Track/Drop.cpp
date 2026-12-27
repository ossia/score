#include "Drop.hpp"

#include <Process/Preset.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QMimeData>

namespace Clips::Track
{
bool isPresetOfTrack(const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::processpreset()))
    return false;
  const auto& factories
      = score::AppContext().interfaces<Process::ProcessFactoryList>();
  const auto preset
      = Process::Preset::fromJson(factories, mime.data(score::mime::processpreset()));
  return preset && preset->key.key == Metadata<ConcreteKey_k, Model>::get();
}

std::vector<TrackClip*> drop(
    const Model& track, TimeVal date, const QMimeData& mime,
    const Process::DropChooser& choose)
{
  Scenario::Command::Macro macro{new Command::DropInTrack, track.context()};
  auto res = drop(macro, track, date, mime, choose);
  if(!res.empty())
    macro.commit();
  return res;
}

std::vector<TrackClip*> drop(
    Scenario::Command::Macro& macro, const Model& track, TimeVal date,
    const QMimeData& mime, const Process::DropChooser& choose)
{
  const auto& ctx = track.context();
  if(mime.hasFormat(clipsMimeType))
  {
    EditBuilder edit{ctx};
    const auto ids = loadCopy(edit, track, readJson(mime.data(clipsMimeType)), date);
    if(ids.empty())
      return {};
    placeAbove(edit, track, ids);
    macro.submit(new Command::PasteClips{edit.finish()});
    std::vector<TrackClip*> res;
    for(const auto& id : ids)
      res.push_back(&track.clips.at(id));
    return res;
  }

  return drop(macro, track, date, Scenario::droppedProcesses(mime, ctx, choose));
}

std::vector<TrackClip*> drop(
    Scenario::Command::Macro& macro, const Model& track, TimeVal date,
    const std::vector<Dropped>& dropped, const DropPlace& place)
{
  const auto& ctx = track.context();
  std::vector<Id<TrackClip>> ids;
  for(const auto& d : dropped)
  {
    const auto length = d.clipLength();
    EditBuilder edit{ctx};
    const auto id = edit.create(track, date, length, [&](TrackClip& clip) {
      if(!d.name.isEmpty())
        clip.metadata().setName(d.name);
    });
    placeAbove(edit, track, ClipIds{id});
    macro.submit(new Command::AddClips{edit.finish()});
    date += length;

    if(!fillContent(macro, track.clips.at(id).content(), d))
    {
      EditBuilder none{ctx};
      none.remove(track.clips.at(id));
      macro.submit(new Command::RemoveClips{none.finish()});
      continue;
    }
    const auto& clip = track.clips.at(id);
    if(const auto loop = isLoop(clip.content(), d); loop && *loop)
    {
      EditBuilder looped{ctx};
      auto p = clip.placement();
      p.settings.end = EndMode::Loop;
      looped.place(clip, p);
      macro.submit(new Command::SetClipsEnd{looped.finish()});
    }
    ids.push_back(id);
  }

  if(place.mode != DropMode::Free && !ids.empty())
  {
    EditBuilder edit{ctx};
    placeDropped(edit, track, ids, place);
    if(auto e = edit.finish(); !e.empty())
      macro.submit(new Command::OverwriteClips{std::move(e)});
  }

  std::vector<TrackClip*> res;
  for(const auto& id : ids)
    res.push_back(&track.clips.at(id));
  return res;
}
}
