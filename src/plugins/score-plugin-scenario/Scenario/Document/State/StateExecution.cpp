// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/editor/scenario/time_event.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QDebug>

namespace Execution
{
StateComponentBase::StateComponentBase(
    const Scenario::StateModel& element, std::shared_ptr<ossia::time_event> ev,
    const Execution::Context& ctx, QObject* parent)
    : Execution::Component{ctx, "Executor::State", nullptr}
    , m_model{&element}
    , m_ev{std::move(ev)}
    , m_execState{ctx.execState}
    , m_node{ossia::make_node<ossia::nodes::state_writer>(
          *ctx.execState,
          Engine::score_to_ossia::state(
              element, *ctx.execState, Engine::score_to_ossia::StatePlay::Execution))}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_process = std::make_shared<ossia::node_process>(m_node);
  // Together: an event that happens in between would send it a buffer late
  Transaction commands{system()};
  system().setup.register_node({}, {}, m_node, commands);
  if(ctx.created)
    commands.push_back([ev = m_ev, proc = m_process] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      ev->add_time_process(proc);
    });
  else // Nothing plays yet: does not have to allocate in the first tick
    m_ev->add_time_process(m_process);
  commands.run_all();

  // Each conversion is of the whole state: the changes made together, e.g.
  // thousands of processes added to the interval this state starts, are
  // converted once, when the command that makes them is done (or undone,
  // redone), else at the next pass of the event loop. Until then the node
  // plays the state it had, never a part of the changes.
  auto rebuild = [this] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(std::exchange(m_rebuildPending, true))
      return;
    QMetaObject::invokeMethod(this, [this] { flushRebuild(); }, Qt::QueuedConnection);
  };
  connect(
      &ctx.doc.document.commandStack(), &score::CommandStack::stackChanged, this,
      [this] { flushRebuild(); });
  connect(&element, &Scenario::StateModel::sig_statesUpdated, this, rebuild);
  // Addresses that start or stop resolving, e.g. a control published while playing
  if(auto tree = ctx.doc.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(
        tree, &LocalTree::ScriptableTreeBase::referencesChanged, this,
        [this, rebuild](QObject* referrer) {
      if(!referrer || referrer == m_model.data())
        rebuild();
    });
}

void StateComponentBase::flushRebuild()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(std::exchange(m_rebuildPending, false))
    rebuildNow();
}

void StateComponentBase::rebuildNow()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_model || !m_node)
    return;
  if(auto dl = m_execState.lock())
  {
    in_exec(
        [n = m_node,
         x = Engine::score_to_ossia::state(
             *m_model, *dl, Engine::score_to_ossia::StatePlay::Execution),
         dl]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      // The previous state goes with this command, freed off the audio thread
      using std::swap;
      swap(n->data, x);
    });
  }
}

void StateComponentBase::onDelete() const
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_node)
  {
    Transaction commands{system()};
    if(m_ev)
    {
      commands.push_back([ev = m_ev, proc = m_process, gcq = weak_gc]() mutable {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
        ev->remove_time_process(proc.get());
        if(auto gc_queue = gcq.lock())
          gc_queue->enqueue(gc(std::move(proc)));
      });
    }
    system().setup.unregister_node({}, {}, m_node, commands);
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
        oproc->node->set_logging(proc.selection.get());

      std::weak_ptr<ossia::time_process> oproc_weak = oproc;
      std::weak_ptr<ossia::graph_interface> g_weak = plug->system().execGraph;

      if(ctx.created)
        in_exec([cst = m_ev, oproc_weak, g_weak] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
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

  clear();
  m_processes.clear();
  m_ev.reset();
  m_process.reset();
  m_node.reset();
  disconnect();
}
}
