#pragma once
#include <QGraphicsItem>
#include <QObject>
#include <QPointer>
#include <QToolButton>

#include <score_lib_process_export.h>

class QMenu;
class QPainter;
namespace score
{
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
enum class NodeState : int8_t;

//! What the state is given to
enum class NodeStateTarget : bool
{
  Process,
  Selection //!< All the selected processes, when this one is among them
};

//! Opacity a process is drawn with: dimmed when it does not run.
SCORE_LIB_PROCESS_EXPORT
double nodeStateOpacity(NodeState s) noexcept;

//! The icon of a state, centered in `r`, as the buttons below have it.
SCORE_LIB_PROCESS_EXPORT
void paintNodeState(QPainter& p, const QRectF& r, NodeState s);

//! What a process does now, and what the button of its state does.
SCORE_LIB_PROCESS_EXPORT
QString nodeStateToolTip(const ProcessModel& proc);

/**
 * A click runs or bypasses the process, and runs a muted one; with Shift it
 * mutes or unmutes it. The others in the selection take the state it gets. One
 * undoable step, none when nothing changes.
 */
SCORE_LIB_PROCESS_EXPORT
void clickNodeState(
    const ProcessModel& proc, const score::DocumentContext& ctx,
    Qt::KeyboardModifiers mods, NodeStateTarget target);

//! Run, bypass, mute: the current one is checked.
SCORE_LIB_PROCESS_EXPORT
void fillNodeStateMenu(
    QMenu& menu, const ProcessModel& proc, const score::DocumentContext& ctx,
    NodeStateTarget target);

//! The button of a process's node and of its slot's header.
class SCORE_LIB_PROCESS_EXPORT NodeStateItem final
    : public QObject
    , public QGraphicsItem
{
public:
  NodeStateItem(
      const ProcessModel& proc, const score::DocumentContext& ctx, QGraphicsItem* parent);
  ~NodeStateItem() override;

  const ProcessModel& model() const noexcept { return m_model; }

  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void setHovered(bool b);

  const ProcessModel& m_model;
  const score::DocumentContext& m_context;
  bool m_hovered{};
};

//! The same for widgets: the inspector.
class SCORE_LIB_PROCESS_EXPORT NodeStateWidget final : public QToolButton
{
public:
  NodeStateWidget(
      const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent);
  ~NodeStateWidget() override;

private:
  void mouseReleaseEvent(QMouseEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void updateState();

  const ProcessModel& m_model;
  const score::DocumentContext& m_context;
};

/**
 * What a bypassed process draws over its content: a line from the inlet its
 * input enters through to the outlet it comes out of. Nothing otherwise.
 */
class SCORE_LIB_PROCESS_EXPORT PassThroughItem final
    : public QObject
    , public QGraphicsItem
{
public:
  //! From left to right for a node, from top to bottom for a slot.
  PassThroughItem(const ProcessModel& proc, Qt::Orientation dir, QGraphicsItem* parent);
  ~PassThroughItem() override;

  const ProcessModel& model() const noexcept { return m_model; }

  void setRect(QRectF r);
  QRectF boundingRect() const override;
  //! Empty: what is under the line is what is pointed at.
  QPainterPath shape() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  void updateState();
  const ProcessModel& m_model;
  QRectF m_rect;
  Qt::Orientation m_direction;
};
}
