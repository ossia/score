#pragma once
#include <Process/FullViewIcon.hpp>
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <score/command/Dispatchers/MultiOngoingCommandDispatcher.hpp>
#include <score/model/Identifier.hpp>
#include <score/widgets/MimeData.hpp>

#include <QGraphicsItem>
#include <QObject>
#include <QPointer>

#include <score_lib_process_export.h>

#include <functional>
#include <memory>
#include <optional>

#include <verdigris>
namespace score
{
struct DocumentContext;
struct Dispatcher;
class SimpleTextItem;
class ResizeableItem;
class QGraphicsPixmapToggle;
}
namespace Dataflow
{
class PortItem;
class CableItem;
}
namespace Process
{
class Cable;
class Port;
class ProcessModel;
class LayerPresenter;
struct LayerContext;
struct Context;
}

namespace Process
{
class PassThroughItem;
class TitleItem;
class SCORE_LIB_PROCESS_EXPORT NodeItem
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(NodeItem)
  Q_INTERFACES(QGraphicsItem)
public:
  //! Whether the node is drawn as selected
  bool isNodeSelected() const noexcept { return m_selected; }
  NodeItem(
      const Process::ProcessModel& model, const Process::Context& ctx, TimeVal parentDur,
      QGraphicsItem* parent);
  const Id<Process::ProcessModel>& id() const noexcept;
  ~NodeItem();

  //! contentRect() of the node of a process, which may not be shown.
  static QRectF measure(const Process::ProcessModel& model, const Process::Context& ctx);

  void setParentDuration(TimeVal r);
  void setPlayPercentage(float f, TimeVal parent_dur);

  qreal width() const noexcept;
  qreal height() const;

  const Process::ProcessModel& model() const noexcept;
  //! Where its name is: a double click there shows the process alone
  QRectF nameRect() const noexcept;
  const std::vector<Dataflow::PortItem*>& inletItems() const noexcept { return m_inlets; }
  const std::vector<Dataflow::PortItem*>& outletItems() const noexcept { return m_outlets; }

  void dropReceived(const QPointF& pos, const QMimeData& arg_2)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, dropReceived, pos, arg_2)

  //! The node's bounding rect changed: the content is laid out in steps after
  //! the node is created, without the model's size always following.
  void geometryChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, geometryChanged)

  void resetDrop()
  {
    m_dropping = false;
    update();
  }

  //! Set by the nodal view: called when the node is released over a cable, to
  //! append the insertion commands to the macro the move is already building.
  std::function<void(
      const Process::ProcessModel&, const Process::Cable&, score::Dispatcher&)>
      dropOnCableHandler;

  //! Whether dropOnCableHandler would connect anything, to highlight the cable
  //! under the node while it is being dragged.
  std::function<bool(const Process::ProcessModel&, const Process::Cable&)>
      canDropOnCableHandler;

  static const constexpr int Type = QGraphicsItem::UserType + 5000;
  int type() const override { return Type; }

private:
  void initConnections();
  void createWithDecorations();
  void createContentItem();
  void createFoldedItem();
  void applyFold(bool folded);
  void setupItem(score::ResizeableItem* resizeable);
  void updateTooltip();

  void createWithoutDecorations();
  void createNodeState();

  void updateZoomRatio() const noexcept;
  //! Lays the layer out over the content's size, at the zoom of what it
  //! shows: a width alone would draw the whole process over it.
  void resizePresenter();
  void updateSize();
  void setSize(QSizeF sz);
  void publishSize();

  bool isInSelectionCorner(QPointF f, QRectF r) const;
  //! Outlets take a strip on the right, which also holds the resize corner.
  bool hasRightSide() const noexcept;
  //! Whether the content item draws this port itself, e.g. a custom layout
  //! that places an outlet with its name: the node then does not repeat it.
  bool contentShowsPort(const Process::Port& port) const noexcept;
  //! Without that strip, the corner goes over the content.
  void updateResizeCorner();
  friend class NodeResizeCorner;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  //! Cancels the move in progress and drags the process instead, as a slot
  //! header does: it can then be dropped out of the view it is in.
  void startDragOut(QWidget* source);
  //! Whether the pointer is past the edge of the view the node is in: its
  //! host's layer, which clips its nodes, else the whole widget.
  bool isPastItsView(const QGraphicsSceneMouseEvent& event) const;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  bool sceneEvent(QEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;

  void resetItem();
  void resetInlets();
  void resetOutlets();
  void updateLabel();
  void resizeAsync();
  void recreate();

  QSizeF size() const noexcept;

  void setSelected(bool s);

  void updateTitlePos();
  //! While it is pointed at
  [[nodiscard]] std::optional<TitleLine> title() const;
  void updateTitleZone();
  QRectF boundingRect() const final override;

public:
  //! Where the node draws itself: the box the ports have to stay inside.
  QRectF contentRect() const noexcept;

private:
  void updateContentRect();

  void updateDropCableHighlight();
  void clearDropCableHighlight();

  double minimalContentWidth() const noexcept;
  double minimalContentHeight() const noexcept;
  static void paintNode(QPainter* painter, bool selected, bool hovered, QRectF rect);

  // Title
  QGraphicsItem* m_stateButton{};
  QGraphicsItem* m_scriptButton{};
  QGraphicsItem* m_uiButton{};
  QGraphicsItem* m_presetButton{};
  std::unique_ptr<FullViewIcon> m_open;
  TitleZone* m_title{};
  score::SimpleTextItem* m_label{};

  QSizeF m_contentSize{};
  QRectF m_contentRect{};

  const Process::ProcessModel& m_model;

  // Body
  QGraphicsItem* m_fx{};
  score::QGraphicsPixmapToggle* m_fold{};
  Process::LayerPresenter* m_presenter{};
  QGraphicsItem* m_resizeCorner{};
  Process::PassThroughItem* m_passThrough{};
  bool m_resizeFromCorner{};

  std::vector<Dataflow::PortItem*> m_inlets, m_outlets;
  const Process::Context& m_context;
  QPointer<Dataflow::CableItem> m_dropCable{};
  MultiOngoingCommandDispatcher m_dispatcher;

  TimeVal m_parentDuration{1};
  double m_playPercentage{};

  bool m_hover : 1 {false};
  bool m_selected : 1 {false};
  bool m_dropping : 1 {};
  //! The library's presets load into it
  bool m_presetTarget : 1 {};
  bool m_needResize : 1 {};
  bool m_folded : 1 {};
};
}
