#include <score/graphics/widgets/QGraphicsPixmapButton.hpp>
#include <score/model/Skin.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QTimerEvent>

#include <cmath>
#include <wobjectimpl.h>
W_OBJECT_IMPL(score::QGraphicsPixmapButton)

namespace score
{

QGraphicsPixmapButton::QGraphicsPixmapButton(
    QPixmap pressed, QPixmap released, QGraphicsItem* parent)
    : QGraphicsPixmapItem{released, parent}
    , m_pressed{std::move(pressed)}
    , m_released{std::move(released)}
{
  // TODO https://bugreports.qt.io/browse/QTBUG-77970
  setShapeMode(QGraphicsPixmapItem::BoundingRectShape);
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorPointingHand);
  this->setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);

  if(std::fmod(qGuiApp->devicePixelRatio(), 1.0f) != 0.f)
    this->setTransformationMode(Qt::SmoothTransformation);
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
  clicked();
  event->accept();
}

}
