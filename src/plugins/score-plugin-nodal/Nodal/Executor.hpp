#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <Nodal/Process.hpp>

namespace Nodal
{
class NodalExecutor final
    : public Execution::ProcessComponent_T<Nodal::Model, ossia::node_graph_process>
    , public Nano::Observer
{
  COMPONENT_METADATA("e85e0114-2a7e-4569-8a1d-f00c9fd22960")
public:
  NodalExecutor(Nodal::Model& element, const Execution::Context& ctx, QObject* parent);
  ~NodalExecutor() override;

  void lazy_init() override;
  void stop() override;
  void cleanup() override;
  void aboutToSeek(ossia::time_value date) override;
  void reserveRequests(std::size_t count) override;
  void setPropagationTarget(const std::shared_ptr<ossia::graph_node>& bus) override;

private:
  void childAdded(Process::ProcessModel& child);
  void childRemoved(const Process::ProcessModel& child);
  //! The way from the inputs to the outputs, once the process was bypassed.
  void updateThrough(Execution::Transaction& commands);
  void updateThrough();
  //! What comes to the audio input goes straight out, unless something takes it in the
  //! node of the inputs.
  void routeInput();

  std::unique_ptr<Execution::HostedProcesses> m_children;
  bool m_through{};
  //! Where the audio input is registered, in there; null when it goes straight out.
  ossia::node_ptr m_inputNode;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<NodalExecutor>;
}
