#pragma once
#include <score_plugin_scenario_export.h>
#include <QEvent>
#include <Process/Style/Pixmaps.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>

#include <QGraphicsItem>

#include <verdigris>

namespace Scenario
{
class IntervalPresenter;
class SlotHeader final : public QGraphicsItem
{
public:
  SlotHeader(const IntervalPresenter& slotView, int slotIndex, QGraphicsItem* parent);

  const IntervalPresenter& presenter() const { return m_presenter; }
  static const constexpr int Type = ItemType::SlotHeader;
  int type() const final override { return Type; }

  SCORE_PLUGIN_SCENARIO_TEST_EXPORT int slotIndex() const;
  void setSlotIndex(int);
  static constexpr double headerHeight() { return 16.; }
  static constexpr double handleWidth() { return Process::headerIconPitch; }
  static constexpr double menuWidth() { return 16.; }

  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void setWidth(qreal width);
  void setMini(bool b);
  //! Whether dragging the handle moves the slot; not for a process shown
  //! alone, which is not a slot of the interval.
  void setDraggable(bool b) noexcept { m_draggable = b; }
  bool draggable() const noexcept { return m_draggable; }

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) final override;
  //! Shows the slot's process alone in the main view.
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) final override;

  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  const IntervalPresenter& m_presenter;
  qreal m_width{};
  // double m_menupos{};
  int m_slotIndex{};
  QGraphicsItem* m_grip{};
  bool m_draggable{true};
  QByteArray dragMimeData(bool temporal);
};

class SlotFooter : public QGraphicsItem
{
public:
  SlotFooter(const IntervalPresenter& slotView, int slotIndex, QGraphicsItem* parent);

  const IntervalPresenter& presenter() const { return m_presenter; }
  static const constexpr int Type = ItemType::SlotFooter;
  int type() const final override { return Type; }

  int slotIndex() const;
  void setSlotIndex(int);
  static constexpr double footerHeight() { return 13.; }

  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void setWidth(qreal width);

  const IntervalPresenter& m_presenter;
  qreal m_width{};
  int m_slotIndex{};
};

class AmovibleSlotFooter final : public SlotFooter
{
public:
  AmovibleSlotFooter(
      const IntervalPresenter& slotView, int slotIndex, QGraphicsItem* parent);

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) final override;

  bool m_fullView{};
};

class FixedSlotFooter final : public SlotFooter
{
public:
  using SlotFooter::SlotFooter;

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) final override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) final override;
};

class SCORE_PLUGIN_SCENARIO_EXPORT SlotDragOverlay final
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(SlotDragOverlay)
public:
  SlotDragOverlay(const IntervalPresenter& c, Slot::RackView v);

  const IntervalPresenter& interval;
  Slot::RackView view;
  QRectF boundingRect() const override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void dropBefore(int slot) W_SIGNAL(dropBefore, slot);
  void dropIn(int slot) W_SIGNAL(dropIn, slot);

  void onDrag(QPointF pos);

  //! An interval under the overlay, inside a slot (one of a scenario shown in
  //! it): a drag there is for that interval, not for moving the slot
  QGraphicsItem* intervalBelow(QPointF scenePos) const;

private:
  //! Passes `event` to `target` as a drag event of its own
  static void forward(
      QGraphicsItem& target, QGraphicsSceneDragDropEvent& event, QEvent::Type type);
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;

  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

private:
  QRectF m_drawnRect;
  //! The interval the drag is forwarded to
  QGraphicsItem* m_below{};
};
}
