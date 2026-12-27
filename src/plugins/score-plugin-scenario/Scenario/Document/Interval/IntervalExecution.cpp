// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Execution/LoopUpdates.hpp>
#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <Dataflow/UserPorts.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Execution/ForwardedPorts.hpp>
#include <Scenario/Execution/IntervalScenes.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/Identifier.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/telemetry.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_value.hpp>

#include <QDebug>
#include <QTimer>

#include <wobjectimpl.h>

#include <utility>
W_OBJECT_IMPL(Execution::IntervalComponent)

namespace Execution
{
namespace
{
//! f(port of the model, port of the node) for each of the ports of an interval.
template <typename F>
static void forEachPort(const Scenario::IntervalModel& itv, ossia::nodes::interval& node, F&& f)
{
  if(itv.inlet)
    f(*itv.inlet, node.audio_in);
  if(auto tempo = itv.tempoCurve(); tempo && node.clock_in)
  {
    f(*tempo->tempo_inlet, node.clock_in->tempo);
    f(*tempo->speed_inlet, node.clock_in->speed);
    f(*tempo->position_inlet, node.clock_in->position);
  }
  if(itv.outlet)
    f(*itv.outlet, node.audio_out);
}

static std::pair<Process::Inlets, Process::Outlets>
modelPorts(const Scenario::IntervalModel& itv, ossia::nodes::interval& node)
{
  Process::Inlets inputs;
  Process::Outlets outputs;
  forEachPort(itv, node, [&]<typename P>(P& port, auto&) {
    if constexpr(std::is_base_of_v<Process::Inlet, P>)
      inputs.push_back(&port);
    else
      outputs.push_back(&port);
  });
  return {std::move(inputs), std::move(outputs)};
}
}

static ossia::nodes::forward_node& forwardNode(const ossia::time_interval& itv) noexcept
{
  return static_cast<ossia::nodes::forward_node&>(*itv.node);
}

IntervalComponentBase::IntervalComponentBase(
    Scenario::IntervalModel& score_cst, const std::shared_ptr<ossia::scenario>& scenar,
    const Context& ctx, QObject* parent)
    : Scenario::GenericIntervalComponent<const Context>{
        score_cst, ctx, "Executor::Interval", nullptr}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(score_cst.graphal())
    return;

  ctx.doc.model<Scenario::ScenarioDocumentModel>().silenceRestored(score_cst);

  con(interval().duration, &Scenario::IntervalDurations::speedChanged, this,
      [&](double sp) {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([sp, cst = m_ossia_interval] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        cst->set_speed(sp);
      });
  });

  con(interval().duration, &Scenario::IntervalDurations::defaultDurationChanged, this,
      [&](TimeVal sp) {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([t = ctx.time(sp), cst = m_ossia_interval] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        cst->set_nominal_duration(t);
      });
  });

  // The min / max signals carry the raw stored value, which is stale while the
  // bound is null / infinite. Send the effective bounds, and also when only the
  // null / infinite flags change.
  auto push_min = [&] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([t = ctx.time(interval().duration.minDuration()), cst = m_ossia_interval] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        cst->set_min_duration(t);
      });
  };
  auto push_max = [&] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([t = ctx.time(interval().duration.maxDuration()), cst = m_ossia_interval] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        cst->set_max_duration(t);
      });
  };
  con(interval().duration, &Scenario::IntervalDurations::minDurationChanged, this,
      [push_min](TimeVal) { push_min(); });
  con(interval().duration, &Scenario::IntervalDurations::minNullChanged, this,
      [push_min](bool) { push_min(); });
  con(interval().duration, &Scenario::IntervalDurations::maxDurationChanged, this,
      [push_max](TimeVal) { push_max(); });
  con(interval().duration, &Scenario::IntervalDurations::maxInfiniteChanged, this,
      [push_max](bool) { push_max(); });

  auto update_mute = [this] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([b = interval().effectivelyMuted(), itv = m_ossia_interval] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        itv->mute(b);
      });
  };
  con(interval(), &Scenario::IntervalModel::liveMutedChanged, this, update_mute);
  con(interval(), &Scenario::IntervalModel::soloMutedChanged, this, update_mute);

  if(scenar)
  {
    con(*interval().outlet, &Process::AudioOutlet::propagateChanged, this,
        [&, scenar](bool propag) {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      if(m_ossia_interval)
      {
        std::weak_ptr<ossia::graph_interface> g = this->system().execGraph;
        if(propag)
        {
          in_exec([g, cst = m_ossia_interval, scenar] {
            OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
            if(auto graph = g.lock())
            {
              ossia::nodes::connect_forward(
                  *graph, cst->node, forwardNode(*cst).audio_out,
                  std::static_pointer_cast<ossia::nodes::forward_node>(scenar->node));
            }
          });
        }
        else
        {
          in_exec([g, cst = m_ossia_interval, scenar] {
            OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
            if(auto graph = g.lock())
            {
              ossia::nodes::disconnect_forward(
                  *graph, forwardNode(*cst).audio_out,
                  static_cast<ossia::nodes::forward_node&>(*scenar->node));
            }
          });
        }
      }
    });
  }
  con(interval(), &Scenario::IntervalModel::heightPercentageChanged, this, [this] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(m_ossia_interval)
      in_exec([g_weak = std::weak_ptr{system().execGraph}, cst = m_ossia_interval,
               order = stackingOrder(interval())] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        auto node = std::static_pointer_cast<ossia::nodes::forward_node>(cst->node);
        auto parent = node->parent.lock();
        if(auto g = g_weak.lock(); g && parent)
          ossia::nodes::set_forward_parent(*g, node, parent, order);
      });
    system().setup.stackingChanged();
  });
  // TODO tempo, etc
}

//! What the execution thread's callback needs: the component to notify when
//! the interval starts or stops, and where to write its position.
struct IntervalComponent::CallbackState
{
  std::weak_ptr<IntervalComponent> self;
  std::weak_ptr<Execution::EditionCommandQueue> edit;
  std::shared_ptr<ossia::telemetry::playhead_tap> playhead;
  bool running{};
  bool graphal{};
};
IntervalComponentBase::~IntervalComponentBase() = default;

bool isRestartable(const QObject& object)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(auto o = &object; o; o = o->parent())
    if(auto itv = qobject_cast<const Scenario::IntervalModel*>(o))
      if(auto comp = score::findComponent<IntervalComponentBase>(itv->components()))
        return comp->restartable();
  return false;
}

std::size_t requestsRoom(const QObject& object)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  ossia::small_vector<const Process::ProcessModel*, 4> inside;
  for(auto o = &object; o; o = o->parent())
  {
    if(auto proc = qobject_cast<const Process::ProcessModel*>(o))
      inside.push_back(proc);
    else if(auto itv = qobject_cast<const Scenario::IntervalModel*>(o))
      if(auto comp = score::findComponent<IntervalComponentBase>(itv->components()))
      {
        auto room = comp->requestsRoom();
        if(room > 0)
          for(auto proc : inside)
            room += loopRequests(*proc, comp->context());
        return room;
      }
  }
  return 0;
}

void IntervalComponentBase::reserveRequests(std::size_t count)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(count <= m_requestsRoom)
    return;
  m_requestsRoom = count;
  if(!m_ossia_interval)
    return;
  auto room = std::make_unique<ossia::token_request_vec>();
  room->reserve(count);
  in_exec([node = m_ossia_interval->node, room = std::move(room)] {
    node->swap_requests_room(*room);
  });
  for(const auto& [id, process] : m_processes)
    if(process)
      process->reserveRequests(count + loopRequests(process->process(), system()));
}

void IntervalComponentBase::updateScenes()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_ossia_interval)
    return;
  const bool wanted = interval().scenes();
  const bool ends = interval().endsSceneSearch();
  const bool moved = std::exchange(m_endsSceneSearch, ends) != ends;
  if(wanted && m_scenes)
  {
    m_scenes->update();
    return;
  }
  if(wanted == bool(m_scenes) && !moved)
    return;

  if(wanted)
    m_scenes = std::make_unique<IntervalScenes>(interval(), system(), m_ossia_interval);

  // Kept until the nested intervals let it go, not to be freed by them
  const auto clock = m_scenes ? m_scenes->clock() : std::shared_ptr<ossia::scene_clock>{};
  if(!wanted && m_scenes)
  {
    m_scenes->cleanup();
    m_scenes.reset();
  }

  updateParentScenes();
  for(const auto itv : interval().findChildren<Scenario::IntervalModel*>())
    if(const auto comp = score::findComponent<IntervalComponentBase>(itv->components()))
      comp->updateParentScenes();
  in_exec([clock] { });
  system().setup.scheduleFollowers();
}

void IntervalComponentBase::updateParentScenes()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto parent = interval().parent();
  if(!m_ossia_interval || !parent)
    return;
  const auto scenes
      = interval().endsSceneSearch() ? nullptr : system().setup.findScenes(*parent);
  in_exec([itv = m_ossia_interval,
           clock = scenes ? scenes->clock : std::shared_ptr<ossia::scene_clock>{}] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    itv->set_parent_scene_clock(clock);
  });
}

IntervalComponent::~IntervalComponent()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  releasePlayhead();
}

void IntervalComponent::releasePlayhead()
{
  if(m_telemetry)
    m_telemetry->release(m_playhead);
  m_playhead = {};
}

void IntervalComponent::init()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_interval)
  {
    auto procs = interval().processes.size();
    if(procs > 0)
    {
      int safe_procs = 2 * (procs + 16);
      this->m_processes.reserve(safe_procs);
      m_ossia_interval->reserve_processes(safe_procs);

      int audio_outs = 0;
      for(auto& p : interval().processes)
      {
        auto& outs = p.outlets();
        for(auto& o : outs)
        {
          if(o->type() == Process::PortType::Audio)
            audio_outs++;
        }
      }

      const int safe_ins = 2 * (audio_outs + 1);
      ((ossia::nodes::forward_node*)m_ossia_interval->node.get())
          ->audio_in.sources.reserve(safe_ins);
    }
    init_hierarchy();
    interval().processes.orderChanged.connect<&IntervalComponent::processesReordered>(this);

    /* TODO put the include at the right place
    if (context().doc.app.settings<Settings::Model>().getScoreOrder())
    {
      std::vector<ossia::edge_ptr> edges_to_add;
      edges_to_add.reserve(m_processes.size());

      std::shared_ptr<ossia::graph_node> prev_node;
      for (auto& proc : m_processes)
      {
        auto& node = proc.second->OSSIAProcess().node;
        SCORE_ASSERT(node);
        if (prev_node)
        {
          edges_to_add.push_back(ossia::make_edge(
                                   ossia::dependency_connection{},
    ossia::outlet_ptr{}, ossia::inlet_ptr{}, prev_node, node));
        }
        prev_node = node;
      }

      if (prev_node)
      {
        edges_to_add.push_back(ossia::make_edge(
                                 ossia::dependency_connection{},
    ossia::outlet_ptr{}, ossia::inlet_ptr{}, prev_node,
    m_ossia_interval->node));

        std::weak_ptr<ossia::graph_interface> g_weak
            = context().execGraph;

        in_exec([edges = std::move(edges_to_add), g_weak] {
          if (auto g = g_weak.lock())
          {
            for (auto& c : edges)
            {
              g->connect(std::move(c));
            }
          }
        });
      }
    }*/
  }
}

void IntervalComponent::processesReordered()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_interval || !m_ossia_interval)
    return;

  int32_t order = 0;
  for(auto& proc : interval().processes)
  {
    if(auto it = m_processes.find(proc.id());
       it != m_processes.end() && it->second->OSSIAProcessPtr())
    {
      in_exec([g_weak = std::weak_ptr{system().execGraph}, cst = m_ossia_interval,
               oproc = it->second->OSSIAProcessPtr(), order] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto g = g_weak.lock(); g && oproc->node)
          reorderPropagated(oproc->node, cst->node, *g, order);
      });
      it->second->setPropagationTarget(m_ossia_interval->node);
    }
    order++;
  }
  system().setup.stackingChanged();
}

void IntervalComponent::cleanup(const std::shared_ptr<IntervalComponent>& self)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_scenes)
  {
    m_scenes->cleanup();
    m_scenes.reset();
  }
  if(m_opacity && m_ossia_interval)
    setOpacity({});
  // itv has to be kept alive until end of this function
  if(auto itv = m_ossia_interval)
  {
    // self has to be kept alive until next tick
    in_exec([itv = itv, self = self, gcq_ptr = weak_gc]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      itv->set_callback(ossia::time_interval::exec_callback{});
      itv->cleanup();

      // And then we want it to be cleared in the main thread
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(gc(std::move(self), std::move(itv)));
    });

    if(m_interval)
    {
      auto [inputsToRegister, outputsToRegister] = modelPorts(
          *m_interval,
          static_cast<ossia::nodes::interval&>(*m_ossia_interval->node));
      system().setup.unregister_node(
          inputsToRegister, outputsToRegister, m_ossia_interval->node);
    }
    else
    {
      qDebug() << "IntervalComponent::cleanup() ! interval has already been deleted";
    }
  }

  // FIXME find a good way to keep this in sync with IntervalComponentBase::removing
  for(auto& [key, c] : m_processes)
  {
    SCORE_ASSERT(c);
    if(auto time_process = c->OSSIAProcessPtr())
    {
      in_exec([process_component_ptr = std::weak_ptr{c}, cstr = m_ossia_interval,
               time_process = std::move(time_process), gcq_ptr = weak_gc]() mutable {
        cstr->remove_time_process(time_process.get());

        if(auto cc = process_component_ptr.lock())
          if(auto gcq = gcq_ptr.lock())
            gcq->enqueue(gc(std::move(cc), std::move(time_process)));
      });
    }
    c->cleanup();
  }

  releasePlayhead();
  executionStopped();
  // This can live on for some time in the commands above
  removeAll();
  clear();
  m_processes.clear();
  m_ossia_interval.reset();
  disconnect();
}

interval_duration_data IntervalComponentBase::makeDurations() const
{
  using namespace ossia;
  if(interval().graphal())
    return {0_tv, 0_tv, ossia::Infinite, 1.};
  else
    return {
        context().time(interval().duration.defaultDuration()),
        context().time(interval().duration.minDuration()),
        context().time(interval().duration.maxDuration()), interval().duration.speed()};
}

void IntervalComponentBase::setOpacity(
    std::shared_ptr<ossia::nodes::graphics_opacity> opacity)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  in_exec([node = m_ossia_interval->node, opacity, gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    static_cast<ossia::nodes::interval&>(*node).swap_opacity(opacity);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(gc(std::move(opacity)));
  });
  m_opacity = std::move(opacity);
}

void IntervalComponentBase::prepareFade()
{
  if(m_opacity || !m_ossia_interval || !m_interval
     || Dataflow::outletsLeaving(*m_interval, Process::PortType::Texture).empty())
    return;
  if(const auto graphics = system().setup.graphicsForward())
    if(auto opacity = graphics->make_opacity(false))
      setOpacity(std::move(opacity));
}

void IntervalComponent::onSetup(
    std::shared_ptr<IntervalComponent> self,
    std::shared_ptr<ossia::time_interval> ossia_cst, interval_duration_data dur,
    bool root)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_ossia_interval = ossia_cst;
  // Before the node is published: the audio thread owns it from then on.
  if(interval().effectivelyMuted())
    m_ossia_interval->mute(true);

  m_restartable = m_restartable || (interval().parent() && isRestartable(*interval().parent()));
  if(interval().parent())
    m_requestsRoom
        = std::max(m_requestsRoom, Execution::requestsRoom(*interval().parent()));
  if(m_restartable || m_requestsRoom > 0)
    m_ossia_interval->node->reserve_requests(
        std::max(m_requestsRoom, ossia::graph_node::split_requests));
  Transaction t{context()};

#if defined(OSSIA_EXECUTION_LOG)
  m_ossia_interval->name = this->interval().metadata().getName().toStdString();
#endif

  if(!interval().graphal())
  {
    m_ossia_interval->set_min_duration(dur.minDuration);
    m_ossia_interval->set_max_duration(dur.maxDuration);
    m_ossia_interval->set_speed(dur.speed);
    auto tdata = tempoCurve(interval(), context());
    m_ossia_interval->set_tempo_curve(std::move(tdata).first);

    // We always set the time signature at the topmost interval in order to not have things explode
    if(interval().hasTimeSignature() || root)
    {
      auto map = timeSignatureMap(interval(), context());
      if(map.empty())
        map[TimeVal::zero()] = ossia::time_signature{4, 4};
      m_ossia_interval->set_time_signature_map(std::move(map));
    }
    m_ossia_interval->set_quarter_duration(
        ossia::quarter_duration<double>); // In our ideal musical world, a
                                          // "quarter" is half a logical second

    m_ossia_interval->exclusive_group = interval().exclusiveGroup();
    con(interval(), &Scenario::IntervalModel::exclusiveGroupChanged, this,
        [this](int g) {
      if(m_ossia_interval)
        in_exec([g, cst = m_ossia_interval] { cst->exclusive_group = g; });
    });
    interval().setRunCount(0);
  }
  else
  {
    using namespace ossia;
    m_ossia_interval->set_min_duration(0_tv);
    m_ossia_interval->set_max_duration(ossia::Infinite);
    m_ossia_interval->graphal = true;
  }

  {
    std::weak_ptr<IntervalComponent> weak_self = self;

    // Starting and stopping reach the interface as commands: they change what
    // the model does, e.g. whether a process added now starts. The position
    // comes back through the telemetry.
    auto state = std::make_shared<CallbackState>();
    state->self = weak_self;
    state->edit = weak_edit;
    state->graphal = interval().graphal();
    if(!state->graphal)
    {
      state->playhead = std::make_shared<ossia::telemetry::playhead_tap>();
      if(auto tel = system().telemetry)
      {
        m_telemetry = tel;
        m_playhead = tel->registerPlayhead(state->playhead);
        connect(tel, &Execution::TelemetryInterface::playheadsUpdated, this, [this] {
          if(!m_telemetry || !m_interval)
            return;
          // The interval may have ended since this position was published.
          if(!interval().executing())
            return;
          if(auto p = m_telemetry->playhead(m_playhead); p && p->running)
            updatePosition(ossia::time_value{p->date});
        });
      }
    }
    // The component keeps a reference too, so that the last one is never
    // dropped on the execution thread.
    m_callbackState = state;

    t.push_back([state, ossia_cst] {
      ossia_cst->set_callback(smallfun::function<void(bool, ossia::time_value), 32>{
          [state](bool running, ossia::time_value date) {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        if(auto p = state->playhead.get())
        {
          p->running = running;
          p->date = date.impl;
        }
        if(running == state->running)
          return;
        state->running = running;
        if(auto qed = state->edit.lock())
          qed->enqueue([self = state->self, running, date, graphal = state->graphal] {
            OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
            if(auto s = self.lock())
            {
              if(graphal)
                s->graph_slot_callback(running, date);
              else
                s->slot_callback(running, date);
            }
          });
      }});
    });
  }

  // set-up the interval ports
  if(!interval().graphal() || interval().inlet || interval().outlet)
  {
    auto& setup = system().setup;
    auto& node = m_ossia_interval->node;
    setup.register_node({}, {}, node, t);
    forEachPort(
        interval(), static_cast<ossia::nodes::interval&>(*node),
        [&]<typename P>(P& port, auto& exec) {
      if constexpr(std::is_base_of_v<Process::Inlet, P>)
        setup.register_inlet(port, &exec, node, t);
      else
        setup.register_outlet(port, &exec, node, t);
    });
  }
  t.run_all();

  if(!interval().graphal())
    new ForwardedPorts{interval(), m_ossia_interval->node, system(), this};

  // Before what is nested in the interval, which looks for them
  if(!interval().graphal())
  {
    m_endsSceneSearch = interval().endsSceneSearch();
    if(const auto parent = interval().parent();
       parent && system().setup.findScenes(*parent))
      updateParentScenes();
    updateScenes();
    con(interval(), &Scenario::IntervalModel::scenesChanged, this,
        [this] { updateScenes(); });
  }

  init();
}

void IntervalComponent::graph_slot_callback(bool running, ossia::time_value date)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_interval)
    m_interval->setExecuting(running);
}

void IntervalComponent::slot_callback(bool running, ossia::time_value date)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_interval)
    return;

  if(m_ossia_interval)
  {
    interval().setExecuting(running);
  }
  else
  {
    interval().setExecuting(false);
  }
}

void IntervalComponent::updatePosition(ossia::time_value date)
{
  auto& cstdur = interval().duration;
  const auto& maxdur = cstdur.maxDuration();

  auto currentTime = this->context().reverseTime(date);
  if(!maxdur.infinite())
  {
    if(maxdur > TimeVal::zero())
      cstdur.setPlayPercentage(currentTime / cstdur.maxDuration());
  }
  else
  {
    if(cstdur.defaultDuration() > TimeVal::zero())
      cstdur.setPlayPercentage(currentTime / cstdur.defaultDuration());
  }

  for(Process::ProcessModel& proc : interval().processes)
    proc.executionPosition(cstdur.playPercentage());
}

const std::shared_ptr<ossia::time_interval>& IntervalComponentBase::OSSIAInterval() const
{
  return m_ossia_interval;
}

Scenario::IntervalModel& IntervalComponentBase::scoreInterval() const
{
  return interval();
}

void IntervalComponentBase::aboutToSeek(ossia::time_value date)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(const auto& [id, process] : m_processes)
    if(process)
      process->aboutToSeek(date);
}

bool IntervalComponentBase::isLoaded(ossia::time_value date) const
{
  return ossia::all_of(m_processes, [&](const auto& p) {
    return !p.second || p.second->isLoaded(date);
  });
}

void IntervalComponentBase::pause()
{
  m_ossia_interval->pause();
  interval().executionEvent(Scenario::IntervalExecutionEvent::Paused);
}

void IntervalComponentBase::resume()
{
  m_ossia_interval->resume();
  interval().executionEvent(Scenario::IntervalExecutionEvent::Resumed);
}

void IntervalComponentBase::stop()
{
  in_exec([cstr = m_ossia_interval] { cstr->stop(); });

  for(auto& process : m_processes)
  {
    process.second->stop();
  }
  interval().reset();

  executionStopped();
}

void IntervalComponentBase::executionStarted()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  interval().duration.setPlayPercentage(0);
  interval().executionEvent(Scenario::IntervalExecutionEvent::Playing);
  for(Process::ProcessModel& proc : interval().processes)
  {
    proc.setExecuting(true);
    proc.startExecution();
    proc.benchmark(-1.);
  }
}

void IntervalComponentBase::executionStopped()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_interval)
  {
    interval().executionEvent(Scenario::IntervalExecutionEvent::Stopped);
    for(Process::ProcessModel& proc : interval().processes)
    {
      proc.setExecuting(false);
      proc.stopExecution();
      proc.benchmark(-1.);
    }
  }
}

ProcessComponent*
IntervalComponentBase::make(ProcessComponentFactory& fac, Process::ProcessModel& proc)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  SCORE_ASSERT(this->OSSIAInterval());
  SCORE_ASSERT(this->OSSIAInterval()->node);
  try
  {
    const Execution::Context& ctx = system();
    auto plug = fac.make(proc, ctx, nullptr);
    if(plug && plug->OSSIAProcessPtr())
    {
      const auto& oproc = plug->OSSIAProcessPtr();
      SCORE_ASSERT(m_processes.find(proc.id()) == m_processes.end());
      m_processes.emplace(proc.id(), plug);
      SCORE_ASSERT(m_processes[proc.id()] == plug);

      // Before its node is published, see setupNodeStateUpdates below
      if(proc.muted() && oproc->node)
        oproc->node->set_mute(true);

      // Node registration
      if(auto& onode = plug->node)
        ctx.setup.register_node(proc, onode);

      // Processes added during execution must be flagged like the others.
      // Guard on !proc.executing() so a graph rebuild during playback (which
      // re-runs make() for already-running processes) doesn't re-emit
      // startExecution.
      if(interval().executing() && !proc.executing())
      {
        proc.setExecuting(true);
        proc.startExecution();
      }

      // Selection
      QObject::connect(
          &proc.selection, &Selectable::changed, plug.get(),
          [qex_ptr = weak_exec, n = oproc->node](bool ok) {
        if(auto qex = qex_ptr.lock())
          qex->enqueue([n, ok] {
            if(n)
              n->set_logging(ok);
          });
      });

      setupLoopUpdates(proc, oproc, ctx, this);
      if(m_restartable)
        plug->setRestartable(true, m_restartsFrom);
      const auto reserve = [this, plug = plug.get(), &proc, &ctx] {
        if(const auto room = m_requestsRoom + loopRequests(proc, ctx); room > 0)
          plug->reserveRequests(room);
      };
      reserve();
      con(proc, &Process::ProcessModel::loopsChanged, plug.get(), reserve);
      con(proc, &Process::ProcessModel::loopDurationChanged, plug.get(), reserve);

      // The process's own mute; its box's is applied by the interval.
      setupNodeStateUpdates(proc, *plug, ctx, this);

      // Audio propagation
      plug->setPropagationTarget(this->OSSIAInterval()->node);
      auto reconnectOutlets = ReconnectOutlets<IntervalComponentBase>{
          *this, this->OSSIAInterval()->node, proc, oproc, system().execGraph};

      con(proc, &Process::ProcessModel::outletsChanged, this, reconnectOutlets);
      reconnectOutlets();

      // Logging
      if(oproc->node)
        in_exec([n = oproc->node, ok = proc.selection.get()] { n->set_logging(ok); });

      in_exec(AddProcess{
          m_ossia_interval, m_ossia_interval.get(), oproc, system().execGraph,
          propagatedOutlets(proc),
          ForwardStock::makeFor(proc, system()), stackingOrder(proc)});

      connect(
          plug.get(), &ProcessComponent::nodeChanged, this,
          [this, &proc, &ctx](const ossia::node_ptr&, const ossia::node_ptr& node) {
        // Nothing runs it yet
        if(node)
          node->reserve_requests(m_requestsRoom + loopRequests(proc, ctx));
      });
      connect(
          plug.get(), &ProcessComponent::nodeChanged, this,
          HandleNodeChange{
              m_ossia_interval->node, oproc, m_ossia_interval, system().execGraph,
              proc, system()});
      connect(
          plug.get(), &ProcessComponent::portsReplaced, this,
          HandlePortsReplaced{
              m_ossia_interval->node, oproc, system().execGraph, proc, system()});
      return plug.get();
    }
  }
  catch(const std::exception& e)
  {
    qDebug() << "Error while creating a process: " << e.what();
  }
  catch(...)
  {
    qDebug() << "Error while creating a process";
  }

  qDebug() << "Could not create process for " << proc.metaObject()->className();
  return nullptr;
}

static void resetExecution(Process::ProcessModel& proc)
{
  if(!proc.executing())
    return;
  proc.setExecuting(false);
  proc.stopExecution();
  proc.executionPosition(0.);
}

std::function<void()>
IntervalComponentBase::removing(const Process::ProcessModel& e, ProcessComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto it = m_processes.find(e.id());
  if(it != m_processes.end())
  {
    if(m_ossia_interval)
    {
      if(auto time_process = c.OSSIAProcessPtr())
      {
        in_exec([process_component_ptr = std::weak_ptr{it->second},
                 cstr = m_ossia_interval, time_process = std::move(time_process),
                 gcq_ptr = weak_gc]() mutable {
          cstr->remove_time_process(time_process.get());

          if(auto cc = process_component_ptr.lock())
            if(auto gcq = gcq_ptr.lock())
              gcq->enqueue(gc(std::move(cc), std::move(time_process)));
        });
      }
    }

    c.cleanup();
    // A process moved elsewhere outlives its component here: it no longer
    // plays where it was.
    resetExecution(const_cast<Process::ProcessModel&>(e));

    return [this, cptr = std::weak_ptr{c.shared_from_this()}, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_processes.erase(id);
    };
  }
  return {};
}
}
