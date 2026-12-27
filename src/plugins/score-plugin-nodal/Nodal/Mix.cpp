#include "Mix.hpp"

#include <Process/ExecutionSetup.hpp>

namespace Nodal
{
bool SignalMixFactory::matches(Process::PortType type) const noexcept
{
  return type == Process::PortType::Audio || type == Process::PortType::Midi
         || type == Process::PortType::Message;
}

Execution::OutputMix SignalMixFactory::makePad(
    Process::PortType type, std::shared_ptr<ossia::rack_pad> pad,
    const Execution::Context&) const
{
  auto node = ossia::make_rack_mix(int(Execution::portKind(type)), std::move(pad));
  if(!node)
    return {};
  const auto in = node->root_inputs().front();
  const auto out = node->root_outputs().front();
  return {std::move(node), in, out};
}

Execution::OutputMix SignalMixFactory::makeLane(
    Process::PortType type, std::shared_ptr<ossia::effect_lane> lane,
    std::shared_ptr<ossia::effect_grid_node>,
    std::shared_ptr<ossia::effect_routing> routing, const Execution::Context&) const
{
  auto node = ossia::make_effect_mix(
      int(Execution::portKind(type)), std::move(lane), std::move(routing));
  if(!node)
    return {};
  const auto in = node->root_inputs()[1];
  const auto out = node->root_outputs().front();
  return {std::move(node), in, out};
}
}
