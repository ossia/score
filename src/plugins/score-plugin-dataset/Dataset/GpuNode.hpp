#pragma once
#include <Gfx/Graph/Node.hpp>

#include <Dataset/GpuOutputs.hpp>

#include <score_plugin_dataset_export.h>

#include <memory>
#include <vector>

namespace Gfx
{
class GfxExecutionAction;
}
namespace ossia
{
class graph_node;
}

namespace Dataset
{
/**
 * @brief A Dataset in the render graph: an output per GPU output of the
 * process, a buffer or a geometry, in their order.
 *
 * Its renderers upload an output once, when a newer pack of it is published,
 * into a buffer of their own. An extent that follows the playhead moves the
 * range drawn (geometry) or uploads the rows of the window from the payload
 * (buffer); the payload is not packed again.
 */
class SCORE_PLUGIN_DATASET_EXPORT GpuNode final : public score::gfx::ProcessNode
{
public:
  GpuNode(std::shared_ptr<GpuFeed> feed, std::vector<GpuOutputKind> kinds);
  ~GpuNode() override;

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList& r) const noexcept override;

  //! The gfx thread, before a frame: the newest payload and row playing
  void update() override;

  const std::shared_ptr<GpuFeed> feed;
  //! Of each output, in the order of output
  const std::vector<GpuOutputKind> kinds;

  //! What the renderers draw; changed by update() only
  GpuPayloadPtr current;
  int64_t playhead{-1};
};

/**
 * @brief The ossia node of the GPU outlets: a texture outlet for a buffer, a
 * geometry outlet for a geometry, in the order of @p kinds; its GpuNode
 * registered in the gfx context of @p exec while it lives. @p gfxId: the id
 * of the GpuNode there.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::shared_ptr<ossia::graph_node> makeGpuExecNode(
    Gfx::GfxExecutionAction& exec, std::shared_ptr<GpuFeed> feed,
    std::vector<GpuOutputKind> kinds, int32_t& gfxId);
}
