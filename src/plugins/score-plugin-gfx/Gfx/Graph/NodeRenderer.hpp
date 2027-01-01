#pragma once
#include <Gfx/Graph/Node.hpp>

namespace score::gfx
{

/**
 * @brief Renderer for a given node.
 */
/// The buffers of a geometry, as geometryBuffers() finds them.
struct GeometryBuffers
{
  /// Of the GPU buffers the meshes are in and of how many elements they draw:
  /// another value when one was replaced under the same mesh_list.
  uint64_t identity{};
  /// Bytes the geometry carries on the CPU are marked as changed.
  bool cpuDirty{};
};
/// A mark on a buffer says that it may have changed, for as long as its
/// producer leaves it on: this tells whether it was replaced. Allocates
/// nothing.
GeometryBuffers geometryBuffers(const ossia::geometry_spec& spec) noexcept;

class SCORE_PLUGIN_GFX_EXPORT NodeRenderer
{
public:
  explicit NodeRenderer(const Node& node)
      : node{node}
  {
  }
  virtual ~NodeRenderer();

  virtual TextureRenderTarget renderTargetForInput(const Port& input);
  virtual BufferView bufferForInput(const Port& input);
  virtual BufferView bufferForOutput(const Port& output);

  //! Returns a texture owned by this renderer for a given output port.
  //! Used for GrabsFromSource ports (e.g. cubemaps) where the upstream
  //! node produces a texture directly rather than rendering into a
  //! downstream-provided render target.
  virtual QRhiTexture* textureForOutput(const Port& output);

  //! Updates the sampler texture for an input port.
  //! Called when the upstream texture may have changed (edge add, RT recreation).
  //! If the port has SamplableDepth and depthTex is non-null, the depth
  //! sampler (immediately after the color sampler) is also updated.
  virtual void updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr);

  //! An input that takes its source's texture as it is (GrabsFromSource) has
  //! no source that publishes one: its cable was removed, or its source
  //! withdrew the texture (textureForOutput is null) and may delete it. The
  //! input goes back to what it holds when unconnected, by default the render
  //! list's placeholder of its kind.
  virtual void clearInputTexture(RenderList& renderer, const Port& input);

  //! Updates the sampler filter/address settings for an input port.
  //! Called when the render target spec changes (e.g. linear → nearest).
  virtual void updateInputSamplerFilter(
      const Port& input, const RenderTargetSpecs& spec);

  //! Called when all the inbound nodes to a texture input have finished rendering.
  //! Mainly useful to slip in a readback.
  virtual void
  inputAboutToFinish(RenderList& renderer, const Port& p, QRhiResourceUpdateBatch*&);

  virtual void init(RenderList& renderer, QRhiResourceUpdateBatch& res) = 0;
  virtual void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
      = 0;

  virtual void runInitialPasses(
      RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge);

  virtual void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge);

  //! Whether what runRenderPass would draw for this edge in this frame is
  //! what it drew in the previous one. When every renderer drawing into a
  //! target says so, the RenderList leaves the target as it is: no pass.
  //! Asked after update().
  virtual bool renderPassUnchanged(const Edge& edge) const noexcept
  {
    (void)edge;
    return false;
  }

  //! For a consumer that keeps what it made from this renderer's picture
  //! ("RUN_ONCE" passes): moves when the picture is another one, also when it
  //! is drawn in the same texture. Stays at 0 for a renderer that cannot tell.
  virtual uint64_t pictureVersion() const noexcept { return 0; }

  //! The pictureVersion() of all that is connected to the image inputs, and
  //! the samples of the audio inputs.
  uint64_t inputPictureVersions(const RenderList& renderer) const noexcept;

  //! The depth compare this renderer's pipeline was built with.
  virtual QRhiGraphicsPipeline::CompareOp depthCompare() const noexcept
  {
    return QRhiGraphicsPipeline::Greater;
  }

  virtual void release(RenderList&) = 0;

  /**
   * @name Incremental lifecycle API
   *
   * These methods enable dynamic graph editing by splitting the init/release
   * lifecycle into edge-independent state and per-edge passes.
   *
   * Renderers that override these are incrementally updateable: adding or
   * removing an output edge only creates/destroys one pass, without touching
   * the rest of the renderer's GPU resources.
   *
   * Default implementations are no-ops.
   * @{
   */

  /// Initialize edge-independent state: material UBO, samplers, mesh, shaders.
  /// Called once when the renderer enters a RenderList.
  virtual void initState(RenderList& renderer, QRhiResourceUpdateBatch& res);

  /// Release edge-independent state.
  /// Called once when the renderer leaves a RenderList.
  virtual void releaseState(RenderList& renderer);

  /// Create a pass for a new output edge (pipeline, SRB, processUBO).
  virtual void addOutputPass(
      RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res);

  /// Remove the pass for a removed output edge.
  /// Pure-virtual: every concrete renderer must explicitly handle edge
  /// removal. Sinks (OutputNodeRenderer) and data-only renderers that
  /// store no per-edge GPU state can override with an empty body.
  virtual void removeOutputPass(RenderList& renderer, Edge& edge) = 0;

  /// Notify the renderer that a new input edge was connected.
  /// Typically updates sampler textures or geometry bindings.
  virtual void
  addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res);

  /// Notify the renderer that an input edge was disconnected.
  virtual void removeInputEdge(RenderList& renderer, Edge& edge);

  /// Check if this renderer already has an output pass for the given edge.
  virtual bool hasOutputPassForEdge(Edge& edge) const;

  /// Seed downstream consumers once at init-time with this renderer's
  /// current outputs. Default no-op. Halp scene/geometry producers (Camera,
  /// EnvironmentLoader, Light, …) override this to run their
  /// operator()() once during reconciliation and immediately push the result
  /// into each downstream sink's per-port scene cache. Otherwise a
  /// live-inserted producer's output only reaches `m_portScenes` when the next
  /// render frame's upstream scan fires its runInitialPasses, which can arrive
  /// after the sink's own frame-start cache snapshot.
  virtual void seedInitialOutputs(RenderList& renderer);

  /// Whether initState() allocates resources at the render size, beyond the
  /// passes drawing into downstream targets: a resize of the output then
  /// re-initialises the renderer even though none of its inputs changed.
  virtual bool followsRenderSize() const noexcept { return false; }

  /// The mesh this renderer draws when it came from RenderList::acquireMesh;
  /// the mesh cache keeps it alive while any renderer still points at it.
  virtual const Mesh* currentMesh() const noexcept { return nullptr; }

  /** @} */

  void checkForChanges()
  {
    // Use |= to preserve flags set externally (e.g. by reconciliation
    // or maybeRebuild). The flag is cleared by the renderer's update()
    // after processing, preventing infinite re-uploads.
    materialChanged |= node.hasMaterialChanged(materialChangedIndex);
    renderTargetSpecsChanged |= node.hasRenderTargetChanged(renderTargetSpecsChangedIndex);
  }

  /// Sync only the render target spec index without touching materialChanged.
  /// Used after initState() so the first render's checkForChanges() sees a
  /// material mismatch (triggering initial upload) but not a spurious rt_changed.
  void syncRenderTargetIndex()
  {
    node.hasRenderTargetChanged(renderTargetSpecsChangedIndex);
    renderTargetSpecsChanged = false;
  }

  void process(int32_t port, const ossia::geometry_spec& v);
  void process(int32_t port, const ossia::scene_spec& v);
  virtual void process(int32_t port, const ossia::transform3d& v);

  /// Source-aware overloads. `source_key` is an opaque identity of the
  /// upstream output port that produced this data (typically `edge.source`).
  /// Multiple producers converging on the same sink port each get their own
  /// storage slot, so their scenes accumulate additively instead of
  /// overwriting each other. Callers that don't care pass nullptr — all such
  /// callers then share a single per-port slot.
  /// Virtual: a renderer may need what the buffers said when the geometry
  /// arrived. Their marks are cleared by the first rasterizer that uploads
  /// the mesh, which may be before this renderer's update().
  virtual void
  process(int32_t port, const ossia::geometry_spec& v, const void* source_key);
  void process(int32_t port, const ossia::scene_spec& v, const void* source_key);

  /// The producer behind `source_key` has no scene any more: what it published
  /// on this port, which may name buffers it is about to free, is dropped.
  /// Nothing happens when it had published none.
  void withdrawScene(int32_t port, const void* source_key);

  /// Find the first geometry stored on the given sink port (across all
  /// sources). For single-producer-per-port consumers, which do not care
  /// which source produced it.
  const ossia::geometry_spec* findGeometryByPort(int32_t port) const
  {
    for(const auto& [k, v] : m_portGeometries)
      if(k.first == port)
        return &v;
    return nullptr;
  }

  /// Enumerate every scene_spec published on `port` (across all sources).
  /// Populated for ALL geometry/scene edges — raw geometry_spec deliveries
  /// are auto-wrapped into scene_specs and cached (see m_wrapCache), so the
  /// scene_state_ptr returned here is stable across frames when the input
  /// doesn't actually change. Callers doing scene-broadcast iterate this
  /// and check scene_state::dirty_index + state pointer for invalidation.
  template <typename F>
  void forEachSceneOnPort(int32_t port, F&& fn) const
  {
    for(const auto* kv : portScenesInEdgeOrder())
      if(kv->first.first == port && kv->second.state)
        fn(kv->second);
  }

  /// The scenes `scene` is the merge of, in merge order. Empty when `scene`
  /// is not that merge any more: an input was removed, or changed in place,
  /// since the last scene was published to this renderer, or `scene` was
  /// replaced (a transform3d input).
  ossia::small_vector<const ossia::scene_spec*, 4> mergedSceneInputs() const;

private:
  /// Recompute `this->scene` from the current per-port inputs, reusing the
  /// memoized merge when the set of input scene_state pointers is unchanged.
  void rebuildMergedScene();

  /// Drops the geometry and the scene that a source left on an input port.
  void forgetSource(int32_t port, const void* source_key);

  /// The m_portScenes entries in the order each input port keeps its edges:
  /// by Node::order of the source, then its id, then output index (see
  /// Edge::Edge). The map itself is sorted by the source Port's address, which
  /// changes from run to run,
  /// and merge_scenes is order-sensitive: the first input carrying an
  /// active camera wins.
  ossia::small_vector<const std::pair<std::pair<int32_t, const void*>, ossia::scene_spec>*, 4>
  portScenesInEdgeOrder() const;

public:

  const Node& node;

  /**
   * @brief The geometry to use
   *
   * If not set, then a relevant default geometry for the node
   * will be used, e.g. a full-screen quad or triangle.
   *
   * For backward compatibility with single-port nodes (GenericNodeRenderer,
   * RenderedRawRasterPipelineNode, etc.), this holds the last received geometry.
   * Multi-geometry-port nodes (CSF) should use m_portGeometries instead.
   */
  ossia::geometry_spec geometry;

  /// Per-(port, source) geometry storage. Multi-keyed so multiple upstream
  /// producers converging on the same sink port each get their own slot
  /// (additive merge rather than overwrite). The source_key is the upstream
  /// output Port pointer (opaque void*); nullptr is a valid single-slot key
  /// for legacy callers.
  using PortSourceKey = std::pair<int32_t, const void*>;
  ossia::small_flat_map<PortSourceKey, ossia::geometry_spec, 4> m_portGeometries;

  /**
   * @brief The scene to use (when receiving scene_spec data).
   *
   * When a geometry_spec is received, it is auto-wrapped into a scene_spec
   * so that downstream scene-aware renderers can always work with scenes.
   * Renderers that only handle geometry read the `geometry` field instead.
   */
  ossia::scene_spec scene;

  /// Per-(port, source) scene storage. See m_portGeometries comment.
  ossia::small_flat_map<PortSourceKey, ossia::scene_spec, 4> m_portScenes;

  /// The scene state and version each (port, source) last extracted its
  /// legacy geometry from, so an unchanged scene is not walked again.
  struct ExtractedFrom
  {
    std::shared_ptr<const ossia::scene_state> state;
    int64_t version{};
  };
  ossia::small_flat_map<PortSourceKey, ExtractedFrom, 4> m_portExtracted;

  /// Merge cache: the set of (scene_state pointer, version) pairs we
  /// last merged, and the resulting merged scene_spec. Keyed on BOTH
  /// pointer and version because halp-style producers (Camera,
  /// Environment, Light, …) keep a stable `m_state`
  /// shared_ptr and mutate its contents in place — keying on pointer
  /// alone would return a stale cached merge even after a slider moved.
  /// The version monotonically bumps on each producer update, so
  /// (ptr, version) changes whenever content changes.
  using MergeCacheKey = std::pair<const ossia::scene_state*, int64_t>;
  ossia::small_vector<MergeCacheKey, 4> m_mergeCacheInputs;
  ossia::scene_spec m_mergeCacheOutput;

  /// Cache the wrap_geometry_as_scene result per geometry_spec so a
  /// geometry source re-pushing the same geometry_spec every frame
  /// produces a stable wrapped-scene shared_ptr (otherwise every frame
  /// produces a new wrapper → merge cache miss → full re-upload).
  struct WrappedGeometry
  {
    ossia::geometry_spec geometry;
    ossia::scene_spec scene;
    /// Of the buffers the meshes had when they were wrapped: a producer may
    /// replace them in the mesh_list it published.
    uint64_t buffers{};
  };
  ossia::small_flat_map<PortSourceKey, WrappedGeometry, 4> m_wrapCache;

  int32_t nodeId{-1};
  bool materialChanged{false};
  bool geometryChanged{false};
  bool sceneChanged{false};
  bool renderTargetSpecsChanged{false};

  /// Guard for idempotent release — prevents double-release of GPU resources.
  /// Set to true at end of init(), cleared at start of release().
  bool m_initialized{false};

private:
  int64_t materialChangedIndex{-1};
  int64_t renderTargetSpecsChangedIndex{-1};
};

struct Pass
{
  // User-declared ctors (including the implicit ones spelled out here)
  // suppress -Wmissing-field-initializers on the many call sites that
  // brace-init this struct with three arguments.
  Pass() = default;
  Pass(TextureRenderTarget rt, Pipeline pi, QRhiBuffer* ubo)
      : renderTarget{std::move(rt)}, p{pi}, processUBO{ubo} {}
  // Compat for addons that build a pass from a bare Pipeline; such passes
  // fetch their render target through renderer.renderTargetForOutput(edge)
  // at draw time.
  Pass(Pipeline pi)
      : p{pi} {}

  TextureRenderTarget renderTarget;
  Pipeline p;
  QRhiBuffer* processUBO{};

  void release()
  {
    p.release();
    if(processUBO)
    {
      processUBO->deleteLater();
      processUBO = nullptr;
    }
    // renderTarget NOT released here — owned by RenderList
  }
};

using PassMap = ossia::small_vector<std::pair<Edge*, Pass>, 2>;
SCORE_PLUGIN_GFX_EXPORT
void defaultPassesInit(
    PassMap& passes, const std::vector<Edge*>& edges, RenderList& renderer,
    const Mesh& mesh, const QShader& v, const QShader& f, QRhiBuffer* processUBO,
    QRhiBuffer* matUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings = {});

SCORE_PLUGIN_GFX_EXPORT
void defaultPassesInit(
    PassMap& passes, const std::vector<Edge*>& edges, RenderList& renderer,
    const Mesh& mesh, const QShader& v, const QShader& f, QRhiBuffer* processUBO,
    QRhiBuffer* matUBO, std::span<const Sampler> samplers,
    const QRhiGraphicsPipeline::TargetBlend& blend,
    std::span<QRhiShaderResourceBinding> additionalBindings = {});

SCORE_PLUGIN_GFX_EXPORT
void defaultRenderPass(
    RenderList& renderer, const Mesh& mesh, const MeshBuffers& bufs,
    QRhiCommandBuffer& cb, Edge& edge, PassMap& passes);

//! Draws a mesh with the vertex bindings a pipeline built for it kept (see
//! Pipeline::plan).
SCORE_PLUGIN_GFX_EXPORT
void drawMeshWithPlan(
    const Mesh& mesh, const MeshBuffers& bufs, QRhiCommandBuffer& cb,
    const FallbackBindingPlan& plan) noexcept;

SCORE_PLUGIN_GFX_EXPORT
void quadRenderPass(
    RenderList& renderer, const MeshBuffers& bufs, QRhiCommandBuffer& cb, Edge& edge,
    PassMap& passes);

/**
 * @brief Generic renderer.
 *
 * Used for the common case of a single pass node with a vertex & fragment shader,
 * samplers, and a single render target.
 */
class SCORE_PLUGIN_GFX_EXPORT GenericNodeRenderer : public score::gfx::NodeRenderer
{
public:
  GenericNodeRenderer(const NodeModel& node) noexcept
      : NodeRenderer{node}
  {
  }

  virtual ~GenericNodeRenderer() { }

  //! The node's first Image outlet, or nullptr. Not always output[0].
  score::gfx::Port* imageOutlet() const noexcept;

  //! Samplers bound by the pass that draws @p edge. Every sampler of the node
  //! by default. A renderer whose outlets each carry their own texture (avnd
  //! CPU texture outputs: one sampler per outlet) returns only the sampler of
  //! the outlet the edge leaves from; otherwise every outlet would draw
  //! whatever sits at binding 3, i.e. the first one.
  virtual std::span<const Sampler> samplersForOutputEdge(const Edge& edge) const noexcept
  {
    return m_samplers;
  }

  ossia::small_vector<Sampler, 8> m_samplers;

  QShader m_vertexS;
  QShader m_fragmentS;

  //! What the fragment shader writes into the consumers' targets: straight
  //! colour (decoded images, video, CPU textures) is composited with the
  //! straight "over", premultiplied colour (a copy of a render target) with
  //! the premultiplied one.
  bool m_outputPremultiplied{false};

  // Pipeline
  PassMap m_p;

  // Per-renderer pipeline cache, keyed by the rp-desc's serializedFormat().
  // QRhi guarantees a pipeline can be used with any render target whose
  // rp-desc isCompatible with the pipeline's, and serializedFormat() is
  // documented as the in-memory comparison key for exactly that relation —
  // identical blobs ⇔ isCompatible. Keying by pointer instead would be
  // ABA-unsafe: a freshly allocated rp-desc can reuse the address of one
  // just destroyed, silently serving a pipeline built for a dead layout.
  //
  // Ownership: Pass::p.pipeline is NON-OWNING — the actual QRhiGraphicsPipeline
  // lives in this cache. Pass::p.srb is still per-edge and owned by the Pass.
  // GenericNodeRenderer::removeOutputPass and releaseState take care of
  // nulling Pass::p.pipeline before calling Pipeline::release() so it
  // does not try to deleteLater() a pointer we still own here.
  ossia::small_vector<
      std::pair<QVector<quint32>, QRhiGraphicsPipeline*>, 2>
      m_pipelineCache;

  // The vertex-binding plan every cached pipeline was built with. The cache
  // stores bare pipelines, so without this a hit would hand the Pass an empty
  // plan and the draw would bind the geometry's streams one-to-one against a
  // layout that was compacted.
  FallbackBindingPlan m_pipelinePlan;

  MeshBuffers m_meshbufs;

  QRhiBuffer* m_processUBO{};

  DefaultShaderMaterial m_material;

  const score::gfx::Mesh* m_mesh{};
  //! What defaultMeshInit set up: drawn again once the geometry input goes.
  const score::gfx::Mesh* m_initMesh{};
  const Mesh* currentMesh() const noexcept override { return m_mesh; }

  // Render loop
  void
  defaultMeshInit(RenderList& renderer, const Mesh& mesh, QRhiResourceUpdateBatch& res);
  void processUBOInit(RenderList& renderer);
  void defaultPassesInit(RenderList& renderer, const Mesh& mesh);
  void defaultPassesInit(
      RenderList& renderer, const Mesh& mesh, const QShader& v, const QShader& f,
      std::span<QRhiShaderResourceBinding> additionalBindings = {});

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& renderer) override;
  void addOutputPass(
      RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeOutputPass(RenderList& renderer, Edge& edge) override;
  bool hasOutputPassForEdge(Edge& edge) const override;

  void defaultUBOUpdate(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void defaultMeshUpdate(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;

  void defaultRelease(RenderList&);
  void release(RenderList&) override;

  void defaultRenderPass(
      RenderList&, const Mesh& mesh, QRhiCommandBuffer& commands, Edge& edge);

  void defaultRenderPass(
      RenderList&, const Mesh& mesh, QRhiCommandBuffer& commands, Edge& edge,
      PassMap& passes);

  void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) override;

  void updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr) override;
};

}
