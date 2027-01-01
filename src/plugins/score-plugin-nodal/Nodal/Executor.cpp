#include "Executor.hpp"

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <score/tools/Bind.hpp>

#include <Nodal/Process.hpp>
#include <Process/Dataflow/Cable.hpp>

#include <utility>

namespace Nodal
{
NodalExecutor::NodalExecutor(
    Nodal::Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "NodalExecutorComponent", parent}
{
  auto proc = std::make_shared<ossia::node_graph_process>();
  proc->node->prepare(*ctx.execState);
  this->node = proc->node;
  m_ossia_process = proc;

  m_children = std::make_unique<Execution::HostedProcesses>(
      *this, element, std::shared_ptr<ossia::child_processes>{proc, &proc->children},
      proc->node);
}

NodalExecutor::~NodalExecutor() { }

void NodalExecutor::lazy_init()
{
  m_children->init();

  // After those of the children, which have their nodes and ports by then
  auto& element = process();
  element.nodes.mutable_added.connect<&NodalExecutor::childAdded>(this);
  element.nodes.removed.connect<&NodalExecutor::childRemoved>(this);
  m_through = element.bypassed();
  for(auto& child : element.nodes)
    childAdded(child);

  con(element, &Process::ProcessModel::bypassedChanged, this, [this](bool b) {
    if(b && !std::exchange(m_through, true))
      updateThrough();
    routeInput();
  });
  con(element, &Model::innerCablesChanged, this, &NodalExecutor::routeInput);
}

void NodalExecutor::setPropagationTarget(const std::shared_ptr<ossia::graph_node>& bus)
{
  ProcessComponent::setPropagationTarget(bus);
  // The input is registered with the node of the process by then. While it plays, what
  // registers it is still to run.
  if(system().created)
    QMetaObject::invokeMethod(this, [this] { routeInput(); }, Qt::QueuedConnection);
  else
    routeInput();
}

void NodalExecutor::routeInput()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_ossia_process || !node)
    return;
  auto& element = process();
  auto& inlet = *element.inlet;
  auto& setup = system().setup;
  const auto registered = setup.inlets.find(&inlet);
  if(registered == setup.inlets.end())
    return;

  ossia::node_ptr to = node;
  ossia::inlet_ptr port = node->root_inputs().front();
  const auto inner = element.innerPort(inlet);
  // Bypassed, it goes from there to the outputs if they have it
  const bool leads = !element.bypassed() || element.innerPort(*element.outlet);
  if(const auto block = element.portsNode(true);
     block && inner && !inner->cables().empty() && leads)
    if(const auto comp = m_children->component(block->id()))
      if(const auto in = static_cast<PortsExecutor*>(comp)->inputOf(*inner))
      {
        to = comp->node;
        port = in;
      }
  const auto [from, before] = registered->second;
  m_inputNode = to != node ? to : nullptr;
  if(before == port)
    return;

  Execution::Transaction commands{system()};
  std::vector<Process::Cable*> cables;
  cables.reserve(inlet.cables().size());
  for(const auto& path : inlet.cables())
    if(const auto cable = path.try_find(system().doc))
      cables.push_back(cable);
  for(const auto cable : cables)
    setup.removeCable(*cable, commands);
  setup.unregister_inlet(inlet, from, commands);
  setup.register_inlet(inlet, port, to, commands);
  for(const auto cable : cables)
    setup.connectCable(*cable, commands);
  commands.run_all();
}

void NodalExecutor::childAdded(Process::ProcessModel& child)
{
  if(!qobject_cast<PortsModel*>(&child))
    return;
  if(auto comp = m_children->component(child.id()))
    con(*comp, &Execution::ProcessComponent::portsReplaced, this,
        [this](Execution::Transaction* commands) { updateThrough(*commands); });
  updateThrough();
  routeInput();
}

void NodalExecutor::childRemoved(const Process::ProcessModel& child)
{
  if(!qobject_cast<const PortsModel*>(&child))
    return;
  updateThrough();
  routeInput();
}

void NodalExecutor::updateThrough()
{
  if(!m_through)
    return;
  Execution::Transaction commands{system()};
  updateThrough(commands);
  commands.run_all();
}

void NodalExecutor::updateThrough(Execution::Transaction& commands)
{
  if(!m_through)
    return;
  if(auto outputs = process().portsNode(false))
    if(auto comp = m_children->component(outputs->id()))
      static_cast<PortsExecutor*>(comp)->setThrough(process().portsNode(true), commands);
}

void NodalExecutor::stop()
{
  m_children->stop();
  ProcessComponent::stop();
}

void NodalExecutor::aboutToSeek(ossia::time_value date)
{
  m_children->aboutToSeek(contentDate(date));
}

void NodalExecutor::reserveRequests(std::size_t count)
{
  ProcessComponent::reserveRequests(count);
  m_children->reserveRequests(count);
}

void NodalExecutor::cleanup()
{
  auto& element = process();
  element.nodes.mutable_added.disconnect<&NodalExecutor::childAdded>(this);
  element.nodes.removed.disconnect<&NodalExecutor::childRemoved>(this);
  QObject::disconnect(&element, &Model::innerCablesChanged, this, nullptr);
  if(const auto in = std::exchange(m_inputNode, {}))
    system().setup.unregister_inlet(*element.inlet, in);
  m_children->clear();
  ProcessComponent::cleanup();
}
}
