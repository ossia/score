#pragma once
#include <Process/Execution/OutputMix.hpp>

namespace Nodal
{
//! Audio, MIDI and values.
class SignalMixFactory final : public Execution::OutputMixFactory
{
  SCORE_CONCRETE("b7a1d6e2-51a7-4a0a-8a53-0d1f3f1b8c42")
public:
  bool matches(Process::PortType type) const noexcept override;
  Execution::OutputMix makePad(
      Process::PortType type, std::shared_ptr<ossia::rack_pad> pad,
      const Execution::Context& ctx) const override;
  Execution::OutputMix makeLane(
      Process::PortType type, std::shared_ptr<ossia::effect_lane> lane,
      std::shared_ptr<ossia::effect_grid_node> grid,
      std::shared_ptr<ossia::effect_routing> routing,
      const Execution::Context& ctx) const override;
};
}
