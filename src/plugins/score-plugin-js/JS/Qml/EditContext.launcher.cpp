// Clip launchers: editing them, playing them.
#include "EditContext.hpp"

#include <score/document/DocumentContext.hpp>

#if defined(SCORE_JS_HAS_CLIPS)
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <JS/Qml/LauncherClipSettings.hpp>
#include <JS/Qml/ParseOptions.hpp>
#include <JS/Qml/ParseQuantization.hpp>
#include <JS/Qml/ParseTrigger.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <limits>
#endif

namespace JS
{
#if defined(SCORE_JS_HAS_CLIPS)
namespace
{
using Clips::LauncherClip;
using Launcher = Clips::Launcher::Model;
using Clips::Launcher::Request;

constexpr const char* launch_modes[]{"trigger", "toggle", "gate", "retrigger"};
constexpr const char* follow_actions[]{
    "none", "stop", "next", "previous", "first", "last", "random", "clip"};

template <std::size_t N>
int indexIn(const char* const (&names)[N], const QJSValue& v)
{
  const auto s = v.toString();
  for(std::size_t i = 0; i < N; i++)
    if(s == QLatin1String(names[i]))
      return int(i);
  return -1;
}

//! -1 if there is none
int laneIndex(const Launcher& launcher, const QJSValue& v)
{
  const auto& lanes = launcher.lanes();
  if(v.isNumber())
    return placeIn(v, lanes);
  for(std::size_t i = 0; i < lanes.size(); i++)
    if(lanes[i].name == v.toString())
      return int(i);
  return -1;
}

int rowIndex(const Launcher& launcher, const QJSValue& v)
{
  const auto rows = launcher.rows();
  if(v.isNumber())
    return placeIn(v, rows);
  const auto src = Scenario::closestParentWithScenes(launcher);
  const auto scene = src ? src.settings->find(ossia::value{v.toString().toStdString()})
                         : nullptr;
  for(std::size_t i = 0; i < rows.size(); i++)
    if(scene ? rows[i].scene == scene->id : rows[i].name == v.toString())
      return int(i);
  return -1;
}

std::optional<Clips::Cell> cellArgument(
    const EditJsContext& ctx, const Launcher& launcher, const QJSValue& lane,
    const QJSValue& scene, const char* function)
{
  const int i = laneIndex(launcher, lane), j = rowIndex(launcher, scene);
  if(i < 0)
    ctx.raise(QStringLiteral("Editor.%1: no lane \"%2\"")
                  .arg(QLatin1String(function), lane.toString()));
  else if(j < 0)
    ctx.raise(QStringLiteral("Editor.%1: no scene \"%2\"")
                  .arg(QLatin1String(function), scene.toString()));
  else
    return Clips::Cell{launcher.lanes()[i].id, launcher.rows()[j].scene};
  return std::nullopt;
}

const Launcher& launcherOf(const LauncherClip& clip)
{
  return *safe_cast<const Launcher*>(clip.parent());
}

bool given(const QJSValue& v)
{
  return !v.isUndefined() && !v.isNull();
}
}

static QString sceneName(const Launcher& launcher, const LauncherClip& clip)
{
  const auto rows = launcher.rows();
  const auto row = Clips::Launcher::indexOf(launcher, clip).row;
  return ossia::valid_index(row, rows) ? rows[row].name : QString{};
}

QVariantMap launchSettings(const EditJsContext& ctx, const LauncherClip& clip)
{
  const auto& launcher = launcherOf(clip);
  const auto& l = clip.launch();
  QVariantMap follow{
      {"action", QString::fromLatin1(follow_actions[int(l.follow.kind)])},
      {"loops", l.follow.loops},
      {"chance", l.follow.chance}};
  if(l.follow.clip)
    if(auto it = launcher.clips.find(*l.follow.clip); it != launcher.clips.end())
      follow["clip"] = QVariant::fromValue(ctx.ret(&*it));
  return {
      {"lane", Clips::Launcher::indexOf(launcher, clip).lane},
      {"scene", sceneName(launcher, clip)},
      {"mode", QString::fromLatin1(launch_modes[int(l.mode)])},
      {"quantization", l.atClipEnd ? QVariant{QStringLiteral("end")}
                       : l.quantization ? QVariant{*l.quantization}
                                        : QVariant{}},
      {"lateTolerance",
       l.lateTolerance ? QVariant{int(l.lateTolerance->count())} : QVariant{}},
      {"legato", l.legato},
      {"trigger", l.trigger.expression.toString()},
      {"release", l.release.expression.toString()},
      {"follow", follow}};
}

QString readLaunchSettings(
    const EditJsContext& ctx, const LauncherClip& clip, const QJSValue& settings,
    Clips::CellPlacement& p)
{
  const auto& launcher = launcherOf(clip);
  const auto has = [&](const char* key) { return settings.hasProperty(key); };
  if(const auto lane = settings.property("lane");
     has("lane")
     && wholeNumber(lane) != Clips::Launcher::indexOf(launcher, clip).lane)
  {
    const int i = laneIndex(launcher, lane);
    if(i < 0)
      return QStringLiteral("no lane \"%1\"").arg(lane.toString());
    p.lane = launcher.lanes()[i].id;
  }
  // Several rows can have the name of the one where it is, which are then not
  // where it goes.
  if(const auto scene = settings.property("scene");
     has("scene") && (scene.isNumber() || scene.toString() != sceneName(launcher, clip)))
  {
    const int i = rowIndex(launcher, scene);
    if(i < 0)
      return QStringLiteral("no scene \"%1\"").arg(scene.toString());
    p.scene = launcher.rows()[i].scene;
  }
  if(has("mode"))
  {
    const int i = indexIn(launch_modes, settings.property("mode"));
    if(i < 0)
      return QStringLiteral(
          "the mode must be \"trigger\", \"toggle\", \"gate\" or \"retrigger\"");
    p.launch.mode = Clips::LaunchMode(i);
  }
  for(const char* key : {"quantization", "quantize"})
  {
    if(!has(key))
      continue;
    const auto v = settings.property(key);
    p.launch.atClipEnd = v.toString() == QLatin1String("end");
    if(!given(v))
      p.launch.quantization.reset();
    else if(!p.launch.atClipEnd)
    {
      const auto rate = parseQuantization(v);
      if(!rate)
        return QStringLiteral("the quantization must be null, \"end\", %1")
            .arg(QLatin1String(quantizationHelp));
      p.launch.quantization = rate;
    }
  }
  if(has("legato"))
  {
    const auto v = settings.property("legato");
    if(!v.isBool())
      return QStringLiteral("legato must be true or false");
    p.launch.legato = v.toBool();
  }
  for(const auto& [key, to] :
      {std::pair{"trigger", &p.launch.trigger}, std::pair{"release", &p.launch.release}})
  {
    if(!has(key))
      continue;
    const auto v = settings.property(key);
    auto parsed = parseTrigger(v);
    if(!parsed)
      return triggerError(QLatin1String(key), v);
    to->expression = *std::move(parsed);
  }
  if(has("follow"))
  {
    const auto follow = settings.property("follow");
    if(const auto error = optionsError(follow, {"action", "loops", "chance", "clip"});
       !error.isEmpty())
      return QStringLiteral("follow: %1").arg(error);
    if(follow.hasProperty("action"))
    {
      const int i = indexIn(follow_actions, follow.property("action"));
      if(i < 0)
        return QStringLiteral(
            "what follows must be \"none\", \"stop\", \"next\", \"previous\", "
            "\"first\", \"last\", \"random\" or \"clip\"");
      p.launch.follow.kind = Clips::FollowKind(i);
    }
    if(follow.hasProperty("loops"))
    {
      const auto loops = finiteNumber(follow.property("loops"));
      if(!loops || *loops < 1. || *loops > std::numeric_limits<int32_t>::max())
        return QStringLiteral("the loops before what follows must be 1 or more");
      p.launch.follow.loops = int32_t(*loops);
    }
    if(follow.hasProperty("chance"))
    {
      const auto chance = finiteNumber(follow.property("chance"));
      if(!chance || *chance < 0. || *chance > 1.)
        return QStringLiteral("the chance of what follows must be from 0 to 1");
      p.launch.follow.chance = *chance;
    }
    if(follow.hasProperty("clip"))
    {
      const auto to
          = qobject_cast<LauncherClip*>(ctx.unwrap(follow.property("clip").toQObject()));
      if(!to || to->parent() != clip.parent())
        return QStringLiteral("the clip which follows must be in the same launcher");
      p.launch.follow.clip = to->id();
    }
  }
  return {};
}

QObject* EditJsContext::createLauncher(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto itv = require<Scenario::IntervalModel>(obj, "createLauncher", "an interval");
  if(!itv)
    return ret(nullptr);
  auto [m, _] = macro(*doc);
  auto proc = m->createProcessInNewSlot(
      *itv, Metadata<ConcreteKey_k, Launcher>::get(), {});
  m->showRack(*itv);
  return ret(proc);
}

bool EditJsContext::isLauncher(const QObject* obj)
{
  return qobject_cast<const Launcher*>(obj);
}

QVariantList EditJsContext::launcherLanes(QObject* obj)
{
  QVariantList res;
  if(auto l = qobject_cast<Launcher*>(obj))
    for(const auto& lane : l->lanes())
    {
      QVariantList outlets;
      for(Process::Outlet* o : l->lanePorts().of(lane.id))
        outlets.push_back(QVariant::fromValue(ret(o)));
      QVariantList inlets;
      for(Process::Inlet* i : l->lanePorts().inletsOf(lane.id))
        inlets.push_back(QVariant::fromValue(ret(i)));
      res.push_back(QVariantMap{
          {"name", lane.name},
          {"color", lane.color.name()},
          {"volume", lane.gain},
          {"ignoresScenes", lane.ignoresScenes},
          {"inlets", inlets},
          {"outlets", outlets}});
    }
  return res;
}

int EditJsContext::addLauncherLane(QObject* obj, const QJSValue& lane, double index)
{
  auto doc = ctx();
  auto l = doc ? qobject_cast<Launcher*>(obj) : nullptr;
  const auto place = l ? newPlace(index, l->lanes().size(), "addLane") : std::nullopt;
  if(!place)
    return -1;
  Clips::EditBuilder edit{*doc};
  const auto id = Clips::Launcher::addLane(
      edit, *l, ossia::valid_index(*place, l->lanes()) ? *place : -1,
      lane.isString() ? lane.toString() : QString{});
  auto [m, call] = macro(*doc);
  submit(*m, new Clips::Command::EditLanes{edit.finish()});
  const auto& lanes = l->lanes();
  const auto it = ossia::find_if(lanes, [&](const auto& n) { return n.id == id; });
  if(it == lanes.end())
    return -1;
  const int at = int(it - lanes.begin());
  if(!lane.isString() && !setLauncherLane(l, at, lane, "addLane"))
  {
    call.rollback();
    return -1;
  }
  return at;
}

bool EditJsContext::setLauncherLane(
    QObject* obj, const QJSValue& lane, const QJSValue& settings, const char* function)
{
  auto doc = ctx();
  auto l = doc ? qobject_cast<Launcher*>(obj) : nullptr;
  if(!l)
    return false;
  const auto wrong = [&](const QString& what) {
    raise(QStringLiteral("Editor.%1: %2").arg(QLatin1String(function), what));
    return false;
  };
  const int i = laneIndex(*l, lane);
  if(i < 0)
    return wrong(QStringLiteral("no lane \"%1\"").arg(lane.toString()));

  // The outlets are among what lanes() gives
  if(!checkOptions(
         settings, function,
         {"name", "color", "volume", "ignoresScenes", "inlets", "outlets"}))
    return false;

  auto res = l->lanes()[i];
  if(settings.hasProperty("name"))
    res.name = settings.property("name").toString();
  if(settings.hasProperty("volume"))
  {
    const auto volume = finiteNumber(settings.property("volume"));
    if(!volume || *volume < 0.)
      return wrong(QStringLiteral("the volume must be a positive number"));
    res.gain = *volume;
  }
  if(settings.hasProperty("ignoresScenes"))
  {
    const auto v = settings.property("ignoresScenes");
    if(!v.isBool())
      return wrong(QStringLiteral("ignoresScenes must be true or false"));
    res.ignoresScenes = v.toBool();
  }
  if(settings.hasProperty("color"))
  {
    const auto color = colorArgument(settings.property("color").toString(), function);
    if(!color)
      return false;
    res.color = *color;
  }

  Clips::EditBuilder edit{*doc};
  Clips::Launcher::changeLane(edit, *l, res.id, [&](Clips::Lane& n) { n = res; });
  if(auto e = edit.finish(); !e.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::Command::EditLanes{std::move(e)});
  }
  return true;
}

void EditJsContext::removeLauncherLane(QObject* obj, const QJSValue& lane)
{
  auto doc = ctx();
  auto l = doc ? qobject_cast<Launcher*>(obj) : nullptr;
  if(!l)
    return;
  const int i = laneIndex(*l, lane);
  if(i < 0)
    return raise(
        QStringLiteral("Editor.removeLane: no lane \"%1\"").arg(lane.toString()));
  Clips::EditBuilder edit{*doc};
  Clips::Launcher::removeLane(edit, *l, l->lanes()[i].id);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::EditLanes{edit.finish()});
}

void EditJsContext::moveLauncherLane(
    QObject* obj, const QJSValue& lane, const QJSValue& index)
{
  auto doc = ctx();
  auto l = doc ? qobject_cast<Launcher*>(obj) : nullptr;
  if(!l)
    return;
  const int i = laneIndex(*l, lane);
  if(i < 0)
    return raise(
        QStringLiteral("Editor.moveLane: no lane \"%1\"").arg(lane.toString()));
  const int to = placeIn(index, l->lanes());
  if(to < 0)
    return raise(QStringLiteral("Editor.moveLane: no lane has the index %1")
                     .arg(index.toString()));
  Clips::EditBuilder edit{*doc};
  Clips::Launcher::moveLane(edit, *l, l->lanes()[i].id, to);
  if(auto e = edit.finish(); !e.empty())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new Clips::Command::EditLanes{std::move(e)});
  }
}

QObject* EditJsContext::clip(QObject* obj, QJSValue lane, QJSValue scene)
{
  if(!readArguments("clip", {&obj}, {&lane, &scene}))
    return ret(nullptr);
  auto l = require<Launcher>(unwrap(obj), "clip", "a clip launcher");
  if(!l)
    return ret(nullptr);
  const auto cell = cellArgument(*this, *l, lane, scene, "clip");
  return ret(cell ? l->at(cell->first, cell->second) : nullptr);
}

QObject* EditJsContext::createClip(
    QObject* obj, QJSValue lane, QJSValue scene, QJSValue duration)
{
  if(!readArguments("createClip", {&obj}, {&lane, &scene, &duration}))
    return ret(nullptr);
  obj = unwrap(obj);
  auto doc = ctx();
  auto l
      = doc ? require<Launcher>(obj, "createClip", "a clip launcher") : nullptr;
  if(!l)
    return ret(nullptr);
  const auto cell = cellArgument(*this, *l, lane, scene, "createClip");
  const auto length = cell ? timeArgument(duration, "createClip", "the duration")
                           : std::nullopt;
  if(!length)
    return ret(nullptr);
  Clips::EditBuilder edit{*doc};
  const auto id = edit.create(
      *l, cell->first, cell->second, *length, [](Clips::LauncherClip& clip) {
    auto p = clip.placement();
    p.settings.end = Clips::EndMode::Loop;
    clip.setPlacement(p);
  });
  Clips::Launcher::freeCell(edit, *l, id);
  auto [m, _] = macro(*doc);
  submit(*m, new Clips::Command::AddClips{edit.finish()});
  return ret(&l->clips.at(id));
}

QVariantList EditJsContext::addFile(
    QObject* obj, QJSValue lane, QJSValue scene, QString path)
{
  if(!readArguments("addFile", {&obj}, {&lane, &scene}))
    return {};
  QVariantList res;
  obj = unwrap(obj);
  auto doc = ctx();
  auto l
      = doc ? require<Launcher>(obj, "addFile", "a clip launcher") : nullptr;
  if(!l || !cellArgument(*this, *l, lane, scene, "addFile"))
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
  const auto ids = Clips::Launcher::drop(
      *m, *l, {laneIndex(*l, lane), rowIndex(*l, scene)}, mime);
  for(const auto& id : ids)
    res.push_back(QVariant::fromValue(ret(&l->clips.at(id))));
  if(res.empty())
    raise(QStringLiteral("Editor.addFile: nothing plays %1").arg(path));
  return res;
}

bool EditJsContext::requestClip(
    QObject* obj, ClipRequest kind, const QJSValue& options, const char* function)
{
  const auto launcher = qobject_cast<Launcher*>(obj);
  const auto clip = qobject_cast<LauncherClip*>(obj);
  if(!clip && !(launcher && kind == ClipRequest::Stop))
    return false;
  Request r;
  if(!checkOptions(options, function, {"quantize", "quantization"})
     || !quantizeOption(options, function, r.quantization))
    return true;
  if(launcher)
  {
    r.kind = Request::StopAll;
    Clips::Launcher::launch(*launcher, r);
    return true;
  }
  if(kind == ClipRequest::Launch && !launcherOf(*clip).executing()
     && !shownDocumentOf(*clip, function))
    return true;
  r.clip = clip->id();
  r.kind = kind == ClipRequest::Launch    ? Request::Press
           : kind == ClipRequest::Release ? Request::Release
                                          : Request::Stop;
  Clips::Launcher::launch(launcherOf(*clip), r);
  return true;
}

QVariantList EditJsContext::status(QObject* obj)
{
  QVariantList res;
  auto l = require<Launcher>(unwrap(obj), "status", "a clip launcher");
  if(!l)
    return res;
  const auto clip = [&](const std::optional<Id<LauncherClip>>& id) {
    const auto it = id ? l->clips.find(*id) : l->clips.end();
    return QVariant::fromValue(ret(it != l->clips.end() ? &*it : nullptr));
  };
  for(const auto& lane : l->lanes())
  {
    const auto s = l->status(lane.id);
    res.push_back(QVariantMap{
        {"playing", clip(s.playing)},
        {"waiting", clip(s.waiting)},
        {"position", s.position.msec()},
        {"length", s.length.msec()},
        {"wait", s.wait ? QVariant{s.wait->msec()} : QVariant{}},
        {"stopping", s.waits == Clips::Launcher::LaneStatus::Stop}});
  }
  return res;
}
#else
QObject* EditJsContext::createLauncher(QObject*)
{
  unavailable("createLauncher", "clip launchers");
  return nullptr;
}
bool EditJsContext::isLauncher(const QObject*)
{
  return false;
}
QVariantList EditJsContext::launcherLanes(QObject*)
{
  return {};
}
int EditJsContext::addLauncherLane(QObject*, const QJSValue&, double)
{
  return -1;
}
bool EditJsContext::setLauncherLane(
    QObject*, const QJSValue&, const QJSValue&, const char*)
{
  return false;
}
void EditJsContext::removeLauncherLane(QObject*, const QJSValue&) { }
void EditJsContext::moveLauncherLane(QObject*, const QJSValue&, const QJSValue&) { }
QObject* EditJsContext::clip(QObject*, QJSValue, QJSValue)
{
  unavailable("clip", "clip launchers");
  return nullptr;
}
QObject* EditJsContext::createClip(QObject*, QJSValue, QJSValue, QJSValue)
{
  unavailable("createClip", "clip launchers");
  return nullptr;
}
QVariantList EditJsContext::addFile(QObject*, QJSValue, QJSValue, QString)
{
  unavailable("addFile", "clip launchers");
  return {};
}
bool EditJsContext::requestClip(QObject*, ClipRequest, const QJSValue&, const char*)
{
  return false;
}
QVariantList EditJsContext::status(QObject*)
{
  unavailable("status", "clip launchers");
  return {};
}
#endif
}
