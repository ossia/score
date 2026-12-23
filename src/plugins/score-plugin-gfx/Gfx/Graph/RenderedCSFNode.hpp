#pragma once
#include <Gfx/Graph/CsfExpressionCache.hpp>
#include <Gfx/Graph/GPUBufferScatter.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/InputTextureIdentity.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderedISFUtils.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_flat_map.hpp>
#include <ossia/detail/small_vector.hpp>

#include <optional>

namespace ossia { class math_expression; }

namespace score::gfx
{
//! The vertex format a CSF publishes for a geometry attribute of GLSL type
//! @p type: signed for int / ivecN (it was the unsigned format, shader board
//! C42), float4 for a type with no attribute format (bool, matrices, structs).
SCORE_PLUGIN_GFX_EXPORT
decltype(ossia::geometry::attribute::format) csfAttributeFormat(std::string_view type) noexcept;

//! Describes a CSF geometry attribute of GLSL type @p type in @p attr. A
//! scalar or vector gets its vertex format. A type with none (bool, matrices,
//! TYPES structs) is published as user_struct with its type name and std430
//! element size, instead of as a float4 nothing can read (C42).
SCORE_PLUGIN_GFX_EXPORT
void describeCsfAttribute(
    ossia::geometry::attribute& attr, std::string_view type,
    const isf::descriptor& d) noexcept;

//! Why a CSF attribute declared @p type cannot read @p upstream, or an empty
//! string when it can. A user_struct element is read only by the same type
//! at the same element size; a scalar or vector attribute is read by any
//! scalar or vector type (the scatter converts it, C40), never by a bool, a
//! matrix or a struct. There is no implicit conversion between the two.
SCORE_PLUGIN_GFX_EXPORT
QString csfAttributeRefusal(
    const ossia::geometry::attribute& upstream, std::string_view type,
    const isf::descriptor& d);


struct SCORE_PLUGIN_GFX_TEST_EXPORT RenderedCSFNode : score::gfx::NodeRenderer
{
  explicit RenderedCSFNode(const ISFNode& node) noexcept;

  virtual ~RenderedCSFNode();

  void updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex = nullptr) override;
  void updateInputSamplerFilter(const Port& input, const RenderTargetSpecs& spec) override;
  QRhiTexture* textureForOutput(const Port& output) override;

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge) override;
  void release(RenderList& r) override;

  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override;
  void releaseState(RenderList& renderer) override;
  void addOutputPass(
      RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeOutputPass(RenderList& renderer, Edge& edge) override;
  bool hasOutputPassForEdge(Edge& edge) const override;
  void
  addInputEdge(RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res) override;
  void removeInputEdge(RenderList& renderer, Edge& edge) override;
  bool followsRenderSize() const noexcept override;

  void runInitialPasses(
      RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge) override;

  void runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) override;

  std::vector<Sampler> allSamplers() const noexcept;

private:
  void initComputeSRBAndPasses(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void createComputePipeline(RenderList& renderer);
  //! Compute pipelines compiled and not yet given to the passes; the ones in
  //! `owned` are freed with it unless committed.
  struct CompiledComputePipelines
  {
    std::vector<std::unique_ptr<QRhiComputePipeline>> owned;
    std::vector<QRhiComputePipeline*> perPass;
    QString source;
    std::vector<std::vector<uint32_t>> spec;
    std::vector<bool> dispatchedCountPasses;
    int dispatchedCountBinding{-1};
  };
  //! Compiles one pipeline per pass against the current column layout,
  //! changing nothing in the node but the work-group uniform mode.
  bool compileComputePipelines(RenderList& renderer, CompiledComputePipelines& out);
  //! Makes `c` the node's pipelines, source and column specialization.
  void commitComputePipelines(CompiledComputePipelines& c);
  void createGraphicsPass(const TextureRenderTarget& rt, RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res);
  void updateDescriptorSet(RenderList& renderer, Edge& edge);
  void bindInputSampler(std::size_t samplerIndex, QRhiTexture* tex);
  void prepareSelfFeedbackInputs(RenderList& renderer, QRhiResourceUpdateBatch& res);

  // Expression evaluation helper. Sink: ossia::math_expression, or the one of
  // CsfExpressionCache that only gathers the values.
  template <typename Sink>
  void registerCommonExpressionVariables(
      Sink& e, ossia::small_pod_vector<double, 16>& data) const;

  //! Value of a size / dispatch expression, see CsfExpressionCache.
  std::optional<double> evaluateCached(const std::string& expr) const;
  //! The same with `$USER`, the control of this input port (-1: none).
  std::optional<double> evaluateCached(const std::string& expr, int userPort) const;
  mutable CsfExpressionCache m_expressionCache;
  //! By input port: several resources may be sized by the same text, each with
  //! its own `$USER`.
  mutable ossia::hash_map<int, CsfExpressionCache> m_userExpressionCache;
  mutable uint64_t m_expressionsCompiled{0};

  // Upper bound on the number of doubles registerCommonExpressionVariables (+
  // the small extra a caller adds, e.g. $USER) will emplace into the backing
  // vector. ossia::math_expression::add_constant stores a double& INTO that
  // vector, so the reserve MUST cover the full count: any emplace_back past
  // capacity reallocates and dangles every previously-registered reference.
  std::size_t expressionSymbolReserveCount() const noexcept;

  // Image management
  //! Each axis: its WIDTH / HEIGHT expression, else the first input image's,
  //! else `fallback` (the render size).
  QSize getImageSize(const isf::csf_image_input&, QSize fallback) const noexcept;
  QSize computeTextureSize(const isf::csf_image_input& img) const noexcept;

  // Buffer management methods
  int calculateStorageBufferSize(std::span<const isf::storage_input::layout_field> layout, int arrayCount) const;
  BufferView createStorageBuffer(
      RenderList& renderer, const QString& name, const QString& access, int64_t size);
  void updateStorageBuffers(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void recreateShaderResourceBindings(RenderList& renderer, QRhiResourceUpdateBatch& res);

  /// Buffers borrowed from upstream and bound straight into the compute SRB.
  std::vector<QRhiBuffer*> m_srbAdoptedBuffers;
  /// The previous build's, while buildComputeSrbBindings runs.
  std::vector<QRhiBuffer*> m_srbPreviousAdoptions;

  /// Drop every adoption taken by buildComputeSrbBindings. Idempotent.
  void dropSrbAdoptions(RenderList& renderer);
  /// Adopt `buf` for the SRB being built, reusing the previous build's.
  void adoptForSrb(QRhiBuffer* buf);

  // Single source of truth for the CSF compute SRB binding list. Walks the
  // descriptor's INPUTS / RESOURCES / AUXILIARIES in order and emits one
  // QRhiShaderResourceBinding per shader binding slot. Both
  // initComputeSRBAndPasses (init path) and recreateShaderResourceBindings
  // (re-emit path) call this so the two paths can never drift in their
  // emission order, indices, or fallback-on-missing-resource policy.
  // Binding 1 (ProcessUBO) is left as a nullptr placeholder; each caller
  // patches it per-pass. Output: appended to `bindings`.
  void buildComputeSrbBindings(
      RenderList& renderer, QRhiResourceUpdateBatch& res,
      QList<QRhiShaderResourceBinding>& bindings);
  int getArraySizeFromUI(const QString& bufferName) const;
  QString updateShaderWithImageFormats(QString current);

  // Geometry buffer management
  void updateGeometryBindings(RenderList& renderer, QRhiResourceUpdateBatch& res);

  void pushOutputGeometry(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge);
  void sendGeometry(
      RenderList& renderer, int outlet, const ossia::geometry_spec& geometry);
  //! "ENABLED_BY": reads its input, once per frame.
  void followEnabledBy();
  //! With "ENABLED_BY": the current mesh has no auxiliary of a name the shader
  //! only reads (a scene too large for this device's storage buffers, a
  //! geometry that is not a scene).
  bool missesAuxiliary() const;

  //! The mesh of an input port that a COPY_FROM reads, or null.
  const ossia::geometry* copyFromMesh(int port) const;

  //! Changes when what the COPY_FROM of an output resolve to must be looked up
  //! again; not when a producer only replaces its GPU buffers.
  uint64_t copyFromLayout(const isf::geometry_input& output) const;
  int resolveCountExpression(
      const std::string& expr, const isf::geometry_input& geo,
      const std::string& fieldName) const;
  int resolveDispatchExpression(const std::string& expr) const;

  BufferView bufferForOutput(const score::gfx::Port& output) override;

  struct ComputePass
  {
    QRhiComputePipeline* pipeline{};
    QRhiShaderResourceBindings* srb{};
    QRhiBuffer* processUBO{};
    // Hash of the last bindings vector applied to `srb`. Compared in
    // recreateShaderResourceBindings to skip a destroy+setBindings+
    // create cycle when the bindings haven't actually changed since the
    // previous frame. 0 = "never built / unknown" — first call always
    // rebuilds. See RenderedCSFNode.cpp recreateShaderResourceBindings.
    size_t srbBindingsHash{0};
    //! ProcessUBO slices processUBO holds: with REPEAT groups, one per
    //! dispatch of the pass in a frame, read through a dynamic offset.
    uint32_t uboSlices{1};
  };

  //! REPEAT groups (isf::descriptor::csf_repeats) unrolled for this frame: each
  //! dispatch in order, the ITERATIONINDEX it reads and the slice of its pass's
  //! ProcessUBO it reads it from.
  struct ScheduledDispatch
  {
    uint32_t pass{};
    int32_t iteration{};
    uint32_t slice{};
  };
  std::vector<ScheduledDispatch> m_schedule;
  //! Dispatches of each pass in m_schedule.
  std::vector<uint32_t> m_passDispatches;
  std::vector<int64_t> m_repeatCounts;
  //! A REPEAT count did not resolve to a dispatch count: no pass runs.
  bool m_scheduleRefused{false};
  std::string m_scheduleRefusal;
  //! Byte distance between two ProcessUBO slices.
  uint32_t m_uboStride{};
  //! Binding of the renderer UBO; those of the process and the material follow.
  //! 0, or on OpenGL the number of storage images, which come first there.
  int m_uboBinding{0};
  bool hasRepeats() const noexcept;
  void buildSchedule();
  void ensureProcessUBOSlices(RenderList& renderer);
  QRhiShaderResourceBinding processUBOBinding(QRhiBuffer* ubo) const noexcept;
  std::optional<double> evaluateExpression(const std::string& expr) const;

  struct GraphicsPass
  {
    Pipeline pipeline;
    QRhiSampler* outputSampler{};
    MeshBuffers meshBuffers;
  };

  ossia::small_vector<std::pair<Edge*, ComputePass>, 2> m_computePasses;

  // A shader that declares an acceleration structure (ray queries): QRhi has
  // no binding for one, so its passes run on a pipeline made natively from
  // the same SPIR-V (rt/RtCompute.hpp), with the pass's QRhi bindings and
  // the structures the geometry inputs publish. Nothing is made for the
  // other shaders.
  struct RayQueryState;
  struct RayQueryStateDeleter
  {
    void operator()(RayQueryState* state) const noexcept;
  };
  std::unique_ptr<RayQueryState, RayQueryStateDeleter> m_rayQuery;
  bool readsAccelerationStructures() const noexcept;
  //! False when the pass could not run (said once in the log).
  bool dispatchRayQueryPass(
      RenderList& renderer, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      const ComputePass& pass, int x, int y, int z);
  void releaseRayQueries(RenderList& renderer);
  ossia::small_vector<std::pair<Edge*, GraphicsPass>, 2> m_graphicsPasses;

  ISFNode& n;

  std::vector<Sampler> m_inputSamplers;
  std::vector<Sampler> m_audioSamplers;

  struct SelfFeedbackInput
  {
    std::size_t sampler{};
    std::size_t storage{};
    QRhiTexture* snapshot{};
    bool filled{false};
  };
  std::vector<SelfFeedbackInput> m_selfFeedbackInputs;
  AudioTextureUpload m_audioTex;

  // Storage buffers for compute shaders
  struct StorageBuffer
  {
    QRhiBuffer* buffer{};
    int64_t size{};
    int64_t offset{};
    int64_t lastKnownSize{}; // For dynamic resizing
    QString name;
    QString access; // "read_only", "write_only", "read_write"
    std::vector<isf::storage_input::layout_field> layout; // For size calculation
    bool owned{true}; // false when buffer comes from geometry auxiliary
    std::string buffer_usage; // "", "indirect_draw", "indirect_draw_indexed", "dispatch_args"
    //! PERSISTENT: `prev` is bound as `<name>_prev` and receives a copy of
    //! the buffer before each frame's passes.
    bool persistent{false};
    QRhiBuffer* prev{};
  };
  //! A writable geometry auxiliary's SIZE did not resolve this frame: the
  //! passes are skipped rather than dispatched over an undersized buffer.
  bool m_auxSizeUnresolved{false};
  std::vector<StorageBuffer> m_storageBuffers; // Contains both ins and outs
  //! Zero-filled UBO bound for a top-level uniform_input with nothing cabled,
  //! by input name, sized from its LAYOUT.
  ossia::hash_map<std::string, QRhiBuffer*> m_uniformPlaceholders;
  //! Why each uniform or storage input's last upstream was refused (U42), and
  //! each geometry attribute's ("input.attribute", C42): warned once per change.
  ossia::hash_map<std::string, QString> m_uniformRefusals;
  //! The extent the Buffer port of a read-only storage input or a uniform input
  //! publishes, by input name, which $BYTESIZE_ / $COUNT_ report: set as the
  //! bindings are built and again by refreshPortBlockExtents before the frame's
  //! expressions, -1 while the port feeds no buffer.
  ossia::hash_map<std::string, int64_t> m_portBlockExtents;
  //! Where each of those inputs reads its block: its port, and what a buffer
  //! must hold to back it (the same test the bindings apply).
  struct PortBlockSource
  {
    int port_index{};
    bool uniform{};
    int64_t min_size{};
  };
  ossia::hash_map<std::string, PortBlockSource> m_portBlockSources;
  //! The extents the producers publish this frame, before updateGeometryBindings
  //! and buildSchedule evaluate $BYTESIZE_ / $COUNT_: the bindings, which
  //! recorded them last frame, are only rebuilt after.
  void refreshPortBlockExtents(RenderList& renderer);
  bool m_warnedIndirectArgs{false};
  bool m_warnedIndirectNumWorkGroups{false};
  // Whether this node's compute shaders were built reading gl_NumWorkGroups
  // through the NUMWORKGROUPS_ uniform: decided when they are compiled (the
  // environment switch is read then), not again per dispatch.
  bool m_numWorkGroupsUniform{false};
  //! The passes whose gl_NumWorkGroups reads m_dispatchedCount, bound at
  //! m_dispatchedCountBinding: INDIRECT passes on D3D, see
  //! numWorkGroupsFromDispatchArgs(). Before each of their dispatches it gets
  //! the dispatch arguments, or the WORKGROUPS ceiling the CPU dispatches.
  std::vector<bool> m_dispatchedCountPasses;
  int m_dispatchedCountBinding{-1};
  QRhiBuffer* m_dispatchedCount{};
  bool m_warnedDispatchTooLarge{false};
  //! A storage buffer could not be allocated at its declared size this frame:
  //! the passes are skipped (updateStorageBuffers).
  bool m_storageUnallocated{false};
  bool m_warnedStorageUnallocated{false};


  // Only outs, matched with index in m_storageBuffers
  std::vector<std::pair<const score::gfx::Port*, int>> m_outStorageBuffers;

  // Storage images for compute shaders
  struct StorageImage
  {
    QRhiTexture* texture{};
    QRhiTexture* read_texture{}; //!< Previous-frame slot, only when persistent
    QString name;
    QString access; // "read_only", "write_only", "read_write"
    QRhiTexture::Format format{QRhiTexture::RGBA8};
    bool is3D{false};
    bool isCube{false};           //!< Writable cubemap (imageCube)
    bool persistent{false};       //!< Ping-pong this image across frames
    bool pending_initial_copy{false}; //!< First frame: _prev reads from `texture` too
    bool generate_mips{false};    //!< Run QRhi::generateMips after compute passes

    // Recorded binding slots in the compute SRB so that end-of-frame
    // swapping can call replaceTexture() without having to re-walk the
    // descriptor layout.
    int binding{-1};
    int prev_binding{-1};
  };
  std::vector<StorageImage> m_storageImages;

  // Only outs, matched with index in m_storageImages
  std::vector<std::pair<const score::gfx::Port*, int>> m_outStorageImages;

  // Geometry input bindings: SoA SSBOs created from incoming ossia::geometry
  struct GeometryBinding
  {
    // One SSBO per declared attribute in the geometry_input
    struct AttributeSSBO
    {
      QRhiBuffer* buffer{};       // GPU SSBO for this attribute (write target / primary)
      QRhiBuffer* read_buffer{};  // Separate read buffer for ping-pong (nullptr = use buffer for both)
      //! read_buffer is a per-frame snapshot, not a ping-pong half: a node
      //! promoted to owning a loop must trade it for a real pair.
      bool read_buffer_is_snapshot{false};
      bool warned_size_mismatch{false};
      bool warned_borrowed_pair{false};
      //! `buffer` is owned and holds what the attribute reads when the
      //! upstream lacks it (zeros or its DEFAULT), not upstream data.
      bool fallback{false};
      int64_t size{};             // Current buffer size in bytes
      int64_t offset{};           // Start of the attribute data in a borrowed buffer
      bool owned{true};           // true = we created it; false = referencing upstream gpu_buffer

      //! A read_write attribute on a GPU upstream works on an owned copy of
      //! restore_source, refreshed before the passes run every frame.
      QRhiBuffer* restore_source{};
      int64_t restore_offset{};
      int64_t restore_size{};
      bool restore_seen{false};
      std::string name;           // e.g. "position", "velocity"
      std::string access;         // "read_only", "write_only", "read_write"
      bool per_instance{false};   // true = sized by instance_count, false = sized by vertex_count
      const void* lastUploadSrc{};// CPU data pointer from last upload (for dedup)

      // GPU scatter state (used when format conversion is needed)
      QRhiBuffer* scatterStaging{};      // Staging SSBO for raw CPU data
      //! Upstream GPU buffer repacked into this slot every frame, borrowed.
      QRhiBuffer* scatter_source{};
      bool scatter_seen{false};
      int64_t scatterStagingSize{};
      GPUBufferScatter::PreparedOp scatterOp;
      GPUBufferScatter::Params scatterParams;
      bool scatterPending{false};        // true = needs dispatch this frame
    };

    // Structured SSBOs (or UBOs) that travel with the geometry (matched
    // by name against ossia::geometry::auxiliary_buffer entries). The
    // `is_uniform` flag mirrors the AUXILIARY request's kind: when true,
    // the buffer is bound as a std140 uniform block via
    // QRhiShaderResourceBinding::uniformBuffer; when false, as an std430
    // SSBO via bufferLoad / bufferStore / bufferLoadStore.
    struct AuxiliarySSBO
    {
      //! The one buffer the shader binds: `_in`, `_out` and the bare name all
      //! alias it, so there is no ping-pong half (shader board C45).
      QRhiBuffer* buffer{};
      int64_t size{};
      int64_t offset{};
      bool owned{true};
      //! A read_write auxiliary on a GPU upstream works on an owned copy of
      //! restore_source, refreshed before the passes run every frame.
      QRhiBuffer* restore_source{};
      int64_t restore_offset{};
      int64_t restore_size{};
      bool restore_seen{false};
      bool is_uniform{false};     // true = std140 UBO, false = std430 SSBO
      std::string name;
      std::string access;
      std::vector<isf::storage_input::layout_field> layout;
      std::string size_expr; // expression for flexible array count, may contain $USER

      //! isf::geometry_input::auxiliary_request::column_block: 1 = the COLUMNS
      //! row words (the upstream buffer, adopted), 2 = the column table.
      int column_block{0};
      //! Column table: what was last uploaded, and into which buffer.
      std::vector<uint32_t> column_table;
      QRhiBuffer* column_table_buffer{};
      //! Why columns read as absent, as last reported.
      QString column_refusal;
      //! The upstream layout the table was resolved against (its attributes;
      //! its inputs' buffer and offset, then its bindings' strides; its
      //! buffers), and the buffers it left bound: an unchanged upstream is not
      //! resolved again. Compared field by field, as upstream nodes may hand
      //! over a new geometry object every frame for the same layout.
      struct ColumnAttribute
      {
        std::string name;
        uint32_t byte_offset{};
        int format{};
        int binding{};
        int semantic{};
      };
      std::vector<ColumnAttribute> column_attributes;
      std::vector<int64_t> column_layout;
      std::vector<std::pair<const void*, int64_t>> column_buffers;
      //! The table was resolved against an upstream geometry.
      bool column_from_mesh{};
      QRhiBuffer* column_bound{};
    };

    // Auxiliary textures that travel with the geometry (resolved from
    // ossia::geometry::auxiliary_textures by name). Either sampled
    // (sampler*) or storage-image (image*). Shape-matched placeholder
    // used as fallback when no match exists on the incoming geometry.
    struct AuxiliaryTexture
    {
      QRhiSampler* sampler{};   // null for storage-image entries
      QRhiTexture* texture{};   // current bound handle (placeholder or upstream)
      bool mips_follow_texture{false}; // MIPMAP_MODE left out: see followTextureMips
      QRhiTexture* placeholder{}; // shape-matched empty from RenderList
      std::string name;
      int binding{-1};          // assigned at SRB build
      bool is_storage{false};
      std::string access;       // "read_only" / "write_only" / "read_write"

      // True when this binding allocated `texture` itself (write_only /
      // read_write storage image declared as a nested aux on a geometry
      // input — same lifecycle role as m_storageImages plays for top-
      // level csf_image_input outputs). Owned textures:
      //   - skip the per-frame upstream-resolution overwrite (we own
      //     the data, no upstream contributes);
      //   - get pushed into out_geo.auxiliary_textures by name so
      //     downstream consumers can resolve the live handle;
      //   - get deleted on release().
      bool owned{false};
    };

    std::vector<AttributeSSBO> attribute_ssbos;
    std::vector<AuxiliarySSBO> auxiliary_ssbos;
    std::vector<AuxiliaryTexture> auxiliary_textures;

    //! A RUNTIME geometry's two bindings (isf.cpp runtime_accessors).
    struct RuntimeSlot
    {
      QRhiBuffer* buffer{};
      int64_t size{};
      bool owned{true};
      QRhiBuffer* restore_source{};
      int64_t restore_offset{};
      int64_t restore_size{};
      bool restore_seen{false};
    };
    bool runtime{false};
    //! Owned: the header, presence words and draw records. The upstream's GPU
    //! draw records and GPU draw count are copied into it before the passes.
    RuntimeSlot runtime_info;
    //! The upstream's index buffer, borrowed, or an owned copy: CPU data
    //! uploaded when it changes, a GPU buffer the shader cannot bind copied
    //! every frame. Empty without one; runtime_info is bound in its place.
    RuntimeSlot runtime_index;
    //! The words runtime_info last received from the CPU.
    std::vector<uint32_t> runtime_words;
    //! Adopted GPU sources copied into runtime_info: draw records (to the
    //! record area, runtime_draw_bytes of them) and draw count (to word 5).
    QRhiBuffer* runtime_draw_source{};
    int64_t runtime_draw_bytes{};
    int64_t runtime_draw_offset{};
    QRhiBuffer* runtime_count_source{};
    int64_t runtime_count_offset{};
    //! The CPU index data runtime_index holds.
    const void* runtime_index_data{};
    int64_t runtime_index_bytes{};

    std::string input_name;    // RESOURCES[].NAME (e.g. "geoIn", "geoOut") — used by PER_VERTEX/PER_INSTANCE TARGET filtering
    int vertex_count{0};       // Number of elements (vertices) in the geometry
    int instance_count{1};      // Number of instances
    //! $ELEMENT_COUNT_ / $TRIANGLE_COUNT_: what the draws can reach, as far
    //! as the CPU knows (drawCapacity in RenderedCSFNode.cpp).
    int element_count{0};
    int triangle_count{0};
    int input_port_index{-1};   // Input port index for this binding (-1 = no input port, e.g. write_only generator)
    int outlet_index{-1};       // Geometry outlet this binding publishes on (-1 = none)
    //! Whether the input port's upstream is downstream of this node, as of
    //! Edge::generation == closesCycleGeneration.
    bool closesCycle{false};
    uint64_t closesCycleGeneration{~uint64_t{0}};
    bool has_output{false};     // true if any attribute is writable
    bool has_vertex_count_spec{false};   // true if vertex_count expression is set
    bool warned_multiple_cables{false};  // several cables on the input, reported once
    bool has_instance_count_spec{false}; // true if instance_count expression is set
    bool is_feedback_receiver{false};    // true = uses ping-pong double buffering for read_write attrs
    bool pending_initial_copy{false};    // first frame after read_buffer allocated: use same-buffer mode, then copy buffer→read_buffer

    // GPU buffers allocated by COPY_FROM (CPU→GPU upload). Owned by this binding,
    // must be released via renderer.releaseBuffer() since they escape into output geometry.
    std::vector<QRhiBuffer*> copyFromBuffers;

    // Persistent output geometry — reused across frames to avoid per-frame shared_ptr allocation.
    // Updated in-place; dirty_index incremented when structure or handles change.
    ossia::geometry_spec outputGeometry;
    int prev_vertex_count{-1};   // Track structural changes
    int prev_instance_count{-1};
    int prev_attribute_count{-1};
    int prev_upstream_attr_count{-1};
    int prev_upstream_aux_count{-1};
    int prev_mesh_count{-1};
    //! copyFromLayout() of the sources of the COPY_FROM of this output.
    uint64_t prev_copy_from{0};
    //! How the streams of the upstream mesh, forwarded in this output, are read.
    uint64_t prev_upstream_layout{0};
    //! The dirty_index of the upstream mesh list when the first mesh was
    //! last made or refreshed from it.
    int64_t upstream_seen{-1};
    //! Per further mesh: the mesh list its output mesh was copied from, and
    //! that list's dirty_index at the time.
    std::vector<std::pair<const ossia::mesh_list*, int64_t>> mesh_seen;

    struct OutputSlots
    {
      std::vector<int> declared;
      std::vector<std::pair<int, int>> forwarded;
      std::vector<int> auxiliary;
      std::vector<int> storage;
      //! COPY_FROM: a buffer published as it is in another geometry.
      struct copied_buffer
      {
        int slot{-1};
        int port{-1};
        int source_buffer{-1};
      };
      std::vector<copied_buffer> copied;
      int forwarded_aux_begin{0};
      int forwarded_aux_end{0};
    } outputSlots;

    QRhiBuffer* indirectBuffer{};       // StorageBuffer (+ IndirectBuffer on Qt 6.12+)
    int64_t indirectBufferSize{};
    int indirectCountResult{0};         // Resolved command count
    std::string indirectCountExpr;      // Expression string for dynamic re-resolve
    bool uses_indirect_draw{false};
    // INDIRECT: { DRAW_COUNT: true } — 16-byte buffer whose word 0 is the
    // GPU-written draw count, published via the "_indirect_draw_count"
    // auxiliary and consumed by the drawIndexedIndirectCount rung.
    QRhiBuffer* indirectCountBuffer{};
    bool uses_indirect_count{false};
  };
  std::vector<GeometryBinding> m_geometryBindings;
  //! The column tables the shader is specialized to, per geometry input with
  //! COLUMNS, as resolved now, each followed by the row length its data block
  //! is read as: an empty entry when the layout is not known (no upstream
  //! yet) or differs between the meshes read.
  std::vector<std::vector<uint32_t>> columnSpecialization() const;
  //! `src` with the COLUMNS accessors of each geometry input generated from
  //! `spec` (isf::column_accessors).
  QString specializeColumns(
      QString src, const std::vector<std::vector<uint32_t>>& spec) const;
  //! Recompiles the passes' pipelines, keeping their bindings.
  void rebuildComputePipelines(RenderList& renderer);
  std::vector<std::vector<uint32_t>> m_columnSpec;
  //! Bumped whenever a column table changes, or starts or stops being
  //! resolved against an upstream; the value m_columnSpec was computed at.
  uint64_t m_columnTablesGeneration{1};
  //! The table resolveColumns builds, kept for its capacity.
  std::vector<uint32_t> m_columnTableScratch;
  uint64_t m_columnSpecGeneration{0};
  bool m_hasColumns{false};
  //! false keeps the COLUMNS reads table-driven (tests compare the two).
  bool m_specializeColumns{true};

  //! The buffer of a write_only attribute of a geometry that is not worked on
  //! in place: always this node's own, filled by the shader and by nothing else.
  void updateWriteOnlyAttribute(
      RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
      int index, const isf::geometry_input::attribute_request& req,
      const ossia::geometry& mesh);

  //! Binds the COLUMNS blocks of `binding` to `mesh` (nullptr: no upstream).
  void resolveColumns(
      RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
      const isf::geometry_input& geo, const ossia::geometry* mesh);
  //! Fills the RUNTIME bindings of `binding` from `mesh` (nullptr: no upstream).
  void resolveRuntime(
      RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
      const isf::geometry_input& geo, const ossia::geometry* mesh);
  //! The words resolveRuntime builds, kept for its capacity.
  std::vector<uint32_t> m_runtimeScratch;

  // The meshes after the first of a multi-mesh upstream. Each one runs the
  // passes over its own geometry bindings and SRBs, which are swapped in
  // place of the first mesh's while it is updated, dispatched and pushed.
  struct MeshLayer
  {
    std::vector<GeometryBinding> bindings;
    std::vector<ComputePass> passes;
    int meshIndex{};
    bool auxSizeUnresolved{false};
    //! The mesh is forwarded as is: it lacks a required attribute, or an
    //! auxiliary an "ENABLED_BY" shader reads, or the first one has an
    //! INSTANCE_COUNT.
    bool passthrough{false};
  };
  std::vector<MeshLayer> m_meshLayers;
  //! Mesh of each upstream geometry the bindings currently read.
  int m_meshIndex{0};

  struct MeshLayerScope
  {
    RenderedCSFNode& self;
    MeshLayer& layer;
    MeshLayerScope(RenderedCSFNode& s, MeshLayer& l) noexcept;
    ~MeshLayerScope();
  };
  void swapMeshLayer(MeshLayer& layer) noexcept;
  int processedMeshCount() const;
  void updateMeshLayers(RenderList& renderer, QRhiResourceUpdateBatch& res);
  void releaseMeshLayer(RenderList& renderer, MeshLayer& layer);
  const ossia::geometry* upstreamMesh(int port) const noexcept;
  void runGeometryPasses(
      RenderList& renderer, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge, bool firstMesh);

  // One-time "CSF indirect dispatch: gpu|cpu-fallback" log guard (per node
  // instance, so per test session); see the dispatch site.
  bool m_loggedIndirectDispatch{false};
  /// Names this node in the bind-time liveness warning; built on first use.
  QByteArray m_liveCheckLabel;

  QRhiBuffer* m_materialUBO{};
  int m_materialSize{};

  //! Offsets and sizes of the ranged storage bindings, which qHash of a
  //! QRhiShaderResourceBinding does not cover.
  std::size_t m_srbRangeHash{};

  // Output texture for compute shader results
  QRhiTexture* m_outputTexture{};
  QRhiTexture::Format m_outputFormat{QRhiTexture::RGBA8};

  // Compute shader specifics
  QRhiComputePipeline* m_computePipeline{}; // Points to first pass pipeline (backward compat)
  QShader m_computeShader;
  QString m_computeShaderSource; // Template with ISF_LOCAL_SIZE_X/Y/Z placeholders
  std::vector<QRhiComputePipeline*> m_perPassPipelines; // One entry per pass (may share pipelines)
  std::vector<QRhiComputePipeline*> m_ownedPipelines;   // Unique pipelines for cleanup
  bool m_pipelinesDirty{true};

  // GPU buffer scatter (format conversion on GPU)
  GPUBufferScatter m_gpuScatter;
  bool m_gpuScatterAvailable{false};

  // True once at least one frame's worth of upstream rendering has happened
  // for this renderer's input textures. Used to gate generateMips() so we
  // don't trip a Vulkan validation error on freshly-allocated textures whose
  // layout is still PREINITIALIZED. Reset on init() / after release() so a
  // RenderList rebuild starts the cycle over.
  bool m_inputsHaveBeenWritten{false};

  // Once-per-frame guard for runInitialPasses. RenderList calls update() +
  // runInitialPasses() once per incoming edge of every sink port, so a CSF
  // feeding >=2 sinks would otherwise re-dispatch every compute pass and
  // double-swap the feedback SSBOs / persistent images per frame (simulation
  // advancing at N x). Keyed on renderer.frame (a monotonic counter) rather
  // than a reset-in-update() bool, because update() is interleaved per-port
  // before each runInitialPasses and would reset such a bool between edges.
  // Mirrors SimpleRenderedISFNode::m_lastMRTRenderFrame. Reset in release().
  int64_t m_lastRunFrame{-1};

  // "ENABLED_BY": the passes do not run, by its input or because the first
  // mesh misses an auxiliary; and for how many frames, until the outputs are
  // released (as long as the vertex memory of a scene keeps what is unused).
  static constexpr int kReleaseOutputsAfter = 300;
  std::string m_enabledByExpression;
  bool m_switchedOff{false};
  int m_framesOff{kReleaseOutputsAfter};
  // "RUN_ONCE": how many frames the passes have run since the shader was set
  // up or last changed (they stop after kRunOnceFrames), the node's control
  // changes seen so far, and how many frames were skipped.
  static constexpr int kRunOnceFrames = 2;
  int m_runOnceFrames{0};
  InputTextureIdentity m_runOnceInputs;
  int64_t m_runOnceMaterialIndex{-1};
  //! runOnceInputsSeen() as the passes last found it.
  uint64_t m_runOnceSeen{0};
  //! The geometries on the inputs: their mesh lists and buffers.
  uint64_t m_runOnceGeometry{0};
  //! Restarts the passes of a "RUN_ONCE" shader when a geometry input is
  //! another one than they last read.
  void followRunOnceGeometry();
  //! Of what the passes read that no control and no geometry input tells:
  //! the content of the borrowed buffers and the structures rays are traced
  //! against, and who is given what the passes write.
  uint64_t runOnceInputsSeen(RenderList& renderer) const;
  uint64_t m_runOnceSkipped{0};
  uint64_t m_runOnceRuns{0};

public:
  //! Frames in which a "RUN_ONCE" shader did not run its passes. For tests.
  uint64_t runOnceSkippedFrames() const noexcept { return m_runOnceSkipped; }
  uint64_t pictureVersion() const noexcept override { return m_runOnceRuns; }
  //! How many times a size / count / dispatch expression was compiled.
  uint64_t expressionsCompiled() const noexcept { return m_expressionsCompiled; }
  //! Bytes of the buffers of the first mesh's write_only attributes.
  int64_t writeOnlyBytes() const noexcept
  {
    int64_t bytes = 0;
    for(const auto& binding : m_geometryBindings)
      for(const auto& ssbo : binding.attribute_ssbos)
        if(ssbo.access == "write_only" && ssbo.buffer)
          bytes += ssbo.buffer->size();
    return bytes;
  }

private:

  int64_t m_frameIndexFrame{-1};
};

}
