#include "VerticalMinimap.hpp"

#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/Schematic.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/widgets/HelpInteraction.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace Scenario
{

VerticalMinimap::VerticalMinimap(
    QGraphicsView& timeline, LayerMaker makeLayer, QWidget* parent)
    : QGraphicsView{parent}
    , m_scene{nullptr}
    , m_timeline{&timeline}
    , m_makeLayer{std::move(makeLayer)}
{
  setObjectName("TimelineVerticalMinimap");
  setScene(&m_scene);
  m_scene.setItemIndexMethod(QGraphicsScene::NoIndex);
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setAlignment(Qt::AlignLeft | Qt::AlignTop);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  setFocusPolicy(Qt::NoFocus);
  setCursor(Qt::ArrowCursor);
  // The bands and what they show are drawn again when refreshed; scrolling
  // only moves the frame
  setCacheMode(QGraphicsView::CacheBackground);
  score::setHelp(
      this, tr("Overview"),
      tr("Overview\nThe whole score from top to bottom; the frame is the part "
         "shown. Drag it, click elsewhere or turn the wheel here to scroll up "
         "and down."));

  // The frame follows the timeline's scrolling and its height
  auto vsb = timeline.verticalScrollBar();
  connect(vsb, &QScrollBar::valueChanged, this, [this] { viewport()->update(); });
  connect(vsb, &QScrollBar::rangeChanged, this, [this] { layoutContent(); });
}

VerticalMinimap::~VerticalMinimap()
{
  clear();
}

void VerticalMinimap::clear()
{
  for(auto& l : m_layers)
  {
    QObject::disconnect(l.destroyed);
    delete l.item;
  }
  m_layers.clear();
  m_bands.clear();
  refresh();
}

void VerticalMinimap::setActive(bool b)
{
  setVisible(b);
  layoutContent();
}

double VerticalMinimap::top() const
{
  if(!m_timeline)
    return 0.;
  // Where the timeline draws its main interval, scrolled to the top
  return std::clamp(m_intervalY - m_timeline->sceneRect().top(), 0., height() / 4.);
}

void VerticalMinimap::setContent(
    std::vector<Band> bands, double durationImpl, double intervalImpl)
{
  if(bands == m_bands && durationImpl == m_durationImpl && intervalImpl == m_intervalImpl)
    return;
  m_bands = std::move(bands);
  m_durationImpl = durationImpl;
  m_intervalImpl = intervalImpl;

  // The layers of the processes no longer shown go
  for(auto it = m_layers.begin(); it != m_layers.end();)
  {
    if(ossia::none_of(m_bands, [&](const Band& b) { return b.process == it->process; }))
    {
      QObject::disconnect(it->destroyed);
      delete it->item;
      it = m_layers.erase(it);
    }
    else
      ++it;
  }
  // and the new ones get one, if their process draws one. Those which do not
  // are listed too: whatever a band points to is forgotten when destroyed.
  for(const Band& b : m_bands)
  {
    if(!b.process)
      continue;
    if(ossia::any_of(m_layers, [&](const Layer& l) { return l.process == b.process; }))
      continue;
    Process::MiniLayer* item = m_makeLayer ? m_makeLayer(*b.process) : nullptr;
    if(item)
    {
      // Drawn again only when refreshed: not as the timeline scrolls
      item->setCacheMode(QGraphicsItem::DeviceCoordinateCache);
      m_scene.addItem(item);
    }
    Layer l{b.process, item, {}};
    l.destroyed = connect(
        b.process, &Process::ProcessModel::identified_object_destroying, this,
        [this, proc = b.process] {
      for(auto it = m_layers.begin(); it != m_layers.end(); ++it)
        if(it->process == proc)
        {
          delete it->item;
          m_layers.erase(it);
          break;
        }
      for(auto& band : m_bands)
        if(band.process == proc)
          band.process = nullptr;
    });
    m_layers.push_back(std::move(l));
  }
  layoutContent();
}

QRectF VerticalMinimap::contentRect() const
{
  if(!m_timeline)
    return {};
  // From the main interval to the end of its lowest slot: nothing is
  // left empty above and below. As much as is shown when it has no slot.
  double bottom = m_intervalY;
  for(const Band& b : m_bands)
    bottom = std::max(bottom, b.top + b.height);
  if(bottom <= m_intervalY)
    bottom += m_timeline->viewport()->height();
  const QRectF scene = m_timeline->sceneRect();
  return QRectF{scene.left(), m_intervalY, scene.width(), bottom - m_intervalY};
}

QRectF VerticalMinimap::visibleRect() const
{
  if(!m_timeline)
    return {};
  const QRect vp = m_timeline->viewport()->rect();
  return m_timeline->mapToScene(vp).boundingRect();
}

double VerticalMinimap::verticalScale() const
{
  const auto content = contentRect();
  if(content.height() <= 0.)
    return 0.;
  return (height() - top()) / content.height();
}

double VerticalMinimap::toStrip(double sceneY) const
{
  return top() + (sceneY - contentRect().top()) * verticalScale();
}

QRectF VerticalMinimap::frameRect() const
{
  const auto vis = visibleRect();
  const double first = std::min(this->top(), double(height()));
  const double top = std::clamp(toStrip(vis.top()), first, double(height()));
  const double bottom = std::clamp(toStrip(vis.bottom()), top, double(height()));
  return QRectF{0., top, double(width()), bottom - top};
}

void VerticalMinimap::layoutContent()
{
  if(isHidden())
    return;
  m_scene.setSceneRect(QRectF{0, 0, double(width()), double(height())});
  const double ys = verticalScale();
  const double w = width();
  for(auto& l : m_layers)
  {
    if(!l.item)
      continue;
    auto band = ossia::find_if(m_bands, [&](const Band& b) { return b.process == l.process; });
    if(band == m_bands.end())
      continue;
    l.item->setPos(0., toStrip(band->top));
    l.item->setWidth(w);
    l.item->setHeight(std::max(band->height * ys, 1.));
    l.item->setZoomRatio(w > 0. && m_durationImpl > 0. ? m_durationImpl / w : 1.);
    l.item->setVerticalScale(std::max(ys, 1e-6));
  }
  refresh();
}

void VerticalMinimap::refresh()
{
  resetCachedContent();
  for(auto& l : m_layers)
    if(l.item)
      l.item->update();
  viewport()->update();
}

VerticalMinimap::Travel VerticalMinimap::travel() const
{
  const double room = std::max(0., height() - top());
  const double frame = std::clamp(visibleRect().height() * verticalScale(), 0., room);
  return {frame, room - frame};
}

QSize VerticalMinimap::sizeHint() const
{
  return {score::scaledPixels(56), 200};
}

QSize VerticalMinimap::minimumSizeHint() const
{
  // Not the one of a view with scroll bars, which can be wider
  return {sizeHint().width(), QGraphicsView::minimumSizeHint().height()};
}

void VerticalMinimap::resizeEvent(QResizeEvent* e)
{
  QGraphicsView::resizeEvent(e);
  layoutContent();
}

QColor VerticalMinimap::bandColor()
{
  const QColor bg = Process::Style::instance().MinimapBackground().color();
  return bg.lightnessF() < 0.5 ? bg.lighter(135) : bg.darker(108);
}

void VerticalMinimap::drawBackground(QPainter* p, const QRectF&)
{
  const auto& sk = Process::Style::instance();
  const QColor bg = sk.MinimapBackground().color();
  p->fillRect(sceneRect(), bg);
  // Above the main interval, as beside it
  p->fillRect(QRectF{0., 0., double(width()), top()}, sk.Background());

  // The slots, set apart from the empty space around them
  const QColor band = bandColor();
  const double ys = verticalScale();
  // Across the interval's duration, in the strip's
  const double intervalWidth = m_durationImpl > 0.
                                   ? width() * m_intervalImpl / m_durationImpl
                                   : double(width());
  for(const Band& b : m_bands)
  {
    const QRectF r{
        0., toStrip(b.top), double(width()), std::max(b.height * ys, 1.)};
    p->fillRect(r, band);
    // A process with no mini layer of its own, drawn small
    if(b.process
       && ossia::none_of(
           m_layers, [&](const Layer& l) { return l.item && l.process == b.process; }))
      Process::paintSchematic(
          *p, *b.process, QRectF{r.left(), r.top(), intervalWidth, r.height()},
          TimeVal{int64_t(m_intervalImpl)});
  }
}

void VerticalMinimap::setInterval(double sceneY, const QColor& color)
{
  if(sceneY == m_intervalY && color == m_intervalColor)
    return;
  m_intervalY = sceneY;
  m_intervalColor = color;
  layoutContent();
}

void VerticalMinimap::drawForeground(QPainter* p, const QRectF&)
{
  const auto& sk = Process::Style::instance();
  const QRectF f = frameRect();
  // Light enough for what it frames to show through
  QColor fill = sk.MinimapPen().color();
  fill.setAlphaF(0.12);
  p->fillRect(f, fill);
  p->setRenderHint(QPainter::Antialiasing, false);
  p->setPen(sk.MinimapPen());
  p->setBrush(Qt::NoBrush);
  p->drawRect(f.adjusted(0.5, 0.5, -0.5, -0.5));

  // The main interval, which goes on from the timeline
  if(m_intervalColor.isValid())
    p->fillRect(QRectF{0., std::round(top()) - 1., double(width()), 2.}, m_intervalColor);
}

void VerticalMinimap::mousePressEvent(QMouseEvent* e)
{
  if(e->button() != Qt::LeftButton)
    return QGraphicsView::mousePressEvent(e);
  const QRectF f = frameRect();
  const double y = e->position().y();
  // In the frame: dragged from where it was taken, once the mouse moves.
  // Elsewhere: centred there.
  const auto [frame, length] = travel();
  const auto* vsb = m_timeline ? m_timeline->verticalScrollBar() : nullptr;
  const double range = vsb ? vsb->maximum() - vsb->minimum() : 0.;
  if(y >= f.top() && y <= f.bottom() && range > 0.)
  {
    m_grab = y - top() - (vsb->value() - vsb->minimum()) / range * length;
  }
  else
  {
    m_grab = frame / 2.;
    mouseMoveEvent(e);
  }
  e->accept();
}

void VerticalMinimap::mouseMoveEvent(QMouseEvent* e)
{
  if(!m_grab)
    return QGraphicsView::mouseMoveEvent(e);
  const double ys = verticalScale();
  if(ys <= 0.)
    return;
  const double top = e->position().y() - m_grab;
  auto vsb = m_timeline ? m_timeline->verticalScrollBar() : nullptr;
  const double length = travel().length;
  if(!vsb || length <= 0.)
    return;
  // As a scroll bar: the margins the timeline has on both sides, which are not
  // in the strip, are scrolled through on the way and not all at once
  const double at = std::clamp((e->position().y() - *m_grab - top()) / length, 0., 1.);
  vsb->setValue(vsb->minimum() + qRound(at * (vsb->maximum() - vsb->minimum())));
  e->accept();
}

void VerticalMinimap::mouseReleaseEvent(QMouseEvent* e)
{
  if(!m_grab)
    return QGraphicsView::mouseReleaseEvent(e);
  m_grab.reset();
  e->accept();
}

void VerticalMinimap::wheelEvent(QWheelEvent* e)
{
  if(!m_timeline)
    return;
  // As over the timeline's own scroll bar, which is hidden and so takes no
  // events: by its lines for a wheel, by the pixel for a touchpad
  auto vsb = m_timeline->verticalScrollBar();
  const double dy = !e->pixelDelta().isNull()
                        ? e->pixelDelta().y()
                        : e->angleDelta().y() / 120. * QApplication::wheelScrollLines()
                              * vsb->singleStep();
  vsb->setValue(vsb->value() - qRound(dy));
  e->accept();
}
}
