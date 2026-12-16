#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <Threedim/SceneEditor/Process.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>

#include <memory>
#include <vector>

namespace Gfx::SceneEditor
{
class Model;
struct SceneMailbox;
class ProcessExecutorComponent final
    : public Execution::ProcessComponent_T<Gfx::SceneEditor::Model, ossia::node_process>
    , public LiveView
{
  COMPONENT_METADATA("b9a4f7d2-0c35-4e1e-8d6b-51f2a8c3e7d4")
public:
  ProcessExecutorComponent(
      Model& element, const Execution::Context& ctx, QObject* parent);
  ~ProcessExecutorComponent() override;

  void cleanup() override;
  bool running() override;
  //! The picture of the view the running graph has of the output of the
  //! process, with the camera and the shading the editor asks.
  QImage render(const ViewRequest& request) override;

private:
  void publish(const Model& element);
  //! The Input nodes of the scene changed while the score plays: the node
  //! gets the inlets of the new ones, those that stay keep their cables.
  void on_inletsChanged();

  Process::Inlets m_oldInlets;
  Process::Outlets m_oldOutlets;
  //! The ids of the Input nodes the node has an inlet for, in their order.
  std::vector<int32_t> m_keys;

  // The view in the running graph: a Geometry viewer node the output of the
  // process goes to, read back as the texture previews are.
  struct View;
  std::unique_ptr<View> m_view;

  //! Lives on the GUI thread, with the model.
  SceneBuilder m_builder;
  std::shared_ptr<SceneMailbox> m_mailbox;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<ProcessExecutorComponent>;
}
