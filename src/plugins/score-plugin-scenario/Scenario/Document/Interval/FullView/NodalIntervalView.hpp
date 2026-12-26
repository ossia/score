#pragma once
#include <functional>
#include <vector>
#include <Process/Dataflow/NodeItem.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>

#include <score/graphics/RectItem.hpp>

#include <QPointer>

#include <Process/LiveTake.hpp>
#include <QRectF>

#include <score_plugin_scenario_export.h>

class QGraphicsRectItem;

#include <nano_observer.hpp>

namespace Scenario
{
class IntervalModel;
struct NodeGeometry;
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT NodalIntervalView final
    : public score::EmptyRectItem
    , public Nano::Observer
{
  W_OBJECT(NodalIntervalView)
public:
  enum ItemsToShow
  {
    AllItems,
    OnlyEffects
  };
  NodalIntervalView(
      ItemsToShow sh, const IntervalModel& model, const Process::Context& ctx,
      QGraphicsItem* parent);

  ~NodalIntervalView();

  void on_drop(QPointF pos, const QMimeData* data);
  void on_playPercentageChanged(double t, TimeVal parent_dur);

  //! Fits all the nodes in the view.
  void recenter();
  /**
   * @brief Places the canvas so that the model's nodal center is at
   * viewportCenter(), at the model's scale.
   *
   * Called whenever the view's geometry changes; what is at the center stays
   * there. The first time, when the model has no center yet (new or older
   * document), the center of the nodes is taken and stored.
   */
  void recenterRelativeToView();
  //! Moves the canvas by `delta` (scene units), as dragging its background does.
  void panBy(QPointF delta);
  void rescale();
  void zoomPlus();
  void zoomMinus();
  //! The document's main node view has them beside it, in the tool column
  void setZoomControlsVisible(bool visible);
  void zoomTo(double newZoomLevel);
  //! Around the middle of what is shown
  void zoomBy(double steps) { zoomTo(m_zoomLevel + steps); }
  //! Pans, and zooms out if needed, so that the node is in the visible part,
  //! and keeps it there while it is laid out; the canvas stops following all
  //! of its nodes, as after a pan by the user.
  void reveal(const Process::NodeItem& item);
  //! As reveal, for the nodes of these processes together: what a drop added
  void showProcesses(const std::vector<Id<Process::ProcessModel>>& procs);
  //! While a drop on the canvas itself is handled: it leaves the view alone
  bool dropping() const noexcept { return m_dropping; }
  QRectF enclosingRect() const noexcept;
  //! Its nodes, children of nodeContainer()
  const std::vector<Process::NodeItem*>& nodeItems() const noexcept { return m_nodeItems; }

  QGraphicsItem& nodeContainer() const noexcept { return *m_container; }
  //! The scale of nodeContainer(). It is set as its transform, not its scale:
  //! Qt tells the items inside about a new transform (ports keep their
  //! panels and cables on them), never about a new scale.
  double zoom() const noexcept { return m_container->transform().m11(); }
  const IntervalModel& model() const noexcept { return m_model; }
  NodeGeometry nodeGeometry() const;

  //! Where to put what is pasted, in nodeContainer() coordinates: at `scenePos`
  //! when it is over the visible part of this item, else in the middle of it.
  QPointF pastePosition(QPointF scenePos) const;
  //! The middle of what the view shows, in the coordinates of the nodes
  QPointF viewCenter() const;
  int type() const override { return ItemType::Type::NodalIntervalView; }

  //! Asks which process to add, and adds it with its node at `nodePos`
  //! (nodeContainer() coordinates).
  void openProcessPicker(QPointF nodePos);

private:
  void setZoom(double z);
  void setupNode(Process::NodeItem* item);
  //! Brings `item` into the visible part by panning as little as possible,
  //! zooming out only when it is larger than that part.
  void showNode(const Process::NodeItem& item);
  //! The same for a rectangle of the scene, read again after zooming; in the
  //! slot's whole height or only in the part of it the view shows
  void showRect(const std::function<QRectF()>& sceneRect, bool wholeHeight);
  //! Rebuilds the rubber band's pen and brush from the current skin.
  void updateSelectionRectStyle();
  void on_processAdded(const Process::ProcessModel& proc);
  void on_processRemoving(const Process::ProcessModel& model);
  void on_zoomRatioChanged(ZoomRatio ratio);
  //! The cable of this view the scene position is on, if no node is over it
  const Process::Cable* cableAt(QPointF scenePos) const;
  //! The process picker, to put a process in `cable` as dropping on it does
  void openCablePicker(const Process::Cable& cable);
  //! The node the scene position is on, if any
  Process::NodeItem* nodeAt(QPointF scenePos) const;
  //! The process picker, to replace `node` as dropping on it does
  void openReplacePicker(const Process::NodeItem& node);
  void on_dropOnNode(const QPointF& pt, const QMimeData& mime);

  //! Part of this item shown in its view, in its coordinates; empty if none.
  QRectF visibleRect() const;
  //! What the view shows of the slot, in its coordinates
  QRectF shownRect() const;
  //! Where the canvas is anchored, in this item's coordinates: the middle of
  //! what is shown for the nodal display; for a slot, the middle of the part
  //! of its width that the view spans, at half its height.
  QPointF viewportCenter() const;
  //! The part of its width that is in sight; at an edge when it is out of it.
  std::pair<double, double> shownSpan() const;
  //! Chooses and stores the model's nodal center (and scale) the first time
  //! the canvas is shown.
  void pickInitialViewport();
  //! Places the container so that `center` (container coordinates) is at viewportCenter().
  void placeContainer(QPointF center);
  //! Stores in the model what the container's current pos and scale show at viewportCenter().
  void storeCenterFromContainer();

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void wheelEvent(QGraphicsSceneWheelEvent* event) override;

  const IntervalModel& m_model;
  const Process::Context& m_context;
  ItemsToShow m_itemsToShow{};
  std::vector<Process::NodeItem*> m_nodeItems;
  QGraphicsItem* m_container{};
  //! Takes being recorded into the box, where they will be placed
  std::vector<QPointer<Process::LiveTakeNode>> m_liveTakes;
  void addLiveTake(Process::LiveTake* t);
  QGraphicsRectItem* m_selectionRect{};
  //! The + - center / fit buttons in the view's corner
  QGraphicsItem* m_zoomItem{};
  QPointF m_pressedPos{};
  double m_zoomLevel = 0;

  QPointF m_rubberBandOrigin{};
  QRectF m_rubberBandRect{};
  bool m_rubberBanding{false};
  //! Centers on the nodes whenever they change size, until the user first
  //! does anything in the view: a new node settles on its size on its own,
  //! but a node or slot the user resizes must stay under the cursor.
  bool m_autoCenter{false};
  //! The node last added while the canvas was pinned: kept in view while its
  //! content is laid out, until the user does anything in the view.
  QPointer<Process::NodeItem> m_nodeToShow;
  //! A drop in this view puts the node where the user dropped it: the view
  //! must not move to show it.
  bool m_dropping{false};
};

/**
 * @brief Brings an item of a nodal view (a node, a port...) into the visible
 * part of that view (NodalIntervalView::reveal).
 *
 * @return false when the item is not in a nodal view.
 */
SCORE_PLUGIN_SCENARIO_EXPORT bool revealInNodalView(const QGraphicsItem& item);
}
