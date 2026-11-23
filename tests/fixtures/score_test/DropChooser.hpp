#pragma once

// The menu a drop opens when several processes can be made of a file
// (Process::dropChooserMenu), answered from a test with real input events
// while it runs its own event loop.

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QWindow>

#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

namespace score::test
{
//! Answers every drop chooser menu that opens: records it, then does `answer`
//! to it with real input events.
struct MenuDriver
{
  QTimer timer;
  QPointer<QMenu> last;
  int shown{};
  QStringList items;
  QString title;
  std::vector<bool> icons;
  std::function<void(QMenu&)> answer;
  std::function<void(QMenu&)> before;

  MenuDriver()
  {
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this] {
      auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if(!m || m == last || !m->isVisible())
        return;
      last = m;
      shown++;
      items.clear();
      icons.clear();
      for(auto* a : m->actions())
      {
        if(a->isSeparator())
          continue;
        if(!a->isEnabled())
        {
          title = a->text();
          continue;
        }
        items.push_back(a->text());
        icons.push_back(!a->icon().isNull());
      }
      if(before)
        before(*m);
      if(answer)
        answer(*m);
    });
    timer.start();
  }
};

// These run inside the drop, which is noexcept: CHECK, never REQUIRE.

//! Clicks the item named `name`, through the window system
inline void click(QMenu& m, const QString& name)
{
  QAction* target{};
  for(auto* a : m.actions())
    if(a->text() == name)
      target = a;
  QWindow* w = m.windowHandle();
  CHECK(target);
  CHECK(w);
  if(!target || !w)
  {
    m.close();
    return;
  }
  const QPointF local = m.actionGeometry(target).center();
  const QPointF global = m.mapToGlobal(local);
  QWindowSystemInterface::handleMouseEvent(
      w, local, global, Qt::NoButton, Qt::NoButton, QEvent::MouseMove);
  QWindowSystemInterface::handleMouseEvent(
      w, local, global, Qt::LeftButton, Qt::LeftButton, QEvent::MouseButtonPress);
  QWindowSystemInterface::handleMouseEvent(
      w, local, global, Qt::NoButton, Qt::LeftButton, QEvent::MouseButtonRelease);
}

inline void press_escape(QMenu& m)
{
  QWindow* w = m.windowHandle();
  CHECK(w);
  if(!w)
  {
    m.close();
    return;
  }
  QWindowSystemInterface::handleKeyEvent(w, QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QWindowSystemInterface::handleKeyEvent(
      w, QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
}

//! As a key of the window system: the application tracks its modifiers
struct HeldCtrl
{
  HeldCtrl()
  {
    send(QEvent::KeyPress, Qt::ControlModifier);
    REQUIRE(QGuiApplication::keyboardModifiers() == Qt::ControlModifier);
  }
  ~HeldCtrl() { send(QEvent::KeyRelease, Qt::NoModifier); }
  HeldCtrl(const HeldCtrl&) = delete;
  HeldCtrl& operator=(const HeldCtrl&) = delete;

private:
  static void send(QEvent::Type type, Qt::KeyboardModifiers modifiers)
  {
    QWindowSystemInterface::handleKeyEvent(
        QGuiApplication::focusWindow(), type, Qt::Key_Control, modifiers);
    QWindowSystemInterface::flushWindowSystemEvents();
  }
};
}
