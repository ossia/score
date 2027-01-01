#include "EditContext.hpp"

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/document/DocumentContext.hpp>

#if defined(SCORE_JS_HAS_CLIPS)
#include <JS/Qml/LauncherClipSettings.hpp>
#include <JS/Qml/ParseOptions.hpp>

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif

#include <cmath>

#include <chrono>

namespace JS
{
std::optional<TimeVal> EditJsContext::dateArgument(
    const QJSValue& v, const char* function, const char* name) const
{
  if(v.isNumber() && v.toNumber() < 0.)
  {
    const auto t = timeArgument(QJSValue{-v.toNumber()}, function, name);
    return t ? std::optional{TimeVal::zero() - *t} : std::nullopt;
  }
  return timeArgument(v, function, name);
}

#if defined(SCORE_JS_HAS_CLIPS)
namespace
{
constexpr const char* end_modes[]{"stop", "loop", "hold"};

struct Selected
{
  Clips::Track::Model* track{};
  Clips::ClipIds ids;
};

Selected clipsOfTrack(EditJsContext& ctx, const QVariantList& list, const char* function)
{
  Selected res;
  for(const auto& v : list)
  {
    auto clip = qobject_cast<Clips::TrackClip*>(ctx.unwrap(v.value<QObject*>()));
    auto track = clip ? qobject_cast<Clips::Track::Model*>(clip->parent()) : nullptr;
    if(!track || (res.track && res.track != track))
    {
      ctx.raise(QStringLiteral("Editor.%1: expected clips of one track")
                    .arg(QLatin1String(function)));
      return {};
    }
    res.track = track;
    res.ids.push_back(clip->id());
  }
  return res;
}
}

QObject* EditJsContext::createTrack(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = require<Scenario::IntervalModel>(obj, "createTrack", "an interval");
  if(!itv)
    return ret(nullptr);
  auto [m, _] = macro(*doc);
  auto proc = m->createProcessInNewSlot(
      *itv, Metadata<ConcreteKey_k, Clips::Track::Model>::get(), {});
  m->showRack(*itv);
  return ret(proc);
}

QVariantList EditJsContext::clips(QObject* obj)
{
  QVariantList res;
  obj = unwrap(obj);
  if(auto launcher = qobject_cast<Clips::Launcher::Model*>(obj))
  {
    auto clips = Clips::byId(*launcher);
    Clips::sortByCell(*launcher, clips);
    for(auto clip : clips)
      res.push_back(QVariant::fromValue(ret(clip)));
    return res;
  }
  if(auto track = require<Clips::Track::Model>(obj, "clips", "a track or a clip launcher"))
    for(auto clip : track->clipsByDate())
      res.push_back(QVariant::fromValue(ret(clip)));
  return res;
}

QObject*
EditJsContext::createClip(QObject* obj, QJSValue start, QJSValue duration)
{
  if(!readArguments("createClip", {&obj}, {&start, &duration}))
    return ret(nullptr);
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto track = require<Clips::Track::Model>(obj, "createClip", "a track");
  if(!track)
    return ret(nullptr);
  const auto date = timeArgument(start, "createClip", "the start");
  const auto length = date ? timeArgument(duration, "createClip", "the duration")
                           : std::nullopt;
  if(!length)
    return ret(nullptr);

  Clips::EditBuilder edit{*doc};
  const auto id = edit.create(*track, *date, *length);
  Clips::placeAbove(edit, *track, Clips::ClipIds{id});
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::AddClips{edit.finish()});
  return ret(&track->clips.at(id));
}

QVariantList EditJsContext::addFile(QObject* obj, QJSValue start, QString path)
{
  if(!readArguments("addFile", {&obj}, {&start}))
    return {};
  QVariantList res;
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return res;
  auto track = require<Clips::Track::Model>(obj, "addFile", "a track");
  if(!track)
    return res;
  const auto date = timeArgument(start, "addFile", "the start");
  if(!date)
    return res;
  path = locateFilePath(path);
  if(!QFileInfo::exists(path))
  {
    raise(QStringLiteral("Editor.addFile: no file at %1").arg(path));
    return res;
  }

  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(path)});
  auto [m, _] = macro(*doc);
  for(auto clip : Clips::Track::drop(*m, *track, *date, mime))
    res.push_back(QVariant::fromValue(ret(clip)));
  if(res.empty())
    raise(QStringLiteral("Editor.addFile: nothing plays %1").arg(path));
  return res;
}

QObject* EditJsContext::content(QObject* obj)
{
  obj = unwrap(obj);
  if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
    return ret(&clip->content());
  auto clip = require<Clips::TrackClip>(obj, "content", "a clip");
  return ret(clip ? &clip->content() : nullptr);
}

bool EditJsContext::readClipSettings(QObject* obj, QVariantMap& res)
{
  const auto common = [](const Clips::ClipModel& clip) -> QVariantMap {
    const auto& s = clip.settings();
    const auto loop = clip.loop();
    return {
        {"loopStart", loop.start.msec()},
        {"loopLength", loop.length().msec()},
        {"length", s.length.msec()},
        {"contentStart", s.contentStart.msec()},
        {"fadeIn", s.fadeIn.msec()},
        {"fadeOut", s.fadeOut.msec()},
        {"fadeInBefore", s.fadeInBefore.msec()},
        {"fadeInAfter", s.fadeInAfter.msec()},
        {"fadeOutBefore", s.fadeOutBefore.msec()},
        {"fadeOutAfter", s.fadeOutAfter.msec()},
        {"volume", s.gain},
        {"end", QString::fromLatin1(end_modes[int(s.end)])}};
  };
  if(auto clip = qobject_cast<Clips::LauncherClip*>(obj))
  {
    res = common(clip->clip());
    res.insert(launchSettings(*this, *clip));
    return true;
  }
  if(auto track = qobject_cast<Clips::Track::Model*>(obj))
  {
    res = {{"armed", track->armed()}};
    return true;
  }
  if(auto launcher = qobject_cast<Clips::Launcher::Model*>(obj))
  {
    res
        = {{"firstNote", launcher->firstNote()},
           {"followsScenes", launcher->followsScenes()},
           {"recording", launcher->recording()}};
    return true;
  }
  auto clip = qobject_cast<Clips::TrackClip*>(obj);
  if(!clip)
    return false;
  const auto p = clip->placement();
  res = common(clip->clip());
  res.insert("start", p.start.msec());
  res.insert("layer", p.layer);
  res.insert("muted", p.muted);
  return true;
}

bool EditJsContext::changeClipSettings(QObject* obj, const QJSValue& settings)
{
  const auto boolean = [&](const char* key) -> std::optional<bool> {
    const auto v = settings.property(QLatin1String(key));
    if(v.isBool())
      return v.toBool();
    raise(QStringLiteral("Editor.set: %1 must be true or false").arg(QLatin1String(key)));
    return std::nullopt;
  };
  if(auto track = qobject_cast<Clips::Track::Model*>(obj))
  {
    auto doc = ctx();
    if(!doc || !checkOptions(settings, "set", {"armed"})
       || !settings.hasProperty("armed"))
      return true;
    const auto armed = boolean("armed");
    if(!armed || track->armed() == *armed)
      return true;
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::SetTrackArmed{*track, *armed});
    return true;
  }
  if(auto launcher = qobject_cast<Clips::Launcher::Model*>(obj))
  {
    auto doc = ctx();
    if(!doc || !checkOptions(settings, "set", {"firstNote", "followsScenes", "recording"}))
      return true;
    const bool records = settings.hasProperty("recording");
    const auto recording = records ? boolean("recording") : std::nullopt;
    if(records && !recording)
      return true;
    const bool follow = settings.hasProperty("followsScenes");
    const auto follows = follow ? boolean("followsScenes") : std::nullopt;
    if(follow && !follows)
      return true;
    if(recording.value_or(false) && !launcher->canRecord())
    {
      raise(QStringLiteral(
                "Editor.set: %1 is not directly in an interval, where the tracks go")
                .arg(describeObject(launcher)));
      return true;
    }
    Clips::EditBuilder edit{*doc};
    if(settings.hasProperty("firstNote"))
    {
      const auto v = settings.property("firstNote");
      const auto note = wholeNumber(v);
      if(!note || *note < 0 || *note > 127)
      {
        raise(QStringLiteral("Editor.set: the note must be from 0 to 127, not %1")
                  .arg(v.toString()));
        return true;
      }
      edit.setFirstNote(*launcher, *note);
    }
    auto res = edit.finish();
    const bool changes = follows && *follows != launcher->followsScenes();
    if(changes || !res.empty())
    {
      auto [m, _] = macro(*doc);
      if(!res.empty())
        submit(*m, new Clips::Command::SetFirstNote{std::move(res)});
      if(changes)
        submit(*m, new Clips::SetFollowsScenes{*launcher, *follows});
    }
    if(recording)
      launcher->setRecording(*recording);
    return true;
  }
  if(!qobject_cast<Clips::LauncherClip*>(obj) && !qobject_cast<Clips::TrackClip*>(obj))
    return false;
  editClip(obj, settings);
  return true;
}

void EditJsContext::editClip(QObject* obj, const QJSValue& settings)
{
  auto doc = ctx();
  if(!doc)
    return;
  const auto inLauncher = qobject_cast<Clips::LauncherClip*>(obj);
  const auto clip = qobject_cast<Clips::TrackClip*>(obj);
  if(!clip && !inLauncher)
    return;

  if(!(clip ? checkOptions(
                  settings, "set",
                  {"start", "length", "contentStart", "loopStart", "loopLength",
                   "fadeIn", "fadeOut",
                   "fadeInBefore", "fadeInAfter", "fadeOutBefore", "fadeOutAfter",
                   "volume", "end", "layer", "muted"})
            : checkOptions(
                  settings, "set",
                  {"lane", "scene", "length", "contentStart", "loopStart",
                   "loopLength", "fadeIn", "fadeOut",
                   "fadeInBefore", "fadeInAfter", "fadeOutBefore", "fadeOutAfter",
                   "volume", "end", "mode", "quantize", "quantization", "lateTolerance",
                   "legato", "trigger", "release", "follow"})))
    return;

  auto p = clip ? clip->placement() : Clips::Placement{};
  const auto& model = clip ? clip->clip() : inLauncher->clip();
  auto s = model.settings();
  const auto has = [&](const char* key) { return settings.hasProperty(key); };
  const auto time = [&](const char* key, TimeVal& t) {
    if(!has(key))
      return true;
    // Only what a clip plays can start before it.
    const auto v = &t == &s.contentStart
                       ? dateArgument(settings.property(key), "set", key)
                       : timeArgument(settings.property(key), "set", key);
    if(v)
      t = *v;
    return v.has_value();
  };
  if(has("fadeIn"))
    s.setFadeIn({});
  if(has("fadeOut"))
    s.setFadeOut({});
  if(!time("start", p.start) || !time("length", s.length)
     || !time("contentStart", s.contentStart) || !time("fadeIn", s.fadeIn)
     || !time("fadeOut", s.fadeOut) || !time("fadeInBefore", s.fadeInBefore)
     || !time("fadeInAfter", s.fadeInAfter) || !time("fadeOutBefore", s.fadeOutBefore)
     || !time("fadeOutAfter", s.fadeOutAfter))
    return;
  if(has("volume"))
  {
    const auto volume = finiteNumber(settings.property("volume"));
    if(!volume || *volume < 0.)
      return raise(
          QStringLiteral("Editor.set: the volume must be a positive number"));
    s.gain = *volume;
  }
  if(has("end"))
  {
    const auto name = settings.property("end").toString();
    int mode = -1;
    for(int i = 0; i < int(std::size(end_modes)); i++)
      if(name == QLatin1String(end_modes[i]))
        mode = i;
    if(mode < 0)
      return raise(QStringLiteral(
          "Editor.set: the end must be \"stop\", \"loop\" or \"hold\""));
    if(Clips::EndMode(mode) != Clips::EndMode::Loop)
      s.end = Clips::EndMode(mode);
    else if(has("loopStart") || has("loopLength"))
      s.end = Clips::EndMode::Loop;
    else
      model.startLooping(s);
  }
  if(has("loopStart") || hasOption(settings, "loopLength"))
  {
    const auto current = model.loop(s);
    TimeVal start = current.start, length = current.length();
    if(!time("loopStart", start) || (hasOption(settings, "loopLength") && !time("loopLength", length)))
      return;
    model.setLoop(s, {start, start + length});
  }
  if(has("loopLength") && !hasOption(settings, "loopLength"))
    model.setLoop(s, {});

  Clips::EditBuilder edit{*doc};
  if(inLauncher)
  {
    auto cell = inLauncher->placement();
    cell.settings = s;
    if(const auto error = readLaunchSettings(*this, *inLauncher, settings, cell);
       !error.isEmpty())
      return raise(QStringLiteral("Editor.set: %1").arg(error));
    if(hasOption(settings, "lateTolerance"))
    {
      const auto t = timeArgument(
          settings.property("lateTolerance"), "set", "lateTolerance");
      if(!t)
        return;
      cell.launch.lateTolerance = std::chrono::milliseconds{std::llround(t->msec())};
    }
    else if(has("lateTolerance"))
    {
      cell.launch.lateTolerance.reset();
    }
    edit.place(*inLauncher, cell);
    if(cell.lane != inLauncher->lane() || cell.scene != inLauncher->scene())
      Clips::Launcher::freeCell(
          edit, *safe_cast<const Clips::Launcher::Model*>(inLauncher->parent()),
          inLauncher->id());
  }
  else
  {
    p.settings = s;
    if(has("layer"))
    {
      const auto v = wholeNumber(settings.property("layer"));
      if(!v)
        return raise(
            QStringLiteral("Editor.set: the layer must be a whole number"));
      p.layer = *v;
    }
    if(has("muted"))
    {
      const auto v = settings.property("muted");
      if(!v.isBool())
        return raise(
            QStringLiteral("Editor.set: muted must be true or false"));
      p.muted = v.toBool();
    }
    edit.place(*clip, p);
  }
  if(auto res = edit.finish(); !res.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::Command::EditClips{std::move(res)});
  }
}

QObject* EditJsContext::moveClip(QObject* obj, QObject* to, QJSValue start)
{
  if(!readArguments("moveClip", {&obj, &to}, {&start}))
    return ret(nullptr);
  obj = unwrap(obj);
  to = unwrap(to);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto clip = require<Clips::TrackClip>(obj, "moveClip", "a clip of a track");
  auto track = clip ? require<Clips::Track::Model>(to, "moveClip", "a track") : nullptr;
  if(!track)
    return ret(nullptr);
  if(!Clips::EditBuilder::canMove(*clip, *track))
  {
    raise(QStringLiteral("Editor.moveClip: %1 is in the clip").arg(describeObject(track)));
    return ret(nullptr);
  }
  const auto date = timeArgument(start, "moveClip", "the start");
  if(!date)
    return ret(nullptr);

  auto p = clip->placement();
  p.start = *date;
  Clips::EditBuilder edit{*doc};
  auto id = clip->id();
  if(clip->parent() == track)
    edit.place(*clip, p);
  else
    id = edit.move(*clip, *track, p);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::MoveClips{edit.finish()});
  return ret(&track->clips.at(id));
}

QObject* EditJsContext::splitClip(QObject* obj, QJSValue at)
{
  if(!readArguments("splitClip", {&obj}, {&at}))
    return ret(nullptr);
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto clip = require<Clips::TrackClip>(obj, "splitClip", "a clip of a track");
  auto track = clip ? qobject_cast<Clips::Track::Model*>(clip->parent()) : nullptr;
  if(!track)
    return ret(nullptr);
  const auto date = timeArgument(at, "splitClip", "the date");
  if(!date)
    return ret(nullptr);

  Clips::EditBuilder edit{*doc};
  const auto id = Clips::split(edit, *track, clip->id(), *date);
  if(!id)
    return ret(nullptr);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::SplitClips{edit.finish()});
  return ret(&track->clips.at(*id));
}

QVariantList EditJsContext::duplicateClips(QVariantList list)
{
  QVariantList res;
  auto doc = ctx();
  if(!doc)
    return res;
  const auto [track, ids] = clipsOfTrack(*this, list, "duplicateClips");
  if(!track)
    return res;
  Clips::EditBuilder edit{*doc};
  const auto copies = Clips::duplicate(edit, *track, ids);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::DuplicateClips{edit.finish()});
  for(const auto& id : copies)
    res.push_back(QVariant::fromValue(ret(&track->clips.at(id))));
  return res;
}

void EditJsContext::trimBelowClips(QVariantList list)
{
  auto doc = ctx();
  if(!doc)
    return;
  const auto [track, ids] = clipsOfTrack(*this, list, "trimBelowClips");
  if(!track)
    return;
  Clips::EditBuilder edit{*doc};
  Clips::trimBelow(edit, *track, ids);
  if(auto res = edit.finish(); !res.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::Command::TrimBelowClips{std::move(res)});
  }
}

void EditJsContext::crossfadeClips(QVariantList list)
{
  auto doc = ctx();
  if(!doc)
    return;
  const auto [track, ids] = clipsOfTrack(*this, list, "crossfadeClips");
  if(!track)
    return;
  Clips::EditBuilder edit{*doc};
  Clips::crossfade(edit, *track, ids);
  if(auto res = edit.finish(); !res.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::Command::CrossfadeClips{std::move(res)});
  }
}

bool EditJsContext::removeClip(QObject* obj)
{
  auto clip = qobject_cast<Clips::TrackClip*>(obj);
  auto inLauncher = qobject_cast<Clips::LauncherClip*>(obj);
  auto doc = clip || inLauncher ? ctx() : nullptr;
  if(!doc)
    return false;
  Clips::EditBuilder edit{*doc};
  if(clip)
    edit.remove(*clip);
  else
    edit.remove(*inLauncher);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::RemoveClips{edit.finish()});
  return true;
}
#else
QObject* EditJsContext::createTrack(QObject*)
{
  unavailable("createTrack", "tracks");
  return nullptr;
}
QVariantList EditJsContext::clips(QObject*)
{
  unavailable("clips", "tracks");
  return {};
}
QObject* EditJsContext::createClip(QObject*, QJSValue, QJSValue)
{
  unavailable("createClip", "tracks");
  return nullptr;
}
QVariantList EditJsContext::addFile(QObject*, QJSValue, QString)
{
  unavailable("addFile", "tracks");
  return {};
}
QObject* EditJsContext::content(QObject*)
{
  unavailable("content", "tracks");
  return nullptr;
}
bool EditJsContext::readClipSettings(QObject*, QVariantMap&)
{
  return false;
}
bool EditJsContext::changeClipSettings(QObject*, const QJSValue&)
{
  return false;
}
QObject* EditJsContext::moveClip(QObject*, QObject*, QJSValue)
{
  unavailable("moveClip", "tracks");
  return nullptr;
}
QObject* EditJsContext::splitClip(QObject*, QJSValue)
{
  unavailable("splitClip", "tracks");
  return nullptr;
}
QVariantList EditJsContext::duplicateClips(QVariantList)
{
  unavailable("duplicateClips", "tracks");
  return {};
}
void EditJsContext::trimBelowClips(QVariantList)
{
  unavailable("trimBelowClips", "tracks");
}
void EditJsContext::crossfadeClips(QVariantList)
{
  unavailable("crossfadeClips", "tracks");
}
bool EditJsContext::removeClip(QObject*)
{
  return false;
}
#endif
}
