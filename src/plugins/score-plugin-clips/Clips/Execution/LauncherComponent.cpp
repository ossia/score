#include "LauncherComponent.hpp"

#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/ForwardedPorts.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Execution/ClipComponent.hpp>
#include <Clips/Execution/ClipInputs.hpp>
#include <Clips/Execution/EndsComponent.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/model/ComponentUtils.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>
#include <QPointer>
#include <QTimer>

#include <chrono>

namespace Clips::Launcher
{
namespace
{
ossia::launch_settings
convert(const LaunchSettings& s, double quantization, std::chrono::milliseconds late)
{
  static_assert((int)LaunchMode::Trigger == (int)ossia::launch_mode::trigger);
  static_assert((int)LaunchMode::Toggle == (int)ossia::launch_mode::toggle);
  static_assert((int)LaunchMode::Gate == (int)ossia::launch_mode::gate);
  static_assert((int)LaunchMode::Retrigger == (int)ossia::launch_mode::retrigger);
  static_assert((int)FollowKind::None == (int)ossia::follow_kind::none);
  static_assert((int)FollowKind::Stop == (int)ossia::follow_kind::stop);
  static_assert((int)FollowKind::Next == (int)ossia::follow_kind::next);
  static_assert((int)FollowKind::Clip == (int)ossia::follow_kind::clip);
  static_assert((int)Request::Press == (int)ossia::launcher_request::press);
  static_assert((int)Request::Release == (int)ossia::launcher_request::release);
  static_assert((int)Request::Start == (int)ossia::launcher_request::start);
  static_assert((int)Request::Stop == (int)ossia::launcher_request::stop);
  static_assert((int)Request::StopLane == (int)ossia::launcher_request::stop_lane);
  static_assert((int)Request::StopAll == (int)ossia::launcher_request::stop_all);
  return {
      .rate = s.quantization.value_or(quantization),
      .late_tolerance
      = std::chrono::duration<double>(s.lateTolerance.value_or(late)).count(),
      .follow_chance = s.follow.chance,
      .follow_loops = s.follow.loops,
      .mode = static_cast<ossia::launch_mode>(s.mode),
      .follow = static_cast<ossia::follow_kind>(s.follow.kind),
      .at_clip_end = s.atClipEnd,
      .legato = s.legato};
}
}

namespace
{
struct Target final : ossia::direct_target
{
  Target(const std::shared_ptr<ossia::launcher>& l, const ossia::launcher_request& r)
      : weak{l}
      , request{r}
  {
  }

  void write(const ossia::value& v, int32_t sample) noexcept override
  {
    const auto launcher = weak.lock();
    if(!launcher)
      return;
    auto r = request;
    r.sample = sample;
    if(r.kind == ossia::launcher_request::press && !v.target<ossia::impulse>()
       && !ossia::convert<bool>(v))
      r.kind = ossia::launcher_request::release;
    launcher->request(r);
  }

  //! Its clips can hold what writes to this
  std::weak_ptr<ossia::launcher> weak;
  ossia::launcher_request request;
};
}

std::shared_ptr<ossia::direct_target>
Component::directTarget(const QObject& object, const QString& member)
{
  if(m_stopped)
    return {};

  ossia::launcher_request r;
  if(auto clip = qobject_cast<const LauncherClip*>(&object))
  {
    const auto it = m_players.find(clip->id().val());
    if(it == m_players.end())
      return {};
    r.clip = it->second.engineId;
    if(member == QStringLiteral("launch"))
      r.kind = ossia::launcher_request::press;
    else if(member == QStringLiteral("stop"))
      r.kind = ossia::launcher_request::stop;
    else
      return {};
  }
  else if(&object != &process())
  {
    return {};
  }
  else if(member == QStringLiteral("stop"))
  {
    r.kind = ossia::launcher_request::stop_all;
  }
  else if(
      member.startsWith(QStringLiteral("lane/"))
      && member.endsWith(QStringLiteral("/stop")))
  {
    r.kind = ossia::launcher_request::stop_lane;
    r.lane = member.section('/', 1, 1).toInt();
  }
  else
  {
    return {};
  }
  return std::make_shared<Target>(engine(), r);
}

struct Component::Record
{
  std::shared_ptr<ossia::performance_log> log
      = std::make_shared<ossia::performance_log>();
  Performance performance;
  //! Of performance.clips
  std::vector<int32_t> ids;
  //! What plays, by lane: index in performance.played
  ossia::hash_map<int32_t, int> open;
  int64_t last{};

  //! Those which are removed later stay, where they were.
  void setLanes(const std::vector<Lane>& lanes)
  {
    auto old = std::exchange(performance.lanes, lanes);
    for(std::size_t i = 0; i < old.size(); i++)
      if(!ossia::any_of(lanes, [&](const Lane& l) { return l.id == old[i].id; }))
      {
        auto& to = performance.lanes;
        to.insert(to.begin() + std::min(i, to.size()), std::move(old[i]));
      }
  }
};

Component::Component(
    Launcher::Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "Executor::Launcher", parent}
{
  auto p = std::make_shared<ossia::launcher>(ctx.execState);
  p->set_seed(uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
  this->node = p->node;
  ctx.setup.input_nodes[node.get()] = p->inputs();
  m_ossia_process = std::move(p);
}

Component::~Component() = default;

std::shared_ptr<ossia::launcher> Component::engine() const
{
  return std::static_pointer_cast<ossia::launcher>(m_ossia_process);
}

void Component::lazy_init()
{
  auto& launcher = process();
  launcher.matchScenes();
  static_cast<ossia::nodes::forward_node&>(*node).audio_in.sources.reserve(
      launcher.lanes().size() + 128);
  m_players.reserve(launcher.clips.size());
  m_buses.reserve(launcher.lanes().size());
  const auto outlets = [this] {
    if(m_stopped)
      return;
    const auto& ports = process().lanePorts();
    for(const Process::Outlet* o : ports.outlets())
      if(!isInClips(*o))
        bus(*ports.laneOf(*o));
  };
  outlets();
  con(launcher, &Process::ProcessModel::outletsChanged, this, outlets);
  m_shared = std::make_unique<SharedPortsComponent>(
      launcher, launcher.lanePorts(),
      std::shared_ptr<ossia::node_ptr>{engine(), &engine()->clip_inputs},
      std::shared_ptr<ossia::node_ptr>{engine(), &engine()->clip_outputs}, system());

  launcher.clips.removing.connect<&Component::on_clipRemoving>(this);
  launcher.leaving.connect<&Component::on_clipLeaving>(this);
  launcher.returning.connect<&Component::on_clipReturning>(this);
  launcher.replaying.connect<&Component::on_replaying>(this);
  con(launcher, &Launcher::Model::clipsChanged, this, [this] { publish(); });
  con(launcher, &Launcher::Model::followsScenesChanged, this, [this] { publish(); });
  con(launcher, &Launcher::Model::requested, this, &Component::on_request);
  con(launcher, &Launcher::Model::recordingChanged, this, &Component::record);
  con(system().doc.execTimer, &QTimer::timeout, this, [this] { on_timer(); });

  // Any of them can be the one with the scenes, now or later.
  for(auto p = launcher.parent(); p; p = p->parent())
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(p))
    {
      connect(
          itv, &Scenario::IntervalModel::scenesChanged, this,
          [this] { publishLater(); });
      connect(
          itv, &Scenario::IntervalModel::quantizationRateChanged, this,
          [this] { publishLater(); });
    }

  auto exec = system().doc.findPlugin<Execution::DocumentPlugin>();
  if(exec)
    connect(
        exec, &Execution::DocumentPlugin::deviceExpressionsChanged, this, [this] {
      for(auto& [id, p] : m_players)
        if(p.trigger)
          listen(p, true);
    });

  con(launcher, &Process::ProcessModel::startExecution, this,
      [this] { takePending(); });
  launcher.setExecuting(true);
  publish();
  system().setup.setDirectTargets(process(), *this);
  if(launcher.recording())
    record(true);
  // Once everything around exists, before the first tick
  if(exec)
    connect(
        exec, &Execution::DocumentPlugin::started, this, &Component::takePending);
  // Executed while the score already plays
  QMetaObject::invokeMethod(this, [this] { takePending(); }, Qt::QueuedConnection);
}

Component::Player& Component::player(const LauncherClip& clip)
{
  auto [it, added] = m_players.try_emplace(clip.id().val());
  if(added)
  {
    it->second.engineId = ++m_lastEngineId;
    // The identifiers of what was undone are given again
    if(!m_replaying)
      m_places.erase(clip.id().val());
    it->second.component
        = std::make_unique<ClipComponent>(clip.clip(), system(), nullptr);
    it->second.ends = std::make_unique<EndsComponent>(
        clip.clip(), system(), [this] { publish(); });
    system().setup.targetChanged(clip);
  }
  return it->second;
}

void Component::listen(Player& p, bool again)
{
  const auto make = [&](const State::Expression& e) {
    return Engine::score_to_ossia::optional_trigger(e, *system().execState);
  };
  auto press = make(p.press), release = make(p.release);
  p.monitor.setWorking(press && (release || !p.release.hasChildren()));
  if(again)
    p.trigger->listen_again(std::move(press), std::move(release));
  else
    p.trigger->listen(std::move(press), std::move(release));
}

void Component::updateTrigger(Player& p, const LauncherClip& clip)
{
  const auto& [press, release] = std::tie(
      clip.launch().trigger.expression, clip.launch().release.expression);
  if(State::identical(p.press, press) && State::identical(p.release, release))
    return;
  p.press = press;
  p.release = release;
  if(!press.hasChildren())
  {
    if(!p.trigger)
      return;
    p.trigger->listen({});
    p.trigger.reset();
    p.monitor = {};
    return;
  }
  if(!p.trigger)
    p.trigger = std::make_shared<ossia::launch_trigger>();
  listen(p, false);
}

void Component::removeNodes(Player& p)
{
  if(p.trigger)
    p.trigger->listen({});
  if(!p.component)
    return;
  in_exec([launcher = engine(), clip = p.component->ossiaClip(),
           gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto held = launcher->release(*clip);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(held), std::move(clip)));
  });
  p.component->cleanup();
  p.component.reset();
}

Component::Bus& Component::bus(const Id<Lane>& lane)
{
  auto [it, added] = m_buses.try_emplace(lane.val());
  auto& b = it->second;
  if(!added)
    return b;

  const auto& launcher = process();
  const auto& ports = launcher.lanePorts();
  b.node = std::make_shared<ossia::nodes::forward_node>();
  b.node->reserve_requests(ossia::graph_node::split_requests);
  b.node->audio_in.sources.reserve(2 * launcher.clips.size() + 128);
  const auto& lanes = launcher.lanes();
  b.order = int32_t(
      ossia::find_if(lanes, [&](const Lane& l) { return l.id == lane; }) - lanes.begin());

  system().setup.register_node({}, {}, b.node);
  const auto audio = ports.find(lane, Process::PortType::Audio);
  connectBus(
      b, !audio || Process::isSentToParent(*audio),
      audio && Process::isInMixedGraph(*audio));
  b.ports = std::make_unique<Execution::ForwardedPorts>(
      launcher, [&ports, lane] { return ports.forwardedBy(lane); }, b.node, system(), nullptr);
  return b;
}

void Component::connectBus(const Bus& b, bool audio, bool alone)
{
  Execution::Propagated propagated;
  propagated.alone = alone;
  if(audio)
    propagated.outlets.push_back(0);
  in_exec([g = std::weak_ptr{system().execGraph}, lane = b.node, launcher = node,
           propagated = std::move(propagated), order = b.order,
           stock = Execution::ForwardStock::make(process(), system())]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(const auto graph = g.lock())
      Execution::connectPropagated(
          lane, launcher, *graph, propagated, order, stock.get());
    Execution::ForwardStock::release(std::move(stock));
  });
}

void Component::removeBus(Bus& b, const Process::Outlets& outlets)
{
  b.ports.reset();
  system().setup.unregister_node({}, outlets, b.node);
  in_exec([node = std::move(b.node), gcq_ptr = weak_gc]() mutable {
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(node)));
  });
}

void Component::saveRecorded(const LauncherClip& clip, const Player& p)
{
  for(auto& r : m_records)
  {
    readLog(*r);
    auto& ids = r->ids;
    auto& clips = r->performance.clips;
    auto save = [&](Performance::Source& s) {
      DataStream::Serializer w{&s.saved};
      w.readFrom(clip);
    };
    bool recorded = false;
    for(std::size_t i = 0; i < ids.size(); i++)
      if(ids[i] == p.engineId)
      {
        save(clips[i]);
        recorded = true;
      }
    if(!recorded)
    {
      // Launched, and not read yet
      ids.push_back(p.engineId);
      clips.push_back({clip.id(), clip.placement(), {}});
      save(clips.back());
    }
  }
}

void Component::on_clipRemoving(const LauncherClip& clip)
{
  for(auto& o : m_outgoing)
    if(o.model == clip.id())
      o.model.reset();
  auto it = m_players.find(clip.id().val());
  if(it == m_players.end())
    return;

  auto& p = it->second;
  saveRecorded(clip, p);
  if(process().recall() == Model::Recall::Ongoing)
  {
    m_replaced.push_back(
        {std::exchange(static_cast<Trigger&>(p), {}), p.engineId, p.lane, p.scene});
    removeNodes(p);
  }
  else
  {
    savePlace(clip, p);
    detach(p);
    publishLater();
  }
  m_players.erase(it);
  system().setup.targetChanged(clip);
}

void Component::on_clipLeaving(const LauncherClip& clip)
{
  const auto it = m_players.find(clip.id().val());
  if(m_stopped || it == m_players.end())
    return;
  saveRecorded(clip, it->second);
  savePlace(clip, it->second);
  auto& o = detach(it->second);
  o.model = clip.id();
  o.back = true;
  m_players.erase(it);
  system().setup.targetChanged(clip);
}

void Component::on_clipReturning(const LauncherClip& clip)
{
  const auto it = m_players.find(clip.id().val());
  if(m_stopped || it == m_players.end())
    return;
  auto& p = it->second;
  const auto& status = m_lanes[p.lane].last;
  p.returns = !p.carried
              && (status.playing == p.engineId || status.over == p.engineId
                  || ossia::any_of(
                      m_outgoing, [&](const auto& o) { return o.by == p.engineId; }));
}

void Component::on_replaying(bool b)
{
  m_replaying = b;
}

void Component::savePlace(const LauncherClip& clip, const Player& p)
{
  const auto it = m_lanes.find(p.lane);
  if(it == m_lanes.end())
    return;
  if(const auto& s = it->second.last; s.playing == p.engineId || s.over == p.engineId)
    m_places.insert_or_assign(clip.id().val(), ossia::clip_place{s.since, s.launch});
}

void Component::giveBack()
{
  const auto& clips = process().clips;
  for(const auto& clip : clips)
  {
    const auto it = m_players.find(clip.id().val());
    if(it == m_players.end() || !std::exchange(it->second.returns, false))
      continue;
    auto& p = it->second;
    const auto inItsCell = [&](const LauncherClip& c) {
      return c.lane().val() == p.lane && c.scene().val() == p.scene;
    };
    if(!ossia::any_of(clips, inItsCell) || inItsCell(clip))
      continue;
    saveRecorded(clip, p);
    savePlace(clip, p);
    detach(p).back = true;
    m_players.erase(it);
    system().setup.targetChanged(clip);
  }
}

bool Component::leaves(const LauncherClip& clip) const
{
  return ossia::any_of(m_outgoing, [&](const auto& o) { return o.model == clip.id(); });
}

Component::Outgoing& Component::detach(Player& p)
{
  auto& o = m_outgoing.emplace_back();
  o.player = p.component->ossiaClip();
  o.ends = p.ends->get();
  o.settings = p.settings;
  o.engineId = p.engineId;
  o.lane = p.lane;
  o.scene = p.scene;
  o.replayed = m_replaying;
  if(p.trigger)
    p.trigger->listen({});

  const Execution::ExecutionCommandQueue::Keep keep{
      system().executionQueue, o.commands};
  removeNodes(p);
  p.ends.reset();
  return o;
}

void Component::end(Outgoing& o)
{
  for(auto& command : o.commands)
    in_exec(std::move(command));
  o.commands.clear();
}

void Component::endOutgoing(int32_t engineId)
{
  const auto it
      = ossia::find_if(m_outgoing, [&](auto& o) { return o.engineId == engineId; });
  if(it == m_outgoing.end())
    return;
  end(*it);
  m_outgoing.erase(it);
}

std::optional<ossia::time_value>
Component::takeOverDate(const Outgoing& o, const ClipSettings& by) const
{
  const auto it = m_lanes.find(o.lane);
  if(it == m_lanes.end())
    return std::nullopt;
  const auto& status = it->second.last;
  const bool plays = status.playing == o.engineId;
  if(!plays && !(o.back && status.over == o.engineId))
    return std::nullopt;

  int64_t date = plays ? status.position : status.elapsed;
  if(o.place && o.place->launch == status.launch)
    date = std::max<int64_t>(0, status.launch + status.elapsed - o.place->since);

  const auto length = system().time(by.length);
  if(length <= ossia::time_value{} || length.infinite())
    return ossia::time_value{date};
  if(by.end != EndMode::Loop)
    return ossia::time_value{std::min(date, length.impl)};
  return ossia::time_value{by.hasLoop() ? date : date % length.impl};
}

void Component::takeOver(bool made)
{
  if(m_stopped)
    return;
  constexpr std::chrono::milliseconds longest{1000};
  const auto now = std::chrono::steady_clock::now();
  for(auto& o : m_outgoing)
  {
    if(o.told || o.model || o.by < 0)
      continue;
    const auto clip = ossia::find_if(process().clips, [&](const LauncherClip& c) {
      const auto it = m_players.find(c.id().val());
      return it != m_players.end() && it->second.engineId == o.by;
    });
    if(clip == process().clips.end())
      continue;
    if(!made && clip->content().processes.empty())
      continue;

    auto& component = *m_players.find(clip->id().val())->second.component;
    if(const auto date = takeOverDate(o, clip->clip().settings()))
    {
      if(!o.since)
      {
        o.since = now;
        component.aboutToEnter(*date);
      }
      if(!component.isLoaded(*date) && now - *o.since < longest)
        continue;
    }
    o.told = true;
    in_exec([launcher = engine(), id = o.engineId] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      launcher->take_over(id);
    });
  }
}

void Component::watchOutgoing()
{
  for(auto& o : m_outgoing)
  {
    if(!o.told || std::exchange(o.asked, true))
      continue;
    in_exec([launcher = engine(), player = o.player, id = o.engineId,
             self = QPointer{this}, edit = system().weakEditionQueue()]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      const bool used = launcher->uses(*player);
      if(auto q = edit.lock())
        q->enqueue([self, id, used, player = std::move(player)] {
          if(!self)
            return;
          if(!used)
            return self->endOutgoing(id);
          for(auto& o : self->m_outgoing)
            if(o.engineId == id)
              o.asked = false;
        });
    });
  }
}

void Component::publishLater()
{
  if(std::exchange(m_publishing, true))
    return;
  QMetaObject::invokeMethod(this, [this] {
    if(m_publishing)
      publish();
  }, Qt::QueuedConnection);
}

void Component::updateClock()
{
  const auto scenes = system().setup.findScenes(process());
  auto clock = scenes ? scenes->clock : std::shared_ptr<ossia::scene_clock>{};
  if(clock == m_clock)
    return;
  m_clock = clock;
  in_exec([launcher = engine(), clock = std::move(clock), gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    launcher->set_scenes(clock);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(clock)));
  });
}

void Component::publish()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_publishing = false;
  // Stopped because the launcher was removed: it is no more
  if(!m_stopped && process().recall() == Model::Recall::Ongoing)
    return;
  auto replaced = std::exchange(m_replaced, {});
  const auto forget = [&] {
    for(auto& cell : replaced)
      if(cell.trigger.trigger)
        cell.trigger.trigger->listen({});
  };
  if(m_stopped)
    return forget();

  updateClock();
  giveBack();

  for(auto it = m_outgoing.begin(); it != m_outgoing.end();)
  {
    auto& o = *it;
    if(o.told
       && !ossia::any_of(m_players, [&](auto& p) { return p.second.engineId == o.by; }))
      o.told = false;
    if(!o.told && !o.model)
    {
      const auto by = ossia::find_if(process().clips, [&](const LauncherClip& c) {
        return c.lane().val() == o.lane && c.scene().val() == o.scene && !leaves(c);
      });
      if(by == process().clips.end())
      {
        end(o);
        it = m_outgoing.erase(it);
        continue;
      }
      o.by = player(*by).engineId;
      o.place.reset();
      if(o.replayed)
        if(const auto was = m_places.find(by->id().val()); was != m_places.end())
          o.place = was->second;
    }
    ++it;
  }

  if(process().recall() == Model::Recall::Done)
    for(const auto& [id, p] : m_players)
      replaced.push_back({{}, p.engineId, p.lane, p.scene});
  const auto& launcher = process();
  const auto& ctx = system();
  for(auto& r : m_records)
    r->setLanes(launcher.lanes());
  auto content = std::make_unique<ossia::launcher_content>();

  const auto interval = launcher.scenesInterval();
  const double quantization = interval ? Scenario::sceneQuantization(*interval) : 0.;
  const auto source = Scenario::closestParentWithScenes(launcher);
  const auto late = source ? source.settings->lateTolerance : std::chrono::milliseconds{};
  content->default_rate = quantization;
  content->first_note = launcher.firstNote();
  content->late_tolerance = std::chrono::duration<double>(late).count();

  for(const auto& row : launcher.rows())
    content->add_scene(row.scene.val(), row.name.toStdString());

  int32_t order = 0;
  for(const auto& lane : launcher.lanes())
  {
    for(const auto& clip : launcher.clips)
    {
      if(clip.lane() != lane.id || leaves(clip))
        continue;
      auto& p = player(clip);
      if((p.lane != lane.id.val() || p.scene != clip.scene().val())
         && p.lane >= 0 && m_lanes[p.lane].last.playing == p.engineId)
        p.carried = true;
      p.component->setOuterGain(lane.gain);
      p.component->setMuted(clip.muted());
      if(std::exchange(p.lane, lane.id.val()) != lane.id.val())
        p.component->setOutput(bus(lane.id).node);
    }
    const auto b = m_buses.find(lane.id.val());
    if(b != m_buses.end() && std::exchange(b->second.order, order) != order)
      connectBus(b->second, false);
    order++;

    auto& feedback = m_lanes[lane.id.val()];
    if(!feedback.buffer)
      feedback.buffer = std::make_shared<ossia::lane_feedback>();
    content->add(ossia::launcher_lane{
        .name = laneName(launcher.lanes(), lane).toStdString(),
        .feedback = feedback.buffer,
        .node = b != m_buses.end() ? b->second.node : nullptr,
        .gain = lane.gain,
        .id = lane.id.val(),
        .ignores_scenes = lane.ignoresScenes || !launcher.followsScenes()});
    for(const auto& scene : lane.kept)
      content->keep(lane.id.val(), scene.val());
  }

  for(const auto& clip : launcher.clips)
  {
    if(leaves(clip))
      continue;
    auto& p = player(clip);
    p.scene = clip.scene().val();
    for(auto& cell : replaced)
      if(cell.lane == p.lane && cell.scene == p.scene)
      {
        content->replace(cell.engineId, p.engineId);
        if(cell.trigger.trigger && !p.trigger)
          static_cast<Trigger&>(p) = std::exchange(cell.trigger, {});
      }
  }
  forget();

  for(const auto& clip : launcher.clips)
  {
    if(leaves(clip))
      continue;
    auto& p = player(clip);
    const auto scene = source ? source.settings->find(clip.scene()) : nullptr;
    auto launch = convert(
        clip.launch(),
        scene ? Scenario::sceneQuantization(*source.interval, *scene) : quantization,
        scene ? scene->lateTolerance.value_or(late) : late);
    if(const auto& to = clip.launch().follow.clip)
      if(auto it = launcher.clips.find(*to); it != launcher.clips.end() && !leaves(*it))
        launch.follow_clip = player(*it).engineId;
    updateTrigger(p, clip);
    auto settings = ClipComponent::convert(clip.clip().settings(), ctx);
    p.ends->limit(settings);
    p.settings = settings;
    content->add(
        clip.lane().val(), ossia::launcher_clip{
                               .player = p.component->ossiaClip(),
                               .trigger = p.trigger,
                               .ends = p.ends->get(),
                               .settings = settings,
                               .launch = launch,
                               .name = clip.metadata().getName().toStdString(),
                               .id = p.engineId,
                               .scene = clip.scene().val()});
  }
  for(const auto& o : m_outgoing)
    content->add_replaced(
        o.lane,
        ossia::launcher_clip{
            .player = o.player,
            .trigger = {},
            .ends = o.ends,
            .settings = o.settings,
            .launch = {},
            .name = {},
            .id = o.engineId},
        o.by, o.place, o.back);
  content->finish();
  system().setup.stackingChanged();

  in_exec([launcher = engine(), content = std::move(content),
           gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    launcher->swap_content(content);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(content)));
  });

  for(auto it = m_buses.begin(); it != m_buses.end();)
  {
    const Id<Lane> id{it->first};
    const auto outlets = launcher.lanePorts().forwardedBy(id);
    if(!outlets.empty()
       || ossia::any_of(launcher.clips, [&](const auto& c) { return c.lane() == id; })
       || ossia::any_of(m_outgoing, [&](const auto& o) { return o.lane == id.val(); }))
    {
      ++it;
      continue;
    }
    removeBus(it->second, outlets);
    it = m_buses.erase(it);
  }

  if(!m_outgoing.empty())
  {
    takeOver(false);
    QMetaObject::invokeMethod(this, [this] { takeOver(true); }, Qt::QueuedConnection);
  }
}

void Component::on_request(const Request& r)
{
  if(m_stopped)
    return;
  const auto interval = Scenario::closestParentInterval(&process());
  // The whole score is not waited for: it plays, or is about to
  const auto when = interval && Scenario::closestParentInterval(interval->parent())
                        ? Scenario::coming(*interval)
                        : Scenario::Coming::Playing;
  ossia::launcher_request req;
  req.kind = static_cast<ossia::launcher_request::kind_t>(r.kind);
  req.rate = r.quantization.value_or(-1.);
  if(r.clip)
  {
    const auto it = m_players.find(r.clip->val());
    if(it == m_players.end())
      return;
    req.clip = it->second.engineId;
  }
  if(r.lane)
    req.lane = r.lane->val();
  if(when != Scenario::Coming::Playing)
  {
    const auto it = r.clip ? process().clips.find(*r.clip) : process().clips.end();
    const auto clip = it != process().clips.end() ? &*it : nullptr;
    const bool waits
        = clip && ossia::any_of(m_asked, [&](const Asked& a) { return a.clip == *r.clip; });
    const auto mode = clip ? clip->launch().mode : LaunchMode{};
    switch(r.kind)
    {
      case Request::Press:
        // As in a lane that plays
        if(waits && mode == LaunchMode::Toggle)
          return takeBack(clip->lane(), req);
        [[fallthrough]];
      case Request::Start:
        if(clip && when != Scenario::Coming::Never)
          waitFor(*clip, r, req, when == Scenario::Coming::Over);
        return;
      case Request::Release:
        if(clip && mode == LaunchMode::Gate)
          takeBack(waits ? clip->lane() : Id<Lane>{}, req);
        return;
      case Request::Stop:
        if(clip)
          takeBack(waits ? clip->lane() : Id<Lane>{}, req);
        return;
      case Request::StopLane:
        if(r.lane)
          takeBack(r.lane, req);
        return;
      case Request::StopAll:
        if(const auto scenes = process().scenesInterval();
           scenes && !scenes->executing() && scenes->sceneStatus().pending)
          Scenario::cancelScene(*scenes);
        return takeBack({}, req);
    }
  }
  in_exec([launcher = engine(), req] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    launcher->request(req);
  });
}

void Component::waitFor(
    const LauncherClip& clip, const Request& r, ossia::launcher_request req, bool over)
{
  // If the interval waits, the clip does not once it has started
  if(over)
  {
    req.kind = ossia::launcher_request::start;
    req.rate = 0.;
  }
  in_exec([launcher = engine(), req] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    launcher->request(req);
  });
  std::erase_if(m_asked, [&](const Asked& a) { return a.lane == clip.lane(); });
  m_asked.push_back({clip.lane(), clip.id(), req.rate});
  showLanes();
  if(!over)
    return;
  const auto scenes = process().scenesInterval();
  const auto asked = r.quantization ? r.quantization : clip.launch().quantization;
  m_start.ask(
      *Scenario::closestParentInterval(&process()),
      asked.value_or(scenes ? Scenario::sceneQuantization(*scenes) : 0.), 0.);
}

void Component::takeBack(
    const std::optional<Id<Lane>>& lane, std::optional<ossia::launcher_request> asked)
{
  std::erase_if(m_asked, [&](const Asked& a) { return !lane || a.lane == *lane; });
  std::vector<ossia::launcher_request> left;
  left.reserve(m_asked.size());
  for(const auto& a : m_asked)
    if(const auto it = m_players.find(a.clip.val()); it != m_players.end())
      left.push_back(
          {.rate = a.rate,
           .clip = it->second.engineId,
           .kind = ossia::launcher_request::start});
  const auto interval = Scenario::closestParentInterval(&process());
  if(interval && m_asked.empty())
    m_start.cancel(*interval);
  const auto around = interval ? score::findComponent<Execution::IntervalComponent>(
                                     interval->components())
                               : nullptr;
  in_exec([launcher = engine(), around = around ? around->OSSIAInterval() : nullptr, asked,
           left = std::move(left)] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(around && around->running())
    {
      if(asked)
        launcher->request(*asked);
      return;
    }
    // Stopped already: it forgets what it was asked
    launcher->stop();
    for(const auto& r : left)
      launcher->request(r);
  });
  showLanes();
}

bool Component::pollAsked()
{
  if(m_asked.empty())
    return false;
  const auto interval = Scenario::closestParentInterval(&process());
  if(interval && interval->executing())
  {
    // From there on the engine tells what the lanes do
    m_asked.clear();
    (void)m_start.isLost(*interval);
    return true;
  }
  if(!interval || m_start.isLost(*interval))
  {
    takeBack({});
    return false;
  }
  // Moved to another lane, or removed
  bool moved = false;
  for(auto& a : m_asked)
  {
    const auto it = process().clips.find(a.clip);
    if(it == process().clips.end())
    {
      takeBack(a.lane);
      return false;
    }
    if(const auto lane = it->lane(); lane != a.lane)
    {
      a.lane = lane;
      moved = true;
    }
  }
  return moved;
}

void Component::takePending()
{
  if(m_stopped)
    return;
  for(const auto& asked : process().takePending())
  {
    if(const auto r = std::get_if<Request>(&asked))
      on_request(*r);
    else
      launchScene(process(), std::get<Id<Process::Scene>>(asked));
  }
}

std::optional<Id<LauncherClip>> Component::modelId(int32_t engineId) const
{
  for(const auto& o : m_outgoing)
    if(o.engineId == engineId && o.by >= 0)
      engineId = o.by;
  if(engineId >= 0)
    for(const auto& [id, p] : m_players)
      if(p.engineId == engineId)
        return Id<LauncherClip>{id};
  return std::nullopt;
}

void Component::on_timer()
{
  if(m_stopped)
    return;
  readLogs();
  showTriggers();
  takeOver(true);
  watchOutgoing();
  bool changed = pollAsked();
  for(auto& [id, p] : m_players)
    if(p.carried && m_lanes[p.lane].last.playing != p.engineId)
      p.carried = false;

  for(auto& [id, lane] : m_lanes)
    if(lane.buffer)
      changed |= lane.buffer->consume(lane.last);
  if(changed)
    showLanes();
}

void Component::showLanes()
{
  const auto time = [&](int64_t t) {
    return system().reverseTime(ossia::time_value{t});
  };
  std::vector<std::pair<Id<Lane>, LaneStatus>> res;
  res.reserve(process().lanes().size());
  for(const auto& lane : process().lanes())
  {
    const auto& s = m_lanes[lane.id.val()].last;
    prepareLegato(lane, s);
    LaneStatus status;
    status.playing = modelId(s.playing);
    status.waiting = modelId(s.waiting);
    status.position = time(s.position);
    status.length = time(s.length);
    if(s.wait >= 0)
      status.wait = time(s.wait);
    status.passes = s.passes;
    status.waits = static_cast<LaneStatus::Wait>(s.waits);
    if(const auto it
       = ossia::find_if(m_asked, [&](const Asked& a) { return a.lane == lane.id; });
       it != m_asked.end() && status.playing != it->clip)
    {
      status.waiting = it->clip;
      status.waits = LaneStatus::Start;
      status.wait.reset();
    }
    res.emplace_back(lane.id, status);
  }
  process().setStatus(std::move(res));
}

void Component::showTriggers()
{
  const auto now = std::chrono::steady_clock::now();
  std::size_t count = 0;
  bool changed = false;
  for(auto& [id, p] : m_players)
  {
    if(!p.trigger)
      continue;
    count++;
    changed |= p.monitor.update(*p.trigger, now);
  }
  if(!changed && count == process().triggerStates().size())
    return;
  Process::TriggerStates states;
  states.reserve(count);
  for(auto& [id, p] : m_players)
    if(p.trigger)
      states.emplace(id, p.monitor.state());
  process().setTriggerStates(std::move(states));
}

void Component::record(bool b)
{
  if(m_stopped || std::exchange(m_recording, b) == b)
    return;
  const auto set = [&](std::shared_ptr<ossia::performance_log> log, auto then) {
    in_exec([launcher = engine(), log = std::move(log), gcq_ptr = weak_gc,
             edit = system().weakEditionQueue(), then = std::move(then)]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      launcher->set_log(log);
      if(auto q = edit.lock())
        q->enqueue(std::move(then));
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(Execution::gc(std::move(log)));
    });
  };
  if(b)
  {
    auto& r = *m_records.emplace_back(std::make_shared<Record>());
    r.setLanes(process().lanes());
    set(r.log, [] {});
  }
  else
  {
    set(nullptr, [self = QPointer{this}, record = std::weak_ptr{m_records.back()}] {
      if(auto r = record.lock(); r && self)
        self->writeRecord(r);
    });
  }
}

void Component::readLogs()
{
  for(auto& r : m_records)
    readLog(*r);
}

void Component::readLog(Record& r)
{
  auto& [log, performance, ids, open, last] = r;
  const auto time = [&](int64_t t) {
    return system().reverseTime(ossia::time_value{t});
  };
  const auto close = [&](int32_t lane, int64_t at, int64_t fade) {
    if(auto it = open.find(lane); it != open.end())
    {
      auto& p = performance.played[it->second];
      p.length = time(at) - p.start;
      p.fade = time(fade);
      open.erase(it);
    }
  };

  ossia::performance_event e;
  while(log->events.try_dequeue(e))
  {
    last = e.time;
    switch(e.kind)
    {
      case ossia::performance_event::begin:
        performance.origin = time(e.position);
        break;
      case ossia::performance_event::start: {
        close(e.lane, e.time, 0);
        const auto id = modelId(e.clip);
        // As it is now: it can have been edited since its last launch
        const auto now = id ? std::optional{process().clips.at(*id).placement()}
                            : std::nullopt;
        int source = int(ids.size()) - 1;
        for(; source >= 0; source--)
          if(const auto& s = performance.clips[source];
             ids[source] == e.clip
             && (!now || !s.saved.isEmpty() || s.placement == *now))
            break;
        if(source < 0)
        {
          if(!now)
            break;
          source = int(ids.size());
          ids.push_back(e.clip);
          performance.clips.push_back({*id, *now, {}});
        }
        open[e.lane] = int(performance.played.size());
        performance.played.push_back(
            {.clip = source,
             .lane = Id<Lane>{e.lane},
             .start = time(e.time),
             .position = time(e.position),
             .gain = e.gain});
        break;
      }
      case ossia::performance_event::stop:
        close(e.lane, e.time, e.position);
        break;
      case ossia::performance_event::end:
        break;
    }
  }
}

void Component::writeRecord(const std::shared_ptr<Record>& r)
{
  // Written already when the execution stopped meanwhile
  if(!ossia::contains(m_records, r))
    return;
  auto& performance = r->performance;
  const auto now = r->log->now.load(std::memory_order_acquire);
  readLog(*r);
  // When the transport stops, nothing says that the clips do
  for(auto& [lane, i] : r->open)
  {
    auto& p = performance.played[i];
    p.length = system().reverseTime(ossia::time_value{std::max(r->last, now)})
               - p.start;
  }
  r->setLanes(process().lanes());
  performance.lost = r->log->lost.load(std::memory_order_relaxed);
  ossia::remove_erase(m_records, r);

  // Not while the execution is being stopped
  QTimer::singleShot(
      0, &process(), [launcher = &process(), p = std::move(performance)] {
    if(p.lost > 0)
      qWarning().noquote() << QObject::tr(
                                  "Clip launcher: %1 launches could not be recorded")
                                  .arg(p.lost);
    if(writePerformance(*launcher, p).empty() && !p.played.empty())
      qWarning().noquote() << QObject::tr(
          "Clip launcher: what was recorded could not be written in tracks");
    else
      launcher->recorded(int(p.lost));
  });
}

void Component::stop()
{
  for(auto& [id, p] : m_players)
    if(p.component)
      p.component->stop();
  ProcessComponent::stop();
}

void Component::reserveRequests(std::size_t count)
{
  ProcessComponent::reserveRequests(count);
  for(auto& [id, p] : m_players)
    if(p.component)
      p.component->reserveRequests(count);
}

void Component::prepareLegato(const Lane& lane, const ossia::lane_status& status)
{
  if(status.playing < 0)
    return;
  const auto& ctx = system();
  for(const auto& clip : process().clips)
  {
    if(clip.lane() != lane.id || !clip.launch().legato)
      continue;
    const auto it = m_players.find(clip.id().val());
    if(it == m_players.end() || !it->second.component
       || it->second.engineId == status.playing)
      continue;
    const auto& s = clip.clip().settings();
    const auto length = ctx.time(s.length);
    if(length <= ossia::time_value{})
      continue;
    it->second.component->aboutToEnter(
        length.infinite() || (s.end == EndMode::Loop && s.hasLoop())
            ? ossia::time_value{status.position}
            : ossia::time_value{status.position % length.impl});
  }
}

void Component::cleanup()
{
  for(const auto& r : std::vector{m_records})
    writeRecord(r);
  if(std::exchange(m_recording, false))
    process().setRecording(false);
  m_stopped = true;
  if(const auto interval = Scenario::closestParentInterval(&process()))
    m_start.cancel(*interval);
  m_asked.clear();
  system().setup.removeDirectTargets(process());
  process().clips.removing.disconnect<&Component::on_clipRemoving>(this);
  process().leaving.disconnect<&Component::on_clipLeaving>(this);
  process().returning.disconnect<&Component::on_clipReturning>(this);
  process().replaying.disconnect<&Component::on_replaying>(this);
  for(auto& o : m_outgoing)
    end(o);
  m_outgoing.clear();
  for(auto& [id, p] : m_players)
    removeNodes(p);
  m_players.clear();
  if(m_shared)
    m_shared->cleanup();
  for(auto& [id, b] : m_buses)
    removeBus(b, process().lanePorts().forwardedBy(Id<Lane>{id}));
  m_buses.clear();
  process().setStatus({});
  process().setTriggerStates({});
  process().setExecuting(false);
  ProcessComponent::cleanup();
}
}
