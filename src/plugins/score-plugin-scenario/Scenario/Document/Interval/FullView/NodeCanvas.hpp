#pragma once
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QRectF>

#include <score_plugin_scenario_export.h>

#include <array>
#include <vector>

class IdentifiedObjectAbstract;
class QGraphicsItem;
class QMenu;
class QObject;
class QString;
namespace Process
{
class Cable;
class NodeItem;
class Port;
struct Context;
}
namespace score
{
class EmptyRectItem;
}
namespace Scenario
{
struct NodeGeometry;
struct NodeLink;

/**
 * @brief Processes shown as nodes, that can be panned and zoomed: those of an
 * interval (NodalIntervalView), or those a process hosts
 * (Dataflow::HostPresenter).
 *
 * What the zoom buttons, the overview and the context menu do is here, the
 * same for both.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT NodeCanvas
{
public:
  //! What fitting the nodes, the buttons and the wheel zoom out to at most
  static constexpr double min_zoom = 0.01;

  NodeCanvas(QGraphicsItem& canvas, QGraphicsItem& container, const Process::Context& ctx);
  NodeCanvas(const NodeCanvas&) = delete;
  NodeCanvas& operator=(const NodeCanvas&) = delete;
  virtual ~NodeCanvas();

  //! Dies with the canvas
  virtual QObject& canvasObject() noexcept = 0;
  //! The nodes, children of nodeContainer()
  virtual const std::vector<Process::NodeItem*>& nodeItems() const noexcept = 0;
  QGraphicsItem& canvasItem() const noexcept { return m_canvas; }
  QGraphicsItem& nodeContainer() const noexcept { return m_container; }
  //! The scale of nodeContainer(). It is set as its transform, not its scale:
  //! Qt tells the items inside about a new transform (ports keep their
  //! panels and cables on them), never about a new scale.
  double zoom() const noexcept;

  //! Fits all the nodes in the view.
  void recenter();
  //! Back to 1:1, around the middle of what is shown
  void rescale();
  void zoomPlus();
  void zoomMinus();
  void zoomTo(double newZoomLevel);
  //! Around the middle of what is shown
  void zoomBy(double steps) { zoomTo(m_zoomLevel + steps); }
  //! Around a point of the canvas, as the wheel does
  void zoomAround(QPointF anchor, double steps);
  //! Moves the nodes by `delta` (scene units), as dragging the background does.
  void panBy(QPointF delta);

  //! What the nodes draw
  QRectF nodesRect() const noexcept;
  //! The same with some room around it, or around the origin without a node
  QRectF enclosingRect() const noexcept;
  NodeGeometry nodeGeometry() const;
  //! The cables between the nodes, by their places in nodeItems()
  std::vector<NodeLink> links() const;
  //! Where to put what is pasted, in nodeContainer() coordinates: at `scenePos`
  //! when it is over the visible part of the canvas, else in the middle of it.
  QPointF pastePosition(QPointF scenePos) const;
  //! The middle of what the view shows, in the coordinates of the nodes
  QPointF viewCenter() const;

  //! False where the zoom is offered elsewhere (the document's tool column)
  virtual void setZoomControlsVisible(bool visible) = 0;

  //! Asks which process to add, and adds it with its node at `nodePos`
  //! (nodeContainer() coordinates).
  virtual void openProcessPicker(QPointF nodePos) = 0;

protected:
  //! The interval or the process the nodes are in
  virtual const IdentifiedObjectAbstract& nodesParent() const noexcept = 0;
  virtual bool holdsCable(const Process::Port& src, const Process::Port& snk) const = 0;
  virtual void insertSnippet(QPointF nodePos, const QString& path) = 0;
  //! Not for a canvas in a slot, that shows only some of the processes
  virtual bool showsAllNodes() const noexcept { return true; }
  //! Where nodes can be shown, in the canvas' coordinates
  virtual QRectF canvasRect() const = 0;
  //! The width all the nodes are fit in, around viewportCenter()
  virtual double fitWidth() const { return canvasRect().width(); }
  //! The part of it that takes what is pasted at the mouse
  virtual QRectF visibleRect() const { return shownRect(); }
  //! What stays in place when the canvas is resized
  virtual QPointF viewportCenter() const = 0;
  //! The center to show when `center` is asked for
  virtual QPointF inSight(QPointF center) const { return center; }
  //! What the zoom buttons hide of the width when the nodes are fitted
  virtual double toolsWidth() const noexcept { return 0.; }
  //! The user moved or zoomed: the canvas stops following its nodes
  virtual void userMoved() { }
  //! After any change of position or zoom
  virtual void viewportChanged() { }

  //! What the view shows of canvasRect()
  QRectF shownRect() const;
  void setZoom(double z);
  //! The places for the first input and the first output (NodeBlockFactory), once
  //! the nodes changed
  void updateBlocks();
  [[nodiscard]] bool hasBlocks() const noexcept;
  //! Fits all the nodes in the view, but no smaller than `least`: of what does
  //! not fit, the start is shown
  void fitNodes(double least);
  //! Places the container so that inSight(`center`) (container coordinates) is at
  //! viewportCenter().
  void placeContainer(QPointF center);
  //! What placeContainer() was given
  QPointF shownCenter() const;

  void openContextMenu(QPointF scenePos, QPoint screenPos);

private:
  void applyZoomLevel(double level, QPointF anchor);
  //! The cable of this canvas the scene position is on, if no node is over it
  const Process::Cable* cableAt(QPointF scenePos) const;
  //! The node the scene position is on, if any
  Process::NodeItem* nodeAt(QPointF scenePos) const;
  //! The process picker, to put a process in `cable` as dropping on it does
  void openCablePicker(const Process::Cable& cable);
  //! The process picker, to replace `node` as dropping on it does
  void openReplacePicker(const Process::NodeItem& node);
  void addCableEntries(QMenu& menu, const Process::Cable& cable);
  void addLayoutEntries(QMenu& menu);

  QGraphicsItem& m_canvas;
  QGraphicsItem& m_container;
  const Process::Context& m_canvasContext;
  std::array<QPointer<score::EmptyRectItem>, 2> m_blocks;
  double m_zoomLevel{};
};
}
