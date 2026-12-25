#include "NodalIntervalView.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>

#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/Application/Drops/DropProcessInInterval.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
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
constexpr double g_zoom_base = 1.2;
// g_zoom_base is used as a logarithm base (std::log(g_zoom_base) as a
// denominator); it must be strictly greater than 1, otherwise the division
// would yield NaN / a division by zero.
static_assert(g_zoom_base > 1.0);
// What fitting the nodes, the buttons and the wheel zoom out to at most
constexpr double g_min_zoom = 0.01;
static double clampedZoomLevel(double level) noexcept
{
  static const double min = std::log(g_min_zoom) / std::log(g_zoom_base);
  return std::clamp(level, min, 5.0);
}
void NodalIntervalView::addLiveTake(Process::LiveTake* t)
{
  if(t->interval != &m_model || t->scenarioY || !t->newProcess)
    return;
  // A take is no effect: a view of the effects of a box does not show it
  if(m_itemsToShow == ItemsToShow::OnlyEffects)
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
}

NodalIntervalView::NodalIntervalView(
    NodalIntervalView::ItemsToShow sh, const IntervalModel& model,
    const Process::Context& ctx, QGraphicsItem* parent)
    : score::EmptyRectItem{parent}
    , m_model{model}
    , m_context{ctx}
    , m_itemsToShow{sh}
    , m_container{new NodalContainer{this}}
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
  // No viewport stored (a new canvas): it follows its nodes, see
  // recenterRelativeToView.
  m_autoCenter = !m_model.nodalCenter() && m_model.legacyNodalOffset().isNull();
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
    item->setPos(10, 10);
    m_zoomItem = item;

    connect(item, &score::ZoomItem::zoom, this, &NodalIntervalView::zoomPlus);
    connect(item, &score::ZoomItem::dezoom, this, &NodalIntervalView::zoomMinus);

    connect(item, &score::ZoomItem::recenter, this, [this] {
      m_autoCenter = false;
      m_nodeToShow = nullptr;
      recenter();
    });
    connect(item, &score::ZoomItem::rescale, this, &NodalIntervalView::rescale);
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
        }, Qt::DirectConnection);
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
    m_zoomLevel = std::log(savedScale) / std::log(g_zoom_base);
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

void NodalIntervalView::zoomPlus()
{
  auto newLevel = m_zoomLevel + 1.0;
  if(newLevel <= 0.5 && newLevel >= -0.5)
    newLevel = 0.;
  zoomTo(newLevel);
}

void NodalIntervalView::setZoomControlsVisible(bool visible)
{
  if(m_zoomItem)
    m_zoomItem->setVisible(visible);
}

void NodalIntervalView::zoomMinus()
{
  auto newLevel = m_zoomLevel - 1.0;
  if(newLevel <= 0.5 && newLevel >= -0.5)
    newLevel = 0.;
  zoomTo(newLevel);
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

QRectF NodalIntervalView::shownRect() const
{
  const auto parentRect = boundingRect();
  auto v = getView(*this);
  if(!v)
    return parentRect;
  // Without the view's scroll bars, which visibleRect() counts in: the stored
  // nodal centers are relative to that
  const QRect vp = v->viewport()->rect();
  return mapRectFromScene(v->mapToScene(vp).boundingRect()).intersected(parentRect);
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

QPointF NodalIntervalView::pastePosition(QPointF scenePos) const
{
  const QPointF p = mapFromScene(scenePos);
  return m_container->mapFromParent(visibleRect().contains(p) ? p : viewportCenter());
}

QPointF NodalIntervalView::viewCenter() const
{
  return m_container->mapFromParent(viewportCenter());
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
  if(offset.isNull() && m_model.nodalScale() == 1.0 && m_itemsToShow == AllItems)
  {
    recenter();
    return;
  }
  const QPointF center = enclosingRect().center() - offset / zoom();
  const_cast<IntervalModel&>(m_model).setNodalCenter(center);
  placeContainer(center);
}

void NodalIntervalView::placeContainer(QPointF center)
{
  // No rotation: mapToParent(p) == pos() + zoom() * p
  m_container->setPos(viewportCenter() - center * zoom());
}

void NodalIntervalView::storeCenterFromContainer()
{
  const QPointF center = (viewportCenter() - m_container->pos()) / zoom();
  const_cast<IntervalModel&>(m_model).setNodalCenter(center);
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

void NodalIntervalView::setZoom(double z)
{
  m_container->setTransform(QTransform::fromScale(z, z));
}

void NodalIntervalView::recenter()
{
  auto parentRect = boundingRect();
  auto childRect = enclosingRect();

  // Only a part of a long slot is in sight
  const auto [from, to] = shownSpan();
  const double width = to > from ? to - from : parentRect.width();
  double w_ratio = width / childRect.width();
  double h_ratio = parentRect.height() / childRect.height();
  double z = std::clamp(std::min(w_ratio, h_ratio), g_min_zoom, 1.0);
  setZoom(z);
  m_zoomLevel = std::log(z) / std::log(g_zoom_base);
  const_cast<IntervalModel&>(m_model).setNodalScale(z);

  const QPointF center = childRect.center();
  const_cast<IntervalModel&>(m_model).setNodalCenter(center);
  placeContainer(center);
}

void NodalIntervalView::rescale()
{
  m_autoCenter = false;
  m_nodeToShow = nullptr;
  // Back to 1:1, around what is currently at the center of the view
  recenterRelativeToView();
  const QPointF center = m_model.nodalCenter().value_or(enclosingRect().center());
  setZoom(1.0);
  m_zoomLevel = 0.;
  const_cast<IntervalModel&>(m_model).setNodalScale(1.0);
  placeContainer(center);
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
    const double z = std::max(zoom() * ratio, g_min_zoom);
    const QPointF anchor = visible.center();
    const QPointF localAnchor = m_container->mapFromParent(anchor);
    setZoom(z);
    m_container->setPos(
        m_container->pos() + (anchor - m_container->mapToParent(localAnchor)));
    m_zoomLevel = std::log(z) / std::log(g_zoom_base);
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

QRectF NodalIntervalView::enclosingRect() const noexcept
{
  if(m_nodeItems.empty())
    return QRectF{-100., -100., 200., 200.};
  double x0{std::numeric_limits<double>::max()}, y0{x0},
      x1{std::numeric_limits<double>::lowest()}, y1{x1};

  for(QGraphicsItem* item : m_nodeItems)
  {
    // What the node draws, in canvas coordinates: its bounding rect does not
    // start at its position (the title bar is above it, the inlets left of it).
    const auto r = item->mapRectToParent(item->boundingRect());
    x0 = std::min(x0, r.left());
    y0 = std::min(y0, r.top());
    x1 = std::max(x1, r.right());
    y1 = std::max(y1, r.bottom());
  }

  // 5 % of margin on each side, so that the center is the nodes' center.
  const double w = x1 - x0;
  const double h = y1 - y0;
  return {x0 - 0.05 * w, y0 - 0.05 * h, 1.1 * w, 1.1 * h};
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

void NodalIntervalView::panBy(QPointF delta)
{
  m_autoCenter = false;
  m_nodeToShow = nullptr;
  m_container->setPos(m_container->pos() + delta);
  storeCenterFromContainer();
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

Process::NodeItem* NodalIntervalView::nodeAt(QPointF scenePos) const
{
  if(!scene())
    return nullptr;
  // The topmost: the one the click is on
  for(QGraphicsItem* item : scene()->items(scenePos))
    if(item->type() == Process::NodeItem::Type)
      if(auto node = static_cast<Process::NodeItem*>(item); ossia::contains(m_nodeItems, node))
        return node;
  return nullptr;
}

const Process::Cable* NodalIntervalView::cableAt(QPointF scenePos) const
{
  if(!scene())
    return nullptr;
  for(QGraphicsItem* item : scene()->items(scenePos))
  {
    if(item->type() == Process::NodeItem::Type)
      return nullptr; // a node over the cable takes the click
    if(item->type() == Dataflow::CableItem::Type)
    {
      auto& cable = static_cast<Dataflow::CableItem*>(item)->model();
      // One of this box's cables: both its ends in it
      auto* src = cable.source().try_find(m_context);
      auto* snk = cable.sink().try_find(m_context);
      if(src && snk && Scenario::closestParentInterval(src) == &m_model
         && Scenario::closestParentInterval(snk) == &m_model)
        return &cable;
    }
  }
  return nullptr;
}

void NodalIntervalView::openCablePicker(const Process::Cable& cable)
{
  QPointer<NodalIntervalView> self = this;
  QPointer<const Process::Cable> target = &cable;
  Library::PickerOptions options;
  if(auto src = cable.source().try_find(m_context))
    options.ports = Library::PortFilter{src->type(), true};
  pickProcess(
      m_context.app, Process::ProcessFlags::SupportsTemporal,
      [self, target](const Library::PickedProcess& p) {
    if(!self || !target)
      return;
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        self->m_context.document);
    if(p.preset)
      Scenario::loadPresetInCable(self->m_context, doc, *p.preset, *target);
    else
      Scenario::createProcessInCable(
          self->m_context, doc, Process::ProcessData{p.key, p.name, p.customData}, {},
          {}, *target);
  }, std::move(options));
}

void NodalIntervalView::openReplacePicker(const Process::NodeItem& node)
{
  QPointer<NodalIntervalView> self = this;
  QPointer<const Process::NodeItem> target = &node;
  Library::PickerOptions options;
  options.action = tr("Replace %1").arg(node.model().metadata().getName());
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
      m_context.app, Process::ProcessFlags::SupportsTemporal,
      [self, target](const Library::PickedProcess& p) {
    if(!self || !target)
      return;
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        self->m_context.document);
    Scenario::DropOnNode replace{*target, doc, self->m_context};
    if(!replace.prepare())
      return;
    if(p.preset)
      replace.createPreset(*p.preset);
    else
      replace.createProcess({Process::ProcessData{p.key, p.name, p.customData}, {}, {}});
  }, std::move(options));
}

void NodalIntervalView::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  // The canvas of the node view, or of a box's slot: what can be added to the
  // interval where the menu opens.

  const QPointF nodePos = m_container->mapFromParent(event->pos());
  QPointer<NodalIntervalView> self = this;
  QMenu menu;
  auto addProcess = menu.addAction(tr("Add process"));
  connect(addProcess, &QAction::triggered, this, [self, nodePos] {
    if(self)
      self->openProcessPicker(nodePos);
  });
  auto snippets = menu.addMenu(tr("Add snippet"));
  fillSnippetsMenu(*snippets, [self, nodePos](const QString& path) {
    if(self)
      insertSnippetInInterval(self->m_context, self->m_model, nodePos, path);
  });

  // On a cable: a process in it, as dropped on it
  if(auto cable = cableAt(event->scenePos()))
  {
    score::SelectionDispatcher{m_context.selectionStack}.select(*cable);
    QPointer<const Process::Cable> target = cable;
    menu.insertAction(menu.actions().front(), [&] {
      auto add = new QAction{tr("Add process in the cable"), &menu};
      connect(add, &QAction::triggered, this, [self, target] {
        if(self && target)
          self->openCablePicker(*target);
      });
      return add;
    }());

    // What it carries is its source's: what plug-ins add to that outlet's menu
    // (e.g. recording it)
    if(auto* src = cable->source().try_find(m_context))
    {
      for(auto& fac : m_context.app.interfaces<Process::PortContextMenuFactoryList>())
        fac.setupMenu(menu, *src, m_context);
    }
  }

  // On a node: what a process or preset dropped on it does
  if(auto node = nodeAt(event->scenePos()))
  {
    QPointer<Process::NodeItem> target = node;
    auto replace = menu.addAction(tr("Replace"));
    connect(replace, &QAction::triggered, this, [self, target] {
      if(self && target)
        self->openReplacePicker(*target);
    });
  }

  // What plug-ins do in this box (record into it, ...): on its background
  // only, a cable or a node has its own entries
  if(!cableAt(event->scenePos()) && !nodeAt(event->scenePos()))
  {
    const auto& facs = m_context.app.interfaces<Process::NodalViewMenuFactoryList>();
    if(facs.begin() != facs.end())
      menu.addSeparator();
    for(auto& fac : facs)
      fac.setupMenu(menu, const_cast<Scenario::IntervalModel&>(m_model), nodePos, m_context);
  }

  // The nodes selected, with the cables between them.
  if(ossia::any_of(m_context.selectionStack.currentSelection(), [](const auto& obj) {
       return qobject_cast<const Process::ProcessModel*>(obj.data());
     }))
  {
    menu.addSeparator();
    auto save = menu.addAction(tr("Save selection as snippet"));
    connect(save, &QAction::triggered, this, [self] {
      if(self)
        saveSelectionAsSnippet(self->m_context, QApplication::activeWindow());
    });
  }

  // Laying out the nodes: all of them, those shown in a slot, or the selected
  {
    std::vector<const Process::ProcessModel*> shown, selected;
    if(m_itemsToShow == OnlyEffects)
      for(auto* item : m_nodeItems)
        shown.push_back(&item->model());
    for(auto* p : filterSelectionByType<Process::ProcessModel>(
            m_context.selectionStack.currentSelection()))
      if(p->parent() == &m_model
         && (m_itemsToShow == AllItems
             || std::find(shown.begin(), shown.end(), p) != shown.end()))
        selected.push_back(p);

    menu.addSeparator();
    if(m_itemsToShow == AllItems || !shown.empty())
      connect(menu.addAction(tr("Recenter")), &QAction::triggered, this, [self] {
        if(self)
          self->recenter();
      });
    if(m_itemsToShow == AllItems || !shown.empty())
      connect(menu.addAction(tr("Auto-layout")), &QAction::triggered, this, [self, shown] {
        if(!self)
          return;
        autoLayoutNodes(self->m_model, shown, self->m_context, self->nodeGeometry());
        if(self && self->m_itemsToShow == AllItems)
          self->recenter();
      });
    if(selected.size() > 1)
      connect(
          menu.addAction(tr("Auto-layout selection")), &QAction::triggered, this,
          [self, selected] {
        if(self)
          autoLayoutNodes(self->m_model, selected, self->m_context, self->nodeGeometry());
      });
  }
  menu.exec(event->screenPos());
}

void NodalIntervalView::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  if(m_itemsToShow != NodalIntervalView::AllItems)
  {
    event->ignore();
    return;
  }

  static constexpr double sensitivity = 120.0;
  double numDegrees = event->delta();
  if(numDegrees == 0)
  {
    event->ignore();
    return;
  }

  m_nodeToShow = nullptr;
  QPointF anchor = event->pos();
  QPointF localAnchor = m_container->mapFromParent(anchor);

  double scrollStep = numDegrees / sensitivity;
  m_zoomLevel = clampedZoomLevel(m_zoomLevel + scrollStep);
  double newScale = std::pow(g_zoom_base, m_zoomLevel);
  setZoom(newScale);

  QPointF newAnchorPos = m_container->mapToParent(localAnchor);
  m_container->setPos(m_container->pos() + (anchor - newAnchorPos));
  const_cast<IntervalModel&>(m_model).setNodalScale(newScale);
  storeCenterFromContainer();

  event->accept();
}

void NodalIntervalView::zoomTo(double newZoomLevel)
{
  m_autoCenter = false;
  m_nodeToShow = nullptr;
  newZoomLevel = clampedZoomLevel(newZoomLevel);
  if(newZoomLevel == m_zoomLevel)
    return;

  QPointF anchor;
  if(auto v = getView(*this))
  {
    const auto viewTopLeft = mapFromScene(v->mapToScene(0, 0));
    // The viewport's corner: the view's own includes its scroll bars
  const QWidget* vp = v->viewport();
  const auto viewBottomRight = mapFromScene(v->mapToScene(vp->width(), vp->height()));
    const auto visibleRect
        = QRectF{viewTopLeft, viewBottomRight}.intersected(boundingRect());
    anchor = visibleRect.center();
  }
  else
  {
    anchor = boundingRect().center();
  }

  const QPointF localAnchor = m_container->mapFromParent(anchor);

  m_zoomLevel = newZoomLevel;
  double newScale = std::pow(g_zoom_base, m_zoomLevel);
  setZoom(newScale);

  const QPointF newAnchorPos = m_container->mapToParent(localAnchor);
  m_container->setPos(m_container->pos() + (anchor - newAnchorPos));
  const_cast<IntervalModel&>(m_model).setNodalScale(newScale);
  storeCenterFromContainer();
}

NodeGeometry NodalIntervalView::nodeGeometry() const
{
  auto items
      = std::make_shared<ossia::hash_map<const Process::ProcessModel*, Process::NodeItem*>>();
  for(auto* item : m_nodeItems)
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
