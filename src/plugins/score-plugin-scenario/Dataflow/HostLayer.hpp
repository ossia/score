#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>

#include <QPointF>
#include <QPointer>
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
class ZoomItem;
}
namespace Process
{
struct Preset;
}
namespace Scenario
{
class EmptyPlace;
}
namespace Dataflow
{
class HostedNodes;
class HostPresenter;
class PortItem;

/**
 * @brief The layer of a process hosting others (Process::ProcessHost): its
 * children as nodes.
 *
 * Nodal's layer, and the full view of a Javascript process. In a full view,
 * dragging the background pans, the wheel zooms and a right click opens the
 * menu of an interval's node view (Scenario::NodeCanvas); Ctrl-dragging
 * selects an area; processes dropped there become children. Shown alone,
 * nothing else draws the host's own ports and buttons: its inlets are then on
 * the left edge, its outlets on the right one, but for those that a child
 * stands for (ProcessHost::innerPort), its script and UI buttons at the top,
 * and the nodes between them.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT HostView final : public Process::LayerView
{
  W_OBJECT(HostView)
public:
  explicit HostView(QGraphicsItem* parent);
  ~HostView() override;

  //! What holds the nodes; moved by panning.
  QGraphicsItem* content() const noexcept { return m_content; }
  HostPresenter* presenter() const noexcept;
  void setPresenter(HostPresenter* p);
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

  void panned(QPointF delta) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, panned, delta)
  void wheelZoomed(QPointF pos, double steps)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, wheelZoomed, pos, steps)
  void canvasMenuRequested(QPointF scenePos, QPoint screenPos)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, canvasMenuRequested, scenePos, screenPos)

private:
  void paint_impl(QPainter*) const override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void wheelEvent(QGraphicsSceneWheelEvent* event) override;

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void updateSelectionRectStyle();

  QPointer<Process::LayerPresenter> m_presenter;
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
    , public Scenario::NodeCanvas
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

  bool canDrop(const QMimeData& mime) const;
  void on_drop(const QPointF& pos, const QMimeData& mime);
  //! Asks which process to add, and adds it as a child at `pos`
  void openProcessPicker(QPointF pos) override;
  //! Where a node goes for a point of the scene
  QPointF nodePosition(QPointF scenePos) const;
  void on_areaSelect(QRectF rect, bool cumulation);

  QObject& canvasObject() noexcept override { return *this; }
  const std::vector<Process::NodeItem*>& nodeItems() const noexcept override;
  void setZoomControlsVisible(bool visible) override;

private:
  const IdentifiedObjectAbstract& nodesParent() const noexcept override;
  bool holdsCable(const Process::Port& src, const Process::Port& snk) const override;
  void insertSnippet(QPointF nodePos, const QString& path) override;
  QRectF canvasRect() const override;
  QPointF viewportCenter() const override;
  void userMoved() override;
  void viewportChanged() override;
  //! Whether its children are the way of a signal (ProcessHost::chainedSignals)
  bool chains() const noexcept;
  void placeNodes();
  void updateEmptyPlace();
  void placeZoomControls();
  void placeNodesLater();

  //! And selects it. @p preset is loaded in it, and names it.
  void addChild(
      const UuidKey<Process::ProcessModel>& key, const QString& data, QPointF pos,
      const Process::Preset* preset = nullptr, const QString& pickedName = {});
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
  score::ZoomItem* m_zoomItem{};
  Scenario::EmptyPlace* m_emptyPlace{};
  //! In the coordinates of the nodes, what is in the middle of the view
  QPointF m_center{};
  //! Of those at the top left
  double m_buttonsWidth{};
  bool m_alone{};
  //! Fits the nodes in the view as they are laid out, until the user pans,
  //! zooms or, but for a chain, which places its nodes itself, acts in it
  bool m_followNodes{true};
  bool m_placing{};
};
}
