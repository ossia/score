#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/LayerData.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/tools/Debug.hpp>

#include <ossia/detail/ssize.hpp>

#include <QGraphicsView>
#include <QMenu>
#include <QPainter>

namespace Scenario
{
LayerData::LayerData(const Process::ProcessModel* m)
    : m_model(m)
{
}

void LayerData::cleanup()
{
  for(const auto& layer : m_layers)
  {
    // QPointer<Process::LayerView> v{view.view[i]};
    delete layer.presenter;
    delete layer.container;
    // if(v)
    //{
    //  qDebug() << "A presenter does not delete its view" <<
    //  (QObject*)view.view[i]; delete view.view[i];
    //}
  }

  m_layers.clear();
}

void LayerData::addView(
    Process::LayerFactory& factory, ZoomRatio zoomRatio, const Process::Context& context,
    QGraphicsItem* parentItem, QObject* parent)
{
  auto container = new LayerRectItem{parentItem};
  container->setFlag(QGraphicsItem::ItemClipsChildrenToShape);
  container->setY(m_slotY);
  auto view = m_processFullView ? factory.makeFullView(*m_model, context, container)
                                : factory.makeLayerView(*m_model, context, container);
  view->loopIndex = int(m_layers.size());
  if(view->toolTip().isEmpty())
  {
    auto& p = context.app.interfaces<Process::ProcessFactoryList>();
    const auto& desc = p.get(m_model->concreteKey())->descriptor({});
    view->setToolTip(QString("%1\n%2").arg(desc.prettyName, desc.description));
  }

  double startX = m_model->flags() & Process::ProcessFlags::HandlesLooping
                      ? 0.
                      : -m_model->startOffset().toPixels(zoomRatio);
  view->setPos(startX, 0.);

  auto presenter
      = m_processFullView
            ? factory.makeFullViewPresenter(*m_model, view, context, parent)
            : factory.makeLayerPresenter(*m_model, view, context, parent);
  presenter->setContentFirst(m_contentFirst);
  presenter->putToFront();
  presenter->on_zoomRatioChanged(zoomRatio);
  presenter->setFullView();

  // A process that does not run, e.g. a recording's alternative take, is drawn
  // dimmed
  container->setOpacity(Process::nodeStateOpacity(m_model->nodeState()));
  QObject::connect(
      m_model, &Process::ProcessModel::nodeStateChanged, presenter,
      [container](Process::NodeState s) {
    container->setOpacity(Process::nodeStateOpacity(s));
  });
  auto pass = new Process::PassThroughItem{*m_model, Qt::Vertical, container};
  pass->setRect({QPointF{}, container->size()});
  QObject::connect(
      container, &score::ResizeableItem::sizeChanged, pass,
      [pass](QSizeF sz) { pass->setRect({QPointF{}, sz}); });

  m_layers.push_back({presenter, container, view});
}

void LayerData::removeView(int i)
{
  delete m_layers[i].presenter;
  delete m_layers[i].container;
  m_layers.erase(m_layers.begin() + i);
}

Process::LayerPresenter* LayerData::mainPresenter() const noexcept
{
  return !m_layers.empty() ? m_layers.front().presenter : nullptr;
}

Process::LayerView* LayerData::mainView() const noexcept
{
  return !m_layers.empty() ? m_layers.front().view : nullptr;
}

bool LayerData::focused() const
{
  // TODO is this correct
  if(auto p = mainPresenter())
    return p->focused();
  return false;
}

void LayerData::setFocus(bool focus) const
{
  for(const auto& p : m_layers)
    p.presenter->setFocus(focus);
}

void LayerData::on_focusChanged() const
{
  for(const auto& p : m_layers)
    p.presenter->on_focusChanged();
}

void LayerData::setFullView() const
{
  for(const auto& p : m_layers)
    p.presenter->setFullView();
}

void LayerData::setWidth(qreal width, qreal defaultWidth)
{
  m_width = width;
  m_defaultWidth = defaultWidth;
  for(const auto& p : m_layers)
    updateLayerWidth(p);
}

void LayerData::updateLayerWidth(const Layer& layer) const
{
  const qreal before
      = layer.presenter->goesOnAfterEnd() ? std::max(0., -layer.view->x()) : 0.;
  layer.presenter->setWidth(m_width + before, m_defaultWidth);
}

void LayerData::setHeight(qreal height) const
{
  for(const auto& p : m_layers)
    p.presenter->setHeight(height);
}

void LayerData::putToFront() const
{
  for(const auto& p : m_layers)
    p.presenter->putToFront();
}

void LayerData::putBehind() const
{
  for(const auto& p : m_layers)
    p.presenter->putBehind();
}

void LayerData::on_zoomRatioChanged(
    const Process::Context& ctx, ZoomRatio r, qreal parent_width,
    qreal parent_default_width, qreal slot_height, QGraphicsItem* parentItem,
    QObject* parent)
{
  updateLoops(
      ctx, r, parent_width, parent_default_width, slot_height, parentItem, parent);

  for(const auto& p : m_layers)
  {
    p.presenter->on_zoomRatioChanged(r);

    double startX = m_model->flags() & Process::ProcessFlags::HandlesLooping
                        ? 0.
                        : -m_model->startOffset().toPixels(r);
    p.view->setPos(startX, 0.);
    if(p.presenter->goesOnAfterEnd())
      updateLayerWidth(p);
  }
}

void LayerData::setupView(
    LayerData::Layer& layer, int idx, qreal parent_width, qreal parent_default_width,
    qreal view_width, qreal view_height)
{
  layer.view->setX(m_layers.front().view->pos().x());

  layer.container->setX(view_width * idx);
  layer.container->setSize({view_width, view_height});

  m_width = parent_width;
  m_defaultWidth = parent_default_width;
  updateLayerWidth(layer);
  layer.presenter->setHeight(view_height);
  layer.presenter->parentGeometryChanged();
}

void LayerData::updateLoops(
    const Process::Context& ctx, ZoomRatio r, qreal parent_width,
    qreal parent_default_width, qreal slot_height, QGraphicsItem* parentItem,
    QObject* parent)
{
  auto f = ctx.processList.findDefaultFactory(m_model->concreteKey());
  SCORE_ASSERT(f);
  if(m_model->loops() && !(m_model->flags() & Process::ProcessFlags::HandlesLooping))
  {
    const auto view_width = m_model->loopDuration().toPixels(r);
    constexpr double min_view_width = 10.;
    // TODO here it should be different between fullview and temporal
    // (parent_width vs default_width)
    auto num_views = (view_width < min_view_width)
                         ? 1
                         : std::max((int)1, (int)std::ceil(parent_width / view_width));
    num_views = qBound(1, num_views, 500);

    if(std::ssize(m_layers) < num_views)
    {
      int missing = num_views - m_layers.size();

      for(int i = 0; i < missing; i++)
      {
        addView(*f, r, ctx, parentItem, parent);
      }
    }
    else
    {
      for(int i = std::ssize(m_layers) - 1; i >= num_views; i--)
        removeView(i);
    }

    // Update sizes for everyone
    for(int i = 0; i < std::ssize(m_layers); i++)
    {
      setupView(
          m_layers[i], i, parent_width, parent_default_width, view_width, slot_height);
    }

    SCORE_SOFT_ASSERT(!m_layers.empty());
    // A line between two passes, and none after the last one
    for(int i = 0; i < std::ssize(m_layers); i++)
      m_layers[i].container->setFlag(
          QGraphicsItem::ItemHasNoContents, i + 1 == std::ssize(m_layers));
  }
  else
  {
    if(m_layers.empty())
    {
      addView(*f, r, ctx, parentItem, parent);
    }
    else
    {
      for(int i = std::ssize(m_layers) - 1; i > 0; i--)
        removeView(i);
    }

    // Update sizes for first layer
    setupView(
        m_layers.front(), 0, parent_width, parent_default_width, parent_width,
        slot_height);

    if(!m_layers.empty())
      m_layers.front().container->setFlag(QGraphicsItem::ItemHasNoContents, true);
    else
      SCORE_SOFT_ASSERT(!"Missing layer view !");
  }

  cutLast(parent_width);
}

void LayerData::cutLast(qreal width)
{
  if(m_layers.empty())
    return;
  auto& container = *m_layers.back().container;
  if(const auto w = (m_visibleWidth >= 0. ? m_visibleWidth : width) - container.x();
     w > 0.)
    container.setWidth(w);
}

void LayerData::setVisibleWidth(qreal width)
{
  m_visibleWidth = width;
  cutLast(width);
}

void LayerData::parentGeometryChanged() const
{
  for(const auto& p : m_layers)
    p.presenter->parentGeometryChanged();
}

void LayerData::fillContextMenu(
    QMenu& m, QPoint pos, QPointF scenepos,
    const Process::LayerContextMenuManager& mgr) const
{
  auto factory
      = score::GUIAppContext().interfaces<Process::LayerFactoryList>().findDefaultFactory(
          *m_model);
  if(!m_processFullView && factory && factory->hasFullView(*m_model))
  {
    auto proc = m_model;
    m.addAction(QObject::tr("Full view"), [proc] { Process::showFullView(*proc); });
    m.addSeparator();
  }
  if(auto p = mainPresenter())
    return p->fillContextMenu(m, pos, scenepos, mgr);
}

Process::GraphicsShapeItem* LayerData::makeSlotHeaderDelegate() const
{
  if(auto p = mainPresenter())
    return p->makeSlotHeaderDelegate();
  return nullptr;
}

void LayerData::updateYPositions(qreal y)
{
  m_slotY = y;
  for(const auto& p : m_layers)
    p.container->setY(y);
}

void LayerData::updateContainerHeights(qreal h) const
{
  for(const auto& p : m_layers)
    p.container->setSize({p.container->size().width(), h});
}

void LayerData::updateStartOffset(double x) const
{
  for(const auto& p : m_layers)
  {
    p.view->setPos(x, 0.);
    if(p.presenter->goesOnAfterEnd())
      updateLayerWidth(p);
  }
}

void LayerData::update() const
{
  for(const auto& p : m_layers)
    p.view->update();
}

void LayerData::setZValue(qreal z) const
{
  for(const auto& p : m_layers)
    p.container->setZValue(z);
}

QPixmap LayerData::pixmap() const noexcept
{
  if(m_layers.empty())
    return {};

  const auto& [presenter, container, view] = m_layers.front();
  QRectF area{-view->pos(), container->size()};
  // A long slot would be a line in the small picture: only what the window shows of it
  if(auto* window = getView(*view); window && area.width() > 2 * window->width())
  {
    const auto seen
        = view->mapFromScene(window->mapToScene(window->viewport()->rect()).boundingRect())
              .boundingRect();
    const double left = std::max(area.left(), seen.left());
    const double right = std::min(area.right(), seen.right());
    if(left < right)
    {
      area.setLeft(left);
      area.setRight(right);
    }
  }
  return view->pixmap(area);
}

void LayerData::disconnect(const Process::ProcessModel& proc, QObject& intervalPresenter)
{
  QObject::disconnect(
      &proc, &Process::ProcessModel::loopsChanged, &intervalPresenter, nullptr);
  QObject::disconnect(
      &proc, &Process::ProcessModel::startOffsetChanged, &intervalPresenter, nullptr);
  QObject::disconnect(
      &proc, &Process::ProcessModel::loopDurationChanged, &intervalPresenter, nullptr);
}

LayerRectItem::LayerRectItem(QGraphicsItem* parent)
    : score::ResizeableItem{parent}
{
  // this->setFlag(ItemHasNoContents, true);
}

void LayerRectItem::setSize(const QSizeF& r)
{
  if(r != m_size)
  {
    prepareGeometryChange();
    m_size = r;
    sizeChanged(m_size);

    if(r.width() <= 2 && isVisible())
      setVisible(false);
    else if(r.width() > 2 && !isVisible())
      setVisible(true);
  }
}

void LayerRectItem::setWidth(qreal w)
{
  if(w != m_size.width())
  {
    prepareGeometryChange();
    m_size.setWidth(w);
    sizeChanged(m_size);

    if(w <= 2 && isVisible())
      setVisible(false);
    else if(w > 2 && !isVisible())
      setVisible(true);
  }
}
void LayerRectItem::setHeight(qreal h)
{
  if(h != m_size.height())
  {
    prepareGeometryChange();
    m_size.setHeight(h);
    sizeChanged(m_size);
  }
}

QSizeF LayerRectItem::size() const noexcept
{
  return m_size;
}

QRectF LayerRectItem::boundingRect() const
{
  return {0., 0., m_size.width(), m_size.height()};
}

void LayerRectItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  // painter->setPen(Qt::blue);
  // painter->setBrush(Qt::NoBrush);
  // painter->drawRect(m_rect);
  painter->setPen(score::Skin::instance().DarkGray.main.pen_cosmetic);
  painter->drawLine(m_size.width(), 0., m_size.width(), m_size.height());
}

void LayerRectItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  this->setZValue(10);
}

void LayerRectItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  this->setZValue(0);
}

void LayerRectItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void LayerRectItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void LayerRectItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

}
