#include "PortsItem.hpp"

#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/Style/GridStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Control/DefaultEffectItem.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QMenu>
#include <QPainter>
#include <QPointer>

#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Nodal/Process.hpp>
#include <nano_observer.hpp>

namespace Nodal
{
const Dataflow::UserPortList* portsOf(const PortsModel& node) noexcept
{
  for(auto p = node.parent(); p; p = p->parent())
    if(const auto proc = qobject_cast<const Process::ProcessModel*>(p))
      return dynamic_cast<const Dataflow::UserPortList*>(proc->userPorts());
  return nullptr;
}

void fillAddPortMenu(
    QMenu& menu, const PortsModel& node, const score::DocumentContext& ctx)
{
  const auto owner = portsOf(node);
  if(!owner)
    return;
  const auto add = [&](const QString& text, auto make) {
    // Queued: the node is made again by the command.
    return QObject::connect(
        menu.addAction(text), &QAction::triggered, node.parent(), [make, &ctx] {
      if(auto cmd = make())
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
    }, Qt::QueuedConnection);
  };

  for(auto& port : node.inputs() ? owner->newInletsFor(node) : owner->newOutletsFor(node))
    add(port.text, std::move(port.make));
}

//! Those among which the node of the inputs or of the outputs is
static const PortsBlock::Processes* processesOf(const QObject& host) noexcept
{
  if(const auto graph = qobject_cast<const Model*>(&host))
    return &graph->nodes;
  if(const auto interval = qobject_cast<const Scenario::IntervalModel*>(&host))
    return &interval->processes;
  return nullptr;
}

NewPortItem::NewPortItem(
    const PortsModel& node, const Process::Context& ctx, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_node{node}
    , m_context{ctx}
{
  setAcceptHoverEvents(true);
  setCursor(Qt::PointingHandCursor);
  setToolTip(QObject::tr("Add a port"));
}

QRectF NewPortItem::boundingRect() const
{
  return {0., 0., size, size};
}

void NewPortItem::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*)
{
  Process::GridStyle::instance().add(*p, boundingRect(), score::buttonTile(*this, m_hover));
}

void NewPortItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
}

void NewPortItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
  if(event->button() != Qt::LeftButton || !contains(event->pos()))
    return;

  auto menu = new QMenu;
  menu->setAttribute(Qt::WA_DeleteOnClose);
  fillAddPortMenu(*menu, m_node, m_context);
  menu->popup(event->screenPos());
}

void NewPortItem::hoverEnterEvent(QGraphicsSceneHoverEvent*)
{
  m_hover = true;
  update();
}

void NewPortItem::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  m_hover = false;
  update();
}

namespace
{
class EmptyPorts final
    : public score::EmptyRectItem
    , public Nano::Observer
{
public:
  EmptyPorts(
      const PortsBlock::Processes& processes, QObject& host, bool inputs,
      const Process::Context& ctx, QGraphicsItem* parent)
      : EmptyRectItem{parent}
      , m_processes{processes}
      , m_context{ctx}
      // Not among the others: only its parent is needed, for what the "+" offers
      , m_node{new PortsModel{TimeVal::zero(), Id<Process::ProcessModel>{1'000'000'002}, inputs, &host}}
      , m_inputs{inputs}
  {
    constexpr double title = Process::NodeItemGeometry::TitleHeight;
    const auto& skin = score::Skin::instance();
    auto label = new score::SimpleTextItem{skin.Gray.main, this};
    label->setFont(skin.Bold10Pt);
    label->setText(m_node->metadata().getName());
    // Left to the node that takes its place
    m_node->metadata().setName(QStringLiteral("NoPorts"));
    label->setPos(margin, 2. - title);
    const double width
        = std::ceil(std::max(60., label->boundingRect().width() + 2. * margin));
    setRect({0., -title, width, title + NewPortItem::size + 4.});
    auto add = new NewPortItem{*m_node, ctx, this};
    // Where the first port will be
    add->setPos(inputs ? width - NewPortItem::size : -1., 2.);
    setFlag(ItemHasNoContents, false);
    setAcceptedMouseButtons(Qt::NoButton);

    place();
    for(auto& p : processes)
      follow(p);
    processes.added.connect<&EmptyPorts::onAdded>(this);
    processes.removed.connect<&EmptyPorts::onRemoved>(this);
  }
  ~EmptyPorts() override { delete m_node.data(); }

  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
  {
    // As a node
    const auto& brush = score::Skin::instance().Emphasis5;
    p->setRenderHint(QPainter::Antialiasing, true);
    p->setPen(brush.main.pen2_solid_round_round);
    p->setBrush(brush);
    p->drawRoundedRect(boundingRect().adjusted(-2., -2., 2., 2.), 2., 2.);
    p->setRenderHint(QPainter::Antialiasing, false);
  }

private:
  static constexpr double margin = 8.;
  void follow(const Process::ProcessModel& p)
  {
    con(p, &Process::ProcessModel::positionChanged, this, [this] { place(); });
    con(p, &Process::ProcessModel::sizeChanged, this, [this] { place(); });
  }
  void onAdded(const Process::ProcessModel& p)
  {
    follow(p);
    placeLater();
  }
  void onRemoved(const Process::ProcessModel&) { placeLater(); }
  //! Once the node is shown, which says its size
  void placeLater()
  {
    QMetaObject::invokeMethod(this, [this] { place(); }, Qt::QueuedConnection);
  }
  void place() { setPos(PortsBlock::place(m_processes, m_inputs, m_context)); }

  const PortsBlock::Processes& m_processes;
  const Process::Context& m_context;
  QPointer<PortsModel> m_node;
  bool m_inputs{};
};
}

score::EmptyRectItem* EmptyPortsFactory::make(
    const IdentifiedObjectAbstract& host, bool inputs, const Process::Context& ctx,
    QGraphicsItem* nodes) const
{
  const auto processes = processesOf(host);
  if(!processes || portsNode(*processes, inputs))
    return nullptr;
  // The interval of a clip, not one in a scenario
  if(!qobject_cast<const Model*>(&host)
     && (!host.parent() || qobject_cast<const Process::ProcessModel*>(host.parent())))
    return nullptr;
  for(auto p = &static_cast<const QObject&>(host); p; p = p->parent())
    if(const auto proc = qobject_cast<const Process::ProcessModel*>(p))
      return dynamic_cast<const Dataflow::UserPortList*>(proc->userPorts())
                 ? new EmptyPorts{
                       *processes, const_cast<IdentifiedObjectAbstract&>(host), inputs,
                       ctx, nodes}
                 : nullptr;
  return nullptr;
}

//! One row under the last port, on the column of their circles.
static void placeNewPort(
    const QGraphicsItem& item, const QGraphicsItem& footer, NewPortItem& add,
    const PortsModel& block)
{
  const Dataflow::PortItem* last{};
  double bottom = 0.;
  const auto find = [&](const auto& self, const QGraphicsItem& in) -> void {
    for(const auto child : in.childItems())
    {
      if(child->type() != Dataflow::PortItem::Type)
      {
        self(self, *child);
        continue;
      }
      const auto port = static_cast<const Dataflow::PortItem*>(child);
      const double y = port->mapToItem(&item, port->portCenter()).y();
      if(port->port().parent() == &block && (!last || y > bottom))
      {
        last = port;
        bottom = y;
      }
    }
  };
  find(find, item);
  if(!last)
    return;
  const double row = last->parentItem()->boundingRect().height();
  add.setPos(
      last->mapToItem(&footer, last->portCenter()) + QPointF{0., row}
      - add.boundingRect().center());
}

score::ResizeableItem* PortsLayerFactory::makeItem(
    const Process::ProcessModel& proc, const Process::Context& ctx,
    QGraphicsItem* parent) const
{
  const auto& block = safe_cast<const PortsModel&>(proc);
  if(!portsOf(block))
    return EffectLayerFactory_Base::makeItem(proc, ctx, parent);

  auto item = new Process::DefaultEffectItem{false, proc, ctx, parent};
  auto footer = new score::EmptyRectItem{item};
  footer->setRect({0., 0., NewPortItem::size, NewPortItem::size + 4.});
  auto add = new NewPortItem{block, ctx, footer};
  QObject::connect(
      item, &score::ResizeableItem::sizeChanged, footer, [item, footer, add, &block] {
    placeNewPort(*item, *footer, *add, block);
  });
  item->setFooter(*footer);
  return item;
}
}
