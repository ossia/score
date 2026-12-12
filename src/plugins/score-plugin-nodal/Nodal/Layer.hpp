#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Dataflow/HostLayer.hpp>

#include <Nodal/Process.hpp>

namespace Nodal
{
//! Its children as nodes.
using LayerFactory
    = Process::LayerFactory_T<Nodal::Model, Dataflow::HostPresenter, Dataflow::HostView>;
}
