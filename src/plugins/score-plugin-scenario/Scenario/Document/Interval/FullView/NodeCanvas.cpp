#include "NodeCanvas.hpp"

#include "NodeBlock.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/NodeDiagram.hpp>
#include <Scenario/Document/Interval/NodeLayout.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMenu>
#include <QPointer>

#include <cmath>

namespace Scenario
{
constexpr double g_zoom_base = 1.2;
// g_zoom_base is used as a logarithm base (std::log(g_zoom_base) as a
// denominator); it must be strictly greater than 1, otherwise the division
// would yield NaN / a division by zero.
static_assert(g_zoom_base > 1.0);

static double clampedZoomLevel(double level) noexcept
{
  static const double min = std::log(NodeCanvas::min_zoom) / std::log(g_zoom_base);
  return std::clamp(level, min, 5.0);
}

NodeCanvas::NodeCanvas(
    QGraphicsItem& canvas, QGraphicsItem& container, const Process::Context& ctx)
    : m_canvas{canvas}
    , m_container{container}
    , m_canvasContext{ctx}
{
}

NodeCanvas::~NodeCanvas() = default;
NodeBlockFactory::~NodeBlockFactory() = default;
NodeBlockFactoryList::~NodeBlockFactoryList() = default;

void NodeCanvas::updateBlocks()
{
  for(const bool inputs : {true, false})
  {
    auto& block = m_blocks[inputs ? 0 : 1];
    // Its own menu may be what adds the port
    if(block)
    {
      block->setVisible(false);
      block->deleteLater();
      block = nullptr;
    }
    if(showsAllNodes())
      for(const auto& fac : m_canvasContext.app.interfaces<NodeBlockFactoryList>())
        if(!block)
          block = fac.make(nodesParent(), inputs, m_canvasContext, &m_container);
  }
}

bool NodeCanvas::hasBlocks() const noexcept
{
  return m_blocks[0] || m_blocks[1];
}

void NodeCanvas::zoomPlus()
{
  auto newLevel = m_zoomLevel + 1.0;
  if(newLevel <= 0.5 && newLevel >= -0.5)
    newLevel = 0.;
  zoomTo(newLevel);
}

void NodeCanvas::zoomMinus()
{
  auto newLevel = m_zoomLevel - 1.0;
  if(newLevel <= 0.5 && newLevel >= -0.5)
    newLevel = 0.;
  zoomTo(newLevel);
}

QPointF NodeCanvas::pastePosition(QPointF scenePos) const
{
  const QPointF p = m_canvas.mapFromScene(scenePos);
  return m_container.mapFromParent(visibleRect().contains(p) ? p : viewportCenter());
}

QPointF NodeCanvas::viewCenter() const
{
  return m_container.mapFromParent(viewportCenter());
}

void NodeCanvas::placeContainer(QPointF center)
{
  center = inSight(center);
  // No rotation: mapToParent(p) == pos() + zoom() * p
  m_container.setPos(viewportCenter() - center * zoom());
}

QRectF NodeCanvas::shownRect() const
{
  const QRectF all = canvasRect();
  auto v = getView(m_canvas);
  if(!v)
    return all;
  // Without the view's scroll bars, which NodalIntervalView::visibleRect()
  // counts in: the stored nodal centers are relative to that
  const QRect vp = v->viewport()->rect();
  return m_canvas.mapRectFromScene(v->mapToScene(vp).boundingRect()).intersected(all);
}

QPointF NodeCanvas::shownCenter() const
{
  return (viewportCenter() - m_container.pos()) / zoom();
}

double NodeCanvas::zoom() const noexcept
{
  return m_container.transform().m11();
}

void NodeCanvas::setZoom(double z)
{
  m_container.setTransform(QTransform::fromScale(z, z));
  m_zoomLevel = std::log(z) / std::log(g_zoom_base);
}

void NodeCanvas::recenter()
{
  fitNodes(0.01);
}

void NodeCanvas::fitNodes(double least)
{
  QRectF room = canvasRect();
  // Only a part of a long slot is in sight
  if(const QRectF shown = shownRect(); shown.width() > 0.)
    room.setWidth(shown.width());
  room.setWidth(std::max(room.width() - toolsWidth(), room.width() / 2.));
  const QRectF nodes = enclosingRect();
  setZoom(std::clamp(
      std::min(room.width() / nodes.width(), room.height() / nodes.height()), least, 1.0));
  QPointF center = nodes.center();
  if(const double w = room.width() / zoom(); w < nodes.width())
    center.setX(nodes.left() + w / 2.);
  if(const double h = room.height() / zoom(); h < nodes.height())
    center.setY(nodes.top() + h / 2.);
  placeContainer(center);
  viewportChanged();
}

void NodeCanvas::rescale()
{
  userMoved();
  const QPointF center = shownCenter();
  setZoom(1.0);
  placeContainer(center);
  viewportChanged();
}

void NodeCanvas::panBy(QPointF delta)
{
  userMoved();
  m_container.setPos(m_container.pos() + delta);
  viewportChanged();
}

void NodeCanvas::zoomTo(double level)
{
  userMoved();
  applyZoomLevel(level, shownRect().center());
}

void NodeCanvas::zoomAround(QPointF anchor, double steps)
{
  userMoved();
  applyZoomLevel(m_zoomLevel + steps, anchor);
}

void NodeCanvas::applyZoomLevel(double level, QPointF anchor)
{
  level = clampedZoomLevel(level);
  if(level == m_zoomLevel)
    return;
  const QPointF localAnchor = m_container.mapFromParent(anchor);
  setZoom(std::pow(g_zoom_base, level));
  m_zoomLevel = level;
  m_container.setPos(
      m_container.pos() + (anchor - m_container.mapToParent(localAnchor)));
  viewportChanged();
}

QRectF NodeCanvas::enclosingRect() const noexcept
{
  if(nodeItems().empty() && !hasBlocks())
    return QRectF{-100., -100., 200., 200.};
  // 5 % of margin on each side, so that the center is the nodes' center.
  const QRectF r = nodesRect();
  const double w = r.width(), h = r.height();
  return r.adjusted(-0.05 * w, -0.05 * h, 0.05 * w, 0.05 * h);
}

QRectF NodeCanvas::nodesRect() const noexcept
{
  if(nodeItems().empty() && !hasBlocks())
    return {};
  double x0{std::numeric_limits<double>::max()}, y0{x0},
      x1{std::numeric_limits<double>::lowest()}, y1{x1};

  const auto add = [&](const QGraphicsItem* item) {
    // What the node draws, in canvas coordinates: its bounding rect does not
    // start at its position (the title bar is above it, the inlets left of it).
    const auto r = item->mapRectToParent(item->boundingRect());
    x0 = std::min(x0, r.left());
    y0 = std::min(y0, r.top());
    x1 = std::max(x1, r.right());
    y1 = std::max(y1, r.bottom());
  };
  for(const QGraphicsItem* item : nodeItems())
    add(item);
  for(const auto& block : m_blocks)
    if(block)
      add(block);

  return {x0, y0, x1 - x0, y1 - y0};
}

Process::NodeItem* NodeCanvas::nodeAt(QPointF scenePos) const
{
  if(!m_canvas.scene())
    return nullptr;
  // The topmost: the one the click is on
  for(QGraphicsItem* item : m_canvas.scene()->items(scenePos))
    if(item->type() == Process::NodeItem::Type)
      if(auto node = static_cast<Process::NodeItem*>(item); ossia::contains(nodeItems(), node))
        return node;
  return nullptr;
}

const Process::Cable* NodeCanvas::cableAt(QPointF scenePos) const
{
  if(!m_canvas.scene())
    return nullptr;
  for(QGraphicsItem* item : m_canvas.scene()->items(scenePos))
  {
    if(item->type() == Process::NodeItem::Type)
      return nullptr; // a node over the cable takes the click
    if(item->type() == Dataflow::CableItem::Type)
    {
      auto& cable = static_cast<Dataflow::CableItem*>(item)->model();
      auto* src = cable.source().try_find(m_canvasContext);
      auto* snk = cable.sink().try_find(m_canvasContext);
      if(src && snk && holdsCable(*src, *snk))
        return &cable;
    }
  }
  return nullptr;
}

void NodeCanvas::openCablePicker(const Process::Cable& cable)
{
  QPointer<QObject> self = &canvasObject();
  QPointer<const Process::Cable> target = &cable;
  Library::PickerOptions options;
  if(auto src = cable.source().try_find(m_canvasContext))
    options.ports = Library::PortFilter{src->type(), true};
  pickProcess(
      m_canvasContext.app, Process::ProcessFlags::SupportsTemporal,
      [this, self, target](const Library::PickedProcess& p) {
    if(!self || !target)
      return;
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        m_canvasContext.document);
    if(p.preset)
      Scenario::loadPresetInCable(m_canvasContext, doc, *p.preset, *target);
    else
      Scenario::createProcessInCable(
          m_canvasContext, doc, Process::ProcessData{p.key, p.name, p.customData}, {},
          {}, *target);
  }, std::move(options));
}

void NodeCanvas::openReplacePicker(const Process::NodeItem& node)
{
  QPointer<QObject> self = &canvasObject();
  QPointer<const Process::NodeItem> target = &node;
  Library::PickerOptions options;
  options.action = QObject::tr("Replace %1").arg(node.model().metadata().getName());
  // What takes its place gets the cables and address of its main input and
  // output (DropOnNode::linkNewProcess): it needs ports of their kinds, as Tab
  // on one of them would offer.
  {
    const auto& proc = node.model();
    const auto require = [&](const Process::Port* p, bool inlet) {
      if(!p || qobject_cast<const Process::ControlInlet*>(p))
        return;
      if(p->cables().empty() && p->address() == State::AddressAccessor{})
        return;
      options.requiredPorts.push_back({p->type(), inlet, true});
    };
    if(!proc.inlets().empty())
      require(proc.inlets().front(), true);
    if(!proc.outlets().empty())
      require(proc.outlets().front(), false);
  }
  pickProcess(
      m_canvasContext.app, Process::ProcessFlags::SupportsTemporal,
      [this, self, target](const Library::PickedProcess& p) {
    if(!self || !target)
      return;
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        m_canvasContext.document);
    Scenario::DropOnNode replace{*target, doc, m_canvasContext};
    if(!replace.prepare())
      return;
    if(p.preset)
      replace.createPreset(*p.preset);
    else
      replace.createProcess({Process::ProcessData{p.key, p.name, p.customData}, {}, {}});
  }, std::move(options));
}

std::vector<NodeLink> NodeCanvas::links() const
{
  std::vector<const Process::ProcessModel*> nodes;
  nodes.reserve(nodeItems().size());
  for(const auto* item : nodeItems())
    nodes.push_back(&item->model());
  return linksBetween(nodes, nodesParent(), m_canvasContext);
}

NodeGeometry NodeCanvas::nodeGeometry() const
{
  auto items
      = std::make_shared<ossia::hash_map<const Process::ProcessModel*, Process::NodeItem*>>();
  for(auto* item : nodeItems())
    (*items)[&item->model()] = item;

  NodeGeometry g;
  g.bounds = [items](const Process::ProcessModel& p) -> std::optional<QRectF> {
    if(auto it = items->find(&p); it != items->end())
      return static_cast<const QGraphicsItem*>(it->second)->boundingRect();
    return std::nullopt;
  };
  g.portY = [items](const Process::Port& port) -> std::optional<double> {
    for(const QObject* obj = port.parent(); obj; obj = obj->parent())
    {
      auto* proc = qobject_cast<const Process::ProcessModel*>(obj);
      if(!proc)
        continue;
      auto it = items->find(proc);
      if(it == items->end())
        continue;
      auto* item = it->second;
      for(const auto* ports : {&item->inletItems(), &item->outletItems()})
        for(auto* p : *ports)
          if(&p->port() == &port)
            return item->mapFromItem(p, p->boundingRect().center()).y();
      return std::nullopt;
    }
    return std::nullopt;
  };
  return g;
}

void NodeCanvas::addCableEntries(QMenu& menu, const Process::Cable& cable)
{
  QPointer<QObject> self = &canvasObject();
  QPointer<const Process::Cable> target = &cable;
  auto add = new QAction{QObject::tr("Add process in the cable"), &menu};
  QObject::connect(add, &QAction::triggered, self, [this, self, target] {
    if(self && target)
      openCablePicker(*target);
  });
  menu.insertAction(menu.actions().front(), add);

  // What it carries is its source's: what plug-ins add to that outlet's menu
  // (e.g. recording it)
  if(auto* src = cable.source().try_find(m_canvasContext))
    for(auto& fac :
        m_canvasContext.app.interfaces<Process::PortContextMenuFactoryList>())
      fac.setupMenu(menu, *src, m_canvasContext);
}

void NodeCanvas::addLayoutEntries(QMenu& menu)
{
  // All of the nodes, those shown in a slot, or the selected
  const bool all = showsAllNodes();
  std::vector<const Process::ProcessModel*> shown, selected;
  if(!all)
    for(auto* item : nodeItems())
      shown.push_back(&item->model());
  for(auto* p : filterSelectionByType<Process::ProcessModel>(
          m_canvasContext.selectionStack.currentSelection()))
    if(p->parent() == &nodesParent() && (all || ossia::contains(shown, p)))
      selected.push_back(p);

  QPointer<QObject> self = &canvasObject();
  menu.addSeparator();
  if(all || !shown.empty())
    QObject::connect(
        menu.addAction(QObject::tr("Recenter")), &QAction::triggered, self,
        [this, self] {
      if(self)
        recenter();
    });
  if(all || !shown.empty())
    QObject::connect(
        menu.addAction(QObject::tr("Auto-layout")), &QAction::triggered, self,
        [this, self, shown, all] {
      if(!self)
        return;
      autoLayoutNodes(nodesParent(), shown, m_canvasContext, nodeGeometry());
      if(self && all)
        recenter();
    });
  if(selected.size() > 1)
    QObject::connect(
        menu.addAction(QObject::tr("Auto-layout selection")), &QAction::triggered, self,
        [this, self, selected] {
      if(self)
        autoLayoutNodes(nodesParent(), selected, m_canvasContext, nodeGeometry());
    });
}

void NodeCanvas::openContextMenu(QPointF scenePos, QPoint screenPos)
{
  // What can be added where the menu opens
  const QPointF nodePos = m_container.mapFromScene(scenePos);
  QPointer<QObject> self = &canvasObject();
  QMenu menu;
  QObject::connect(
      menu.addAction(QObject::tr("Add process")), &QAction::triggered, self,
      [this, self, nodePos] {
    if(self)
      openProcessPicker(nodePos);
  });
  auto snippets = menu.addMenu(QObject::tr("Add snippet"));
  fillSnippetsMenu(*snippets, [this, self, nodePos](const QString& path) {
    if(self)
      insertSnippet(nodePos, path);
  });

  // On a cable: a process in it, as dropped on it
  auto cable = cableAt(scenePos);
  if(cable)
  {
    score::SelectionDispatcher{m_canvasContext.selectionStack}.select(*cable);
    addCableEntries(menu, *cable);
  }

  // On a node: whether it runs, what a process or preset dropped on it does
  auto node = nodeAt(scenePos);
  if(node && !Process::ownedByHost(node->model()))
  {
    menu.addSeparator();
    Process::fillNodeStateMenu(
        menu, node->model(), m_canvasContext, Process::NodeStateTarget::Selection);
    menu.addSeparator();
    QPointer<Process::NodeItem> target = node;
    QObject::connect(
        menu.addAction(QObject::tr("Replace")), &QAction::triggered, self,
        [this, self, target] {
      if(self && target)
        openReplacePicker(*target);
    });
  }

  // What plug-ins do in this box (record into it, ...): on its background
  // only, a cable or a node has its own entries
  if(!cable && !node)
  {
    const auto& facs
        = m_canvasContext.app.interfaces<Process::NodalViewMenuFactoryList>();
    if(facs.begin() != facs.end())
      menu.addSeparator();
    for(auto& fac : facs)
      fac.setupMenu(
          menu, const_cast<IdentifiedObjectAbstract&>(nodesParent()), nodePos,
          m_canvasContext);
  }

  // The nodes selected, with the cables between them.
  if(ossia::any_of(
         m_canvasContext.selectionStack.currentSelection(), [this](const auto& obj) {
    auto proc = qobject_cast<const Process::ProcessModel*>(obj.data());
    return proc && proc->parent() == &nodesParent() && !Process::ownedByHost(*proc);
  }))
  {
    menu.addSeparator();
    QObject::connect(
        menu.addAction(QObject::tr("Save selection as snippet")), &QAction::triggered,
        self, [this, self] {
      if(self)
        saveSelectionAsSnippet(m_canvasContext, QApplication::activeWindow());
    });
  }

  addLayoutEntries(menu);
  menu.exec(screenPos);
}
}
