#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ZoomHelper.hpp>

#include <QPointF>
#include <QRectF>

#include <vector>

#include <nano_observer.hpp>
#include <score_plugin_scenario_export.h>

#include <verdigris>

class QGraphicsRectItem;
namespace score
{
class EmptyRectItem;
class SimpleTextItem;
}
namespace Dataflow
{
class HostedNodes;
class PortItem;

/**
 * @brief The layer of a process hosting others (Process::ProcessHost): its
 * children as nodes.
 *
 * Nodal's layer, and the full view of a Javascript process. In a full view,
 * dragging the background pans; Ctrl-dragging selects an area; processes
 * dropped there become children. Shown alone, nothing else draws the host's
 * own ports and buttons: its inlets are then on the left edge, its outlets
 * on the right one, its script and UI buttons at the top.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT HostView final : public Process::LayerView
{
  W_OBJECT(HostView)
public:
  explicit HostView(QGraphicsItem* parent);
  ~HostView() override;

  //! What holds the nodes; moved by panning.
  QGraphicsItem* content() const noexcept { return m_content; }
  //! In a slot the nodes stay where they are saved; a full view pans them.
  void setPannable(bool b) noexcept { m_pannable = b; }
  bool pannable() const noexcept { return m_pannable; }
  //! Nothing of the nodes is drawn out of it, nor clicked
  void setContentRect(QRectF r);
  QRectF contentRect() const;

  void areaSelectRequested(QRectF area, bool cumulation)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, areaSelectRequested, area, cumulation)
  //! A double click on the background, in the coordinates of the nodes.
  void doubleClicked(QPointF pos)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, doubleClicked, pos)

private:
  void paint_impl(QPainter*) const override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void updateSelectionRectStyle();

  score::EmptyRectItem* m_clip{};
  QGraphicsItem* m_content{};
  QGraphicsRectItem* m_selectionRect{};
  QPointF m_rubberBandOrigin{};
  QRectF m_rubberBandRect{};
  bool m_rubberBanding{false};
  bool m_panning{false};
  bool m_pannable{false};
  QPointF m_panOrigin{};
};

class SCORE_PLUGIN_SCENARIO_EXPORT HostPresenter final
    : public Process::LayerPresenter
    , public Nano::Observer
{
public:
  HostPresenter(
      const Process::ProcessModel& host, HostView* view, const Process::Context& ctx,
      QObject* parent);
  ~HostPresenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;

  void putToFront() override;
  void putBehind() override;

  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;
  //! Its nodes pan there, as a nodal view's; not in a slot, where nothing
  //! would keep where they went. The host's ports and buttons, which a slot
  //! has in its header, go on the edges of the view.
  void setAlone() override;

  void on_drop(const QPointF& pos, const QMimeData& mime);
  //! Asks which process to add, and adds it as a child at `pos`
  void openProcessPicker(QPointF pos);
  void on_areaSelect(QRectF rect, bool cumulation);

private:
  void resetOwnPorts();
  void layoutOwnPorts();

  HostedNodes* m_nodes{};
  const Process::ProcessModel& m_host;
  HostView* m_view{};

  struct OwnPort
  {
    PortItem* item{};
    score::SimpleTextItem* label{};
  };
  std::vector<OwnPort> m_inlets, m_outlets;
  bool m_alone{};
  bool m_contentPlaced{};
};
}
