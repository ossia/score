// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Event/ExecutionStatus.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Execution/ForwardedPorts.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/ExecutionChecker/CSPCoherencyCheckerInterface.hpp>
#include <Scenario/ExecutionChecker/CSPCoherencyCheckerList.hpp>
#include <Scenario/ExecutionChecker/CoherencyCheckerFactoryInterface.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/widgets/MessageBox.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/loop/loop.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/editor/scenario/time_value.hpp>
#include <ossia/editor/state/state.hpp>

#include <QTimer>

#include <wobjectimpl.h>

#include <memory>
#include <optional>
#include <utility>
#include <vector>
W_OBJECT_IMPL(Execution::ScenarioComponentBase)

namespace Execution
{
ScenarioComponentBase::ScenarioComponentBase(
    Scenario::ProcessModel& element, const Context& ctx, QObject* parent)
    : ProcessComponent_T<
        Scenario::ProcessModel,
        ossia::scenario>{element, ctx, "ScenarioComponent", nullptr}
    , m_ctx{ctx}
    , m_graph{element}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  this->setObjectName("OSSIAScenarioElement");

  if(element.hasCycles())
  {
    score::warning(
        nullptr, QObject::tr("A scenario does not play"),
        QObject::tr("It has cycles: look for the red transitions."));
    throw std::runtime_error("Processus cannot execute");
  }

  // Setup of the OSSIA API Part
  m_ossia_process = std::make_shared<ossia::scenario>();

  node = m_ossia_process->node;
  ((ossia::nodes::forward_node*)this->node.get())
      ->audio_in.sources.reserve(element.intervals.size() * 2);

  connect(
      this, &ScenarioComponentBase::sig_eventCallback, this,
      &ScenarioComponentBase::eventCallback, Qt::QueuedConnection);
  connect(&element, &Scenario::ProcessModel::replacingContent, this, [this](bool b) {
    if(m_replacing = b; b)
      m_replaced.clear();
    else
      playReplaced();
  });
}

ScenarioComponentBase::~ScenarioComponentBase()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
}

void ScenarioComponentBase::reserveRequests(std::size_t count)
{
  ProcessComponent::reserveRequests(count);
  for(const auto& [id, comp] : m_ossia_intervals)
    comp->reserveRequests(count);
}

void ScenarioComponentBase::aboutToSeek(ossia::time_value date)
{
  date = contentDate(date);
  for(const auto& [id, comp] : m_ossia_intervals)
  {
    const auto& itv = comp->scoreInterval();
    const auto start = m_ctx.time(itv.date());
    if(start <= date && date <= start + m_ctx.time(itv.duration.defaultDuration()))
      comp->aboutToSeek(date - start);
  }
}

void ScenarioComponentBase::playIntervalFrom(
    const Scenario::IntervalModel& itv, TimeVal t, double rate, double late)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto comp = this->m_ossia_intervals.find(itv.id());
  if(comp == this->m_ossia_intervals.end())
    return;

  auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
  auto ossia_c = comp->second->OSSIAInterval();
  if(!proc || !ossia_c)
    return;

  comp->second->aboutToSeek(m_ctx.time(t));
  in_exec([proc, ossia_c, time = m_ctx.time(t), rate, late, host = hostChildren()] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(host && !host->start())
      return;
    if(ossia_c->transport_late(time, rate, late))
      return;
    if(ossia_c->running() && rate <= 0.)
      ossia_c->transport(time);
    else if(host || proc->running())
      proc->request_start_interval(*ossia_c, rate, time);
  });
  if(rate > 0.)
    followRequests(itv.id());
}

void ScenarioComponentBase::playReplaced()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
  const auto replaced = std::exchange(m_replaced, {});
  if(!proc)
    return;

  // Where the scenario was last seen
  std::optional<TimeVal> seen;
  for(const auto& [id, itv] : m_executingIntervals)
    if(m_ossia_intervals.contains(id) && !itv->graphal())
      seen = itv->date() + itv->duration.defaultDuration() * itv->duration.playPercentage();

  for(const auto& id : replaced)
  {
    const auto comp = m_ossia_intervals.find(id);
    const auto model = process().intervals.find(id);
    if(comp == m_ossia_intervals.end() || model == process().intervals.end()
       || !comp->second->OSSIAInterval())
      continue;
    const auto& itv = *model;
    if(seen && *seen > itv.date())
      comp->second->aboutToSeek(m_ctx.time(*seen - itv.date()));

    auto& place = m_places[id];
    if(!place)
      place = std::make_shared<Place>();
    const auto& sync = Scenario::startTimeSync(itv, process());
    const auto& event = Scenario::startEvent(itv, process());
    const bool waits = sync.active() || event.condition() != State::Expression{};
    in_exec([proc, itv = comp->second->OSSIAInterval(), place, waits,
             graphal = itv.graphal(), start = m_ctx.time(itv.date())] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      const auto now = proc->last_date();
      if(!proc->running() || now.infinite())
        return;
      if(place->seen <= now)
      {
        place->date += now - place->seen;
        place->seen = now;
      }
      else
      {
        *place = {.seen = now};
        if(graphal)
          return;
        const auto& event = itv->get_start_event();
        const bool happened = uint8_t(event.get_status())
                              & uint8_t(ossia::time_event::status::HAPPENED);
        if(!happened
           && (waits || event.get_status() != ossia::time_event::status::NONE
               || ossia::any_of(event.previous_time_intervals(), [](const auto& i) {
                    return i->running();
                  })))
          return;
        // The others after this event say when it happened
        const auto& next = event.next_time_intervals();
        const auto other = ossia::find_if(next, [](const auto& i) { return i->running(); });
        place->date
            = other != next.end() ? (*other)->get_date() : now - start;
        place->playing = place->date > ossia::time_value{};
      }
      if(!place->playing)
        return;
      if(const auto max = itv->get_max_duration(); !max.infinite() && place->date >= max)
        place->playing = false;
      else
        proc->request_start_interval(*itv, 0., place->date);
    });
  }
}

void ScenarioComponentBase::playInterval(
    const Scenario::IntervalModel& itv, TimeVal from)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto comp = this->m_ossia_intervals.find(itv.id());
     comp != this->m_ossia_intervals.end())
  {
    auto& c = comp->second;
    std::shared_ptr<ossia::scenario> proc
        = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
    auto& ossia_c = c->OSSIAInterval();

    const ossia::musical_sync quantRate = Scenario::launchQuantization(itv);

    if(from != TimeVal::zero())
      c->aboutToSeek(m_ctx.time(from));
    in_exec([proc, ossia_c, rate = quantRate, from = m_ctx.time(from),
             host = hostChildren()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(host ? !host->start() : !proc->running())
        return;
      proc->request_start_interval(*ossia_c, rate, from);
    });
    followRequests(itv.id());
  }
}

void ScenarioComponentBase::stopInterval(const Scenario::IntervalModel& itv)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto comp = this->m_ossia_intervals.find(itv.id());
     comp != this->m_ossia_intervals.end())
  {
    auto& c = comp->second;
    std::shared_ptr<ossia::scenario> proc
        = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
    auto& ossia_c = c->OSSIAInterval();

    const ossia::musical_sync quantRate = Scenario::launchQuantization(itv);

    in_exec([proc, ossia_c, rate = quantRate] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      proc->request_stop_interval(*ossia_c, rate);
    });
    followRequests(itv.id());
  }
}

void ScenarioComponentBase::launchInterval(
    const Scenario::IntervalModel& itv, const LaunchOptions& opt)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto comp = m_ossia_intervals.find(itv.id());
  auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
  if(comp == m_ossia_intervals.end() || !proc || !comp->second->OSSIAInterval())
    return;

  // Ids are only unique within one scenario.
  std::shared_ptr<ossia::time_interval> legato;
  if(opt.legatoFrom && opt.legatoFrom->parent() == &process())
    if(auto other = m_ossia_intervals.find(opt.legatoFrom->id());
       other != m_ossia_intervals.end())
      legato = other->second->OSSIAInterval();
  std::shared_ptr<ossia::time_interval> after;
  if(opt.after)
  {
    if(opt.after->parent() == &process())
      if(auto other = m_ossia_intervals.find(opt.after->id());
         other != m_ossia_intervals.end())
        after = other->second->OSSIAInterval();
    if(!after)
      return;
  }

  const double q = opt.quantization >= 0. ? opt.quantization
                                         : Scenario::launchQuantization(itv);
  auto lands = m_ctx.time(opt.from);
  // Where that one was last seen: it goes on until the launch, which is soon.
  if(const auto length = m_ctx.time(itv.duration.defaultDuration());
     opt.legatoFrom && length > ossia::time_value{})
  {
    const auto& from = opt.legatoFrom->duration;
    lands.impl
        = int64_t(from.playPercentage() * m_ctx.time(from.defaultDuration()).impl)
          % length.impl;
  }
  if(lands != ossia::time_value{})
    comp->second->aboutToSeek(lands);
  if(opt.fade > TimeVal::zero())
    comp->second->prepareFade();
  in_exec([proc, itv = comp->second->OSSIAInterval(), legato, after, q,
           at = opt.at ? std::optional{m_ctx.time(*opt.at)} : std::nullopt,
           from = m_ctx.time(opt.from), host = hostChildren(), fade = m_ctx.time(opt.fade)] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    // Asked of a scenario that does not play, and that this does not start:
    // it would wait there and start with the scenario, whenever that is.
    if(host ? !host->start() : !proc->running())
      return;
    if(after)
      proc->request_start_interval_after(*itv, *after, from);
    else if(at)
      proc->request_start_interval_at(*itv, *at, from, legato.get());
    else
      proc->request_start_interval(*itv, q, from, legato.get());
    if(fade > ossia::time_value{})
      proc->set_request_fade(*itv, fade);
  });
  followRequests(itv.id());
}

void ScenarioComponentBase::stopInterval(
    const Scenario::IntervalModel& itv, const StopOptions& opt)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto comp = m_ossia_intervals.find(itv.id());
  auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
  if(comp == m_ossia_intervals.end() || !proc || !comp->second->OSSIAInterval())
    return;
  const double q = opt.quantization >= 0. ? opt.quantization
                                         : Scenario::launchQuantization(itv);
  const auto mode = opt.mode == StopMode::Finish    ? ossia::interval_stop_mode::finish
                    : opt.mode == StopMode::LoopEnd ? ossia::interval_stop_mode::loop_end
                                                    : ossia::interval_stop_mode::stop;
  if(opt.fade > TimeVal::zero())
    comp->second->prepareFade();
  in_exec([proc, itv = comp->second->OSSIAInterval(), q, mode,
           at = opt.at ? std::optional{m_ctx.time(*opt.at)} : std::nullopt,
           fade = m_ctx.time(opt.fade)] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(at)
      proc->request_stop_interval_at(*itv, *at, mode);
    else
      proc->request_stop_interval(*itv, q, mode);
    if(fade > ossia::time_value{})
      proc->set_request_fade(*itv, fade);
  });
  followRequests(itv.id());
}

void ScenarioComponentBase::cancelInterval(const Scenario::IntervalModel& itv)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto comp = m_ossia_intervals.find(itv.id());
  auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
  if(comp == m_ossia_intervals.end() || !proc || !comp->second->OSSIAInterval())
    return;
  in_exec([proc, itv = comp->second->OSSIAInterval()] {
    proc->cancel_interval_requests(*itv);
  });
}

void ScenarioComponentBase::followRequests(const Id<Scenario::IntervalModel>& id)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(const auto [it, added] = m_followed.emplace(id, false); added)
    askRequests(id);
  else
    it->second = true;
}

void ScenarioComponentBase::askRequests(const Id<Scenario::IntervalModel>& id)
{
  // Not at once: a request without quantization is carried out in the next
  // tick and does not wait.
  QTimer::singleShot(30, this, [this, id] {
    const auto comp = m_ossia_intervals.find(id);
    auto proc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
    if(comp == m_ossia_intervals.end() || !proc || !comp->second->OSSIAInterval()
       || !m_followed.contains(id))
    {
      m_followed.erase(id);
      return;
    }
    in_exec([proc, itv = comp->second->OSSIAInterval(), id, qed = weak_edit,
             self = std::weak_ptr{
                 std::dynamic_pointer_cast<ScenarioComponentBase>(shared_from_this())}] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto q = qed.lock())
        q->enqueue([self, id, start = proc->start_pending(*itv),
                    stop = proc->stop_pending(*itv)] {
          if(auto sc = self.lock())
            sc->requestsWait(id, start, stop);
        });
    });
  });
}

void ScenarioComponentBase::forgetRequests()
{
  const auto followed = std::exchange(m_followed, {});
  for(const auto& [id, again] : followed)
    if(auto itv = process().intervals.find(id); itv != process().intervals.end())
      (*itv).setWaiting(false, false);
}

void ScenarioComponentBase::requestsWait(
    const Id<Scenario::IntervalModel>& id, bool start, bool stop)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto it = m_followed.find(id);
  if(it == m_followed.end())
    return;
  const auto model = process().intervals.find(id);
  if(model == process().intervals.end())
  {
    m_followed.erase(it);
    return;
  }
  (*model).setWaiting(start, stop);
  if(start || stop || std::exchange(it->second, false))
    askRequests(id);
  else
    m_followed.erase(it);
}

ScenarioComponent::ScenarioComponent(
    Scenario::ProcessModel& proc, const Context& ctx, QObject* parent)
    : ScenarioComponentHierarchy{score::lazy_init_t{}, proc, ctx, parent}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
}

void ScenarioComponent::lazy_init()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // set-up the ports
  const Context& ctx = system();
  auto ossia_sc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);

  ScenarioComponentHierarchy::init();

  if(auto fact = ctx.doc.app.interfaces<Scenario::CSPCoherencyCheckerList>().get())
  {
    m_checker = fact->make(process(), ctx.doc.app, m_properties);
    if(m_checker)
    {
      m_properties.timesyncs[Id<Scenario::TimeSyncModel>(0)].date = 0;
      m_checker->computeDisplacement(m_pastTn, m_properties);
    }
  }

  new ForwardedPorts{process(), process().forwardedPorts(), node, ctx, this};

  // Exclusive wins over exclusive groups when both are set.
  const auto mode = [this] {
    return process().exclusive() ? ossia::scenario_execution_mode::exclusive
           : process().exclusiveGroups()
               ? ossia::scenario_execution_mode::exclusive_groups
               : ossia::scenario_execution_mode::parallel;
  };
  ossia_sc->set_execution_mode(mode());
  const auto update_mode = [this, mode, ossia_sc = std::weak_ptr(ossia_sc)] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    in_exec([ossia_sc, m = mode()] {
      if(auto sc = ossia_sc.lock())
        sc->set_execution_mode(m);
    });
  };
  connect(&process(), &Scenario::ProcessModel::exclusiveChanged, this, update_mode);

  // Not yet ticked: set before the scenario reaches the execution thread.
  ossia_sc->on_interval_event
      = [qed = weak_edit, self = std::weak_ptr{std::dynamic_pointer_cast<ScenarioComponentBase>(
                              shared_from_this())}](const ossia::scenario_execution_event& e) {
    if(auto q = qed.lock())
      q->enqueue([self, itv = e.interval, kind = int(e.kind), runs = e.runs, seq = e.seq] {
        if(auto sc = self.lock())
          sc->intervalEvent(itv, kind, runs, seq);
      });
  };
  connect(&process(), &Scenario::ProcessModel::exclusiveGroupsChanged, this, update_mode);

  /* TODO reinstate settings
  if (ctx.doc.app.settings<Settings::Model>().getScoreOrder())
  {
    std::vector<ossia::edge_ptr> edges_to_add;
    edges_to_add.reserve(m_ossia_intervals.size() * 2);

    for (auto& state : m_ossia_states)
    {
      // Add link between previous interval and state & first state process
      // And between state's last process and interval's first process
      auto& state_model = state.second->state();
      auto prev = state_model.previousInterval();
      auto next = state_model.nextInterval();
      auto& state_procs = state.second->processes();
      std::shared_ptr<ossia::graph_node> state_first_node, state_last_node;

      if (state.second->node())
      {
        state_first_node = state.second->node();

        if (state_procs.empty())
          state_last_node = state.second->node();
      }

      if (!state_procs.empty())
      {
        if (!state_first_node)
        {
          state_first_node
              = state_procs.at(state_model.stateProcesses.begin()->id())
                    ->OSSIAProcess()
                    .node;
        }

        state_last_node
            = state_procs.at(state_model.stateProcesses.rbegin()->id())
                  ->OSSIAProcess()
                  .node;
      }

      if (!state_first_node || !state_last_node)
        continue;

      if (prev)
      {
        auto prev_itv = m_ossia_intervals.at(*prev);
        SCORE_ASSERT(prev_itv->OSSIAInterval()->node);

        edges_to_add.push_back(ossia::make_edge(
            ossia::dependency_connection{}, ossia::outlet_ptr{},
            ossia::inlet_ptr{}, prev_itv->OSSIAInterval()->node,
            state_first_node));
      }

      if (next)
      {
        auto next_itv = m_ossia_intervals.at(*next);
        SCORE_ASSERT(next_itv->OSSIAInterval()->node);
        if (!next_itv->processes().empty())
        {
          auto proc = next_itv->processes().at(
              next_itv->interval().processes.begin()->id());
          if (auto ossia_proc = proc->OSSIAProcessPtr())
          {
            if (auto node = ossia_proc->node)
            {
              edges_to_add.push_back(ossia::make_edge(
                  ossia::dependency_connection{}, ossia::outlet_ptr{},
                  ossia::inlet_ptr{}, state_last_node, node));
            }
          }
        }
        else
        {
          edges_to_add.push_back(ossia::make_edge(
              ossia::dependency_connection{}, ossia::outlet_ptr{},
              ossia::inlet_ptr{}, state_last_node,
              next_itv->OSSIAInterval()->node));
        }
      }
    }

    std::weak_ptr<ossia::graph_interface> g_weak = ctx.execGraph;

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
  */
}

void ScenarioComponent::cleanup()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  forgetRequests();
  clear();
  ProcessComponent::cleanup();
}

void ScenarioComponentBase::stop()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(const auto& itv : m_ossia_intervals)
  {
    itv.second->stop();
  }
  m_executingIntervals.clear();
  forgetRequests();
  ProcessComponent::stop();
}

std::function<void()>
ScenarioComponentBase::removing(const Scenario::IntervalModel& e, IntervalComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto it = m_ossia_intervals.find(e.id());
  if(it != m_ossia_intervals.end())
  {
    std::shared_ptr<ossia::scenario> proc
        = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);

    std::shared_ptr<ossia::time_event> start_ev, end_ev;
    auto start_ev_it
        = m_ossia_timeevents.find(Scenario::startEvent(e, this->process()).id());
    if(start_ev_it != m_ossia_timeevents.end())
      start_ev = start_ev_it->second->OSSIAEvent();
    auto end_ev_it
        = m_ossia_timeevents.find(Scenario::endEvent(e, this->process()).id());
    if(end_ev_it != m_ossia_timeevents.end())
      end_ev = end_ev_it->second->OSSIAEvent();

    std::shared_ptr<Place> place;
    if(m_replacing)
    {
      auto& p = m_places[e.id()];
      if(!p)
        p = std::make_shared<Place>();
      place = p;
    }
    else
    {
      m_places.erase(e.id());
    }

    m_ctx.executionQueue.enqueue(
        [proc, cstr = c.OSSIAInterval(), start_ev, end_ev, place = std::move(place)] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(cstr)
      {
        // One that was only asked to start keeps the date it was asked at.
        if(place)
        {
          if(cstr->running())
            *place = {cstr->get_date(), proc->last_date(), true};
          else if(!proc->start_pending(*cstr))
            *place = {.seen = proc->last_date()};
        }

        if(start_ev)
        {
          auto& next = start_ev->next_time_intervals();
          auto next_it = ossia::find(next, cstr);
          if(next_it != next.end())
            next.erase(next_it);
        }

        if(end_ev)
        {
          auto& prev = end_ev->previous_time_intervals();
          auto prev_it = ossia::find(prev, cstr);
          if(prev_it != prev.end())
            prev.erase(prev_it);
        }

        proc->remove_time_interval(cstr);
      }
    });

    c.cleanup(it->second);

    return [this, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_ossia_intervals.erase(id);
      m_intervalRuns.erase(id);
    };
  }
  return {};
}

std::function<void()>
ScenarioComponentBase::removing(const Scenario::TimeSyncModel& e, TimeSyncComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // FIXME this will certainly break stuff WRT member variables, coherency
  // checker, etc.
  auto it = m_ossia_timesyncs.find(e.id());
  if(it != m_ossia_timesyncs.end())
  {
    if(e.id() != Scenario::startId<Scenario::TimeSyncModel>())
    {
      std::shared_ptr<ossia::scenario> proc
          = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
      in_exec([proc, tn = c.OSSIATimeSync()] {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        proc->remove_time_sync(tn);
      });
    }
    it->second->cleanup(it->second);

    return [this, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_ossia_timesyncs.erase(id);
    };
  }
  return {};
}

std::function<void()>
ScenarioComponentBase::removing(const Scenario::EventModel& e, EventComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // FIXME this should never be called from the audio thread
  auto ev_it = m_ossia_timeevents.find(e.id());
  if(ev_it != m_ossia_timeevents.end())
  {
    // Timesync still exists
    auto tn_it = m_ossia_timesyncs.find(e.timeSync());
    if(tn_it != m_ossia_timesyncs.end() && tn_it->second)
    {
      if(auto tn = tn_it->second->OSSIATimeSync())
      {
        auto weak_tn = std::weak_ptr{tn};
        auto weak_ev = std::weak_ptr{c.OSSIAEvent()};

        m_ctx.executionQueue.enqueue([weak_tn, weak_ev] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
          if(auto e = weak_ev.lock())
          {
            if(auto t = weak_tn.lock())
              t->remove(e);
            e->cleanup();
          }
        });

        c.cleanup(ev_it->second);
        return [this, id = e.id()] { m_ossia_timeevents.erase(id); };
      }
    }

    // Timesync does not exist anymore:
    m_ctx.executionQueue.enqueue([ev = c.OSSIAEvent()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      ev->cleanup();
    });
    c.cleanup(ev_it->second);
    return [this, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_ossia_timeevents.erase(id);
    };
  }
  return {};
}

std::function<void()>
ScenarioComponentBase::removing(const Scenario::StateModel& e, StateComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto it = m_ossia_states.find(e.id());
  if(it != m_ossia_states.end())
  {
    c.onDelete();
    return [this, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_ossia_states.erase(id);
    };
  }
  return {};
}

static void ScenarioIntervalCallback(bool, ossia::time_value) { }

template <>
IntervalComponent*
ScenarioComponentBase::make<IntervalComponent, Scenario::IntervalModel>(
    Scenario::IntervalModel& cst)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  std::shared_ptr<ossia::scenario> proc
      = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);

  // Create the mapping object
  std::shared_ptr<IntervalComponent> elt
      = std::make_shared<IntervalComponent>(cst, proc, m_ctx, this);
  m_ossia_intervals.insert({cst.id(), elt});
  if(m_replacing)
    m_replaced.push_back(cst.id());

  // Find the elements related to this interval.
  auto& te = m_ossia_timeevents;

  SCORE_ASSERT(te.find(process().state(cst.startState()).eventId()) != te.end());
  SCORE_ASSERT(te.find(process().state(cst.endState()).eventId()) != te.end());
  auto ossia_sev = te.at(process().state(cst.startState()).eventId());
  auto ossia_eev = te.at(process().state(cst.endState()).eventId());

  // Create the time_interval
  auto dur = elt->makeDurations();
  auto ossia_cst = std::make_shared<ossia::time_interval>(
      smallfun::function<void(bool, ossia::time_value), 32>{&ScenarioIntervalCallback},
      *ossia_sev->OSSIAEvent(), *ossia_eev->OSSIAEvent(), dur.defaultDuration,
      dur.minDuration, dur.maxDuration);

  ossia_cst->node->prepare(*m_ctx.execState);

  elt->onSetup(elt, ossia_cst, dur);

  const bool prop = cst.graphal() ? false : cst.outlet->propagate();
  in_exec([g = system().execGraph, proc, ossia_sev, ossia_eev, ossia_cst, prop,
           order = stackingOrder(cst)] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(auto sev = ossia_sev->OSSIAEvent())
      sev->next_time_intervals().push_back(ossia_cst);
    if(auto eev = ossia_eev->OSSIAEvent())
      eev->previous_time_intervals().push_back(ossia_cst);

    proc->add_time_interval(ossia_cst);

    auto node = std::static_pointer_cast<ossia::nodes::forward_node>(ossia_cst->node);
    auto parent = std::static_pointer_cast<ossia::nodes::forward_node>(proc->node);
    ossia::nodes::set_forward_parent(*g, node, parent, order);
    if(prop)
      ossia::nodes::connect_forward(*g, node, node->audio_out, parent);
  });
  return elt.get();
}

template <>
StateComponent* ScenarioComponentBase::make<StateComponent, Scenario::StateModel>(
    Scenario::StateModel& st)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto& events = m_ossia_timeevents;
  SCORE_ASSERT(events.find(st.eventId()) != events.end());
  auto ossia_ev = events.at(st.eventId());

  auto elt = std::make_shared<StateComponent>(st, ossia_ev->OSSIAEvent(), m_ctx, this);

  m_ossia_states.insert({st.id(), elt});

  connect(
      &st, &Scenario::StateModel::eventChanged, this,
      [this, &st](const Id<Scenario::EventModel>&, const Id<Scenario::EventModel>& to) {
    moveState(st, to);
  });

  return elt.get();
}

namespace
{
//! Made and freed off the audio thread
struct StateMove
{
  std::shared_ptr<ossia::scenario> scenario;
  std::shared_ptr<ossia::time_event> from, to;
  std::vector<std::shared_ptr<ossia::time_process>> processes;
  std::shared_ptr<ossia::time_interval> previous, next;
  std::optional<ossia::time_event::storage> storage;

  //! Returns true if the previous interval was playing towards an event that
  //! has already happened: it stops
  bool operator()()
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(storage)
      to->exchange_storage(*storage);

    for(auto& proc : processes)
    {
      from->remove_time_process(proc.get());
      to->add_time_process(std::move(proc));
    }
    if(next)
      next->set_start_event(*to);
    if(!previous)
      return false;

    previous->set_end_event(*to);
    const auto happened = [](const ossia::time_event& ev) {
      return (ev.get_status() & ossia::time_event::status::HAPPENED) != 0;
    };
    if(!previous->running() || !happened(*to) || happened(*from))
      return false;
    scenario->request_stop_interval(*previous, 0.);
    return true;
  }
};
}

void ScenarioComponentBase::moveState(
    const Scenario::StateModel& st, const Id<Scenario::EventModel>& to)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto state_it = m_ossia_states.find(st.id());
  const auto event_it = m_ossia_timeevents.find(to);
  if(state_it == m_ossia_states.end() || event_it == m_ossia_timeevents.end())
    return;

  auto& state = *state_it->second;
  auto& event = *event_it->second;
  if(!state.OSSIAEvent() || !event.OSSIAEvent()
     || state.OSSIAEvent() == event.OSSIAEvent())
    return;

  const auto interval = [this](const OptionalId<Scenario::IntervalModel>& id) {
    if(id)
      if(auto it = m_ossia_intervals.find(*id); it != m_ossia_intervals.end())
        return it->second->OSSIAInterval();
    return std::shared_ptr<ossia::time_interval>{};
  };

  auto move = std::make_unique<StateMove>(StateMove{
      .scenario = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process),
      .from = state.OSSIAEvent(),
      .to = event.OSSIAEvent(),
      .processes = state.timeProcesses(),
      .previous = interval(st.previousInterval()),
      .next = interval(st.nextInterval()),
      .storage = {}});

  // With the state that moves, whether the event lists it already or not
  std::size_t processes = move->processes.size();
  std::size_t intervals = 1;
  if(const auto* model = event.scoreEvent())
  {
    intervals += model->states().size();
    for(const auto& id : model->states())
      if(auto it = process().states.find(id); it != process().states.end())
        processes += 1 + it->stateProcesses.size();
  }
  move->storage = event.storageFor(processes, intervals);
  state.setOSSIAEvent(move->to);

  std::weak_ptr<ScenarioComponentBase> self
      = std::dynamic_pointer_cast<ScenarioComponentBase>(shared_from_this());
  in_exec([move = std::move(move), gcq = weak_gc, edq = weak_edit, self,
           previous = st.previousInterval()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if((*move)())
      if(auto q = edq.lock())
        q->enqueue([self, id = *previous] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          if(auto sc = self.lock())
            sc->stopIntervalExecution(id);
        });
    if(auto q = gcq.lock())
      q->enqueue(gc(std::move(move)));
  });
}

template <>
EventComponent* ScenarioComponentBase::make<EventComponent, Scenario::EventModel>(
    Scenario::EventModel& ev)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // Create the component
  auto elt = std::make_shared<EventComponent>(ev, m_ctx, this);
  m_ossia_timeevents.insert({ev.id(), elt});

  // Find the parent time sync for the new event
  auto& nodes = m_ossia_timesyncs;
  SCORE_ASSERT(nodes.find(ev.timeSync()) != nodes.end());
  auto tn = nodes.at(ev.timeSync());

  // Create the event
  std::weak_ptr<EventComponent> weak_ev = elt;

  std::weak_ptr<ScenarioComponentBase> thisP
      = std::dynamic_pointer_cast<ScenarioComponentBase>(shared_from_this());
  auto ev_cb = [qed_ptr = weak_edit, weak_ev, thisP](ossia::time_event::status st) {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    if(auto elt = weak_ev.lock())
    {
      if(auto sc = thisP.lock())
      {
        if(auto q = qed_ptr.lock())
          q->enqueue([sc, elt, st] {
            OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
            sc->sig_eventCallback(sc, elt, st);
          });
      }
    }
  };
  auto ossia_ev = std::make_shared<ossia::time_event>(
      std::move(ev_cb), *tn->OSSIATimeSync(), ossia::expression_ptr{});

  elt->onSetup(
      ossia_ev, elt->makeExpression(),
      (ossia::time_event::offset_behavior)(ev.offsetBehavior()));

  connect(
      &ev, &Scenario::EventModel::timeSyncChanged, this,
      [this, ossia_ev](
          const Id<Scenario::TimeSyncModel>& old_ts_id,
          const Id<Scenario::TimeSyncModel>& new_ts_id) {
    auto old_ts = m_ossia_timesyncs.at(old_ts_id);
    auto new_ts = m_ossia_timesyncs.at(new_ts_id);
    SCORE_ASSERT(old_ts);
    SCORE_ASSERT(new_ts);
    SCORE_ASSERT(old_ts->OSSIATimeSync());
    SCORE_ASSERT(new_ts->OSSIATimeSync());

    m_ctx.executionQueue.enqueue(
        [old_t = old_ts->OSSIATimeSync(), new_t = new_ts->OSSIATimeSync(), ossia_ev] {
      old_t->remove(ossia_ev);
      new_t->insert(new_t->get_time_events().end(), ossia_ev);
      ossia_ev->set_time_sync(*new_t);
    });
      });

  // The event is inserted in the API edition thread
  m_ctx.executionQueue.enqueue([event = ossia_ev, time_sync = tn->OSSIATimeSync()] {
    SCORE_ASSERT(event);
    SCORE_ASSERT(time_sync);
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    time_sync->insert(time_sync->get_time_events().begin(), event);
  });

  return elt.get();
}

template <>
TimeSyncComponent*
ScenarioComponentBase::make<TimeSyncComponent, Scenario::TimeSyncModel>(
    Scenario::TimeSyncModel& tn)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // Create the object
  auto elt = std::make_shared<TimeSyncComponent>(tn, m_ctx, this);
  m_ossia_timesyncs.insert({tn.id(), elt});

  bool must_add = false;
  // The OSSIA API already creates the start time sync so we must use it if
  // available
  std::shared_ptr<ossia::time_sync> ossia_tn;
  if(tn.id() == Scenario::startId<Scenario::TimeSyncModel>())
  {
    ossia_tn = OSSIAProcess().get_start_time_sync();
  }
  else
  {
    ossia_tn = std::make_shared<ossia::time_sync>();
    must_add = true;
  }

  // Setup the object
  elt->onSetup(ossia_tn, elt->makeTrigger());

  // Changing the running API structures
  if(must_add)
  {
    auto ossia_sc = std::dynamic_pointer_cast<ossia::scenario>(m_ossia_process);
    m_ctx.executionQueue.enqueue([ossia_sc, ossia_tn] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      ossia_sc->add_time_sync(ossia_tn);
    });
    /*
    if(Scenario::previousIntervals(tn, process()).empty())
    {
      if(!tn.active())
      {
        auto ghost_end = std::make_shared<ossia::time_event>(
              ossia::time_event::exec_callback{},
              *ossia_tn,
              ossia::expressions::make_expression_true());

        auto duration = m_ctx.time(tn.date());
        auto ghost_itv = std::make_shared<ossia::time_interval>(
              ossia::time_interval::exec_callback{},
              *m_ghost_start, *ghost_end
              , duration, duration, duration);

        // todo on interval added
        // todo on TS moved
        // todo on TS removed
        ossia_tn->insert(ossia_tn->get_time_events().end(), ghost_end);
        m_ctx.executionQueue.enqueue(
              [ossia_sc, ghost_itv, ghost_start=m_ghost_start, ghost_end] {

          ghost_start->next_time_intervals().push_back(ghost_itv);
          ghost_end->previous_time_intervals().push_back(ghost_itv);

          ossia_sc->add_time_interval(ghost_itv);
        });
      }
    }
    */
  }

  return elt.get();
}

void ScenarioComponentBase::startIntervalExecution(const Id<Scenario::IntervalModel>& id)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto& cst = process().intervals.at(id);
  m_executingIntervals.insert(std::make_pair(cst.id(), &cst));

  auto it = m_ossia_intervals.find(id);
  if(it != m_ossia_intervals.end())
    it->second->executionStarted();

  cst.setExecutionState(Scenario::IntervalExecutionState::Enabled);
}

void ScenarioComponentBase::disableIntervalExecution(
    const Id<Scenario::IntervalModel>& id)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto& cst = process().intervals.at(id);
  cst.setExecutionState(Scenario::IntervalExecutionState::Disabled);
}

void ScenarioComponentBase::stopIntervalExecution(const Id<Scenario::IntervalModel>& id)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_executingIntervals.erase(id);
  auto it = m_ossia_intervals.find(id);
  if(it != m_ossia_intervals.end())
    it->second->executionStopped();
}

void ScenarioComponentBase::intervalEvent(
    const ossia::time_interval* itv, int kind, int64_t runs, uint64_t seq)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(auto& [id, comp] : m_ossia_intervals)
  {
    if(comp->OSSIAInterval().get() != itv)
      continue;
    auto& model = process().intervals.at(id);
    // The queue the events cross keeps the order of each thread, not the
    // order between threads: an event older than what the interval already
    // shows only counts for its runs.
    auto& count = m_intervalRuns[id];
    const bool late = seq < count.lastEvent;
    if(!late)
      count.lastEvent = seq;
    switch(kind)
    {
      case ossia::scenario_execution_event::started:
      case ossia::scenario_execution_event::looped:
        if(!late && runs <= count.engine)
          count.before += count.engine;
        if(!late || runs > count.engine)
        {
          count.engine = runs;
          model.setRunCount(count.before + runs);
        }
        if(!late)
          startIntervalExecution(id);
        break;
      default:
        if(!late)
          stopIntervalExecution(id);
        break;
    }
    return;
  }
}

std::shared_ptr<const HostChain> ScenarioComponentBase::hostChildren() const
{
  return hostChain(process());
}

void ScenarioComponentBase::eventCallback(
    std::weak_ptr<ScenarioComponentBase> self, std::shared_ptr<EventComponent> ev,
    ossia::time_event::status newStatus)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto p = self.lock();
  if(!p)
    return;
  auto the_event = const_cast<Scenario::EventModel*>(ev->scoreEvent());
  if(!the_event)
    return;

  the_event->setStatus(static_cast<Scenario::ExecutionStatus>(newStatus), process());

  for(auto& state : the_event->states())
  {
    auto& score_state = process().states.at(state);

    if(auto& c = score_state.previousInterval())
    {
      m_properties.intervals[*c].status
          = static_cast<Scenario::ExecutionStatus>(newStatus);
    }

    switch(newStatus)
    {
      case ossia::time_event::status::NONE:
        break;
      case ossia::time_event::status::PENDING:
        break;
      case ossia::time_event::status::HAPPENED:
        // The intervals it ends and starts follow intervalEvent: this
        // arrives later, after what may have stopped them since.
        break;

      case ossia::time_event::status::DISPOSED: {
        // TODO disable the intervals graphically
        if(score_state.nextInterval())
        {
          disableIntervalExecution(*score_state.nextInterval());
        }
        break;
      }
      default:
        SCORE_TODO;
        break;
    }
  }
}
}
