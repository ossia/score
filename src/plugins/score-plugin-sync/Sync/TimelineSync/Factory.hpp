#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Effect/EffectFactory.hpp>
#include <Sync/TimelineSync/Model.hpp>

namespace Sync::TimelineSync
{
using ProcessFactory = Process::ProcessFactory_T<Model>;
using LayerFactory = Process::EffectLayerFactory_T<Model>;
}
