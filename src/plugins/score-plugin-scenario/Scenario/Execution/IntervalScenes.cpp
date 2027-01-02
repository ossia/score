#include "IntervalScenes.hpp"

#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/StateSender.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/tools/Bind.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <QDebug>
#include <QTimer>

#include <cmath>

namespace Execution
{
static_assert(int(Process::SceneAsker::State) == int(ossia::scene_source::state));
static_assert(int(Process::SceneAsker::Launcher) == int(ossia::scene_source::launcher));
static_assert(int(Process::SceneAsker::Interface) == int(ossia::scene_source::gui));
static_assert(int(Process::SceneAsker::Remote) == int(ossia::scene_source::remote));
static_assert(int(Process::SceneAsker::Script) == int(ossia::scene_source::script));
static_assert(int(Process::SceneAsker::Trigger) == int(ossia::scene_source::trigger));
static_assert(int(Process::SceneAsker::Marker) == int(ossia::scene_source::marker));
static_assert(int(Process::SceneRequest::Cancel) == int(ossia::scene_request::cancel));
static_assert(int(Process::SceneRequest::Back) == int(ossia::scene_request::back));
static_assert(int(Process::SceneRequest::Move) == int(ossia::scene_request::move));

IntervalScenes::IntervalScenes(
    Scenario::IntervalModel& interval, const Context& ctx,
    std::shared_ptr<ossia::time_interval> exec)
    : m_interval{&interval}
    , m_ctx{ctx}
    , m_exec{std::move(exec)}
    , m_clock{std::make_shared<ossia::scene_clock>(ctx.execState)}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_clock->reserve_followers(ossia::scene_clock::reserved_followers);
  m_ctx.setup.setScenes(interval, {m_clock, interval.scenes(), &interval});
  m_ctx.executionQueue.enqueue([itv = m_exec, clock = m_clock] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    itv->set_scene_clock(clock);
  });
  update();
  followMarkers();
  con(interval, &Scenario::IntervalModel::followsMarkersChanged, this,
      [this] { followMarkers(); });

  // On any device: the triggers find their addresses once.
  m_ctx.setup.watch(m_ctx.doc.document, *this);
  // What a launch waits for is known by the clock
  for(QObject* p = &interval; p; p = p->parent())
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(p))
      connect(itv, &Scenario::IntervalModel::quantizationRateChanged, this,
          [this] { update(); });

  con(interval, &Scenario::IntervalModel::sceneProcessesChanged, this,
      [this] { update(); });
  con(interval, &Scenario::IntervalModel::sceneRequested, this,
      [this](const Process::SceneRequest& r) { request(r); });
  connect(&ctx.doc.execTimer, &QTimer::timeout, this, [this] { poll(); });
  if(auto tree = ctx.doc.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(tree, &LocalTree::ScriptableTreeBase::snapshotChanged, this, [this] {
      for(auto& [id, state] : m_states)
        state.sender->changed();
    });

  const auto asked = interval.sceneStatus();
  Process::SceneStatus status;
  status.running = true;
  interval.setSceneStatus(status);
  if(!asked.running && asked.pending
     && asked.pendingAsker == Process::SceneAsker::Interface)
    if(const auto s = interval.scenes())
      if(const int i = s->indexOf(*asked.pending); i >= 0)
        request({.scene = i, .quantization = 0., .asker = asked.pendingAsker});
}

IntervalScenes::~IntervalScenes()
{
  if(m_clock)
    m_ctx.setup.unwatch(*this);
  if(m_clock && m_interval)
  {
    m_interval->setWaitingMarker({});
    m_interval->setSceneStatus({});
    m_interval->setTriggerStates({});
  }
}

void IntervalScenes::cancelMove()
{
  m_interval->setWaitingMarker({});
  m_ctx.executionQueue.enqueue([itv = m_exec] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    itv->cancel_transport();
  });
  if(auto scenario = qobject_cast<Scenario::ProcessModel*>(m_interval->parent()))
    if(auto comp = score::findComponent<ScenarioComponentBase>(scenario->components()))
      comp->cancelInterval(*m_interval);
}

void IntervalScenes::listen(SceneTrigger& t, bool again)
{
  auto e = Engine::score_to_ossia::optional_trigger(t.expression, *m_ctx.execState);
  t.monitor.setWorking(bool(e));
  if(again)
    t.trigger->listen_again(std::move(e));
  else
    t.trigger->listen(std::move(e));
}

std::shared_ptr<ossia::launch_trigger>
IntervalScenes::trigger(const Process::Scene& scene)
{
  const auto id = scene.id.val();
  auto it = m_triggers.find(id);
  if(!scene.launchedByTrigger())
  {
    if(it != m_triggers.end())
    {
      it->second.trigger->listen({});
      m_triggers.erase(it);
    }
    return {};
  }
  if(it == m_triggers.end())
    it = m_triggers.emplace(id, SceneTrigger{std::make_shared<ossia::launch_trigger>()})
             .first;
  auto& t = it->second;
  if(!State::identical(t.expression, scene.trigger))
  {
    t.expression = scene.trigger;
    listen(t, false);
  }
  return t.trigger;
}

void IntervalScenes::targetChanged()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(auto& [id, t] : m_triggers)
    listen(t, true);
}

void IntervalScenes::pollTriggers()
{
  const auto now = std::chrono::steady_clock::now();
  bool changed = m_interval->triggerStates().size() != m_triggers.size();
  for(auto& [id, t] : m_triggers)
    changed |= t.monitor.update(*t.trigger, now);
  if(!changed)
    return;
  Process::TriggerStates states;
  states.reserve(m_triggers.size());
  for(auto& [id, t] : m_triggers)
    states.emplace(id, t.monitor.state());
  m_interval->setTriggerStates(std::move(states));
}

std::vector<State::Message>
IntervalScenes::messages(const Id<Process::Scene>& id) const
{
  std::vector<State::Message> res;
  const auto s = m_interval ? m_interval->scenes() : nullptr;
  const auto scene = s ? s->find(id) : nullptr;
  if(!scene)
    return res;
  res.reserve(scene->messages.size());
  for(const auto& m : scene->messages)
    res.push_back({LocalTree::derived(m.address, m_ctx.doc), m.value});
  Engine::score_to_ossia::processStatesFirst(res, m_ctx.doc);
  return res;
}

std::vector<std::shared_ptr<ossia::time_process>>
IntervalScenes::processesOf(const Scenario::SceneModel& scene, Transaction& commands)
{
  std::vector<std::shared_ptr<ossia::time_process>> res;
  if(scene.processes.empty())
    return res;
  const auto& factories = m_ctx.doc.app.interfaces<ProcessComponentFactoryList>();
  auto& components = m_processes[scene.id().val()];
  for(auto& process : scene.processes)
  {
    auto it = components.find(process.id());
    if(it == components.end())
    {
      const auto factory = factories.factory(process);
      if(!factory)
        continue;
      std::shared_ptr<ProcessComponent> comp;
      try
      {
        comp = factory->make(const_cast<Process::ProcessModel&>(process), m_ctx, nullptr);
      }
      catch(const std::exception& e)
      {
        qDebug() << "Error while creating a process: " << e.what();
      }
      if(!comp || !comp->OSSIAProcessPtr())
        continue;
      comp->lazy_init();
      if(comp->node)
      {
        comp->node->set_mute(process.muted());
        m_ctx.setup.register_node(process, comp->node, commands);
      }
      setupNodeStateUpdates(process, *comp, m_ctx, comp.get());
      it = components.emplace(process.id(), std::move(comp)).first;
    }
    res.push_back(it->second->OSSIAProcessPtr());
  }
  return res;
}

void IntervalScenes::removeProcesses(
    const std::function<bool(int32_t, const Id<Process::ProcessModel>&)>& gone,
    std::vector<std::shared_ptr<ProcessComponent>>& removed)
{
  for(auto scene = m_processes.begin(); scene != m_processes.end();)
  {
    auto& components = scene->second;
    for(auto it = components.begin(); it != components.end();)
    {
      if(!gone(scene->first, it->first))
      {
        ++it;
        continue;
      }
      it->second->cleanup();
      removed.push_back(std::move(it->second));
      it = components.erase(it);
    }
    scene = components.empty() ? m_processes.erase(scene) : scene + 1;
  }
}

void IntervalScenes::update()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto s = m_interval ? m_interval->scenes() : nullptr;
  if(!s)
    return;

  // One that is removed takes back what waits for it
  if(const auto& pending = m_interval->sceneStatus().pending;
     pending && !m_interval->executing() && !s->find(*pending))
    request({.kind = Process::SceneRequest::Cancel});

  // Tells what launches one of the scenes, by a name that may be another now
  m_ctx.setup.setScenes(*m_interval, {m_clock, s, m_interval});

  // With the nodes of the states: a scene launched in between would send its
  // state late, or not at all
  Transaction commands{m_ctx};
  std::vector<ossia::scene_clock::entry> entries;
  entries.reserve(s->scenes.size());
  std::vector<std::shared_ptr<ossia::time_process>> removed;
  for(const auto& scene : s->scenes)
  {
    const auto id = scene.id.val();
    auto it = m_states.find(id);
    if(!scene.messages.empty())
    {
      if(it == m_states.end())
      {
        it = m_states
                 .emplace(
                     id,
                     SceneState{
                         std::make_unique<StateSender>(
                             m_ctx, [this, id = scene.id] { return messages(id); }),
                         scene.messages})
                 .first;
        it->second.sender->registerNode(commands);
      }
      else if(!Process::sameMessages(it->second.messages, scene.messages))
      {
        it->second.messages = scene.messages;
        it->second.sender->changed();
      }
    }
    entries.push_back(
        {.id = id,
         .trigger = trigger(scene),
         .rate = Scenario::sceneQuantization(*m_interval, scene),
         .late_tolerance = Scenario::sceneLateTolerance(*m_interval, scene)});
    if(!scene.messages.empty())
      entries.back().state = it->second.sender->process();
    if(const auto model = m_interval->sceneModel(scene.id))
      entries.back().processes = processesOf(*model, commands);
  }
  std::vector<std::shared_ptr<ProcessComponent>> removedProcesses;
  removeProcesses([&](int32_t scene, const auto& id) {
    const auto model = m_interval->sceneModel(Id<Process::Scene>{scene});
    return !model || model->processes.find(id) == model->processes.end();
  }, removedProcesses);

  for(auto it = m_states.begin(); it != m_states.end();)
  {
    const auto scene = s->find(Id<Process::Scene>{it->first});
    if(scene && !scene->messages.empty())
    {
      ++it;
      continue;
    }
    removed.push_back(it->second.sender->process());
    it->second.sender->cleanup(commands);
    it = m_states.erase(it);
  }

  for(auto it = m_triggers.begin(); it != m_triggers.end();)
  {
    if(s->find(Id<Process::Scene>{it->first}))
    {
      ++it;
      continue;
    }
    it->second.trigger->listen({});
    it = m_triggers.erase(it);
  }

  std::vector<ossia::scene_marker> markers;
  markers.reserve(s->markers.size());
  for(const auto& m : s->markers)
    markers.emplace_back(m_ctx.time(m.date), m.scene.val());

  commands.push_back(
      [clock = m_clock, entries = std::move(entries), markers = std::move(markers),
       removed = std::move(removed), processes = std::move(removedProcesses),
       gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clock->swap_scenes(entries);
    clock->swap_markers(markers);
    if(!processes.empty())
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(gc(std::move(processes), std::move(entries)));
  });
  commands.run_all();
}

void IntervalScenes::followMarkers()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_interval || m_ctx.retired)
    return;
  m_ctx.executionQueue.enqueue(
      [clock = m_clock, follows = m_interval->followsMarkers()] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clock->follow_markers(follows);
  });
}

void IntervalScenes::request(const Process::SceneRequest& r)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto s = m_interval ? m_interval->scenes() : nullptr;
  if(!s || m_ctx.retired)
    return;

  if(r.kind == Process::SceneRequest::Back)
    m_interval->setFollowsMarkers(true);
  const bool moves = r.kind == Process::SceneRequest::Move;
  if(r.kind == Process::SceneRequest::Cancel)
    m_start.cancel(*m_interval);
  else if(r.kind != Process::SceneRequest::Back)
    switch(Scenario::coming(*m_interval))
    {
      case Scenario::Coming::Never:
        return;
      case Scenario::Coming::Over:
        return startWith(r);
      default:
        break;
    }
  // One thing waits at a time
  if(!moves && m_interval->waitingMarker())
    cancelMove();
  m_moveSeen = false;

  ossia::scene_request req;
  req.kind = ossia::scene_request::kind_t(r.kind);
  req.source = ossia::scene_source(r.asker);
  req.rate = r.quantization.value_or(-1.);
  if(r.kind == Process::SceneRequest::Launch || moves)
  {
    const auto scene = s->find(r.scene);
    if(!scene)
    {
      qWarning() << "No such scene in" << m_interval->metadata().getName();
      return;
    }
    req.scene = scene->id.val();
  }
  m_ctx.executionQueue.enqueue([clock = m_clock, req] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clock->request(req);
  });
  if(!m_interval->executing())
    showWaiting(r);
}

void IntervalScenes::startWith(Process::SceneRequest r)
{
  r.kind = r.kind == Process::SceneRequest::Move ? Process::SceneRequest::Launch : r.kind;
  if(r.kind == Process::SceneRequest::Launch && !m_interval->scenes()->find(r.scene))
    return;
  showWaiting(r);
  const auto& asked = m_interval->sceneStatus().pending;
  const auto scene = asked ? m_interval->scenes()->find(*asked) : nullptr;
  if(!scene)
    return;
  // The interval waits, and not its scene once it has started
  const ossia::scene_request req{
      .rate = 0., .scene = scene->id.val(), .source = ossia::scene_source(r.asker)};
  m_ctx.executionQueue.enqueue([clock = m_clock, req] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clock->request(req);
  });
  m_start.ask(
      *m_interval,
      r.quantization.value_or(Scenario::sceneQuantization(*m_interval, *scene)),
      Scenario::sceneLateTolerance(*m_interval, *scene));
}

void IntervalScenes::showWaiting(const Process::SceneRequest& r)
{
  auto status = m_interval->sceneStatus();
  status.wait.reset();
  switch(r.kind)
  {
    case Process::SceneRequest::Back:
    case Process::SceneRequest::Cancel:
      status.pending.reset();
      status.pendingAsker = {};
      break;
    case Process::SceneRequest::Move:
      return;
    case Process::SceneRequest::Launch:
      status.pending = m_interval->scenes()->find(r.scene)->id;
      status.pendingAsker = r.asker;
      break;
    case Process::SceneRequest::Next:
    case Process::SceneRequest::Previous: {
      const auto& scenes = *m_interval->scenes();
      const auto& from = status.pending ? status.pending : status.current;
      const int to = (from ? scenes.indexOf(*from) : -1)
                     + (r.kind == Process::SceneRequest::Next ? 1 : -1);
      if(!ossia::valid_index(to, scenes.scenes))
        return;
      status.pending = scenes.scenes[to].id;
      status.pendingAsker = r.asker;
      break;
    }
  }
  m_interval->setSceneStatus(status);
}

void IntervalScenes::poll()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_interval)
    return;
  pollTriggers();
  if(m_start.isLost(*m_interval) && m_interval->sceneStatus().pending)
    request({.kind = Process::SceneRequest::Cancel});
  ossia::scene_snapshot snap;
  if(!m_clock->read(snap))
    return;
  if(m_interval->waitingMarker())
  {
    // What it has told before may be from before it was asked
    if(snap.pending >= 0)
      m_moveSeen = true;
    else if(m_moveSeen || snap.seq != m_seq)
      m_interval->setWaitingMarker({});
  }
  m_seq = snap.seq;

  Process::SceneStatus status;
  status.running = true;
  if(snap.current >= 0)
    status.current = Id<Process::Scene>{snap.current};
  if(snap.pending >= 0)
  {
    status.pending = Id<Process::Scene>{snap.pending};
    if(snap.left >= 0.)
      status.wait
          = TimeVal{int64_t(std::llround(snap.left * ossia::quarter_duration<double>))};
  }
  status.asker = Process::SceneAsker(snap.source);
  status.pendingAsker = Process::SceneAsker(snap.pending_source);
  status.refused = snap.refused;
  if(status.refused > m_refused)
    qWarning() << "Scene requests refused in" << m_interval->metadata().getName() << ":"
               << status.refused - m_refused;
  m_refused = status.refused;
  m_interval->setSceneStatus(status);
}

void IntervalScenes::cleanup()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_clock)
    return;
  disconnect(&m_ctx.doc.execTimer, nullptr, this, nullptr);
  if(m_interval)
    m_start.cancel(*m_interval);
  Transaction commands{m_ctx};
  for(auto& [id, state] : m_states)
    state.sender->cleanup(commands);
  m_ctx.setup.unwatch(*this);
  for(auto& [id, t] : m_triggers)
    t.trigger->listen({});

  std::vector<std::shared_ptr<ProcessComponent>> processes;
  removeProcesses([](int32_t, const auto&) { return true; }, processes);

  // Everything the clock holds is released with the command, off the audio
  // thread.
  commands.push_back(
      [itv = m_exec, clock = m_clock, processes = std::move(processes),
       gcq_ptr = m_ctx.weakGCQueue(),
       entries = std::vector<ossia::scene_clock::entry>{},
       markers = std::vector<ossia::scene_marker>{}]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(itv->has_own_scenes() && itv->scene_clock() == clock)
      itv->set_scene_clock({});
    clock->swap_scenes(entries);
    clock->swap_markers(markers);
    if(!processes.empty())
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(gc(std::move(processes), std::move(entries)));
  });
  commands.run_all();
  m_states.clear();
  m_triggers.clear();
  if(m_interval)
  {
    m_ctx.setup.removeScenes(*m_interval);
    m_interval->setWaitingMarker({});
    m_interval->setSceneStatus({});
    m_interval->setTriggerStates({});
  }
  m_clock.reset();
  m_exec.reset();
}
}
