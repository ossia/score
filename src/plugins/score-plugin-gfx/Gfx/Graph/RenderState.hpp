#pragma once
#include <QOffscreenSurface>
#include <QtGui/private/qrhi_p.h>
#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <Gfx/Graph/rt/RayTracingCaps.hpp>

#include <score/gfx/OpenGL.hpp>

#include <score_plugin_gfx_export.h>

#include <functional>
#include <initializer_list>
#include <limits>

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
using QRhiBufferReadbackResult = QRhiReadbackResult;
#endif

class QOffscreenSurface;
class QWindow;
namespace score::gfx
{
class RenderList;
/**
 * @brief Available graphics APIs to use
 */
enum GraphicsApi
{
  Null,
  OpenGL,
  Vulkan,
  D3D11,
  Metal,
  D3D12
};

class Window;

/**
 * @brief Global state associated to a rendering context.
 */
struct RenderState
{
  RenderState() = default;
  RenderState(const RenderState&) = delete;
  RenderState(RenderState&&) = delete;
  RenderState& operator=(const RenderState&) = delete;
  RenderState& operator=(RenderState&&) = delete;

  QRhi* rhi{};
  QRhiRenderPassDescriptor* renderPassDescriptor{};
  std::weak_ptr<RenderList> renderer{};

  QOffscreenSurface* surface{};
  std::weak_ptr<score::gfx::Window>
      window{}; // Not always set, only used to get mouse events & such.
  QSize renderSize{};
  QSize outputSize{};
  int samples{1};
  //! createOutputRenderTarget fell back to one sample for this output once
  //! already: it is rebuilt on every resize, and says so the first time only.
  bool warnedSampleFallback{};
  QRhiTexture::Format renderFormat{QRhiTexture::RGBA8};
  GraphicsApi api{};
  QShaderVersion version{};

  struct Caps
  {
    // Indirect draw — Qt 6.12+; populated only on compatible builds.
    bool drawIndirect{false};
    bool drawIndirectMulti{false};

    // GPU-decided draw count / dispatch size — Qt 6.13-era QRhi API
    // (QRhi::DrawIndirectCount, QRhi::DispatchIndirect). Populated through
    // RhiIndirectCompat.hpp's member DETECTION, not QT_VERSION: the ossia SDK
    // pins the Qt 6.12 branch with the 6.13 indirect changes cherry-picked,
    // so version macros lie on the reference builds (see that header).
    //
    // Fallback ladder these caps select, from most to least capable — every
    // rung must paint the SAME pixels (GfxIndirectFallbackLadder.cpp holds
    // each rung to that):
    //   drawIndirectCount  → drawIndexedIndirectCount / drawIndirectCount
    //                        (count read by the GPU from a count buffer)
    //   drawIndirect+multi → one drawIndexedIndirect of the full command
    //                        capacity. With a count buffer, the raw raster
    //                        first clamps a copy of the commands to the count
    //                        on the GPU (IndirectCountClamp: dead slots
    //                        zeroed, a zero command draws nothing) and draws
    //                        that; without compute, producers must leave the
    //                        slots past their count zeroed themselves
    //   drawIndirect only  → per-command loop of drawCount=1 indirect draws,
    //                        over the same clamped copy
    //   none               → CPU loop over cpuDrawCommands, filled by the
    //                        producer or by the readback fallback (which also
    //                        reads the count buffer and clamps).
    //
    // Kill switches (Caps::populate): SCORE_GFX_NO_GPU_INDIRECT_COUNT,
    // SCORE_GFX_NO_GPU_INDIRECT_MULTI, SCORE_GFX_NO_GPU_DISPATCH_INDIRECT,
    // and SCORE_GFX_NO_GPU_INDIRECT, which forces the CPU rung outright.
    // Each fallback stays exercisable on capable hardware.
    bool drawIndirectCount{false};
    bool dispatchIndirect{false};

    // Always queryable.
    bool multiview{false};
    bool resolveDepthStencil{false};
    bool tessellation{false};
    bool geometryShader{false};

    // Extended capability set, driving shader feature gating and observability.
    //
    // baseInstance: indirect draws can use firstInstance as the draw ID through
    //   gl_BaseInstance (ARB_shader_draw_parameters), which MDI's per-draw lookup
    //   reads.
    // instanceIndexIncludesBaseInstance: whether gl_InstanceIndex already contains
    //   the firstInstance offset. The shader prepass injects
    //   SCORE_INSTANCE_INDEX_INCLUDES_BASE_INSTANCE from this so presets work on
    //   both paths.
    // variableRateShading: per-tile shading-rate maps
    //   (VK_EXT_fragment_shading_rate, D3D12 VRS).
    // timestamps: whether lastCompletedGpuTime() returns meaningful values.
    // pipelineCacheDataLoadSave: pipeline binary cache round-trip, used by
    //   tryLoadPipelineCache / tryStorePipelineCache.
    // textureViewFormat: R32UI <-> R32F aliasing, needed by the visibility buffer
    //   preset.
    // depthClamp: reverse-Z shadow passes avoiding near-plane clipping.
    // triangleFan: triangleFanSupported(), false on D3D and Metal; fans are
    //   drawn as triangle lists there (lowerTriangleFan, the VSA index list).
    bool baseInstance{false};
    bool instanceIndexIncludesBaseInstance{false};
    bool variableRateShading{false};
    bool timestamps{false};
    bool pipelineCacheDataLoadSave{false};
    bool textureViewFormat{false};
    bool depthClamp{false};
    bool triangleFan{false};
    bool multisampleTexture{true};

    // Largest storage buffer a node allocates, in bytes: storageBufferSizeLimit()
    // (4 GiB - 1 on most Vulkan devices, 2 GiB - 1 on GL on NVIDIA).
    // SCORE_GFX_MAX_STORAGE_BUFFER_SIZE=<bytes> lowers it.
    int64_t maxStorageBufferSize{std::numeric_limits<quint32>::max()};

    // Ray tracing on the VkDevice behind this state. Not something QRhi can
    // report: createRenderState copies it from the shared VkDevice it imports
    // (SharedVulkanDevice::rayTracing) before populate(), which leaves it as
    // is. Stays all-false on the other backends and on a QRhi-created device.
    RayTracingCaps rayTracing;

    void populate(QRhi& rhi);
  } caps;

  // Called after QRhi is destroyed to clean up an imported VkDevice
  std::function<void()> customDeviceCleanup;

  // Called right before the QRhi is destroyed, while its pipeline cache is
  // still accessible. Used to persist QRhi::pipelineCacheData() to disk.
  std::function<void()> preRhiDestroy;

  // Mid-session pipeline-cache flush. Same storage path
  // as preRhiDestroy but callable during normal operation — invoked
  // from RenderList::render after a PSO-compile burst so the cache
  // survives crashes / force-quits without a clean shutdown. Null
  // when the backend doesn't support PipelineCacheDataLoadSave.
  std::function<void()> savePipelineCache;

  void destroy()
  {
    window.reset();

    if(preRhiDestroy)
    {
      preRhiDestroy();
      preRhiDestroy = nullptr;
    }

    delete rhi;
    rhi = nullptr;

    // Destroy imported VkDevice AFTER QRhi (which still references it during shutdown)
    if(customDeviceCleanup)
    {
      customDeviceCleanup();
      customDeviceCleanup = nullptr;
    }

    delete surface;
    surface = nullptr;
  }
};

/**
 * @brief Who owns the imported Vulkan device behind a RenderState.
 *
 * Owned is the default: one vkCreateDevice per RenderState, one
 * vkDestroyDevice when it goes away. Cached takes a reference on the
 * process-wide SharedVulkanDeviceCache instead, so a create/destroy pair is
 * not paid every time the state is rebuilt. Only the shader previews opt in —
 * they are rebuilt on every selection, whereas outputs and encoders are
 * long-lived.
 */
enum class SharedDeviceMode
{
  Owned,
  Cached
};

/**
 * @param windowFormat With no \p window: the format of the windows the state
 * will present to. An OpenGL context only becomes current on a surface of its
 * own configuration.
 */
SCORE_PLUGIN_GFX_EXPORT
std::shared_ptr<RenderState> createRenderState(
    GraphicsApi graphicsApi, QSize sz, QWindow* window,
    SharedDeviceMode deviceMode = SharedDeviceMode::Owned,
    const QSurfaceFormat* windowFormat = nullptr);

static const constexpr int32_t invalid_node_index = -1;

/**
 * @brief Drop a StorageBuffer usage the backend cannot actually honour.
 *
 * QGles2Buffer::create() picks the target it will run every glBufferData /
 * glBufferSubData through from the usage flags, and StorageBuffer outranks both
 * VertexBuffer and IndirectBuffer (qrhigles2.cpp):
 *
 *     targetForDataOps = GL_ARRAY_BUFFER;
 *     if (usage & IndexBuffer)         targetForDataOps = GL_ELEMENT_ARRAY_BUFFER;
 *     else if (usage & StorageBuffer)  targetForDataOps = GL_SHADER_STORAGE_BUFFER;
 *     else if (usage & IndirectBuffer) targetForDataOps = GL_DRAW_INDIRECT_BUFFER;
 *
 * GL_SHADER_STORAGE_BUFFER arrived with GL 4.3 / GLES 3.1. macOS caps desktop
 * OpenGL at 4.1, so on Apple's driver the bind and every upload against that
 * target raise GL_INVALID_ENUM and do nothing: glGenBuffers still hands out a
 * name, create() still returns true, and the object never receives a data store
 * or a single byte of content. Nothing in score can see that, because the only
 * thing it can check -- create() -- succeeded.
 *
 * The damage lands at draw time and looks like two unrelated bugs:
 *   - bound as a VERTEX buffer, Apple's GL walks the storeless object and
 *     faults inside gleRunVertexSubmitImmediate, EXC_BAD_ACCESS at the
 *     attribute's own byte offset (0x0, 0x40, ...);
 *   - bound as an INDIRECT buffer, the draw reads zeros and rasterises nothing,
 *     silently and with an empty error string.
 * Mesa and the NVIDIA driver expose 4.6, so the same code is correct on
 * Linux/OpenGL, which is what makes this look platform-specific rather than
 * backend-specific.
 *
 * A buffer a shader genuinely reads as an SSBO cannot be rescued here: below
 * 4.3 there are no SSBOs to read. So a StorageBuffer-ONLY usage is returned
 * untouched and fails honestly. This only demotes buffers whose storage role is
 * an ADDITIONAL one alongside a vertex / index / indirect role the backend can
 * still serve -- the mesh arena, the geometry VBOs, the MDI command buffer.
 */
inline QRhiBuffer::UsageFlags
compatibleBufferUsage(QRhi& rhi, QRhiBuffer::UsageFlags usage) noexcept
{
  if(!usage.testFlag(QRhiBuffer::StorageBuffer))
    return usage;
  // Storage-only: there is no other role to fall back to, keep it as asked.
  if(int(usage) == int(QRhiBuffer::StorageBuffer))
    return usage;
  // QRhi::Compute is exactly the GL backend's own SSBO line: caps.compute is
  // set for GL >= 4.3 / GLES >= 3.1 (qrhigles2.cpp), the same versions that
  // introduce GL_SHADER_STORAGE_BUFFER. Ask the capability, do not name a
  // backend: it stays right if a backend gains or loses the ability.
  if(rhi.isFeatureSupported(QRhi::Compute))
    return usage;
  return usage & ~QRhiBuffer::UsageFlags(QRhiBuffer::StorageBuffer);
}

/**
 * @brief Whether a GPU indirect draw silently loses multiview on this backend.
 *
 * Qt's Metal backend derives gl_ViewIndex by multiplying the instance count and
 * binding a view-mask buffer, and it does BOTH only in adjustForMultiViewDraw()
 * -- which qrhimetal.mm calls from draw() (:2499) and drawIndexed() (:2539) and
 * from NEITHER drawIndirect() nor drawIndexedIndirect(). An indirect draw of a
 * multiview shader therefore renders every amplified view into layer 0, with no
 * qWarning: the warning inside adjustForMultiViewDraw cannot fire because the
 * function is never entered. Metal's validation layer names it outright:
 *
 *   Vertex Function(main0): missing Buffer binding at index 24 for spvViewMask[0].
 *
 * The CPU fallback in CustomMesh::drawSingleMesh issues one drawIndexed per
 * command, which DOES go through adjustForMultiViewDraw, so declining GPU
 * indirect restores correct multiview at the cost of N draw calls.
 *
 * Scoped to Metal deliberately: Vulkan and D3D12 implement multiview in the
 * render pass / view instancing, so the indirect entry points inherit it.
 */
inline bool
indirectDrawBreaksMultiView(GraphicsApi api, int multiViewCount) noexcept
{
  return multiViewCount >= 2 && api == GraphicsApi::Metal;
}

/**
 * @brief Whether the GPU-count draw path (drawIndexedIndirectCount) is usable
 *        for a pipeline.
 *
 * Ask this WITH caps.drawIndirectCount at every site that selects the count
 * rung; QRhi's feature flag alone is not enough:
 *
 *  - Metal implements the count draw exclusively through Indirect Command
 *    Buffers, which demand things the flag cannot express (qrhimetal.mm
 *    icbUnavailableReason; the draw is SKIPPED with a warning otherwise):
 *    the graphics pipeline created with QRhiGraphicsPipeline::UsesIndirectDraws
 *    (indirectDrawPipelineFlags()), a depth-stencil renderbuffer created with
 *    NoTransientBacking since the pass is interrupted and restarted
 *    (depthStencilRenderBufferFlags()), and a pipeline whose shaders bind no
 *    texture, sampled or storage, which Metal refuses in such a pipeline.
 *    The first two need the 6.13-era flags (rhiHasIndirectCommandBufferFlags);
 *    the last one is @p pipelineBindsTextures, see shadersBindTextures(). A
 *    declined pipeline takes the multi-draw rung over commands clamped to the
 *    count on the GPU (IndirectCountClamp).
 *
 *  - The multiview-on-Metal indirect break applies to the count entry points
 *    exactly as it does to drawIndexedIndirect (they share the encoder path),
 *    so the existing predicate is folded in.
 */
inline bool drawIndirectCountUsable(
    GraphicsApi api, int multiViewCount, bool pipelineBindsTextures) noexcept
{
  if(indirectDrawBreaksMultiView(api, multiViewCount))
    return false;
  if(api == GraphicsApi::Metal)
    return rhiHasIndirectCommandBufferFlags && !pipelineBindsTextures;
  return true;
}

/// Whether shaders bind a texture the way Qt's Metal backend counts it for
/// indirect command buffers (qrhimetal.mm usesTextures): a combined image
/// sampler, a separate image or a storage image in any stage.
inline bool shadersBindTextures(std::initializer_list<const QShader*> shaders) noexcept
{
  for(const QShader* s : shaders)
  {
    if(!s)
      continue;
    const QShaderDescription d = s->description();
    if(!d.combinedImageSamplers().isEmpty() || !d.separateImages().isEmpty()
       || !d.storageImages().isEmpty())
      return true;
  }
  return false;
}

/**
 * @brief Whether a compute shader reads gl_NumWorkGroups from the
 *        NUMWORKGROUPS_ uniform rather than the built-in.
 *
 * SPIRV-Cross cannot emit the built-in for HLSL, so on D3D libisf's alias
 * routes it through a uniform the CSF node fills before each dispatch. An
 * INDIRECT dispatch's count is decided on the GPU, so there the uniform can
 * only hold the WORKGROUPS ceiling (shader board C33): every other backend
 * keeps the built-in, which ShaderCache restores. On D3D an INDIRECT pass
 * reads it from a copy of its dispatch arguments instead, see
 * numWorkGroupsFromDispatchArgs(). RenderedCSFNode asks the same function to
 * warn when an INDIRECT pass reads it through the uniform.
 * SCORE_GFX_NO_NATIVE_NUM_WORKGROUPS forces the uniform everywhere, INDIRECT
 * passes on D3D included.
 */
inline bool numWorkGroupsThroughUniform(GraphicsApi api) noexcept
{
  if(api == GraphicsApi::D3D11 || api == GraphicsApi::D3D12)
    return true;
  return qEnvironmentVariableIntValue("SCORE_GFX_NO_NATIVE_NUM_WORKGROUPS") > 0;
}

/**
 * @brief Whether an INDIRECT compute pass reads gl_NumWorkGroups from a copy
 *        of its dispatch arguments.
 *
 * Where numWorkGroupsThroughUniform() holds because HLSL has no built-in,
 * RenderedCSFNode copies each INDIRECT dispatch's {x, y, z} into a storage
 * buffer on the GPU just before the dispatch, and the pass reads
 * gl_NumWorkGroups from that buffer.
 */
inline bool numWorkGroupsFromDispatchArgs(GraphicsApi api) noexcept
{
  return (api == GraphicsApi::D3D11 || api == GraphicsApi::D3D12)
         && qEnvironmentVariableIntValue("SCORE_GFX_NO_NATIVE_NUM_WORKGROUPS") <= 0;
}

/**
 * @brief Whether MULTIVIEW must be emulated with one pass per view.
 *
 * gl_ViewIndex becomes HLSL SV_ViewID, which requires shader model 6.1. D3D11
 * is pinned to SM 5.0 for good, and D3D12 drops to 5.0 whenever dxcompiler.dll
 * is absent, so on those targets a multiview shader cannot be COMPILED at all:
 *
 *     Vertex shader error: View Index input is only supported in VS and PS
 *     6.1 or higher.
 *
 * ShaderCache answers this by rewriting gl_ViewIndex to the VIEWINDEX uniform,
 * which the N-pass path stamps per invocation.
 *
 * That rewrite and the choice of render path MUST be driven by the same
 * predicate. When they disagree the failure is silent and looks like a
 * rasterizer bug: a D3D12 shader lowered to read VIEWINDEX while QRhi still
 * reports MultiView gets ONE amplified draw in which passIndex never advances
 * past 0 -- and all six cube faces come back carrying face 0's colour. Ask
 * this function in both places.
 */
inline bool viewIndexNeedsPassIndexFallback(
    GraphicsApi api, const QShaderVersion& version, int multiViewCount) noexcept
{
  // SCORE_GFX_DISABLE_MULTIVIEW means "pretend this backend has no multiview".
  // It also makes this path -- otherwise reachable only on a D3D target --
  // testable everywhere.
  if(qEnvironmentVariableIsSet("SCORE_GFX_DISABLE_MULTIVIEW"))
    return true;

  // gl_ViewIndex becomes GL_OVR_multiview2's gl_ViewID_OVR.
  if(api == GraphicsApi::OpenGL)
    return !score::openGLCompilesMultiviewShaders();

  if(api != GraphicsApi::D3D11 && api != GraphicsApi::D3D12)
    return false;

  // D3D11 is pinned to SM 5.0 for good, so it can never have SV_ViewID.
  if(api == GraphicsApi::D3D11)
    return true;

  // D3D12 without dxcompiler.dll drops to SM 5.0, which has no SV_ViewID
  // either. The ossia SDK ships that runtime, so shipping builds DO reach
  // 6.1 -- but a source build without it still lands here.
  if(version.version() < 61)
    return true;

  // D3D12 ViewInstancing is capped at D3D12_MAX_VIEW_INSTANCE_COUNT == 4.
  // Above that, CreatePipelineState rejects the PSO outright:
  //
  //   Failed to create graphics pipeline state: COM error 0x80070057:
  //   The parameter is incorrect.
  //   Warning! MRT Pipeline not created
  //
  // and with no pipeline nothing draws, so every cube face reads back
  // (0,0,0,255) -- which looks like a rasterizer or copy fault and is neither.
  // Qt encodes the same limit in its QVarLengthArray<D3D12_VIEW_INSTANCE_LOCATION, 4>.
  //
  // A cubemap is inherently 6 views, so CUBEMAP+MULTIVIEW can never use D3D12
  // ViewInstancing -- it is not a Qt bug and not a shim bug, it is the API's
  // limit.
  //
  // Keep the fast path where it is legal: 2- and 4-view shaders still get real
  // ViewInstancing. Only what D3D12 cannot express falls back to N passes.
  if(multiViewCount > 4)
    return true;

  return false;
}

}
