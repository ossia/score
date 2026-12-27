#pragma once
#include <Process/Style/GridStyle.hpp>

#include <QGraphicsItem>
#include <QObject>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>

class QGraphicsView;
class QMimeData;
namespace Scenario
{
//! What an empty canvas shows: a process can be put there, with a drop or a click.
//! It follows the mouse and the drags in the whole view, and takes nothing: for the
//! items and the view under it, it is not there.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT EmptyPlace final
    : public QObject
    , public QGraphicsItem
{
public:
  using Takes = std::function<bool(const QMimeData&)>;
  //! With the place in the scene
  using Clicked = std::function<void(QPointF)>;
  EmptyPlace(
      QGraphicsView& view, Takes takes, Clicked clicked, QGraphicsItem* parent);
  ~EmptyPlace() override;

  //! The part of the canvas that is shown
  void setRect(const QRectF& r);
  Process::Place place() const noexcept { return m_place; }
  std::function<void(Process::Place)> onPlaceChanged;

  QRectF boundingRect() const override;
  QPainterPath shape() const override;
  // Not only an empty shape: under an item which clips its children, Qt looks
  // for them by the clip instead
  bool contains(const QPointF&) const override { return false; }
  bool collidesWithPath(const QPainterPath&, Qt::ItemSelectionMode) const override
  {
    return false;
  }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;

private:
  bool eventFilter(QObject*, QEvent* event) override;
  bool isUnder(QPointF viewPos) const;
  //! Whether nothing on the canvas takes a click there
  bool isFree(QPoint viewPos) const;
  void setPlace(Process::Place p);

  QGraphicsView& m_view;
  Takes m_takes;
  Clicked m_clicked;
  QRectF m_rect;
  std::optional<QPoint> m_pressed;
  Process::Place m_place{};
  bool m_fits{};
};
}
