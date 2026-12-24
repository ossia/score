#pragma once

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/InputTextureIdentity.hpp>
#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>

#include <ossia/detail/small_flat_map.hpp>

namespace score::gfx
{
// Used for the simple case of a single, non-persistent pass (the most common case),
// and for passes that each draw a layer of the OUTPUT (isf::passes_draw_layers).

struct SCORE_PLUGIN_GFX_TEST_EXPORT SimpleRenderedISFNode : score::gfx::NodeRenderer
{
  SimpleRenderedISFNode(const ISFNode& node) noexcept;

  virtual ~SimpleRenderedISFNode();

  void updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr) override;
  void updateInputSamplerFilter(const Port& input, const RenderTargetSpecs& spec) override;
  QRhiTexture* textureForOutput(const Port& output) override;

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;
  void release(RenderList& r) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& r) override;
  void addOutputPass(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeOutputPass(RenderList& renderer, Edge& edge) override;
  bool hasOutputPassForEdge(Edge& edge) const override;
  void addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeInputEdge(RenderList& renderer, Edge& edge) override;

  void runInitialPasses(
      RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge) override;

  void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) override;

  QRhiGraphicsPipeline::CompareOp depthCompare() const noexcept override;
  bool followsRenderSize() const noexcept override;

private:
  void initPass(
      const TextureRenderTarget& rt, RenderList& renderer, Edge& edge,
      QRhiResourceUpdateBatch& res);
  void initMRTPass(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void releaseMRTTarget();
  //! First OUTPUTS entry with a WIDTH and HEIGHT, literal or `$` expression,
  //! resolved; invalid when none declares one (the render size then).
  QSize declaredOutputSize(const RenderList& renderer) const;
  void initMRTBlitPasses(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void initMRTBlitPass(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge);

  std::vector<Sampler> allSamplers() const noexcept;

  ossia::small_vector<std::pair<Edge*, Pass>, 2> m_passes;

  ISFNode& n;

  std::vector<Sampler> m_inputSamplers;
  std::vector<int> m_storageImageSamplers;
  std::vector<Sampler> m_audioSamplers;
  ossia::small_flat_map<Edge*, QRhiSampler*, 4> m_blitSamplersByEdge;
  // Nearest sampler of the depth OUTPUT the colour copies carry
  // (initMRTBlitPass); only made for a shader whose depth travels.
  QRhiSampler* m_depthCopySampler{};

  const Mesh* m_mesh{};
  MeshBuffers m_meshBuffer{};

  QRhiBuffer* m_materialUBO{};
  int m_materialSize{};

  std::optional<AudioTextureUpload> m_audioTex;

  // MRT: internally-owned render target with multiple attachments
  TextureRenderTarget m_mrtRenderTarget;
  //! The targets of the passes after the first, each on its own layer of the
  //! textures m_mrtRenderTarget owns.
  std::vector<TextureRenderTarget> m_layerTargets;
  //! PASSINDEX of the passes drawing the MRT targets: those of m_passes without
  //! an edge, in order.
  ossia::small_vector<int, 2> m_mrtPassIndices;
  bool m_hasMRT{false};
  //! declaredOutputSize() the MRT target was created at: it follows the
  //! inputs an expression reads.
  QSize m_declaredOutputSize;
  // update() runs once per downstream sink; once-per-frame work is keyed
  // on the RenderList frame counter instead of bools reset in update().
  int64_t m_lastMRTRenderFrame{-1};
  int64_t m_lastStorageDrawFrame{-1};
  //! To call before a draw into a consumer: the two halves of the PERSISTENT
  //! storage change places at the first draw of a frame. Every edge then reads
  //! what the previous drawn frame wrote, and a frame without a draw keeps it.
  void swapPersistentStorage(const RenderList& renderer);
  int64_t m_frameIndexFrame{-1};

  // "RUN_ONCE": what the shader draws does not depend on the frame. It is
  // drawn for the first frames (twice, as a compute shader's passes: the
  // first frame's uploads may not all be there), and again after a control
  // or an input texture changes, or a buffer of another producer is connected,
  // replaced or written.
  bool renderPassUnchanged(const Edge& edge) const noexcept override;
  int m_runOnceFrames{0};
  InputTextureIdentity m_runOnceInputs;
  int64_t m_runOnceFrame{-1};
  int64_t m_runOnceMaterialIndex{-1};
  //! The borrowed buffers and the input pictures, as the shader was last
  //! drawn with them.
  uint64_t m_runOnceBuffers{0};
  void followRunOnceInputs(const RenderList& renderer);
  uint64_t pictureVersion() const noexcept override { return m_runOnceRuns; }
  uint64_t m_runOnceRuns{0};

  // Graphics-visible storage buffers / images (see IsfBindingsBuilder).
  GraphicsStorageResources m_storage;

  // Cached number of bindings consumed by storage resources (recorded in
  // initState so that runtime buffer rebinds can reuse the same layout).
  int m_firstStorageBinding{-1};
  int m_firstSamplerBinding{3};
};
}
