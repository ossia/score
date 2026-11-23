#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Dataflow/HostLayer.hpp>

#include <Nodal/Process.hpp>

namespace Nodal
{
//! Its children as nodes; its full view is the same, without time.
struct LayerFactory final
    : Process::LayerFactory_T<Nodal::Model, Dataflow::HostPresenter, Dataflow::HostView>
{
  bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept override
  {
    return false;
  }
};
}
