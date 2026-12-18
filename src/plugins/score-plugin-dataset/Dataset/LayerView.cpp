#include "LayerView.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Monitoring/ModeSwitch.hpp>
#include <Process/Monitoring/Paint.hpp>
#include <Process/ProcessContext.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsView>
#include <QPainter>
#include <QScrollBar>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::LayerView)

namespace Dataset
{
LayerView::LayerView(
    const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent)
    : Process::LayerView{parent}
    , m_model{m}
    , m_context{ctx}
    , m_inNode{parent && parent->type() == Process::NodeItem::Type}
{
  setFlag(ItemClipsToShape, true);
  setAcceptHoverEvents(true);

  // The mode switch: the combo box of the monitoring views
  const auto makeSwitch = [this](QStringList entries, int value) {
    auto* c = new score::QGraphicsCombo{std::move(entries), this};
    c->setRect(QRectF{0., 0., 0., Process::ModeSwitch::height});
    c->setFont(Process::ModeSwitch::font());
    c->init();
    c->setValue(value);
    c->setZValue(50.);
    return c;
  };
  m_mode = makeSwitch(
      {tr("Curves"), tr("Strip"), tr("Rows")}, int(m_model.viewMode()));
  m_mode->setToolTip(tr("Show the data as curves, as the values played at the grid's ticks, or as rows"));
  m_delta = makeSwitch({tr("Values"), tr("Δ changes")}, m_model.stripDelta() ? 1 : 0);
  m_delta->setToolTip(tr("Show in each cell its value, or how it changed since the cell before"));

  connect(m_mode, &score::QGraphicsCombo::sliderReleased, this, [this] {
    const auto v = ViewMode(std::clamp(m_mode->value(), 0, 2));
    if(v != m_model.viewMode())
      CommandDispatcher<>{m_context.commandStack}.submit(new SetViewMode{m_model, v});
  });
  connect(m_delta, &score::QGraphicsCombo::sliderReleased, this, [this] {
    const bool d = m_delta->value() == 1;
    if(d != m_model.stripDelta())
      CommandDispatcher<>{m_context.commandStack}.submit(new SetStripDelta{m_model, d});
  });
  con(m_model, &ProcessModel::viewModeChanged, this, [this](ViewMode v) {
    m_mode->setValue(int(v));
    updateSwitches();
    placePorts();
    update();
  });
  con(m_model, &ProcessModel::stripDeltaChanged, this, [this](bool d) {
    m_delta->setValue(d ? 1 : 0);
    update();
  });
  con(m_model, &ProcessModel::playheadChanged, this, [this] {
    if(currentLayout().shown == ViewMode::Rows)
      update();
  });
  const auto repaint = [this] { update(); };
  con(m_model, &ProcessModel::interpolationChanged, this, repaint);
  con(m_model, &ProcessModel::missingChanged, this, repaint);
  con(m_model, &ProcessModel::streamMissesChanged, this, repaint);
  con(m_model, &ProcessModel::sourceChanged, this, repaint);

  rebuild();
}

LayerView::~LayerView() = default;

void LayerView::rebuild()
{
  DataView::Source src;
  src.columns = m_model.outputColumns();
  src.range = m_model.range();
  if(const auto& s = m_model.stream())
    src.stream = s;
  else
    src.table = m_model.table();
  m_data.build(src);
  rebuildPorts();
  updateSwitches();
  update();
}

DataView::Options LayerView::options() const
{
  DataView::Options o;
  o.mode = m_model.viewMode();
  o.delta = m_model.stripDelta();
  o.visible = visibleRect();
  const double left = o.visible.left();
  o.chipWidth = m_mode && m_mode->isVisible()
                    ? m_mode->pos().x() + m_mode->boundingRect().width() - left
                    : 0.;
  if(m_delta && m_delta->isVisible())
    o.chipWidth = m_delta->pos().x() + m_delta->boundingRect().width() - left;
  o.name = QFileInfo{m_model.source()}.fileName();
  o.misses = m_model.streamMisses();
  if(m_inNode)
  {
    o.rightMargin = DataView::portColumn;
    o.bottomMargin = Process::NodeItemGeometry::ResizeCornerSize;
    int extra = 0;
    for(auto* outlet : m_model.outlets())
    {
      const int id = outlet->id().val();
      extra += id == ProcessModel::rowOutletId || id == ProcessModel::flagsOutletId;
    }
    o.extraOutlets = extra;
  }
  return o;
}

DataView::Emit LayerView::playback() const noexcept
{
  return {m_model.interpolation(), m_model.missing()};
}

DataView::Playhead LayerView::playhead() const noexcept
{
  return {
      .row = m_model.playheadRow(),
      .groupFirst = m_model.playedFirst(),
      .groupLast = m_model.playedLast(),
      .lastRow = m_model.lastPlayedRow()};
}

DataView::Layout LayerView::currentLayout() const
{
  return m_data.layout(boundingRect(), options());
}

QRectF LayerView::visibleRect() const
{
  const QRectF b = boundingRect();
  auto* s = scene();
  if(!s)
    return b;
  for(auto* v : s->views())
  {
    if(!v->isVisible())
      continue;
    const QRectF shown
        = mapFromScene(v->mapToScene(v->viewport()->rect()).boundingRect()).boundingRect();
    const double l = std::max(b.left(), shown.left());
    const double r = std::min(b.right(), shown.right());
    if(r > l)
      return QRectF{l, b.top(), r - l, b.height()};
  }
  return b;
}

void LayerView::watchView() const
{
  auto* s = scene();
  if(!s || s->views().isEmpty())
    return;
  auto* v = s->views().front();
  if(v == m_view.data())
    return;
  if(m_view)
    QObject::disconnect(m_view->horizontalScrollBar(), nullptr, this, nullptr);
  m_view = v;
  auto* self = const_cast<LayerView*>(this);
  connect(v->horizontalScrollBar(), &QScrollBar::valueChanged, self, [self] {
    self->updateSwitches();
    self->update();
  });
}

std::vector<double> LayerView::grid(double left, double right) const
{
  std::vector<double> g;
  if(m_grid)
    m_grid(left, right, g);
  return g;
}

void LayerView::setScale(double pxPerNs, double periodPx)
{
  if(pxPerNs == m_map.pxPerNs && periodPx == m_map.periodPx)
    return;
  m_map.pxPerNs = pxPerNs;
  m_map.periodPx = periodPx;
  update();
}

void LayerView::setGrid(Grid g)
{
  m_grid = std::move(g);
  update();
}

void LayerView::setMessage(const QString& msg)
{
  if(msg == m_message)
    return;
  m_message = msg;
  updateSwitches();
  update();
}

void LayerView::heightChanged(qreal)
{
  updateSwitches();
  placePorts();
}

void LayerView::widthChanged(qreal)
{
  updateSwitches();
  placePorts();
}

void LayerView::updateSwitches()
{
  using MS = Process::ModeSwitch;
  watchView();
  const QRectF vis = visibleRect();
  const QPointF at{vis.left() + (m_inNode ? 2. : 4.), MS::position.y()};
  const bool show = m_message.isEmpty() && m_data.laneCount() > 0
                    && MS::fits(vis.width(), height(), m_mode->boundingRect().width());
  m_mode->setPos(at);
  m_mode->setVisible(show);

  // The changes are a reading of Strip: shown with it
  bool strip = false;
  if(show)
  {
    auto o = options();
    o.chipWidth = 0.;
    strip = m_data.layout(boundingRect(), o).shown == ViewMode::Strip;
  }
  const double dx = at.x() + m_mode->boundingRect().width() + 2.;
  m_delta->setPos(dx, at.y());
  m_delta->setVisible(
      strip && vis.right() >= dx + m_delta->boundingRect().width() + 2.);
}

void LayerView::rebuildPorts()
{
  if(!m_inNode)
    return;
  for(auto* p : m_ports)
    delete p;
  m_ports.clear();

  auto& factories = m_context.app.interfaces<Process::PortFactoryList>();
  m_ports.reserve(m_model.outlets().size());
  for(auto* outlet : m_model.outlets())
  {
    auto* f = factories.get(outlet->concreteKey());
    if(!f)
      continue;
    auto* item = f->makePortItem(*outlet, m_context, this, this);
    item->setZValue(60.);
    m_ports.push_back(item);
  }
  placePorts();
}

void LayerView::placePorts()
{
  if(!m_inNode || m_ports.empty())
    return;
  const auto l = currentLayout();
  const double x = width() - DataView::portColumn;
  const QPointF c = Dataflow::PortItem::portCenter();
  constexpr double corner = Process::NodeItemGeometry::ResizeCornerSize;
  const auto& outlets = m_model.outlets();
  int lane = 0, extra = 0;
  for(std::size_t i = 0; i < m_ports.size() && i < outlets.size(); i++)
  {
    const int id = outlets[i]->id().val();
    double y{};
    if(id == ProcessModel::rowOutletId || id == ProcessModel::flagsOutletId)
    {
      y = l.footer.top() + 4. + (extra++ + 0.5) * DataView::extraOutletHeight;
    }
    else if(lane < int(l.lanes.size()))
    {
      y = l.lanes[lane++].rect.center().y();
    }
    else
    {
      y = l.body.top() + (lane++ + 0.5) * DataView::extraOutletHeight;
    }
    // Clear of the node's resize corner, however short the lanes
    y = std::min(y, height() - corner - Dataflow::PortItem::hitRadius);
    m_ports[i]->setPos(x + DataView::portColumn / 2. - c.x(), y - c.y());
  }
}

void LayerView::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const QRectF b = boundingRect();
  const auto o = options();
  std::vector<double> g;
  if(m_grid)
    m_grid(event->pos().x() - 1., event->pos().x() + 1., g);
  setToolTip(
      m_message.isEmpty() ? m_data.describe(event->pos(), b, o, m_map, playback(), g, playhead())
                          : QString{});
  Process::LayerView::hoverMoveEvent(event);
}

void LayerView::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const QRectF bounds = boundingRect();
  const QRectF exposed
      = p.hasClipping() ? p.clipBoundingRect().intersected(bounds) : bounds;
  if(exposed.isEmpty())
    return;
  watchView();

  if(!m_message.isEmpty())
  {
    const auto& skin = score::Skin::instance();
    p.setFont(skin.Medium10Pt);
    p.setPen(
        m_model.status() == ProcessModel::Status::Error ? skin.Warn1.main.pen_cosmetic
                                                        : skin.Gray.main.pen_cosmetic);
    p.drawText(
        bounds.adjusted(4., 4., -4., -4.), Qt::AlignCenter | Qt::TextWordWrap, m_message);
    return;
  }

  // No playhead: the timeline draws its own over the layer
  m_gridScratch.clear();
  if(m_grid)
    m_grid(exposed.left(), exposed.right(), m_gridScratch);
  m_data.paint(p, bounds, exposed, options(), m_map, playback(), m_gridScratch, playhead());
}
}
