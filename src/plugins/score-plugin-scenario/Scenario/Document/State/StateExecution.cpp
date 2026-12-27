// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/model/ComponentUtils.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/editor/scenario/time_event.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QDebug>

#include <bit>

namespace Execution
{
StateComponentBase::StateComponentBase(
    const Scenario::StateModel& element, std::shared_ptr<ossia::time_event> ev,
    const Execution::Context& ctx, QObject* parent)
    : Execution::Component{ctx, "Executor::State", nullptr}
    , m_model{&element}
    , m_ev{std::move(ev)}
    , m_sender{ctx, [m = m_model] {
  return m ? Engine::score_to_ossia::messages(
                 *m, Engine::score_to_ossia::StatePlay::Execution)
           : std::vector<State::Message>{};
}}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  // Together: an event that happens in between would send it a buffer late
  Transaction commands{system()};
  m_sender.registerNode(commands);
  if(ctx.created)
    commands.push_back([ev = m_ev, proc = m_sender.process(), room = eventRoom()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(room)
        ev->exchange_storage(*room);
      ev->add_time_process(proc);
    });
  else // Nothing plays yet: does not have to allocate in the first tick
    m_ev->add_time_process(m_sender.process());
  commands.run_all();

  connect(&element, &Scenario::StateModel::sig_statesUpdated, this, [this] {
    m_sender.changed();
  });
  // Addresses that start or stop resolving, e.g. a control published while playing
  if(auto tree = ctx.doc.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(
        tree, &LocalTree::ScriptableTreeBase::referencesChanged, this,
        [this](QObject* referrer) {
      if(!referrer || referrer == m_model.data())
        m_sender.changed();
    });
}

std::unique_ptr<ossia::time_event::storage> StateComponentBase::eventRoom() const
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_model)
    return {};

  // The state may not be in the list of its event yet
  std::size_t processes = 1 + m_model->stateProcesses.size();
  if(auto scenar = qobject_cast<const Scenario::ProcessModel*>(m_model->parent()))
  {
    const auto it = scenar->events.find(m_model->eventId());
    if(it != scenar->events.end())
    {
      for(const auto& id : it->states())
        if(id != m_model->id())
          if(const auto st = scenar->states.find(id); st != scenar->states.end())
            processes += 1 + st->stateProcesses.size();

      if(auto ev = score::findComponent<EventComponent>(it->components()))
      {
        auto room = ev->storageFor(processes, 0);
        if(!room)
          return {};
        return std::make_unique<ossia::time_event::storage>(std::move(*room));
      }
    }
  }
  return std::make_unique<ossia::time_event::storage>(std::bit_ceil(processes), 0);
}

std::vector<std::shared_ptr<ossia::time_process>>
StateComponentBase::timeProcesses() const
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  std::vector<std::shared_ptr<ossia::time_process>> r;
  r.reserve(1 + m_processes.size());
  if(const auto& proc = m_sender.process())
    r.push_back(proc);
  for(const auto& [id, c] : m_processes)
    if(auto proc = c->OSSIAProcessPtr())
      r.push_back(std::move(proc));
  return r;
}

void StateComponentBase::onDelete()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(auto proc = m_sender.process())
  {
    Transaction commands{system()};
    if(m_ev)
      commands.push_back([ev = m_ev, proc = std::move(proc), gcq = weak_gc]() mutable {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        ev->remove_time_process(proc.get());
        if(auto gc_queue = gcq.lock())
          gc_queue->enqueue(gc(std::move(proc)));
      });
    m_sender.cleanup(commands);
    commands.run_all();
  }
}

ProcessComponent*
StateComponentBase::make(ProcessComponentFactory& fac, Process::ProcessModel& proc)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  try
  {
    const Execution::Context& ctx = system();
    auto plug = fac.make(proc, ctx, nullptr);
    if(plug && plug->OSSIAProcessPtr())
    {
      auto oproc = plug->OSSIAProcessPtr();
      m_processes.emplace(proc.id(), plug);

      if(auto& onode = plug->node)
      {
        // Before it is published, see setupNodeStateUpdates below
        if(proc.muted())
          onode->set_mute(true);
        ctx.setup.register_node(proc, onode);
      }
      if(isRestartable(proc))
        plug->setRestartable(true);

      setupNodeStateUpdates(proc, *plug, ctx, this);

      auto cst = m_ev;

      QObject::connect(
          &proc.selection, &Selectable::changed, plug.get(),
          [this, n = oproc->node](bool ok) {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
        in_exec([n, ok] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
          if(n)
            n->set_logging(ok);
        });
      });
      if(oproc->node)
        in_exec([n = oproc->node, ok = proc.selection.get()] { n->set_logging(ok); });

      std::weak_ptr<ossia::time_process> oproc_weak = oproc;
      std::weak_ptr<ossia::graph_interface> g_weak = plug->system().execGraph;

      if(ctx.created)
        in_exec([cst = m_ev, oproc_weak, g_weak, room = eventRoom()] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
          if(room)
            cst->exchange_storage(*room);
          if(auto oproc = oproc_weak.lock())
            if(auto g = g_weak.lock())
            {
              cst->add_time_process(oproc);
            }
        });
      else
        m_ev->add_time_process(oproc);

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
  return nullptr;
}

std::function<void()>
StateComponentBase::removing(const Process::ProcessModel& e, ProcessComponent& c)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto it = m_processes.find(e.id());
  if(it != m_processes.end())
  {
    if(m_ev)
    {
      if(auto time_process = c.OSSIAProcessPtr())
      {
        in_exec([process_component_ptr = std::weak_ptr{it->second}, cstr = m_ev,
                 time_process = std::move(time_process), gcq_ptr = weak_gc]() mutable {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
          cstr->remove_time_process(time_process.get());

          if(auto cc = process_component_ptr.lock())
            if(auto gcq = gcq_ptr.lock())
              gcq->enqueue(gc(std::move(cc), std::move(time_process)));
        });
      }
    }

    c.cleanup();

    return [this, id = e.id()] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
      m_processes.erase(id);
    };
  }

  return {};
}

StateComponent::~StateComponent() { }

void StateComponent::init()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_model)
  {
    init_hierarchy();
  }
}

void StateComponent::cleanup(const std::shared_ptr<StateComponent>& self)
{
  // FIXME this does not match IntervalComponent
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_ev)
  {
    // self has to be kept alive until next tick
    in_exec([self, gcq_ptr = weak_gc] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(gc(self));
    });
  }

  onDelete();

  for(auto& [key, c] : m_processes)
  {
    SCORE_ASSERT(c);
    if(auto time_process = c->OSSIAProcessPtr())
    {
      in_exec([process_component_ptr = std::weak_ptr{c}, cstr = m_ev,
               time_process = std::move(time_process), gcq_ptr = weak_gc]() mutable {
        cstr->remove_time_process(time_process.get());

        if(auto cc = process_component_ptr.lock())
          if(auto gcq = gcq_ptr.lock())
            gcq->enqueue(gc(std::move(cc), std::move(time_process)));
      });
    }
    c->cleanup();
  }

  removeAll();
  clear();
  m_processes.clear();
  m_ev.reset();
  disconnect();
}
}
