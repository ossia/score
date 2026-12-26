#pragma once
#include <memory>
#include <vector>

#include <Gfx/Graph/IdleInhibitor.hpp>
#include <Gfx/Graph/PointerState.hpp>
#include <Gfx/Graph/RenderState.hpp>

#include <score/tools/Events.hpp>

#include <QElapsedTimer>
#include <QTabletEvent>
#include <QWindow>

#include <score_plugin_gfx_export.h>

#include <verdigris>
namespace score::gfx
{
struct ScreenNode;
struct SwapIntervalControl;

/**
 * @brief Decides which OpenGL window waits for its display when several are shown.
 *
 * The windows are presented one after the other on the same thread. A driver may
 * make each buffer swap wait for its own refresh (NVIDIA on X11 does): with n
 * waiting windows, the rate is divided by n. So only one of them waits, the first
 * one in this order:
 * 1. a window whose frames are driven by the display itself;
 * 2. top-level windows before windows embedded in the interface;
 * 3. the display with the highest refresh rate: it holds the others up the least;
 * 4. the primary display;
 * 5. the window created first.
 *
 * Only windows that are on screen count, and the choice is made at each frame: when
 * the waiting window is hidden or closed, the next one in the order takes over.
 */
struct SCORE_PLUGIN_GFX_EXPORT DisplayWaitPriority
{
  double refreshRate{};
  int64_t creationIndex{};
  bool drivenByDisplay{};
  bool topLevel{};
  bool primaryScreen{};

  bool before(const DisplayWaitPriority& other) const noexcept;
};

/**
 * @brief A platform window in which the content is going to be rendered
 *
 * Created by ScreenNode.
 */
class SCORE_PLUGIN_GFX_EXPORT Window : public QWindow
{
  friend ScreenNode;
  W_OBJECT(Window)

public:
  explicit Window(GraphicsApi graphicsApi);
  ~Window();

  GraphicsApi api() const noexcept { return m_api; }

  void init();

  void resizeSwapChain();
  void releaseSwapChain();
  void render();

  void scheduleRetry();
  void handleDeviceLost();
  bool checkDeviceLost(int frameOpResult);



  void exposeEvent(QExposeEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent* ev) override;

  bool event(QEvent* e) override;

  std::function<void()> onWindowReady;
  std::function<void()> onUpdate;
  //! Refreshes whatever gates a frame, before m_canRender is read. The vsync
  //! loop re-enters render() on its own, without ever passing through the
  //! node's own render(), so a node that recomputes state per tick needs a hook
  //! here or it only ever runs on the timer-driven path.
  std::function<void()> onAboutToRender;

  //! Filled from the mouse and touch events over the window: slot 0 the
  //! mouse or first finger, in clip space (PointerState). The window device
  //! publishes it as its `touch/points` address.
  std::shared_ptr<PointerState> pointerState;
  //! Called on the GUI thread after each change of pointerState.
  std::function<void()> onPointersChanged;
  std::function<void(QRhiCommandBuffer&)> onRender;
  std::function<void()> onResize;
  // Invoked when the window is closing or its platform surface is being
  // destroyed, giving the owner a chance to release resources that reference
  // this window's surface (swap chains, depth buffers, render pass
  // descriptors). Used by MultiWindowNode where the swap chain is not stored
  // in Window::m_swapChain but in an external owner.
  std::function<void()> onClose;

  // Invoked, deferred and at most once, when the graphics context backing this
  // window has been lost. The window stops rendering entirely until the owner
  // rebuilds it: continuing to call beginFrame() on a dead context only
  // produces one "QRhiGles2: Context is lost." per frame, forever.
  std::function<void()> onDeviceLost;

  bool deviceLost() const noexcept { return m_deviceLost; }

  //! Whether presenting this window waits for its display: VSync is on and, for
  //! OpenGL, this window is the one that waits (see DisplayWaitPriority).
  bool waitsForDisplay() const;
  //! Swap interval given to the driver, with the last frame for OpenGL and with the
  //! swap chain for the other APIs; -1 before that, or where the platform decides.
  int swapInterval() const noexcept { return m_swapInterval; }

  //! Held while the window is a shown top-level window: an output, not a preview.
  bool inhibitsIdle() const noexcept { return m_idleInhibitor.held(); }

  void tabletMove(QTabletEvent* ev) W_SIGNAL(tabletMove, ev);

  void mouseMove(QPointF screen, QPointF win) W_SIGNAL(mouseMove, screen, win);

  void interactiveEvent(QEvent* event)
      E_SIGNAL(SCORE_PLUGIN_GFX_EXPORT, interactiveEvent, event);

  void key(int key, const QString& t) W_SIGNAL(key, key, t);
  void keyRelease(int key, const QString& t) W_SIGNAL(keyRelease, key, t);

  void fps(float v) W_SIGNAL(fps, v);

private:
  int present();
  bool canWaitForDisplay() const;
  DisplayWaitPriority displayWaitPriority() const;

  std::shared_ptr<RenderState> state;
  GraphicsApi m_api{};
  QRhiSwapChain* m_swapChain{};
  QElapsedTimer m_timer;
  QElapsedTimer m_fpsPushTimer;
  double m_fps{0.};
  int64_t m_creationIndex{};
  std::unique_ptr<SwapIntervalControl> m_swapIntervalControl;
  int m_swapInterval{-1};

  bool m_closed = false;
  IdleInhibitor m_idleInhibitor;
  bool m_canRender = false;
  bool m_running = false;
  bool m_notExposed = false;
  bool m_newlyExposed = false;
  bool m_hasSwapChain = false;
  bool m_deviceLost = false;
  bool m_retryScheduled = false;
  // render() is reachable from the vsync/timer path (ScreenNode::render),
  // from QEvent::UpdateRequest, and DIRECTLY from exposeEvent(). On Windows
  // a border drag puts the window in a modal resize loop that pumps its own
  // messages, so QWindowsWindow::handleWmPaint delivers the expose through
  // flushWindowSystemEvents SYNCHRONOUSLY from inside WndProc -- i.e. a
  // second render() on top of one already between beginFrame and endFrame.
  bool m_inRender = false;

  static constexpr int retry_interval_ms = 100;
  bool m_embeddedFullscreen = false;
};
}

Q_DECLARE_METATYPE(score::gfx::Window*)
W_REGISTER_ARGTYPE(score::gfx::Window*)
