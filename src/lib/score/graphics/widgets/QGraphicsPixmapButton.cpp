#include <score/graphics/widgets/QGraphicsPixmapButton.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QTimerEvent>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::QGraphicsPixmapButton)

namespace score
{

QGraphicsPixmapButton::QGraphicsPixmapButton(
    QPixmap pressed, QPixmap released, QGraphicsItem* parent)
    : PixmapIconItem{released, parent}
    , m_pressed{std::move(pressed)}
    , m_released{std::move(released)}
{
  this->setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
}

void QGraphicsPixmapButton::setPixmaps(QPixmap pressed, QPixmap released)
{
  m_pressed = std::move(pressed);
  m_released = std::move(released);
  setPixmap(m_released);
}

void QGraphicsPixmapButton::setBlinking(bool b)
{
  if(b == m_blinking.isActive())
    return;
  if(b)
    m_blinking.start(250, this);
  else
    m_blinking.stop();
  setOpacity(1.);
}

void QGraphicsPixmapButton::timerEvent(QTimerEvent* event)
{
  if(event->timerId() == m_blinking.timerId())
    setOpacity(opacity() < 1. ? 1. : 0.3);
  else
    QObject::timerEvent(event);
}

void QGraphicsPixmapButton::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  setPixmap(m_pressed);
  event->accept();
}

void QGraphicsPixmapButton::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void QGraphicsPixmapButton::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  setPixmap(m_released);
  if(!m_releasedInside || boundingRect().contains(event->pos()))
    clicked();
  event->accept();
}

}
