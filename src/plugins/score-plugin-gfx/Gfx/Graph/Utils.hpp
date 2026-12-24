#pragma once
#include <Process/Dataflow/CableData.hpp>

#include <Gfx/Graph/BufferWriteSerial.hpp>
#include <Gfx/Graph/Mesh.hpp>
#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/Scale.hpp>
#include <Gfx/Graph/Uniforms.hpp>
#include <Gfx/Graph/VertexFallbackPlan.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_flat_map.hpp>

#include <score_plugin_gfx_export.h>

#include <QtCore/QDebug>

#include <atomic>
#include <span>

namespace isf
{
struct descriptor;
}

namespace isf
{
struct input;
}

namespace score::gfx
{
class Node;
class NodeModel;
struct Port;
struct RenderTargetSpecs;
class VertexFallbackPool;
struct Edge;
class RenderList;

/**
 * @brief RAII bracket for QRhi::beginOffscreenFrame / endOffscreenFrame.
 *
 * A frame that is begun is always ended, including when the scope is left by
 * an exception: QRhi keeps `inFrame` set otherwise and every later
 * beginFrame / beginOffscreenFrame on that QRhi silently does nothing for the
 * rest of the session.
 *
 * `beginOffscreenFrame` returns FrameOpSuccess *without writing the command
 * buffer* when a frame is already recording (qrhi.cpp only warns and returns
 * early), so success alone does not mean a frame was opened here. In that case
 * the scope owns nothing and must not end the frame that is already running.
 */
struct OffscreenFrame
{
  explicit OffscreenFrame(QRhi& rhi) noexcept
  {
    QRhiCommandBuffer* cb{};
    m_beginResult = simulateDeviceLost.load(std::memory_order_relaxed)
                        ? QRhi::FrameOpDeviceLost
                        : rhi.beginOffscreenFrame(&cb);
    if(m_beginResult == QRhi::FrameOpSuccess)
    {
      if(cb)
      {
        m_rhi = &rhi;
        m_commands = cb;
      }
      else
      {
        thread_local int nested = 0;
        if((nested++ % 600) == 0)
          qWarning() << "score.gfx: beginOffscreenFrame entered while a frame is "
                        "already recording; skipping this render (occurrence"
                     << nested << ")";
      }
    }
  }

  ~OffscreenFrame() noexcept { end(); }

  OffscreenFrame(const OffscreenFrame&) = delete;
  OffscreenFrame(OffscreenFrame&&) = delete;
  OffscreenFrame& operator=(const OffscreenFrame&) = delete;
  OffscreenFrame& operator=(OffscreenFrame&&) = delete;

  explicit operator bool() const noexcept { return m_commands; }
  QRhiCommandBuffer& commands() const noexcept { return *m_commands; }

  QRhi::FrameOpResult beginResult() const noexcept { return m_beginResult; }
  QRhi::FrameOpResult endResult() const noexcept { return m_endResult; }
  bool deviceLost() const noexcept
  {
    return m_beginResult == QRhi::FrameOpDeviceLost
           || m_endResult == QRhi::FrameOpDeviceLost;
  }

  QRhi::FrameOpResult end() noexcept
  {
    if(auto* rhi = m_rhi)
    {
      m_rhi = nullptr;
      m_commands = nullptr;
      m_endResult = rhi->endOffscreenFrame();
    }
    return m_endResult;
  }

  /**
   * @brief Test seam: while set, every new frame fails to begin with
   *        FrameOpDeviceLost without touching the QRhi.
   */
  static inline std::atomic_bool simulateDeviceLost{false};

private:
  QRhi* m_rhi{};
  QRhiCommandBuffer* m_commands{};
  QRhi::FrameOpResult m_beginResult{QRhi::FrameOpSuccess};
  QRhi::FrameOpResult m_endResult{QRhi::FrameOpSuccess};
};

/**
 * @brief Closes a swapchain frame if the scope is left without presenting it.
 *
 * Armed after a successful beginFrame and disarmed by release() once the
 * normal endFrame has run; the destructor only fires on the paths that never
 * reach it, where the alternative is a QRhi stuck in `inFrame` for good.
 */
struct SwapChainFrameGuard
{
  SwapChainFrameGuard(QRhi& rhi, QRhiSwapChain& swapChain) noexcept
      : rhi{&rhi}
      , swapChain{&swapChain}
  {
  }

  ~SwapChainFrameGuard() noexcept
  {
    if(rhi && rhi->isRecordingFrame())
      rhi->endFrame(swapChain, QRhi::SkipPresent);
  }

  SwapChainFrameGuard(const SwapChainFrameGuard&) = delete;
  SwapChainFrameGuard(SwapChainFrameGuard&&) = delete;
  SwapChainFrameGuard& operator=(const SwapChainFrameGuard&) = delete;
  SwapChainFrameGuard& operator=(SwapChainFrameGuard&&) = delete;

  void release() noexcept { rhi = nullptr; }

private:
  QRhi* rhi{};
  QRhiSwapChain* swapChain{};
};


/**
 * @brief Stores a sampler and the texture currently associated with it.
 *
 * `fallback` is the view-type-matched empty texture to bind when `texture`
 * becomes null (no upstream, feedback-loop short, disconnect race). It MUST
 * be one of `RenderList::emptyTexture() / emptyTexture3D() / emptyTextureCube()
 * / emptyTextureArray()` so the bound view type matches the shader's
 * sampler declaration. Leaving this null is only safe for plain sampler2D
 * slots — a samplerCube / sampler3D / sampler2DArray slot with a null
 * `fallback` will trip Vulkan viewType validation or, if the fallback
 * path upstream also produced null, crash with a VK_NULL_HANDLE descriptor
 * write.
 */
struct Sampler
{
  QRhiSampler* sampler{};
  QRhiTexture* texture{};
  QRhiTexture* fallback{};
  //! The sampler's mipmap mode is the texture's (followTextureMips) unless
  //! the inlet sets one: a cubemap input whose shader leaves MIPMAP_MODE out.
  bool mips_follow_texture{};
  //! The inlet sets the mipmap mode (U34), which then wins over following.
  bool mipmap_set{};
};

//! Points `s` at `tex`, re-creating its sampler first when its mipmap mode
//! follows the texture. Returns false when `s` already samples `tex`; the
//! caller then has no SRB to patch.
SCORE_PLUGIN_GFX_EXPORT
bool retargetSampler(Sampler& s, QRhiTexture* tex);

/**
 * @brief Data model for audio data being sent to the GPU
 */
struct AudioTexture
{
  ossia::hash_map<RenderList*, Sampler> samplers;

  std::vector<float> data;
  int channels{};
  int fixedSize{0};
  enum Mode
  {
    Waveform,
    FFT,
    Histogram
  } mode{};

  // Optional sampler config. Empty strings keep legacy defaults
  // (linear / clamp_to_edge). Populated by ISFNode from the parsed
  // audio_input::sampler (FILTER / WRAP). Useful for FFT reads where
  // NEAREST filtering avoids smearing adjacent bins.
  std::string filter;
  std::string wrap;
};

/**
 * @brief Port of a score::gfx::Node
 */
struct Port
{
  //! Parent node of the port
  score::gfx::Node* node{};

  //! Pointer to the corresponding data.
  void* value{};

  //! Type of the value
  Types type{};

  //! Optional setting flags
  Flag flags{};

  //! Edges connected to that port.
  std::vector<Edge*> edges;
};

/**
 * @brief Connection between two score::gfx::Port
 */
struct SCORE_PLUGIN_GFX_EXPORT Edge
{
  //! The sink port keeps its edges ordered by source (node id, output index),
  //! sources in the transparent QUEUE last: several cables into one input are
  //! drawn, and composited, in that order.
  Edge(Port* source, Port* sink, Process::CableType t);

  ~Edge()
  {
    generation.fetch_add(1, std::memory_order_relaxed);
    if(auto it = std::find(source->edges.begin(), source->edges.end(), this);
       it != source->edges.end())
      source->edges.erase(it);
    if(auto it = std::find(sink->edges.begin(), sink->edges.end(), this);
       it != sink->edges.end())
      sink->edges.erase(it);
  }

  Port* source{};
  Port* sink{};
  Process::CableType type{};

  //! Bumped whenever an edge is created or destroyed: lets per-frame code
  //! cache what it derives from the graph's connectivity.
  static inline std::atomic<uint64_t> generation{0};
};

//! Whether an input cabled to `output` samples the producer's own texture
//! (GrabsFromSource: a STATIC image, a cubemap, a volume) instead of having it
//! drawn into a render target. Producers that only draw into their consumers'
//! targets publish a texture of their own for those. A single-cable input that
//! asks for the source texture (Flag::SourceTexture) counts too.
inline bool outputGrabbedBySink(const Port& output) noexcept
{
  for(const Edge* e : output.edges)
    if(e && e->sink
       && ((e->sink->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource
           || (e->sink->flags & Flag::SourceTexture) == Flag::SourceTexture))
      return true;
  return false;
}

/**
 * @brief Useful abstraction for storing a graphics pipeline and associated resource bindings.
 */
struct Pipeline
{
  QRhiGraphicsPipeline* pipeline{};
  QRhiShaderResourceBindings* srb{};

  //! Which of the geometry's vertex bindings this pipeline kept, and in what
  //! order, plus the fallback bindings it appended. Empty/uncompacted means
  //! "bind every geometry input one-to-one", which is what the builders that
  //! do not compact expect. The fallback buffers are owned by
  //! VertexFallbackPool; the plan holds non-owning pointers.
  FallbackBindingPlan plan{};

  void release()
  {
    if(pipeline)
      pipeline->deleteLater();
    pipeline = nullptr;

    if(srb)
      srb->deleteLater();
    srb = nullptr;

    plan.clear();
  }
};

/**
 * @brief Useful abstraction for storing all the data related to a render target.
 */
struct TextureRenderTarget
{
  // The first five members must keep this order: out-of-tree addons
  // aggregate-initialize {texture, colorRenderBuffer, depthRenderBuffer,
  // renderPass, renderTarget}.
  QRhiTexture* texture{};                              // Primary color attachment (location 0)
  QRhiRenderBuffer* colorRenderBuffer{};
  QRhiRenderBuffer* depthRenderBuffer{};
  QRhiRenderPassDescriptor* renderPass{};
  QRhiRenderTarget* renderTarget{};

  std::vector<QRhiTexture*> additionalColorTextures;   // MRT: locations 1..N
  std::vector<QRhiRenderBuffer*> additionalColorRenderBuffers; // MRT: MSAA attachments for locations 1..N
  QRhiTexture* depthTexture{};                         // Sampleable depth (alternative to depthRenderBuffer)
  QRhiTexture* msDepthTexture{};                       // MSAA depth attachment when depthTexture is the resolve target

  // A 1×1 color texture allocated when the backend requires a color attachment
  // but the user only wants depth-only rendering. Owned by this RT.
  QRhiTexture* dummyColorTexture{};

  // Number of array layers on `texture` (1 = non-layered, >1 = texture array).
  int arrayLayers{1};

  // Multiview view count (0/1 = disabled).
  int multiViewCount{0};

  // Which layer of `texture`/`additionalColorTextures` this RT renders to.
  // -1 = not applicable (non-layered, or MultiView handles it automatically).
  int renderLayer{-1};

  operator bool() const noexcept { return texture != nullptr || dummyColorTexture != nullptr || depthTexture != nullptr; }

  int colorAttachmentCount() const noexcept
  {
    if(texture)
      return 1 + (int)additionalColorTextures.size();
    if(dummyColorTexture)
      return 1;
    return 0;
  }

  // Whether the depth attachment has a stencil aspect: a depth-stencil
  // renderbuffer, or a D24S8 / D32FS8 depth texture. The D32F targets the
  // engine creates for 3D rendering have none.
  bool hasStencil() const noexcept
  {
    if(depthRenderBuffer)
      return depthRenderBuffer->type() == QRhiRenderBuffer::DepthStencil;
    for(const QRhiTexture* t : {depthTexture, msDepthTexture})
    {
      if(!t)
        continue;
      switch(t->format())
      {
        case QRhiTexture::D24S8:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        case QRhiTexture::D32FS8:
#endif
          return true;
        default:
          return false;
      }
    }
    return false;
  }

  // Returns the actual MSAA sample count of this render target, or -1 if it
  // cannot be determined from the stored fields. Callers must treat -1 as
  // "unknown — fall back to the renderlist's global sample count".
  //
  // Lookup priority:
  //   1. colorRenderBuffer (owned MSAA attachment — always authoritative).
  //   2. texture (single-sample resolve target OR non-MSAA render target).
  //   3. depthTexture (depth-only RTs).
  //   4. msDepthTexture (MSAA depth attachment when depth resolve is used).
  //   5. renderTarget — BUT only when this RT genuinely owns its attachments
  //      (colorRenderBuffer/texture/depthTexture set). A "bare" RT that only
  //      carries renderTarget + renderPass (e.g. a swap-chain wrapper
  //      returned by QRhiSwapChain::currentFrameRenderTarget()) is NOT
  //      queried because swap-chain render-target objects lazily write
  //      their sampleCount only when createOrResize() runs — any read before
  //      that returns the default 1, which would silently mismatch a
  //      multi-sample renderPassDescriptor and produce
  //      VUID-VkGraphicsPipelineCreateInfo-multisampledRenderToSingleSampled-06853.
  //   6. Otherwise return -1 so the caller uses RenderList::samples(), which
  //      IS authoritative for externally-managed swap-chain RTs (it drove
  //      the swap-chain sample count in the first place).
  int sampleCount() const noexcept
  {
    if(colorRenderBuffer)
      return colorRenderBuffer->sampleCount();
    if(texture)
      return texture->sampleCount();
    if(msDepthTexture)
      return msDepthTexture->sampleCount();
    if(depthTexture)
      return depthTexture->sampleCount();
    // renderTarget alone without any owned attachment = swap-chain wrapper.
    // Its sampleCount is unreliable pre-createOrResize; fall through.
    return -1;
  }

  void release()
  {
    if(texture || dummyColorTexture || depthTexture)
    {
      // Use deleteLater() for all GPU resources: Qt RHI commands are async
      // and resources may still be referenced by in-flight frames until
      // endFrame() completes. deleteLater() defers actual destruction to
      // the next beginFrame().
      if(texture)
        texture->deleteLater();
      texture = nullptr;

      if(dummyColorTexture)
        dummyColorTexture->deleteLater();
      dummyColorTexture = nullptr;

      for(auto* t : additionalColorTextures)
        t->deleteLater();
      additionalColorTextures.clear();

      if(colorRenderBuffer)
        colorRenderBuffer->deleteLater();
      colorRenderBuffer = nullptr;

      for(auto* rb : additionalColorRenderBuffers)
        rb->deleteLater();
      additionalColorRenderBuffers.clear();

      if(depthRenderBuffer)
        depthRenderBuffer->deleteLater();
      depthRenderBuffer = nullptr;

      if(depthTexture)
        depthTexture->deleteLater();
      depthTexture = nullptr;

      if(msDepthTexture)
        msDepthTexture->deleteLater();
      msDepthTexture = nullptr;

      if(renderPass)
        renderPass->deleteLater();
      renderPass = nullptr;

      if(renderTarget)
        renderTarget->deleteLater();
      renderTarget = nullptr;
    }
  }
};

/**
 * @brief Image data and metadata.
 */
struct Image
{
  QString path;
  std::vector<QImage> frames;
};

/**
 * @brief Whether a texture with more than one sample can be created.
 *
 * Stricter than QRhi::MultisampleTexture on OpenGL, where the backend
 * allocates them with glTexStorage2DMultisample (GL 4.3 / ES 3.1) whatever
 * the context version.
 */
SCORE_PLUGIN_GFX_EXPORT
bool multisampleTextureSupported(QRhi& rhi) noexcept;

/**
 * @brief Whether a pipeline can render several views in one draw.
 *
 * Stricter than QRhi::MultiView on OpenGL, where the shader also has to
 * compile (score::openGLCompilesMultiviewShaders).
 */
SCORE_PLUGIN_GFX_EXPORT
bool multiviewSupported(QRhi& rhi) noexcept;

/**
 * @brief Whether OpenGL reported an error since the last call.
 *
 * Forgets every pending error. For what a driver refuses without a trace in
 * QRhi; always false on the other backends.
 */
SCORE_PLUGIN_GFX_EXPORT
bool takeOpenGLErrors(QRhi& rhi) noexcept;

/**
 * @brief Create a render target from a texture.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget
createRenderTarget(const RenderState& state, QRhiTexture* tex, int samples, bool depth, bool samplableDepth = false);

/**
 * @brief Queue zeros into every level, layer, face and slice of a texture.
 *
 * A new QRhiTexture holds whatever memory the driver hands out: zeros on most
 * desktop drivers, the previous owner's pixels on lavapipe and others. Use
 * this on a texture that can be sampled or loaded before anything writes it.
 * The zeros are copied from a small zeroed tile of the same format, so the
 * staging cost is bounded whatever the texture size.
 * Returns false and queues nothing for depth and block-compressed formats.
 */
SCORE_PLUGIN_GFX_EXPORT
bool zeroTexture(QRhi& rhi, QRhiResourceUpdateBatch& res, QRhiTexture& tex);

/**
 * @brief Create a render target from a texture format and size.
 *
 * This function will also create a texture.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createRenderTarget(
    const RenderState& state, QRhiTexture::Format fmt, QSize sz, int samples, bool depth,
    bool samplableDepth = false, QRhiTexture::Flags flags = {});

/**
 * @brief Create a render target with multiple color attachments and optional sampleable depth.
 *
 * @param colorTextures All color attachment textures (must be non-empty, first becomes primary)
 * @param depthTexture Sampleable depth texture, or nullptr for no depth / renderbuffer depth
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createRenderTarget(
    const RenderState& state,
    std::span<QRhiTexture* const> colorTextures,
    QRhiTexture* depthTexture,
    int samples);

/**
 * @brief Create a depth-only render target.
 *
 * Allocates a sampleable depth texture (samplableDepth=true) or a depth
 * renderbuffer. If the backend rejects color-less render targets, a 1x1
 * RGBA8 dummy color texture is allocated and stored in the
 * TextureRenderTarget::dummyColorTexture field (owned by the RT).
 *
 * The resulting TextureRenderTarget has:
 *   - `depthTexture` or `depthRenderBuffer` set (never both)
 *   - `texture` == nullptr (depth-only semantics)
 *   - `dummyColorTexture` may be non-null on some backends
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createDepthOnlyRenderTarget(
    const RenderState& state, QSize sz, int samples, bool samplableDepth = true,
    QRhiTexture::Format depthFmt = QRhiTexture::D32F);

/**
 * @brief Create a depth-only render target around an EXTERNAL depth texture.
 *
 * Builds the RT around `externalDepthTexture` (caller-allocated, already
 * created) instead of allocating its own. Use this when the depth texture is
 * named/owned by the node (so textureForOutput() can return it).
 *
 * `externalDepthTexture` may be a plain 2D depth texture or a TextureArray
 * (layered / shadow-cascade depth). It becomes `ret.depthTexture` and is
 * released with the RT.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createDepthOnlyRenderTarget(
    const RenderState& state, QRhiTexture* externalDepthTexture, int samples,
    bool samplableDepth = true);

/**
 * @brief Create a render target that targets a single layer of a texture array.
 *
 * colorTextureArray must have been created with QRhiTexture::TextureArray
 * and at least (renderLayer + 1) layers.
 *
 * depthTexture may be a regular 2D texture (shared across layers) or nullptr
 * to skip depth (use a renderbuffer instead via createRenderTarget overloads).
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createLayeredRenderTarget(
    const RenderState& state, QRhiTexture* colorTextureArray, int renderLayer,
    QRhiTexture* depthTexture, int samples);

/**
 * @brief Multi-attachment (MRT) layered render target.
 *
 * Same as the single-texture overload but attaches ALL `colorTextures` to the
 * render pass (locations 0..N-1), so the number of attachments matches the
 * pipeline blend-state count (rt.colorAttachmentCount()). Each layered color
 * texture renders to `renderLayer`; plain 2D textures keep layer 0.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createLayeredRenderTarget(
    const RenderState& state, std::span<QRhiTexture* const> colorTextures,
    int renderLayer, QRhiTexture* depthTexture, int samples);

/**
 * @brief Create a multiview render target (single RT drawing N views at once).
 *
 * colorTextureArray must be a TextureArray with at least multiViewCount layers.
 * depthTextureArray may be nullptr for no depth, or a TextureArray with the
 * same layer count.
 *
 * Requires state.caps.multiview == true — caller must check.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createMultiViewRenderTarget(
    const RenderState& state, QRhiTexture* colorTextureArray, int multiViewCount,
    QRhiTexture* depthTextureArray, int samples);

/**
 * @brief Multi-attachment (MRT) multiview render target.
 *
 * Same as the single-texture overload but attaches ALL `colorTextures` (each a
 * TextureArray with >= multiViewCount layers) with per-attachment multiview, so
 * attachments == pipeline blend targets. Requires state.caps.multiview == true.
 */
SCORE_PLUGIN_GFX_EXPORT
TextureRenderTarget createMultiViewRenderTarget(
    const RenderState& state, std::span<QRhiTexture* const> colorTextures,
    int multiViewCount, QRhiTexture* depthTextureArray, int samples);

/**
 * @brief Map an ISF/CSF FORMAT string to a QRhiTexture::Format.
 *
 * Supported: rgba8, bgra8, r8, rg8, r16, rg16, r16f, r32f, rgba16f, rgba32f,
 * d16, d24, d24s8, d32f. Unknown / empty strings fall back to the caller's
 * default. Lookup is case-insensitive.
 */
SCORE_PLUGIN_GFX_EXPORT
QRhiTexture::Format parseOutputFormat(
    const std::string& fmt, QRhiTexture::Format fallback) noexcept;

SCORE_PLUGIN_GFX_EXPORT
void replaceBuffer(QRhiShaderResourceBindings&, int binding, QRhiBuffer* newBuffer);
SCORE_PLUGIN_GFX_EXPORT
void replaceSampler(QRhiShaderResourceBindings&, int binding, QRhiSampler* newSampler);
SCORE_PLUGIN_GFX_EXPORT
void replaceTexture(QRhiShaderResourceBindings&, int binding, QRhiTexture* newTexture);

SCORE_PLUGIN_GFX_EXPORT
void replaceBuffer(
    std::vector<QRhiShaderResourceBinding>&, int binding, QRhiBuffer* newBuffer);

//! The byte range a buffer published at `offset` / `size` is bound with
//! (shader board U42): that range, including, for a storage block, one that
//! starts at 0 and stops short of the end (so its .length() is the published
//! count; a uniform block keeps the whole buffer there).
//! An offset off the device's alignment (bufferOffsetAlignment) is refused by
//! blockRefusal before a buffer is adopted; here it binds the whole buffer from
//! byte 0 with one warning naming `who`, as a safety net. size 0 = to the end.
struct BufferRange
{
  quint32 offset{0};
  quint32 size{0}; //!< 0: the whole buffer.
};
SCORE_PLUGIN_GFX_EXPORT
BufferRange bindableRange(
    const QRhiBuffer* buf, int64_t offset, int64_t size, const char* who,
    bool uniform = false) noexcept;

//! Why `buf` cannot back a shader block, or an empty string when it can
//! (shader board U42, plan step 3). A uniform block needs UniformBuffer usage
//! and a published range of at least the block's declared size; a storage
//! block needs StorageBuffer usage. `range` is the published byte size, 0 for
//! the whole buffer from `offset`; `declared` 0 skips the extent check. An
//! offset the device cannot bind a buffer at is refused too.
SCORE_PLUGIN_GFX_EXPORT
QString blockRefusal(
    const QRhiBuffer* buf, bool uniform, int64_t offset, int64_t range,
    int64_t declared);

//! replaceBuffer, also setting the bound range.
SCORE_PLUGIN_GFX_EXPORT
void replaceBuffer(
    QRhiShaderResourceBindings&, int binding, QRhiBuffer* newBuffer, BufferRange range);
SCORE_PLUGIN_GFX_EXPORT
void replaceBuffer(
    std::vector<QRhiShaderResourceBinding>&, int binding, QRhiBuffer* newBuffer,
    BufferRange range);
SCORE_PLUGIN_GFX_EXPORT
void replaceSampler(
    std::vector<QRhiShaderResourceBinding>&, int binding, QRhiSampler* newSampler);
SCORE_PLUGIN_GFX_EXPORT
void replaceTexture(
    std::vector<QRhiShaderResourceBinding>&, int binding, QRhiTexture* newTexture);

/**
 * @brief Replace one element of a multi-element texture binding.
 *
 * The other replaceTexture overloads only ever touch texSamplers[0], which is
 * all a combined `sampledTexture` binding has. A ladder collapsed by
 * isf_group_auxiliary_texture_ladders binds N textures under one slot through
 * QRhiShaderResourceBinding::textures(), so each rung has to be addressed by
 * its element index. Out-of-range elements and null textures are ignored,
 * matching the single-element overload's refusal to write a null.
 */
SCORE_PLUGIN_GFX_EXPORT
void replaceTextureElement(
    std::vector<QRhiShaderResourceBinding>&, int binding, int element,
    QRhiTexture* newTexture);
SCORE_PLUGIN_GFX_EXPORT
void replaceTextureElement(
    QRhiShaderResourceBindings&, int binding, int element, QRhiTexture* newTexture);

/**
 * @brief Replace a sampler.
 */
SCORE_PLUGIN_GFX_EXPORT
void replaceSampler(
    QRhiShaderResourceBindings&, QRhiSampler* oldSampler, QRhiSampler* newSampler);

/**
 * @brief Replace the texture currently bound to a sampler.
 */
SCORE_PLUGIN_GFX_EXPORT
void replaceTexture(
    QRhiShaderResourceBindings&, QRhiSampler* sampler, QRhiTexture* newTexture);

/**
 * @brief Replace both sampler and texture in a SRC
 */
SCORE_PLUGIN_GFX_EXPORT
void replaceSamplerAndTexture(
    QRhiShaderResourceBindings&, QRhiSampler* oldSampler, QRhiSampler* newSampler,
    QRhiTexture* newTexture);

/**
 * @brief Replace a texture by another in a set of bindings.
 */
SCORE_PLUGIN_GFX_EXPORT
void replaceTexture(
    QRhiShaderResourceBindings& srb, QRhiTexture* old_tex, QRhiTexture* new_tex);
/**
 * @brief Create bindings following the score conventions for shaders and materials.
 *
 * Binding 0 is the output UBO for `sampleCount`, or when it is 0 for the
 * sample count of `rt`: pass it when the pipeline renders into another target
 * than `rt`.
 */
SCORE_PLUGIN_GFX_EXPORT
QVarLengthArray<QRhiShaderResourceBinding, 8> defaultBindingList(
    const RenderList& renderer, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings = {},
    int firstSamplerBinding = 3, int sampleCount = 0);

//! defaultBindingList() as created QRhi bindings.
SCORE_PLUGIN_GFX_EXPORT
QRhiShaderResourceBindings* createDefaultBindings(
    const RenderList& renderer, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings = {},
    int firstSamplerBinding = 3, int sampleCount = 0);

/**
 * @brief Match a (name, semantic) request to an upstream geometry attribute.
 *
 * Three-stage cascade shared by all shader modes:
 *   1. semantic_key → name_to_semantic → if known, geom.find(semantic).
 *   2. Custom-attribute lookup by `name`.
 *   3. display_name == name fallback (so { NAME: "position", SEMANTIC:
 *      "custom" } still finds the real position attribute when no custom
 *      one shadows it).
 * If `semantic_key` is empty, `name` is used as the semantic key.
 */
SCORE_PLUGIN_GFX_EXPORT
const ossia::geometry::attribute* findGeometryAttribute(
    const ossia::geometry& geom, std::string_view name, std::string_view semantic_key);

/**
 * @brief The QRhi buffer type a usage flag is allowed to be created with.
 *
 * A uniform buffer must be Dynamic on D3D11: QD3D11Buffer::create() rejects
 * anything else outright ("UniformBuffer must always be combined with Dynamic
 * on D3D11"), leaves its ID3D11Buffer null and returns false. OpenGL ES says
 * the same thing through the NonDynamicUniformBuffers feature. Every UBO this
 * plugin allocates from a literal is already Dynamic; this exists for the few
 * places that pick the usage at RUNTIME from a shader's declaration, where an
 * unconditional Immutable would silently give a null-backed buffer on D3D11
 * and bind it anyway. Everything else keeps `nonDynamic`, which for a storage or
 * vertex buffer is what it wants (and Dynamic + StorageBuffer is itself
 * rejected).
 */
inline QRhiBuffer::Type bufferTypeFor(
    QRhiBuffer::UsageFlags usage,
    QRhiBuffer::Type nonDynamic = QRhiBuffer::Immutable) noexcept
{
  return usage.testFlag(QRhiBuffer::UniformBuffer) ? QRhiBuffer::Dynamic
                                                   : nonDynamic;
}

/**
 * @brief Remap a pipeline's vertex input layout using semantic matching.
 *
 * Reflects the compiled vertex shader to find each `in` variable, then for
 * each one runs findGeometryAttribute(name, name) — useful when no isf
 * descriptor is around (legacy callers). Returns true on success, false if
 * a required attribute can't be matched.
 *
 * Strict: with no descriptor every input is required, so a miss fails the
 * build. Same resolver as the fallback-aware overload below, minus the
 * fallback synthesis.
 */
SCORE_PLUGIN_GFX_EXPORT
bool remapPipelineVertexInputs(
    QRhiGraphicsPipeline& pip, const QShader& vertexShader,
    const ossia::geometry& geom, FallbackBindingPlan* outPlan = nullptr,
    QRhi* rhi = nullptr);

// FallbackBindingPlan lives in its own header so both Utils.hpp and
// CustomMesh.hpp can depend on it without creating an include cycle
// (Utils.hpp depends on Mesh.hpp, which transitively reaches CustomMesh
// consumers). See <Gfx/Graph/VertexFallbackPlan.hpp>.

/**
 * @brief Fallback-aware overload: the strict-matching behaviour of the
 *        overload above, extended so VERTEX_INPUTS entries with
 *        "REQUIRED": false silently resolve to a shared identity buffer
 *        from the pool when their semantic is absent upstream.
 *
 * @p pool     per-RenderList shared fallback buffer pool
 * @p batch    any uploads for freshly-allocated fallback buffers are
 *             recorded here
 * @p outPlan  filled with the bindings the caller must merge into the
 *             draw's QRhiCommandBuffer::VertexInput array. Cleared on
 *             entry.
 *
 * Returns false (and logs which input failed) if:
 *   - a REQUIRED=true input has no matching upstream attribute, OR
 *   - a REQUIRED=false input has no matching upstream attribute AND the
 *     declared GLSL TYPE is unsupported (mat4 / integer / sampler) OR
 *     the resolved semantic is not in the whitelist AND no explicit
 *     DEFAULT was supplied.
 */
SCORE_PLUGIN_GFX_EXPORT
bool remapPipelineVertexInputs(
    QRhiGraphicsPipeline& pip, const QShader& vertexShader,
    const ossia::geometry& geom, const isf::descriptor& desc,
    QRhi& rhi, VertexFallbackPool& pool, QRhiResourceUpdateBatch& batch,
    FallbackBindingPlan& outPlan);

//! Metal rejects a vertex buffer layout that no attribute reads; Vulkan and
//! OpenGL accept it silently.
SCORE_PLUGIN_GFX_EXPORT void dropTrailingOrphanVertexBindings(
    QRhiVertexInputLayout& layout) noexcept;

SCORE_PLUGIN_GFX_EXPORT void warnOrphanVertexBindings(
    const QRhiVertexInputLayout& layout, const char* where) noexcept;

/**
 * @brief Create a render pipeline following the score conventions for shaders and materials.
 */
SCORE_PLUGIN_GFX_EXPORT
Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings = {});

/**
 * @brief Lower-level buildPipeline variant: bring your own SRB.
 *
 * The returned Pipeline::srb equals the srb you passed — no ownership
 * transfer. Useful when the caller wants to share a pipeline across
 * multiple Passes that each have their own SRB (layout-compatible with
 * this one per QRhi contract); the pipeline's stored SRB is only used
 * for layout extraction at create() time and never dereferenced at draw
 * time.
 */
SCORE_PLUGIN_GFX_EXPORT
Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt,
    QRhiShaderResourceBindings* srb);

SCORE_PLUGIN_GFX_EXPORT
Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt,
    QRhiShaderResourceBindings* srb, const QRhiGraphicsPipeline::TargetBlend& blend);

/**
 * @brief buildPipeline with an explicit blend on every colour attachment.
 *
 * The variants above composite a straight-alpha output "over" the target
 * (straightOverBlend()); copies of textures that already hold premultiplied
 * colour pass premultipliedOverBlend().
 */
SCORE_PLUGIN_GFX_EXPORT
Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    const QRhiGraphicsPipeline::TargetBlend& blend,
    std::span<QRhiShaderResourceBinding> additionalBindings = {});

// Forward declarations — definitions in PipelineStateHelpers.hpp, IsfBindingsBuilder.hpp
} // namespace score::gfx

namespace isf
{
struct sampler_config;
}

namespace score::gfx
{
/**
 * @brief Build a QRhiSampler from an isf::sampler_config.
 *
 * Fields left empty/unset in the config are filled with ossia defaults
 * (linear filtering, no mipmaps, clamp-to-edge). When the config sets a
 * comparison op other than "never", the returned sampler is a shadow
 * comparison sampler.
 *
 * The returned sampler is created (create() was called) and has no name
 * assigned; callers should setName() before or after create() as needed.
 * Ownership follows the standard QRhi convention — callers delete it.
 */
SCORE_PLUGIN_GFX_EXPORT
QRhiSampler* makeSampler(QRhi& rhi, const isf::sampler_config& cfg);

//! Whether the shader's JSON sets any sampler field of an input (WRAP,
//! FILTER, MIPMAP_MODE, COMPARE...): that sampler then wins over the inlet's
//! (shader board U34).
SCORE_PLUGIN_GFX_EXPORT
bool declaresSampler(const isf::sampler_config& cfg) noexcept;

//! Sets on `sampler` the fields `spec` says its inlet set (filter, mipmap
//! mode, address modes); true when that changed it, which then needs
//! create() again.
SCORE_PLUGIN_GFX_EXPORT
bool applySetSamplerFields(QRhiSampler& sampler, const RenderTargetSpecs& spec) noexcept;

//! The sampler fields a sampled image input declares (image, cubemap, or a
//! compute shader's texture), or null for any other input.
SCORE_PLUGIN_GFX_EXPORT
const isf::sampler_config* inputSamplerConfig(const isf::input& inp) noexcept;

//! Whether a declared sampler asks for a depth comparison. Such a sampler is
//! the shader's own intent, not a property of the texture, so it is kept even
//! when the texture's publisher offers a sampler of its own.
SCORE_PLUGIN_GFX_EXPORT
bool declaresCompare(const isf::sampler_config& cfg) noexcept;

//! Mipmap mode for a declaration that leaves MIPMAP_MODE out: the texture's
//! mip chain is read when it has one, so textureLod on a prefiltered cube
//! reaches its rougher levels. Single-level textures keep None, since GL treats
//! a mip-filtered sampler on one as incomplete. Re-creates `sampler` in place
//! when its mode differs; returns true then.
SCORE_PLUGIN_GFX_EXPORT
bool followTextureMips(QRhiSampler& sampler, const QRhiTexture& texture);
} // namespace score::gfx

namespace isf
{
struct pipeline_state;
}

namespace score::gfx
{
struct GraphicsStorageResources;

/**
 * @brief Create a render pipeline applying pipeline_state from an ISF descriptor.
 *
 * Depth test / depth write and the `anyNodeRequiresDepth()` fallback are all
 * driven by `state` here. When `state` is empty (all fields nullopt),
 * behaviour matches the variant above exactly.
 *
 * `seedBlends` is the blend of each colour attachment unless `state` declares
 * BLEND (the last entry repeats); empty means straightOverBlend().
 *
 * `extraBindings` is typically the result of IsfBindingsBuilder::buildExtraBindings().
 * `multiViewCount` >= 2 activates multiview rendering (requires state.caps.multiview).
 *
 * When `useShadingRate == true` AND
 * `renderer.state.caps.variableRateShading == true`, the pipeline
 * gets `QRhiGraphicsPipeline::UsesShadingRate`. The shading-rate
 * texture / per-draw rate itself is supplied elsewhere (via the
 * render-target attachment's `setShadingRateMap` or the command-
 * buffer's `setShadingRate`). Presets opt in; silent no-op when the
 * backend doesn't support VRS.
 */
SCORE_PLUGIN_GFX_EXPORT
Pipeline buildPipelineWithState(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> extraBindings,
    const isf::pipeline_state& state,
    int multiViewCount = 0,
    bool useShadingRate = false,
    int firstSamplerBinding = 3,
    std::span<const QRhiGraphicsPipeline::TargetBlend> seedBlends = {});

/**
 * @brief Get a pair of compiled vertex / fragment shaders from GLSL 4.5 sources.
 *
 * Note: this function will throw if a shader is invalid.
 */
SCORE_PLUGIN_GFX_EXPORT
std::pair<QShader, QShader> makeShaders(
    const RenderState& v, QString vert, QString frag, int multiViewCount = 0);

/**
 * @brief Compile a compute shader.
 *
 * Note: this function will throw if the shader is invalid.
 */
SCORE_PLUGIN_GFX_EXPORT
QShader makeCompute(const RenderState& v, QString compt);

/**
 * @brief Utility to represent a shader material following score conventions.
 *
 * The material is synthesized from the input ports.
 */
struct SCORE_PLUGIN_GFX_EXPORT DefaultShaderMaterial
{
  void init(
      RenderList& renderer, const std::vector<Port*>& input,
      ossia::small_vector<Sampler, 8>& samplers);

  QRhiBuffer* buffer{};
  int size{};
};

/**
 * @brief Resize the size of a texture to fit within GPU limits
 */
SCORE_PLUGIN_GFX_EXPORT
QSize resizeTextureSize(QSize img, int min, int max) noexcept;

/**
 * @brief Resize a texture to fit within GPU limits
 */
SCORE_PLUGIN_GFX_EXPORT
QImage resizeTexture(const QImage& img, int min, int max) noexcept;

inline void copyMatrix(const QMatrix4x4& mat, float* ptr) noexcept
{
  memcpy(ptr, mat.constData(), sizeof(float) * 16);
}
inline void copyMatrix(const QMatrix3x3& mat, float* ptr) noexcept
{
  memcpy(ptr, mat.constData(), sizeof(float) * 9);
}

/**
 * @brief Compute the scale to apply to a texture so that it fits in a GL viewport.
 */
SCORE_PLUGIN_GFX_EXPORT
QSizeF computeScaleForMeshSizing(score::gfx::ScaleMode mode, QSizeF viewport, QSizeF texture);

/**
 * @brief Compute the scale to apply to a texture rendered to a quad the size of viewport
 */
SCORE_PLUGIN_GFX_EXPORT
QSizeF computeScaleForTexcoordSizing(
    score::gfx::ScaleMode mode, QSizeF viewport, QSizeF texture);

/**
 * @brief Schedule a Dynamic buffer update when we can guarantee the buffer outlives the frame.
 */
inline void updateDynamicBufferWithStoredData(
    QRhiResourceUpdateBatch* ub
  , QRhiBuffer* buf
  , int offset
  , int64_t bytesize
  , const char* data
  )
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  ub->updateDynamicBuffer(buf, offset, QByteArray::fromRawData(data, bytesize));
#else
  ub->updateDynamicBuffer(buf, offset, bytesize, data);
#endif
}

inline void updateDynamicBufferWithStoredData(
    QRhiResourceUpdateBatch* ub
    , QRhiBuffer* buf
    , int offset
    , QByteArray b
    )
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  ub->updateDynamicBuffer(buf, offset, std::move(b));
#else
  ub->updateDynamicBuffer(buf, offset, b.size(), b.data());
#endif
}

/**
 * @brief Schedule a Static buffer update when we can guarantee the buffer outlives the frame.
 */
inline void uploadStaticBufferWithStoredData(
    QRhiResourceUpdateBatch* ub
    , QRhiBuffer* buf
    , int offset
    , int64_t bytesize
    , const char* data
    )
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  ub->uploadStaticBuffer(buf, offset, QByteArray::fromRawData(data, bytesize));
#else
  ub->uploadStaticBuffer(buf, offset, bytesize, data);
#endif
  // What mirrors this buffer downstream copies it again.
  noteBufferContent(buf);
}

inline void uploadStaticBufferWithStoredData(
    QRhiResourceUpdateBatch* ub
    , QRhiBuffer* buf
    , int offset
    , QByteArray b
    )
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  ub->uploadStaticBuffer(buf, offset, std::move(b));
#else
  ub->uploadStaticBuffer(buf, offset, b.size(), b.data());
#endif
  noteBufferContent(buf);
}

/**
 * @brief QRhi format for a GLSL image format qualifier ("rgba8", "r32ui", ...);
 *        RGBA8 when unknown.
 */
SCORE_PLUGIN_GFX_EXPORT
QRhiTexture::Format imageFormatFromQualifier(std::string_view qualifier) noexcept;

/**
 * @brief A zero-filled texture a storage image binding declared with
 *        `qualifier` can take when nothing is bound: same format, the shape of
 *        the declaration, usable with image load/store. Owned by the caller.
 *
 * 1x1 unless @p size says otherwise; @p extent is the depth of a 3D image or
 * the layer count of an array (shader board R46: a writable image nothing
 * produces is the node's own, at its declared size).
 */
SCORE_PLUGIN_GFX_EXPORT
QRhiTexture* createStorageImagePlaceholder(
    QRhi& rhi, QRhiResourceUpdateBatch& res, std::string_view qualifier, int dimensions,
    bool array, bool cube, QSize size = {1, 1}, int extent = 1);

/**
 * @brief Number of storage image units the backend binds by binding number:
 *        GL_MAX_IMAGE_UNITS on OpenGL (8 when it cannot be queried), unlimited
 *        elsewhere.
 */
SCORE_PLUGIN_GFX_EXPORT
int storageImageUnitLimit(QRhi& rhi);

/**
 * @brief Largest storage buffer the device binds, in bytes: Vulkan
 *        maxStorageBufferRange, GL MAX_SHADER_STORAGE_BLOCK_SIZE. Elsewhere
 *        the QRhi limit (QRhi::newBuffer takes a quint32 size): a buffer the
 *        device refuses below it fails in create().
 */
SCORE_PLUGIN_GFX_EXPORT
int64_t storageBufferSizeLimit(QRhi& rhi);

/**
 * @brief The byte multiple a buffer binding's offset must be on this device:
 *        QRhi::ubufAlignment() for a uniform buffer; for a storage buffer
 *        Vulkan minStorageBufferOffsetAlignment, GL
 *        SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, else 256 (the largest either
 *        allows). Queried once per QRhi.
 */
SCORE_PLUGIN_GFX_EXPORT
int64_t bufferOffsetAlignment(QRhi& rhi, bool uniform);

//! The QRhi a resource was created with. QRhiResource::rhi() arrived in Qt
//! 6.5; below it this is null and callers take their device-independent
//! fallback.
inline QRhi* resourceRhi(const QRhiResource& r) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  return r.rhi();
#else
  (void)r;
  return nullptr;
#endif
}

//! Highest binding of a storage image declared in `glsl`, -1 if none.
SCORE_PLUGIN_GFX_EXPORT
int maxStorageImageBinding(QStringView glsl);

/**
 * @brief Warn once per shader when a storage image in `sources` has a binding
 *        the OpenGL backend cannot bind (at or above storageImageUnitLimit()).
 * @return whether a warning was emitted by this call.
 */
SCORE_PLUGIN_GFX_EXPORT
bool warnStorageImageUnits(
    QRhi& rhi, const char* kind, std::initializer_list<const QString*> sources);

SCORE_PLUGIN_GFX_EXPORT
std::vector<Sampler> initInputSamplers(
    const score::gfx::Node& node, RenderList& renderer, const std::vector<Port*>& ports,
    const isf::descriptor* desc = nullptr);

/**
 * @brief Give the sampler initInputSamplers() created for `input`, one of
 *        `node`'s input ports, the filter and address modes of `spec`.
 */
SCORE_PLUGIN_GFX_EXPORT
void updateInputSamplerFilter(
    std::span<Sampler> samplers, const score::gfx::Node& node, const Port& input,
    const RenderTargetSpecs& spec);
}
