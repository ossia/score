#include "Executor.hpp"

#include <Process/ExecutionContext.hpp>

#include <Nodal/Process.hpp>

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
}

void NodalExecutor::stop()
{
  m_children->stop();
  ProcessComponent::stop();
}

void NodalExecutor::cleanup()
{
  m_children->clear();
  ProcessComponent::cleanup();
}
}
