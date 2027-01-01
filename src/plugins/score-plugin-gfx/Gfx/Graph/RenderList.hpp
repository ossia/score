#pragma once
#include <Gfx/Graph/CommonUBOs.hpp>
#include <Gfx/Graph/GpuTiming.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/Quirks.hpp>
#include <Gfx/Graph/TextureKind.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/hash_map.hpp>

#include <array>
#include <chrono>
#include <memory>

namespace Gfx
{
class AssetTable;
}
namespace score::gfx
{

class GpuResourceRegistry;
class OutputNode;
class VertexFallbackPool;
struct RenderListRayTracing;
struct RtGpuProfile;
/**
 * @brief List of nodes to be rendered to an output.
 *
 * This references all the score::gfx::Node that have an effect on a given output,
 * and manages all the matching renderers, as well as a few shared data, such
 * as output-specific UBOs, shared textures and buffers, etc.
 *
 * The score::gfx::Graph creates one RenderList per OutputNode in the graph.
 */
class SCORE_PLUGIN_GFX_EXPORT RenderList
{
  friend struct Graph;
private:
  QRhiCommandBuffer* m_currentCommands{};
  std::shared_ptr<RenderState> m_state;
  RenderListRayTracing* m_rayTracing{};
  bool m_rayTracingProbed{false};
  //! SCORE_GFX_GPU_PROFILE=N: GPU time of each node's passes. A diagnostic,
  //! made the first time a frame asks for it.
  RtGpuProfile* m_gpuProfile{};

public:
  explicit RenderList(OutputNode& output, const std::shared_ptr<RenderState>& state);
  ~RenderList();

  /**
   * @brief Initialize data for this renderer.
   */
  void init();

  /**
   * @brief Initial resource update batch.
   *
   * See QRhiResourceUpdateBatch::merge for documentation on this
   */
  [[nodiscard]] QRhiResourceUpdateBatch* initialBatch() const noexcept;

  /**
   * @brief Store a resource update batch to be submitted on the next render frame.
   *
   * Used by incremental edge additions that happen after the first render frame
   * (when the original m_initialBatch has already been consumed).
   */
  void setInitialBatch(QRhiResourceUpdateBatch* batch) noexcept { m_initialBatch = batch; }

  /**
   * @brief Submit the pending initial batch before destroying resources it may name.
   *
   * A QRhiResourceUpdateBatch stores raw QRhiBuffer / QRhiTexture pointers until
   * it is committed, and QRhiResource::deleteLater() outside a frame deletes
   * immediately. Graph mutations run between frames, so any path that tears down
   * renderer resources while this batch is outstanding must call this first;
   * otherwise the next render() submits updates naming freed resources.
   */
  void flushInitialBatch();

  /**
   * @brief Create buffers for a mesh and mark them for upload.
   *
   * The meshes used by the nodes are cached
   * (as most are just rendering on a full-screen triangle, which we can reuse).
   */
  MeshBuffers initMeshBuffer(const Mesh& mesh, QRhiResourceUpdateBatch& res);

  /**
   * @brief Update / upload this RenderList's shared data
   */
  void update(QRhiResourceUpdateBatch& res);

  /**
   * @brief Render every node in order.
   *
   * Never throws: a node that fails to build its pipeline, or any other
   * exception raised while recording, is caught and reported here rather than
   * escaping into the output node's frame bracket and, from there, into
   * QCoreApplication::notify.
   */
  void render(QRhiCommandBuffer& commands, bool force = false) noexcept;

  /// The command buffer render() is currently recording into, or null outside a
  /// frame. Strategies that must record raw-API commands (the Vulkan host-import
  /// upload) need it at update() time, where only the resource batch is passed.
  QRhiCommandBuffer* currentCommandBuffer() const noexcept
  {
    return m_currentCommands;
  }

  /// Whether render() is on the stack for this list. A render() entered while
  /// it is returns without recording anything.
  bool rendering() const noexcept { return m_rendering; }

  /**
   * @brief Release GPU resources owned by this render list
   */
  void release();

  /**
   * @brief Retire a buffer this render list's node owns.
   *
   * The free is deferred while any consumer still holds the buffer through
   * adoptBuffer(): the owner's release then only marks it orphaned, and the
   * last dropAdoptedBuffer() frees it. A consumer that borrowed the handle
   * therefore keeps binding a live object -- the last contents its producer
   * wrote -- until it re-reads the producer's geometry and lets go, instead
   * of binding a freed one.
   */
  void releaseBuffer(QRhiBuffer* buf);

  /**
   * @brief Borrow a buffer another node owns (a slot with owned == false).
   *
   * Every adoption is a reference in a process-wide registry: the pointer is
   * unique per QRhi and the owner is routinely on another render list, so the
   * registry is shared the same way the retirement registry is. The consumer
   * calls dropAdoptedBuffer() when its slot stops naming the buffer -- it
   * re-adopts, falls back to its own allocation, or releases its state -- and
   * an owner that has already released the buffer by then is what frees it.
   *
   * This is what makes the owned=false contract enforced rather than assumed:
   * a buffer with a live adoption cannot be freed, whatever the owner does.
   */
  static void adoptBuffer(QRhiBuffer* buf);
  /// @p rhi is the QRhi the caller renders with, which created @p buf.
  static void dropAdoptedBuffer(QRhi& rhi, QRhiBuffer* buf);

  /**
   * @brief Free a resource that a pending resource update batch may still name.
   *
   * QRhiResource::deleteLater() deletes at once when no frame is being
   * recorded, while the initial batch built by init() is only submitted on
   * the first frame. Outside a frame the resource is kept until a render list
   * on the same QRhi records or submits its next batch, or is released, or
   * the QRhi is destroyed. @p rhi is the QRhi that created @p res: before
   * Qt 6.5 a resource cannot name it.
   */
  static void releaseResource(QRhi& rhi, QRhiResource* res);
  /// Adoptions currently held, process-wide. Tests assert on this.
  static int adoptedBufferCount() noexcept;

  /**
   * @brief Buffers this render list has retired, for the bind-time liveness check.
   *
   * A consumer that adopted a producer's buffer with owned=false keeps a raw
   * pointer. If the producer retires it and the consumer never re-reads, the
   * pointer stays in the consumer's shader resource bindings: the rebuild is
   * gated on a hash of the pointers, and a pointer that goes dead without
   * changing hashes the same. Qt cannot catch it either -- its own generation
   * check reads m_id off the resource, so a freed resource cannot report it.
   *
   * Recording the retirement gives a liveness oracle that does not dereference
   * the pointer, which is what makes the failure deterministic instead of
   * dependent on whether the freed chunk has been reused yet.
   */
  /// True once the buffer has actually been freed. deleteLater() keeps the
  /// object alive until the end of the frame that retired it, so a binding
  /// made in that same frame still dereferences a live object: only a use in a
  /// LATER frame is a use-after-free. Counting the same-frame case made the
  /// oracle over-report by roughly an order of magnitude.
  static bool isRetiredBuffer(const QRhiBuffer* buf) noexcept;
  /// True from the moment of retirement, same frame included: the slot should
  /// stop pointing at it even while the object is still alive.
  static bool isRetiringBuffer(const QRhiBuffer* buf) noexcept;
  /// Name the buffer carried at retirement, while it was still alive: reading
  /// name() off a retired buffer is the dereference this check exists to avoid.
  static QByteArray retiredBufferName(const QRhiBuffer* buf);
  static int retiredBufferCount() noexcept;
  /// Forget a retirement recorded at this address: the caller holds a buffer
  /// it created and has not released, so the allocator handed the freed
  /// address back and the retirement no longer describes the object there.
  /// Without this a recycled address reads as a use-after-free.
  static void noteBufferLive(const QRhiBuffer* buf) noexcept;
  /**
   * @brief Content version of a GPU buffer, for consumers that copy it.
   *
   * A consumer that mirrors a producer's buffer (the Scene Preprocessor copies
   * GPU-resident meshes into its arena) cannot see writes to it: the handle is
   * the same before and after. A producer that knows when it writes says so
   * here, and the consumer copies only when the version moved.
   *
   * The version is 0 for a buffer nobody ever noted: its content is unknown,
   * and a consumer has to assume it changes every frame. Once a buffer has a
   * version, everything that writes it has to note the write: the producer
   * that owns it, and a node that writes it in place.
   *
   * Versions come from one counter: a buffer created at the address of a
   * freed one never shows the version its predecessor had. The entry of a
   * buffer goes when the buffer is retired (releaseBuffer).
   */
  static void noteBufferContent(const QRhiBuffer* buf) noexcept;
  /// For a writer that does not own the buffer (a node that writes a
  /// producer's buffer in place): moves the version of a buffer that has one,
  /// and leaves a buffer nobody vouches for unknown.
  static void noteBufferWritten(const QRhiBuffer* buf) noexcept;
  /// 0: unknown, assume it changes every frame.
  ///
  /// With a Qt whose QRhi tracks buffer writes (BufferWriteSerial.hpp) this is
  /// the buffer's own write serial, moved by QRhi for everything written
  /// through it: the two reports above then do nothing for that buffer, and a
  /// producer that forgets them costs nothing. Otherwise it is what they
  /// reported.
  static uint64_t bufferContentVersion(const QRhiBuffer* buf) noexcept;
  /// bufferContentVersion() for a hash of what was seen: where that is
  /// unknown, another value in each frame.
  uint64_t bufferContentStamp(const QRhiBuffer* buf) const noexcept
  {
    const uint64_t v = bufferContentVersion(buf);
    return v ? v : ~uint64_t(frame);
  }
  /// For a write QRhi cannot see: a native command recorded between
  /// beginExternal() and endExternal() (copyBuffer, clearBuffer, a ray
  /// tracing pipeline that writes a storage buffer). Where QRhi tracks the
  /// buffer its serial moves; elsewhere this is noteBufferWritten().
  static void noteNativeBufferWrite(QRhiBuffer* buf) noexcept;
  /// Whether bufferContentVersion(buf) comes from QRhi's own tracking.
  static bool bufferWritesTracked(const QRhiBuffer* buf) noexcept;
  /// True when @p buf may hold something else than when @p seen was taken
  /// from it, or when nothing is known about it; @p seen is brought up to date.
  static bool bufferContentChanged(const QRhiBuffer* buf, uint64_t& seen) noexcept
  {
    const uint64_t v = bufferContentVersion(buf);
    const bool changed = v == 0 || v != seen;
    seen = v;
    return changed;
  }
  /// The buffer is freed by other means than releaseBuffer().
  static void forgetBufferContent(const QRhiBuffer* buf) noexcept;
  /// For tests: with `false`, noteBufferContent() and noteBufferWritten() do
  /// nothing, as if no producer reported its writes. What is left is what
  /// QRhi tracks by itself. SCORE_GFX_NO_BUFFER_REPORTS in the environment
  /// starts the process that way.
  static void setExplicitBufferReports(bool enabled) noexcept;
  /// For tests: with `false`, the write serials of QRhi are not looked at, as
  /// with a Qt that has none. SCORE_GFX_NO_BUFFER_TRACKING in the environment
  /// starts the process that way.
  static void setBufferWriteTracking(bool enabled) noexcept;
  /// Advance the shared frame sequence and prune old retirements.
  static void noteFrameCompleted() noexcept;

  /// True when no buffer bound by @p srb has been retired. Warns naming each
  /// offender. Reads only the binding list, never the buffer objects.
  bool checkBindingsLive(
      const QRhiShaderResourceBindings& srb, const char* where) const noexcept;

  /// Same question without the warning or the counter: for callers that are
  /// about to repair the binding rather than report it.
  static bool hasRetiredBinding(const QRhiShaderResourceBindings& srb) noexcept;

  /// True when SCORE_GFX_STRICT_BINDINGS is set: a failed liveness check then
  /// throws instead of only warning.
  static bool strictBindingsEnabled() noexcept;

  /// How many stale bindings checkBindingsLive has seen, process-wide. Tests
  /// assert on this: the render loop swallows the strict-mode exception and
  /// carries on, so a violation is invisible from the frame result alone.
  static int staleBindingCount() noexcept;
  static void resetStaleBindingCount() noexcept;

  /**
   * @brief Check if the render size has changed in order to rebuild the pipelines.
   */
  bool maybeRebuild(bool force = false);

  /**
   * @brief Fast-path for pure viewport resize.
   *
   * Update state.outputSize to @p newOutputSize and state.renderSize to
   * @p newRenderSize, and mark the output's targets stale: the next render
   * frame rebuilds the output renderer and the passes drawing into it, then
   * the `rt_changed` block recreates the input render targets whose resolved
   * size follows the output and re-initialises only the renderers reading
   * them, and those allocating at the render size (followsRenderSize). Every
   * other renderer keeps its GPU state (feedback textures,
   * simulation buffers), which a release() + init() of the whole list would
   * wipe on every resize of the output.
   *
   * The two sizes are distinct: the output node owns the render size (the
   * `/rendersize` override, ScreenNode::setRenderSize), the platform owns
   * the output size (the swapchain). Callers pass both from the
   * RenderState the output node has already updated.
   *
   * Returns true on success. Returns false, and the caller must fall back
   * to recreateOutputRenderList, when:
   *   - either size is invalid
   *   - renderers vector is empty (RL not yet initialised)
   */
  bool resizeSwapchainSizedTargets(QSize newOutputSize, QSize newRenderSize);

  /**
   * @brief Obtain the texture corresponding to an output port.
   *
   * This is done by looking for the render target which corresponds to a given port.
   */
  TextureRenderTarget renderTargetForOutput(const Edge& edge) const noexcept;

  /**
   * @brief The texture a preview of @p port of @p node reads in this list.
   *
   * What the node's renderer exposes for the port, else the target it renders
   * into for one of its edges, one it renders alone into if there is one.
   * Null when there is none to sample.
   */
  QRhiTexture* previewSource(const Node& node, int port) const noexcept;

  /**
   * @brief The list that reads back the previews of @p port of @p node.
   *
   * The first output of the patch rendering the node that can sample the port
   * and has rendered lately (rendersLive), else the preview hub if it renders
   * the node, else none.
   */
  static const RenderList* previewHost(const Node& node, int port) noexcept;

  //! Whether this list rendered a frame lately. A hidden window or a slow
  //! output does not: its previews move to the hub meanwhile.
  bool rendersLive() const noexcept;

  /**
   * @brief Look up the render target for a given input port.
   *
   * All input render targets are created centrally before any node init()
   * so that they are available regardless of initialization order.
   */
  TextureRenderTarget renderTargetForInputPort(const Port& p) const noexcept;

  /**
   * @brief Whether the source of a cable is asked for its picture early.
   *
   * True when the sink of the cable is rendered before its source, or is the
   * source, as with the delayed cable that closes a loop, and another sink
   * after it: the inputs of the source are only up to date for the latter.
   */
  bool isEarlyRequest(const Edge& edge) const noexcept;

  BufferView bufferForInput(const Edge& edge) const noexcept;
  BufferView bufferForOutput(const Edge& edge) const noexcept;

  /**
   * @brief Adapts an image to the GPU limits / format
   *
   * e.g. Y direction, texture size limits...
   */
  QImage adaptImage(const QImage& in);

  /**
   * @brief Output node to which this RenderList is rendering to
   */
  OutputNode& output;

  /**
   * @brief RenderState corresponding to this RenderList
   */
  RenderState& state;

  using Buffers = std::pair<const Mesh* const, MeshBuffers>;
  Buffers acquireMesh(
      const ossia::geometry_spec&, QRhiResourceUpdateBatch& res, const Mesh* current,
      MeshBuffers currentbufs) noexcept;

private:
  //! Drops the acquireMesh cache entries nothing uses any more: the cache
  //! holds the last reference to their geometry and no renderer draws them.
  void sweepMeshCache() noexcept;

public:

  /**
   * @brief Nodes present in this RenderList, in order
   */
  std::vector<score::gfx::Node*> nodes;

  /**
   * @brief Renderers - one per node.
   */
  std::vector<score::gfx::NodeRenderer*> renderers;

  /** @brief Clear the renderers so that they get reinitialized on the next frame */
  void clearRenderers();

  /**
   * @brief Texture to use when a texture is missing (2D)
   */
  QRhiTexture& emptyTexture() const noexcept { return *m_emptyTexture; }

  /**
   * @brief Texture to use when a 3D (sampler3D) texture is missing
   */
  QRhiTexture& emptyTexture3D() const noexcept { return *m_emptyTexture3D; }

  /**
   * @brief Texture to use when a cubemap (samplerCube) is missing
   */
  QRhiTexture& emptyTextureCube() const noexcept { return *m_emptyTextureCube; }

  /**
   * @brief Texture to use when a 2D array (sampler2DArray) is missing
   */
  QRhiTexture& emptyTextureArray() const noexcept { return *m_emptyTextureArray; }

  /**
   * @brief Opaque white 2D texture, for an input whose missing texture must
   * not hide what it is applied to
   */
  QRhiTexture& whiteTexture() const noexcept { return *m_whiteTexture; }

  /**
   * @brief Empty texture of the view type an image input port samples
   */
  QRhiTexture& emptyTextureFor(const Port& in) const noexcept;

  /**
   * @brief Texture a GrabsFromSource port fed by its own node samples: the
   * previous-frame copy, or an empty texture of the port's kind when the
   * output is a depth or multisampled texture, which cannot be copied.
   * nullptr when the port is not self-fed.
   */
  QRhiTexture* selfFeedbackGrab(const Port& in) const noexcept;

  /**
   * @brief UBO corresponding to the output parameters:
   *
   *  - Render size
   *  - Per-API adjustments and globals
   */
  QRhiBuffer& outputUBO() const noexcept { return *m_outputUBO; }

  /**
   * @brief The output UBO for a pass rendering at `sampleCount` samples.
   *
   * Identical to outputUBO() but for MSAA_SAMPLES, which is the pass's own
   * sample count: a pass whose target is not at samples() (a raw raster
   * OUTPUT declaring SAMPLES, a single-sampled per-mip / face / layer
   * iteration) must not read the render list's (shader board U24). A count
   * <= 0 (unknown, e.g. a swap-chain wrapper) or one the device does not
   * support gives outputUBO().
   */
  QRhiBuffer& outputUBO(int sampleCount) const noexcept;

  /**
   * @brief Per-output GPU arena store for scene-graph source nodes.
   *
   * Returns a reference to the registry that owns the Camera / Light /
   * Material / PerDraw arena buffers. Source nodes (Camera, Light,
   * PBRMesh, …) allocate a slot from this registry at construction and
   * write their packed bytes into it at their own update().
   *
   * Persist-across-rebuild contract: the registry is owned by the
   * OutputNode (OutputNode::m_registry) and survives RenderList
   * rebuilds — the same registry pointer is observed by both the
   * pre- and post-rebuild RenderList for a given OutputNode. Consumers
   * that cache the registry pointer (e.g. ScenePreprocessor's
   * m_registry) can compare it against the new RL's registry on init()
   * and skip the cache wipe when it is unchanged.
   *
   * Valid between init() and release().
   */
  GpuResourceRegistry& registry() noexcept { return *m_registry; }

  //! Releases a renderer's state, first making the registry forget its port
  //! textures, which may be published as dynamic textures.
  void releaseRendererState(NodeRenderer& r);

  //! Frees a render target of this list or of one of its renderers, first
  //! making the registry forget its texture.
  void releaseOwnedTarget(TextureRenderTarget& rt);
  const GpuResourceRegistry& registry() const noexcept { return *m_registry; }

  /**
   * @brief Per-RenderList pool of neutral fallback vertex buffers for
   *        "REQUIRED: false" VERTEX_INPUTS whose upstream geometry does
   *        not provide a matching attribute.
   *
   * Valid between init() and release(). See VertexFallbackPool.hpp.
   */
  VertexFallbackPool& vertexFallbackPool() noexcept { return *m_vertexFallbackPool; }

  /**
   * @brief Per-RenderList GPU-timing collector.
   *
   * Renderers wrap their begin/endPass regions in `ScopedGpuTimer` to
   * attribute the CB-wide lastCompletedGpuTime to the named pass. The
   * result is one frame stale — see GpuTiming.hpp for details.
   */
  GpuTimings& gpuTimings() noexcept { return m_gpuTimings; }
  const GpuTimings& gpuTimings() const noexcept { return m_gpuTimings; }

  /**
   * @brief Session-wide asset decode cache.
   *
   * Set by Graph::createRenderList from GfxContext's AssetTable.
   * May be null on test RenderLists or after teardown. Consumers
   * must guard.
   */
  Gfx::AssetTable* assetTable() const noexcept { return m_assetTable; }
  void setAssetTable(Gfx::AssetTable* t) noexcept { m_assetTable = t; }

  /**
   * @brief A quad mesh correct for this API
   */
  const score::gfx::Mesh& defaultQuad() const noexcept;

  /**
   * @brief A triangle mesh correct for this API
   */
  const score::gfx::Mesh& defaultTriangle() const noexcept;

  /**
   * @brief Whether this list of rendering actions requires depth testing at all
   * 
   * e.g. it's not needed if we're just doing some generative shaders.
   */
  bool requiresDepth(const score::gfx::Port& p) const noexcept;
  bool anyNodeRequiresDepth() const noexcept { return m_requiresDepth; }

  int samples() const noexcept { return m_samples; }

  const Quirks& quirks() const noexcept { return m_quirks; }

  /**
   * @brief Put the render passes that follow in a command buffer of their own.
   *
   * For passes whose sample count is not ours to choose and which may be
   * empty. Must be called outside a pass.
   */
  void isolateFollowingPasses() noexcept;

  bool canRender() const noexcept { return m_ready; }

  QSize renderSize(const Edge* e) const noexcept;

  int64_t frame = 0;

  /**
   * @brief The native ray tracing device behind this list's QRhi and its
   * retire queue (Gfx/Graph/rt/RtRenderList.hpp).
   *
   * Null when the QRhi is not Vulkan, when its device was not created with
   * the ray tracing extensions (RenderState::caps.rayTracing.available), or
   * in a build without SCORE_HAS_VULKAN_RAYTRACING. The queue's clock is
   * `frame`; everything left in it is destroyed by release().
   */
  RenderListRayTracing* rayTracing();
  /// The same, without making it: null when no node of this list has asked
  /// for it yet.
  RenderListRayTracing* rayTracingIfCreated() const noexcept { return m_rayTracing; }
  /**
   * @brief Lets go of the scene's bottom-level structures (kept in the
   * registry, which outlives render lists) when nothing of this list traces
   * the scene any more.
   *
   * @param listIsNew the list was just built, its renderers not yet
   *        initialised: the structures of the previous list are kept when a
   *        node of this one asks for the scene's acceleration structure (a
   *        resize must not rebuild them). Otherwise, after an edit of a live
   *        list: they are kept while a Scene Preprocessor builds from them.
   */
  void releaseUnrequestedSceneStructures(bool listIsNew);
  // Year, month, day, seconds since midnight: the ISF DATE uniform.
  float currentDate[4]{};
  // Set by GfxContext::renderFrames, which then writes currentDate from its
  // step clock, until the next GfxContext::updateGraph(): keeps DATE off the
  // wall clock so a step renders deterministically.
  bool dateFromStepClock{false};

  void createAllInputRenderTargets();

  /**
   * @brief Mark this render list as fully built.
   *
   * Prevents maybeRebuild() from unnecessarily tearing down and
   * recreating all resources on the first render frame after
   * createRenderList() has already fully initialized everything.
   */
  void markBuilt() noexcept { m_built = true; m_lastSize = state.renderSize; }

  /**
   * @brief Is this render list currently coherent with its output's GPU objects?
   *
   * False until the list has been built, and between a forced invalidation and
   * the maybeRebuild() that runs on the next render frame; nothing outside the
   * rebuild may ask a renderer for a render target then.
   */
  [[nodiscard]] bool isBuilt() const noexcept { return m_built; }

  /**
   * @brief Are the output's targets waiting to be rebuilt on the next frame?
   *
   * True between an output resize or a change of the depth requirement and the
   * next render frame. The output node may already have replaced its
   * QRhiTextureRenderTarget / QRhiRenderPassDescriptor, so a pass drawing into
   * the output must not be built in that window; the frame builds them all.
   */
  [[nodiscard]] bool outputTargetsStale() const noexcept { return m_outputTargetsStale; }

  //! The output's targets are rebuilt on the next frame, with the passes
  //! drawing into them; the renderers keep their state.
  void markOutputTargetsStale() noexcept
  {
    if(m_built)
      m_outputTargetsStale = true;
  }

  /// Set the "any node requires depth" flag computed from the node graph.
  /// Either direction makes the output's targets stale: a rise leaves them
  /// without depth, a fall leaves every sink carrying a depth attachment
  /// nothing reads -- 33 MB per sink at 4K, for the rest of the session. Only
  /// the output and the passes drawing into it are rebuilt, not the renderers.
  void markRequiresDepth(bool value) noexcept
  {
    if(value != m_requiresDepth && m_built)
      m_outputTargetsStale = true;
    m_requiresDepth = value;
  }

  /// Notify that an edge was removed. Notifies renderers, releases RT if unused.
  ///
  /// @param preserveSinks Optional set of sink Ports that should keep their
  ///   input render target even if this edge was their only feed. Used by
  ///   batched edge updates (see GfxContext::incrementalEdgeUpdate) so that
  ///   inserting a filter between two nodes doesn't destroy and immediately
  ///   re-allocate the same RT when the old and new edges share a sink port.
  void
  onEdgeRemoved(Edge& edge, const ossia::hash_set<const Port*>* preserveSinks = nullptr);

  /// Remove the render target for a specific input port.
  void removeInputRenderTarget(const Port* port);

  /// Give every image input port fed by its own node a second render target,
  /// so the node never draws into the texture it samples.
  void ensureSelfFeedbackTargets();

  /**
   * @brief Resolve the downstream render target size for a node.
   *
   * Returns the largest width and the largest height across the texture
   * inlets this node renders into: the output node counts as the render
   * size, an inlet with an explicit size as that size, and an inlet without
   * one as the size it resolves to in turn, down the chain. Used as fallback
   * when a node's input port has no explicit render target size. Empty when
   * the node feeds no texture inlet of this render list.
   *
   * Entries of @p resolvedSpecs take precedence over the recursive resolution.
   */
  QSize resolveDownstreamSize(
      const Node* node,
      const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs)
      const noexcept;

  /**
   * @brief The render target specs of a texture inlet, with its size resolved.
   *
   * The inlet's own settings; without an explicit size, the size inherited
   * from downstream (resolveDownstreamSize), else the render size.
   */
  RenderTargetSpecs resolveInputRenderTargetSpecs(const Node& node, int32_t port) noexcept;

  /**
   * @brief As above, taking the inlets already in @p resolvedSpecs as resolved:
   * resolving every inlet sinks first then costs one step per cable.
   */
  RenderTargetSpecs resolveInputRenderTargetSpecs(
      const Node& node, int32_t port,
      const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs) noexcept;

private:
  void resolveAllInletSpecs(
      ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs) noexcept;
  QSize resolveInletSize(
      const Port& in,
      const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs,
      ossia::flat_set<const Node*>& visiting) const noexcept;
  QSize resolveDownstreamSize(
      const Node* node,
      const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs,
      ossia::flat_set<const Node*>& visiting) const noexcept;

  void renderImpl(QRhiCommandBuffer& commands, bool force);

  // Rendering failures repeat every frame: report the first one per
  // RenderList, then one in 600, instead of a line per frame.
  int m_renderFailures{};
  int m_nestedRenders{};
  bool m_rendering{};

  OutputUBO m_outputUBOData;


  QRhiResourceUpdateBatch* m_initialBatch{};
  void retireResourcesReleasedOutsideFrame() noexcept;

  // Scene-graph arena store (camera / light / material / per_draws buffers).
  // Persist-across-rebuild contract: ownership is on the OutputNode
  // (OutputNode::m_registry), so the registry — and all its arena
  // buffers, mesh slabs, texture-array channels, ScenePreprocessor
  // material/env slots — survives `Graph::recreateOutputRenderList`
  // (viewport resize / fallback rebuild). RenderList::init() either
  // calls GpuResourceRegistry::init() once (first RL on this output)
  // or adopts the populated state as-is (every subsequent rebuild).
  // RenderList::release() does NOT destroy it. OutputNode::releaseRegistry()
  // tears it down via destroyOwned() when its QRhi goes away.
  GpuResourceRegistry* m_registry{};

  // Pool of tiny shared vertex buffers used to satisfy "REQUIRED: false"
  // VERTEX_INPUTS whose upstream geometry is missing an attribute.
  // Same lifetime as m_registry.
  std::unique_ptr<VertexFallbackPool> m_vertexFallbackPool;

  // GPU-timing collector. Lives as long as the RenderList — outlives
  // individual renderers so per-pass measurements survive node churn.
  GpuTimings m_gpuTimings;

  // Session-wide asset decode cache. Non-owning; GfxContext is the
  // owner. May be null.
  Gfx::AssetTable* m_assetTable{};

  // Material
  QRhiBuffer* m_outputUBO{};
  // outputUBO(int): one copy per other supported sample count.
  std::vector<std::pair<int, QRhiBuffer*>> m_outputUBOBySamples;
  QRhiTexture* m_emptyTexture{};
  QRhiTexture* m_emptyTexture3D{};
  QRhiTexture* m_emptyTextureCube{};
  QRhiTexture* m_emptyTextureArray{};
  QRhiTexture* m_whiteTexture{};

  /**
   * @brief Cache of vertex buffers.
   */
  ossia::flat_map<Mesh*, MeshBuffers> m_vertexBuffers;

  ossia::flat_map<ossia::geometry_spec, Mesh*> m_customMeshCache;

  /**
   * @brief Centralized render targets for all image input ports.
   *
   * Created before any node init() so that they are available
   * regardless of initialization order (fixes delayed-edge feedback).
   */
  ossia::small_flat_map<const Port*, TextureRenderTarget, 8> m_inputRenderTargets;

  /**
   * @brief Second target for image input ports fed by their own node.
   *
   * The pass into such a port draws into `back` while the node samples the
   * port's input target; at the start of the next frame `back` is copied into
   * the input target with all its mip levels, or swapped with it when the
   * port samples depth, which QRhi cannot copy.
   */
  struct SelfFeedbackTarget
  {
    TextureRenderTarget back;
    bool written{};
  };
  ossia::small_flat_map<const Port*, SelfFeedbackTarget, 2> m_selfFeedbackTargets;

  // What was last drawn into for an input port, and by whom: a pass is only
  // left out (NodeRenderer::renderPassUnchanged) when the target is still
  // that one and its sources are the same ones. The objects are told apart
  // by QRhiResource::globalResourceId, which a target created at the address
  // of a destroyed one does not share.
  struct KeptInputTarget
  {
    quint64 renderTarget{};
    quint64 texture{};
    QSize size{};
    quint64 sources{};
    bool operator==(const KeptInputTarget&) const noexcept = default;
  };
  ossia::flat_map<const Port*, KeptInputTarget> m_keptInputTargets;

  // The targets of image inputs nothing is connected to, as they were when
  // they were last cleared: the clear is not repeated while the target is
  // the same object (QRhiResource::globalResourceId, which an object at a
  // reused address does not share) of the same size and format. Wiring the
  // port forgets the entry, so that the frame after a cable is removed
  // clears again.
  struct ClearedInputTarget
  {
    quint64 renderTarget{};
    quint64 texture{};
    QSize size{};
    int format{};
    int samples{};
    int frames{};
    bool same(const ClearedInputTarget& o) const noexcept
    {
      return renderTarget == o.renderTarget && texture == o.texture && size == o.size
             && format == o.format && samples == o.samples;
    }
  };
  ossia::flat_map<const Port*, ClearedInputTarget> m_clearedInputTargets;

  /**
   * @brief Copy of the node's own output for GrabsFromSource ports fed by
   * their own node, taken at the start of the frame and sampled instead of
   * the texture the node renders into.
   */
  ossia::small_flat_map<const Port*, QRhiTexture*, 2> m_selfFeedbackGrabs;

  //! Reads back the taps of the nodes this list renders, after they have
  //! rendered: see PreviewTap.
  void renderPreviewTaps(QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res);
  void releasePreviewTaps();
  //! What a tap draws into and reads back from, on this list's QRhi.
  struct PreviewTapTarget
  {
    std::weak_ptr<PreviewTap> tap;
    TextureRenderTarget rt;
    QRhiSampler* sampler{};
    Pipeline pipeline;
    MeshBuffers mesh;
    QRhiTexture* source{};
    //! The kind of texture the pipeline samples
    TextureKind kind{};
    //! And what its values are: one channel or depth is drawn as grey, with a
    //! sampler that does not filter, into a float target if not in [0, 1]
    TextureValues values{};
    //! What the last readback recorded writes into, when its frame completes
    std::shared_ptr<QRhiReadbackResult> readback;
    //! The last frame of the list that hosted the tap
    int64_t visited{-1};
    void release();
  };
  std::vector<PreviewTapTarget> m_previewTaps;
  //! The shaders the taps draw with, per kind of texture, as colour or as
  //! grey, compiled once
  std::array<std::array<std::pair<QShader, QShader>, 2>, texture_kind_count>
      m_previewShaders;
  //! The readbacks of taps gone away, kept until the frames that may still
  //! complete them have: on a swapchain a readback completes frames later.
  struct RetiredPreviewReadback
  {
    std::shared_ptr<QRhiReadbackResult> readback;
    int64_t until{};
  };
  std::vector<RetiredPreviewReadback> m_retiredPreviewReadbacks;
  void retirePreviewTap(PreviewTapTarget& t);
  std::chrono::steady_clock::time_point m_lastRender{std::chrono::steady_clock::now()};
  ossia::small_flat_map<const Port*, QRhiTexture*, 2> m_selfFeedbackPlaceholders;
  ossia::flat_set<const Port*> m_selfFeedbackWarned;

  /**
   * @brief Input targets created since the last frame, not yet
   * cleared.
   *
   * A new texture holds whatever memory the driver hands out, and a target can
   * be sampled before anything draws into it: the input of a node fed through
   * a delayed or cycle-breaking cable, the front of a self-fed port. Those
   * get a single clear pass at the start of the frame that follows their
   * creation (clearNewTargets), which costs a load-op clear and no staging
   * memory, whatever the size. The others are cleared by the pass that draws
   * into them, before anything reads them.
   */
  ossia::flat_set<const QRhiTexture*> m_targetsToClear;
  void clearOnFirstUse(const TextureRenderTarget& rt);
  void clearNewTargets(QRhiCommandBuffer& commands, QRhiResourceUpdateBatch& res);
  //! The nodes whose inputs can be read in a frame before they are drawn into:
  //! those that a cable to a node drawn before them reaches.
  ossia::flat_set<const Node*> nodesReadEarly() const;

  void updateSelfFeedbackTargets(QRhiResourceUpdateBatch& res);
  void updateSelfFeedbackGrabs(QRhiResourceUpdateBatch& res);
  void removeSelfFeedbackTarget(const Port* port);
  bool ensureSelfFeedbackTarget(const Port& in);

  void rebuildOutputTargets(QRhiResourceUpdateBatch& res);

  /**
   * @brief Last size used by this renderer.
   */
  QSize m_lastSize{};

  int m_minTexSize{};
  int m_maxTexSize{};
  int m_samples{1};
  Quirks m_quirks;

  bool m_warnedMixedDepthCompare = false;
  bool m_requiresDepth{};
  bool m_ready{};
  bool m_built{};
  bool m_outputTargetsStale{};
  bool m_renderSizeChanged{};
};

/**
 * @brief Texture format to use for images uploaded from the CPU
 *
 * BGRA8 where the backend has it, RGBA8 otherwise. QRhiGles2 asks for
 * GL_BGRA whenever a texture is BGRA8, and WebGL has no such format at all,
 * so uploading one there is an INVALID_ENUM and the image never appears.
 */
SCORE_PLUGIN_GFX_EXPORT
QRhiTexture::Format imageTextureFormat(const QRhi& rhi) noexcept;

/**
 * @brief Put an image in the byte order imageTextureFormat() asks for
 *
 * QRhi uploads a QImage's bits as-is, so the two have to agree.
 * Premultiplication is preserved: only the channel order changes.
 */
SCORE_PLUGIN_GFX_EXPORT
QImage adaptImageFormat(QImage img, QRhiTexture::Format fmt);
}
