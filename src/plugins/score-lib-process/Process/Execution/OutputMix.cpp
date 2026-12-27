#include "OutputMix.hpp"

#include <Process/Dataflow/Port.hpp>

namespace Execution
{
OutputMixFactory::~OutputMixFactory() = default;
OutputMixFactoryList::~OutputMixFactoryList() = default;

OutputMix OutputMixFactory::makeMain(Process::PortType, const Context&) const
{
  return {};
}

OutputMix
OutputMixFactoryList::makeMain(Process::PortType type, const Context& ctx) const
{
  for(const auto& factory : *this)
    if(factory.matches(type))
      return factory.makeMain(type, ctx);
  return {};
}

OutputMix OutputMixFactory::makeDry(
    Process::PortType, std::shared_ptr<ossia::effect_grid_node>,
    std::shared_ptr<ossia::effect_routing>, const Context&) const
{
  return {};
}

OutputMix OutputMixFactoryList::makeDry(
    Process::PortType type, const std::shared_ptr<ossia::effect_grid_node>& grid,
    const std::shared_ptr<ossia::effect_routing>& routing, const Context& ctx) const
{
  for(const auto& factory : *this)
    if(factory.matches(type))
      return factory.makeDry(type, grid, routing, ctx);
  return {};
}

OutputMix OutputMixFactoryList::makePad(
    Process::PortType type, const std::shared_ptr<ossia::rack_pad>& pad,
    const Context& ctx) const
{
  for(const auto& factory : *this)
    if(factory.matches(type))
      return factory.makePad(type, pad, ctx);
  return {};
}

OutputMix OutputMixFactoryList::makeLane(
    Process::PortType type, const std::shared_ptr<ossia::effect_lane>& lane,
    const std::shared_ptr<ossia::effect_grid_node>& grid,
    const std::shared_ptr<ossia::effect_routing>& routing,
    const Context& ctx) const
{
  for(const auto& factory : *this)
    if(factory.matches(type))
      return factory.makeLane(type, lane, grid, routing, ctx);
  return {};
}

void OutputMixFactory::show(Process::Outlet&, const OutputMix&) const { }

void OutputMixFactoryList::show(Process::Outlet& outlet, const OutputMix& mix) const
{
  for(const auto& factory : *this)
    if(factory.matches(outlet.type()))
      return factory.show(outlet, mix);
}
}
