#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/Pixmap.hpp>
#include <score/widgets/SetIcons.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QStatusTipEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Process
{
namespace
{
const QPixmap& nodeStatePixmap(NodeState s) noexcept
{
  const auto& pixmaps = Pixmaps::instance();
  switch(s)
  {
    case NodeState::Bypassed:
      return pixmaps.node_bypassed;
    case NodeState::Muted:
      return pixmaps.node_muted;
    case NodeState::On:
      break;
  }
  return pixmaps.node_on;
}

QIcon nodeStateIcon(NodeState s)
{
  switch(s)
  {
    case NodeState::Bypassed:
      return makeIcon(QStringLiteral(":/icons/process_bypass_28_on.png"));
    case NodeState::Muted:
      return makeIcon(QStringLiteral(":/icons/process_mute_28_on.png"));
    case NodeState::On:
      break;
  }
  return makeIcon(QStringLiteral(":/icons/process_run_28_on.png"));
}

void setState(
    const ProcessModel& proc, const score::DocumentContext& ctx, NodeState s,
    NodeStateTarget target)
{
  std::vector<const ProcessModel*> procs;
  if(target == NodeStateTarget::Selection)
  {
    const auto sel = ctx.selectionStack.currentSelection();
    procs.reserve(sel.size());
    for(const auto& obj : sel)
      if(auto* p = qobject_cast<const ProcessModel*>(obj.data()))
        procs.push_back(p);
  }
  if(!ossia::contains(procs, &proc))
    procs.assign(1, &proc);
  ossia::remove_erase_if(procs, [s](auto* p) { return p->nodeState() == s; });

  if(procs.size() == 1)
  {
    CommandDispatcher<>{ctx.commandStack}.submit<SetNodeState>(*procs.front(), s);
    return;
  }
  MacroCommandDispatcher<SetNodeStates> disp{ctx.commandStack};
  for(auto* p : procs)
    disp.submit(new SetNodeState{*p, s});
  disp.commit();
}

//! The help panel is only told of what the mouse enters.
void showHelp(const score::DocumentContext& ctx, const QString& txt)
{
  if(auto* win = ctx.app.mainWindow)
  {
    QStatusTipEvent ev{txt};
    QCoreApplication::sendEvent(win, &ev);
  }
}

//! Where a port shows under `root`, if it does.
std::optional<QPointF> findPort(
    const QGraphicsItem& root, const QGraphicsItem& target, const Process::Port& port)
{
  for(const auto* child : root.childItems())
  {
    if(const auto* item = dynamic_cast<const Dataflow::PortItem*>(child))
    {
      if(&item->port() == &port && item->isVisible())
        return item->mapToItem(&target, item->boundingRect().center());
    }
    else if(auto p = findPort(*child, target, port))
    {
      return p;
    }
  }
  return std::nullopt;
}
}

double nodeStateOpacity(NodeState s) noexcept
{
  switch(s)
  {
    case NodeState::Bypassed:
      return 0.6;
    case NodeState::Muted:
      return 0.35;
    case NodeState::On:
      break;
  }
  return 1.;
}

void paintNodeState(QPainter& p, const QRectF& r, NodeState s)
{
  const QPointF at{
      std::floor(r.x() + (r.width() - headerIconSize) / 2.),
      std::floor(r.y() + (r.height() - headerIconSize) / 2.)};
  score::drawIcon(p, at, nodeStatePixmap(s));
}

QString nodeStateToolTip(const ProcessModel& proc)
{
  const auto ports = proc.bypassPorts();
  const auto through
      = ports ? QObject::tr("%1 goes to %2 unchanged.")
                    .arg(ports->inlet->visualName(), ports->outlet->visualName())
              : QString{};
  switch(proc.nodeState())
  {
    case NodeState::Bypassed:
      return ports ? QObject::tr("Bypassed: %1 Click to turn on.").arg(through)
                   : QObject::tr("Bypassed: silent, as this process has no input of the "
                                 "type of its output. Click to turn on.");
    case NodeState::Muted:
      return QObject::tr("Muted: gives nothing. Click to turn on.");
    case NodeState::On:
      break;
  }
  return ports ? QObject::tr("On.\nClick to bypass: %1 Shift+click to mute.").arg(through)
               : QObject::tr("On.\nClick to bypass. This process has no input of the type "
                             "of its output, so it will be silent. Shift+click to mute.");
}

void clickNodeState(
    const ProcessModel& proc, const score::DocumentContext& ctx,
    Qt::KeyboardModifiers mods, NodeStateTarget target)
{
  const auto cur = proc.nodeState();
  if(mods & Qt::ShiftModifier)
    setState(proc, ctx, cur == NodeState::Muted ? NodeState::On : NodeState::Muted,
        target);
  else
    setState(proc, ctx, cur == NodeState::On ? NodeState::Bypassed : NodeState::On,
        target);
}

void fillNodeStateMenu(
    QMenu& menu, const ProcessModel& proc, const score::DocumentContext& ctx,
    NodeStateTarget target)
{
  auto* group = new QActionGroup{&menu};
  const auto add = [&](const QString& name, NodeState s) {
    auto* act = menu.addAction(name);
    act->setCheckable(true);
    act->setChecked(proc.nodeState() == s);
    group->addAction(act);
    QObject::connect(act, &QAction::triggered, &proc, [&proc, &ctx, s, target] {
      setState(proc, ctx, s, target);
    });
  };
  add(QObject::tr("On"), NodeState::On);
  add(QObject::tr("Bypass"), NodeState::Bypassed);
  add(QObject::tr("Mute"), NodeState::Muted);
}

NodeStateItem::NodeStateItem(
    const ProcessModel& proc, const score::DocumentContext& ctx, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_model{proc}
    , m_context{ctx}
{
  setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  // The rest of a node fades when it is off: this says why.
  setFlag(QGraphicsItem::ItemIgnoresParentOpacity);
  setAcceptHoverEvents(true);
  setCursor(score::Skin::instance().CursorPointingHand);

  const auto refresh = [this] {
    const auto help = nodeStateToolTip(m_model);
    if(help == toolTip())
      return;
    setToolTip(help);
    if(isUnderMouse())
      showHelp(m_context, help);
    update();
  };
  con(proc, &ProcessModel::nodeStateChanged, this, refresh);
  con(proc, &ProcessModel::inletsChanged, this, refresh);
  con(proc, &ProcessModel::outletsChanged, this, refresh);
  refresh();
}

NodeStateItem::~NodeStateItem() = default;

QRectF NodeStateItem::boundingRect() const
{
  return {0., 0., headerIconSize, headerIconSize};
}

void NodeStateItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  score::paintButtonTile(
      *painter, boundingRect(), score::Skin::instance().WidgetPalette,
      score::buttonTile(*this, m_hovered));
  paintNodeState(*painter, boundingRect(), m_model.nodeState());
}

void NodeStateItem::setHovered(bool b)
{
  m_hovered = b;
  update();
}

void NodeStateItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  setHovered(true);
}

void NodeStateItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  setHovered(false);
}

void NodeStateItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
  if(event->button() == Qt::LeftButton)
  {
    clickNodeState(m_model, m_context, event->modifiers(), NodeStateTarget::Selection);
    showHelp(m_context, toolTip());
  }
}

void NodeStateItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void NodeStateItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
}

void NodeStateItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  QMenu menu;
  fillNodeStateMenu(menu, m_model, m_context, NodeStateTarget::Selection);
  menu.exec(event->screenPos());
}

NodeStateWidget::NodeStateWidget(
    const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent)
    : QToolButton{parent}
    , m_model{proc}
    , m_context{ctx}
{
  setAutoRaise(true);
  setCheckable(true);
  con(proc, &ProcessModel::nodeStateChanged, this, &NodeStateWidget::updateState);
  con(proc, &ProcessModel::inletsChanged, this, &NodeStateWidget::updateState);
  con(proc, &ProcessModel::outletsChanged, this, &NodeStateWidget::updateState);
  // From the keyboard
  connect(this, &QToolButton::clicked, this, [this] {
    clickNodeState(m_model, m_context, Qt::NoModifier, NodeStateTarget::Process);
  });
  updateState();
}

NodeStateWidget::~NodeStateWidget() = default;

void NodeStateWidget::updateState()
{
  const auto s = m_model.nodeState();
  setIcon(nodeStateIcon(s));
  setChecked(s == NodeState::On);
  setAccessibleName(
      s == NodeState::On         ? tr("On")
      : s == NodeState::Bypassed ? tr("Bypassed")
                                 : tr("Muted"));
  const auto help = nodeStateToolTip(m_model);
  setToolTip(help);
  score::setHelp(this, help);
  if(underMouse())
    showHelp(m_context, help);
}

void NodeStateWidget::mouseReleaseEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && (event->modifiers() & Qt::ShiftModifier)
     && isDown())
  {
    setDown(false);
    clickNodeState(m_model, m_context, event->modifiers(), NodeStateTarget::Process);
    event->accept();
    return;
  }
  QToolButton::mouseReleaseEvent(event);
}

void NodeStateWidget::contextMenuEvent(QContextMenuEvent* event)
{
  event->accept();
  QMenu menu;
  fillNodeStateMenu(menu, m_model, m_context, NodeStateTarget::Process);
  menu.exec(event->globalPos());
}

PassThroughItem::PassThroughItem(
    const ProcessModel& proc, Qt::Orientation dir, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_model{proc}
    , m_direction{dir}
{
  setAcceptedMouseButtons(Qt::NoButton);
  setZValue(9);
  con(proc, &ProcessModel::nodeStateChanged, this, &PassThroughItem::updateState);
  con(proc, &ProcessModel::inletsChanged, this, &PassThroughItem::updateState);
  con(proc, &ProcessModel::outletsChanged, this, &PassThroughItem::updateState);
  updateState();
}

PassThroughItem::~PassThroughItem() = default;

void PassThroughItem::updateState()
{
  setVisible(m_model.bypassed() && m_model.bypassPorts());
  update();
}

void PassThroughItem::setRect(QRectF r)
{
  if(r != m_rect)
  {
    prepareGeometryChange();
    m_rect = r;
  }
}

QRectF PassThroughItem::boundingRect() const
{
  return m_rect;
}

QPainterPath PassThroughItem::shape() const
{
  return {};
}

void PassThroughItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  const auto ports = m_model.bypassPorts();
  if(!ports)
    return;

  QPainterPath path;
  if(m_direction == Qt::Horizontal)
  {
    // Along the edge of the content: what is between the ports is text
    const double lane = std::max(0., m_rect.top() + 1.);
    QPointF a{m_rect.left(), lane};
    QPointF b{m_rect.right(), lane};
    if(auto* root = parentItem())
    {
      if(const auto p = findPort(*root, *this, *ports->inlet))
        a = *p;
      if(const auto p = findPort(*root, *this, *ports->outlet))
        b = *p;
    }
    const auto radius = [&](double y) {
      return std::min({4., std::abs(y - lane), std::abs(b.x() - a.x()) / 2.});
    };
    const double ra = radius(a.y()), rb = radius(b.y());
    path.moveTo(a);
    path.lineTo(a.x(), lane + std::copysign(ra, a.y() - lane));
    path.quadTo({a.x(), lane}, {a.x() + ra, lane});
    path.lineTo(b.x() - rb, lane);
    path.quadTo({b.x(), lane}, {b.x(), lane + std::copysign(rb, b.y() - lane)});
    path.lineTo(b);
  }
  else
  {
    constexpr double margin = 6.;
    path.moveTo(m_rect.left() + margin, m_rect.top());
    path.lineTo(m_rect.left() + margin, m_rect.bottom());
  }

  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(score::Skin::instance().Light.main.pen2_solid_round_round);
  painter->setBrush(Qt::NoBrush);
  painter->drawPath(path);
}
}
