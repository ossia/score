#pragma once
#include <Gfx/GfxExecContext.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>

namespace Gfx::Nodal
{
//! Draws the textures of a clip with its opacity. Its only node: a clip that has
//! none is not drawn any other way than what it plays.
class opacity_node final : public ossia::nodes::graphics_opacity
{
public:
  opacity_node(
      GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> node, bool mixes);
  ~opacity_node() override;

  void run(
      const ossia::nodes::forward_node& node, const ossia::token_request& t,
      ossia::exec_state_facade e, float opacity) noexcept override;
  void swap_above(above_t& above) noexcept override { std::swap(m_above, above); }

  const int32_t id{};

private:
  GfxExecutionAction& m_exec;
  above_t m_above;
  const bool m_mixes{};
};
}
