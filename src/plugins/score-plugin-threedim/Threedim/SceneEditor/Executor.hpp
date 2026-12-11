#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <Threedim/SceneEditor/SceneBuilder.hpp>

#include <memory>

namespace Gfx::SceneEditor
{
class Model;
struct SceneMailbox;
class ProcessExecutorComponent final
    : public Execution::ProcessComponent_T<Gfx::SceneEditor::Model, ossia::node_process>
{
  COMPONENT_METADATA("b9a4f7d2-0c35-4e1e-8d6b-51f2a8c3e7d4")
public:
  ProcessExecutorComponent(
      Model& element, const Execution::Context& ctx, QObject* parent);
  ~ProcessExecutorComponent() override;

private:
  void publish(const Model& element);

  //! Lives on the GUI thread, with the model.
  SceneBuilder m_builder;
  std::shared_ptr<SceneMailbox> m_mailbox;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<ProcessExecutorComponent>;
}
