#pragma once
#include <Process/Style/GridStyle.hpp>

#include <QGraphicsItem>

#include <score_plugin_scenario_export.h>

#include <functional>

class QMimeData;
namespace Scenario
{
//! Under the last layer of an interval: one more goes there, with a click or a drop.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT AddLayerZone final : public QGraphicsItem
{
public:
  struct Actions
  {
    std::function<bool(const QMimeData&)> takes;
    std::function<void()> clicked;
    //! At this place in the interval
    std::function<void(QPointF, const QMimeData&)> dropped;
  };
  AddLayerZone(Actions actions, QGraphicsItem* parent);

  void setRect(const QRectF& r);
  Process::Place place() const noexcept { return m_place; }

  QRectF boundingRect() const override { return m_rect; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;

private:
  void setPlace(Process::Place p);

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  Actions m_actions;
  QRectF m_rect;
  Process::Place m_place{Process::Place::Rest};
};
}
