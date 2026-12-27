#pragma once
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>

#include <JS/Qml/QmlObjects.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/editor/scenario/time_value.hpp>

#include <memory>

namespace JS
{
class ProcessModel;
struct ExecTree;
namespace Executor
{
class Component final
    : public ::Execution::ProcessComponent_T<
          JS::ProcessModel, ossia::hosting_node_process>
{
  COMPONENT_METADATA("c2737929-231e-4d57-9088-a2a3a8d3c24e")
public:
  Component(JS::ProcessModel& element, const Execution::Context& ctx, QObject* parent);
  ~Component() override;
  void lazy_init() override;
  void stop() override;
  void cleanup() override;
  void aboutToSeek(ossia::time_value date) override;
  void setRestartable(bool b, ossia::time_value from) override;
  void reserveRequests(std::size_t count) override;
  void setPropagationTarget(const std::shared_ptr<ossia::graph_node>& target) override;

  //! Hands the execution script the document as it now is (`Self`).
  //! Whether the script executes, and reads the document through Self; one
  //! that renders does not.
  bool readsTree() const noexcept;
  void sendTree(const std::shared_ptr<const ExecTree>& tree);

  Execution::HostedProcesses& hostedProcesses() noexcept { return *m_children; }

private:
  void on_scriptChange();
  void removeScript(Execution::Transaction& commands);
  //! Whether what this process hosts starts with it: what its script says.
  bool startsChildren() const noexcept;
  //! A node for a script that executes (CPU) or renders (GPU), with what
  //! follows the document on its behalf.
  std::shared_ptr<ossia::graph_node> makeNode(bool gpu);
  std::tuple<ossia::inlets, ossia::outlets, std::vector<Execution::ExecutionCommand>>
  on_cpuScriptChange(const QString& script, Execution::Transaction& trans);
  std::tuple<ossia::inlets, ossia::outlets, std::vector<Execution::ExecutionCommand>>
  on_gpuScriptChange(const QString& script, Execution::Transaction& trans);
  Process::Inlets m_oldInlets;
  Process::Outlets m_oldOutlets;
  bool m_waitsForNextPlay{};

  //! Where the audio propagated by the hosted processes goes; forwarded to the
  //! node this process plays into.
  std::shared_ptr<ossia::graph_node> m_childBus;
  std::unique_ptr<Execution::HostedProcesses> m_children;
};

using ComponentFactory = ::Execution::ProcessComponentFactory_T<Component>;
}
}
