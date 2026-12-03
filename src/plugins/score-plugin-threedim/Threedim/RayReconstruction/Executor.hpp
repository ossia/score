#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <ossia/dataflow/node_process.hpp>

namespace Gfx::RayReconstruction
{
class Model;
class ProcessExecutorComponent final
    : public Execution::ProcessComponent_T<
          Gfx::RayReconstruction::Model, ossia::node_process>
{
  COMPONENT_METADATA("b0a2a2f0-5a0c-4c2e-8a43-7f5c0e3a9d16")
public:
  ProcessExecutorComponent(
      Model& element, const Execution::Context& ctx, QObject* parent);
  void cleanup() override;
};

using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<ProcessExecutorComponent>;
}
