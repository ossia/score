#include "NodalOverview.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Scenario/Document/Interval/NodeDiagram.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <QChildEvent>
#include <QContextMenuEvent>
#include <QEvent>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QTimer>
#include <QWheelEvent>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <vector>

namespace Scenario
{
namespace
{
constexpr auto modeKey = "Nodes/Overview";
//! The overview's room in the view, before scaling
constexpr int overviewWidth = 200;
constexpr int overviewHeight = 140;
constexpr int overviewMargin = 10;
//! Around the world, inside the overview's edge
constexpr double padding = 6.;

//! Read once: the overviews ask for it at every change of the canvas
int& currentMode()
{
  static int mode = QSettings{}.value(modeKey, int(NodalOverview::Automatic)).toInt();
  return mode;
}
//! Those of the documents open, for the GUI thread
std::vector<NodalOverview*>& overviews()
{
  static std::vector<NodalOverview*> v;
  return v;
}
}

NodalOverview::Mode NodalOverview::mode()
{
  const int m = currentMode();
  return (m >= int(Automatic) && m <= int(Hidden)) ? Mode(m) : Automatic;
}

void NodalOverview::setMode(Mode m)
{
  currentMode() = int(m);
  QSettings{}.setValue(modeKey, int(m));
  for(auto o : overviews())
    o->refresh();
}

NodalOverview::NodalOverview(NodeCanvas& canvas, QGraphicsView& view)
    // Over the viewport and not in it: with OpenGL, the view gets another one
    // each time playback starts or stops
    : QWidget{&view}
    , m_canvas{&canvas}
    , m_alive{&canvas.canvasObject()}
    , m_view{&view}
{
  setObjectName("NodalOverview");
  setAttribute(Qt::WA_NoSystemBackground);
  setCursor(Qt::ArrowCursor);
  // Else the moves over it go to the nodes below
  setMouseTracking(true);
  score::setHelp(
      this, tr("Overview"),
      tr("Overview\nAll the nodes, with the part of the canvas shown framed. "
         "Click or drag in it to bring that part to the middle of the view, "
         "turn the wheel to zoom."));
  view.installEventFilter(this);
  overviews().push_back(this);
  // Nodes added, moved, resized, the canvas panned or zoomed
  if(auto scene = view.scene())
    connect(scene, &QGraphicsScene::changed, this, [this] { refresh(); });
  place();
  refresh();
}

NodalOverview::~NodalOverview()
{
  ossia::remove_erase(overviews(), this);
  if(m_view)
    m_view->removeEventFilter(this);
}

QRectF NodalOverview::shownRect() const
{
  if(!canvas() || !m_view)
    return {};
  const QRect vp = m_view->viewport()->rect();
  return m_canvas->nodeContainer()
      .mapFromScene(m_view->mapToScene(vp))
      .boundingRect();
}

QRectF NodalOverview::worldRect() const
{
  if(!canvas())
    return {};
  if(m_dragging && m_dragWorld.isValid())
    return m_dragWorld;
  QRectF world = shownRect();
  for(const QGraphicsItem* node : m_canvas->nodeItems())
    world = world.united(node->mapRectToParent(node->boundingRect()));
  return world;
}

bool NodalOverview::someNodeHidden() const
{
  if(!canvas())
    return false;
  const QRectF shown = shownRect();
  return std::any_of(
      m_canvas->nodeItems().begin(), m_canvas->nodeItems().end(),
      [&](const QGraphicsItem* node) {
    return !shown.contains(node->mapRectToParent(node->boundingRect()));
  });
}

void NodalOverview::refresh()
{
  bool show{};
  switch(mode())
  {
    case Always:
      show = true;
      break;
    case Hidden:
      show = false;
      break;
    case Automatic:
      // Kept while dragging in it, even once everything is in view
      show = m_dragging || someNodeHidden();
      break;
  }
  // isHidden, as the document may not be the one shown
  if(show == isHidden())
    setVisible(show);
  if(show)
    update();
}

void NodalOverview::place()
{
  if(!m_view)
    return;
  const QRect vp = m_view->viewport()->geometry();
  const int w = std::min(score::scaledPixels(overviewWidth), vp.width() / 3);
  const int h = std::min(score::scaledPixels(overviewHeight), vp.height() / 3);
  const int m = score::scaledPixels(overviewMargin);
  setGeometry(vp.right() - m - w + 1, vp.bottom() - m - h + 1, w, h);
}

namespace
{
struct Mapping
{
  QRectF world;
  double scale{};
  QPointF offset;
};
Mapping mapping(const QRectF& world, const QSize& size)
{
  Mapping m{world, 0., {}};
  const double w = size.width() - 2. * padding;
  const double h = size.height() - 2. * padding;
  if(world.width() <= 0. || world.height() <= 0. || w <= 0. || h <= 0.)
    return m;
  m.scale = std::min(w / world.width(), h / world.height());
  // Centred in the overview
  m.offset = QPointF{
      padding + (w - world.width() * m.scale) / 2.,
      padding + (h - world.height() * m.scale) / 2.};
  return m;
}
}

QPointF NodalOverview::toOverview(QPointF canvas) const
{
  const auto m = mapping(worldRect(), size());
  return m.offset + (canvas - m.world.topLeft()) * m.scale;
}

QPointF NodalOverview::toCanvas(QPointF overview) const
{
  const auto m = mapping(worldRect(), size());
  if(m.scale <= 0.)
    return m.world.center();
  return m.world.topLeft() + (overview - m.offset) / m.scale;
}

void NodalOverview::centerOn(QPointF overviewPos)
{
  if(!canvas() || !m_view)
    return;
  // The canvas point under the pointer goes to the middle of the view
  const QPointF target = toCanvas(overviewPos);
  const QPointF targetScene = m_canvas->nodeContainer().mapToScene(target);
  const QPointF middleScene = m_view->mapToScene(m_view->viewport()->rect().center());
  const auto& item = m_canvas->canvasItem();
  m_canvas->panBy(item.mapFromScene(middleScene) - item.mapFromScene(targetScene));
}

bool NodalOverview::eventFilter(QObject* obj, QEvent* e)
{
  // The view was resized, or got a new viewport, which goes over what is there.
  // On the next turn: this comes before the view lays its viewport out.
  if(m_view && obj == m_view
     && (e->type() == QEvent::Resize
         || (e->type() == QEvent::ChildAdded
             && static_cast<QChildEvent*>(e)->child() != this)))
  {
    QTimer::singleShot(0, this, [this] {
      place();
      raise();
      refresh();
    });
  }
  return QWidget::eventFilter(obj, e);
}

void NodalOverview::paintEvent(QPaintEvent*)
{
  if(!canvas())
    return;
  const auto& sk = Process::Style::instance();
  QPainter p{this};
  p.setRenderHint(QPainter::Antialiasing, false);

  // A panel of the minimap's colours over the canvas
  QColor bg = sk.MinimapBackground().color();
  bg.setAlphaF(0.9);
  p.fillRect(rect(), bg);
  p.setPen(sk.MinimapPen());
  p.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));

  const auto m = mapping(worldRect(), size());
  if(m.scale <= 0.)
    return;
  const auto map = [&](const QRectF& r) {
    return QRectF{m.offset + (r.topLeft() - m.world.topLeft()) * m.scale, r.size() * m.scale};
  };

  // The cables under the nodes
  p.setRenderHint(QPainter::Antialiasing, true);
  const auto& nodes = m_canvas->nodeItems();
  const auto nodeRect = [&](int i) {
    const QGraphicsItem* item = nodes[i];
    return map(item->mapRectToParent(item->boundingRect()));
  };
  for(const auto& link : m_canvas->links())
  {
    const auto from = nodeRect(link.from), to = nodeRect(link.to);
    const auto type = Process::portBrush(link.outlet.type()).color();
    paintSmallCable(
        p, {from.right(), from.center().y()}, {to.left(), to.center().y()},
        Process::mix(sk.MinimapBackground().color(), type, link.cable.enabled() ? 0.7 : 0.3));
  }
  p.setRenderHint(QPainter::Antialiasing, false);

  // The nodes, by what they output; the selected ones edged in the accent
  QColor accent = palette().color(QPalette::Highlight);
  accent.setAlphaF(1.);
  for(const Process::NodeItem* node : m_canvas->nodeItems())
  {
    const QGraphicsItem* item = node;
    const QRectF r = map(item->mapRectToParent(item->boundingRect()));
    const QRectF drawn{r.topLeft(), r.size().expandedTo(QSizeF{2., 2.})};
    QColor fill = Process::portBrush(nodeType(node->model())).color();
    // Opaque, so that no cable goes through the nodes
    if(!node->isNodeSelected())
      fill = Process::mix(sk.MinimapBackground().color(), fill, 0.6);
    p.fillRect(drawn, fill);
    if(node->isNodeSelected())
    {
      p.setPen(QPen{accent, 2.});
      p.setBrush(Qt::NoBrush);
      p.drawRect(drawn.adjusted(-1., -1., 1., 1.));
    }
  }

  // The part shown
  QColor frameFill = sk.MinimapBrush().color();
  frameFill.setAlphaF(0.35);
  const QRectF frame = map(shownRect()).intersected(QRectF(rect()).adjusted(1, 1, -1, -1));
  p.fillRect(frame, frameFill);
  p.setPen(sk.MinimapPen());
  p.setBrush(Qt::NoBrush);
  p.drawRect(frame.adjusted(0.5, 0.5, -0.5, -0.5));
}

void NodalOverview::mousePressEvent(QMouseEvent* e)
{
  e->accept();
  if(e->button() != Qt::LeftButton)
    return;
  m_dragWorld = worldRect();
  m_dragging = true;
  centerOn(e->position());
}

void NodalOverview::mouseMoveEvent(QMouseEvent* e)
{
  e->accept();
  if(m_dragging)
    centerOn(e->position());
}

void NodalOverview::mouseReleaseEvent(QMouseEvent* e)
{
  e->accept();
  if(!m_dragging || e->button() != Qt::LeftButton)
    return;
  m_dragging = false;
  m_dragWorld = {};
  refresh();
}

void NodalOverview::mouseDoubleClickEvent(QMouseEvent* e)
{
  mousePressEvent(e);
}

void NodalOverview::wheelEvent(QWheelEvent* e)
{
  e->accept();
  // The steps of the wheel over the canvas
  if(canvas() && e->angleDelta().y() != 0)
    m_canvas->zoomBy(e->angleDelta().y() / 120.);
}

void NodalOverview::contextMenuEvent(QContextMenuEvent* e)
{
  e->accept();
}
}
