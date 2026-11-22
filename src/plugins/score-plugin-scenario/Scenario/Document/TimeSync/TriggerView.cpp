// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TriggerView.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QBitmap>
#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QPainter>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Scenario::TriggerView)
namespace Scenario
{
static const constexpr int iconSize = 20;

static const QPixmap& triggerPixmap()
{
  static auto p = score::get_pixmap(":/icons/scenario_trigger.png");
  //p.setDevicePixelRatio(qApp->devicePixelRatio());
  return p;
}
static const QImage& triggerImage()
{
  static auto p = triggerPixmap().toImage();
  return p;
}
static const QPixmap& selectedTriggerPixmap()
{
  static auto p = score::get_pixmap(":/icons/scenario_trigger_selected.png");
  //p.setDevicePixelRatio(qApp->devicePixelRatio());
  return p;
}
static const QPixmap& hoveredTriggerPixmap()
{
  static auto p = score::get_pixmap(":/icons/scenario_trigger_hovered.png");
  //p.setDevicePixelRatio(qApp->devicePixelRatio());
  return p;
}
static const QPixmap& triggerSpriteSheet()
{
  static auto p = score::get_pixmap(":/icons/trigger_sprite.png");
  //p.setDevicePixelRatio(qApp->devicePixelRatio());
  return p;
}

TriggerView::TriggerView(QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_currentFrame{0}
    , m_frameDirection{1}
    , m_selected{false}
    , m_hovered{false}
    , m_waiting{false}
    , m_pending{false}
{
  auto& skin = score::Skin::instance();
  this->setToolTip(QObject::tr("Trigger\nUsed to introduce temporal interactions."));
  this->setCursor(skin.CursorPointingHand);
  this->setCacheMode(QGraphicsItem::NoCache);
  this->setAcceptHoverEvents(true);
  this->setAcceptDrops(true);
}

void TriggerView::setSelected(bool b) noexcept
{
  m_selected = b;
  update();
}

QRectF TriggerView::boundingRect() const
{
  return {0, 0, iconSize, iconSize};
}

void TriggerView::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  auto& pixmap = currentPixmap();
  // A frame, in the pixels of the sheet.
  const qreal sz = pixmap.devicePixelRatio() * iconSize;
  if(&pixmap == &triggerSpriteSheet())
  {
    // Waiting pulses; a kept trigger shows the first frame, still.
    painter->drawPixmap(
        QPointF{}, pixmap, QRectF{m_waiting ? qreal(m_currentFrame) : 0., 0, sz, sz});
    nextFrame();
  }
  else
  {
    painter->drawPixmap(QPointF{}, pixmap);
  }
}

bool TriggerView::contains(const QPointF& point) const
{
  return boundingRect().contains(point);
  // const double p = triggerImage().devicePixelRatio();
  // return triggerImage().pixelColor(point.x() * p, point.y() * p).alpha() > 0
  // ;
}

void TriggerView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::MouseButton::LeftButton)
    pressed(event->scenePos());
  event->accept();
}

void TriggerView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  moved(event->scenePos());
  event->accept();
}

void TriggerView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  released(event->scenePos());
  event->accept();
}

void TriggerView::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = true;
  update();
  event->accept();
}

void TriggerView::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = false;
  update();
  event->accept();
}

void TriggerView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(event->scenePos(), *event->mimeData());
}

void TriggerView::nextFrame()
{
  if(!m_waiting)
    return;

  const auto sz = triggerSpriteSheet().devicePixelRatio() * iconSize;
  m_currentFrame += m_frameDirection * sz;
  if(m_currentFrame >= triggerSpriteSheet().width())
  {
    m_currentFrame = triggerSpriteSheet().width() - sz;
    m_frameDirection = -1;
  }
  else if(m_currentFrame < 0)
  {
    m_currentFrame = 0;
    m_frameDirection = 1;
  }
  update();
}

const QPixmap& TriggerView::currentPixmap() const noexcept
{
  if(m_selected)
  {
    return selectedTriggerPixmap();
  }
  else if(m_hovered)
  {
    return hoveredTriggerPixmap();
  }
  else if(m_waiting || m_pending)
  {
    return triggerSpriteSheet();
  }
  else
  {
    return triggerPixmap();
  }
}

void TriggerView::setPending(bool b)
{
  if(b == m_pending)
    return;
  m_pending = b;
  update();
}

void TriggerView::onWaitStart()
{
  m_waiting = true;
  update();
}

void TriggerView::onWaitEnd()
{
  m_waiting = false;
  m_currentFrame = 0;
  update();
}
}
