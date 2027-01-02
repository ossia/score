#include "AddLayerZone.hpp"

#include <score/model/Skin.hpp>

#include <QCoreApplication>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>

#include <utility>

namespace Scenario
{
AddLayerZone::AddLayerZone(Actions actions, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_actions{std::move(actions)}
{
  setAcceptedMouseButtons(Qt::LeftButton);
  setAcceptHoverEvents(true);
  setAcceptDrops(true);
  setCursor(score::Skin::instance().CursorPointingHand);
}

void AddLayerZone::setRect(const QRectF& r)
{
  if(r == m_rect)
    return;
  prepareGeometryChange();
  m_rect = r;
}

void AddLayerZone::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget* widget)
{
  // Not in the picture of a snippet
  if(widget && !m_rect.isEmpty())
    Process::GridStyle::instance().emptyArea(
        *p, m_rect, QCoreApplication::translate("Scenario::EmptyPlace", "Process"),
        m_place);
}

void AddLayerZone::setPlace(Process::Place p)
{
  if(std::exchange(m_place, p) != p)
    update();
}

void AddLayerZone::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void AddLayerZone::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(contains(event->pos()))
    m_actions.clicked();
}

void AddLayerZone::hoverEnterEvent(QGraphicsSceneHoverEvent*)
{
  setPlace(Process::Place::Hovered);
}

void AddLayerZone::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  setPlace(Process::Place::Rest);
}

void AddLayerZone::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  const bool takes = m_actions.takes(*event->mimeData());
  event->setAccepted(takes);
  setPlace(takes ? Process::Place::Lands : Process::Place::Rest);
}

void AddLayerZone::dragLeaveEvent(QGraphicsSceneDragDropEvent*)
{
  setPlace(Process::Place::Rest);
}

void AddLayerZone::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
  setPlace(Process::Place::Rest);
  m_actions.dropped(mapToParent(event->pos()), *event->mimeData());
}
}
