#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <QPointer>

#include <ossia/editor/scenario/time_process.hpp>

#include <Dataset/Model.hpp>
#include <Dataset/Node.hpp>

#include <score_plugin_dataset_export.h>

namespace Dataset
{
class GpuFeeder;
struct GpuFeed;

/**
 * @brief Runs the node of the Dataset, and the node of its GPU outlets when
 * it has some: both are given the tokens of the process.
 */
class SCORE_PLUGIN_DATASET_EXPORT dataset_process final
    : public ossia::looping_process<dataset_process>
{
public:
  explicit dataset_process(ossia::node_ptr n);
  ~dataset_process() override;

  void state_impl(const ossia::token_request& req);
  void offset_impl(ossia::time_value) override;
  void transport_impl(ossia::time_value date) override;
  void stop() override;

  //! Audio thread: the node of the GPU outlets, or null
  ossia::node_ptr gpu;
};

/**
 * @brief A read error of a streamed table or of the GPU outputs, in the
 * message log once.
 *
 * Polled on the GUI with the error there is now, empty when the reads
 * succeed: a new error is logged once, however long it lasts; once the reads
 * succeed again, that they do is logged, and the next error is new.
 */
class SCORE_PLUGIN_DATASET_EXPORT ReadErrorLog
{
public:
  void update(const QString& what, const QString& error);
  const QString& reported() const noexcept { return m_reported; }

private:
  QString m_reported;
};

class SCORE_PLUGIN_DATASET_EXPORT Executor final
    : public ::Execution::ProcessComponent_T<Dataset::ProcessModel, dataset_process>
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

  void cleanup() override;

  //! The node of the GPU outlets; null without them.
  const ossia::node_ptr& gpuNode() const noexcept { return m_gpuNode; }
  //! What packs the GPU data; null without GPU outlets.
  GpuFeeder* gpuFeeder() const noexcept { return m_feeder.get(); }

private:
  //! @p outlets: the outlets changed, those of the GPU node with them
  void recreate(bool outlets);
  std::shared_ptr<dataset_node> currentNode() const noexcept;
  //! The node of the GPU outlets as the process has them now
  void recreateGpu(::Execution::Transaction& commands);
  //! Packs the GPU data again for the options and table there now
  void updateGpu();

  //! That of the GPU node there now
  std::shared_ptr<GpuFeed> m_feed;
  std::unique_ptr<GpuFeeder> m_feeder;
  ReadErrorLog m_streamErrors;
  ReadErrorLog m_gpuErrors;
  ossia::node_ptr m_gpuNode;
  //! Those the GPU node was registered with
  std::vector<QPointer<Process::Outlet>> m_gpuOutlets;

  //! The table the node holds: a table that comes back unchanged with new
  //! outlets was already given to the node built for them.
  TablePtr m_builtWith;
};

using ExecutorFactory = ::Execution::ProcessComponentFactory_T<Executor>;
}
