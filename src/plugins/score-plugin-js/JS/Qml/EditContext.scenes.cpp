// The scenes of the intervals: launching them, editing them, the inlets that
// follow them.
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>

#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/ParseOptions.hpp>
#include <JS/Qml/ParseQuantization.hpp>
#include <JS/Qml/ParseTrigger.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QJSValueIterator>

namespace JS
{
namespace
{
ossia::value sceneName(const QJSValue& v)
{
  if(v.isNumber())
    return ossia::value{wholeNumber(v).value_or(-1)};
  return ossia::value{v.toString().toStdString()};
}

ossia::value fromJs(const QJSValue& v, const Process::Inlet& inlet)
{
  auto res = ossia::qt::qt_to_ossia{}(v.toVariant());
  if(auto control = qobject_cast<const Process::ControlInlet*>(&inlet);
     control && control->value().valid() && res.valid())
    res = ossia::convert(res, control->value());
  return res;
}
}

std::optional<score::ColorRef>
EditJsContext::colorArgument(const QString& name, const char* function) const
{
  const auto res = score::ColorRef::ColorFromString(name);
  if(!res)
  {
    const auto colors = score::Skin::instance().getColors();
    QStringList names;
    names.reserve(colors.size());
    for(const auto& c : colors)
      names.push_back(c.second);
    raise(QStringLiteral("Editor.%1: \"%2\" is not a color of the skin: %3")
              .arg(QLatin1String(function), name, names.join(QStringLiteral(", "))));
  }
  return res;
}

Scenario::IntervalModel*
EditJsContext::sceneOwner(QObject* obj, const char* function) const
{
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, function, "an interval");
  if(!itv)
    return nullptr;
  const auto owner = Scenario::closestParentWithScenes(*itv);
  if(!owner)
    raise(QStringLiteral("Editor.%1: %2 has no scenes")
              .arg(QLatin1String(function), describeObject(itv)));
  return const_cast<Scenario::IntervalModel*>(owner.interval);
}

const Process::Scene* EditJsContext::sceneArgument(
    const Scenario::IntervalModel& itv, const QJSValue& scene,
    const char* function) const
{
  const auto res = itv.scenes()->find(sceneName(scene));
  if(!res)
    raise(QStringLiteral("Editor.%1: no scene \"%2\" in %3")
              .arg(QLatin1String(function), scene.toString(), describeObject(&itv)));
  return res;
}

void EditJsContext::requestScene(
    QObject* obj, Process::SceneRequest request, const QJSValue& options,
    const char* function)
{
  auto itv = sceneOwner(obj, function);
  if(!itv)
    return;
  if(request.kind == Process::SceneRequest::Launch && !itv->scenes()->find(request.scene))
  {
    raise(QStringLiteral("Editor.%1: no such scene in %2")
              .arg(QLatin1String(function), describeObject(itv)));
    return;
  }
  if(!checkOptions(options, function, {"quantize", "quantization"})
     || !quantizeOption(options, function, request.quantization))
    return;
  if(!itv->sceneStatus().running || Scenario::coming(*itv) == Scenario::Coming::Never)
  {
    raise(QStringLiteral("Editor.%1: %2 is not playing")
              .arg(QLatin1String(function), describeObject(itv)));
    return;
  }
  request.asker = Process::SceneAsker::Script;
  const auto kind = request.kind;
  itv->sceneRequested(request);
  if(kind != Process::SceneRequest::Back)
    if(const auto plug = score::GUIAppContext()
                             .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>())
      plug->execution().resumeDocument();
}

void EditJsContext::launchScene(QObject* interval, QJSValue scene, QJSValue options)
{
  if(!readArguments("launchScene", {&interval}, {&scene}, {&options}))
    return;
  if(options.isObject() && options.hasProperty(QStringLiteral("moveTo")))
    return launchAndMove(interval, scene, options);
  Process::SceneRequest r;
  r.scene = sceneName(scene);
  requestScene(interval, std::move(r), options, "launchScene");
}

void EditJsContext::launchAndMove(
    QObject* interval, const QJSValue& scene, const QJSValue& options)
{
  constexpr auto function = "launchScene";
  const auto itv = sceneOwner(interval, function);
  const auto s = itv ? sceneArgument(*itv, scene, function) : nullptr;
  std::optional<double> rate;
  if(!s || !checkOptions(options, function, {"quantize", "quantization", "moveTo"})
     || !quantizeOption(options, function, rate))
    return;
  if(!itv->sceneStatus().running)
    return raise(QStringLiteral("Editor.%1: %2 is not playing")
                     .arg(QLatin1String(function), describeObject(itv)));
  using enum Scenario::SceneMove;
  const auto to = options.property(QStringLiteral("moveTo")).toString();
  const auto move = to == u"first"      ? std::optional{First}
                    : to == u"previous" ? std::optional{Previous}
                    : to == u"next"     ? std::optional{Next}
                    : to == u"nearest"  ? std::optional{Nearest}
                                        : std::nullopt;
  if(!move)
    return raise(
        QStringLiteral("Editor.%1: moveTo is first, previous, next or nearest, not \"%2\"")
            .arg(QLatin1String(function), to));
  const auto marker = Scenario::markerOf(*itv, s->id, *move);
  if(!marker)
    return raise(QStringLiteral("Editor.%1: no such marker of \"%2\" in %3")
                     .arg(QLatin1String(function), scene.toString(), describeObject(itv)));
  Scenario::playFromMarker(*itv, *marker, rate, Process::SceneAsker::Script);
}

void EditJsContext::nextScene(QObject* interval, QJSValue options)
{
  if(!readArguments("nextScene", {&interval}, {}, {&options}))
    return;
  Process::SceneRequest r;
  r.kind = Process::SceneRequest::Next;
  requestScene(interval, std::move(r), options, "nextScene");
}

void EditJsContext::previousScene(QObject* interval, QJSValue options)
{
  if(!readArguments("previousScene", {&interval}, {}, {&options}))
    return;
  Process::SceneRequest r;
  r.kind = Process::SceneRequest::Previous;
  requestScene(interval, std::move(r), options, "previousScene");
}

void EditJsContext::holdScenes(QObject* interval, bool hold)
{
  if(auto itv = sceneOwner(interval, "holdScenes"))
    itv->setFollowsMarkers(!hold);
}

bool EditJsContext::scenesHeld(QObject* interval)
{
  const auto itv = sceneOwner(interval, "scenesHeld");
  return itv && !itv->followsMarkers();
}

void EditJsContext::backToTimeline(QObject* interval)
{
  const auto itv = sceneOwner(interval, "backToTimeline");
  if(!itv)
    return;
  Scenario::followMarkers(*itv, true);
  if(!itv->sceneStatus().running)
    return;
  Process::SceneRequest r;
  r.kind = Process::SceneRequest::Back;
  requestScene(interval, std::move(r), {}, "backToTimeline");
}

QJSValue EditJsContext::onSceneChanged(QJSValue interval, QJSValue callback)
{
  return observe(std::move(interval), QStringLiteral("scene"), std::move(callback));
}

QVariant EditJsContext::currentScene(QObject* obj)
{
  auto itv = sceneOwner(obj, "currentScene");
  const auto id = itv ? itv->sceneStatus().current : std::nullopt;
  return id ? QVariant{itv->scenes()->nameOf(*id)} : QVariant{};
}

QVariant EditJsContext::pendingScene(QObject* obj)
{
  auto itv = sceneOwner(obj, "pendingScene");
  const auto id = itv ? itv->sceneStatus().pending : std::nullopt;
  return id ? QVariant{itv->scenes()->nameOf(*id)} : QVariant{};
}

QVariantList EditJsContext::scenes(QObject* obj)
{
  QVariantList res;
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "scenes", "an interval");
  if(!itv)
    return res;
  const auto owner = Scenario::closestParentWithScenes(*itv);
  if(!owner)
    return res;
  for(const auto& s : owner.settings->scenes)
    res.push_back(QVariantMap{
        {"id", s.id.val()},
        {"name", s.name},
        {"color", s.color.name()},
        {"comment", s.comment},
        {"messages", messagesToJs(s.messages)},
        {"trigger", s.trigger.toString()},
        {"triggerActive", s.launchedByTrigger()},
        {"quantization", s.quantization ? QVariant{*s.quantization} : QVariant{}},
        {"lateTolerance",
         s.lateTolerance ? QVariant{int(s.lateTolerance->count())} : QVariant{}}});
  return res;
}

int EditJsContext::addScene(QObject* obj, QJSValue scene, double index)
{
  if(!readArguments("addScene", {&obj}, {}, {&scene}))
    return -1;
  obj = unwrap(obj);
  auto itv = require<Scenario::IntervalModel>(obj, "addScene", "an interval");
  if(itv)
    itv = const_cast<Scenario::IntervalModel*>(&Scenario::sceneLevel(*itv));
  auto doc = ctx();
  if(!itv || !doc)
    return -1;
  const auto place = newPlace(
      index, itv->scenes() ? itv->scenes()->scenes.size() : 0, "addScene");
  if(!place)
    return -1;
  const auto name = scene.isObject() ? scene.property("name") : scene;
  auto [m, call] = macro(*doc);
  auto cmd = new Scenario::Command::AddScene{
      *itv, name.isUndefined() || name.isNull() ? QString{} : name.toString(), *place};
  const auto id = cmd->scene();
  submit(*m, cmd);
  if(scene.isObject() && !editScene(*itv, id, scene, "addScene"))
  {
    call.rollback();
    return -1;
  }
  return itv->scenes()->indexOf(id);
}

QString EditJsContext::sceneLevel(QObject* obj)
{
  obj = unwrap(obj);
  const auto itv = require<Scenario::IntervalModel>(obj, "sceneLevel", "an interval");
  if(!itv)
    return {};
  switch(itv->sceneLevel())
  {
    case Scenario::SceneLevel::Parent:
      return QStringLiteral("parent");
    case Scenario::SceneLevel::Own:
      return QStringLiteral("own");
    case Scenario::SceneLevel::None:
      return QStringLiteral("none");
  }
  return {};
}

void EditJsContext::setSceneLevel(QObject* obj, QString level)
{
  using enum Scenario::SceneLevel;
  obj = unwrap(obj);
  const auto itv = require<Scenario::IntervalModel>(obj, "setSceneLevel", "an interval");
  auto doc = ctx();
  if(!itv || !doc)
    return;
  const auto to = level == u"parent" ? std::optional{Parent}
                  : level == u"own"  ? std::optional{Own}
                  : level == u"none" ? std::optional{None}
                                     : std::nullopt;
  if(!to)
    return raise(
        QStringLiteral("Editor.setSceneLevel: parent, own or none, not \"%1\"").arg(level));
  if(itv->graphal())
    return raise(QStringLiteral("Editor.setSceneLevel: %1 has no scenes")
                     .arg(describeObject(itv)));
  if(*to == itv->sceneLevel())
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetSceneLevel{*itv, *to});
}

void EditJsContext::removeScene(QObject* obj, QJSValue scene)
{
  if(!readArguments("removeScene", {&obj}, {&scene}))
    return;
  auto itv = sceneOwner(obj, "removeScene");
  auto s = itv ? sceneArgument(*itv, scene, "removeScene") : nullptr;
  auto doc = ctx();
  if(!s || !doc)
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::RemoveScene{*itv, s->id});
}

void EditJsContext::addSceneMarker(QObject* obj, QJSValue scene, QJSValue time)
{
  if(!readArguments("addSceneMarker", {&obj}, {&scene, &time}))
    return;
  auto itv = sceneOwner(obj, "addSceneMarker");
  auto s = itv ? sceneArgument(*itv, scene, "addSceneMarker") : nullptr;
  const auto date = s ? timeArgument(time, "addSceneMarker", "the time") : std::nullopt;
  auto doc = ctx();
  if(!date || !doc)
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::AddSceneMarker{*itv, *date, s->id});
}

void EditJsContext::removeSceneMarker(QObject* obj, QJSValue time)
{
  if(!readArguments("removeSceneMarker", {&obj}, {&time}))
    return;
  auto itv = sceneOwner(obj, "removeSceneMarker");
  const auto date
      = itv ? timeArgument(time, "removeSceneMarker", "the time") : std::nullopt;
  auto doc = ctx();
  if(!date || !doc)
    return;
  if(!itv->scenes()->markerAt(*date))
    return raise(QStringLiteral("Editor.removeSceneMarker: no scene marker at %1")
                     .arg(time.toString()));
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::RemoveSceneMarker{*itv, *date});
}

QVariantList EditJsContext::sceneMarkers(QObject* obj)
{
  QVariantList res;
  if(auto itv = sceneOwner(obj, "sceneMarkers"))
    for(const auto& marker : itv->sceneMarkers())
      res.push_back(QVariantMap{
          {"time", marker.date.msec()},
          {"scene", itv->scenes()->nameOf(marker.scene)}});
  return res;
}

void EditJsContext::moveScene(QObject* obj, QJSValue scene, QJSValue index)
{
  if(!readArguments("moveScene", {&obj}, {&scene, &index}))
    return;
  auto itv = sceneOwner(obj, "moveScene");
  auto s = itv ? sceneArgument(*itv, scene, "moveScene") : nullptr;
  auto doc = ctx();
  if(!s || !doc)
    return;
  const int to = placeIn(index, itv->scenes()->scenes);
  if(to < 0)
    return raise(QStringLiteral("Editor.moveScene: no scene has the index %1")
                     .arg(index.toString()));
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::MoveScene{*itv, s->id, to});
}

bool EditJsContext::launchOptions(
    const QJSValue& settings, const char* quantization, const char* lateTolerance,
    const char* function, std::optional<double>& rate,
    std::optional<std::chrono::milliseconds>& late) const
{
  const auto quantize = QLatin1String(quantization);
  if(settings.hasProperty(quantize))
  {
    rate.reset();
    if(const auto v = settings.property(quantize); !v.isNull() && !v.isUndefined())
    {
      rate = parseQuantization(v);
      if(!rate)
      {
        raise(QStringLiteral("Editor.%1: %2 must be null, %3")
                  .arg(QLatin1String(function), quantize, QLatin1String(quantizationHelp)));
        return false;
      }
    }
  }
  const auto tolerance = QLatin1String(lateTolerance);
  if(settings.hasProperty(tolerance))
  {
    late.reset();
    if(const auto v = settings.property(tolerance); !v.isNull() && !v.isUndefined())
    {
      const auto t = timeArgument(v, function, lateTolerance);
      if(!t)
        return false;
      late.emplace(std::llround(t->msec()));
    }
  }
  return true;
}

bool EditJsContext::editScene(
    Scenario::IntervalModel& itv, const Id<Process::Scene> id, const QJSValue& settings,
    const char* function)
{
  using namespace Scenario::Command;
  const auto doc = ctx();
  const auto s = itv.scenes()->find(id);
  // The id is among what scenes() gives
  if(!doc || !s
     || !checkOptions(
         settings, function,
         {"id", "name", "color", "comment", "messages", "trigger", "triggerActive",
          "quantization", "quantize", "lateTolerance"}))
    return false;
  const auto has
      = [&](const char* key) { return settings.hasProperty(QLatin1String(key)); };
  const auto wrong = [&](const QString& what) {
    raise(QStringLiteral("Editor.%1: %2").arg(QLatin1String(function), what));
    return false;
  };

  std::optional<score::ColorRef> color;
  if(has("color"))
  {
    color = colorArgument(settings.property("color").toString(), function);
    if(!color)
      return false;
  }
  std::optional<QVariantList> messages;
  if(has("messages"))
  {
    // What scenes() gives is a list, not an array
    const auto list = settings.property("messages").toVariant();
    if(list.typeId() != QMetaType::QVariantList)
      return wrong(QStringLiteral("the messages are a list of {address, value}"));
    messages = list.toList();
    if(const int i = firstNotMessage(*messages); i >= 0)
      return wrong(QStringLiteral("messages[%1] is not "
                                  "{address: \"device:/address\", value: ...}")
                       .arg(i));
  }
  std::optional<State::Expression> trigger;
  if(has("trigger"))
  {
    const auto v = settings.property("trigger");
    trigger = parseTrigger(v);
    if(!trigger)
      return wrong(triggerError(QStringLiteral("trigger"), v));
  }
  std::optional<bool> active;
  if(has("triggerActive"))
  {
    const auto v = settings.property("triggerActive");
    if(!v.isBool())
      return wrong(QStringLiteral("triggerActive must be true or false"));
    active = v.toBool();
    // What scenes() gives for a scene without a trigger can be given back
    if(!(trigger ? *trigger : s->trigger).hasChildren())
    {
      if(*active)
        return wrong(QStringLiteral("the scene \"%1\" has no trigger").arg(s->name));
      active.reset();
    }
  }
  auto rate = s->quantization;
  auto late = s->lateTolerance;
  if(!launchOptions(
         settings, has("quantize") ? "quantize" : "quantization", "lateTolerance",
         function, rate, late))
    return false;

  auto [m, _] = macro(*doc);
  if(has("name"))
    if(const auto name = settings.property("name").toString(); name != s->name)
      submit(*m, new RenameScene{itv, id, name});
  if(color && !(*color == itv.scenes()->find(id)->color))
    submit(*m, new SetSceneColor{itv, id, *color});
  if(has("comment"))
    if(const auto text = settings.property("comment").toString();
       text != itv.scenes()->find(id)->comment)
      submit(*m, new SetSceneComment{itv, id, text});
  if(messages)
    if(auto list = messagesFromJs(*messages);
       !Process::sameMessages(list, itv.scenes()->find(id)->messages))
      submit(*m, new SetSceneMessages{itv, id, std::move(list)});
  if(trigger)
  {
    const auto now = itv.scenes()->find(id);
    const bool same = State::identical(*trigger, now->trigger);
    // Given without triggerActive, it is on
    if(!same || (!active && trigger->hasChildren() && !now->triggerActive))
      submit(*m, new SetSceneTrigger{itv, id, *std::move(trigger)});
  }
  if(active && itv.scenes()->find(id)->triggerActive != *active)
    submit(*m, new SetSceneTriggerActive{itv, id, *active});
  if(const auto now = itv.scenes()->find(id);
     rate != now->quantization || late != now->lateTolerance)
    submit(*m, new SetSceneLaunch{itv, id, rate, late});
  return true;
}

void EditJsContext::setScene(QObject* obj, QJSValue scene, QJSValue settings)
{
  if(!readArguments("setScene", {&obj}, {&scene}, {&settings}))
    return;
  const auto itv = sceneOwner(obj, "setScene");
  if(const auto s = itv ? sceneArgument(*itv, scene, "setScene") : nullptr)
    editScene(*itv, s->id, settings, "setScene");
}

QVariantMap EditJsContext::settings(QObject* obj)
{
  obj = unwrap(obj);
  QVariantMap res;
  if(readClipSettings(obj, res) || readRackSettings(obj, res))
    return res;
  const auto itv = require<Scenario::IntervalModel>(
      obj, "settings", "a clip, a track, a clip launcher, a note rack or an interval");
  if(!itv)
    return res;
  if(const auto scenes = itv->scenes())
  {
    res["sceneQuantization"]
        = scenes->quantization ? QVariant{*scenes->quantization} : QVariant{};
    res["sceneLateTolerance"] = int(scenes->lateTolerance.count());
  }
  return res;
}

void EditJsContext::set(QObject* obj, QJSValue settings)
{
  if(!readArguments("set", {&obj}, {}, {&settings}))
    return;
  obj = unwrap(obj);
  if(changeClipSettings(obj, settings) || changeRackSettings(obj, settings))
    return;
  const auto itv = require<Scenario::IntervalModel>(
      obj, "set", "a clip, a track, a clip launcher, a note rack or an interval");
  const auto doc = ctx();
  if(!itv || !doc
     || !checkOptions(settings, "set", {"sceneQuantization", "sceneLateTolerance"}))
    return;
  const auto scenes = itv->scenes();
  if(!scenes)
    return raise(
        QStringLiteral("Editor.set: %1 has no scenes").arg(describeObject(itv)));
  auto rate = scenes->quantization;
  std::optional late{scenes->lateTolerance};
  if(!launchOptions(
         settings, "sceneQuantization", "sceneLateTolerance", "set", rate, late))
    return;
  if(!late)
    return raise(QStringLiteral("Editor.set: sceneLateTolerance must be a time"));
  if(rate == scenes->quantization && *late == scenes->lateTolerance)
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Scenario::Command::SetSceneSettings{*itv, rate, *late});
}

void EditJsContext::followScene(QObject* obj, QJSValue values, QJSValue otherwise)
{
  if(!readArguments("followScene", {&obj}, {}, {&values, &otherwise}))
    return;
  obj = unwrap(obj);
  auto inlet = require<Process::Inlet>(obj, "followScene", "an inlet");
  auto doc = ctx();
  if(!inlet || !doc)
    return;
  if(!Process::canFollowScenes(*inlet))
  {
    raise(QStringLiteral("Editor.followScene: %1 cannot follow scenes")
              .arg(describeObject(inlet)));
    return;
  }
  const auto owner = Scenario::closestParentWithScenes(*inlet);
  if(!owner)
  {
    raise(QStringLiteral("Editor.followScene: no scenes around %1")
              .arg(describeObject(inlet)));
    return;
  }

  const auto path = score::IDocument::unsafe_path(*owner.interval);
  Process::SceneFollow follow;
  const auto set = [&](const Process::Scene& s, const QJSValue& v) {
    if(v.isUndefined() || v.isNull())
      return;
    if(auto value = fromJs(v, *inlet); Process::canFollowScenes(value))
      follow.values.insert({s.id, std::move(value)});
  };
  if(values.isArray())
  {
    follow.setScenes(path, *owner.settings);
    for(std::size_t i = 0; i < owner.settings->scenes.size(); i++)
      set(owner.settings->scenes[i], values.property(quint32(i)));
  }
  else if(values.isObject())
  {
    follow.setScenes(path, *owner.settings);
    QJSValueIterator it{values};
    while(it.hasNext())
    {
      it.next();
      const auto s = owner.settings->find(it.name());
      if(!s)
      {
        raise(QStringLiteral("Editor.followScene: no scene \"%1\" in %2")
                  .arg(it.name(), describeObject(owner.interval)));
        return;
      }
      set(*s, it.value());
    }
  }
  else
  {
    follow = Process::makeFollow(*inlet, path, *owner.settings);
  }
  if(!otherwise.isUndefined() && !otherwise.isNull())
    follow.otherwise = fromJs(otherwise, *inlet);

  auto [m, _] = macro(*doc);
  submit(*m, new Process::SetSceneFollow{*inlet, std::move(follow)});
}

void EditJsContext::unfollowScene(QObject* obj)
{
  obj = unwrap(obj);
  auto inlet = require<Process::Inlet>(obj, "unfollowScene", "an inlet");
  auto doc = ctx();
  if(!inlet || !doc || !inlet->savedSceneFollow())
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new Process::SetSceneFollow{*inlet, std::nullopt});
}

QVariant EditJsContext::sceneValues(QObject* obj)
{
  obj = unwrap(obj);
  auto inlet = require<Process::Inlet>(obj, "sceneValues", "an inlet");
  const auto f = inlet ? inlet->savedSceneFollow() : nullptr;
  const auto owner
      = f ? Scenario::closestParentWithScenes(*inlet) : Scenario::SceneSource{};
  if(!owner)
    return {};
  const auto path = score::IDocument::unsafe_path(*owner.interval);
  const auto table = Process::resolveFollow(*inlet, *f, path, *owner.settings);
  QVariantMap res;
  for(const auto& [id, v] : table.values)
    if(owner.settings->find(id))
      res[owner.settings->nameOf(id)] = v.apply(ossia::qt::ossia_to_qvariant{});
  return res;
}
}
