#include "ExecTreeBuilder.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/Executor/CPUNode.hpp>
#include <JS/Executor/Component.hpp>
#include <JS/Executor/ControlWrites.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/editor/scenario/scenario.hpp>

#include <QStringBuilder>

namespace JS::Executor
{
struct ExecTreeBuilder::Builder
{
  ExecTreeBuilder& self;
  const Execution::Context& ctx;
  ExecTree& tree;
  ossia::hash_map<const Process::Port*, PortState>& previousPorts;
  ossia::hash_map<const Process::Port*, PortState> ports;
  ossia::hash_map<const Process::ProcessModel*, ProcessWatch>& previousProcesses;
  ossia::hash_map<const Process::ProcessModel*, ProcessWatch> processes;
  std::weak_ptr<Execution::ExecutionCommandQueue> queue;

  int push(
      ExecTreeNode&& n, const IdentifiedObjectAbstract& obj,
      const score::ModelMetadata& md, int parent)
  {
    // The object's path, as score::IDocument::unsafe_path writes it.
    if(parent >= 0 && obj.parent() == tree.nodes[parent].object)
      n.key = tree.nodes[parent].key % obj.objectName() % QLatin1Char('.')
              % QString::number(obj.id_val()) % QLatin1Char('/');
    else
      n.key = score::IDocument::unsafe_path(obj).toString();
    n.object = &obj;
    n.parent = parent;
    n.name = md.getName();
    n.tags = md.getTags();
    n.id = obj.id_val();
    const int index = int(tree.nodes.size());
    tree.byKey.emplace(n.key, index);
    tree.nodes.push_back(std::move(n));
    if(parent >= 0)
      tree.nodes[parent].children.push_back(index);
    return index;
  }

  //! What is kept of a port from the previous tree, or a new slot.
  PortState& state(Process::Port& p)
  {
    auto it = previousPorts.find(&p);
    if(it != previousPorts.end() && it->second.port == &p)
    {
      auto& kept = ports.insert_or_assign(&p, std::move(it->second)).first->second;
      previousPorts.erase(it);
      return kept;
    }
    PortState st;
    st.port = &p;
    st.value = std::make_shared<ossia::value>();
    return ports.insert_or_assign(&p, std::move(st)).first->second;
  }

  ExecTreePort port(Process::Port& p, bool inlet)
  {
    ExecTreePort res;
    res.name = p.name();
    switch(p.type())
    {
      case Process::PortType::Audio:
        res.type = QStringLiteral("audio");
        break;
      case Process::PortType::Midi:
        res.type = QStringLiteral("midi");
        break;
      case Process::PortType::Message:
        res.type = QStringLiteral("value");
        break;
      default:
        res.type = QStringLiteral("other");
        break;
    }
    res.model = &p;

    // The script reads controls changed elsewhere from this copy.
    auto follow = [this, &res, &p](auto* ctl) {
      res.control = true;
      auto& st = state(p);
      if(!st.follow)
      {
        *st.value = ctl->value();
        st.pendingSets = std::make_shared<int>(0);
        st.follow = QObject::connect(
            ctl, &std::remove_pointer_t<decltype(ctl)>::valueChanged, &self,
            [slot = st.value, pending = st.pendingSets,
             q = queue](const ossia::value& v) {
          if(auto queue = q.lock())
            queue->enqueue([slot, pending, v] {
              if(*pending == 0)
                *slot = v;
            });
        });
      }
      res.value = st.value;
      res.pendingSets = st.pendingSets;
    };
    if(inlet)
    {
      if(auto ctl = qobject_cast<Process::ControlInlet*>(&p))
      {
        follow(ctl);
        res.event = qobject_cast<Process::ImpulseButton*>(ctl)
                    || qobject_cast<Process::Button*>(ctl);
        res.changesPorts = ctl->changesPorts;
        tree.controls++;
      }
    }
    else
    {
      if(auto ctl = qobject_cast<Process::ControlOutlet*>(&p))
        follow(ctl);
      else if(p.type() == Process::PortType::Message)
        res.value = state(p).value;
      if(auto it = ctx.setup.outlets.find(static_cast<Process::Outlet*>(&p));
         it != ctx.setup.outlets.end())
        res.outlet = it->second.second;
    }
    return res;
  }

  void watch(Process::ProcessModel& proc, Execution::ProcessComponent* comp)
  {
    ProcessWatch w;
    if(auto it = previousProcesses.find(&proc);
       it != previousProcesses.end() && it->second.process == &proc)
    {
      w = std::move(it->second);
      previousProcesses.erase(it);
    }
    else
    {
      w.process = &proc;
      w.inlets = QObject::connect(
          &proc, &Process::ProcessModel::inletsChanged, &self, [b = &self] {
        b->schedule();
      });
      w.outlets = QObject::connect(
          &proc, &Process::ProcessModel::outletsChanged, &self, [b = &self] {
        b->schedule();
      });
    }
    if(w.component != comp)
    {
      QObject::disconnect(w.node);
      QObject::disconnect(w.ports);
      w.component = comp;
      if(comp)
      {
        w.node = QObject::connect(
            comp, &Execution::ProcessComponent::nodeChanged, &self, [b = &self] {
          b->schedule();
        });
        w.ports = QObject::connect(
            comp, &Execution::ProcessComponent::portsReplaced, &self, [b = &self] {
          b->schedule();
        });
      }
    }
    processes.insert_or_assign(&proc, std::move(w));
  }

  void interval(Scenario::IntervalModel& itv, int parent, bool root)
  {
    ExecTreeNode n;
    n.cls = ExecTreeNode::Interval;
    n.kind = QStringLiteral("Interval");
    n.root = root;
    n.quantization = Scenario::launchQuantization(itv);
    if(auto comp = score::findComponent<Execution::IntervalComponent>(itv.components()))
      n.interval = comp->OSSIAInterval();
    const int index = push(std::move(n), itv, itv.metadata(), parent);
    for(auto& p : itv.processes)
    {
      const int child = process(p, index);
      tree.nodes[index].contentDuration
          = std::max(tree.nodes[index].contentDuration, tree.nodes[child].contentDuration);
    }
  }

  void state(Scenario::StateModel& st, int parent)
  {
    ExecTreeNode n;
    n.cls = ExecTreeNode::State;
    n.kind = QStringLiteral("State");
    const int index = push(std::move(n), st, st.metadata(), parent);
    for(auto& p : st.stateProcesses)
      process(p, index);
  }

  int process(Process::ProcessModel& proc, int parent)
  {
    ExecTreeNode n;
    n.cls = ExecTreeNode::Process;
    n.contentDuration = proc.contentDuration().msec();
    auto scenar = qobject_cast<Scenario::ProcessModel*>(&proc);
    n.kind = scenar ? QStringLiteral("Scenario") : proc.prettyShortName();

    auto comp = score::findComponent<Execution::ProcessComponent>(proc.components());
    watch(proc, comp);
    if(comp)
    {
      n.process = comp->OSSIAProcessPtr();
      n.node = comp->node;
      if(auto h = dynamic_cast<ossia::hosting_node_process*>(n.process.get()))
        n.hosted = &h->children;
      else if(auto g = dynamic_cast<ossia::node_graph_process*>(n.process.get()))
        n.hosted = &g->children;
      if(scenar)
      {
        n.scenario = std::dynamic_pointer_cast<ossia::scenario>(n.process);
        if(auto sc = dynamic_cast<Execution::ScenarioComponentBase*>(comp))
        {
          for(auto& sync : scenar->timeSyncs)
          {
            auto it = sc->timeSyncs().find(sync.id());
            n.syncs.push_back(
                {.name = sync.metadata().getName(),
                 .sync = it != sc->timeSyncs().end() && it->second
                             ? it->second->OSSIATimeSync()
                             : nullptr,
                 .id = sync.id().val(),
                 .trigger = sync.active()});
          }
        }
      }
    }
    for(auto p : proc.inlets())
      n.inlets.push_back(port(*p, true));
    for(auto p : proc.outlets())
      n.outlets.push_back(port(*p, false));

    const int index = push(std::move(n), proc, proc.metadata(), parent);
    if(tree.nodes[index].scenario)
      tree.scenarios.push_back(index);

    if(scenar)
    {
      for(auto& itv : scenar->intervals)
        interval(itv, index, false);
      for(auto& st : scenar->states)
        state(st, index);
    }
    else if(auto host = proc.asHost())
    {
      for(auto& child : host->childProcesses())
        process(child, index);
    }
    else
    {
      // Processes holding intervals of their own (Loop...)
      for(auto itv :
          proc.findChildren<Scenario::IntervalModel*>(QString{}, Qt::FindDirectChildrenOnly))
        interval(*itv, index, false);
      for(auto st : proc.findChildren<Scenario::StateModel*>(QString{}, Qt::FindDirectChildrenOnly))
        state(*st, index);
    }
    return index;
  }
};

ExecTreeBuilder& ExecTreeBuilder::instance(const Execution::Context& ctx)
{
  static const QString name = QStringLiteral("JSExecTreeBuilder");
  auto& plug = ctx.doc.plugin<Execution::DocumentPlugin>();
  if(auto b = plug.findChild<QObject*>(name, Qt::FindDirectChildrenOnly))
    return *static_cast<ExecTreeBuilder*>(b);
  auto b = new ExecTreeBuilder{ctx, &plug};
  b->setObjectName(name);
  // Every component of the document exists once it started, and the tree
  // built then reaches the scripts before their first tick: `Self` is there
  // in `start`.
  connect(&plug, &Execution::DocumentPlugin::started, b, [b] { b->build(); });
  return *b;
}

//! Whether a command only changes values the tree follows in place: those of
//! controls, and the state a script keeps. What such a change does to the
//! ports or the node of a process is watched for by itself.
static bool changesValuesOnly(const score::Command& cmd)
{
  const auto& key = cmd.key();
  if(key == Process::SetControlValue::static_key()
     || key == Process::SetControlOutletValue::static_key()
     || key == JS::UpdateStateElement::static_key())
    return true;
  if(auto agg = dynamic_cast<const score::AggregateCommand*>(&cmd))
  {
    for(auto sub : agg->commands())
      if(!changesValuesOnly(*sub))
        return false;
    return !agg->commands().empty();
  }
  return false;
}

ExecTreeBuilder::ExecTreeBuilder(const Execution::Context& ctx, QObject* parent)
    : QObject{parent}
{
  // Every edit, undo and redo goes through the command stack.
  if(auto doc = score::IDocument::try_documentFromObject(ctx.doc.document))
  {
    auto& stack = doc->commandStack();
    m_commandIndex = stack.currentIndex();
    connect(&stack, &score::CommandStack::indexChanged, this, [this, &stack] {
      // The command pushed or done again is the last that can be undone; the
      // one undone is the first that can be done again.
      const int index = stack.currentIndex();
      const int previous = std::exchange(m_commandIndex, index);
      const score::Command* cmd{};
      if(index == previous + 1 && stack.canUndo())
        cmd = stack.undoable().top();
      else if(index == previous - 1 && stack.canRedo())
        cmd = stack.redoable().top();
      if(!cmd || !changesValuesOnly(*cmd))
        schedule();
    });
  }
}

void ExecTreeBuilder::add(Component& c)
{
  m_components.push_back(&c);
  schedule();
}

void ExecTreeBuilder::remove(Component& c)
{
  std::erase_if(m_components, [&](const QPointer<Component>& p) {
    return !p || p.data() == &c;
  });
  // What is left when the execution stops goes to the controls.
  if(m_writes)
    m_writes->apply(m_portsExecution);
}

void ExecTreeBuilder::schedule()
{
  if(std::exchange(m_scheduled, true))
    return;
  // After the execution components of what changed exist.
  QMetaObject::invokeMethod(this, [this] {
    // Built meanwhile: that tree is the one that was asked for.
    if(m_scheduled)
      build();
  }, Qt::QueuedConnection);
}

void ExecTreeBuilder::forget()
{
  for(auto& [port, st] : m_ports)
    QObject::disconnect(st.follow);
  m_ports.clear();
  for(auto& [process, w] : m_processes)
  {
    QObject::disconnect(w.inlets);
    QObject::disconnect(w.outlets);
    QObject::disconnect(w.node);
    QObject::disconnect(w.ports);
  }
  m_processes.clear();
}

void ExecTreeBuilder::build()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_scheduled = false;
  std::erase_if(m_components, [](const QPointer<Component>& p) { return !p; });
  // Without a script that executes, nobody reads a tree.
  if(!ossia::any_of(m_components, [](const QPointer<Component>& c) {
       return c->readsTree();
     }))
  {
    forget();
    return;
  }

  // The root interval, above every Javascript process of the document.
  Scenario::IntervalModel* root{};
  for(QObject* obj = &m_components.front()->process(); obj; obj = obj->parent())
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(obj))
      root = itv;
  if(!root)
  {
    // Scripts wait for a tree to run: outside of any interval they get one
    // that holds nothing.
    forget();
    std::shared_ptr<const ExecTree> empty = std::make_shared<ExecTree>();
    for(auto& c : m_components)
      c->sendTree(empty);
    return;
  }

  ++m_builds;
  auto& ctx = m_components.front()->system();
  auto tree = std::make_shared<ExecTree>();
  tree->execution = ctx.acquireExecutionQueue();
  tree->parallel = ctx.execParallel;
  // A new execution: what was pending in the previous one never arrives, and
  // what follows the controls goes to the new one.
  if(auto e = m_portsExecution.lock(); !e || e != tree->execution.lock())
  {
    forget();
    m_writes.reset();
  }
  m_portsExecution = tree->execution;

  Builder b{*this, ctx, *tree, m_ports, {}, m_processes, {}, tree->execution};
  b.ports.reserve(m_ports.size());
  b.processes.reserve(m_processes.size());
  b.interval(*root, -1, true);
  // What is left is of ports and processes that are gone.
  forget();
  m_ports = std::move(b.ports);
  m_processes = std::move(b.processes);

  if(m_writes)
    m_writes->grow(tree->controls, m_portsExecution);
  else
    m_writes = std::make_shared<ControlWrites>(tree->controls);
  tree->writes = m_writes;

  std::shared_ptr<const ExecTree> shared = std::move(tree);
  for(auto& c : m_components)
    c->sendTree(shared);
}
}
