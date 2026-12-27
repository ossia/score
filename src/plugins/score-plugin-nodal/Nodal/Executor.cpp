#include "Executor.hpp"

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <score/tools/Bind.hpp>

#include <Nodal/Process.hpp>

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
  });
}

void NodalExecutor::childAdded(Process::ProcessModel& child)
{
  if(!qobject_cast<PortsModel*>(&child))
    return;
  if(auto comp = m_children->component(child.id()))
    con(*comp, &Execution::ProcessComponent::portsReplaced, this,
        [this](Execution::Transaction* commands) { updateThrough(*commands); });
  updateThrough();
}

void NodalExecutor::childRemoved(const Process::ProcessModel& child)
{
  if(qobject_cast<const PortsModel*>(&child))
    updateThrough();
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
  m_children->clear();
  ProcessComponent::cleanup();
}
}
