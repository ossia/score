#pragma once
#include <Scenario/Document/Interval/SceneReadout.hpp>
#include <Scenario/Document/Interval/SceneRow.hpp>

#include <QGraphicsItem>
#include <QTimer>

#include <score_plugin_scenario_export.h>

#include <functional>

class QIcon;
class QColor;
class QMenu;
class QPoint;
namespace Scenario
{
class IntervalModel;

//! The square shown next to the name of a scene
QIcon sceneIcon(const QColor& color);

//! Adds the scenes of an interval to a menu: triggering one launches it.
SCORE_PLUGIN_SCENARIO_TEST_EXPORT
void addScenesToMenu(
    QMenu& menu, const IntervalModel& interval, bool startsInterval = false);

//! In the header of an interval, what its scenes do. Hidden when there is nothing to
//! tell. A click opens the list of the scenes, to launch one.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneButton final : public QGraphicsItem
{
public:
  static const constexpr int Type = QGraphicsItem::UserType + 20001;
  int type() const override { return Type; }

  SceneButton(const IntervalModel& interval, QGraphicsItem* parent);

  void refresh();
  //! It takes no more than that.
  void setRoom(double room);
  //! 0 when hidden
  double width() const noexcept;
  //! Not after setRoom
  std::function<void()> widthChanged;
  const SceneReadout& readout() const noexcept { return m_readout; }

  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  //! Returns whether the width is another one
  bool layOut();
  void hover(SceneReadout::Part part);
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  const IntervalModel& m_interval;
  SceneReadout m_readout;
  QTimer m_blinking;
  double m_room{300.};
  SceneReadout::Part m_hovered{};
};
}
