#pragma once
#include <Gfx/Graph/ISFNode.hpp>

#include <array>
#include <optional>

namespace score::gfx
{
/**
 * @brief Draws images together, and hands over what cannot be drawn.
 *
 * A cubemap, a volume, a texture array, a texture read as it is or a buffer has no
 * pixel to blend with those of another one: the node gives the one of its inputs
 * that is above the others, the same object, without a copy. Which kind is looked
 * for is said by the port that reads it, so that an input with another kind of
 * thing does not hide those under it.
 */
class SCORE_PLUGIN_GFX_EXPORT HandOverNode : public ISFNode
{
public:
  using ISFNode::ISFNode;

  NodeRenderer* createRenderer(RenderList& r) const noexcept override;

  //! What is drawn keeps the precision asked by the inputs that read it.
  void
  adjustRenderTargetSpecs(int32_t port, RenderTargetSpecs& spec) const noexcept override;

  bool outputsGrabbed() const noexcept override;

  //! The inputs that are seen, from the one above the others; -1 for none.
  virtual std::array<int, 2> seenInputs() const noexcept = 0;

  //! When it draws what a clip or a pad plays, in place of it: how much of it is seen.
  virtual std::optional<float> clipOpacity() const noexcept { return {}; }

private:
  // A delayed cable can lead back here.
  mutable bool m_adjusting{};
};
}
