#pragma once
#include <functional>
#include <vector>
#include <Process/Dataflow/NodeItem.hpp>

#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>

#include <score/graphics/RectItem.hpp>

#include <QPointer>

#include <Process/LiveTake.hpp>
#include <QRectF>

#include <score_plugin_scenario_export.h>

class QGraphicsRectItem;

#include <nano_observer.hpp>

namespace score
{
class ZoomItem;
}
namespace Scenario
{
class EmptyPlace;
class IntervalModel;
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT NodalIntervalView final
    : public score::EmptyRectItem
    , public NodeCanvas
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

  /**
   * @brief Places the canvas so that the model's nodal center is at
   * viewportCenter(), at the model's scale.
   *
   * Called whenever the view's geometry changes; what is at the center stays
   * there. The first time, when the model has no center yet (new or older
   * document), the center of the nodes is taken and stored.
   */
  void recenterRelativeToView();
  //! The document's main node view has them beside it, in the tool column
  void setZoomControlsVisible(bool visible) override;
  //! Pans, and zooms out if needed, so that the node is in the visible part,
  //! and keeps it there while it is laid out; the canvas stops following all
  //! of its nodes, as after a pan by the user.
  void reveal(const Process::NodeItem& item);
  //! As reveal, for the nodes of these processes together: what a drop added
  void showProcesses(const std::vector<Id<Process::ProcessModel>>& procs);
  //! While a drop on the canvas itself is handled: it leaves the view alone
  bool dropping() const noexcept { return m_dropping; }
  QObject& canvasObject() noexcept override { return *this; }
  const std::vector<Process::NodeItem*>& nodeItems() const noexcept override
  {
    return m_nodeItems;
  }

  const IntervalModel& model() const noexcept { return m_model; }
  int type() const override { return ItemType::Type::NodalIntervalView; }

  void openProcessPicker(QPointF nodePos) override;

private:
  const IdentifiedObjectAbstract& nodesParent() const noexcept override;
  bool holdsCable(const Process::Port& src, const Process::Port& snk) const override;
  void insertSnippet(QPointF nodePos, const QString& path) override;
  bool showsAllNodes() const noexcept override { return m_itemsToShow == AllItems; }
  QRectF canvasRect() const override { return boundingRect(); }
  //! For a slot, the center nearest to this one with which the nodes are in
  //! sight, right of the zoom buttons, at the current zoom. The start of a node
  //! that does not fit.
  QPointF inSight(QPointF center) const override;
  double toolsWidth() const noexcept override;
  void userMoved() override;
  void viewportChanged() override;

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
  void on_dropOnNode(const QPointF& pt, const QMimeData& mime);

  //! Part of this item shown in its view, in its coordinates; empty if none.
  QRectF visibleRect() const override;
  //! Where the canvas is anchored, in this item's coordinates: the middle of
  //! what is shown for the nodal display; for a slot, the middle of the part
  //! of its width that the view spans, at half its height.
  QPointF viewportCenter() const override;
  //! The part of its width that is in sight; at an edge when it is out of it.
  std::pair<double, double> shownSpan() const;
  //! Chooses and stores the model's nodal center (and scale) the first time
  //! the canvas is shown.
  void pickInitialViewport();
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
  void updateEmptyPlace();
  EmptyPlace* m_emptyPlace{};
  QGraphicsRectItem* m_selectionRect{};
  //! The + - center / fit buttons in the view's corner
  score::ZoomItem* m_zoomItem{};
  //! They stay in what is shown of a slot larger than the view
  void placeZoomControls();
  QPointF m_pressedPos{};

  QPointF m_rubberBandOrigin{};
  QRectF m_rubberBandRect{};
  bool m_rubberBanding{false};
  //! Centers on the nodes whenever they change size, until the user first
  //! does anything in the view: a new node settles on its size on its own,
  //! but a node or slot the user resizes must stay under the cursor.
  bool m_autoCenter{false};
  //! The scale is the one that shows all the nodes, not one of the document
  bool m_fitted{false};
  //! In a slot, until the user pans or zooms: a saved viewport was chosen for
  //! another width of the view.
  bool m_keepInSight{false};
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
