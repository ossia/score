#pragma once
#include <Process/Execution/OutputMix.hpp>

namespace Gfx::Nodal
{
//! Textures and geometries. A closed pad or lane draws nothing, but its graph
//! goes on: the gates only change the uniforms or the selection of one node, and
//! nothing of the renderer is made again when they do.
class RenderedMixFactory final : public Execution::OutputMixFactory
{
  SCORE_CONCRETE("f2b0a4c1-6d0e-4b57-a1f7-1c8a7f6a2e90")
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
  Execution::OutputMix makeDry(
      Process::PortType type, std::shared_ptr<ossia::effect_grid_node> grid,
      std::shared_ptr<ossia::effect_routing> routing,
      const Execution::Context& ctx) const override;
  void show(Process::Outlet& outlet, const Execution::OutputMix& mix) const override;
  //! Of the geometries: many renderers draw the last one that they are handed.
  Execution::OutputMix
  makeMain(Process::PortType type, const Execution::Context& ctx) const override;
};
}
