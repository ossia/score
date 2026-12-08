#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Sync/TimelineSync/Model.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <score_plugin_sync_export.h>

namespace ossia::sync
{
struct binding;
}

namespace Sync::TimelineSync
{
class SCORE_PLUGIN_SYNC_EXPORT Component final
    : public ::Execution::ProcessComponent_T<Model, ossia::node_process>
{
  COMPONENT_METADATA("e36f1b0a-7ec2-4bf3-af1c-9a1b3c5d7ea2")
public:
  Component(Model& element, const ::Execution::Context& ctx, QObject* parent);
  ~Component() override;

  //! Null when the endpoint does not exist
  const std::shared_ptr<ossia::sync::binding>& binding() const noexcept
  {
    return m_binding;
  }

  void cleanup() override;

private:
  std::shared_ptr<ossia::sync::binding> makeBinding();
  void rebind();
  void updateOptions();
  std::shared_ptr<ossia::sync::binding> m_binding;
};

using ComponentFactory = ::Execution::ProcessComponentFactory_T<Component>;
}
