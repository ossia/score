#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Gfx/ISFExecutor.hpp>

#include <ossia/dataflow/node_process.hpp>

namespace Gfx::RaytracePipeline
{
class Model;
class ProcessExecutorComponent final : public ISFExecutorComponent
{
  COMPONENT_METADATA("26a645bc-79d8-4da8-9d76-66ce1131f471")
public:
  using model_type = Gfx::RaytracePipeline::Model;
  ProcessExecutorComponent(
      Model& element, const Execution::Context& ctx, QObject* parent);
  void on_shaderChanged();

private:
  void on_refused(const QString& why) override;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<ProcessExecutorComponent>;
}
