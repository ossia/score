#pragma once
#include <QPointer>
#include <QRectF>
#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <cstdint>

class QGraphicsView;
namespace Scenario
{
class NodeCanvas;

/**
 * In a corner of the Nodes view: all of its nodes, small, with the part of
 * the canvas shown framed. Clicking or dragging in it brings that part of
 * the canvas to the middle of the view, and the wheel zooms around that
 * middle. Nothing goes through to the nodes below it.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT NodalOverview final : public QWidget
{
public:
  enum Mode : uint8_t
  {
    //! While some nodes are out of the view
    Automatic = 0,
    Always = 1,
    Hidden = 2
  };
  //! The user's choice, kept between runs and the same in every document:
  //! setting it applies to all the overviews
  static Mode mode();
  static void setMode(Mode);

  NodalOverview(NodeCanvas& canvas, QGraphicsView& view);
  ~NodalOverview() override;

  //! Shown or not, from the mode and whether nodes are out of the view
  void refresh();

  //! The canvas (nodeContainer() coordinates) the overview shows, and
  //! the part of it the view shows
  QRectF worldRect() const;
  QRectF shownRect() const;
  //! Where a point of the canvas is drawn in the overview, and back
  QPointF toOverview(QPointF canvas) const;
  QPointF toCanvas(QPointF overview) const;

private:
  bool someNodeHidden() const;
  void place();
  void centerOn(QPointF overviewPos);

  bool eventFilter(QObject* obj, QEvent* e) override;
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;

  NodeCanvas* canvas() const noexcept { return m_alive ? m_canvas : nullptr; }

  NodeCanvas* m_canvas{};
  QPointer<QObject> m_alive;
  QPointer<QGraphicsView> m_view;
  //! While dragging, what the overview maps stays put: the view moving under
  //! the pointer must not move the map too
  QRectF m_dragWorld;
  bool m_dragging{};
};
}
