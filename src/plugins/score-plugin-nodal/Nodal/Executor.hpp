#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <Nodal/Process.hpp>

namespace Nodal
{
class NodalExecutor final
    : public Execution::ProcessComponent_T<Nodal::Model, ossia::node_graph_process>
{
  COMPONENT_METADATA("e85e0114-2a7e-4569-8a1d-f00c9fd22960")
public:
  NodalExecutor(Nodal::Model& element, const Execution::Context& ctx, QObject* parent);
  ~NodalExecutor() override;

  void lazy_init() override;
  void stop() override;
  void cleanup() override;

private:
  std::unique_ptr<Execution::HostedProcesses> m_children;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<NodalExecutor>;
}
