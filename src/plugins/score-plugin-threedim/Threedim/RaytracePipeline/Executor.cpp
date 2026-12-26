#include "Executor.hpp"

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/TexturePort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Threedim/RaytracePipeline/Process.hpp>
#include <ossia/dataflow/port.hpp>
#include <score/document/DocumentContext.hpp>

namespace Gfx::RaytracePipeline
{
ProcessExecutorComponent::ProcessExecutorComponent(
    Gfx::RaytracePipeline::Model& element, const Execution::Context& ctx,
    QObject* parent)
    : ISFExecutorComponent{element, ctx, "rtExecutorComponent", parent}
{
  init(element.processedProgram(), ctx);
  connect(
      &element, &RaytracePipeline::Model::programChanged, this,
      &ProcessExecutorComponent::on_shaderChanged, Qt::DirectConnection);
}

void ProcessExecutorComponent::on_shaderChanged()
{
  ISFExecutorComponent::on_shaderChanged(
      static_cast<RaytracePipeline::Model&>(process()).processedProgram());
}

void ProcessExecutorComponent::on_refused(const QString& why)
{
  ISFExecutorComponent::on_refused(why);
  // For the open editor
  if(!why.isEmpty())
    static_cast<RaytracePipeline::Model&>(process()).errorMessage(0, why);
}
}
