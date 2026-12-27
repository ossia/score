#pragma once
#include <Gfx/Graph/Node.hpp>

namespace score::gfx
{
/**
 * @brief Where the geometry of a lane of an effect sequencer meets what came to it.
 *
 * Geometries and scenes are handed over as they are, the same shared objects:
 * a change of selection is the only change there is for what comes after.
 * Only when several of them are to be present is a new list made.
 *
 * Inputs:
 *   - Port 0: Geometry: what came to the lane
 *   - Port 1: Geometry: what the lane makes of it
 *   - Port 2: Int: a selection
 *
 * Outputs:
 *   - Port 0: Geometry
 */
class SCORE_PLUGIN_GFX_EXPORT EffectLaneNode : public ProcessNode
{
public:
  enum Selection : int
  {
    Base,
    Lane,
    Both,
    Nothing
  };

  EffectLaneNode();
  ~EffectLaneNode() override;

  NodeRenderer* createRenderer(RenderList& r) const noexcept override;

  using ProcessNode::process;
  void process(int32_t port, const ossia::value& v) override;

  int selection{Base};
};
}
