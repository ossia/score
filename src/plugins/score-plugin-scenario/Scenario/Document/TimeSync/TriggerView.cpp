// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TriggerView.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Pixmap.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QBitmap>
#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>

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

//! The colour of the bar of the icon
static QColor inkOf(const QPixmap& pixmap)
{
  static const auto ink = [](const QPixmap& p) {
    const auto sz = p.devicePixelRatio() * iconSize;
    return p.toImage().pixelColor(sz / 2., sz / 10.);
  };
  static const QColor inks[]{
      ink(triggerPixmap()), ink(selectedTriggerPixmap()), ink(hoveredTriggerPixmap()),
      ink(triggerSpriteSheet())};
  return &pixmap == &selectedTriggerPixmap()  ? inks[1]
         : &pixmap == &hoveredTriggerPixmap() ? inks[2]
         : &pixmap == &triggerSpriteSheet()   ? inks[3]
                                              : inks[0];
}

//! The icons are drawn for a dark ground: darker on a light one
static const QPixmap& onSkin(const QPixmap& pixmap)
{
  const auto& skin = score::Skin::instance();
  if(!skin.isLight())
    return pixmap;

  static ossia::flat_map<const QPixmap*, QPixmap> cache;
  static const auto connection = QObject::connect(
      &skin, &score::Skin::changed, qApp, [] { cache.clear(); });
  Q_UNUSED(connection);
  auto& res = cache[&pixmap];
  if(res.isNull())
  {
    const QColor ground = skin.Background1.color();
    QImage img = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    for(int y = 0; y < img.height(); y++)
    {
      auto line = reinterpret_cast<QRgb*>(img.scanLine(y));
      for(int x = 0; x < img.width(); x++)
        if(const int alpha = qAlpha(line[x]))
        {
          const auto c = score::readable(QColor::fromRgb(line[x]), ground, 3.5);
          line[x] = qRgba(c.red(), c.green(), c.blue(), alpha);
        }
    }
    res = QPixmap::fromImage(std::move(img));
    res.setDevicePixelRatio(pixmap.devicePixelRatio());
  }
  return res;
}

static void drawLock(QPainter& p, const QColor& color)
{
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{color, 1.2});
  p.setBrush(Qt::NoBrush);
  QPainterPath shackle;
  shackle.moveTo(14.6, 15.);
  shackle.lineTo(14.6, 13.2);
  shackle.arcTo(QRectF{14.6, 11.3, 3.8, 3.8}, 180., -180.);
  shackle.lineTo(18.4, 15.);
  p.drawPath(shackle);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawRoundedRect(QRectF{13.2, 14.6, 6.6, 4.9}, 0.8, 0.8);
  p.restore();
}

TriggerView::TriggerView(QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_currentFrame{0}
    , m_frameDirection{1}
    , m_selected{false}
    , m_hovered{false}
    , m_waiting{false}
    , m_pending{false}
    , m_latched{false}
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
        QPointF{}, onSkin(pixmap), QRectF{m_waiting ? qreal(m_currentFrame) : 0., 0, sz, sz});
    nextFrame();
  }
  else
  {
    painter->drawPixmap(QPointF{}, onSkin(pixmap));
  }
  if(m_latched)
    drawLock(*painter, inkOf(pixmap));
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
  if(m_pending)
  {
    return triggerSpriteSheet();
  }
  else if(m_selected)
  {
    return selectedTriggerPixmap();
  }
  else if(m_hovered)
  {
    return hoveredTriggerPixmap();
  }
  else if(m_waiting)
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

void TriggerView::setLatched(bool b)
{
  if(b == m_latched)
    return;
  m_latched = b;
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
