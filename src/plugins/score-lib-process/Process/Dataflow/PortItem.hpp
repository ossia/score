#pragma once
#include <QGraphicsItem>
#include <QObject>

#include <functional>
#include <verdigris>
#if defined(_MSC_VER)
#include <Process/Dataflow/Port.hpp>
#endif
#include <Process/Dataflow/PortType.hpp>

#include <ossia/detail/ptr_set.hpp>
#include <ossia/detail/small_vector.hpp>

#include <score_lib_process_export.h>

#include <span>

#include <vector>
class QDrag;
class QGraphicsScene;
namespace Process
{
class Cable;
class ProcessModel;
class Port;
class Inlet;
class Outlet;
class ControlInlet;
struct Context;
}
namespace score
{
struct Brush;
struct DocumentContext;
class Command;
class SimpleTextItem;
}
namespace Dataflow
{
class PortItem;
class CableItem;
struct DragMoveFilter;
struct AddressPropagationItem;
class SCORE_LIB_PROCESS_EXPORT PortItem
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(PortItem)
  Q_INTERFACES(QGraphicsItem)
public:
  const std::vector<QPointer<CableItem>>& connectedCables() const noexcept { return cables; }
  PortItem(const Process::Port& p, const Process::Context& ctx, QGraphicsItem* parent);
  ~PortItem() override;
  const Process::Port& port() const { return m_port; }

  static PortItem* clickedPort;

  virtual void setupMenu(QMenu&, const score::DocumentContext& ctx);
  //! "Learn address": lists the device addresses whose value changes while it
  //! is open; the port takes the one the user picks
  void addLearnAction(QMenu&, const score::DocumentContext& ctx);
  void setPortVisible(bool b);
  void resetPortVisible();

  void resetDrop()
  {
    if(m_diam != 8.)
    {
      prepareGeometryChange();
      m_diam = 8.;
    }
    update();
  }

  void setHighlight(bool b);
  bool highlighted() const noexcept { return m_highlight; }

  //! What paint() actually draws, as opposed to boundingRect(), which is
  //! deliberately larger. The ellipse is inset by one pixel at the small size
  //! and by three at the large one; see PortStyle in the .cpp.
  QRectF drawnRect() const noexcept
  {
    return m_diam == 8. ? QRectF{3., 3., 6., 6.} : QRectF{1., 1., 10., 10.};
  }

  using QGraphicsItem::dropEvent;
  static const constexpr int Type = QGraphicsItem::UserType + 700;
  int type() const final override { return Type; }

  //! Center of the drawn port circle, in item coordinates.
  //! Cables, the drag line and magnetic snapping all anchor on this point.
  static constexpr QPointF portCenter() noexcept { return QPointF{6., 6.}; }
  //! Radius of the clickable zone around portCenter(): the drawn circle
  //! (radius 3 and a 1.5px pen) and its antialiased edge. The hand cursor
  //! follows this zone.
  static constexpr double hitRadius = 4.;
  //! portCenter() in scene coordinates, taking the item's transform into account.
  QPointF sceneCenter() const noexcept;

  QRectF boundingRect() const override;
  QPainterPath shape() const override;
  bool contains(const QPointF& point) const override;
  //! For an item inside a parent that clips its children (a nodal slot), Qt
  //! hit-tests the clip path - which starts from the bounding rect, not the
  //! shape - instead of the shape, so the port would grab the pointer over its
  //! whole bounding rect. Tests the shape, cut by the clip.
  bool collidesWithPath(
      const QPainterPath& path, Qt::ItemSelectionMode mode = Qt::IntersectsItemShape)
      const override;

  void createCable(PortItem* src, PortItem* snk)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, createCable, src, snk)
  void contextMenuRequested(QPointF scenepos, QPoint pos)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, contextMenuRequested, scenepos, pos)

protected:
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) final override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) final override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) final override;

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) final override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) final override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) final override;

  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;

  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;

  const Process::Context& m_context;
  std::vector<QPointer<CableItem>> cables;
  const Process::Port& m_port;

public:
  AddressPropagationItem* m_address{};
  double m_diam = 8.;

  bool m_visible{true};
  bool m_inlet{true};
  bool m_highlight{true};

  friend class Dataflow::CableItem;

  static const QPixmap&
  portImage(Process::PortType t, bool inlet, bool smol, bool light, bool addr) noexcept;
};

//! Runs a port drag anchored on `anchor`, exactly as grabbing that port does:
//! the drag line, the magnetic search for a compatible target and the drop
//! handlers all behave the same. Blocks until the drag ends; `anchor` may have
//! been destroyed by then.
//! When `movedCables` is not empty, the drop moves the free end of those cables
//! onto the target port instead of creating a new cable.
SCORE_LIB_PROCESS_EXPORT
void beginPortDrag(
    PortItem& anchor, QPointF scenePos, std::vector<Process::Cable*> movedCables = {});

//! The cables whose end the ongoing port drag is moving; empty when the drag
//! creates a new cable.
SCORE_LIB_PROCESS_EXPORT
std::span<Process::Cable* const> portDragMovedCables() noexcept;

//! What becomes of the cables a drag moved off their port when it lets go of
//! them away from any port. Set by the plug-in that owns the cable commands.
using DroppedAwayCablesHandler
    = void (*)(const score::DocumentContext&, std::span<Process::Cable* const>);
SCORE_LIB_PROCESS_EXPORT
void setDroppedAwayCablesHandler(DroppedAwayCablesHandler) noexcept;

//! When set, runs the drag started by beginPortDrag() in place of QDrag::exec().
using PortDragLoop = void (*)(QDrag&);
SCORE_LIB_PROCESS_EXPORT
void setPortDragLoop(PortDragLoop) noexcept;
//! Runs a drag of something to put on a port, and deletes it.
SCORE_LIB_PROCESS_EXPORT
void execPortDrag(QDrag* drag, Qt::DropActions actions = Qt::MoveAction);

//! Whether the ongoing drag is looking for an outlet, i.e. it is moving a
//! cable's source end. Only meaningful while portDragMovedCables() is non-empty.
SCORE_LIB_PROCESS_EXPORT
bool portDragWantsOutlet() noexcept;

/**
 * @brief Somewhere that is not a port, where a dragged cable can still go.
 *
 * E.g. what makes a port of the type of the cable. A port wins over it.
 */
class SCORE_LIB_PROCESS_EXPORT CableDropItem : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;
  ~CableDropItem() override;
  static const constexpr int Type = QGraphicsItem::UserType + 701;
  int type() const final override { return Type; }

  //! For a cable of this type that would end there, at an inlet if \p toInlet.
  virtual bool acceptsCable(Process::PortType type, bool toInlet) const = 0;
  //! Where the cable is drawn to, in the scene.
  virtual QPointF cableEnd() const = 0;
  //! A new cable from \p port, or the ends of these ones that come there.
  virtual void
  dropCable(const Process::Port& port, std::span<Process::Cable* const> moved)
      = 0;
};

//! Marks the item that holds a port item with its label and control: a cable
//! dragged anywhere over it goes to that port.
SCORE_LIB_PROCESS_EXPORT
void setPortRow(QGraphicsItem& row) noexcept;

//! The port of the row the item is in, if it is in one.
SCORE_LIB_PROCESS_EXPORT
PortItem* portOfRow(const QGraphicsItem& item) noexcept;

//! Where a cable of `type` dragged from `source` would be plugged if let go at
//! `pt`: the port, or the row of the port, under the cursor; else the closest
//! port within `radius`, in scene units. An inlet if `toInlet`, else an outlet.
SCORE_LIB_PROCESS_TEST_EXPORT
PortItem* portDragTarget(
    QGraphicsScene& scene, QPointF pt, double radius, Process::PortType type,
    bool toInlet, const PortItem* source);

SCORE_LIB_PROCESS_EXPORT
score::SimpleTextItem* makePortLabel(const Process::Port& port, QGraphicsItem* parent);

//! The text of a port label, elided past its maximum width; the tooltip then
//! gives the whole of it, before the port's description.
SCORE_LIB_PROCESS_EXPORT
void setPortLabelText(
    score::SimpleTextItem& label, const Process::Port& port, const QString& text);

ossia::small_vector<const Process::Port*, 16>
getProcessPorts(const Process::ProcessModel& proc);
}

namespace score
{
namespace mime
{
inline const constexpr char* port()
{
  return "application/x-score-port";
}
}
}

W_REGISTER_ARGTYPE(Dataflow::PortItem*)
