#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <Gfx/Graph/GpuSelection.hpp>
#include <Gfx/Graph/Graph.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/ScreenNode.hpp>
#include <Gfx/Graph/Window.hpp>
#include <Gfx/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/gfx/OpenGL.hpp>
#include <score/tools/Debug.hpp>

#include <QtGui/private/qrhinull_p.h>

#ifndef QT_NO_OPENGL
#include <Gfx/Settings/Model.hpp>

#include <Gfx/InvertYRenderer.hpp>
#include <QOffscreenSurface>
#include <QtGui/private/qrhigles2_p.h>
#endif

#include <score/gfx/Vulkan.hpp>
#if QT_HAS_VULKAN
#if __has_include(<QtGui/private/qrhivulkan_p.h>)
#include <Gfx/Graph/VulkanVideoDevice.hpp>
#include <Gfx/Graph/interop/VkExternalMemoryHelpers.hpp>
#include <QtGui/private/qrhivulkan_p.h>
#if __has_include(<vulkan/vulkan_win32.h>)
#include <vulkan/vulkan.h>
#ifdef Q_OS_WIN
#include <vulkan/vulkan_win32.h>
#endif
#endif
#else
#undef QT_HAS_VULKAN
#endif
#endif

#ifdef Q_OS_WIN
#include <QtGui/private/qrhid3d11_p.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
#include <d3d12sdklayers.h>
#endif
#endif

#ifdef Q_OS_DARWIN
#include <QtGui/private/qrhimetal_p.h>
#endif

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QScreen>
#include <QOpenGLDebugLogger>
#include <QStandardPaths>
#include <QThreadPool>
#include <QWindow>

#include <algorithm>
#include <utility>

namespace score::gfx
{
#if defined(__APPLE__)
void setMetalDisplaySync(QWindow& window, bool sync);
#endif

namespace
{
// The D3D debug layer and the RHI debug markers were gated on NDEBUG, which
// puts them out of reach in Release -- the configuration release testing and
// the GPU validation matrix actually build. Keep the Debug behaviour and let a
// Release binary opt in at run time.
bool gpuDebugRequested() noexcept
{
#if !defined(NDEBUG)
  return true;
#else
  static const bool requested
      = qEnvironmentVariableIntValue("SCORE_GPU_VALIDATION") != 0;
  return requested;
#endif
}
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
// QRhi's enableDebugLayer flag turns on CPU-side D3D12 validation. Shader
// descriptor accesses and resource states on the GPU timeline need GBV, which
// must be enabled before QRhi creates its ID3D12Device.
void enableD3D12GpuValidationIfRequested() noexcept
{
  const int level = qEnvironmentVariableIntValue("SCORE_GPU_VALIDATION");
  if(level < 1)
    return;

  // Device Removed Extended Data: auto-breadcrumbs and page-fault reporting,
  // so a removal (a TDR, a GPU page fault) names the command it died in. The
  // debug layer alone says nothing about GPU-timeline faults. Must be set
  // before the device is created; OutputNode logs it when the device is lost.
  ID3D12DeviceRemovedExtendedDataSettings* dred{};
  if(SUCCEEDED(D3D12GetDebugInterface(
         __uuidof(ID3D12DeviceRemovedExtendedDataSettings),
         reinterpret_cast<void**>(&dred))))
  {
    dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    dred->Release();
    qDebug() << "D3D12 DRED (auto-breadcrumbs, page faults) active";
  }

  if(level < 2)
    return;

  ID3D12Debug1* debug{};
  if(FAILED(D3D12GetDebugInterface(
         __uuidof(ID3D12Debug1), reinterpret_cast<void**>(&debug))))
  {
    qWarning() << "D3D12 GPU validation requested but Graphics Tools are unavailable";
    return;
  }

  debug->EnableDebugLayer();
  debug->SetEnableGPUBasedValidation(TRUE);
  debug->SetEnableSynchronizedCommandQueueValidation(TRUE);
  debug->Release();
  qDebug() << "D3D12 GPU-based and synchronized queue validation active";
}
#endif

#ifndef QT_NO_OPENGL
// OpenGL's counterpart to the D3D debug layer and the Vulkan validation layers.
// Without this, a GL run reports no errors because nothing is listening --
// not because the driver had nothing to say. Needs a context created with
// QSurfaceFormat::DebugContext and the KHR_debug entry points.
void installGlDebugLogger(QRhi* rhi)
{
  if(!rhi || !gpuDebugRequested())
    return;
  auto* ctx = QOpenGLContext::currentContext();
  if(!ctx)
    return;
  if(!ctx->hasExtension(QByteArrayLiteral("GL_KHR_debug")))
  {
    qDebug() << "GL validation requested but GL_KHR_debug is unavailable";
    return;
  }

  auto* logger = new QOpenGLDebugLogger(ctx);
  if(!logger->initialize())
  {
    delete logger;
    return;
  }
  QObject::connect(
      logger, &QOpenGLDebugLogger::messageLogged, logger,
      [](const QOpenGLDebugMessage& m) {
    // Drivers emit a lot of NotificationSeverity chatter (buffer placement
    // hints and the like). Keeping it at debug level means a real warning is
    // not buried in it; SCORE_GPU_VALIDATION=2 promotes everything.
    const bool verbose = qEnvironmentVariableIntValue("SCORE_GPU_VALIDATION") > 1;
    if(m.severity() == QOpenGLDebugMessage::NotificationSeverity && !verbose)
    {
      qDebug() << "gl-note:" << m.message();
      return;
    }
    // Synchronous logging, so the message is emitted at the offending call and
    // a backtrace under a debugger points at the real site.
    qWarning() << "GL-VALIDATION:" << m.severity() << m.type() << m.source()
               << m.message();
      });
  logger->startLogging(QOpenGLDebugLogger::SynchronousLogging);
  logger->enableMessages();
  qDebug() << "GL validation active (KHR_debug, synchronous)";
}

void useFirstProvokingVertex(QRhi* rhi)
{
  if(!rhi || !rhi->makeThreadLocalNativeContextCurrent())
    return;
  auto* ctx = QOpenGLContext::currentContext();
  if(!ctx || ctx->isOpenGLES())
    return;
  using ProvokingVertexFn = void(QOPENGLF_APIENTRYP)(GLenum);
  auto fn = reinterpret_cast<ProvokingVertexFn>(
      ctx->getProcAddress(QByteArrayLiteral("glProvokingVertex")));
  if(!fn)
    return;
  constexpr GLenum first_vertex_convention = 0x8E4D;
  fn(first_vertex_convention);
}
#endif

// Persistent pipeline cache. Saved on QRhi destruction, loaded right after
// QRhi creation. Keyed per backend so different APIs don't overwrite each
// other's cache. Gated on QRhi::Feature::PipelineCacheDataLoadSave.
static QString pipelineCacheFilePath(GraphicsApi api)
{
  QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if(root.isEmpty())
    root = QDir::tempPath();
  QDir().mkpath(root + QStringLiteral("/ossia-score/pipeline-cache"));
  const char* apiName = "unknown";
  switch(api)
  {
    case Null:   apiName = "null"; break;
    case OpenGL: apiName = "gl"; break;
    case Vulkan: apiName = "vk"; break;
    case D3D11:  apiName = "d3d11"; break;
    case D3D12:  apiName = "d3d12"; break;
    case Metal:  apiName = "metal"; break;
  }
  return QStringLiteral("%1/ossia-score/pipeline-cache/%2.bin")
      .arg(root)
      .arg(QString::fromLatin1(apiName));
}

static void tryLoadPipelineCache(QRhi* rhi, GraphicsApi api)
{
  if(!rhi || !rhi->isFeatureSupported(QRhi::PipelineCacheDataLoadSave))
    return;
  QFile f(pipelineCacheFilePath(api));
  if(!f.open(QIODevice::ReadOnly))
    return;
  rhi->setPipelineCacheData(f.readAll());
}

// Pure disk I/O — no QRhi access, so it is safe to run off the render thread.
static void writePipelineCacheToDisk(QByteArray data, GraphicsApi api)
{
  if(data.isEmpty())
    return;
  QFile f(pipelineCacheFilePath(api));
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return;
  f.write(data);
}

// Synchronous store: grabs the cache bytes from the QRhi (must be on the
// render thread) and writes them inline. Used on shutdown (preRhiDestroy)
// where the QRhi is about to be destroyed and we must finish before it goes.
static void tryStorePipelineCache(QRhi* rhi, GraphicsApi api)
{
  if(!rhi || !rhi->isFeatureSupported(QRhi::PipelineCacheDataLoadSave))
    return;
  writePipelineCacheToDisk(rhi->pipelineCacheData(), api);
}

// Mid-session store: grabs the cache bytes on the render thread (QRhi access),
// then offloads the blocking file write to a worker thread so the render
// thread doesn't stall on disk I/O right after a PSO-compile burst. The
// QByteArray is copied into the task (implicitly shared, cheap) and outlives
// the QRhi-independent write.
static void tryStorePipelineCacheAsync(QRhi* rhi, GraphicsApi api)
{
  if(!rhi || !rhi->isFeatureSupported(QRhi::PipelineCacheDataLoadSave))
    return;
  QByteArray data = rhi->pipelineCacheData();
  if(data.isEmpty())
    return;
  QThreadPool::globalInstance()->start(
      [data = std::move(data), api]() mutable {
    writePipelineCacheToDisk(std::move(data), api);
  });
}
}

std::shared_ptr<RenderState> createRenderState(
    GraphicsApi graphicsApi, QSize sz, QWindow* window,
    SharedDeviceMode deviceMode, const QSurfaceFormat* windowFormat)
{
  auto st = std::make_shared<RenderState>();
  RenderState& state = *st;
  state.api = graphicsApi;

  state.samples = Gfx::Settings::samplesForCurrentApplication(graphicsApi);

  auto populateCaps = [graphicsApi](RenderState& s) {
    // Load persisted pipeline cache (if any) and set up a save-on-destroy
    // hook that writes it back before QRhi is deleted.
    if(s.rhi)
    {
      tryLoadPipelineCache(s.rhi, graphicsApi);
      QRhi* rhiPtr = s.rhi;
      s.preRhiDestroy = [rhiPtr, graphicsApi]() {
        tryStorePipelineCache(rhiPtr, graphicsApi);
      };
      // Mid-session flush for crash-resilient cache persistence.
      // RenderList::render throttles this after PSO stalls; the QRhi read
      // happens here on the render thread but the blocking file write is
      // offloaded to a worker so the render thread isn't stalled on disk
      // right after a PSO-compile burst.
      s.savePipelineCache = [rhiPtr, graphicsApi]() {
        tryStorePipelineCacheAsync(rhiPtr, graphicsApi);
      };
    }
    if(s.rhi)
    {
      s.caps.populate(*s.rhi);
    }
    // Clamp the requested sample count against what the hardware actually
    // supports. Without this, asking for e.g. 16x MSAA on a card that only
    // does 8x silently mismatches between the value stored in
    // RenderList::m_samples (16) and what QRhi actually uses on render
    // targets (8 — clamped via effectiveSampleCount), which breaks
    // pipeline/RT sample-count matching on Vulkan.
    if(s.rhi && s.samples > 1 && !s.caps.multisampleTexture)
    {
      qWarning() << "createRenderState: requested samples=" << s.samples
                 << "but this backend cannot create multisample textures"
                 << "— rendering without anti-aliasing";
      s.samples = 1;
    }
    if(s.rhi && s.samples > 1)
    {
      const auto supported = s.rhi->supportedSampleCounts();
      if(supported.isEmpty())
      {
        s.samples = 1;
      }
      else
      {
        // supportedSampleCounts() is sorted ascending. Pick exact match or
        // the largest value <= requested; otherwise fall back to smallest.
        int chosen = supported.first();
        for(int v : supported)
        {
          if(v == s.samples)
          {
            chosen = v;
            break;
          }
          if(v < s.samples)
            chosen = v;
        }
        if(chosen != s.samples)
        {
          qWarning() << "createRenderState: requested samples=" << s.samples
                     << "not in supported list" << supported
                     << "— clamping to" << chosen;
          s.samples = chosen;
        }
      }
    }
  };

  QRhi::Flags flags{};
  if(gpuDebugRequested())
    flags |= QRhi::EnableDebugMarkers;
  // Let the RHI save per-backend pipeline binary cache so subsequent runs
  // skip the initial pipeline compilation cost (big win for Vulkan/D3D12).
  flags |= QRhi::EnablePipelineCacheDataSave;

  // Enable per-command-buffer GPU timestamps. Required for the per-pass
  // GPU timing panel — without this flag,
  // QRhiCommandBuffer::lastCompletedGpuTime() returns 0 on Vulkan/D3D12/Metal.
  // Negligible overhead when no timer instance is active.
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  flags |= QRhi::EnableTimestamps;
#endif

#ifndef QT_NO_OPENGL
  if(graphicsApi == OpenGL)
  {
    QRhiGles2InitParams params;
    if(window)
    {
      params.format = window->format();
      params.window = window;
    }
    else if(windowFormat)
    {
      params.format = *windowFormat;
    }

    // Pin the renderable type before anything is built from this format: an EGL config
    // is chosen from the surface, so a fallback surface created from the unpinned
    // QSurfaceFormat::defaultFormat() can yield a GLES context while the shaders are
    // baked for desktop GLSL only. QRhi then finds no matching shader variant and
    // creates no pipelines, and every draw is skipped.
    score::GLCapabilities caps;
    caps.setupFormat(params.format);

    // Only ask for an explicit sample count when MSAA is actually wanted.
    // Requesting samples=1 is NOT the same request as leaving it unset, and on
    // macOS it makes a later present crash inside Apple's GL-on-Metal shim
    // (gldUpdateReadFramebuffer, NULL colour attachment) once an offscreen
    // frame has been interleaved with window frames on the same QRhi. Both
    // conditions are necessary.
    //
    // Set before the fallback surface is built from this format: GLX refuses
    // to make a multisample context current on a single-sample pbuffer, and
    // QRhi::create then fails for every windowless output.
    if(state.samples > 1)
      params.format.setSamples(state.samples);

#if defined(__EMSCRIPTEN__)
    // Qt for wasm binds a QOpenGLContext to the *first* surface it is ever made
    // current with (QWasmOpenGLContext::m_contextOwningSurface) and then refuses
    // any other: makeCurrent() returns false and, crucially, isValid() also
    // returns false. QRhiGles2::ensureContext() reads that pair as a lost
    // context and latches contextLost = true forever.
    //
    // QRhiGles2 switches to its fallback surface exactly when its own context is
    // not the currently current one:
    //
    //   if (!surface) {
    //     if (currentSurfaceForCurrentContext(ctx)) return true;
    //     surface = evaluateFallbackSurface();   // the QOffscreenSurface
    //
    // With a single GL output that never happens -- the context stays current
    // after beginFrame, so every off-frame resource creation takes the early
    // return. With two GL outputs (a window device plus the Inspector's texture
    // preview, say) they take "current" from each other, so as soon as one of
    // them creates a resource outside a frame it is sent to its offscreen
    // fallback, makeCurrent fails, and that output is dead for good: black from
    // creation, never recovering, until the device is deleted and recreated.
    //
    // Give it a single surface to live on and the mismatch cannot arise. Note
    // this is not the browser losing a context: the real WebGL contexts stay
    // healthy and no webglcontextlost event is ever delivered.
    if(window)
    {
      params.fallbackSurface = window;
    }
    else
    {
      state.surface = QRhiGles2InitParams::newFallbackSurface(params.format);
      params.fallbackSurface = state.surface;
    }
#else
    state.surface = QRhiGles2InitParams::newFallbackSurface(params.format);
    params.fallbackSurface = state.surface;
#endif

    if(gpuDebugRequested())
      params.format.setOption(QSurfaceFormat::DebugContext);
    state.rhi = QRhi::create(QRhi::OpenGLES2, &params, flags);
    if(!state.rhi)
    {
      // Browsers cap the number of simultaneous WebGL contexts (Chrome: 16)
      // and score creates one QRhi -- hence one context -- per output window,
      // on top of the one every OpenGL QWindow already needs. Past the cap
      // context creation fails, and until now that failure was silent: no
      // swapchain was created, Window::render() returned immediately and the
      // output window stayed black for the rest of its life.
      qCritical() << "createRenderState: QRhi::create(OpenGLES2) FAILED. "
                     "This output will never render.";
    }
    else
    {
      state.version = Gfx::Settings::shaderVersionForRhi(OpenGL, *state.rhi);
      installGlDebugLogger(state.rhi);
      useFirstProvokingVertex(state.rhi);
      state.renderSize = sz;
      populateCaps(state);
      return st;
    }
  }
#endif

#if QT_HAS_VULKAN
  if(graphicsApi == Vulkan)
  {
    QRhiVulkanInitParams params;
    // External-memory/-semaphore extensions for GPU interop (CUDA P2P, Spout,
    // DMA-BUF), required for vkGetMemoryFdKHR / vkGetMemoryWin32HandleKHR to
    // resolve. The shared-device path (Qt >= 6.6) requests them through
    // sharedVulkanDeviceExtensions(); this covers the fallback QRhi-owned device.
    // Platform-gated to where the handle types exist.
#if defined(_WIN32)
    params.deviceExtensions << VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME
                            << VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME
                            << VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME
#ifdef VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
        // Lets a capture slot's own pages be imported as VkDeviceMemory so the
        // frame the vendor SDK already wrote needs no further CPU copy; Qt's
        // uploadTexture otherwise re-stages it through the small host-visible
        // BAR heap (see interop/VkHostImportUpload.hpp).
                            << VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
#endif
        ;
#else
    params.deviceExtensions << VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME
                            << VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME
                            << VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME
#ifdef VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME
#endif
#ifdef VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME
                            << VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME
#endif
#ifdef VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
                            << VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
#endif
        ;
#if defined(__linux__)
    // DMA-BUF zero-copy (VAAPI / DRM-PRIME video, PipeWire capture):
    // DMABufPlaneImporter::isAvailable needs vkGetMemoryFdPropertiesKHR and
    // vkGetImageDrmFormatModifierPropertiesEXT resolved on the device, as on
    // the shared device (sharedVulkanDeviceExtensions()). The last three are
    // what image_drm_format_modifier depends on below Vulkan 1.2 (bind_memory2
    // and sampler_ycbcr_conversion are core in 1.1, image_format_list in 1.2);
    // naming them on a newer device is harmless. QRhi drops, with a warning,
    // any the physical device does not support.
#ifdef VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME
    params.deviceExtensions << VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
#endif
#ifdef VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME
    params.deviceExtensions << VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME;
#endif
#ifdef VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME
    params.deviceExtensions << VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME;
#endif
#ifdef VK_KHR_BIND_MEMORY_2_EXTENSION_NAME
    params.deviceExtensions << VK_KHR_BIND_MEMORY_2_EXTENSION_NAME;
#endif
#ifdef VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME
    params.deviceExtensions << VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME;
#endif
#endif
#endif

    if(window)
    {
      params.inst = window->vulkanInstance();
      params.window = window;
    }
    else
    {
      params.inst = score::gfx::staticVulkanInstance();
    }
    // No instance (headless platform plugins cannot create one): bail to the
    // null-rhi state instead of letting QRhi::create dereference it.
    if(!params.inst)
      return st;
    state.version = Gfx::Settings::shaderVersionForAPI(Vulkan);

    // Create shared VkDevice with video decode queues BEFORE QRhi, on the
    // GPU resolveSharedVulkanPhysicalDevice picks; the fallback imports it too.
#if defined(VK_KHR_video_decode_queue) && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if(!qEnvironmentVariableIsSet("SCORE_GFX_NO_SHARED_VKDEVICE"))
    {
      const bool cached = deviceMode == SharedDeviceMode::Cached
                          && !sharedVulkanDeviceCacheDisabled();
      auto sharedDev = cached ? sharedVulkanDeviceCache().acquire(params.inst)
                              : createSharedVulkanDevice(params.inst);
      if(sharedDev)
      {
        // The shared device enables every queried feature, so interop fast
        // paths (timeline-semaphore ordering) are legal on it — unlike on
        // QRhi-created devices.
        vkinterop::setDeviceTimelineSemaphoresEnabled(
            sharedDev.timelineSemaphores);
        QRhiVulkanNativeHandles importedHandles;
        importedHandles.physDev = sharedDev.physDev;
        importedHandles.dev = sharedDev.dev;
        importedHandles.gfxQueueFamilyIdx = sharedDev.gfxQueueFamilyIdx;
        importedHandles.gfxQueueIdx = 0;
        importedHandles.gfxQueue = sharedDev.gfxQueue;
        importedHandles.inst = params.inst;

        state.rhi = QRhi::create(QRhi::Vulkan, &params, flags, &importedHandles);
        if(state.rhi)
        {
          // Runs from RenderState::destroy(), i.e. after `delete rhi` — the
          // QRhi still touches the imported device while shutting down.
          if(cached)
            state.customDeviceCleanup = [dev = sharedDev.dev]() {
              sharedVulkanDeviceCache().release(dev);
            };
          else
            state.customDeviceCleanup
                = [dev = sharedDev.dev, inst = params.inst]() {
              destroySharedVulkanDevice(inst, dev);
            };
          state.renderSize = sz;
          populateCaps(state);
          return st;
        }
        if(cached)
          sharedVulkanDeviceCache().release(sharedDev.dev);
        else
          sharedDev.destroy(params.inst);
      }
    }
#endif

    // Fallback: let QRhi create its own VkDevice (no video decode queues)
    if(!state.rhi)
    {
      QRhiVulkanNativeHandles physDevOnly;
#if defined(VK_KHR_video_decode_queue) && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
      physDevOnly.physDev = resolveSharedVulkanPhysicalDevice(params.inst);
#endif
      state.rhi = QRhi::create(
          QRhi::Vulkan, &params, flags, physDevOnly.physDev ? &physDevOnly : nullptr);
    }

    if(state.rhi)
    {
      state.renderSize = sz;
      populateCaps(state);
      return st;
    }
  }
#endif

#ifdef Q_OS_WIN
  if(graphicsApi == D3D11)
  {
    QRhiD3D11InitParams params;
    params.enableDebugLayer = gpuDebugRequested();
    // if (framesUntilTdr > 0)
    // {
    //   params.framesUntilKillingDeviceViaTdr = framesUntilTdr;
    //   params.repeatDeviceKill = true;
    // }
    state.version = Gfx::Settings::shaderVersionForAPI(D3D11);

    // Ask for feature level 11_1 explicitly.
    //
    // QRhiD3D11 passes pFeatureLevels == nullptr to D3D11CreateDevice unless a
    // level was requested -- its own comment at qrhid3d11.cpp:307 says
    // "Normally we won't specify a requested feature level list, except when a
    // level was specified in importParams" -- and that form is documented never
    // to return an 11_1 device, even on hardware that supports it.
    //
    // 11_0 is not merely a smaller number here. It has no UAVs outside the
    // pixel and compute stages, and 8 compute UAV slots instead of 64. Qt bakes
    // HLSL with FORCE_STORAGE_BUFFER_AS_UAV set unconditionally
    // (qspirvshader.cpp), so EVERY SSBO -- read-only ones included -- becomes a
    // UAV. On an 11_0 device that makes CreateVertexShader fail with
    // E_INVALIDARG for any vertex shader carrying a storage block, and
    // CreateComputeShader fail past 8 of them, with "Failed to create
    // vertex/compute shader: COM error 0x80070057". MaxFragmentStorageBuffers
    // also goes 8 -> 64 (qrhid3d11.cpp:769) as a side benefit.
    //
    // featureLevel is honoured even with dev/context null: qrhid3d11.cpp:174
    // reads it outside the imported-device branch. A zero adapterLuid, which
    // :256 ignores, keeps QRhi's own adapter selection.
    //
    // A vertex-stage SSBO is still not usable: MaxVertexStorageBuffers is
    // hardcoded 0 at every feature level (qrhid3d11.cpp:766), so Qt's SRB
    // translation never binds a vertex-stage UAV. Such a shader stops failing
    // to build and reads zero instead; the vertex-SSBO diagnostic fires on
    // released Qt so that path stays loud.
    //
    // A single-entry level list makes D3D11CreateDevice fail outright where
    // 11_1 is unavailable, so fall back to QRhi's own probe. That matters for
    // pre-11_1 hardware: NVIDIA Fermi/Kepler/Maxwell-1, AMD TeraScale, Intel
    // Ivy Bridge, which keep the unrequested-level behaviour.
    QRhiD3D11NativeHandles adapterHandles{};
    const auto luid = score::gfx::selectedD3DAdapterLuid();
    if(luid)
    {
      adapterHandles.adapterLuidLow = luid->low;
      adapterHandles.adapterLuidHigh = luid->high;
    }
    QRhiD3D11NativeHandles d3d11Handles = adapterHandles;
    d3d11Handles.featureLevel = 0xb100; // D3D_FEATURE_LEVEL_11_1
    state.rhi = QRhi::create(QRhi::D3D11, &params, flags, &d3d11Handles);
    if(!state.rhi)
    {
      qDebug() << "score: no D3D11 feature level 11_1 device, falling back";
      state.rhi
          = QRhi::create(QRhi::D3D11, &params, flags, luid ? &adapterHandles : nullptr);
    }
    if(state.rhi)
    {
      state.renderSize = sz;
      populateCaps(state);
      return st;
    }
  }
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  else if(graphicsApi == D3D12)
  {
    QRhiD3D12InitParams params;
    params.enableDebugLayer = gpuDebugRequested();
    enableD3D12GpuValidationIfRequested();
    // if (framesUntilTdr > 0)
    // {
    //   params.framesUntilKillingDeviceViaTdr = framesUntilTdr;
    //   params.repeatDeviceKill = true;
    // }
    state.version = Gfx::Settings::shaderVersionForAPI(D3D12);
    QRhiD3D12NativeHandles adapterHandles{};
    const auto luid = score::gfx::selectedD3DAdapterLuid();
    if(luid)
    {
      adapterHandles.adapterLuidLow = luid->low;
      adapterHandles.adapterLuidHigh = luid->high;
    }
    state.rhi
        = QRhi::create(QRhi::D3D12, &params, flags, luid ? &adapterHandles : nullptr);
    if(state.rhi)
    {
      state.renderSize = sz;
      populateCaps(state);
      return st;
    }
  }
#endif
#endif

#ifdef Q_OS_DARWIN
  if(graphicsApi == Metal)
  {
    QRhiMetalInitParams params;
    state.version = Gfx::Settings::shaderVersionForAPI(Metal);
    state.rhi = QRhi::create(QRhi::Metal, &params, flags);
    if(state.rhi)
    {
      state.renderSize = sz;
      populateCaps(state);
      return st;
    }
  }
#endif

  if(!state.rhi)
  {
    // Loud, and a warning rather than a debug line. The Null backend accepts
    // every call and draws nothing, so a harness that only checks "the frame is
    // not blank" passes on a constant colour and reports success while
    // verifying nothing.
    qWarning() << "score::gfx: NULL RHI BACKEND — no GPU backend could be "
                  "created, so nothing will actually be rendered. Under "
                  "QT_QPA_PLATFORM=offscreen this is expected: Qt's offscreen "
                  "integration provides OpenGL only through GLX, so with no X "
                  "server there is no GL at all. Use a real X server (Xvfb) "
                  "with QT_QPA_PLATFORM=xcb for a run that renders.";

    QRhiNullInitParams params;
    state.version = QShaderVersion(120);
    state.rhi = QRhi::create(QRhi::Null, &params, flags);
    state.renderSize = sz;
    state.api = GraphicsApi::Null;
    populateCaps(state);
    return st;
  }

  populateCaps(state);
  return st;
}

static std::shared_ptr<RenderState>
createRenderState(QWindow& window, GraphicsApi graphicsApi)
{
  return createRenderState(graphicsApi, window.size(), &window);
}

ScreenNode::ScreenNode(Configuration conf, bool embedded, bool fullScreen)
    : OutputNode{}
    , m_conf{conf}
    , m_embedded{embedded}
    , m_fullScreen{fullScreen}
    , m_ownsWindow{true}
{
  input.push_back(new Port{this, {}, Types::Image, {}});
}

ScreenNode::~ScreenNode()
{
  if(m_swapChain)
  {
    // Order matters: clear the alias + flag on the Window BEFORE releasing
    // the QRhiSwapChain. A queued QExposeEvent landing between the deferred
    // delete and the nullings would otherwise observe the inconsistent
    // state (m_hasSwapChain == true && m_swapChain still aliasing freed
    // memory).
    if(m_window)
    {
      m_window->m_hasSwapChain = false;
      m_window->m_swapChain = nullptr;
    }

    m_swapChain->deleteLater();
  }

  if(m_window && m_window->state)
  {
    // Same contract destroyOutput() honours, for the paths that reach the
    // destructor without going through it: the registry outlives a RenderList
    // rebuild, so its QRhi resources have to be freed while the QRhi is still
    // alive. Skipping it leaks every registry buffer into the device that is
    // deleted three lines below, and Vulkan turns that into a hard failure --
    //   UNFREED ALLOCATION; Name: GpuResourceRegistry::env/0; Type: BUFFER
    //   ASSERT "Some allocations were not freed before destruction of this
    //           memory block!" (vk_mem_alloc.h)
    // releaseRegistry() is idempotent, so calling it here costs nothing when
    // destroyOutput() already ran.
    releaseRegistry();

    delete m_window->state->renderPassDescriptor;
    m_window->state->renderPassDescriptor = nullptr;

    delete m_depthStencil;
    m_depthStencil = nullptr;

    delete m_window->state->rhi;
    m_window->state->rhi = nullptr;

    delete m_window->state->surface;
    m_window->state->surface = nullptr;
  }
}

bool ScreenNode::canRender() const
{
  // The swapchain must have been through a successful createOrResize() before
  // the render list is built against it: otherwise every render target is
  // sized from an empty swapchain and the window stays black until something
  // else happens to rebuild the graph.
  return bool(m_window) && m_window->m_hasSwapChain;
}

void ScreenNode::startRendering()
{
  if(onFps)
    onFps(0.f);
  if(m_window)
  {
    // Symmetric with stopRendering()'s clear, and installed here rather than
    // only in createOutput: a rebuild that keeps the window alive would
    // otherwise leave the vsync path with no per-frame m_canRender refresh
    // (the timer path gets it from ScreenNode::render()).
    m_window->onAboutToRender = [this] { onRendererChange(); };
    m_window->onRender = [this](QRhiCommandBuffer& commands) {
      if(auto r = m_window->state->renderer.lock())
      {
        m_window->m_canRender = r->renderers.size() > 1;
        r->render(commands);
      }
    };
  }
}

void ScreenNode::render()
{
  // Used when we don't have vsync: request an update on the Window
  if(m_window)
  {
    // Window::render() bails on a lost context by itself, so this is only about
    // not doing the per-tick work either: this is the second, independent
    // driver of the render loop (GfxContext::on_manual_timer /
    // on_no_vsync_timer -> ScreenNode::render), next to the window's own update
    // requests.
    if(m_window->deviceLost())
      return;

    onRendererChange();
    m_window->render();
  }
}

bool ScreenNode::deviceLost() const noexcept
{
  return m_window && m_window->deviceLost();
}

void ScreenNode::onRendererChange()
{
  if(m_window)
  {
    if(m_window->state)
    {
      if(auto r = m_window->state->renderer.lock())
      {
        const bool canRender = r->renderers.size() > 1;
        // Called once per frame: only report transitions.
        m_window->m_canRender = canRender;
        return;
      }
    }
    m_window->m_canRender = false;
  }
}

void ScreenNode::stopRendering()
{
  if(m_window)
  {
    m_window->m_canRender = false;
    m_window->onAboutToRender = {};
    m_window->onClose = {};
    m_window->onRender = [](QRhiCommandBuffer&) {};
    if(m_window->state)
      m_window->state->renderer = {};
    ////window->state->hasSwapChain = false;
  }
  if(onFps)
    onFps(0.f);
}

void ScreenNode::setRenderer(std::shared_ptr<RenderList> r)
{
  // m_window can be null after destroyOutput() (which calls m_window.reset()).
  // Reachable from Graph::createOutputRenderList paths after a graphics-API
  // switch / sample-count change / output-disable cycle. Sibling guards
  // already exist in stopRendering and onRendererChange below.
  if(m_window && m_window->state)
    m_window->state->renderer = r;
}

RenderList* ScreenNode::renderer() const
{
  if(m_window && m_window->state)
    return m_window->state->renderer.lock().get();
  else
    return nullptr;
}

void ScreenNode::setScreen(QScreen* scr)
{
  m_screen = scr;
  if(m_window)
  {
    m_window->setScreen(scr);
  }
}

void ScreenNode::setPosition(QPoint pos)
{
  m_pos = pos;
  if(m_window)
  {
    m_window->setPosition(pos);
  }
}

void ScreenNode::setTitle(QString title)
{
  m_title = title;
  if(m_window)
  {
    m_window->setTitle(title);
  }
}

void ScreenNode::setConfiguration(Configuration conf)
{
  m_conf = conf;
}

void ScreenNode::setSwapchainFlag(Gfx::SwapchainFlag flag)
{
  if(m_swapchainFlag == flag)
    return;
  m_swapchainFlag = flag;
  // Live flag change (sRGB toggle) requires the swapchain to be recreated
  // with the new flag bits -- setFlags happens in createOutput. destroyOutput
  // tears down; Graph::createOutputRenderList rebuilds on next reconcile (same
  // pattern updateGraphicsAPI uses for sample-count).
  //
  // The Graph-owned RenderList holds QRhiResources belonging to the QRhi
  // destroyOutput() is about to `delete`; release it first.
  if(m_window)
  {
    releaseOwnedRenderList();
    destroyOutput();
  }
}

void ScreenNode::setSwapchainFormat(Gfx::SwapchainFormat format)
{
  if(m_swapchainFormat == format)
    return;
  m_swapchainFormat = format;
  // Same rebuild rationale as setSwapchainFlag above: without the rebuild
  // the field stays updated but the live swapchain keeps its prior format
  // (HDR↔SDR toggle silently inert).
  if(m_window)
  {
    releaseOwnedRenderList();
    destroyOutput();
  }
}

void ScreenNode::setSize(QSize sz)
{
  m_sz = sz;
  if(m_window)
  {
    m_window->setGeometry({m_window->position(), sz});
  }
}

void ScreenNode::setRenderSize(QSize sz)
{
  if(sz.width() >= 1 && sz.height() >= 1)
    m_renderSz = sz;
  else
    m_renderSz = std::nullopt;

  if(m_window && m_window->onResize)
  {
    m_window->onResize();
  }
}

void ScreenNode::setFullScreen(bool b)
{
  m_fullScreen = b;
  if(m_window)
  {
    if(b)
    {
      if(!(m_window->windowStates() & Qt::WindowFullScreen))
        m_normalGeometry = m_window->geometry();
      // Same as at show time: land on the screen's top-left pixel at its full
      // size first, or the platform may keep the offset the window had.
      if(auto* scr = m_screen ? m_screen : m_window->screen())
        m_window->setGeometry(scr->geometry());
      // A hidden window keeps the state for when it is shown
      if(m_visible)
        m_window->showFullScreen();
      else
        m_window->setWindowStates(Qt::WindowFullScreen);
    }
    else
    {
      if(m_visible)
        m_window->showNormal();
      else
        m_window->setWindowStates(Qt::WindowNoState);
    }
  }
}

void ScreenNode::setVisible(bool b)
{
  m_visible = b;
  if(!m_window || m_embedded || b == m_window->isVisible())
    return;

  if(!b)
  {
    m_window->hide();
  }
  else if(m_fullScreen)
  {
    setFullScreen(true);
  }
  else
  {
#if defined(__EMSCRIPTEN__)
    // See createOutput
    m_window->showNormal();
#else
    m_window->show();
#endif
  }
}

void ScreenNode::setCursor(bool b)
{
  if(m_window)
  {
    if(b && m_window->cursor() == Qt::BlankCursor)
    {
      m_window->unsetCursor();
    }
    else if(!b && m_window->cursor() != Qt::BlankCursor)
    {
      m_window->setCursor(Qt::BlankCursor);
    }
  }
}

static bool titleBarIsOnAScreen(QPoint pos, QSize size)
{
  const int w = std::clamp(size.isValid() ? size.width() : 1280, 1, 200);
  const QRect titleBar{QPoint{pos.x(), pos.y() - 24}, QSize{w, 24}};
  for(const QScreen* s : QGuiApplication::screens())
  {
    if(!s)
      continue;
    const QRect visible = s->availableGeometry().intersected(titleBar);
    if(visible.width() >= std::min(w, 40) && visible.height() >= 12)
      return true;
  }
  return false;
}

static QPoint centredOn(const QScreen& screen, QSize size)
{
  const QRect a = screen.availableGeometry();
  return {
      a.x() + std::max(0, (a.width() - size.width()) / 2),
      a.y() + std::max(48, (a.height() - size.height()) / 2)};
}

void ScreenNode::createOutput(score::gfx::OutputConfiguration conf)
{
  m_onReleaseRenderList = conf.onReleaseRenderList;

  // A window outlives graph rebuilds, and it outlives being closed: only
  // destroyOutput() resets it. So do not recreate the window here, but do
  // re-bind its callbacks.
  const bool reusingWindow = bool(m_window);
  if(m_ownsWindow)
  {
    // Recreating would free the in-flight Window, and the RenderState it
    // co-owns, while queued expose and deferred-delete events still reference
    // them. initializeOutput() re-enters here whenever renderState() is null,
    // which is exactly the transient state of a freshly created window still
    // waiting for its first expose.
    if(!m_window)
    {
      m_window = std::make_shared<Window>(conf.graphicsApi);
      if(m_embedded)
        m_window->unsetCursor();
    }
  }

  // The signals fan out to this node's own callbacks, which do not change with
  // the configuration, so they are connected once per window.
  if(!reusingWindow)
  {
  QObject::connect(
      m_window.get(), &QWindow::windowStateChanged, [this](Qt::WindowState st) {
    if(st != Qt::WindowNoState || !m_normalGeometry || !m_window)
      return;
    const QRect g = *m_normalGeometry;
    m_normalGeometry.reset();
    m_window->setGeometry(g);
  });
  m_visibleConnection = QObject::connect(
      m_window.get(), &QWindow::visibleChanged, [this](bool v) {
    if(onVisibilityChanged)
      onVisibilityChanged(v);
  });
  QObject::connect(m_window.get(), &Window::xChanged, [this](int x) {
    if(onWindowMove)
      onWindowMove(QPointF(x, m_window->y()));
  });
  QObject::connect(m_window.get(), &Window::yChanged, [this](int y) {
    if(onWindowMove)
      onWindowMove(QPointF(m_window->x(), y));
  });
  QObject::connect(m_window.get(), &Window::mouseMove, [this](QPointF s, QPointF w) {
    if(onMouseMove)
      onMouseMove(s, w);
  });
  QObject::connect(m_window.get(), &Window::tabletMove, [this](QTabletEvent* e) {
    if(onTabletMove)
      onTabletMove(e);
  });
  QObject::connect(m_window.get(), &Window::key, [this](int k, const QString& t) {
    if(onKey)
      onKey(k, t);
  });
  QObject::connect(m_window.get(), &Window::keyRelease, [this](int k, const QString& t) {
    if(onKeyRelease)
      onKeyRelease(k, t);
  });
  QObject::connect(m_window.get(), &Window::fps, [this](float f) {
    if(onFps)
      onFps(f);
  });
  }

  m_window->pointerState = m_pointerState;
  m_window->onPointersChanged = [this] {
    if(onPointersChanged)
      onPointersChanged();
  };
  m_window->onAboutToRender = [this] { onRendererChange(); };
  m_window->onUpdate = this->m_vsyncCallback;
  m_window->onWindowReady = [this, graphicsApi=conf.graphicsApi, onReady = std::move(conf.onReady)] {
    // A window that comes back after a close builds a whole new device here.
    // Everything the output carries across a RenderList rebuild -- the
    // GpuResourceRegistry above all -- is bound to the OLD one, and
    // RenderList::init() refuses to reuse a registry bound elsewhere (it
    // throws, in a release build, so the list is silently never built and the
    // window stays black). Let both go while that device is still alive, which
    // is what makes destroying their QRhi resources legal.
    releaseOwnedRenderList();
    releaseRegistry();

    // Then the old device itself: the state, swap chain, depth-stencil and
    // render pass descriptor below are overwritten. No-op on first expose.
    releaseDevice();

    m_window->state = createRenderState(*m_window, graphicsApi);
    m_window->state->window = m_window;
    m_window->state->renderSize = QSize(1280, 720);
    m_window->state->renderFormat = (m_swapchainFormat != Gfx::SwapchainFormat::SDR)
        ? QRhiTexture::RGBA32F : QRhiTexture::RGBA8;
    if(m_window->state->rhi)
    {
      // TODO depth stencil, render buffer, etc ?
      m_swapChain = m_window->state->rhi->newSwapChain();
      m_swapChain->setName("ScreenNode::m_swapChain");
#if QT_VERSION > QT_VERSION_CHECK(6,4,0)
      m_swapChain->setFormat((QRhiSwapChain::Format)m_swapchainFormat);
#endif
      m_window->m_swapChain = m_swapChain;
      m_depthStencil = m_window->state->rhi->newRenderBuffer(
          QRhiRenderBuffer::DepthStencil,
          QSize(), // no need to set the size here, due to UsedWithSwapChainOnly
          m_window->state->samples,
          QRhiRenderBuffer::UsedWithSwapChainOnly
              | depthStencilRenderBufferFlags(*m_window->state->rhi));
      m_depthStencil->setName("ScreenNode::m_depthStencil");
      m_swapChain->setWindow(m_window.get());
      m_swapChain->setDepthStencil(m_depthStencil);
      m_swapChain->setSampleCount(m_window->state->samples);

      // UsedAsTransferSource is what makes a backbuffer readback legal at all
      // (QRhiReadbackDescription with a null texture); without it grabTo can
      // only fall back to grabbing the screen, which captures whatever is in
      // front of the window rather than what we rendered.
      QRhiSwapChain::Flags flags
          = QRhiSwapChain::MinimalBufferCount | QRhiSwapChain::UsedAsTransferSource;
      if(!score::AppContext().settings<Gfx::Settings::Model>().getVSync())
        flags |= QRhiSwapChain::NoVSync;
      if(m_swapchainFlag == Gfx::SwapchainFlag::sRGB)
        flags |= QRhiSwapChain::sRGB;
      m_swapChain->setFlags(flags);

      m_window->state->renderPassDescriptor
          = m_swapChain->newCompatibleRenderPassDescriptor();
      if(!m_window->state->renderPassDescriptor)
      {
        // QVkSwapChain returns null when the surface cannot present (e.g.
        // RADV on Xvfb, without DRI3), and createOrResize() dereferences it.
        // Keep the objects for destroyOutput() but do not hand the swap chain
        // to the Window; onReady() is deliberately not called.
        qCritical() << "ScreenNode: the window cannot present on this display "
                       "(no swap chain): nothing will be rendered to it";
        m_window->m_hasSwapChain = false;
        m_window->m_swapChain = nullptr;
        return;
      }
      m_swapChain->setRenderPassDescriptor(m_window->state->renderPassDescriptor);

      onReady();
    }
  };
  // Closing the window, and any platform that destroys the surface when it is
  // hidden, releases the swap chain from inside Window::event() -- a teardown of
  // this output's QRhi resources that does not go through
  // Graph::destroyOutputRenderList. The Graph would otherwise keep a RenderList
  // built against what was just freed, and the re-expose that follows rebuilds
  // on top of it. MultiWindowNode already answers onClose for the same reason.
  m_window->onClose = [this] {
    releaseOwnedRenderList();
    // The registry deliberately outlives a RenderList rebuild, but not the QRhi
    // it is bound to: a window that comes back after this gets a new device, and
    // RenderList::init() asserts boundRhi() == &rhi on the reuse path. Closing
    // the window never goes through destroyOutput(), so release it here too.
    releaseRegistry();
  };

  m_window->onResize = [this, onResize = std::move(conf.onResize)] {
    if(m_window && m_window->state)
    {
      auto& st = *m_window->state;
      if(!this->m_renderSz)
      {
        st.renderSize = st.outputSize;
      }
      else
      {
        st.renderSize = *this->m_renderSz;
      }
    }

    if(onResize)
    {
      onResize();
    }
  };

  if(!m_embedded)
  {
    /*
    if(window->isExposed())
    {
      window->exposeEvent(nullptr);
    }
    */

    if(!m_title.isEmpty())
      m_window->setTitle(m_title);

    if(m_screen)
    {
      m_window->setScreen(m_screen);
    }

    if(m_fullScreen)
    {
      // Put the window exactly on its screen before asking for full screen.
      // Windows honours the window's existing geometry when it goes full
      // screen, so a window that was anywhere else stays offset by that much
      // and paints outside the display. The screen's own geometry is the
      // answer: its top-left pixel in the virtual desktop, and its size.
      const QSize size = m_sz ? *m_sz : QSize{1280, 720};
      if(auto* scr = m_screen ? m_screen : QGuiApplication::primaryScreen())
        m_normalGeometry = QRect{
            m_pos && titleBarIsOnAScreen(*m_pos, size) ? *m_pos : centredOn(*scr, size),
            size};
      if(auto* scr = m_screen ? m_screen : m_window->screen())
        m_window->setGeometry(scr->geometry());
      if(m_visible)
        m_window->showFullScreen();
      else
        m_window->setWindowStates(Qt::WindowFullScreen);
    }
    else
    {
      if(m_pos)
      {
        const QSize size = m_sz ? *m_sz : QSize{1280, 720};
        auto* scr = m_screen ? m_screen : QGuiApplication::primaryScreen();
        if(!titleBarIsOnAScreen(*m_pos, size) && scr)
        {
          const QPoint centred = centredOn(*scr, size);
          qWarning().nospace() << "score.gfx: " << m_title << ": its saved position "
                               << m_pos->x() << "," << m_pos->y()
                               << " leaves its title bar off every screen; opening "
                                  "it at "
                               << centred.x() << "," << centred.y() << " instead.";
          m_pos = centred;
        }
        m_window->setPosition(*m_pos);
      }

      if(!m_sz)
      {
        m_window->resize(1280, 720);
      }
      else
      {
        m_window->setGeometry({m_window->position(), *m_sz});
      }
      if(m_visible)
      {
#if defined(__EMSCRIPTEN__)
  // Qt for wasm reports ShowIsFullScreen unconditionally, so QWindow::show()
  // resolves to showFullScreen(): the requested size is dropped and the
  // full-screen state suppresses the frame. showNormal() sets the state itself.
  m_window->showNormal();
#else
      m_window->show();
#endif
      }
    }
  }
}

void ScreenNode::destroyOutput()
{
  if(!m_window)
    return;

  // Destroying the window hides it (QWindowPrivate::destroy): that is not the
  // user hiding it, and the output rebuilt next must open as shown as it was.
  QObject::disconnect(m_visibleConnection);

  releaseDevice();

  if(m_ownsWindow)
  {
    m_window.reset();
  }
}

void ScreenNode::releaseDevice()
{
  // Drain the GPU before tearing anything down: queued frames can still reference
  // the swapchain, RPD or depth-stencil, and when setSwapchainFormat calls
  // destroyOutput synchronously the host window's last beginFrame may still hold
  // an unfinished cbWrapper that ScenePreprocessor's per-frame copyBuffer
  // references. The next runInitialPasses would then record into a command buffer
  // that was already ended. MultiWindowNode::destroyOutput does the same.
  if(m_window->state && m_window->state->rhi)
  {
    // Pre-condition: destroyOutput must not run inside a frame, between
    // beginFrame and endFrame. An exception there (or a bailed-out render) can
    // leave the frame recording; close it without presenting so teardown can
    // proceed instead of asserting.
    if(m_window->state->rhi->isRecordingFrame() && m_swapChain)
      m_window->state->rhi->endFrame(m_swapChain, QRhi::SkipPresent);
    SCORE_ASSERT(!m_window->state->rhi->isRecordingFrame());
    m_window->state->rhi->finish();
  }

  // Persist-across-rebuild contract: the registry survives RL teardown
  // so we must explicitly release its QRhi resources here, BEFORE
  // RenderState::destroy() (called below via m_window->state->destroy())
  // frees the device. destroyOwned() `delete`s the buffer / texture /
  // sampler wrappers directly while the QRhi is still alive.
  releaseRegistry();

  delete m_depthStencil;
  m_depthStencil = nullptr;

  if(m_window)
  {
    if(auto s = m_window->state)
    {
      delete s->renderPassDescriptor;
      s->renderPassDescriptor = nullptr;
    }
  }

  //delete s.renderBuffer;
  //s.renderBuffer = nullptr;

  // Order matters: clear the alias + flag on the Window BEFORE deleting
  // the QRhiSwapChain. A queued event reaching
  // Window::exposeEvent between the delete and the nulling would
  // otherwise observe (m_hasSwapChain == true && m_swapChain dangling).
  if(m_window)
  {
    m_window->m_hasSwapChain = false;
    m_window->m_swapChain = nullptr;
  }

  delete m_swapChain;
  m_swapChain = nullptr;

  if(m_window)
  {
    if(auto s = m_window->state)
    {
      s->destroy();
    }
  }
}

void ScreenNode::updateGraphicsAPI(GraphicsApi api)
{
  if(!m_window)
    return;

  if(m_window->api() != api)
  {
    destroyOutput();
  }
  else if(this->m_window)
  {
    if(auto& s = this->m_window->state)
    {
      // FIXME refactor with createRenderState
      // FIXME implement for other output nodes
      int samples_request = Gfx::Settings::samplesForCurrentApplication(api);

      if(!s->rhi)
        return;
      const auto supported = s->rhi->supportedSampleCounts();
      if(supported.isEmpty())
      {
        samples_request = 1;
      }
      else
      {
        int chosen = supported.first();
        for(int v : supported)
        {
          if(v == samples_request)
          {
            chosen = v;
            break;
          }
          if(v < samples_request)
            chosen = v;
        }
        if(chosen != samples_request)
        {
          qWarning() << "updateGraphicsAPI: requested samples=" << samples_request
                     << "not in supported list" << supported << "— clamping to"
                     << chosen;
          samples_request = chosen;
        }
      }
      if(!s->caps.multisampleTexture)
        samples_request = 1;

      if(this->m_window->state->samples != samples_request)
      {
        destroyOutput();
        return;
      }
      updateVSync();
    }
  }
}

void ScreenNode::updateVSync()
{
  if(!m_swapChain)
    return;

  const bool vsync = score::AppContext().settings<Gfx::Settings::Model>().getVSync();
  if(m_swapChain->flags().testFlag(QRhiSwapChain::NoVSync) == !vsync)
    return;

  switch(m_window->state->rhi->backend())
  {
    case QRhi::OpenGLES2:
      // Window sets the interval at each frame.
      return;

    case QRhi::D3D11:
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    case QRhi::D3D12:
#endif
      // DXGI refuses to change the tearing flag in a resize, and before Qt 6.9 a
      // destroyed swap chain cannot be created again safely: rebuild the output.
      destroyOutput();
      return;

    default:
      break;
  }

  m_swapChain->setFlags(m_swapChain->flags().setFlag(QRhiSwapChain::NoVSync, !vsync));
#if defined(__APPLE__)
  if(m_window->state->rhi->backend() == QRhi::Metal)
  {
    // Qt turns the synchronization of the layer off, but never on again.
    setMetalDisplaySync(*m_window, vsync);
    m_window->m_swapInterval = vsync ? 1 : 0;
    return;
  }
#endif

  // The next frame resizes the swap chain, which applies the flag, and tries again
  // if that fails.
  m_window->m_newlyExposed = true;
}

void ScreenNode::setVSyncCallback(std::function<void ()> f)
{
  // TODO thread safety if vulkan uses a thread ?
  // If we have more than one output, then instead we sync them with
  // a simple timer, as they may have drastically different vsync rates.
  const bool wasArmed = bool(m_vsyncCallback);
  m_vsyncCallback = std::move(f);
  if(m_window)
  {
    m_window->onUpdate = m_vsyncCallback;

    // The window's vsync render loop is a self-perpetuating requestUpdate() chain:
    // Window::render() re-arms it at its tail only while onUpdate is set. Switching
    // from manual to vsync mode only sets the callback, so nothing kicks a first
    // frame and the chain stays dead until a platform expose. Kick one on the
    // null -> non-null transition. Queued and window-scoped, so it is a no-op if
    // the window dies first and never runs re-entrantly inside the rebuild.
    if(m_vsyncCallback)
    {
      auto* w = m_window.get();
      QMetaObject::invokeMethod(w, [w] { w->requestUpdate(); }, Qt::QueuedConnection);
    }
  }
}

std::shared_ptr<score::gfx::RenderState> ScreenNode::renderState() const
{
  if(m_window && m_window->m_swapChain)
    return m_window->state;
  return nullptr;
}

score::gfx::OutputNodeRenderer* ScreenNode::createRenderer(RenderList& r) const noexcept
{
  score::gfx::TextureRenderTarget rt;
  rt.renderTarget = m_swapChain->currentFrameRenderTarget();
  rt.renderPass = r.state.renderPassDescriptor;
  // No depth attachment here on purpose: ScaledRenderer is a fullscreen-quad blit
  // that samples the upstream colour texture and runs no depth test. All
  // precision-critical 3D rendering happens upstream into an intermediate D32F
  // offscreen target from createRenderTarget(). The swapchain's D24S8 buffer is
  // attached only for the final blit pass.
  // FIXME why doesn't it work?
  // return new BasicRenderer{rt, r.state, *this};
  return new Gfx::ScaledRenderer{rt, r.state, *this, m_swapChain};
}

OutputNode::Configuration ScreenNode::configuration() const noexcept
{
  return m_conf;
}


}
