#include <Gfx/Graph/Window.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Settings/Model.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/gfx/Vulkan.hpp>

#include <core/application/ApplicationInterface.hpp>

#include <ossia/detail/small_vector.hpp>

#include <QGuiApplication>
#include <QOpenGLContext>
#include <QScreen>
#include <QtCore/qscopeguard.h>
#include <QPointer>
#include <QStringList>

#include <algorithm>
#include <tuple>

#if defined(__EMSCRIPTEN__)
#include <emscripten/em_asm.h>
#include <emscripten/emscripten.h>
#include <emscripten/val.h>

#include <string>
#endif
#include <QPlatformSurfaceEvent>
#include <QTouchEvent>
#include <QTimer>
#include <QtGui/private/qrhigles2_p.h>
#if QT_HAS_VULKAN
#if __has_include(<QtGui/private/qrhivulkan_p.h>)
#include <QtGui/private/qrhivulkan_p.h>
#else
#undef QT_HAS_VULKAN
#endif
#endif
#include <wobjectimpl.h>

W_OBJECT_IMPL(score::gfx::Window)
namespace score::gfx
{
namespace
{
// GUI thread only, like the windows
ossia::small_vector<Window*, 8>& allWindows()
{
  static ossia::small_vector<Window*, 8> windows;
  return windows;
}
}

// Qt only takes the swap interval of a window from the format it was created with.
// The entry points are looked up once per context.
struct SwapIntervalControl
{
  explicit SwapIntervalControl(QOpenGLContext& ctx);

  // The context has to be current on the window.
  bool set([[maybe_unused]] QWindow& window, [[maybe_unused]] int interval) const
  {
#if QT_CONFIG(opengl)
#if defined(_WIN32)
    return wgl && wgl(interval);
#elif QT_CONFIG(xcb)
#if QT_CONFIG(xcb_glx_plugin)
    if(glxExt)
    {
      glxExt(x11Display, window.winId(), interval);
      return true;
    }
    if(glxMesa)
      return glxMesa(interval) == 0;
#endif
#if QT_CONFIG(egl)
    if(egl && eglDisplay)
      return egl(eglDisplay(), interval);
#endif
#endif
#endif
    return false;
  }

  QPointer<QOpenGLContext> context;

#if QT_CONFIG(opengl)
#if defined(_WIN32)
  int(__stdcall* wgl)(int){};
#elif QT_CONFIG(xcb)
#if QT_CONFIG(xcb_glx_plugin)
  Display* x11Display{};
  void (*glxExt)(Display*, unsigned long, int){};
  int (*glxMesa)(unsigned int){};
#endif
#if QT_CONFIG(egl)
  void* (*eglDisplay)(){};
  unsigned int (*egl)(void*, int){};
#endif
#endif
#endif
};

SwapIntervalControl::SwapIntervalControl(QOpenGLContext& ctx)
    : context{&ctx}
{
#if QT_CONFIG(opengl)
  [[maybe_unused]] const auto load = [&]<typename F>(F& f, const char* name) {
    f = reinterpret_cast<F>(ctx.getProcAddress(name));
  };
#if defined(_WIN32)
  load(wgl, "wglSwapIntervalEXT");
#elif QT_CONFIG(xcb)
  // Wayland paces the frames by itself.
  if(QGuiApplication::platformName() != QLatin1String("xcb"))
    return;

#if QT_CONFIG(xcb_glx_plugin)
  if(auto* glx = ctx.nativeInterface<QNativeInterface::QGLXContext>())
  {
    const auto x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    const char* (*queryExtensions)(Display*, int){};
    int (*queryContext)(Display*, GLXContext, int, int*){};
    load(queryExtensions, "glXQueryExtensionsString");
    load(queryContext, "glXQueryContext");
    if(!x11 || !queryExtensions || !queryContext)
      return;
    x11Display = x11->display();

    // Entry points can be found without being supported, and X screens can have
    // different drivers: ask for the extensions of the screen of this context.
    static constexpr int glx_screen = 0x800C;
    int xScreen = 0;
    if(queryContext(x11Display, glx->nativeContext(), glx_screen, &xScreen) != 0)
      return;
    const auto extensions = QByteArray(queryExtensions(x11Display, xScreen)).split(' ');
    if(extensions.contains("GLX_EXT_swap_control"))
      load(glxExt, "glXSwapIntervalEXT");
    else if(extensions.contains("GLX_MESA_swap_control"))
      load(glxMesa, "glXSwapIntervalMESA");
    return;
  }
#endif
#if QT_CONFIG(egl)
  if(ctx.nativeInterface<QNativeInterface::QEGLContext>())
  {
    load(eglDisplay, "eglGetCurrentDisplay");
    load(egl, "eglSwapInterval");
  }
#endif
#endif
#endif
}

bool DisplayWaitPriority::before(const DisplayWaitPriority& other) const noexcept
{
  const auto key = [](const DisplayWaitPriority& p) {
    return std::make_tuple(
        !p.drivenByDisplay, !p.topLevel, -p.refreshRate, !p.primaryScreen,
        p.creationIndex);
  };
  return key(*this) < key(other);
}

Window::Window(GraphicsApi graphicsApi)
    : m_api{graphicsApi}
{
  setCursor(Qt::BlankCursor);

#if defined(__EMSCRIPTEN__)
  // No OS window manager on wasm: without this the output window drops behind
  // the main window when it's activated and can't be brought back.
  setFlag(Qt::WindowStaysOnTopHint, true);
  // See the note in the JS plugin: without this the output opens full-screen at
  // the viewport size, with no frame to close or move it by.
  setFlag(Qt::Dialog, true);

  // QWasmWindowTreeNode::onSubtreeChanged() activates every window inserted in
  // the tree unless it is a tooltip, a popup, or carries this property.
  setProperty("_q_showWithoutActivating", true);
#endif

  QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();

  // Tell the platform plugin what we want.
  switch(m_api)
  {
    default:
    case OpenGL:
#if QT_CONFIG(opengl)
      setSurfaceType(OpenGLSurface);
#if QT_VERSION < QT_VERSION_CHECK(6, 4, 0)
      fmt = QRhiGles2InitParams::adjustedFormat();
#endif
#endif
    break;

#if QT_HAS_VULKAN
    case Vulkan:
      setSurfaceType(VulkanSurface);
      setVulkanInstance(score::gfx::staticVulkanInstance());
      break;
#endif

#if defined(_WIN32)
    case D3D11:
    case D3D12:
      setSurfaceType(Direct3DSurface);
      break;
#endif

#if defined(__APPLE__)
    case Metal:
      setSurfaceType(MetalSurface);
      break;
#endif
  }

  const auto& settings = score::AppContext().settings<Gfx::Settings::Model>();
  fmt.setSwapInterval(settings.getVSync() ? 1 : 0);

  switch(settings.getBuffers())
  {
    default:
    case 1:
      fmt.setSwapBehavior(QSurfaceFormat::SwapBehavior::SingleBuffer);
      break;
    case 2:
      fmt.setSwapBehavior(QSurfaceFormat::SwapBehavior::DoubleBuffer);
      break;
    case 3:
      fmt.setSwapBehavior(QSurfaceFormat::SwapBehavior::TripleBuffer);
      break;
  }

  const int samples = settings.resolveSamples(m_api);
  fmt.setSamples(samples);

  setFormat(fmt);

  if(auto platform = qGuiApp->platformName();
     platform.contains("eglfs") || platform.contains("vkkhr"))
    m_embeddedFullscreen = true;

  // Moving to another monitor with the same pixel size is invisible to the
  // lazy currentPixelSize() != surfacePixelSize() check in render(), leaving
  // the swapchain bound to the previous output.
  connect(this, &QWindow::screenChanged, this, [this](QScreen*) {
    m_newlyExposed = true;
    requestUpdate();
  });

  static int64_t index = 0;
  m_creationIndex = index++;
  allWindows().push_back(this);
}

Window::~Window()
{
  auto& windows = allWindows();
  windows.erase(std::remove(windows.begin(), windows.end(), this), windows.end());
  m_closed = true;
}

void Window::init()
{
  onWindowReady();
}

void Window::resizeSwapChain()
{
  if(m_swapChain)
  {
    const QSize surface = m_swapChain->surfacePixelSize();

    // QGles2SwapChain::createOrResize() returns true unconditionally, even for
    // an empty surface: it is not a usable "the swapchain is ready" signal.
    // Building the render list against an empty swapchain gives every node a
    // 1x1 render target (QRhi clamps empty texture sizes up) and a 0x0
    // viewport in the final blit, i.e. a permanently black window, since
    // nothing rebuilds the render list unless the surface size changes again.
    if(surface.isEmpty())
    {
      m_hasSwapChain = false;
      m_newlyExposed = true;
      scheduleRetry();
      return;
    }

    // QVkSwapChain::createOrResize() only warns when rebuilding its
    // UsedWithSwapChainOnly depth-stencil fails (e.g. VRAM exhausted) and
    // still returns true; presenting then crashes in the driver. Rebuild it
    // here first: Qt skips its own rebuild when the size already matches.
    if(auto ds = m_swapChain->depthStencil(); ds && ds->pixelSize() != surface)
    {
      ds->setPixelSize(surface);
      if(!ds->create())
      {
        // Mismatched size again, so the next attempt retries the create
        ds->setPixelSize({});
        m_hasSwapChain = false;
        m_newlyExposed = true;
        scheduleRetry();
        return;
      }
    }

    m_hasSwapChain = m_swapChain->createOrResize();
    if(m_hasSwapChain && m_api != OpenGL)
      m_swapInterval = m_swapChain->flags().testFlag(QRhiSwapChain::NoVSync) ? 0 : 1;
    if(state)
      state->outputSize = m_swapChain->currentPixelSize();


    if(onResize)
      onResize();
  }
  else
  {
    m_hasSwapChain = false;
  }
}

void Window::releaseSwapChain()
{
  if(m_swapChain && m_hasSwapChain)
  {
    m_hasSwapChain = false;
    m_swapChain->destroy();

    // The render list is built against this swapchain: force a full rebuild
    // when the window comes back rather than reusing it as-is.
    m_newlyExposed = true;
  }
}


void Window::scheduleRetry()
{
  // Retry, but not through requestUpdate(). These paths are the ones taken when
  // the window is not ready or the frame failed, and their condition can be
  // permanent (never exposed, zero-sized surface, a swapchain that will not
  // resize): re-arming a frame callback from inside a frame callback then burns
  // a 60Hz rAF forever and, because each rAF callback's stack is chained to the
  // one that scheduled it, builds an unbounded async stack. Any warning logged
  // from such a loop then carries the whole chain, which is what made DevTools
  // unusable while diagnosing exactly these paths. A timer starts a fresh stack
  // and retries ten times a second, which is plenty for "wait until the canvas
  // has a size".
  if(m_retryScheduled)
    return;

  m_retryScheduled = true;
  QTimer::singleShot(retry_interval_ms, this, [this] {
    m_retryScheduled = false;
    render();
  });
}

void Window::handleDeviceLost()
{
  if(m_deviceLost)
    return;

  m_deviceLost = true;
  m_hasSwapChain = false;
  m_canRender = false;

  // "QRhiGles2: Context is lost." is also emitted, benignly, whenever a QRhi is
  // destroyed -- ScreenNode::destroyOutput() -> RenderState::destroy() ->
  // ~QRhi() -> QRhiGles2::destroy() -> ensureContext(). That path never reaches
  // here (destroyOutput() clears m_swapChain first, so render() returns before
  // beginFrame), and neither does application shutdown, but say nothing on the
  // way out regardless: only a context that dies under a *live* window is a
  // defect worth reporting.
  if(m_closed || QCoreApplication::closingDown())
    return;

  qCritical() << "score::gfx::Window: the graphics context was lost while the output "
                 "was live. This output has stopped rendering.";

  if(onDeviceLost)
  {
    // Deferred, and not through this window: the handler is expected to
    // destroy and rebuild the output, i.e. to delete this.
    QPointer<Window> self{this};
    QMetaObject::invokeMethod(
        qApp,
        [self, cb = onDeviceLost] {
      if(self)
        cb();
    },
        Qt::QueuedConnection);
  }
}

bool Window::checkDeviceLost(int frameOpResult)
{
  if(frameOpResult != QRhi::FrameOpDeviceLost
     && !(state && state->rhi && state->rhi->isDeviceLost()))
    return false;

  handleDeviceLost();
  return true;
}

bool Window::canWaitForDisplay() const
{
  return m_api == OpenGL && m_swapChain && m_hasSwapChain && !m_closed && !m_notExposed
         && !m_deviceLost && isExposed();
}

DisplayWaitPriority Window::displayWaitPriority() const
{
  const auto* scr = screen();
  return {
      .refreshRate = scr ? scr->refreshRate() : 0.,
      .creationIndex = m_creationIndex,
      .drivenByDisplay = bool(onUpdate),
      .topLevel = isTopLevel(),
      .primaryScreen = scr && scr == QGuiApplication::primaryScreen()};
}

bool Window::waitsForDisplay() const
{
  if(!score::AppContext().settings<Gfx::Settings::Model>().getVSync())
    return false;
  if(m_api != OpenGL || onUpdate)
    return true;
  if(!canWaitForDisplay())
    return false;

  const auto mine = displayWaitPriority();
  return std::none_of(allWindows().begin(), allWindows().end(), [&](const Window* w) {
    return w != this && w->canWaitForDisplay() && w->displayWaitPriority().before(mine);
  });
}

int Window::present()
{
#if QT_CONFIG(opengl)
  if(state->rhi->backend() == QRhi::OpenGLES2)
  {
    m_swapInterval = -1;
    // Making the context current sets the interval of the window's format again:
    // do it now rather than in endFrame().
    auto* ctx = state->rhi->makeThreadLocalNativeContextCurrent()
                    ? QOpenGLContext::currentContext()
                    : nullptr;
    if(ctx && ctx->surface() == this)
    {
      if(!m_swapIntervalControl || m_swapIntervalControl->context != ctx)
        m_swapIntervalControl = std::make_unique<SwapIntervalControl>(*ctx);
      const int interval = waitsForDisplay() ? 1 : 0;
      if(m_swapIntervalControl->set(*this, interval))
        m_swapInterval = interval;
    }
  }
#endif
  return state->rhi->endFrame(m_swapChain, {});
}

void Window::render()
{
  static constexpr double fps_smoothing = .8;
  if(m_closed)
    return;

  // A lost context never comes back on its own: without this the window would
  // call beginFrame() on a dead QRhi on every update request and log
  // "QRhiGles2: Context is lost." forever.
  if(m_deviceLost)
    return;

  // A frame is not re-entrant. beginFrame/endFrame bracket per-swapchain state
  // and, on Vulkan, a command buffer whose barriers endFrame records out of the
  // pass resource tracker; entering a second time corrupts both and the device
  // is lost. This is reachable: on Windows a border drag runs a modal resize
  // loop that pumps its own messages, so QWindowsWindow::handleWmPaint delivers
  // the expose through flushWindowSystemEvents synchronously from inside
  // WndProc, and exposeEvent() calls render() directly.
  //
  // Dropping the nested call is safe: every caller is a repaint request and the
  // outer frame is about to present anyway, so nothing is lost but a duplicate.
  if(m_inRender)
    return;
  m_inRender = true;
  const auto _render_guard = qScopeGuard([this] { m_inRender = false; });

  // Hold a copy across the call: onUpdate() runs updateGraph(), and a graph
  // rebuild triggered from within it can re-arm or clear the vsync callback
  // (clock teardown in recomputeTimers) — destroying the std::function we are
  // currently executing. Copying keeps the callable alive for the duration.
  if(auto f = onUpdate)
  {
    f();
  }

  if(!m_swapChain)
  {
    // In vsync mode this function is the only driver of itself: returning
    // without re-arming anything kills the loop for good. The swapchain can
    // come back (surface recreation on monitor hot-plug), so keep polling.
    scheduleRetry();
    return;
  }

  if(!m_hasSwapChain || m_notExposed)
  {
    // wasm delivers a one-shot expose (QWasmWindow::setVisible), so if the
    // surface had no size when exposeEvent latched m_notExposed, nothing ever
    // clears it again and the window stays black. Recover once it has a size.
    if(isExposed() && m_swapChain && !m_swapChain->surfacePixelSize().isEmpty())
    {
      m_notExposed = false;
      m_newlyExposed = true;
      // fall through: the resize block below will (re)create the swapchain
    }
    else
    {
      scheduleRetry();
      return;
    }
  }

  if(m_swapChain->currentPixelSize() != m_swapChain->surfacePixelSize()
     || m_newlyExposed)
  {
    resizeSwapChain();
    if(!m_hasSwapChain)
    {
      scheduleRetry();
      return;
    }
    m_newlyExposed = false;
  }

  // m_canRender is recomputed by the output node from its render list. The
  // timer-driven path refreshes it every tick through ScreenNode::render(); the
  // vsync chain re-enters here directly, so it needs this hook to refresh it.
  if(onAboutToRender)
    onAboutToRender();

  // onRender is only installed by ScreenNode::startRendering; platforms that
  // expose the window before that (vkkhrdisplay) reach here with an empty
  // std::function, and calling it would throw bad_function_call between
  // beginFrame and endFrame — leaving the frame recording forever.
  if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
  {
    static int n = 0;
    if(n++ % 120 == 0)
      fprintf(
          stderr, "GFX-WINDOW render #%d canRender=%d state=%d onRender=%d\n", n,
          int(m_canRender), int(!!state), int(!!onRender));
  }
  if(m_canRender && state && onRender)
  {
    QRhi::FrameOpResult r = state->rhi->beginFrame(m_swapChain, {});
    if(checkDeviceLost(r))
    {
      // A device-lost flag raised by an earlier operation does not undo a
      // successful beginFrame: close the frame or teardown asserts on
      // isRecordingFrame().
      if(r == QRhi::FrameOpSuccess && state->rhi->isRecordingFrame())
        state->rhi->endFrame(m_swapChain, QRhi::SkipPresent);
      return;
    }
    if(r == QRhi::FrameOpSwapChainOutOfDate)
    {
      resizeSwapChain();
      if(!m_hasSwapChain)
      {
        scheduleRetry();
        return;
      }
      r = state->rhi->beginFrame(m_swapChain);
      if(checkDeviceLost(r))
      {
        if(r == QRhi::FrameOpSuccess && state->rhi->isRecordingFrame())
          state->rhi->endFrame(m_swapChain, QRhi::SkipPresent);
        return;
      }
    }
    if(r != QRhi::FrameOpSuccess)
    {
      scheduleRetry();
      return;
    }

    const auto commands = m_swapChain->currentFrameCommandBuffer();
    {
      score::gfx::SwapChainFrameGuard guard{*state->rhi, *m_swapChain};
      onRender(*commands);
      guard.release();
    }

    // A resolution / refresh-rate / monitor change surfaces as an
    // out-of-date swapchain at *present* time; dropping the result means the
    // next beginFrame may silently keep presenting to a stale output.
    const auto er = present();
    if(checkDeviceLost(er))
      return;
    if(er == QRhi::FrameOpSwapChainOutOfDate)
      m_newlyExposed = true;
    {
      // 1. Calculate the time elapsed since the last frame
      if(const auto frame_ns = m_timer.isValid() ? m_timer.nsecsElapsed() : 0;
         frame_ns > 0)
      {
        const double fps = 1e9 / frame_ns;

        // 2. Smooth things a bit
        if(m_fps == 0.0f)
          m_fps = fps;
        else
          m_fps = (fps * fps_smoothing) + (m_fps * (1.0f - fps_smoothing));
      }
      m_timer.restart();
    }
  }
  else
  {
    if(!state || !state->rhi)
    {
      scheduleRetry();
      return;
    }
    QRhi::FrameOpResult r = state->rhi->beginFrame(m_swapChain, {});
    if(checkDeviceLost(r))
      return;
    if(r == QRhi::FrameOpSwapChainOutOfDate)
    {
      resizeSwapChain();
      if(!m_hasSwapChain)
      {
        scheduleRetry();
        return;
      }
      r = state->rhi->beginFrame(m_swapChain);
      if(checkDeviceLost(r))
        return;
    }
    if(r != QRhi::FrameOpSuccess)
    {
      scheduleRetry();
      return;
    }

    auto buf = m_swapChain->currentFrameCommandBuffer();
    auto batch = state->rhi->nextResourceUpdateBatch();
    buf->beginPass(m_swapChain->currentFrameRenderTarget(), Qt::black, {0.0f, 0}, batch);
    buf->endPass();

    const auto er = present();
    if(checkDeviceLost(er))
      return;
    if(er == QRhi::FrameOpSwapChainOutOfDate)
      m_newlyExposed = true;
    m_fps = 0.;
  }

  // Same guard: render() is reachable without an expose having started them.
  if(m_fpsPushTimer.isValid() && m_fpsPushTimer.elapsed() > 50)
  {
    fps(m_fps);
    m_fpsPushTimer.restart();
  }

  if(this->onUpdate) {
    // requestUpdate is only to be used in the vsync case
    requestUpdate();
  }
}

void Window::exposeEvent(QExposeEvent* ev)
{
  if(!onWindowReady)
  {
    return;
  }

  if(isExposed() && !m_running)
  {
    m_running = true;
    init();
    resizeSwapChain();
  }

  // The teardown sites (ScreenNode / MultiWindowNode destroyOutput) clear
  // the flag before nulling the alias, but they run on the render thread
  // while this runs on the GUI thread with no synchronization — the two
  // plain writes are not ordered for us, so the inconsistent pair IS
  // observable mid-teardown. Self-heal instead of dereferencing null.
  if(m_hasSwapChain && !m_swapChain)
  {
    qDebug("exposeEvent: m_hasSwapChain && !m_swapChain");
    m_hasSwapChain = false;
  }
  // Probe the surface through the swapchain object, not the m_hasSwapChain
  // flag: after releaseSwapChain() (surface destroyed on close / monitor
  // hot-plug) the flag is down, and gating on it here makes a re-expose a
  // no-op — no render() kick, and the timer path is gated off by
  // canRender() — leaving the window black forever.
  //
  // ...but do NOT probe it while the window is unexposed. surfacePixelSize()
  // reads the native surface: on Metal it is `layer.bounds` on the window's
  // CAMetalLayer, and after the window's native surface has gone that layer is
  // released. Querying it then messages freed memory.
  // window_output_torture crashes here in two different shapes depending on
  // what reused the allocation -- EXC_BAD_ACCESS on a garbage pointer, and
  //   NSInvalidArgumentException: -[_NSAutoresizingMaskXAxisAnchor bounds]
  // when the layer's memory has been recycled into an unrelated class. Both
  // through Window::exposeEvent -> QMetalSwapChain::surfacePixelSize.
  // Calling destroy() first does not help: it nulls d->layer, and
  // surfacePixelSize() then re-derives the layer from the QWindow through
  // qrhi_objectFromProxyData, which is just as dead.
  //
  // Gating the PROBE on isExposed() changes no behaviour, because every use of
  // surfaceSize below is already either inside an isExposed() branch or in one
  // whose `!isExposed()` term short-circuits first. It is specifically NOT a
  // gate on m_hasSwapChain, which is what the comment above forbids.
  const QSize surfaceSize
      = (isExposed() && m_swapChain) ? m_swapChain->surfacePixelSize() : QSize();

  if((!isExposed() || (m_hasSwapChain && surfaceSize.isEmpty())) && m_running)
    m_notExposed = true;

  if(isExposed() && m_running && m_notExposed && !surfaceSize.isEmpty())
  {
    m_notExposed = false;
    m_newlyExposed = true;
  }

  if(isExposed())
    m_closed = false;
  if(isExposed() && isTopLevel())
    m_idleInhibitor.acquire();
  else
    m_idleInhibitor.release();

  if(isExposed() && !surfaceSize.isEmpty())
  {
    // start(), not restart(): this is the FIRST use of both timers, and a
    // default-constructed QElapsedTimer holds INT64_MIN. restart() computes
    // now - INT64_MIN to return the elapsed time nobody reads here, which is
    // signed overflow -- fatal under -fno-sanitize-recover=all.
    m_timer.start();
    m_fpsPushTimer.start();
    render();
  }
}

void Window::mouseDoubleClickEvent(QMouseEvent* ev)
{
  setWindowStates(windowStates() ^ Qt::WindowFullScreen);
}

bool Window::event(QEvent* e)
{
  switch(e->type())
  {
    case QEvent::DeferredDelete:
      // This Window is owned by a std::shared_ptr (ScreenNode::m_window /
      // Window::state), never by the QObject tree. Honouring a DeferredDelete
      // here runs `delete this` on the interior pointer of a make_shared block
      // (invalid free) and, by destroying Window::state, drops the shared
      // RenderState to RenderList-only ownership so the next
      // Graph::createAllRenderLists frees it out from under the in-flight
      // rebuild (the mid-play use-after-free). A stray deleteLater() on a
      // shared_ptr-managed window is always a bug — swallow it; the shared_ptr
      // deleter will destroy the window at the right time.
      return true;

    case QEvent::UpdateRequest:
      render();
      break;

    case QEvent::TabletMove: {
      auto ev = static_cast<QTabletEvent*>(e);
      this->tabletMove(ev);
      this->interactiveEvent(e);
      break;
    }
    case QEvent::TabletPress:
    case QEvent::TabletRelease:
      this->interactiveEvent(e);
      break;

    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
      // vertexshaderart: a button down is pressure 1 on slot 0, up is 0
      // (main.js recordMouseDown / recordMouseUp).
      if(pointerState && e->type() != QEvent::MouseButtonDblClick)
      {
        auto ev = static_cast<QMouseEvent*>(e);
        const auto p = PointerState::toClip(ev->scenePosition(), size());
        pointerState->move(0, p.x(), p.y());
        pointerState->press(0, e->type() == QEvent::MouseButtonPress ? 1.f : 0.f);
        if(onPointersChanged)
          onPointersChanged();
      }
      e->setAccepted(false);
      this->interactiveEvent(e);
      if(e->isAccepted())
        return true;
      break;

    case QEvent::MouseMove: {
      auto ev = static_cast<QMouseEvent*>(e);
      if(pointerState)
      {
        const auto p = PointerState::toClip(ev->scenePosition(), size());
        pointerState->move(0, p.x(), p.y());
        if(onPointersChanged)
          onPointersChanged();
      }
      this->mouseMove(ev->globalPosition(), ev->scenePosition());
      e->setAccepted(false);
      this->interactiveEvent(e);
      break;
    }
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
      // vertexshaderart: one slot per finger, in the order they came down,
      // pressure the touch force or 1, 0 once lifted (main.js getTouchIndex,
      // recordTouchStart / recordTouchCancel). Not accepted, so Qt still
      // synthesizes the mouse events for the rest.
      if(pointerState)
      {
        auto ev = static_cast<QTouchEvent*>(e);
        for(const auto& pt : ev->points())
        {
          const int id = pt.id();
          if(pt.state() == QEventPoint::Released || e->type() == QEvent::TouchCancel)
          {
            pointerState->releaseTouch(id);
            continue;
          }
          const int slot = pointerState->slotForTouch(id);
          const auto p = PointerState::toClip(pt.scenePosition(), size());
          pointerState->move(slot, p.x(), p.y());
          const float force = pt.pressure();
          pointerState->press(slot, force > 0.f ? force : 1.f);
        }
        if(onPointersChanged)
          onPointersChanged();
      }
      break;

    case QEvent::KeyPress: {
      auto ev = static_cast<QKeyEvent*>(e);
      e->setAccepted(false);
      this->interactiveEvent(e);
      if(!ev->isAutoRepeat())
      {
        this->key(ev->key(), ev->text());
        if(!e->isAccepted() && ev->key() == Qt::Key_Escape && m_embeddedFullscreen)
          QMetaObject::invokeMethod(
              qGuiApp, [] { score::GUIApplicationInterface::instance().forceExit(); });
      }

      break;
    }
    case QEvent::KeyRelease: {
      auto ev = static_cast<QKeyEvent*>(e);
      e->setAccepted(false);
      this->interactiveEvent(e);
      if(!ev->isAutoRepeat())
        this->keyRelease(ev->key(), ev->text());
      break;
    }
    case QEvent::FocusIn:
    case QEvent::FocusOut:
    case QEvent::UngrabMouse:
      this->interactiveEvent(e);
      break;
    case QEvent::PlatformSurface:
      if(static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType()
         == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) // fallthrough
      case QEvent::Close: {
        releaseSwapChain();
        m_running = false;
        m_hasSwapChain = false;
        m_notExposed = true;
        m_closed = true;
        m_idleInhibitor.release();
        if(onClose)
          onClose();
#if defined(__EMSCRIPTEN__)
        score::reclaimMainWindowFocus();
#endif
      }
      break;

    case QEvent::Hide:
      m_idleInhibitor.release();
#if defined(__EMSCRIPTEN__)
      score::reclaimMainWindowFocus();
#endif
      break;

      default:
        break;
  }

  return QWindow::event(e);
}

}

