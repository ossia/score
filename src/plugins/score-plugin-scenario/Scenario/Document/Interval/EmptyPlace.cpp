#include "EmptyPlace.hpp"

#include <QApplication>
#include <QDropEvent>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QPainterPath>
#include <QTimer>

#include <utility>

namespace Scenario
{
EmptyPlace::EmptyPlace(
    QGraphicsView& view, Takes takes, Clicked clicked, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_view{view}
    , m_takes{std::move(takes)}
    , m_clicked{std::move(clicked)}
{
  setAcceptedMouseButtons(Qt::NoButton);
  view.installEventFilter(this);
  view.viewport()->installEventFilter(this);
}

EmptyPlace::~EmptyPlace() = default;

void EmptyPlace::setRect(const QRectF& r)
{
  if(r == m_rect)
    return;
  prepareGeometryChange();
  m_rect = r;
}

QRectF EmptyPlace::boundingRect() const
{
  return m_rect;
}

QPainterPath EmptyPlace::shape() const
{
  return {};
}

void EmptyPlace::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*)
{
  if(!m_rect.isEmpty())
    Process::GridStyle::instance().emptyArea(*p, m_rect, tr("Process"), m_place);
}

bool EmptyPlace::isUnder(QPointF viewPos) const
{
  return m_rect.contains(mapFromScene(m_view.mapToScene(viewPos.toPoint())));
}

bool EmptyPlace::isFree(QPoint viewPos) const
{
  for(const auto* item : m_view.items(viewPos))
  {
    if(item->isAncestorOf(this))
      return true;
    if(item->isEnabled() && (item->acceptedMouseButtons() & Qt::LeftButton)
       && !(item->flags() & ItemStacksBehindParent))
      return false;
  }
  return true;
}

void EmptyPlace::setPlace(Process::Place p)
{
  if(std::exchange(m_place, p) == p)
    return;
  update();
  if(onPlaceChanged)
    onPlaceChanged(p);
}

bool EmptyPlace::eventFilter(QObject* watched, QEvent* event)
{
  if(watched == &m_view)
  {
    // Once the view has put its own filter on a new viewport: this one goes first
    if(event->type() == QEvent::ChildAdded)
      QTimer::singleShot(
          0, this, [this] { m_view.viewport()->installEventFilter(this); });
    return false;
  }

  using enum Process::Place;
  const auto withinClickDistance = [this](const QMouseEvent& e) {
    return m_pressed
           && (e.position().toPoint() - *m_pressed).manhattanLength()
                  < QApplication::startDragDistance();
  };
  switch(event->type())
  {
    case QEvent::MouseButtonPress: {
      const auto& e = static_cast<const QMouseEvent&>(*event);
      const auto pos = e.position().toPoint();
      m_pressed.reset();
      if(e.button() == Qt::LeftButton && e.modifiers() == Qt::NoModifier && isVisible()
         && isUnder(e.position()) && isFree(pos))
        m_pressed = pos;
      break;
    }
    case QEvent::MouseButtonRelease: {
      const auto& e = static_cast<const QMouseEvent&>(*event);
      if(e.button() == Qt::LeftButton && withinClickDistance(e) && isVisible())
        // Once the canvas is done with the click
        QTimer::singleShot(0, this, [this, at = m_view.mapToScene(*m_pressed)] {
          if(isVisible())
            m_clicked(at);
        });
      m_pressed.reset();
      break;
    }
    case QEvent::MouseMove:
      if(!withinClickDistance(static_cast<const QMouseEvent&>(*event)))
        m_pressed.reset();
      setPlace(isUnder(static_cast<QMouseEvent*>(event)->position()) ? Hovered : Rest);
      break;
    case QEvent::DragEnter:
      m_fits = isVisible() && m_takes(*static_cast<QDropEvent*>(event)->mimeData());
      [[fallthrough]];
    case QEvent::DragMove:
      setPlace(
          !m_fits                                                ? Rest
          : isUnder(static_cast<QDropEvent*>(event)->position()) ? Lands
                                                                 : Fits);
      break;
    case QEvent::Leave:
    case QEvent::DragLeave:
    case QEvent::Drop:
      m_fits = false;
      setPlace(Rest);
      break;
    default:
      break;
  }
  return false;
}
}
