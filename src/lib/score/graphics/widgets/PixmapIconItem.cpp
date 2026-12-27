#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QGraphicsScene>

#include <utility>

namespace score
{
ButtonTile buttonTile(const QGraphicsItem& item, bool hovered) noexcept
{
  if(!hovered)
    return ButtonTile::None;
  const auto scene = item.scene();
  return scene && scene->mouseGrabberItem() == &item ? ButtonTile::Pressed
                                                     : ButtonTile::Hovered;
}

PixmapIconItem::PixmapIconItem(const QPixmap& pixmap, QGraphicsItem* parent)
    : QGraphicsPixmapItem{pixmap, parent}
{
  // TODO https://bugreports.qt.io/browse/QTBUG-77970
  setShapeMode(QGraphicsPixmapItem::BoundingRectShape);
  setCursor(score::Skin::instance().CursorPointingHand);
  setAcceptHoverEvents(true);
}

PixmapIconItem::~PixmapIconItem() = default;

void PixmapIconItem::setHeld(bool held)
{
  if(std::exchange(m_held, held) != held)
    update();
}

void PixmapIconItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  if(m_hovered || m_held)
    score::paintButtonTile(
        *painter, boundingRect(), score::Skin::instance().WidgetPalette,
        m_held ? ButtonTile::Pressed : buttonTile(*this, m_hovered));
  score::drawIcon(*painter, offset(), pixmap());
}

void PixmapIconItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = true;
  update();
}

void PixmapIconItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = false;
  update();
}
}
