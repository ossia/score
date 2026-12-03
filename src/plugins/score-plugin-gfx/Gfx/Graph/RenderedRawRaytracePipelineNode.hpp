#pragma once
#include <Gfx/Graph/ISFNode.hpp>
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

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * @brief Renderer of a RAW_RAYTRACE_PIPELINE shader (isf::descriptor::RawRaytrace).
 *
 * The sibling of RenderedRawRasterPipelineNode: same ports (input 0 is the
 * Geometry input, then the shader's INPUTS, then the optional Scene camera
 * input), same resources at the same bindings, through the same components
 * (RawPipeline*.hpp). What differs is what is done with them:
 *
 *  - the geometry becomes acceleration structures: one bottom level per mesh
 *    (per draw command when the geometry carries a CPU-side list of them),
 *    and one top level with an instance per bottom level. Unless the
 *    geometry publishes a structure under the name the shader traces, as the
 *    Scene Preprocessor does for `scene_tlas`: the node then traces that one
 *    and makes none;
 *  - the stages are compiled to SPIR-V outside QShaderBaker
 *    (rt/RtShaderCompiler.hpp) and made into a ray tracing pipeline with its
 *    shader binding table;
 *  - every OUTPUTS entry is a storage image the stages write, and
 *    vkCmdTraceRaysKHR runs in runInitialPasses, outside any pass, once per
 *    invocation of the EXECUTION_MODEL (Single or MANUAL);
 *  - the bindings are not a QRhi SRB but a native descriptor set per frame
 *    slot, pointed every frame at what the same binding list holds.
 *
 * Downstream nodes get the output textures through textureForOutput(), or
 * through one blit pass per outgoing edge (RawPipelineOutputBlit).
 *
 * The node provides mechanisms only: no camera ray, no shading, no sampling,
 * no accumulation policy. An accumulating shader declares a persistent INPUT
 * or AUXILIARY and reads ACCUMULATION_INDEX: the number of frames traced
 * since something its picture depends on last changed, 0 in the frame of the
 * change. What restarts it: the first frame of the renderer (so, a resized
 * output or an edited shader), a control of the shader (an event INPUT is
 * therefore a manual reset), the camera of the Camera input, an input
 * texture replaced by another or, by a node that says so (a video, a
 * RUN_ONCE shader: NodeRenderer::pictureVersion), drawn anew, the node's own structures rebuilt (geometry,
 * model transform), the launches of a MANUAL model changing, and for a
 * scene the RtPublishedTlas::sceneSerial of the structure it traces (content,
 * registry slots, cameras), its instance count or its being another
 * structure. And what the shader reads by name or through a buffer port: a
 * texture or a buffer the geometry publishes replaced by another, a buffer
 * the geometry carries on the CPU whose bytes changed, a buffer of an input
 * port replaced by another, and such a buffer written in place when its
 * writers say so (RenderList::bufferContentVersion). The buffers the geometry
 * of a traced scene publishes are not looked at that way: its sceneSerial
 * speaks for them, and their producer writes some in every frame.
 * Not seen: the pixels of an input texture that another node draws, or of a
 * material texture, changing in place, a buffer written in place by a producer that does not say when,
 * and a scene mesh rewritten in its GPU buffers (such a mesh is refitted
 * every frame whether it changed or not, so a rebuilt structure says
 * nothing).
 *
 * A change of the size the node draws at goes through releaseState() and
 * initState(): the stages, the pipeline, the descriptor sets and the bottom
 * levels do not depend on that size and are kept between the two (see
 * Stats::nativeKept); release() and the destructor give them up.
 *
 * Vulkan only, on a device created with the ray tracing extensions
 * (RenderState::caps.rayTracing.available). Anywhere else, and in a build
 * without SCORE_HAS_VULKAN_RAYTRACING, the node says why once and produces
 * nothing: textureForOutput() is null and no pass is drawn.
 */
struct SCORE_PLUGIN_GFX_TEST_EXPORT RenderedRawRaytracePipelineNode
    : score::gfx::NodeRenderer
{
  explicit RenderedRawRaytracePipelineNode(const ISFNode& node) noexcept;
  ~RenderedRawRaytracePipelineNode() override;

  void updateInputTexture(
      const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr) override;
  void updateInputSamplerFilter(const Port& input, const RenderTargetSpecs& spec) override;
  QRhiTexture* textureForOutput(const Port& output) override;

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;
  void release(RenderList& r) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& renderer) override;
  void
  addOutputPass(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeOutputPass(RenderList& renderer, Edge& edge) override;
  bool hasOutputPassForEdge(Edge& edge) const override;
  void addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeInputEdge(RenderList& renderer, Edge& edge) override;

  void runInitialPasses(
      RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge) override;
  void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) override;

  bool followsRenderSize() const noexcept override { return true; }

  void process(int32_t port, const ossia::transform3d& v) override;

  //! What the renderer has done so far. For tests and diagnostics.
  struct Stats
  {
    //! Why the node renders nothing; empty when it renders.
    std::string refusal;
    //! Stages whose SPIR-V was found next to the shader file / came from the
    //! external compiler or its cache.
    int precompiledStages{};
    int compiledStages{};
    //! Of compiledStages, those the compiler's cache had.
    int cachedStages{};
    //! Wall clock, in milliseconds, of getting the SPIR-V of the stages and
    //! of vkCreateRayTracingPipelinesKHR (the driver's own compilation).
    double spirvMs{};
    double pipelineMs{};
    //! vkCmdTraceRaysKHR calls recorded.
    uint64_t traces{};
    //! Bottom level builds queued, and frames in which the top level was built.
    //! Of the bottom level builds, blasRefits were updates in place of a
    //! structure whose positions moved and whose triangles did not.
    uint64_t blasBuilds{};
    uint64_t blasRefits{};
    uint64_t tlasBuilds{};
    //! Geometry buffers copied into device-address buffers: from the CPU,
    //! and on the GPU.
    uint64_t cpuUploads{};
    uint64_t gpuCopies{};
    //! Times the bytes of a mesh in CPU buffers were hashed: once per mesh
    //! and per frame in which one of its buffers is marked dirty.
    uint64_t contentHashes{};
    //! Bottom levels and instances of the last frame traced.
    uint32_t blasCount{};
    uint32_t instanceCount{};
    //! How many of the shader's acceleration structures were, in the last
    //! frame, structures the geometry publishes (the Scene Preprocessor's
    //! `scene_tlas`) rather than the node's own.
    uint32_t publishedStructures{};
    //! Frames not traced: a published structure was not usable in them, or
    //! something failed that the next frame may not meet again (said once
    //! per cause).
    uint64_t skippedTraces{};
    //! The stages, the pipeline, the descriptor sets and the bottom levels
    //! are those of before the last initState(): nothing was compiled or
    //! built again for it.
    bool nativeKept{};
    //! ACCUMULATION_INDEX of the last frame traced, and how many times it
    //! went back to 0 (the first frame counts).
    uint32_t accumulationIndex{};
    uint64_t accumulationResets{};
    //! ISF_RT_HIT_STAGES and ISF_RT_HIT_STAGE_SHARE of the last frame traced
    //! (rtHitStageUse).
    uint32_t hitStages{};
    float hitStageShare{1.f};
    //! GPU time, in milliseconds, of the acceleration structure work and of
    //! the traces of the last frame whose timestamps came back (a few frames
    //! old; 0 when that frame had none, or the device has no timestamps),
    //! and how many frames were timed. Also under "rt_accel" / "rt_trace"
    //! in RenderList::gpuTimings(); SCORE_RT_GPU_TIMING=N prints their mean
    //! every N frames.
    double accelGpuMs{};
    double traceGpuMs{};
    uint64_t gpuTimedFrames{};
  };
  const Stats& stats() const noexcept { return m_stats; }

private:
  struct Native;

  RawPipelineExpressionInputs expressionInputs() const;
  int resolveIntExpression(const std::string& expr, int fallback) const;
  QSize wantedOutputSize(const RenderList& renderer) const;

  //! Says why, once per reason, and leaves the node producing nothing.
  void refuse(std::string why);
  //! This frame is not traced, the next one is tried again: said once per
  //! cause. The outputs keep their last picture.
  void skipFrame(std::string why);
  bool active() const noexcept { return m_initialized && m_stats.refusal.empty(); }

  bool initNative(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void releaseNative();

  //! (Re)creates the output textures at the wanted size. True when they were
  //! replaced: the passes that copy them have to be rebuilt.
  bool ensureOutputs(RenderList& renderer, QRhiResourceUpdateBatch& res);
  //! Creates the INPUTS storage buffers and images this node owns and that
  //! are missing (ensureStorageResources).
  void ensureStorage(RenderList& renderer, QRhiResourceUpdateBatch& res);
  //! What the size expressions of the storage images read, the outputs' size
  //! aside, is not what it was the last time this was asked.
  bool storageSizesChanged(const RenderList& renderer);
  void releaseOutputs();
  void initBlitPass(RenderList& renderer, Edge& edge);
  void rebuildBlitPasses(RenderList& renderer);

  bool updateMaterials(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void updateCameraInlet(RenderList& renderer, QRhiResourceUpdateBatch& res);

  //! The samplers to bind, in m_samplers: valid until the next call.
  const std::vector<Sampler>& allSamplers()
  {
    m_tex.allSamplers(n.descriptor(), m_samplers);
    return m_samplers;
  }
  std::vector<Sampler> m_samplers;
  //! The bindings after the samplers (buildRawPipelineBindings), built every
  //! frame into the same storage.
  RawPipelineBindingList m_additional;
  //! The `camera` uniform block among m_aux.buffers, -1 without one.
  int m_cameraAux{-1};

  ISFNode& n;

  ossia::small_vector<std::pair<Edge*, Pass>, 2> m_passes;

  // The shared components, as in RenderedRawRasterPipelineNode.
  RawPipelineOutputBlit m_blit;
  RawPipelineUniforms m_uniforms;
  RawPipelineAuxBuffers m_aux;
  RawPipelineCameraInlet m_cameraInlet;
  GraphicsStorageResources m_storage;
  RawPipelineSlots m_slots;
  RawPipelineInputTextures m_tex;
  RawPipelineInvocationPool m_invocations;
  std::optional<AudioTextureUpload> m_audioTex;
  RawPipelineExecutionMode m_executionMode{RawPipelineExecutionMode::Single};

  //! Process UBO of invocation 0; the pool holds the others.
  QRhiBuffer* m_processUBO{};

  //! One per OUTPUTS entry (one when the shader declares none), all of
  //! m_outputSize.
  std::vector<QRhiTexture*> m_outputs;
  QSize m_outputSize;
  //! The output size the size expressions of the storage images read
  //! ($OUTPUT_WIDTH / $OUTPUT_HEIGHT): known before the outputs exist.
  QSize m_expressionOutputSize;
  //! RenderList size, for $RENDER_WIDTH / $RENDER_HEIGHT (wantedOutputSize).
  mutable QSize m_renderSize{};
  //! What the outputs' size expressions last gave (ensureOutputs), and a
  //! hash of what they were evaluated from.
  QSize m_wantedSize{};
  uint64_t m_outputSizesKey{0};
  //! The launches of a MANUAL execution model, as their expressions last
  //! gave them (runInitialPasses).
  int m_launchCount{1};
  ossia::small_vector<QSize, 8> m_launchSizes;
  uint64_t m_launchesKey{0};
  bool m_launchesKnown{false};
  //! rawPipelineExpressionKey for what the outputs' and the launches' size
  //! expressions can read now, $OUTPUT_WIDTH / $OUTPUT_HEIGHT aside.
  uint64_t expressionKey(const RenderList& renderer, bool bufferSizes) const;
  bool m_outputSizesKnown{false};
  //! An OUTPUTS size, a launch count or size reads the size of a buffer.
  bool m_outputSizeReadsBuffers{false};
  bool m_launchesReadBuffers{false};
  //! The size of a storage image reads something, and the size of a buffer.
  bool m_storageSizesRead{false};
  bool m_storageSizesReadBuffers{false};
  uint64_t m_storageSizesKey{0};
  //! What the other expressions last gave (storage image and buffer sizes).
  mutable RawPipelineExpressionCache m_expressionCache;
  //! The size outputs could not be created at: not tried again while it is
  //! the size wanted.
  QSize m_failedOutputSize{};
  //! RenderList frame of the last trace: once per frame, however many edges
  //! leave the node.
  int64_t m_tracedFrame{-1};
  //! The outputs hold a picture: a trace has run since they were created.
  bool m_outputsWritten{false};
  //! The model transform changed since the top level was last built.
  bool m_transformDirty{true};

  //! ACCUMULATION_INDEX: frames traced since the last restart.
  uint32_t m_accumulationIndex{0};
  //! Something that only happens outside runInitialPasses asks for a restart
  //! (the first frame, new outputs, an input texture replaced).
  bool m_accumulationRestart{true};
  //! The texture each input sampler was last pointed at (object and native
  //! handle): updateInputTexture with the same one is not a new input.
  std::vector<std::pair<QRhiTexture*, quint64>> m_inputTextureIdentity;
  //! What the previous frame was traced with: the controls, the Camera
  //! input's cameras, the published structures.
  uint64_t m_accumulationControls{0};
  uint64_t m_accumulationControlsNow{0};
  uint64_t m_accumulationCamera{0};
  uint64_t m_accumulationScene{0};
  //! The buffers the shader reads that this node does not own: which they
  //! are and, where it is known, what was last written to them.
  uint64_t m_accumulationBuffers{0};
  //! inputPictureVersions().
  uint64_t m_accumulationPictures{0};

  //! The geometry was said to have changed since the acceleration structures
  //! were last compared with it: another mesh list, or one of its buffers
  //! was marked dirty when it arrived, which another consumer may have
  //! cleared by now.
  bool m_cpuGeometryTouched{false};

  Stats m_stats;
  //! The refusal that was last logged.
  std::string m_loggedRefusal;
  //! Outputs that were said to have no picture to copy (initBlitPass).
  ossia::small_vector<const Port*, 2> m_unshownOutputs;
  std::string m_skipCause;

  std::unique_ptr<Native> m_native;
};
}
