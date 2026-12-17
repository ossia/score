#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <Dataset/Model.hpp>
#include <Dataset/Node.hpp>

#include <score_plugin_dataset_export.h>

namespace Dataset
{
class SCORE_PLUGIN_DATASET_EXPORT Executor final
    : public ::Execution::ProcessComponent_T<Dataset::ProcessModel, ossia::node_process>
{
  COMPONENT_METADATA("5b0b8f7e-41f6-4c52-8a49-7e2f0d6c3a91")
public:
  Executor(
      Dataset::ProcessModel& element, const Execution::Context& ctx, QObject* parent);
  ~Executor() override;
  void stop() override;

  //! The node as the process is now: one outlet per outlet of the process,
  //! in the same order.
  static std::shared_ptr<dataset_node>
  makeNode(const Dataset::ProcessModel& proc, int bufferSize);
  static NodeParams params(const Dataset::ProcessModel& proc) noexcept;

private:
  void recreate();
  std::shared_ptr<dataset_node> currentNode() const noexcept;

  //! The table the node holds: a table that comes back unchanged with new
  //! outlets was already given to the node built for them.
  TablePtr m_builtWith;
};

using ExecutorFactory = ::Execution::ProcessComponentFactory_T<Executor>;
}
