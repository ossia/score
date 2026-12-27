#include "ScriptableScenarioComponent.hpp"

#include <Process/ProcessHost.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>

#include <Transport/DocumentPlugin.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/tools/Bind.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/network/base/parameter.hpp>

#include <ossia-qt/invoke.hpp>

#include <QApplication>
#include <QPointer>
#include <QTimer>

namespace LocalTree
{
namespace
{
void runInGui(ScriptableTreeBase* tree, Execution::ExecutionCommand cmd)
{
  if(tree)
    tree->runInGui(std::move(cmd));
  else
    ossia::qt::run_async(qApp, [cmd = std::move(cmd)]() mutable { cmd(); });
}
}

ScriptableTimeSync::ScriptableTimeSync(
    ScriptableRoots roots, Scenario::TimeSyncModel& sync,
    const score::DocumentContext& ctx, QObject* parent)
    : score::GenericComponent<const score::DocumentContext>{
        ctx, QStringLiteral("ScriptableTimeSyncComponent"), parent}
    , m_roots{roots}
    , m_sync{sync}
{
  announceReferrer(roots, sync);
  con(sync, &Scenario::TimeSyncModel::scriptableChanged, this, [this] { refresh(); });
  con(sync.metadata(), &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) {
    // Also emitted when the namespace gave the name
    if(!m_node || m_node->get_name() == name.toStdString())
      return;
    m_given.follow(name);
    renameScriptableNode(*m_node, name, [this, name](const QString& n) {
      giveName(m_given, m_sync.metadata(), name, n);
    });
  });
  refresh();
}

ScriptableTimeSync::~ScriptableTimeSync()
{
  if(m_node)
  {
    m_trigger.reset();
    retireNode(m_roots, *m_node);
  }
}

void ScriptableTimeSync::refresh()
{
  if(m_sync.scriptable() && !m_node)
  {
    const auto own = m_sync.metadata().getName();
    m_given.follow(own);
    m_node = createScriptableNode(
        m_roots, m_roots.triggers, own,
        [this, own](const QString& n) { giveName(m_given, m_sync.metadata(), own, n); });
    if(!m_node)
      return;
    tagNode(m_roots, *m_node, m_sync);
    auto param = m_node->create_parameter(ossia::val_type::IMPULSE);
    param->set_access(ossia::access_mode::SET);
    m_trigger = std::make_unique<ParameterBinding>(*param);
    m_trigger->callback = param->add_callback(
        [s = QPointer{&m_sync}, alive = m_trigger->alive,
         exec = m_execution, tree = m_roots.tree](const ossia::value&) {
      if(exec->trigger())
        return;
      runInGui(tree, [s, alive] {
        if(*alive && s)
          s->triggeredByGui();
      });
    });
  }
  else if(!m_sync.scriptable() && m_node)
  {
    m_trigger.reset();
    retireNode(m_roots, *m_node);
    m_node = nullptr;
    m_given();
  }
}

ScriptableEvent::ScriptableEvent(
    ScriptableRoots roots, Scenario::EventModel& event,
    const score::DocumentContext& ctx, QObject* parent)
    : score::GenericComponent<const score::DocumentContext>{
        ctx, QStringLiteral("ScriptableEventComponent"), parent}
    , m_roots{roots}
    , m_event{event}
{
  announceReferrer(roots, event);
  con(event, &Scenario::EventModel::scriptableChanged, this, [this] { refresh(); });
  // Each run starts with the condition false, whatever was written before
  if(roots.tree)
    con(*roots.tree, &ScriptableTreeBase::executionStarted, this, [this] {
      if(m_node)
        if(auto param = m_node->get_parameter())
          param->push_value(false);
    });
  con(event.metadata(), &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) {
    // Also emitted when the namespace gave the name
    if(!m_node || m_node->get_name() == name.toStdString())
      return;
    m_given.follow(name);
    renameScriptableNode(*m_node, name, [this, name](const QString& n) {
      giveName(m_given, m_event.metadata(), name, n);
    });
  });
  refresh();
}

ScriptableEvent::~ScriptableEvent()
{
  if(m_node)
    retireNode(m_roots, *m_node);
}

void ScriptableEvent::refresh()
{
  if(m_event.scriptable() && !m_node)
  {
    const auto own = m_event.metadata().getName();
    m_given.follow(own);
    m_node = createScriptableNode(
        m_roots, m_roots.conditions, own,
        [this, own](const QString& n) { giveName(m_given, m_event.metadata(), own, n); });
    if(!m_node)
      return;
    tagNode(m_roots, *m_node, m_event);
    auto param = m_node->create_parameter(ossia::val_type::BOOL);
    param->set_access(ossia::access_mode::BI);
    param->set_value(false);
  }
  else if(!m_event.scriptable() && m_node)
  {
    retireNode(m_roots, *m_node);
    m_node = nullptr;
    m_given();
  }
}

ScriptableInterval::ScriptableInterval(
    ScriptableRoots roots, Scenario::IntervalModel& interval,
    const score::DocumentContext& ctx, QObject* parent)
    : Scenario::GenericIntervalComponent<const score::DocumentContext>{
        interval, ctx, QStringLiteral("ScriptableIntervalComponent"), parent}
    , m_roots{roots}
{
  announceReferrer(m_roots, interval);
  for(auto& proc : interval.processes)
    add(proc);
  interval.processes.mutable_added.connect<&ScriptableInterval::add>(this);
  interval.processes.removing.connect<&ScriptableInterval::remove>(this);

  if(!roots.intervals)
    return;
  con(interval, &Scenario::IntervalModel::scriptableChanged, this, [this] { refresh(); });
  con(interval, &Scenario::IntervalModel::scenesChanged, this, [this] {
    refresh();
    publishSceneStatus();
  });
  con(interval, &Scenario::IntervalModel::sceneStatusChanged, this,
      [this] { publishSceneStatus(); });
  con(interval, &Scenario::IntervalModel::followsMarkersChanged, this,
      [this] { publishSceneStatus(); });
  con(interval.metadata(), &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) {
    if(!m_node || m_node->get_name() == name.toStdString())
      return;
    m_given.follow(name);
    renameScriptableNode(*m_node, name, [this, name](const QString& n) {
      giveName(m_given, this->interval().metadata(), name, n);
    });
  });
  con(interval, &Scenario::IntervalModel::executionEvent, this, [this] { publishState(); });
  con(interval, &Scenario::IntervalModel::executingChanged, this, [this] { publishState(); });
  con(interval, &Scenario::IntervalModel::runCountChanged, this, [this] { publishState(); });
  con(interval.duration, &Scenario::IntervalDurations::playPercentageChanged, this,
      [this] { publishState(); });
  refresh();
}

namespace
{
//! A play waiting for its scenario to execute.
struct WaitingPlay
{
  QMetaObject::Connection scenarioStarted, documentStopped, launchDropped;
};
//! At most one per interval.
ossia::hash_map<const Scenario::IntervalModel*, std::shared_ptr<WaitingPlay>>&
waitingPlays()
{
  static ossia::hash_map<const Scenario::IntervalModel*, std::shared_ptr<WaitingPlay>> w;
  return w;
}
//! Forgets the play waiting for @p itv. False if it was not @p play.
bool forgetPlay(const Scenario::IntervalModel* itv, const std::shared_ptr<WaitingPlay>& play)
{
  auto& w = waitingPlays();
  auto it = w.find(itv);
  if(it == w.end() || it->second != play)
    return false;
  for(auto& c :
      {it->second->scenarioStarted, it->second->documentStopped,
       it->second->launchDropped})
    QObject::disconnect(c);
  w.erase(it);
  return true;
}

Execution::ScenarioComponentBase* executionOf(const Scenario::IntervalModel& itv)
{
  auto sc = qobject_cast<Scenario::ProcessModel*>(itv.parent());
  return sc ? score::findComponent<Execution::ScenarioComponentBase>(sc->components())
            : nullptr;
}

//! Plays (or stops) an interval as its header buttons do. A play while the
//! document is stopped starts the document, then launches the interval once
//! its scenario, or the outermost process that holds it, executes, if it does
//! within a few seconds. A stop meanwhile, of the interval or of the document,
//! drops it. The root interval plays and stops as the document.
void launchInterval(
    Scenario::IntervalModel* itv, bool play, const std::function<bool()>& playing)
{
  if(!itv)
    return;
  auto plug = score::GUIAppContext()
                  .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
  if(!play && plug)
    plug->execution().launchDropped(itv);
  auto sc = qobject_cast<Scenario::ProcessModel*>(itv->parent());
  if(auto comp = executionOf(*itv))
  {
    if(play)
      comp->launchInterval(*itv, {});
    else
      comp->stopInterval(*itv, Execution::ScenarioComponentBase::StopOptions{});
    return;
  }
  if(!plug)
    return;
  const bool root = !sc && !Scenario::closestParentInterval(itv->parent());
  // The transport acts on the document shown.
  if(score::IDocument::try_documentFromObject(*itv)
     != score::GUIAppContext().documents.currentDocument())
  {
    qWarning() << "score:/intervals:" << itv->metadata().getName()
               << "is not in the document shown, the one that plays";
    return;
  }
  if(!play)
  {
    if(root)
      plug->execution().stopDocument();
    return;
  }
  if(root)
  {
    plug->execution().playDocument();
    return;
  }
  if(!sc)
    return;
  if(playing && playing())
  {
    // Its scenario is not part of what plays: nothing would launch it, and
    // what plays is left where it is.
    static bool logged = false;
    if(!std::exchange(logged, true))
      qWarning() << "score:/intervals: play ignored, the scenario of"
                 << itv->metadata().getName() << "is not part of what plays";
    return;
  }
  // Several plays before it executes launch it once.
  if(waitingPlays().contains(itv))
    return;
  auto waiting = std::make_shared<WaitingPlay>();
  waitingPlays().emplace(itv, waiting);
  // After the components of the scenario are all set up.
  auto launch = [itv = QPointer{itv}, w = std::weak_ptr{waiting}] {
    QTimer::singleShot(0, [itv, w] {
      auto waiting = w.lock();
      if(!itv || !waiting)
        return;
      auto comp = executionOf(*itv);
      if(!comp)
        return;
      if(forgetPlay(itv.data(), waiting))
        comp->launchInterval(*itv, {});
    });
  };
  // A launch starts the hosts above a scenario: the outermost has to play.
  const Process::ProcessModel* first = sc;
  while(auto host = Process::asHost(first->parent()))
    first = &host->hostProcess();
  waiting->scenarioStarted
      = QObject::connect(first, &Process::ProcessModel::startExecution, itv, launch);
  auto forget = [itv, w = std::weak_ptr{waiting}] {
    if(auto waiting = w.lock())
      forgetPlay(itv, waiting);
  };
  if(auto transport = score::IDocument::documentContext(*itv)
                          .findPlugin<Transport::DocumentPlugin>())
    waiting->documentStopped = QObject::connect(
        transport, &Transport::DocumentPlugin::stop, itv, forget);
  waiting->launchDropped = QObject::connect(
      &plug->execution(), &Scenario::ScenarioExecution::launchDropped, itv,
      [itv, forget](Scenario::IntervalModel* dropped) {
    if(dropped == itv)
      forget();
  });
  // The play started elsewhere, or the box is not reached soon: no launch
  // much later, in a play that did not ask for it.
  QTimer::singleShot(5000, itv, forget);
  QObject::connect(itv, &QObject::destroyed, forget);
  plug->execution().playDocument();
}
}

ossia::net::node_base&
ScriptableInterval::child(ossia::net::node_base& parent, const char* name)
{
  // A node retired while the execution holds it comes back with its
  // children: they are taken as they are.
  auto n = parent.find_child(std::string_view{name});
  if(!n)
    n = createScriptableNode(
        m_roots, parent, QString::fromLatin1(name), [](const QString&) { });
  // Each stands for the interval, so that what uses its address follows a rename
  if(&parent == m_node)
    tagNode(m_roots, *n, interval(), QString::fromLatin1(name));
  return *n;
}

void ScriptableInterval::refresh()
{
  auto& itv = interval();
  const bool transport = itv.scriptable();
  const bool scenes = itv.scenes();
  if((transport || scenes) && !m_node)
  {
    const auto own = itv.metadata().getName();
    m_given.follow(own);
    m_node = createScriptableNode(
        m_roots, *m_roots.intervals, own,
        [this, own](const QString& n) { giveName(m_given, interval().metadata(), own, n); });
    if(!m_node)
      return;
    tagNode(m_roots, *m_node, itv);
  }
  if(!m_node)
    return;

  if(transport && !m_running)
  {
    publishTransport();
  }
  else if(!transport && m_running)
  {
    m_bindings.clear();
    m_running = m_position = m_runs = nullptr;
    if(scenes)
      unpublish({"play", "stop", "running", "progress", "runs"});
  }

  if(scenes && !m_scene)
  {
    publishScenes();
  }
  else if(!scenes && m_scene)
  {
    m_sceneBindings.clear();
    m_scene = m_pendingScene = m_heldScenes = nullptr;
    if(transport)
      unpublish({"scene"});
  }

  if(!transport && !scenes)
  {
    retireNode(m_roots, *m_node);
    m_node = nullptr;
    m_given();
  }
}

void ScriptableInterval::unpublish(std::initializer_list<const char*> children)
{
  for(auto name : children)
    if(auto n = m_node->find_child(std::string_view{name}))
      retireNode(m_roots, *n);
}

static ossia::net::parameter_base*
readOnly(ossia::net::node_base& node, ossia::val_type t)
{
  auto param = node.create_parameter(t);
  param->set_access(ossia::access_mode::GET);
  return param;
}

void ScriptableInterval::publishTransport()
{
  // Shared so that a write, possibly on the audio thread, copies no function
  struct Target
  {
    QPointer<Scenario::IntervalModel> itv;
    std::shared_ptr<bool> alive;
    std::function<bool()> playing;
  };
  auto impulse = [this](const char* name, bool play) {
    auto param = child(*m_node, name).create_parameter(ossia::val_type::IMPULSE);
    param->set_access(ossia::access_mode::SET);
    auto b = std::make_unique<ParameterBinding>(*param);
    auto target = std::make_shared<const Target>(
        Target{&interval(), b->alive, m_roots.playing});
    b->callback = param->add_callback(
        [target, play, tree = m_roots.tree](const ossia::value&) {
      const bool executing = ScriptableTreeBase::onExecutionThread();
      runInGui(tree, [target, play, executing] {
        auto& [itv, alive, playing] = *target;
        if(!*alive || !itv)
          return;
        // Asked by an execution that has ended since: it starts no other
        if(executing && !(playing && playing()))
          return;
        launchInterval(itv.data(), play, playing);
      });
    });
    m_bindings.push_back(std::move(b));
  };
  impulse("play", true);
  impulse("stop", false);

  m_running = readOnly(child(*m_node, "running"), ossia::val_type::BOOL);
  // From 0 at the start to 1 at the end: Self's position is a date in ms.
  m_position = readOnly(child(*m_node, "progress"), ossia::val_type::FLOAT);
  m_runs = readOnly(child(*m_node, "runs"), ossia::val_type::INT);
  m_published = false;
  publishState();
}

void ScriptableInterval::publishScenes()
{
  auto& root = child(*m_node, "scene");
  auto request = [&](const char* name, ossia::val_type t, Process::SceneRequest::Kind kind) {
    auto& node = child(root, name);
    tagNode(m_roots, node, interval(), QStringLiteral("scene/") + QLatin1String{name});
    auto param = node.create_parameter(t);
    param->set_access(ossia::access_mode::SET);
    auto b = std::make_unique<ParameterBinding>(*param);
    b->callback = param->add_callback(
        [itv = QPointer{&interval()}, alive = b->alive, kind](const ossia::value& v) {
      ossia::qt::run_async(qApp, [itv, alive, kind, v] {
        if(!*alive || !itv)
          return;
        Process::SceneRequest r;
        r.scene = v;
        r.kind = kind;
        r.asker = Process::SceneAsker::Remote;
        if(kind == Process::SceneRequest::Back)
          itv->setFollowsMarkers(true);
        itv->sceneRequested(r);
      });
    });
    m_sceneBindings.push_back(std::move(b));
  };
  request("launch", ossia::val_type::STRING, Process::SceneRequest::Launch);
  request("next", ossia::val_type::IMPULSE, Process::SceneRequest::Next);
  request("previous", ossia::val_type::IMPULSE, Process::SceneRequest::Previous);
  request("back", ossia::val_type::IMPULSE, Process::SceneRequest::Back);
  {
    m_heldScenes = child(root, "hold").create_parameter(ossia::val_type::BOOL);
    auto b = std::make_unique<ParameterBinding>(*m_heldScenes);
    b->callback = m_heldScenes->add_callback(
        [itv = QPointer{&interval()}, alive = b->alive](const ossia::value& v) {
      ossia::qt::run_async(qApp, [itv, alive, hold = ossia::convert<bool>(v)] {
        if(*alive && itv)
          itv->setFollowsMarkers(!hold);
      });
    });
    m_sceneBindings.push_back(std::move(b));
  }

  m_scene = readOnly(child(root, "current"), ossia::val_type::STRING);
  m_pendingScene = readOnly(child(root, "pending"), ossia::val_type::STRING);
  publishSceneStatus();
}

void ScriptableInterval::publishSceneStatus()
{
  if(!m_scene)
    return;
  auto& itv = interval();
  const auto& status = itv.sceneStatus();
  auto push = [&](ossia::net::parameter_base& p, const std::optional<Id<Process::Scene>>& id) {
    auto scenes = itv.scenes();
    const std::string name
        = id && scenes ? scenes->nameOf(*id).toStdString() : std::string{};
    if(p.value() != ossia::value{name})
      p.push_value(name);
  };
  push(*m_scene, status.current);
  push(*m_pendingScene, status.pending);
  if(const bool held = !itv.followsMarkers(); m_heldScenes->value() != ossia::value{held})
    m_heldScenes->push_value(held);
}

void ScriptableInterval::publishState()
{
  if(!m_node || !m_running)
    return;
  auto& itv = interval();
  // Each when it changes: the progress moves every frame, the others rarely.
  const bool running = itv.executing();
  const float position = float(std::max(0., itv.duration.playPercentage()));
  const int runs = itv.runCount();
  if(running != m_lastRunning || !m_published)
    m_running->push_value(running);
  if(position != m_lastPosition || !m_published)
    m_position->push_value(position);
  if(runs != m_lastRuns || !m_published)
    m_runs->push_value(runs);
  m_lastRunning = running;
  m_lastPosition = position;
  m_lastRuns = runs;
  m_published = true;
}

ScriptableInterval::~ScriptableInterval()
{
  if(m_node)
  {
    m_bindings.clear();
    m_sceneBindings.clear();
    retireNode(m_roots, *m_node);
  }
  for(auto& [proc, comp] : m_children)
    proc->components().remove(comp);
}

void ScriptableInterval::add(Process::ProcessModel& proc)
{
  auto comp = makeScriptableProcess(m_roots, proc, system(), this);
  proc.components().add(comp);
  m_children.emplace_back(&proc, comp);
}

bool ScriptableScenarioFactory::matches(const Process::ProcessModel& proc) const noexcept
{
  return qobject_cast<const Scenario::ProcessModel*>(&proc);
}

ScriptableProcessBase* ScriptableScenarioFactory::make(
    ScriptableRoots roots, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    QObject* parent) const
{
  return new ScriptableScenario{roots, static_cast<Scenario::ProcessModel&>(proc), ctx, parent};
}

void ScriptableInterval::remove(const Process::ProcessModel& proc)
{
  auto it = ossia::find_if(m_children, [&](auto& p) { return p.first == &proc; });
  if(it == m_children.end())
    return;
  it->first->components().remove(it->second);
  m_children.erase(it);
}

ScriptableScenarioBase::ScriptableScenarioBase(
    ScriptableRoots roots, Scenario::ProcessModel& scenario,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::GenericProcessComponent_T<ScriptableProcessBase, Scenario::ProcessModel>{
        roots, scenario, ctx, parent}
    , m_roots{roots}
{
}

template <>
ScriptableInterval* ScriptableScenarioBase::make<ScriptableInterval, Scenario::IntervalModel>(
    Scenario::IntervalModel& elt)
{
  return new ScriptableInterval{m_roots, elt, system(), this};
}

template <>
ScriptableEvent* ScriptableScenarioBase::make<ScriptableEvent, Scenario::EventModel>(
    Scenario::EventModel& elt)
{
  return new ScriptableEvent{m_roots, elt, system(), this};
}

template <>
ScriptableTimeSync*
ScriptableScenarioBase::make<ScriptableTimeSync, Scenario::TimeSyncModel>(
    Scenario::TimeSyncModel& elt)
{
  return new ScriptableTimeSync{m_roots, elt, system(), this};
}

ScriptableState::ScriptableState(
    ScriptableRoots roots, Scenario::StateModel& state, const score::DocumentContext& ctx,
    QObject* parent)
    : score::GenericComponent<const score::DocumentContext>{
        ctx, QStringLiteral("ScriptableStateComponent"), parent}
{
  announceReferrer(roots, state);
}

template <>
ScriptableState*
ScriptableScenarioBase::make<ScriptableState, Scenario::StateModel>(Scenario::StateModel& elt)
{
  return new ScriptableState{m_roots, elt, system(), this};
}

::State::Address scriptableAddress(const Scenario::TimeSyncModel& sync)
{
  if(auto c = findComponent<ScriptableTimeSync>(sync.components()))
    if(auto n = c->node())
      return addressOfNode(*n);
  return {};
}

::State::Address scriptableAddress(const Scenario::IntervalModel& itv)
{
  if(auto c = findComponent<ScriptableInterval>(itv.components()))
    if(auto n = c->node())
      return addressOfNode(*n);
  return {};
}

::State::Address scriptableAddress(const Scenario::EventModel& event)
{
  if(auto c = findComponent<ScriptableEvent>(event.components()))
    if(auto n = c->node())
      return addressOfNode(*n);
  return {};
}
}
