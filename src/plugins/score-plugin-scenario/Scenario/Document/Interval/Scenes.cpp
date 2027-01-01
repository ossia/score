#include "Scenes.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/ScenePatterns.hpp>
#include <Process/Style/NumberedLabel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QMenu>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/MusicalGrid.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <LocalTree/ScriptableScenarioComponent.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QPointer>
#include <QFontMetricsF>
#include <QPainter>

namespace Scenario
{
SceneSource closestParentWithScenes(const QObject& object) noexcept
{
  for(auto itv = closestParentInterval(&object); itv;
      itv = closestParentInterval(itv->parent()))
    if(itv->endsSceneSearch())
    {
      const auto s = itv->scenes();
      return s ? SceneSource{itv, s} : SceneSource{};
    }
  return {};
}

SceneSource closestParentWithScenes(const IntervalModel& interval) noexcept
{
  return closestParentWithScenes(static_cast<const QObject&>(interval));
}

const IntervalModel& sceneLevel(const IntervalModel& interval) noexcept
{
  for(const auto* itv = &interval; itv; itv = closestParentInterval(itv->parent()))
    if(itv->endsSceneSearch())
      return *itv;
  return interval;
}

bool isInScenesOf(const QObject& object, const IntervalModel& interval) noexcept
{
  for(const auto* itv = closestParentInterval(&object); itv;
      itv = closestParentInterval(itv->parent()))
    if(itv == &interval || itv->endsSceneSearch())
      return itv == &interval;
  return false;
}

const IntervalModel*
launchedInterval(const State::Address& a, const score::DocumentContext& ctx)
{
  return qobject_cast<const IntervalModel*>(Process::launchedHolder(a, ctx));
}

void scaleSceneMarkers(
    IntervalModel& interval, std::vector<Process::SceneMarker> before, double factor)
{
  if(before.empty())
    return;
  Process::SceneSettings scaled;
  scaled.markers = std::move(before);
  scaled.scaleMarkers(factor);
  interval.setSceneMarkers(scaled.markers);
}

void scaleSceneMarkers(IntervalModel& interval, double factor)
{
  if(const auto s = interval.sceneSettings())
    scaleSceneMarkers(interval, s->markers, factor);
}

State::MessageList
launchMessages(const IntervalModel& interval, const Id<Process::Scene>& id)
{
  const auto s = interval.scenes();
  const auto scene = s ? s->find(id) : nullptr;
  auto address = LocalTree::scriptableAddress(interval);
  if(!scene || !address.isSet())
    return {};
  address.path << QStringLiteral("scene") << QStringLiteral("launch");
  return {{State::AddressAccessor{std::move(address)}, scene->name.toStdString()}};
}

double sceneQuantization(const IntervalModel& interval)
{
  const auto s = interval.scenes();
  return s && s->quantization ? *s->quantization : launchQuantization(interval);
}

double sceneQuantization(const IntervalModel& interval, const Process::Scene& scene)
{
  return scene.quantization ? *scene.quantization : sceneQuantization(interval);
}

double sceneLateTolerance(const IntervalModel& interval, const Process::Scene& scene)
{
  const auto s = interval.scenes();
  const std::chrono::duration<double> late
      = scene.lateTolerance.value_or(s ? s->lateTolerance : std::chrono::milliseconds{});
  return late.count();
}

static const Process::Scene* sceneIn(
    const Process::SceneSettings& s, const std::optional<Id<Process::Scene>>& id)
{
  return id ? s.find(*id) : nullptr;
}

QString sceneStatusText(const IntervalModel& interval)
{
  const auto s = interval.scenes();
  if(!s || s->scenes.empty())
    return {};
  const auto& status = interval.sceneStatus();
  const auto current = status.running ? sceneIn(*s, status.current) : nullptr;
  const auto pending = sceneIn(*s, status.pending);
  if(!current && !pending)
  {
    const auto n = s->scenes.size();
    return n == 1 ? QObject::tr("1 scene") : QObject::tr("%1 scenes").arg(n);
  }
  QString res = current ? Process::sceneText(*s, current->id) : QString{};
  if(pending)
    res += (current ? QStringLiteral(" > ") : QStringLiteral("> "))
           + Process::sceneText(*s, pending->id);
  return res;
}

QString sceneMarkerText(const IntervalModel& interval, const TimeVal& from)
{
  const auto s = interval.scenes();
  const auto marker = s ? s->nextMarker(from) : nullptr;
  return marker ? QObject::tr("%1 at %2")
                      .arg(Process::sceneText(*s, marker->scene),
                           positionText(interval, marker->date))
                : QString{};
}

TimeVal playDate(const IntervalModel& interval)
{
  const auto& d = interval.duration;
  return (d.isMaxInfinite() ? d.defaultDuration() : d.maxDuration())
         * d.playPercentage();
}

static QString nextMarkerText(const IntervalModel& interval)
{
  if(interval.sceneMarkers().empty())
    return {};
  const auto from = playDate(interval);
  const auto next = interval.scenes()->nextMarker(from);
  if(!next || !interval.reaches(next->date))
    return {};
  const auto text = sceneMarkerText(interval, from);
  return text.isEmpty() ? text : QObject::tr("Next marker: %1").arg(text);
}

QString sceneStatusHelp(const IntervalModel& interval)
{
  const auto s = interval.scenes();
  if(!s || s->scenes.empty())
    return {};
  const auto& status = interval.sceneStatus();
  const auto next = sceneIn(*s, status.pending);
  const auto marker = nextMarkerText(interval);
  if(!status.running && !next)
    return QObject::tr("The interval does not play")
           + (marker.isEmpty() ? marker : QLatin1Char('\n') + marker);

  const auto line = [](const QString& what, const QString& name, Process::SceneAsker a) {
    const auto how = Process::describe(a);
    return how.isEmpty() ? QStringLiteral("%1: %2").arg(what, name)
                         : QObject::tr("%1: %2, launched %3").arg(what, name, how);
  };
  QStringList res;
  if(auto c = sceneIn(*s, status.current))
    res << line(QObject::tr("Playing"), Process::sceneText(*s, c->id), status.asker);
  if(next)
    res << line(
        QObject::tr("Next"), Process::sceneText(*s, next->id), status.pendingAsker);
  if(!marker.isEmpty())
    res << marker;
  return res.empty() ? QObject::tr("No scene launched yet") : res.join('\n');
}

void launchScene(const IntervalModel& interval, int index)
{
  const auto s = interval.scenes();
  if(!s || !ossia::valid_index(index, s->scenes) || !interval.sceneStatus().running)
    return;
  Process::SceneRequest r;
  r.scene = index;
  r.asker = Process::SceneAsker::Interface;
  const_cast<IntervalModel&>(interval).sceneRequested(r);
  if(const auto plug
     = score::GUIAppContext().findGuiApplicationPlugin<ScenarioApplicationPlugin>())
    plug->execution().resumeDocument();
}

Coming coming(const IntervalModel& interval)
{
  if(interval.executing())
    return Coming::Playing;
  const auto around = interval.parent() ? closestParentInterval(interval.parent()) : nullptr;
  if(!around)
    return Coming::Later;
  const bool gone = [&] {
    const auto c = coming(*around);
    return c == Coming::Over || c == Coming::Never;
  }();

  if(const auto scenario = qobject_cast<const ProcessModel*>(interval.parent()))
  {
    if(!scenario->executing())
      return gone ? Coming::Never : Coming::Later;
    const auto status = startEvent(interval, *scenario).status();
    return status == ExecutionStatus::Happened || status == ExecutionStatus::Disposed
               ? Coming::Over
               : Coming::Later;
  }

  // The content of a clip: without a date it is launched, which starts what is around
  const auto in = dynamic_cast<const ScenarioInterface*>(interval.parent());
  const auto end = in ? in->dateAround(interval.duration.defaultDuration()) : std::nullopt;
  if(!end)
    return coming(*around) == Coming::Never ? Coming::Never : Coming::Later;
  return gone || (around->executing() && playDate(*around) > *end) ? Coming::Never
                                                                   : Coming::Later;
}

void launchOrStartScene(const IntervalModel& interval, int index)
{
  const auto s = interval.scenes();
  if(!s || !ossia::valid_index(index, s->scenes))
    return;
  if(interval.sceneStatus().running)
    return launchScene(interval, index);
  auto& itv = const_cast<IntervalModel&>(interval);
  // Its execution takes it when it starts
  itv.setSceneStatus(
      {.pending = s->scenes[index].id,
       .pendingAsker = Process::SceneAsker::Interface});
  if(const auto plug
     = score::GUIAppContext().findGuiApplicationPlugin<ScenarioApplicationPlugin>())
    plug->execution().jumpInInterval(
        &itv, TimeVal::zero(), sceneQuantization(interval, s->scenes[index]),
        sceneLateTolerance(interval, s->scenes[index]));
}

void playAround(const QObject& object)
{
  const auto interval = closestParentInterval(&object);
  const auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<ScenarioApplicationPlugin>();
  if(!interval || !plug)
    return;
  if(interval->executing())
    plug->execution().resumeDocument();
  else
    plug->execution().playIntervalAtDate(interval, TimeVal::zero());
}

void playFromMarker(
    const IntervalModel& interval, const Process::SceneMarker& marker,
    std::optional<double> asked, Process::SceneAsker asker)
{
  const auto s = interval.scenes();
  const auto scene = s ? s->find(marker.scene) : nullptr;
  const auto plug
      = score::GUIAppContext().findGuiApplicationPlugin<ScenarioApplicationPlugin>();
  if(!scene || !plug || !interval.reaches(marker.date))
    return;
  auto& exec = plug->execution();
  const double rate = asked.value_or(sceneQuantization(interval, *scene));
  auto& itv = const_cast<IntervalModel&>(interval);
  if(interval.executing())
  {
    if(rate > 0.)
      itv.setWaitingMarker(marker.date);
    itv.sceneRequested(
        {.scene = s->indexOf(scene->id),
         .quantization = rate,
         .kind = Process::SceneRequest::Move,
         .asker = asker});
  }
  else if(!interval.followsMarkers())
  {
    // What is pressed plays, even if the markers are off
    if(interval.sceneStatus().running)
      itv.sceneRequested(
          {.scene = s->indexOf(scene->id), .quantization = rate, .asker = asker});
    else
      itv.setSceneStatus({.pending = scene->id, .pendingAsker = asker});
  }
  exec.jumpInInterval(&itv, marker.date, rate, sceneLateTolerance(interval, *scene));
  exec.resumeDocument();
}

std::optional<Process::SceneMarker> markerOf(
    const IntervalModel& interval, const Id<Process::Scene>& scene, SceneMove move)
{
  const auto now = playDate(interval);
  std::optional<Process::SceneMarker> before, after;
  for(const auto& m : interval.sceneMarkers())
  {
    if(m.scene != scene || !interval.reaches(m.date))
      continue;
    if(move == SceneMove::First)
      return m;
    if(m.date <= now)
      before = m;
    else if(!after)
      after = m;
  }
  switch(move)
  {
    case SceneMove::First:
      break;
    case SceneMove::Previous:
      return before;
    case SceneMove::Next:
      return after;
    case SceneMove::Nearest:
      return !before || (after && after->date - now < now - before->date) ? after : before;
  }
  return std::nullopt;
}

void addLaunchAndMove(
    QMenu& menu, const IntervalModel& interval, const Id<Process::Scene>& scene)
{
  if(!markerOf(interval, scene, SceneMove::First))
    return;
  auto to = menu.addMenu(QObject::tr("Launch and move to"));
  to->setObjectName(QStringLiteral("LaunchAndMove"));
  for(const auto& [move, text] :
      {std::pair{SceneMove::First, QObject::tr("First")},
       std::pair{SceneMove::Previous, QObject::tr("Previous")},
       std::pair{SceneMove::Next, QObject::tr("Next")},
       std::pair{SceneMove::Nearest, QObject::tr("Nearest")}})
  {
    auto act = to->addAction(text);
    act->setEnabled(markerOf(interval, scene, move).has_value());
    // From where it plays then
    QObject::connect(act, &QAction::triggered, &interval, [&interval, scene, move = move] {
      if(const auto m = markerOf(interval, scene, move))
        playFromMarker(interval, *m);
    });
  }
}

void cancelScene(const IntervalModel& interval)
{
  const_cast<IntervalModel&>(interval).forgetWaitingScene();
  Process::SceneRequest r;
  r.kind = Process::SceneRequest::Cancel;
  r.asker = Process::SceneAsker::Interface;
  const_cast<IntervalModel&>(interval).sceneRequested(r);
}

void followMarkers(const IntervalModel& interval, bool follows)
{
  const_cast<IntervalModel&>(interval).setFollowsMarkers(follows);
}

void backToTimeline(const IntervalModel& interval)
{
  followMarkers(interval, true);
  if(interval.sceneStatus().running)
    const_cast<IntervalModel&>(interval).sceneRequested(
        {.kind = Process::SceneRequest::Back, .asker = Process::SceneAsker::Interface});
}

void onScenesChanged(
    const QObject& object, const QObject& receiver, std::function<void()> f)
{
  // The intervals around it can outlive the object
  const auto call = [alive = QPointer<const QObject>{&object}, f = std::move(f)] {
    if(alive)
      f();
  };
  for(auto p = &object; p; p = p->parent())
    if(auto itv = qobject_cast<const IntervalModel*>(p))
      QObject::connect(itv, &IntervalModel::scenesChanged, &receiver, call);
}

void onSceneStatusChanged(
    const QObject& object, const QObject& receiver, std::function<void()> f)
{
  // The intervals around it can outlive the object
  const auto call = [alive = QPointer<const QObject>{&object}, f = std::move(f)] {
    if(alive)
      f();
  };
  for(auto p = &object; p; p = p->parent())
    if(auto itv = qobject_cast<const IntervalModel*>(p))
      QObject::connect(itv, &IntervalModel::sceneStatusChanged, &receiver, call);
}

int waitingPattern(const Process::ControlInlet& inlet)
{
  const auto src = closestParentWithScenes(inlet);
  if(!src || src.interval->executing())
    return -1;
  const auto& pending = src.interval->sceneStatus().pending;
  if(!pending)
    return -1;
  const int scene = src.settings->indexOf(*pending);
  const auto patterns = patternScenes(inlet);
  const auto it = ossia::find_if(patterns, [&](const auto& scenes) {
    return ossia::any_of(scenes, [&](const auto& s) { return s.index == scene; });
  });
  return it != patterns.end() ? int(it - patterns.begin()) : -1;
}

bool followsScenes(const Process::Inlet& inlet) noexcept
{
  return inlet.sceneFollow() && !Process::isPatternSet(inlet)
         && closestParentWithScenes(inlet);
}

FollowSign followSign(const Process::Inlet& inlet) noexcept
{
  return !closestParentWithScenes(inlet)  ? FollowSign::None
         : Process::isPatternSet(inlet) ? FollowSign::Set
         : inlet.sceneFollow()          ? FollowSign::On
                                        : FollowSign::Off;
}

QString followHelp(const Process::Inlet& inlet)
{
  switch(followSign(inlet))
  {
    case FollowSign::None:
      break;
    case FollowSign::On:
      return QObject::tr("Follows the scenes\nClick to choose by hand.");
    case FollowSign::Off:
      return QObject::tr("Does not follow the scenes\nClick to follow them.");
    case FollowSign::Set:
      return inlet.cables().empty()
                 ? QObject::tr("The address %1 chooses, and not the scenes")
                       .arg(inlet.address().toString())
                 : QObject::tr("A cable chooses, and not the scenes");
  }
  return {};
}

std::optional<Process::SceneFollow> followEditedPatterns(
    const Process::ControlInlet& inlet, const std::vector<Process::PatternRef>& after)
{
  const auto follow = inlet.savedSceneFollow();
  if(!follow)
    return {};
  const auto src = closestParentWithScenes(inlet);
  if(!src && follow->automatic)
    return {};
  return Process::followPatterns(
      *follow, inlet.patterns(), after,
      src ? score::IDocument::unsafe_path(*src.interval) : follow->owner,
      src ? *src.settings : Process::SceneSettings{});
}

std::vector<std::vector<PatternScene>> patternScenes(const Process::ControlInlet& inlet)
{
  const auto follow = inlet.sceneFollow();
  const auto src = closestParentWithScenes(inlet);
  if(!follow || !src)
    return {};
  const auto table = Process::resolveFollow(
      inlet, *follow, score::IDocument::unsafe_path(*src.interval), *src.settings);
  std::vector<std::vector<PatternScene>> res(inlet.patterns().size());
  for(int i = 0; const auto& scene : src.settings->scenes)
  {
    const auto it = table.values.find(scene.id);
    if(const auto* v = it != table.values.end() ? &it->second
                       : table.otherwise        ? &*table.otherwise
                                                : nullptr)
      if(const int n = ossia::convert<int>(*v); ossia::valid_index(n, res))
        res[n].push_back(
            {Process::sceneText(i, scene.name), scene.color.getBrush().color(), i});
    i++;
  }
  return res;
}

QString patternTabToolTip(int index, const QString& name)
{
  return name.isEmpty()
             ? QObject::tr("Pattern %1").arg(index)
             : QObject::tr("Pattern %1").arg(Process::numberedText(index, name));
}

void toggleFollowsScenes(const Process::Inlet& inlet, const score::DocumentContext& ctx)
{
  const auto saved = inlet.savedSceneFollow();
  const auto holder = dynamic_cast<const Process::PatternHolder*>(inlet.parent());
  if(const auto src = closestParentWithScenes(inlet);
     src && holder && Process::choosesPattern(inlet))
  {
    const auto edit = saved && saved->enabled ? Process::leaveScenes : Process::followScenes;
    CommandDispatcher<>{ctx.commandStack}.submit(holder->makeEdit(
        edit(holder->patternInlet(), holder->currentPattern(),
             score::IDocument::unsafe_path(*src.interval), *src.settings)));
    return;
  }

  std::optional<Process::SceneFollow> next;
  if(!saved)
    next = Process::automaticFollow();
  else if(!saved->enabled || !saved->patterns.empty() || !saved->values.empty())
    (next = *saved)->enabled = !saved->enabled;
  CommandDispatcher<>{ctx.commandStack}.submit(
      new Process::SetSceneFollow{inlet, std::move(next)});
}
}
