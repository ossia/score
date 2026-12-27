#include "HostLayer.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/PresetDrop.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/EmptyPlace.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <Dataflow/HostedNodes.hpp>
#include <Effect/EffectLayer.hpp>

#include <score/graphics/FirstUserInput.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/graphics/ZoomItem.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QGraphicsRectItem>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QGraphicsView>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataflow::HostView)

namespace Dataflow
{
namespace
{
//! Holds the nodes, so that panning moves them all.
class HostContent final : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;
  QRectF boundingRect() const override { return {}; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }
};
}

HostView::HostView(QGraphicsItem* parent)
    : LayerView{parent}
{
  setFlag(ItemClipsChildrenToShape);
  m_clip = new score::EmptyRectItem{this};
  m_content = new HostContent{m_clip};

  m_selectionRect = new QGraphicsRectItem(this);
  m_selectionRect->setZValue(1000.);
  m_selectionRect->setAcceptedMouseButtons(Qt::NoButton);
  m_selectionRect->setVisible(false);

  auto& skin = score::Skin::instance();
  con(skin, &score::Skin::changed, this, &HostView::updateSelectionRectStyle);
  updateSelectionRectStyle();
}

HostView::~HostView() { }

void HostView::setContentRect(QRectF r)
{
  m_clip->setFlag(ItemClipsChildrenToShape);
  m_clip->setRect(r);
}

QRectF HostView::contentRect() const
{
  return m_clip->flags() & ItemClipsChildrenToShape ? m_clip->rect() : boundingRect();
}

void HostView::updateSelectionRectStyle()
{
  const QColor selColor = score::Skin::instance().Light.color();
  QColor selFill = selColor;
  selFill.setAlpha(40);

  m_selectionRect->setPen(QPen{selColor, 1, Qt::DashLine, Qt::SquareCap, Qt::BevelJoin});
  m_selectionRect->setBrush(selFill);
}

void HostView::paint_impl(QPainter*) const { }

void HostView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && (event->modifiers() & Qt::ControlModifier))
  {
    m_rubberBanding = true;
    m_rubberBandOrigin = event->pos();
    m_rubberBandRect = QRectF{m_rubberBandOrigin, m_rubberBandOrigin};
    m_selectionRect->setVisible(true);
    m_selectionRect->setRect(QRectF{});
    event->accept();
  }
  else
  {
    if(m_pannable
       && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton))
    {
      m_panning = true;
      m_panOrigin = event->pos();
    }
    LayerView::mousePressEvent(event);
  }
}

void HostView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(m_rubberBanding && (event->buttons() & Qt::LeftButton))
  {
    m_rubberBandRect = QRectF{m_rubberBandOrigin, event->pos()}.normalized();
    m_selectionRect->setRect(m_rubberBandRect);
    event->accept();
  }
  else if(m_panning && (event->buttons() & (Qt::LeftButton | Qt::MiddleButton)))
  {
    panned(event->pos() - m_panOrigin);
    m_panOrigin = event->pos();
    event->accept();
  }
  else
  {
    LayerView::mouseMoveEvent(event);
  }
}

void HostView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_panning = false;
  if(event->button() == Qt::LeftButton && m_rubberBanding)
  {
    m_rubberBanding = false;
    m_selectionRect->setVisible(false);
    m_selectionRect->setRect(QRectF{});
    const bool cumulation = event->modifiers() & Qt::ControlModifier;
    areaSelectRequested(m_rubberBandRect, cumulation);
    m_rubberBandRect = {};
    event->accept();
  }
  else
  {
    LayerView::mouseReleaseEvent(event);
  }
}

void HostView::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  // Nodes take their own double clicks: this one is on the background
  if(event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier)
  {
    event->ignore();
    return;
  }
  event->accept();
  doubleClicked(m_content->mapFromParent(event->pos()));
}

void HostView::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  if(!m_pannable)
  {
    LayerView::contextMenuEvent(event);
    return;
  }
  event->accept();
  canvasMenuRequested(event->scenePos(), event->screenPos());
}

void HostView::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  if(!m_pannable || event->delta() == 0)
  {
    event->ignore();
    return;
  }
  event->accept();
  wheelZoomed(event->pos(), event->delta() / 120.);
}

void HostView::dragEnterEvent(QGraphicsSceneDragDropEvent*) { }
void HostView::dragLeaveEvent(QGraphicsSceneDragDropEvent*) { }
void HostView::dragMoveEvent(QGraphicsSceneDragDropEvent*) { }

void HostView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(m_content->mapFromParent(event->pos()), *event->mimeData());
}

HostPresenter* HostView::presenter() const noexcept
{
  return static_cast<HostPresenter*>(m_presenter.data());
}

void HostView::setPresenter(HostPresenter* p)
{
  m_presenter = p;
}

HostPresenter::HostPresenter(
    const Process::ProcessModel& host, HostView* view, const Process::Context& ctx,
    QObject* parent)
    : Process::LayerPresenter{host, view, ctx, parent}
    , NodeCanvas{*view, *view->content(), ctx}
    , m_host{host}
    , m_view{view}
{
  m_nodes = new HostedNodes{host, ctx, view->content(), this};

  view->setPresenter(this);
  connect(view, &HostView::dropReceived, this, &HostPresenter::on_drop);
  connect(view, &HostView::areaSelectRequested, this, &HostPresenter::on_areaSelect);
  connect(view, &HostView::doubleClicked, this, &HostPresenter::openProcessPicker);
  connect(view, &HostView::panned, this, [this](QPointF delta) { panBy(delta); });
  connect(view, &HostView::wheelZoomed, this, [this](QPointF pos, double steps) {
    zoomAround(pos, steps);
  });
  connect(
      view, &HostView::canvasMenuRequested, this,
      [this](QPointF scenePos, QPoint screenPos) {
    openContextMenu(scenePos, screenPos);
  });
}

HostPresenter::~HostPresenter() { }

void HostPresenter::setWidth(qreal val, qreal)
{
  m_view->setWidth(val);
  m_nodes->setParentDuration(m_host.duration());
  layoutOwnPorts();
}

void HostPresenter::setHeight(qreal val)
{
  m_view->setHeight(val);
  layoutOwnPorts();
}

void HostPresenter::putToFront()
{
  m_view->setOpacity(1);
}

void HostPresenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void HostPresenter::on_zoomRatioChanged(ZoomRatio)
{
  m_nodes->setParentDuration(m_host.duration());
}

void HostPresenter::parentGeometryChanged() { }

const std::vector<Process::NodeItem*>& HostPresenter::nodeItems() const noexcept
{
  return m_nodes->nodes();
}

const IdentifiedObjectAbstract& HostPresenter::nodesParent() const noexcept
{
  return m_host;
}

bool HostPresenter::holdsCable(
    const Process::Port& src, const Process::Port& snk) const
{
  const auto from = Process::parentProcess(&src);
  const auto to = Process::parentProcess(&snk);
  return from && to && from->parent() == &m_host && to->parent() == &m_host;
}

void HostPresenter::insertSnippet(QPointF nodePos, const QString& path)
{
  Scenario::insertSnippetInHost(context().context, m_host, nodePos, path);
}

QRectF HostPresenter::canvasRect() const
{
  const QRectF r = m_view->contentRect();
  if(!m_zoomItem || !m_zoomItem->isVisibleTo(m_view))
    return r;
  // Right of its buttons
  return r.adjusted(std::min(m_zoomItem->reach(), r.width()), 0., 0., 0.);
}

QPointF HostPresenter::viewportCenter() const
{
  return canvasRect().center();
}

void HostPresenter::setZoomControlsVisible(bool visible)
{
  if(!m_zoomItem)
    return;
  m_zoomItem->setVisible(visible);
  placeNodes();
}

bool HostPresenter::chains() const noexcept
{
  const auto host = Process::asHost(&m_host);
  return host && !host->chainedSignals().empty();
}

void HostPresenter::userMoved()
{
  m_followNodes = false;
}

void HostPresenter::viewportChanged()
{
  m_center = shownCenter();
}

void HostPresenter::placeZoomControls()
{
  QRectF shown = m_view->boundingRect();
  if(auto v = getView(*m_view))
    shown = m_view->mapRectFromScene(
        v->mapToScene(v->viewport()->rect()).boundingRect());
  m_zoomItem->keepIn(m_view->contentRect(), shown);
}

void HostPresenter::updateEmptyPlace()
{
  if(!m_emptyPlace)
    return;
  m_emptyPlace->setVisible(nodeItems().empty());
  m_emptyPlace->setRect(canvasRect());
}

void HostPresenter::placeNodes()
{
  updateEmptyPlace();
  if(!m_alone || canvasRect().isEmpty())
    return;
  // A chain is read from its start: smaller, nothing of it could be
  if(m_followNodes)
    fitNodes(chains() ? 0.4 : 0.01);
  else
    placeContainer(m_center);
}

void HostPresenter::placeNodesLater()
{
  // Once a command that adds a child has placed the others
  if(!std::exchange(m_placing, true))
    QTimer::singleShot(0, this, [this] {
      m_placing = false;
      if(m_followNodes)
        placeNodes();
    });
}

void HostPresenter::setAlone()
{
  m_view->setPannable(true);
  if(m_alone)
    return;
  m_alone = true;

  auto& host = const_cast<Process::ProcessModel&>(m_host);
  const auto& ctx = context().context;
  qreal x = 6.;
  for(auto button :
      {Process::makeScriptButton(host, ctx, this, m_view),
       Process::makeExternalUIButton(host, ctx, this, m_view)})
  {
    if(!button)
      continue;
    button->setPos(x, 6.);
    button->setZValue(20.);
    x += Process::headerIconPitch;
    m_buttonsWidth = x;
  }

  for(auto sig :
      {&Process::ProcessModel::inletsChanged, &Process::ProcessModel::outletsChanged})
    con(m_host, sig, this, &HostPresenter::resetOwnPorts);
  for(auto sig :
      {&Process::ProcessModel::controlAdded, &Process::ProcessModel::controlOutletAdded})
    con(m_host, sig, this, &HostPresenter::resetOwnPorts);
  for(auto sig :
      {&Process::ProcessModel::controlRemoved,
       &Process::ProcessModel::controlOutletRemoved})
    con(m_host, sig, this, &HostPresenter::resetOwnPorts);

  m_zoomItem = new score::ZoomItem{m_view};
  m_zoomItem->setZValue(20.);
  connect(m_zoomItem, &score::ZoomItem::zoom, this, [this] { zoomPlus(); });
  connect(m_zoomItem, &score::ZoomItem::dezoom, this, [this] { zoomMinus(); });
  connect(m_zoomItem, &score::ZoomItem::recenter, this, [this] {
    userMoved();
    recenter();
  });
  connect(m_zoomItem, &score::ZoomItem::rescale, this, [this] { rescale(); });

  if(auto v = getView(*m_view))
    m_emptyPlace = new Scenario::EmptyPlace{
        *v, [this](const QMimeData& mime) { return canDrop(mime); },
        [this](QPointF at) { openProcessPicker(m_view->content()->mapFromScene(at)); },
        m_view};

  resetOwnPorts();
  updateBlocks();
  // Once the nodes are made or gone
  const auto blocks = [this] {
    QMetaObject::invokeMethod(this, [this] {
      updateBlocks();
      placeNodesLater();
    }, Qt::QueuedConnection);
  };
  for(auto sig :
      {&Process::ProcessModel::inletsChanged, &Process::ProcessModel::outletsChanged})
    con(m_host, sig, this, blocks);

  m_nodes->onGeometryChanged = [this] {
    updateEmptyPlace();
    placeNodesLater();
  };
  if(auto v = qobject_cast<Scenario::ProcessGraphicsView*>(getView(*m_view)))
    connect(
        v, &Scenario::ProcessGraphicsView::visibleRectChanged, this,
        &HostPresenter::placeZoomControls);
  if(auto v = getView(*m_view); v && !chains())
    new score::FirstUserInput{v->viewport(), this, [this] { userMoved(); }};
}

void HostPresenter::resetOwnPorts()
{
  if(!m_alone)
    return;
  for(auto* ports : {&m_inlets, &m_outlets})
  {
    for(auto& p : *ports)
    {
      delete p.item;
      delete p.label;
    }
    ports->clear();
  }

  const auto& ctx = context().context;
  auto& factories = ctx.app.interfaces<Process::PortFactoryList>();
  auto& skin = score::Skin::instance();
  const auto host = Process::asHost(&m_host);
  auto add = [&](auto& port, std::vector<OwnPort>& to) {
    if(port.displayHandledExplicitly)
      return;
    // A child has it already; the others of a chain have nothing through them.
    if(host && (!host->usesOwnPorts() || host->innerPort(port)))
      return;
    auto fact = factories.get(port.concreteKey());
    if(!fact)
      return;
    auto item = fact->makePortItem(port, ctx, m_view, this);
    if(!item)
      return;
    item->setZValue(20.);
    auto label = new score::SimpleTextItem{skin.Light.main, m_view};
    label->setFont(skin.Medium8Pt);
    label->setText(port.visualName());
    label->setZValue(20.);
    to.push_back({item, label});
  };
  for(auto port : m_host.inlets())
    add(*port, m_inlets);
  for(auto port : m_host.outlets())
    add(*port, m_outlets);
  layoutOwnPorts();
}

void HostPresenter::layoutOwnPorts()
{
  if(!m_alone)
    return;
  constexpr qreal margin = 8., top = 28., spacing = 16., gap = 6.;
  // The nodes are between the names, not under them
  constexpr qreal widest = 160.;

  // Each in a strip along an edge: the circle against the edge, and the name
  // beside it, centred on it.
  const auto layout = [&](std::vector<OwnPort>& ports, bool left) -> qreal {
    qreal width = 0.;
    qreal y = top;
    for(auto& [item, label] : ports)
    {
      const QRectF circle = item->drawnRect();
      label->setMaximumWidth(widest - margin - circle.width() - 2. * gap);
      const QRectF text = label->boundingRect();
      const qreal x = left ? margin - circle.left()
                           : m_view->width() - margin - circle.right();
      item->setPos(x, y - circle.center().y());
      label->setPos(
          left ? margin + circle.width() + gap - text.left()
               : m_view->width() - margin - circle.width() - gap - text.right(),
          std::round(y - text.center().y()));
      width = std::max(width, margin + circle.width() + text.width() + 2. * gap);
      y += spacing;
    }
    return width;
  };
  const qreal left = std::max(layout(m_inlets, true), m_buttonsWidth);
  const qreal right = layout(m_outlets, false);
  m_view->setContentRect(
      {left, 0., std::max(0., m_view->width() - left - right), m_view->height()});
  placeZoomControls();
  placeNodes();
}

void HostPresenter::addChild(
    const UuidKey<Process::ProcessModel>& key, const QString& data, QPointF pos,
    const Process::Preset* preset, const QString& pickedName)
{
  Scenario::addChildProcess(
      context().context, m_host, key, data, pos, preset, pickedName);
}

bool HostPresenter::canDrop(const QMimeData& mime) const
{
  const auto& ctx = context().context;
  if(!Process::asHost(&m_host))
    return false;
  if(mime.hasFormat(score::mime::layerdata()))
  {
    auto json = readJson(mime.data(score::mime::layerdata()));
    if(Scenario::draggedCopy(json))
      return true;
    if(const auto proc = Scenario::draggedFromHere(json, ctx))
      return proc->parent() == &m_host
             || Scenario::Command::ReparentProcess::canMove(*proc, m_host);
    return Scenario::draggedAsCopy(json).IsObject();
  }
  return mime.hasFormat(score::mime::processdata())
         || mime.hasFormat(score::mime::processpreset())
         || !Scenario::draggedSnippet(mime).isEmpty()
         || ctx.app.interfaces<Process::ProcessDropHandlerList>().canDrop(mime, ctx);
}

static void pasteChildren(
    const score::DocumentContext& ctx, rapidjson::Value& copy,
    const Process::ProcessModel& host, QPointF pos)
{
  Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
  const auto paste = new Scenario::Command::PasteChildProcesses{copy, host, pos};
  const auto ids = paste->processIds();
  m.submit(paste);
  const auto& children = Process::asHost(&host)->childProcesses();
  std::vector<const Process::ProcessModel*> added;
  added.reserve(ids.size());
  for(const auto& id : ids)
    if(const auto it = children.find(id); it != children.end())
      added.push_back(&*it);
  Scenario::clearPortNodes(m, children, added, ctx);
  m.commit();
}

void HostPresenter::on_drop(const QPointF& dropPos, const QMimeData& mime)
{
  QPointF pos = dropPos;
  // What is dropped stays under the mouse
  if(!chains())
    userMoved();
  const auto& ctx = context().context;
  auto host = Process::asHost(&m_host);
  if(!host)
    return;
  if(mime.hasFormat(score::mime::layerdata()))
  {
    auto json = readJson(mime.data(score::mime::layerdata()));
    CommandDispatcher<> d{ctx.commandStack};
    if(auto copy = Scenario::draggedCopy(json))
    {
      // A preset button's drag: copies of the processes and their cables.
      pasteChildren(ctx, *copy, m_host, pos);
    }
    else if(auto proc = Scenario::draggedFromHere(json, ctx))
    {
      // A node keeps the point it was held by under the cursor.
      if(json.HasMember("GrabX") && json.HasMember("GrabY") && json["GrabX"].IsNumber()
         && json["GrabY"].IsNumber())
        pos -= QPointF{json["GrabX"].GetDouble(), json["GrabY"].GetDouble()};
      // A slot or a node of this document: it moves here. The move can remove
      // the slot this layer is in, and this layer with it: it happens once the
      // drop is over.
      if(proc->parent() == &m_host)
      {
        // Out of its view and back: it moves where it was dropped.
        d.submit(new Process::MoveNodes{{proc}, pos - proc->position()});
      }
      else if(Scenario::Command::ReparentProcess::canMove(*proc, m_host))
      {
        QTimer::singleShot(
            0, &ctx.document,
            [&ctx, from = QPointer<const Process::ProcessModel>{proc},
             to = QPointer<const Process::ProcessModel>{&m_host}, pos,
             slot = Scenario::isSlotDrag(mime)] {
          if(!from || !to || !Scenario::Command::ReparentProcess::canMove(*from, *to))
            return;
          Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
          auto itv = qobject_cast<const Scenario::IntervalModel*>(from->parent());
          m.submit(new Scenario::Command::ReparentProcess{*from, *to, pos});
          if(itv && slot)
            Scenario::removeEmptiedBox(m, *itv);
          m.commit();
          ctx.selectionStack.pushNewSelection(
              {const_cast<Process::ProcessModel*>(from.data())});
        });
      }
    }
    else if(auto copy = Scenario::draggedAsCopy(json); copy.IsObject())
    {
      // From another document: pasted, with the cables inside it.
      pasteChildren(ctx, copy, m_host, pos);
    }
  }
  else if(mime.hasFormat(score::mime::processdata()))
  {
    Mime<Process::ProcessData>::Deserializer des{mime};
    Process::ProcessData p = des.deserialize();

    addChild(p.key, p.customData, pos);
  }
  else if(mime.hasFormat(score::mime::processpreset()))
  {
    if(const auto preset = Process::Preset::fromJson(
           ctx.app.interfaces<Process::ProcessFactoryList>(),
           mime.data(score::mime::processpreset())))
    {
      if(preset->key.key == m_host.concreteKey())
      {
        const QPointer self{this};
        const auto drop = Scenario::chooseSameKindDrop(
            {Scenario::SameKindDrop::AddInside, Scenario::SameKindDrop::ReplaceContent});
        if(!self || !drop)
          return;
        if(drop == Scenario::SameKindDrop::ReplaceContent)
        {
          Process::loadPreset(m_host, *preset, ctx);
          return;
        }
      }
      addChild(preset->key.key, preset->key.effect, pos, preset.get());
    }
  }
  else if(const auto snippet = Scenario::draggedSnippet(mime); !snippet.isEmpty())
  {
    Scenario::dropSnippetInHost(ctx, m_host, pos, snippet);
  }
  else
  {
    const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
    // The menu runs its own event loop: this layer can go away meanwhile
    const QPointer self{this};
    if(auto res = handlers.getDrop(mime, ctx, Process::dropChooserMenu(ctx));
       self && !res.empty())
    {
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
      score::Dispatcher_T disp{m};
      Selection added;
      for(const auto& proc : res)
      {
        if(auto fx = m.createChildProcess(m_host, proc.creation, pos))
        {
          if(proc.setup)
            proc.setup(*fx, disp);
          Scenario::insertInChain(m, *fx, ctx);
          Scenario::makeRoom(m, *fx, ctx);
          // The next file goes after it
          pos.setX(fx->position().x() + Scenario::nodeRect(*fx, ctx).right() + 40.);
          added.append(*fx);
        }
      }
      m.commit();
      ctx.selectionStack.pushNewSelection(added);
    }
  }
}

QPointF HostPresenter::nodePosition(QPointF scenePos) const
{
  const QRectF r = canvasRect();
  const QPointF p = m_view->mapFromScene(scenePos);
  return m_view->content()->mapFromParent(
      r.contains(p) ? p : QPointF{r.left() + 20., r.center().y()});
}

void HostPresenter::openProcessPicker(QPointF pos)
{
  // The document may be closed before a process is picked.
  QPointer<HostPresenter> self = this;
  Scenario::pickProcess(
      context().context.app, Process::ProcessFlags::SupportsTemporal,
      [self, pos](const Library::PickedProcess& p) {
    if(!self)
      return;
    const auto& ctx = self->context().context;
    Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
    // With the preset picked with it
    const auto child
        = p.preset ? m.loadChildProcessFromPreset(self->m_host, *p.preset, pos)
                   : m.createChildProcess(self->m_host, p.key, p.customData, pos);
    if(!child)
      return;
    m.commit();
    ctx.selectionStack.pushNewSelection({child});
  });
}

void HostPresenter::on_areaSelect(QRectF rect, bool cumulation)
{
  Selection sel;
  for(const auto* node : m_nodes->nodes())
  {
    const QRectF nodeRect = m_view->mapRectFromScene(node->sceneBoundingRect());
    if(rect.intersects(nodeRect))
      sel.append(node->model());
  }
  sel = filterSelections(
      sel, m_context.context.selectionStack.currentSelection(), cumulation);
  score::SelectionDispatcher{m_context.context.selectionStack}.select(sel);
}
}
