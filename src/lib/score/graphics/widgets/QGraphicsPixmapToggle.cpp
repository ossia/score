#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>

#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::QGraphicsPixmapToggle);

namespace score
{
QGraphicsPixmapToggle::QGraphicsPixmapToggle(
    QPixmap pressed, QPixmap released, QGraphicsItem* parent)
    : PixmapIconItem{released, parent}
    , m_pressed{std::move(pressed)}
    , m_released{std::move(released)}
{
  this->setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
}

void QGraphicsPixmapToggle::setPixmaps(QPixmap pressed, QPixmap released)
{
  m_pressed = std::move(pressed);
  m_released = std::move(released);
  showState();
}

void QGraphicsPixmapToggle::setOpens(bool opens)
{
  m_opens = opens;
  showState();
}

void QGraphicsPixmapToggle::showState()
{
  setPixmap(m_toggled ? m_pressed : m_released);
  setHeld(m_opens && m_toggled);
}

void QGraphicsPixmapToggle::toggle()
{
  m_toggled = !m_toggled;
  showState();
}

void QGraphicsPixmapToggle::setState(bool toggled)
{
  if(toggled != m_toggled)
  {
    m_toggled = toggled;
    showState();
  }
}

void QGraphicsPixmapToggle::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  contextMenuRequested(event->screenPos());
  event->accept();
}

void QGraphicsPixmapToggle::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() != Qt::LeftButton)
  {
    event->accept();
    return;
  }
  m_toggled = !m_toggled;
  showState();
  toggled(m_toggled);
  event->accept();
}

void QGraphicsPixmapToggle::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void QGraphicsPixmapToggle::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
}
}
