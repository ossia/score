#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <functional>
#include <string>

#include <score_plugin_gfx_export.h>
namespace isf
{
struct descriptor;
}
namespace Gfx
{
struct ProcessedProgram;
class SCORE_PLUGIN_GFX_EXPORT ISFExecutorComponent : public Execution::ProcessComponent
{
public:
  using Execution::ProcessComponent::ProcessComponent;

  void cleanup() override;

  void init(const Gfx::ProcessedProgram& shader, const Execution::Context& ctx);
  void init(
      const QString& shader, const isf::descriptor& desc, const Execution::Context& ctx);
  void on_shaderChanged(const Gfx::ProcessedProgram& shader);
  void on_shaderChanged(const QString& shader, const isf::descriptor& desc);
  std::pair<ossia::inlets, ossia::outlets>
  setup_node(const isf::descriptor& desc, Execution::Transaction& transact);

  Process::Inlets m_oldInlets;
  Process::Outlets m_oldOutlets;

protected:
  //! The node renders nothing, and why; empty when it renders again. Keeps it
  //! in the texture outlets, whose previews show it.
  virtual void on_refused(const QString& why);

private:
  //! What the node made next tells its refusals to: brings them here. Those of
  //! the nodes before it are not listened to any more.
  std::function<void(const std::string&)> refusalCallback();
  int m_nodeSerial{};
};
}
