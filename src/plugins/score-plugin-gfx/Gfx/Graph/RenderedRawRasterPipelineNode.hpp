#pragma once
#include <atomic>

#include <Gfx/Graph/CustomMesh.hpp>
#include <Gfx/Graph/GeometryTopology.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/IndirectCountClamp.hpp>
#include <Gfx/Graph/InputTextureIdentity.hpp>
#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RawPipelineAuxBuffers.hpp>
#include <Gfx/Graph/RawPipelineBindings.hpp>
#include <Gfx/Graph/RawPipelineCameraInlet.hpp>
#include <Gfx/Graph/RawPipelineExecution.hpp>
#include <Gfx/Graph/RawPipelineExpressions.hpp>
#include <Gfx/Graph/RawPipelineInputTextures.hpp>
#include <Gfx/Graph/RawPipelineOutputBlit.hpp>
#include <Gfx/Graph/RawPipelineUniforms.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>
#include <Gfx/Graph/VertexFallbackPlan.hpp>

#include <ossia/detail/small_flat_map.hpp>

#include <limits>
#include <span>

namespace score::gfx
{
class CustomMesh;
//! Multisample colour buffers and scratch depth textures the raw raster
//! iteration modes (PER_MIP / PER_LAYER / PER_CUBE_FACE) have allocated,
//! process-wide. For tests.
SCORE_PLUGIN_GFX_TEST_EXPORT std::atomic<uint64_t>& iterationAttachmentAllocations() noexcept;

// Used for the simple case of a single, non-persistent pass (the most common case)

struct SCORE_PLUGIN_GFX_TEST_EXPORT RenderedRawRasterPipelineNode : score::gfx::NodeRenderer
{
  explicit RenderedRawRasterPipelineNode(const ISFNode& node) noexcept;

  virtual ~RenderedRawRasterPipelineNode();

  void updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr) override;
  void updateInputSamplerFilter(const Port& input, const RenderTargetSpecs& spec) override;
  QRhiTexture* textureForOutput(const Port& output) override;

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;
  bool updateMaterials(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge);
  void release(RenderList& r) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& renderer) override;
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

  void process(int32_t port, const ossia::transform3d& v) override;

private:
  // Resolves every image-style INPUT against the incoming geometry's
  // auxiliary_textures list and overrides the initial texture pointer in
  // m_tex.inputSamplers for matches. Also builds m_tex.auxTextureBindings so
  // update() can cheaply re-run the lookup when the geometry changes.
  // Must be called AFTER initInputSamplers.
  void bindAuxTexturesInit(RenderList& renderer);

  // Per-frame update hook: walks m_tex.auxTextureBindings, re-resolves each
  // binding's texture pointer from the current geometry's aux textures,
  // and returns true if at least one sampler's texture pointer changed
  // (caller will flag mustRecreatePasses).
  bool rebindAuxTextures(RenderList& renderer);

  // What the input port behind m_tex.inputSamplers[sampler_idx] provides without
  // any geometry override: its upstream or render-target texture, else the
  // port's empty placeholder.
  QRhiTexture* portTexture(RenderList& renderer, int sampler_idx) const;

  void initPass(
      const TextureRenderTarget& rt, RenderList& renderer,
      QRhiResourceUpdateBatch& res, Edge& edge);
  void initMRTPass(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void initMRTBlitPasses(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void initMRTBlitPass(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge);

  // EXECUTION_MODEL=MANUAL: evaluate the COUNT expression against the
  // live input state (first input image's $WIDTH / $HEIGHT / $DEPTH /
  // $LAYERS, scalar input values as $<inputName>). Pure-integer literal
  // fast path; otherwise delegate to ossia::math_expression with '$' →
  // 'var_' rewrite — same convention as CSF STRIDE / image-size
  // expressions. Returns >= 1; unparseable expressions degrade to 1.
  int resolveManualInvocationCount() const;
  bool outputSizeReadsBufferSizes() const noexcept;
  //! The size OUTPUTS.WIDTH / HEIGHT declare, invalid when none does.
  QSize declaredOutputSize() const;
  //! declaredOutputSize() when the MRT targets were last allocated.
  QSize m_declaredOutputSize;

  // True when the shader renders procedurally: no VERTEX_INPUTS, driven by
  // gl_VertexIndex, with PIPELINE_STATE.VERTEX_COUNT set. m_mesh stays null and
  // the draw skips vertex-buffer bindings, which relaxes the "no mesh, bail out"
  // guards for fullscreen passes, VSA-style draws and IBL precompute shaders.
  bool isProceduralDraw() const noexcept;

  // PIPELINE_STATE.VERTEX_COUNT / INSTANCE_COUNT, literal or evaluated this
  // frame through resolveIntExpression; nullopt when undeclared.
  std::optional<uint32_t> declaredVertexCount() const;
  std::optional<uint32_t> declaredInstanceCount() const;

  // Evaluate an integer-valued expression against the same variable
  // surface as resolveManualInvocationCount ($WIDTH_<inp> / $HEIGHT /
  // scalar inputs). Used for OUTPUTS.WIDTH / HEIGHT.
  // Returns `fallback` when the expression is empty, >=1 otherwise.
  int resolveIntExpression(const std::string& expr, int fallback) const;
  RawPipelineExpressionInputs expressionInputs() const;
  //! What the expressions last gave: they are asked every frame, and compiled
  //! again only when something they read has changed.
  mutable RawPipelineExpressionCache m_expressionCache;

  //! Runs `refresh`, then rebinds in every SRB the storage and uniform blocks
  //! whose buffer or range it changed. Returns whether the extent a borrowed
  //! block reports to $BYTESIZE_ / $COUNT_ changed.
  template <typename F>
  bool refreshStorageBuffers(F&& refresh);
  bool bindGeometryBuffersToAllSrbs(
      RenderList& renderer, QRhiResourceUpdateBatch& res);
  //! Follows the geometry's auxiliaries in the top-level AUXILIARY blocks
  //! (m_aux): every frame the range of a borrowed buffer and a name no longer
  //! published, on a geometry change another buffer or a CPU upload. Returns
  //! whether the passes must be rebuilt.
  bool refreshAuxiliaryBuffers(
      RenderList& renderer, QRhiResourceUpdateBatch& res, bool geometryChanged);

  // Issue the draw for the currently bound pipeline and SRB. When the input
  // geometry carries several sub-meshes with per-mesh aux buffers, this iterates
  // them and re-points the SRB bindings before each draw; single-sub-mesh and MDI
  // geometries delegate to the mesh's own draw(). The SRB is left on the last
  // sub-mesh's bindings, and the next runRenderPass rebinds from scratch.
  //
  // `pipeline` and `viewport` are the bound ones: when the ScenePreprocessor
  // marks alpha-blended draws and `pipeline` blends and writes depth, those
  // draws go last through blendPassPipeline(pipeline), which leaves the
  // command buffer on that pipeline.
  void drawWithPerMeshAuxRebind(
      QRhiGraphicsPipeline& pipeline, const QRhiViewport& viewport,
      QRhiShaderResourceBindings& srb, QRhiCommandBuffer& cb,
      const FallbackBindingPlan& plan = {});

  // The draws of a mesh whose commands have topologies of their own (the
  // points and lines of a scene next to its triangles), each with the bound
  // `pipeline` in its topology. The blended ones go last, as above.
  void drawTopologyRuns(
      const CustomMesh& mesh, QRhiGraphicsPipeline& pipeline,
      const QRhiViewport& viewport, QRhiShaderResourceBindings& srb,
      QRhiCommandBuffer& cb, const FallbackBindingPlan& plan);

  // A mesh of triangles or lines drawn as points: each vertex of a draw once,
  // in place of once per index (PointDraws). Nothing is made until a pipeline
  // draws points.
  void updatePointDraws(RenderList& renderer, QRhiResourceUpdateBatch& res, bool changed);
  void releasePointDraws();
  // drawSingleMesh(i, base, ...), with the lists of m_pointDraws for the
  // commands that have one when `pipeline` draws points.
  void drawMesh(
      const CustomMesh& mesh, std::size_t i, std::size_t base,
      const QRhiGraphicsPipeline& pipeline, QRhiCommandBuffer& cb,
      const FallbackBindingPlan& plan, DrawCommandRange range = {}) const;
  PointDraws m_pointDraws;
  bool m_pointDrawsMade{};
  QRhiBuffer* m_pointIndices{};
  QRhiBuffer* m_pointCommands{};

  // `pipeline` without depth write, for the alpha-blended draws; created on
  // first use, null when `pipeline` does not both blend and write depth.
  QRhiGraphicsPipeline* blendPassPipeline(QRhiGraphicsPipeline& pipeline);
  // `pipeline` with another topology and depth write; created on first use,
  // null when it cannot be.
  QRhiGraphicsPipeline* derivedPipeline(
      QRhiGraphicsPipeline& pipeline, QRhiGraphicsPipeline::Topology topology,
      bool depthWrite);
  void releaseDerivedPipelines(QRhiGraphicsPipeline* pipeline);
  struct DerivedPipeline
  {
    QRhiGraphicsPipeline* base{};
    QRhiGraphicsPipeline::Topology topology{};
    bool depthWrite{};
    QRhiGraphicsPipeline* pipeline{};
  };
  std::vector<DerivedPipeline> m_derivedPipelines;
  // The pipelines' QRhi: QRhiResource::rhi() is Qt 6.6+.
  QRhi* m_pipelineRhi{};


  ossia::small_vector<std::pair<Edge*, Pass>, 2> m_passes;

  ISFNode& n;


  int64_t meshChangedIndex{-1};
  //! Mesh::pipelineLayout the passes were made for.
  std::size_t m_pipelineLayout{};
  const Mesh* m_mesh{};
  const Mesh* currentMesh() const noexcept override { return m_mesh; }
  MeshBuffers m_meshbufs;

  // The passes that copy an output into each downstream edge's render target
  // draw with this: a quad, and one sampler per edge.
  RawPipelineOutputBlit m_blit;

  // Material block, model matrix and frame counter.
  RawPipelineUniforms m_uniforms;

  // Top-level AUXILIARY buffers: adopted from the geometry, placeholders,
  // persistent ping-pong pairs.
  using AuxiliarySSBO = RawPipelineAuxBuffer;
  RawPipelineAuxBuffers m_aux;

  // The `camera` block's buffer while a Camera is wired to the node's camera
  // input (ISFNode::cameraInput): packed from that scene's cameras and bound in
  // place of the `camera` auxiliary, whatever the geometry carries.
  RawPipelineCameraInlet m_cameraInlet;
  void updateCameraInlet(RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize);
  void dropCameraInletGeometry();

  // Storage images and the rest of the INPUTS storage trio -- storage_input for
  // SSBOs, csf_image_input for image2D/3D, uniform_input for UBOs -- declared in
  // the top-level INPUTS array. Wired through the shared IsfBindingsBuilder
  // helpers so the SRB binding type matches isf_emit_graphics_storage's GLSL.
  // m_auxiliarySSBOs carries only the AUXILIARY-block entries; the dual
  // population is deliberate while the AUXILIARY path still has its own dispatch.
  GraphicsStorageResources m_storage;
  // Where each family of bindings starts; firstStorage < 0 until computed.
  RawPipelineSlots m_slots;

  // Input samplers, geometry-carried and AUXILIARY textures, audio textures.
  using AuxTextureBinding = RawPipelineInputTextures::AuxTextureBinding;
  using AuxTextureAuxSampler = RawPipelineInputTextures::AuxTextureAuxSampler;
  RawPipelineInputTextures m_tex;
  std::vector<Sampler> allSamplers() const noexcept
  {
    return m_tex.allSamplers(n.descriptor());
  }

  //! With PRIMITIVE_DATA, `geometry` expanded into a non-indexed list, so the
  //! vertex index names the primitive; `geometry` otherwise.
  const ossia::geometry_spec& drawGeometry();
  ossia::geometry_spec m_primitiveGeometry;
  ossia::geometry_spec m_primitiveSource;
  int64_t m_primitiveSourceIndex{};
  uint64_t m_primitiveSourceHash{};
  std::vector<std::pair<const void*, int64_t>> m_primitiveSourceBuffers;
  bool m_warnedPrimitiveData{false};

  void applyModeTopology(
      QRhiGraphicsPipeline& ps, int mode,
      std::optional<QRhiGraphicsPipeline::Topology> geometry);
  void warnModeOverridesGeometry(
      std::optional<QRhiGraphicsPipeline::Topology> geometry,
      QRhiGraphicsPipeline::Topology drawn);
  int m_warnedModeTopology{-1};

  // isf::raw_raster_point_quads on D3D11 / D3D12: rebuild the pipeline's
  // vertex input to one instance per point and its topology to triangles,
  // and mark the plan so the draw issues 6 vertices per point.
  void applyPointQuads(
      const RenderList& renderer, QRhiGraphicsPipeline& ps, FallbackBindingPlan& plan);
  bool m_warnedPointQuads{false};

  // Emit the SRB bindings for m_tex.auxTextureSamplers, advancing `binding`.
  // Shared by initPass and initMRTPass so the two can never disagree about
  // how many slots a ladder consumes.
  // Whether this shader cannot be built on the current backend at all; warns
  // once.
  bool refusesBackend(const RenderList& renderer);
  bool m_backendRefusalLogged{false};
  //! The material or the model uniform buffer could not be created in
  //! initState: no pass is built.
  bool m_uniformsFailed{false};

  void requestIndirectCommandBuffers(
      QRhiGraphicsPipeline& ps, const QRhi& rhi, const QShader& vs,
      const QShader& fs);

  //! Calls f(QRhiShaderResourceBindings&) on every SRB a draw can go through:
  //! each pass's, then the per-invocation pool's. Null entries are skipped.
  template <typename F>
  void forEachSrb(F&& f)
  {
    for(auto& [e, pass] : m_passes)
      if(pass.p.srb)
        f(*pass.p.srb);
    for(auto* srb : m_invocations.srbs)
      if(srb)
        f(*srb);
  }

  struct PipelineChangingMaterial;
  //! What differs between the pipelines of the single-target pass and of the
  //! pass shared by every output.
  struct GraphicsPipelineRequest
  {
    const char* name{};
    //! Target whose depth and stencil attachments decide the depth state.
    const TextureRenderTarget& target;
    //! Render pass the pipeline draws into; the iterations' one when an
    //! execution model renders into per-iteration targets.
    QRhiRenderPassDescriptor* renderPass{};
    int colorCount{};
    int samples{};
    //! The pass shared by every output, as opposed to one output edge's.
    bool sharedTarget{};
    //! 0: not a multiview pipeline.
    int multiViewCount{};
    bool layer{};
    bool internalLayer{};
    //! The pass draws into the targets of an iterated execution model
    //! (PER_CUBE_FACE, PER_LAYER, PER_MIP), which have depth whatever
    //! `target` has.
    bool iteratedDepth{};
  };
  QRhiGraphicsPipeline* buildGraphicsPipeline(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const QShader& v,
      const QShader& s, QRhiShaderResourceBindings& bindings,
      const PipelineChangingMaterial& mat, const GraphicsPipelineRequest& req,
      FallbackBindingPlan& fallbackPlan);

  std::optional<AudioTextureUpload> m_audioTex;

  // MRT: internally-owned render target with multiple attachments
  TextureRenderTarget m_mrtRenderTarget;
  bool m_hasMRT{false};
  //! The targets hold a picture: they were drawn into since they were created.
  bool m_mrtDrawn{false};
  //! RenderList::frame of the last frame they were drawn in.
  int64_t m_mrtDrawnFrame{-1};
  //! RenderList::frame of the last frame the PERSISTENT pairs changed places in.
  int64_t m_persistentSwapFrame{-1};

  //! A "RUN_ONCE" shader has nothing to draw in this frame.
  bool runOnceDone(const RenderList& renderer) const noexcept;
  bool hasSomethingToDraw() const noexcept;
  //! Asked by update(): what comes next in this frame writes the storage.
  bool drawsThisFrame(const RenderList& renderer) const noexcept;

  //! RenderList::frame of the draw that read an event input's pulse, until the
  //! zero that follows it is uploaded.
  int64_t m_pulseDrawnFrame{-1};
  //! To call where the frame's material is drawn with, not where it is uploaded:
  //! update() runs for every cable, before the draw.
  void resetPulses(const RenderList& renderer);

  // "RUN_ONCE": what the node's own passes (the MRT path: PER_MIP,
  // PER_CUBE_FACE, PER_LAYER, several or sized outputs...) draw does not
  // depend on the frame. They run for the first kRunOnceFrames frames and
  // again after a control, an input texture, the geometry, a read buffer, the
  // model transform, the sinks or the passes themselves change.
  static constexpr int kRunOnceFrames = 2;
  int m_runOnceFrames{0};
  //! RenderList::frame of the last frame counted in m_runOnceFrames.
  int64_t m_runOnceLastFrame{-1};
  InputTextureIdentity m_runOnceInputs;
  int64_t m_runOnceMaterialIndex{-1};
  uint64_t m_runOnceSeen{0};
  uint64_t m_runOnceSkipped{0};
  uint64_t m_runOnceRuns{0};
  bool m_runOnceWarned{false};
  bool m_grabWarned{false};

public:
  //! Frames in which a "RUN_ONCE" shader did not run its passes. For tests.
  uint64_t runOnceSkippedFrames() const noexcept { return m_runOnceSkipped; }
  uint64_t pictureVersion() const noexcept override { return m_runOnceRuns; }

private:

  // Without the draw-count rung: the commands with their dead slots zeroed,
  // drawn by the plain indirect rungs (MeshBuffers::clampedIndirectBuffer).
  IndirectCountClamp m_countClamp;
  //! RenderList::frame of the last frame the count was clamped in.
  int64_t m_countClampedFrame{-1};
  // Whether the mesh pipelines' shaders bind a texture, which declines the
  // count rung on Metal (drawIndirectCountUsable). Until there is a pipeline,
  // assume they do.
  bool m_drawBindsTextures{true};
  int m_countPathLogged{0};
  const char* m_countClampLastRefusal{};

  // EXECUTION_MODEL (top-level, RAW_RASTER only).
  //   Single   default, one invocation, no extra loop.
  //   PerMip   one invocation per mip level of the TARGET output, each binding a
  //            per-mip render target so the draw writes only that mip;
  //            ProcessUBO.passIndex carries the mip index. Drives the
  //            prefiltered-GGX roughness sweep.
  //   PerLayer one invocation per array layer. Colour targets bind setLayer(i);
  //            depth targets render to a shared scratch and copyTexture into
  //            layer i after the pass, since Qt RHI 6.11 has no per-layer depth
  //            attachment. Drives shadow_cascades.frag.
  //   Manual   count decided every frame by evaluating a COUNT expression through
  //            the math_expression parser, with the same variable surface as CSF
  //            STRIDE and image-size expressions. All invocations share the MRT
  //            render target and the shader branches on ProcessUBO.passIndex.
  using ExecutionMode = RawPipelineExecutionMode;
  ExecutionMode m_executionMode{ExecutionMode::Single};

  // PerCubeFace state. The target OUTPUT is allocated with
  // QRhiTexture::CubeMap (6 implicit layers) and six per-face render
  // targets are built at init; runInitialPasses iterates them in order,
  // stamping the face index into ProcessUBO.passIndex. Shares the
  // m_perMipOutputIndex resolution path (same "which colour output is
  // the target" question) and reuses the m_mipRTs vector for storage
  // — interpretation is mode-dependent (mip level vs face index).
  int m_perCubeFaceOutputIndex{-1};

  // PerMip state. When PerMip is active the MRT target texture is
  // allocated with QRhiTexture::MipMapped and m_mipCount / m_mipRTs
  // point at per-level render-pass views of it. m_perMipOutputIndex is
  // the index into m_mrtRenderTarget{.texture, .additionalColorTextures}
  // being iterated. -1 in other modes.
  int m_perMipOutputIndex{-1};
  int m_mipCount{0};
  // PER_MIP on a MULTIVIEW shader whose view index is lowered to a uniform
  // (viewIndexNeedsPassIndexFallback): no draw amplifies over the views, so
  // every mip level is rendered once per view, into that view's layer / face.
  // m_mipRTs then holds m_mipCount * m_perMipViews targets, mip-major.
  int m_perMipViews{1};
  //! PER_LAYER promoted from a lowered MULTIVIEW: the loop runs once per view
  //! (shader board R39). 0 = every layer of the output.
  int m_perLayerViews{0};
  // PER_LAYER with a COUNT: the layers from this one on are clear. The ones
  // between COUNT and it are cleared by the next frame; layers just allocated
  // hold anything.
  static constexpr int kLayersUnknown = std::numeric_limits<int>::max();
  int m_perLayerDrawn{kLayersUnknown};
  struct MipRT
  {
    QRhiTextureRenderTarget* renderTarget{};
    QRhiRenderPassDescriptor* renderPass{};
    QRhiTexture* depth{}; // per-level depth — owned here.
    //! Colour attachments: every colour output, at its own location.
    int colorCount{1};
    //! Stand-ins for the outputs this iteration's size or shape excludes.
    std::vector<QRhiTexture*> scratch;
    //! Multisample colour buffers resolving into the attachments when the
    //! target declares SAMPLES (shader board R31) — owned here.
    std::vector<QRhiRenderBuffer*> msaa;
    int samples{1};
    //! Resolved pictures to copy into their level once the pass has ended,
    //! where the backend cannot resolve into a level other than the first.
    struct ResolveCopy
    {
      QRhiTexture* source{};
      QRhiTexture* destination{};
      int level{};
      int layer{};
    };
    std::vector<ResolveCopy> resolveCopies;
  };
  std::vector<MipRT> m_mipRTs;

  // PerLayer state. m_perLayerOutputIndex is the raw index into
  // descriptor().outputs[], depth-inclusive, unlike the colour-only
  // m_perMipOutputIndex / m_perCubeFaceOutputIndex. m_perLayerIsDepth picks the
  // path:
  //
  //   colour: m_mipRTs holds one entry per layer with a setLayer(i) attachment,
  //   structurally PER_CUBE_FACE with a variable layer count.
  //
  //   depth: identical, using QRhiTextureRenderTargetDescription::setDepthLayer
  //   (Qt >= 6.12) so the pass writes straight into layer i of the OUTPUT
  //   depth array. Below 6.12 that API does not exist and the mode is REFUSED
  //   with a diagnostic rather than silently producing an empty array -- see
  //   initMRTPass. m_perLayerDummyColor is the placeholder colour attachment
  //   some backends (GLES) require, shared by every layer's RT and sized to
  //   the render extent, never 1x1.
  int  m_perLayerOutputIndex{-1};
  bool m_perLayerIsDepth{false};
  QRhiTexture*              m_perLayerDummyColor{nullptr};

  // Manual state. Re-evaluated every frame in runInitialPasses.
  int m_manualCount{1};
  //! The last COUNT refused for being past kRawPipelineMaxInvocations; 0 when
  //! the last one was run.
  int m_manualCountRefused{0};
  //! The invocation pool could not grow: said once.
  bool m_invocationsWarned{false};

  // Per-invocation UBO + SRB pool for PER_MIP / PER_CUBE_FACE / MANUAL.
  //
  // A QRhi Dynamic UBO has a single slot per frame-in-flight: several
  // updateDynamicBuffer calls to one buffer within a frame overwrite each other,
  // so every draw that frame reads the last value and distinct PASSINDEX values
  // collapse to one.
  //
  // One UBO and one SRB per invocation, pre-built at init, lets the render loop
  // swap which SRB it binds. Index 0 is the main pass (pass.processUBO /
  // pass.p.srb); the vectors hold 1..N-1 and grow lazily, which MANUAL needs
  // since its count is per-frame dynamic.
  RawPipelineInvocationPool m_invocations;

  // Transparent CUBEMAP + MULTIVIEW shim: QRhi forbids setMultiViewCount on a
  // cube texture, so a shader declaring both renders into a hidden 2D
  // TextureArray -- the only shape multiview accepts -- and each layer is blitted
  // onto the matching cube face at the end of runInitialPasses. Downstream sees a
  // real samplerCube through textureForOutput(); the shadow array never leaves
  // this class.
  //
  //   m_cubeCopyShadowArray  6-layer TextureArray, UsedAsTransferSource, the
  //                          multiview render target
  //   m_cubeCopyCube         the public CubeMap
  //   m_cubeCopyOutputIdx    colour-attachment index taking the array-then-copy
  //                          path, -1 otherwise; one output per shader
  QRhiTexture* m_cubeCopyShadowArray{};
  QRhiTexture* m_cubeCopyCube{};
  int m_cubeCopyOutputIdx{-1};

  // The part of the material UBO for which changes
  // trigger a pipeline recreation (blend status etc.)
  static constexpr int size_of_pipeline_material = 32;
  alignas(4) char m_prevPipelineChangingMaterial[size_of_pipeline_material]{0};
  struct PipelineChangingMaterial
  {
    int32_t mode;         // tri, point, line
    int32_t enable_blend; // bool
    QRhiGraphicsPipeline::BlendFactor src_color;
    QRhiGraphicsPipeline::BlendFactor dst_color;
    QRhiGraphicsPipeline::BlendOp op_color;
    QRhiGraphicsPipeline::BlendFactor src_alpha;
    QRhiGraphicsPipeline::BlendFactor dst_alpha;
    QRhiGraphicsPipeline::BlendOp op_alpha;
  };
  static_assert(sizeof(PipelineChangingMaterial) == size_of_pipeline_material);


  // LAYER, per output edge: the draw goes into `targets` with the consumer's
  // depth attached read-only, then `resumeTarget` reopens the consumer's pass
  // for the resolve. `readDepthTarget` is the consumer's colour alone, for a
  // resolve sampling the consumer's depth.
  struct LayerTargets
  {
    std::vector<QRhiTexture*> targets;
    QRhiTextureRenderTarget* renderTarget{};
    QRhiRenderPassDescriptor* renderPass{};
    QRhiTextureRenderTarget* resumeTarget{};
    QRhiRenderPassDescriptor* resumePass{};
    QRhiTextureRenderTarget* readDepthTarget{};
    QRhiRenderPassDescriptor* readDepthPass{};
    QRhiTexture* depthInput{};
    QRhiTexture* depthPlaceholder{};
    QRhiSampler* sampler{};
    QColor clear;
    Pipeline clearTargets;
    Pipeline resolve;
    Pipeline resolveDepth;
    void release();
  };
  ossia::small_flat_map<Edge*, LayerTargets, 2> m_layers;
  bool m_warnedLayerFallback{false};

  TextureRenderTarget initLayerTargets(
      RenderList& renderer, const TextureRenderTarget& inlet, Edge& edge,
      QRhiResourceUpdateBatch& res);
  void initLayerResolve(RenderList& renderer, LayerTargets& t, QRhiBuffer* processUBO);
  void releaseLayerTargets(Edge* edge);
  void releaseLayerTargets();
  void applyLayerState(QRhiGraphicsPipeline& ps, bool depthAvailable, bool internal) const;
};
}
