#pragma once
// How a raw pipeline node hands the textures it renders into to the nodes
// downstream: one pass per outgoing edge draws a full-target quad that samples
// the output (a 2D texture, one layer of an array, or a cube face) into that
// edge's render target.
//
// This owns what those passes draw with: the quad and one sampler per edge.
// The passes themselves are stored by the node next to its own.

#include <Gfx/Graph/Mesh.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/detail/small_flat_map.hpp>

#include <score_plugin_gfx_export.h>

#include <QtGui/private/qrhi_p.h>

namespace score::gfx
{
class RenderList;
struct Edge;

struct SCORE_PLUGIN_GFX_TEST_EXPORT RawPipelineOutputBlit
{
  const Mesh* mesh{};
  MeshBuffers meshbufs;
  ossia::small_flat_map<Edge*, QRhiSampler*, 4> samplersByEdge;

  //! Takes the RenderList's quad. Safe to call again.
  void init(RenderList& renderer, QRhiResourceUpdateBatch& res);

  //! The pipeline and bindings of the pass that copies `src` into `rt`, the
  //! render target of `edge`, with `blend`. Null pipeline when it could not be
  //! built; the edge then has no sampler either.
  Pipeline buildPipeline(
      RenderList& renderer, Edge& edge, QRhiTexture& src,
      const TextureRenderTarget& rt, QRhiGraphicsPipeline::TargetBlend blend);

  //! The edge is gone: its sampler is deleted.
  void removeEdge(Edge& edge);

  //! Deletes every sampler at once (teardown).
  void deleteSamplers();
  //! Hands every sampler to QRhi's deferred release: for a rebuild inside a
  //! frame, where a pass recorded earlier may still reference one.
  void retireSamplers();

  void draw(QRhiCommandBuffer& cb);
};
}
