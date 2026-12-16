#include <score/graphics/InfiniteScroller.hpp>
#include <score/tools/Cursor.hpp>
#include <score/tools/PointerLock.hpp>

#include <QCoreApplication>
#include <QCursor>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <cmath>

namespace score
{
namespace
{
bool relativeSession{};
bool discardNextPointerDelta{};
QGraphicsItem* draggedItem{};
bool cursorHidden{};
bool usedPointerPositions{};
int silentLockedMoves{};
bool relativeMovePending{};

// What the item had before its cursor was blanked. unsetCursor() does not put
// that back, it drops the item's cursor altogether -- and these controls set
// one in their constructor (CursorPointingHand on the knobs and spinboxes), so
// undoing the hide that way costs the widget its cursor for good.
bool hadCursorBeforeHiding{};
QCursor cursorBeforeHiding{};

// A backend can report the lock as held and then deliver nothing -- a refused
// Wayland constraint, a platform that never sends the motion. A lock that is
// really held also keeps the pointer on the press point, so a pointer that has
// wandered off it while no motion arrives is one that is not held at all: give
// up on it rather than leave the control frozen for the rest of the drag.
constexpr int silentLockedMovesBeforeFallback = 3;
constexpr double escapedPointerDistance = 20.;
quint64 relativeGeneration{};
QPointer<QWindow> relativeWindow{};
QMetaObject::Connection relativeWindowGone{};
QPointF virtualPos{};

// Long enough for the release the platform sends through its normal channel.
constexpr int relativeReleaseGraceMs = 50;

// Whether a move shows the pointer away from the press point, which a held
// pointer cannot be. Only a position the platform reported can say so: a move
// synthesized from the relative motion, or the view replaying one, sits
// wherever that motion has taken the virtual pointer, however firmly the real
// one is held.
bool pointerEscaped(QGraphicsSceneMouseEvent* event) noexcept
{
  const QPointF pos = event->screenPos();
  if(std::abs(pos.x() - virtualPos.x()) < 1. && std::abs(pos.y() - virtualPos.y()) < 1.)
    return false;

  const QPointF drift = pos - event->buttonDownScreenPos(Qt::LeftButton);
  return std::abs(drift.x()) + std::abs(drift.y()) > escapedPointerDistance;
}

// Only worth doing once the pointer is actually being held: a hidden cursor
// that then wanders off across the screen is harder to follow than a visible
// one, and where no lock is granted that is exactly what happens.
void hideCursorForHeldPointer()
{
  if(cursorHidden || !draggedItem)
    return;

  cursorHidden = true;
#if !defined(__EMSCRIPTEN__)
  hadCursorBeforeHiding = draggedItem->hasCursor();
  if(hadCursorBeforeHiding)
    cursorBeforeHiding = draggedItem->cursor();
  draggedItem->setCursor(QCursor(Qt::BlankCursor));
#endif
}

//! Counterpart of hideCursorForHeldPointer(): puts back the cursor the item
//! had, rather than leaving it with none.
void restoreCursorAfterHiding(QGraphicsItem& self)
{
#if !defined(__EMSCRIPTEN__)
  if(hadCursorBeforeHiding)
    self.setCursor(cursorBeforeHiding);
  else
    self.unsetCursor();
#endif
  hadCursorBeforeHiding = false;
  cursorBeforeHiding = QCursor{};
}

void endRelativeSession()
{
  QObject::disconnect(relativeWindowGone);
  relativeWindowGone = QMetaObject::Connection{};

  if(relativeSession)
    PointerLock::endRelative();
  relativeSession = false;
  relativeWindow.clear();
  relativeMovePending = false;
  ++relativeGeneration;
}

QWindow* windowOf(QGraphicsItem& item) noexcept
{
  auto* scene = item.scene();
  if(!scene)
    return nullptr;

  for(auto* view : scene->views())
    if(auto* w = view->window()->windowHandle())
      return w;
  return nullptr;
}

// Last resort for a backend that ends the drag without the widget ever seeing
// a release: an item left grabbed is as bad as a pointer left locked. Deferred,
// so that a release the widget does get keeps going through the usual path.
void scheduleRelativeTeardown(int delayMs, bool injectRelease)
{
  const quint64 generation = relativeGeneration;
  QTimer::singleShot(delayMs, qGuiApp, [generation, injectRelease] {
    if(!relativeSession || relativeGeneration != generation)
      return;

    auto* win = relativeWindow.data();
    endRelativeSession();

    if(injectRelease && win)
      QWindowSystemInterface::handleMouseEvent(
          win, win->mapFromGlobal(virtualPos), virtualPos, Qt::NoButton, Qt::LeftButton,
          QEvent::MouseButtonRelease, qGuiApp->keyboardModifiers());
  });
}

void sendRelativeMove(quint64 generation)
{
  relativeMovePending = false;
  if(!relativeSession || relativeGeneration != generation)
    return;

  auto* win = relativeWindow.data();
  if(!win)
    return;

  const QPointF local = win->mapFromGlobal(virtualPos);
  QMouseEvent ev{
      QEvent::MouseMove,
      local,
      local,
      virtualPos,
      Qt::NoButton,
      qGuiApp->mouseButtons(),
      qGuiApp->keyboardModifiers()};
  QCoreApplication::sendEvent(win, &ev);
}

// QGuiApplication drops mouse moves that do not change the cursor position,
// which a locked pointer never does.
void onRelativeMotion(QPointF delta)
{
  auto* win = relativeWindow.data();
  if(!win)
  {
    scheduleRelativeTeardown(0, false);
    return;
  }

  const QRectF geom = win->geometry();
  virtualPos += delta;
  virtualPos.setX(qBound(geom.left(), virtualPos.x(), geom.right()));
  virtualPos.setY(qBound(geom.top(), virtualPos.y(), geom.bottom()));

  if(relativeMovePending)
    return;
  relativeMovePending = true;
  QMetaObject::invokeMethod(
      qGuiApp, [generation = relativeGeneration] { sendRelativeMove(generation); },
      Qt::QueuedConnection);
}

void onRelativeRelease()
{
  scheduleRelativeTeardown(relativeReleaseGraceMs, true);
}

void watchForTeardown(QWindow* window)
{
  static const bool quitHandler = [] {
    QObject::connect(
        qGuiApp, &QCoreApplication::aboutToQuit, qGuiApp, [] { endRelativeSession(); });
    return true;
  }();
  Q_UNUSED(quitHandler);

  if(window)
  {
    relativeWindowGone = QObject::connect(
        window, &QObject::destroyed, qGuiApp, [] { endRelativeSession(); });
  }
}
}

QRectF InfiniteScroller::currentGeometry{};
double InfiniteScroller::origValue{};
double InfiniteScroller::currentSpeed{};
double InfiniteScroller::currentDelta{};

void InfiniteScroller::cancel()
{
  endRelativeSession();
  discardNextPointerDelta = false;
  usedPointerPositions = false;
  silentLockedMoves = 0;
  draggedItem = nullptr;
  cursorHidden = false;
}

void InfiniteScroller::start(QGraphicsItem& self, double orig)
{
  cancel();

  currentDelta = 0.;
  origValue = orig;
  draggedItem = &self;

  auto* screen = qGuiApp->screenAt(QCursor::pos());
  if(!screen)
    screen = qGuiApp->primaryScreen();
  currentGeometry = screen->availableGeometry();

  auto* window = windowOf(self);
  relativeWindow = window;
  virtualPos = QCursor::pos();
  relativeSession
      = PointerLock::beginRelative(window, &onRelativeMotion, &onRelativeRelease);
  if(relativeSession)
    watchForTeardown(window);

  // Backends that hold the pointer from the outset say so straight away; the
  // rest only prove it once motion arrives, and hide the cursor then.
  if(relativeSession && PointerLock::active())
    hideCursorForHeldPointer();
}

void InfiniteScroller::move_free(QGraphicsSceneMouseEvent* event)
{
  const double ratio = qGuiApp->keyboardModifiers() & Qt::CTRL ? 0.2 : 1.;

  // Decided per move rather than latched at start: the lock is granted
  // asynchronously and can be refused or dropped mid-drag, and the pointer
  // positions below still work when it is not held.
  if(relativeSession && PointerLock::active())
  {
    // Sideways motion does not change the value, but it is still motion: the
    // lock is delivering, whatever the vertical part of it.
    const QPointF motion = PointerLock::takeDelta();
    const double delta = ratio * motion.y();
    if(motion.isNull() && pointerEscaped(event)
       && ++silentLockedMoves >= silentLockedMovesBeforeFallback)
    {
      endRelativeSession();
      discardNextPointerDelta = false;
    }
    else
    {
      if(!motion.isNull())
        silentLockedMoves = 0;
      hideCursorForHeldPointer();
      currentSpeed = delta;
      currentDelta += delta;
      discardNextPointerDelta = true;
      return;
    }
  }

  // The pointer did not move while it was locked, but the synthesized moves did:
  // the first delta measured after a relative session is the whole drag, backwards.
  if(discardNextPointerDelta)
  {
    discardNextPointerDelta = false;
    currentSpeed = 0.;
    return;
  }

  usedPointerPositions = true;

  const double delta = (event->screenPos().y() - event->lastScreenPos().y());
  if(std::abs(delta) < 500)
  {
    currentSpeed = ratio * delta;
    currentDelta += ratio * delta;
  }

  const double top = currentGeometry.top();
  const double bottom = currentGeometry.bottom();
  const bool wrapUp = event->screenPos().y() <= top + 100;
  const bool wrapDown = !wrapUp && event->screenPos().y() >= bottom - 100;

  if(wrapUp)
  {
    score::setCursorPos(QPointF(event->screenPos().x(), bottom - 101));
  }
  else if(wrapDown)
  {
    score::setCursorPos(QPointF(event->screenPos().x(), top + 101));
  }
}

bool InfiniteScroller::holdsPointer()
{
  return relativeSession && PointerLock::active();
}

QPointF InfiniteScroller::relativeMotion(QGraphicsSceneMouseEvent* event)
{
  if(holdsPointer())
  {
    const QPointF delta = PointerLock::takeDelta();
    if(!(delta.isNull() && pointerEscaped(event)
         && ++silentLockedMoves >= silentLockedMovesBeforeFallback))
    {
      if(!delta.isNull())
        silentLockedMoves = 0;
      discardNextPointerDelta = true;
      return delta;
    }

    endRelativeSession();
    discardNextPointerDelta = false;
  }

  // The pointer did not move while it was locked, but the synthesized moves
  // did: the first delta measured after a relative session is the whole drag.
  if(discardNextPointerDelta)
  {
    discardNextPointerDelta = false;
    return {};
  }

  // No wrapping at the screen edges here: with nothing holding the pointer the
  // drag is as long as the screen, and warping an axis the caller is not
  // dragging along would throw the cursor across the display for nothing.
  usedPointerPositions = true;
  return event->screenPos() - event->lastScreenPos();
}

double InfiniteScroller::move(QGraphicsSceneMouseEvent* event)
{
  move_free(event);

  const double max = currentGeometry.height();
  double v = origValue - currentDelta / max;
  if(v <= 0.)
  {
    currentDelta = origValue * max;
    v = 0.;
  }
  else if(v >= 1.)
  {
    currentDelta = ((origValue - 1.) * max);
    v = 1.;
  }

  return v;
}

void InfiniteScroller::abort(QGraphicsItem& self)
{
  if(draggedItem != &self)
    return;

  const bool hidden = cursorHidden;
  cancel();

  if(hidden)
    restoreCursorAfterHiding(self);
}

void InfiniteScroller::stop(QGraphicsItem& self, QGraphicsSceneMouseEvent* event)
{
  const bool restoreCursor = usedPointerPositions;
  const bool hidden = cursorHidden;
  cancel();

  if(restoreCursor)
    score::setCursorPos(event->buttonDownScreenPos(Qt::LeftButton));

  if(hidden)
    restoreCursorAfterHiding(self);
}
}
