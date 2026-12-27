#include "NodalIntervalView.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/Application/Drops/DropProcessInInterval.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/EmptyPlace.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/NodeLayout.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Scenario/Commands/Cohesion/InterpolateMacro.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/FirstUserInput.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/ZoomItem.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/math.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QApplication>
#include <QMenu>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <QGraphicsRectItem>
#include <QPointer>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QPainter>
#include <QScopedValueRollback>
#include <QTimer>

#include <ossia/detail/algorithms.hpp>

#include <wobjectimpl.h>

namespace Scenario
{
struct NodalContainer : public score::EmptyRectItem
{
  W_OBJECT(NodalContainer)
public:
  using score::EmptyRectItem::EmptyRectItem;

  int type() const noexcept { return QGraphicsItem::UserType + 5555; }
};
}
W_OBJECT_IMPL(Scenario::NodalIntervalView)
W_OBJECT_IMPL(Scenario::NodalContainer)
namespace Scenario
{
//! Width that the zoom buttons take on the left of a view.
static double zoomButtonsWidth(const score::ZoomItem* buttons) noexcept
{
  return buttons ? buttons->reach() : 0.;
}

void NodalIntervalView::addLiveTake(Process::LiveTake* t)
{
  if(t->interval != &m_model || t->scenarioY || !t->newProcess)
    return;
  // A take is no effect: a view of the effects of a box does not show it
  if(m_itemsToShow == ItemsToShow::OnlyEffects)
    return;
  // In the node of the process it goes in
  if(t->host && ossia::any_of(m_nodeItems, [t](const auto* n) {
       return &n->model() == t->host && !n->model().folded();
     }))
    return;
  auto* item = new Process::LiveTakeNode{*t, m_container};
  QPointF pos;
  if(t->nodePosition)
  {
    pos = *t->nodePosition;
  }
  else
  {
    // Under the nodes, where new processes go
    double bottom = 0.;
    for(auto* n : m_nodeItems)
      bottom = std::max(bottom, n->mapRectToParent(static_cast<QGraphicsItem*>(n)->boundingRect()).bottom());
    pos = {0., bottom + 40.};
  }
  // Takes recorded together, one under the other
  for(auto& other : m_liveTakes)
    if(other && other->pos() == pos)
      pos.ry() += Process::LiveTakeNode::height + 20.;
  item->setPos(pos);
  m_liveTakes.push_back(item);
  updateEmptyPlace();
}

NodalIntervalView::NodalIntervalView(
    NodalIntervalView::ItemsToShow sh, const IntervalModel& model,
    const Process::Context& ctx, QGraphicsItem* parent)
    : score::EmptyRectItem{parent}
    , NodeCanvas{*this, *new NodalContainer{this}, ctx}
    , m_model{model}
    , m_context{ctx}
    , m_itemsToShow{sh}
    , m_container{&nodeContainer()}
{
  setAcceptDrops(true);
  setAcceptedMouseButtons(Qt::AllButtons);
  // setFlag(ItemHasNoContents, true);
  // setRect(QRectF{0, 0, 1000, 1000});
  const TimeVal r = m_model.duration.defaultDuration();
  for(auto& proc : m_model.processes)
  {
    if(m_itemsToShow == ItemsToShow::OnlyEffects
       && !(proc.flags() & Process::ProcessFlags::TimeIndependent))
      continue;
    setupNode(new Process::NodeItem{proc, m_context, r, m_container});
  }
  updateBlocks();
  // No viewport stored (a new canvas): it follows its nodes, see
  // recenterRelativeToView.
  m_autoCenter = !m_model.nodalCenter() && m_model.legacyNodalOffset().isNull();
  m_keepInSight = m_itemsToShow == ItemsToShow::OnlyEffects;
  m_model.processes.added.connect<&NodalIntervalView::on_processAdded>(*this);
  {
    auto& live = Process::LiveTakes::instance();
    for(auto* t : live.takes())
      addLiveTake(t);
    connect(&live, &Process::LiveTakes::added, this, [this](Process::LiveTake* t) {
      addLiveTake(t);
    });
    connect(&live, &Process::LiveTakes::removed, this, [this](Process::LiveTake* t) {
      for(auto it = m_liveTakes.begin(); it != m_liveTakes.end();)
      {
        if(!*it || (*it)->take() == t)
        {
          delete it->data();
          it = m_liveTakes.erase(it);
        }
        else
          ++it;
      }
    });
  }
  m_model.processes.removing.connect<&NodalIntervalView::on_processRemoving>(*this);

  con(
      model, &IntervalModel::executionEvent, this,
      [this](IntervalExecutionEvent ev) {
    if(ev == IntervalExecutionEvent::Finished)
      on_playPercentageChanged(0., TimeVal{});
      },
      Qt::QueuedConnection);

  {
    // Zoom handling
    auto item = new score::ZoomItem{this};
    m_zoomItem = item;
    placeZoomControls();

    connect(item, &score::ZoomItem::zoom, this, [this] { zoomPlus(); });
    connect(item, &score::ZoomItem::dezoom, this, [this] { zoomMinus(); });

    connect(item, &score::ZoomItem::recenter, this, [this] {
      userMoved();
      recenter();
    });
    connect(item, &score::ZoomItem::rescale, this, [this] { rescale(); });
    connect(
        this, &score::EmptyRectItem::sizeChanged, this,
        &NodalIntervalView::placeZoomControls);
    connect(
        this, &score::EmptyRectItem::sizeChanged, this,
        &NodalIntervalView::recenterRelativeToView);

    if(parent)
    {
      if(auto v = getView(*parent))
      {
        auto gv = static_cast<Scenario::ProcessGraphicsView*>(v);
        connect(gv, &ProcessGraphicsView::visibleRectChanged, this, [this] {
          recenterRelativeToView();
          updateEmptyPlace();
          placeZoomControls();
        }, Qt::DirectConnection);
        m_emptyPlace = new EmptyPlace{
            *gv,
            [this](const QMimeData& mime) {
          return m_context.app.interfaces<Scenario::IntervalDropHandlerList>().canDrop(
              m_context, m_model, mime);
            },
            [this](QPointF at) { openProcessPicker(m_container->mapFromScene(at)); },
            this};
        connect(
            this, &score::EmptyRectItem::sizeChanged, this,
            &NodalIntervalView::updateEmptyPlace);
        updateEmptyPlace();
        if(m_autoCenter)
          new score::FirstUserInput{gv->viewport(), this, [this] {
            // Pinned where it is now: from here on it moves only when asked.
            if(!std::exchange(m_autoCenter, false))
              return;
            if(!m_nodeItems.empty() && !boundingRect().isEmpty())
              storeCenterFromContainer();
          }};
      }
    }
  }
  if(const double savedScale = m_model.nodalScale();
     savedScale != 1.0 && std::isfinite(savedScale) && savedScale > 0.)
  {
    setZoom(savedScale);
  }
  else if(savedScale != 1.0)
  {
    // A corrupt document: do not divide by it.
    const_cast<IntervalModel&>(m_model).setNodalScale(1.0);
  }

  // Not after the model: closing a document destroys it before its views, and
  // handles events in between
  QTimer::singleShot(1, &m_model, [self = QPointer{this}] {
    if(self)
      self->recenterRelativeToView();
  });

  {
    m_selectionRect = new QGraphicsRectItem(this);
    m_selectionRect->setZValue(1000.);
    m_selectionRect->setAcceptedMouseButtons(Qt::NoButton);
    m_selectionRect->setVisible(false);

    auto& skin = score::Skin::instance();
    con(skin, &score::Skin::changed, this,
        &NodalIntervalView::updateSelectionRectStyle);
    updateSelectionRectStyle();
  }
}

void NodalIntervalView::updateSelectionRectStyle()
{
  const QColor selColor = score::Skin::instance().Light.color();
  QColor selFill = selColor;
  selFill.setAlpha(40);

  m_selectionRect->setPen(
      QPen{selColor, 1, Qt::DashLine, Qt::SquareCap, Qt::BevelJoin});
  m_selectionRect->setBrush(selFill);
}

void NodalIntervalView::setZoomControlsVisible(bool visible)
{
  if(m_zoomItem)
    m_zoomItem->setVisible(visible);
}

void NodalIntervalView::placeZoomControls()
{
  m_zoomItem->keepIn(boundingRect(), visibleRect());
}

void NodalIntervalView::updateEmptyPlace()
{
  if(!m_emptyPlace)
    return;
  m_emptyPlace->setVisible(
      m_nodeItems.empty()
      && ossia::none_of(m_liveTakes, [](const auto& take) { return bool(take); }));
  m_emptyPlace->setRect(visibleRect());
}

QRectF NodalIntervalView::visibleRect() const
{
  const auto parentRect = boundingRect();
  auto v = getView(*this);
  if(!v)
    return parentRect;

  const auto viewTopLeft = mapFromScene(v->mapToScene(0, 0));
  const auto viewBottomRight = mapFromScene(v->mapToScene(v->width(), v->height()));
  return QRectF{viewTopLeft, viewBottomRight}.intersected(parentRect);
}

QPointF NodalIntervalView::viewportCenter() const
{
  const QRectF r = boundingRect();
  if(m_itemsToShow == AllItems)
  {
    // The nodal display: the middle of what is shown.
    const auto visible = visibleRect();
    return visible.isEmpty() ? r.center() : visible.center();
  }

  // A slot of the timeline can be much wider than the view: horizontally the
  // canvas follows the part of the slot the view spans, so that a long
  // interval keeps its nodes in sight. That point moves continuously, and
  // stays on the slot's edge once the view is past it. Vertically it is the
  // middle of the slot: scrolling the timeline up or down, or until the slot
  // is out of sight, must not move the nodes, nor the cables going to them.
  const auto [lo, hi] = shownSpan();
  return {(lo + hi) / 2., r.center().y()};
}

std::pair<double, double> NodalIntervalView::shownSpan() const
{
  const QRectF r = boundingRect();
  auto v = getView(*this);
  if(!v || r.isEmpty())
    return {r.left(), r.right()};

  const double viewLeft = mapFromScene(v->mapToScene(0, 0)).x();
  const double viewRight = mapFromScene(v->mapToScene(v->width(), 0)).x();
  return {
      std::clamp(std::min(viewLeft, viewRight), r.left(), r.right()),
      std::clamp(std::max(viewLeft, viewRight), r.left(), r.right())};
}

void NodalIntervalView::pickInitialViewport()
{
  // First time this canvas is shown. Documents saved before the center was
  // stored have a pan offset relative to the centered nodes, in parent
  // coordinates, and a scale: convert them. Those with neither (new documents,
  // and older ones which never managed to save their zoom) get the nodes fitted
  // in the view. Either way the viewport is pinned from now on: it no longer
  // moves when nodes do.
  const QPointF offset = m_model.legacyNodalOffset();
  if(offset.isNull() && m_itemsToShow == AllItems
     && (m_model.nodalScale() == 1.0 || (m_autoCenter && m_fitted)))
  {
    // The view may get its size, and the nodes theirs, after this
    m_fitted = true;
    recenter();
    return;
  }
  QPointF center = enclosingRect().center() - offset / zoom();
  if(offset.isNull() && m_itemsToShow != AllItems)
  {
    // Nodes larger than the slot: their start is what shows, with their inlets
    // and titles, right of the zoom buttons.
    const QRectF nodes = nodesRect();
    const QRectF slot = boundingRect();
    const QPointF middle = viewportCenter();
    if(const double w = visibleRect().width(); w > 0. && nodes.width() * zoom() > w)
      center.setX(nodes.left() + (w / 2. - zoomButtonsWidth(m_zoomItem)) / zoom());
    if(nodes.height() * zoom() > slot.height())
      center.setY(nodes.top() + (middle.y() - slot.top()) / zoom());
  }
  const_cast<IntervalModel&>(m_model).setNodalCenter(center);
  placeContainer(center);
}

double NodalIntervalView::toolsWidth() const noexcept
{
  return m_keepInSight ? zoomButtonsWidth(m_zoomItem) : 0.;
}

QPointF NodalIntervalView::inSight(QPointF center) const
{
  const QRectF nodes = nodesRect();
  const QRectF slot = boundingRect();
  const auto [from, to] = shownSpan();
  if(!m_keepInSight || nodes.isEmpty() || slot.isEmpty() || !(to > from))
    return center;

  const double z = zoom();
  const QPointF at = viewportCenter() + (nodes.topLeft() - center) * z;
  // What brings [pos, pos + size] in [lo, hi]
  const auto shift = [&](double pos, double size, double lo, double hi) {
    if(size <= hi - lo)
      return std::clamp(pos, lo, hi - size) - pos;
    // Several nodes: the user chose which ones show
    return m_nodeItems.size() == 1 ? lo - pos : 0.;
  };
  return center
         - QPointF{
               shift(at.x(), nodes.width() * z, from + zoomButtonsWidth(m_zoomItem), to),
               shift(at.y(), nodes.height() * z, slot.top(), slot.bottom())}
               / z;
}

void NodalIntervalView::storeCenterFromContainer()
{
  const_cast<IntervalModel&>(m_model).setNodalCenter(shownCenter());
}

void NodalIntervalView::viewportChanged()
{
  const_cast<IntervalModel&>(m_model).setNodalScale(zoom());
  storeCenterFromContainer();
}

void NodalIntervalView::userMoved()
{
  m_autoCenter = false;
  m_keepInSight = false;
  m_nodeToShow = nullptr;
}

bool NodalIntervalView::holdsCable(
    const Process::Port& src, const Process::Port& snk) const
{
  // Both its ends in the box
  return Scenario::closestParentInterval(&src) == &m_model
         && Scenario::closestParentInterval(&snk) == &m_model;
}

void NodalIntervalView::insertSnippet(QPointF nodePos, const QString& path)
{
  insertSnippetInInterval(m_context, m_model, nodePos, path);
}

const IdentifiedObjectAbstract& NodalIntervalView::nodesParent() const noexcept
{
  return m_model;
}

void NodalIntervalView::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  openContextMenu(event->scenePos(), event->screenPos());
}

void NodalIntervalView::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  if(!showsAllNodes() || event->delta() == 0)
  {
    event->ignore();
    return;
  }
  zoomAround(event->pos(), event->delta() / 120.);
  event->accept();
}

void NodalIntervalView::recenterRelativeToView()
{
  if(m_autoCenter)
  {
    // A new canvas follows its nodes until it is panned or zoomed: a slot is
    // laid out as soon as it is created, before the process it was created
    // for gets its node, and a node computes its size a moment after it is
    // created.
    if(!boundingRect().isEmpty() && !m_nodeItems.empty())
      pickInitialViewport();
    return;
  }
  if(auto center = m_model.nodalCenter())
    placeContainer(*center);
  else if(!boundingRect().isEmpty())
    pickInitialViewport();
  // else: not laid out yet, sizeChanged brings us back here.
}

NodalIntervalView::~NodalIntervalView()
{
  qDeleteAll(m_nodeItems);
}

void NodalIntervalView::on_drop(QPointF pos, const QMimeData* data)
{
  QScopedValueRollback dropping{m_dropping, true};
  const bool ok = m_context.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      m_context, m_model, m_container->mapFromParent(pos), *data);
  if(ok)
    return;

  Scenario::DropProcessInInterval d;
  d.drop(m_context, m_model, pos, *data);
}

void NodalIntervalView::on_playPercentageChanged(double t, TimeVal parent_dur)
{
  t = ossia::max(t, 0.);
  for(Process::NodeItem* node : m_nodeItems)
  {
    node->setPlayPercentage(t, parent_dur);
  }
}

void NodalIntervalView::on_processAdded(const Process::ProcessModel& proc)
{
  if(m_itemsToShow == ItemsToShow::OnlyEffects
     && !(proc.flags() & Process::ProcessFlags::TimeIndependent))
    return;

  // The reason for this loop sucks a bit.
  // The "nodal" small view is created in IntervalModel::on_addProcess when slotAdded is sent,
  // which is called as a response of the nano signal processes.mutable_added.connect<>...
  // But NodalIntervalView adds itself to the callback list: this means that
  // after creation which already creates a node for the process, we get the item duplicated here.
  for(auto it = m_nodeItems.begin(); it != m_nodeItems.end(); ++it)
  {
    if(&(*it)->model() == &proc)
    {
      return;
    }
  }

  auto item = new Process::NodeItem{
      proc, m_context, m_model.duration.defaultDuration(), m_container};
  setupNode(item);
  updateEmptyPlace();
  updateBlocks();

  // A canvas still following its nodes (m_autoCenter) recenters by itself
  if(!m_autoCenter && !m_dropping)
  {
    m_nodeToShow = item;
    // The command creating the node may still move it (chaining before a
    // port places it once it knows its size): look where it ends up.
    QTimer::singleShot(0, item, [this, item] {
      if(m_nodeToShow == item)
        showNode(*item);
    });
  }
}

void NodalIntervalView::reveal(const Process::NodeItem& item)
{
  m_autoCenter = false;
  // A node just created computes its size a moment later: kept in view
  // until then, as a node added by the user is
  m_nodeToShow = const_cast<Process::NodeItem*>(&item);
  showNode(item);
}

bool revealInNodalView(const QGraphicsItem& item)
{
  const Process::NodeItem* node{};
  for(auto p = &item; p; p = p->parentItem())
  {
    if(!node)
      node = dynamic_cast<const Process::NodeItem*>(p);
    if(p->type() == ItemType::Type::NodalIntervalView)
    {
      if(!node)
        return false;
      const_cast<NodalIntervalView*>(static_cast<const NodalIntervalView*>(p))
          ->reveal(*node);
      return true;
    }
  }
  return false;
}

void NodalIntervalView::showNode(const Process::NodeItem& item)
{
  showRect([&item] { return item.sceneBoundingRect(); }, false);
}

void NodalIntervalView::showProcesses(const std::vector<Id<Process::ProcessModel>>& procs)
{
  // Instead of the last node added, which would pan the others away
  m_nodeToShow = nullptr;
  // Looked up for each node: sorted, for a snippet of many
  std::vector<int> ids;
  ids.reserve(procs.size());
  for(const auto& id : procs)
    ids.push_back(id.val());
  std::sort(ids.begin(), ids.end());
  const auto theirRect = [this, &ids] {
    QRectF r;
    for(const Process::NodeItem* node : m_nodeItems)
      if(std::binary_search(ids.begin(), ids.end(), node->model().id().val()))
        r = r.isNull() ? node->sceneBoundingRect() : r.united(node->sceneBoundingRect());
    return r;
  };
  if(m_autoCenter)
  {
    // Still centered on all of its nodes: zoomed out only if they do not fit
    const QRectF all = enclosingRect();
    const QRectF slot = boundingRect();
    if(all.width() * zoom() > slot.width() || all.height() * zoom() > slot.height())
      recenter();
    // Centered in the whole slot, of which the timeline may show only a part
    // across: done if they are in that part. Up and down, it follows the
    // slot's height, which may not be laid out yet.
    const QRectF visible = shownRect();
    if(const QRectF r = mapRectFromScene(theirRect());
       r.isEmpty() || (r.left() >= visible.left() && r.right() <= visible.right()))
      return;
  }
  showRect(theirRect, true);
}

void NodalIntervalView::showRect(const std::function<QRectF()>& sceneRect, bool wholeHeight)
{
  QRectF visible = shownRect();
  if(wholeHeight)
  {
    // The timeline may still scroll to what was added: the slot's whole
    // height, not the part of it the view shows now
    const QRectF r = boundingRect();
    visible.setTop(r.top());
    visible.setBottom(r.bottom());
  }
  if(visible.isEmpty())
    return;
  QRectF r = mapRectFromScene(sceneRect());
  if(r.isEmpty() || visible.contains(r))
    return;
  // Moved to show it: no longer following all the nodes, as after a pan
  m_autoCenter = false;

  if(r.width() > visible.width() || r.height() > visible.height())
  {
    // Too large for the view at this zoom: zoom out around the middle of the
    // view until it just fits.
    const double ratio
        = std::min(visible.width() / r.width(), visible.height() / r.height());
    const double z = std::max(zoom() * ratio, min_zoom);
    const QPointF anchor = visible.center();
    const QPointF localAnchor = m_container->mapFromParent(anchor);
    setZoom(z);
    m_container->setPos(
        m_container->pos() + (anchor - m_container->mapToParent(localAnchor)));
    const_cast<IntervalModel&>(m_model).setNodalScale(z);
    r = mapRectFromScene(sceneRect());
  }

  // On each axis, pan by the least that brings the node in, leaving a small
  // gap to the edge when there is room for one.
  const auto shift = [](double lo, double hi, double vlo, double vhi) {
    if(lo >= vlo && hi <= vhi)
      return 0.;
    const double gap = std::clamp(((vhi - vlo) - (hi - lo)) / 2., 0., 8.);
    if(lo < vlo || hi - lo > vhi - vlo)
      return vlo + gap - lo;
    return vhi - gap - hi;
  };
  const QPointF delta{
      shift(r.left(), r.right(), visible.left(), visible.right()),
      shift(r.top(), r.bottom(), visible.top(), visible.bottom())};
  m_container->setPos(m_container->pos() + delta);
  storeCenterFromContainer();
}

void NodalIntervalView::on_processRemoving(const Process::ProcessModel& model)
{
  for(auto it = m_nodeItems.begin(); it != m_nodeItems.end(); ++it)
  {
    if(&(*it)->model() == &model)
    {
      delete(*it);
      m_nodeItems.erase(it);
      updateEmptyPlace();
      // Once it is out of the model
      QMetaObject::invokeMethod(this, [this] { updateBlocks(); }, Qt::QueuedConnection);
      return;
    }
  }
}

void NodalIntervalView::on_zoomRatioChanged(ZoomRatio ratio)
{
  // TODO should be "on model duration changed"
  const TimeVal r = m_model.duration.defaultDuration();
  for(Process::NodeItem* node : m_nodeItems)
  {
    node->setParentDuration(r);
  }
}

void NodalIntervalView::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
}

void NodalIntervalView::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
}

void NodalIntervalView::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
}

void NodalIntervalView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  on_drop(event->pos(), event->mimeData());
  event->accept();
}

void NodalIntervalView::mousePressEvent(QGraphicsSceneMouseEvent* e)
{
  if(e->button() == Qt::LeftButton)
  {
    if(e->modifiers() & Qt::ControlModifier)
    {
      m_rubberBanding = true;
      m_rubberBandOrigin = e->pos();
      m_rubberBandRect = QRectF{m_rubberBandOrigin, m_rubberBandOrigin};
      m_selectionRect->setVisible(true);
      m_selectionRect->setRect(QRectF{});
    }
    else
    {
      // Selecting the slot's interval makes the next paste go in it. The
      // central canvas needs no selection: it pastes in the displayed interval.
      if(m_itemsToShow == OnlyEffects)
        score::SelectionDispatcher{this->m_context.selectionStack}.select(m_model);
      else
        this->m_context.selectionStack.deselect();
      auto focus = Process::ProcessFocusManager::get(this->m_context);
      if(focus)
        focus->focusNothing();
      m_pressedPos = e->scenePos();
    }
  }
  else if(e->button() == Qt::MiddleButton)
  {
    m_pressedPos = e->scenePos();
  }
  e->accept();
}

void NodalIntervalView::mouseMoveEvent(QGraphicsSceneMouseEvent* e)
{
  if(m_rubberBanding && (e->buttons() & Qt::LeftButton))
  {
    m_rubberBandRect = QRectF{m_rubberBandOrigin, e->pos()}.normalized();
    m_selectionRect->setRect(m_rubberBandRect);
  }
  else if(e->buttons() & (Qt::LeftButton | Qt::MiddleButton))
  {
    const auto delta = e->scenePos() - m_pressedPos;
    panBy(delta);
    m_pressedPos = e->scenePos();
  }
  e->accept();
}

void NodalIntervalView::mouseReleaseEvent(QGraphicsSceneMouseEvent* e)
{
  if(e->button() == Qt::LeftButton && m_rubberBanding)
  {
    m_rubberBanding = false;
    m_selectionRect->setVisible(false);
    m_selectionRect->setRect(QRectF{});

    const bool cumulation = e->modifiers() & Qt::ControlModifier;
    Selection sel;
    for(auto* node : m_nodeItems)
    {
      const QRectF nodeRect = mapRectFromScene(node->sceneBoundingRect());
      if(m_rubberBandRect.intersects(nodeRect))
        sel.append(node->model());
    }
    sel = filterSelections(sel, m_context.selectionStack.currentSelection(), cumulation);
    score::SelectionDispatcher{m_context.selectionStack}.select(sel);
    m_rubberBandRect = {};
  }
  e->accept();
}

void NodalIntervalView::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* e)
{
  // Items on the canvas take their own double clicks: this one is on the
  // background.
  if(e->button() != Qt::LeftButton || e->modifiers() != Qt::NoModifier)
  {
    e->ignore();
    return;
  }
  e->accept();
  openProcessPicker(m_container->mapFromParent(e->pos()));
}

void NodalIntervalView::openProcessPicker(QPointF nodePos)
{
  // The document may be closed before a process is picked.
  QPointer<NodalIntervalView> self = this;
  pickProcess(
      m_context.app, Process::ProcessFlags::SupportsTemporal,
      [self, nodePos](const Library::PickedProcess& p) {
    if(!self)
      return;
    addPickedProcessAndSelect(
        self->m_context, new Command::DropProcessInIntervalMacro, self->m_model, p,
        nodePos);
  });
}

void NodalIntervalView::setupNode(Process::NodeItem* item)
{
  m_nodeItems.push_back(item);
  // A canvas with no viewport yet centers on its nodes once they have a size.
  connect(&item->model(), &Process::ProcessModel::sizeChanged, this, [this] {
    if(m_autoCenter)
      recenterRelativeToView();
  });
  connect(item, &Process::NodeItem::geometryChanged, this, [this, item] {
    if(m_autoCenter)
      recenterRelativeToView();
    else if(m_nodeToShow == item)
      showNode(*item);
  });
  // On the inputs or the outputs of a clip, it is dropped in the clip.
  if(Process::ownedByHost(item->model()))
    item->setAcceptDrops(false);
  else
    connect(
        item, &Process::NodeItem::dropReceived, this, &NodalIntervalView::on_dropOnNode);
  item->dropOnCableHandler
      = [this](
            const Process::ProcessModel& proc, const Process::Cable& cbl,
            score::Dispatcher& disp) {
    QScopedValueRollback dropping{m_dropping, true};
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        m_context.document);
    Scenario::insertProcessInCable(disp, m_context, doc, proc, cbl);
      };
  item->canDropOnCableHandler
      = [this](const Process::ProcessModel& proc, const Process::Cable& cbl) {
    return Scenario::canInsertProcessInCable(m_context, proc, cbl);
      };
}

void NodalIntervalView::on_dropOnNode(const QPointF& pos, const QMimeData& mime)
{
  auto item = static_cast<Process::NodeItem*>(QObject::sender());
  if(!item)
    return;

  QScopedValueRollback dropping{m_dropping, true};
  auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
      m_context.document);
  auto drop = new Scenario::DropOnNode{*item, doc, m_context};
  drop->drop(mime);
  drop->deleteLater();
}
}
