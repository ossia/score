#include "Executor.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia/dataflow/port.hpp>

#include <Threedim/RayReconstruction/Process.hpp>
#include <Threedim/RayReconstruction/RayReconstructionNode.hpp>

namespace Gfx::RayReconstruction
{
class ray_reconstruction_node final : public gfx_exec_node
{
public:
  ray_reconstruction_node(GfxExecutionAction& ctx)
      : gfx_exec_node{ctx}
  {
  }

  void init()
  {
    id = exec_context->ui->register_node(
        std::make_unique<score::gfx::RayReconstructionNode>());
  }

  ~ray_reconstruction_node() { exec_context->ui->unregister_node(id); }

  std::string label() const noexcept override { return "Gfx::RayReconstruction_node"; }
};

ProcessExecutorComponent::ProcessExecutorComponent(
    Gfx::RayReconstruction::Model& element, const Execution::Context& ctx,
    QObject* parent)
    : ProcessComponent_T{element, ctx, "rayReconstructionComponent", parent}
{
  auto n = ossia::make_node<ray_reconstruction_node>(
      *ctx.execState, ctx.doc.plugin<DocumentPlugin>().exec);

  // Ports are routed by position: the cabled inputs first, then the controls,
  // as the node has them.
  std::size_t control = 0;
  for(auto* inlet : element.inlets())
  {
    if(auto* ctrl = qobject_cast<Process::ControlInlet*>(inlet))
    {
      auto& p = n->add_control();
      ctrl->setupExecution(*n->root_inputs().back(), this);
      p->value = ctrl->value();
      QObject::connect(
          ctrl, &Process::ControlInlet::valueChanged, this,
          con_unvalidated{ctx, control, 0, n});
      control++;
    }
    else
    {
      inlet->setupExecution(*n->add_texture(), this);
    }
  }

  n->add_texture_out();

  // init() registers the node: its id is only valid from there on.
  n->init();
  for(auto* outlet : element.outlets())
    if(auto out = qobject_cast<Gfx::TextureOutlet*>(outlet))
      out->nodeId = n->id;

  this->node = n;
  m_ossia_process = std::make_shared<ossia::node_process>(n);
}

void ProcessExecutorComponent::cleanup()
{
  for(auto* outlet : this->process().outlets())
    if(auto out = qobject_cast<TextureOutlet*>(outlet))
      out->nodeId = score::gfx::invalid_node_index;
  ProcessComponent_T::cleanup();
}
}
