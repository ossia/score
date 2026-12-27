// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "CurveView.hpp"
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Process/Style/ScenarioStyle.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/CurvePresenter.hpp>
#include <Curve/CurveStyle.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <score/graphics/GraphicsItem.hpp>

#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <qnamespace.h>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Curve::View)
namespace Curve
{
static QRectF getTextRect(const QString& txt)
{
  static auto& lay{[]() -> QFontMetricsF& {
    const auto& style = score::Skin::instance();
    static QFontMetricsF lay(style.Bold10Pt);
    return lay;
  }()};

  return lay.boundingRect(txt);
}

View::View(QGraphicsItem* parent) noexcept
    : QGraphicsItem{parent}
{
  // Paint gets the exposed rect: only that is drawn.
  this->setFlags(ItemIsFocusable | ItemUsesExtendedStyleOption);
  this->setZValue(1);
}

View::~View() { }

void View::setModel(Presenter* p, const Model* m) noexcept
{
  m_presenter = p;
  m_model = m;
  m_pyramidDirty = true;
  if(m)
  {
    connect(m, &Model::changed, this, [this] { m_pyramidDirty = true; });
    connect(m, &Model::curveReset, this, [this] { m_pyramidDirty = true; });
  }
}

void View::setDirectDraw(bool d) noexcept
{
  m_directDraw = d;
}

void View::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  if(m_selectArea != QRectF{})
  {
    const QColor sel = score::Skin::instance().Light.color();
    QColor fill = sel;
    fill.setAlpha(40);

    painter->setPen(QPen{sel, 1, Qt::DashLine, Qt::SquareCap, Qt::BevelJoin});
    painter->setBrush(fill);
    painter->drawRect(m_selectArea);
    painter->setBrush(Qt::NoBrush);
  }

  if(m_directDraw)
  {
    auto& style = m_presenter->m_style;
    painter->setPen(
        m_presenter->m_enabled ? style.PenDataset : style.PenDatasetDisabled);

    if(m_model->segments().empty())
      return;

    drawEnvelope(*painter, option ? option->exposedRect : boundingRect());
  }
}

void View::setSelectionArea(const QRectF& rect) noexcept
{
  m_selectArea = rect;
  update();
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::LeftButton)
  {
    m_pressed = true;
    m_lastScenePos = event->scenePos();
    pressed(event->scenePos());
  }
  event->accept();
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::LeftButton)
    doubleClick(event->scenePos());
  event->accept();
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  m_lastScenePos = event->scenePos();
  moved(event->scenePos());
  event->accept();
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  // The right button only opens the menu, which selects
  if(event->button() == Qt::LeftButton)
  {
    m_pressed = false;
    released(event->scenePos());
  }
  event->accept();
}

bool View::sceneEvent(QEvent* event)
{
  // The scene drops an implicit grab on a move without buttons (the button
  // was let go outside the window) and sends no release: end the drag here.
  // Also sent after every normal release, hence the flag.
  if(event->type() == QEvent::UngrabMouse && m_pressed)
  {
    m_pressed = false;
    released(m_lastScenePos);
  }
  return QGraphicsItem::sceneEvent(event);
}

void View::keyPressEvent(QKeyEvent* ev)
{
  keyPressed(ev->key());
  ev->accept();
}

void View::keyReleaseEvent(QKeyEvent* ev)
{
  keyReleased(ev->key());
  ev->accept();
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  if(m_presenter)
    m_presenter->light(event->scenePos());
}

void View::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  if(m_presenter)
    m_presenter->light(std::nullopt);
}

void View::contextMenuEvent(QGraphicsSceneContextMenuEvent* ev)
{
  contextMenuRequested(ev->screenPos(), ev->scenePos());
}

// Whatever the number of points, O(pixels log N): their envelope per column.
void View::drawEnvelope(QPainter& painter, QRectF exposed)
{
  const auto& pts = m_model->points();
  const auto sz = m_presenter->m_localRect.size();
  if(sz.width() <= 0.)
    return;

  if(m_pyramidDirty)
  {
    // Through the segments, not only their ends: a curved segment is sampled,
    // a sampled one gives its samples, so that the curve drawn without views
    // has the shape it has with them
    auto& shape = m_shape;
    shape.clear();
    shape.reserve(pts.size() + 16);
    m_chains.clear();
    for(const SegmentModel* seg : m_model->sortedSegments())
    {
      const QPointF a = seg->start(), b = seg->end();
      // Not from where the one before ends: another chain, after a hole
      if(shape.empty() || shape.back() != a)
      {
        if(!m_chains.empty())
          m_chains.back().second = shape.size();
        m_chains.emplace_back(shape.size(), shape.size());
        shape.push_back(a);
      }
      if(auto* sampled = qobject_cast<const PointArraySegment*>(seg))
      {
        for(const auto& p : sampled->mappedPoints())
          if(p.x() > a.x() && p.x() < b.x())
            shape.push_back(p);
      }
      else if(b.x() > a.x())
      {
        const auto lerp = [&](double x) {
          return a.y() + (x - a.x()) / (b.x() - a.x()) * (b.y() - a.y());
        };
        const auto curved = [&] {
          for(double t : {0.25, 0.5, 0.75})
          {
            const double x = a.x() + t * (b.x() - a.x());
            if(std::abs(seg->valueAt(x) - lerp(x)) > 1e-6)
              return true;
          }
          return false;
        }();
        if(curved)
        {
          constexpr int steps = 32;
          for(int k = 1; k < steps; k++)
          {
            const double x = a.x() + (b.x() - a.x()) * k / steps;
            shape.emplace_back(x, seg->valueAt(x));
          }
        }
      }
      shape.push_back(b);
    }
    if(!m_chains.empty())
      m_chains.back().second = shape.size();
    m_pyramid.build(shape.size(), [&](std::size_t i) { return shape[i].y(); });
    m_xs.resize(shape.size());
    for(std::size_t i = 0; i < shape.size(); i++)
      m_xs[i] = shape[i].x();
    m_pyramidDirty = false;
  }

  const double device = std::abs(painter.deviceTransform().m11());
  const auto cols = score::pixelColumns(exposed.left(), exposed.right(), device);
  if(cols.count <= 0)
    return;
  const double x0 = cols.first / sz.width();
  const double x1 = (cols.first + cols.count * cols.width) / sz.width();

  // More points than pixels: a waveform, one line per pixel column. Decided
  // for the whole curve, so that a partial repaint draws as the full one.
  if(double(m_xs.size()) > 2. * sz.width() * device)
  {
    static std::vector<QLineF> lines;
    QPen pen{painter.pen().color(), 0.};
    pen.setCosmetic(true);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(pen);
    for(const auto& [first, last] : m_chains)
    {
      const auto cx = [&](std::size_t i) { return m_xs[first + i]; };
      const auto cy = [&](std::size_t i) { return double(m_pyramid.value(first + i)); };
      score::envelopeColumns(
          last - first, cx, cy, m_pyramid, first, x0, cols.width / sz.width(), cols.count,
          lines);
      for(auto& l : lines)
        l = {l.x1() * sz.width(), (1. - l.y1()) * sz.height(), l.x2() * sz.width(),
             (1. - l.y2()) * sz.height()};
      painter.drawLines(lines.data(), int(lines.size()));
    }
    return;
  }

  static std::vector<QPointF> line;
  for(const auto& [first, last] : m_chains)
  {
    const auto cx = [&](std::size_t i) { return m_xs[first + i]; };
    const auto cy = [&](std::size_t i) { return double(m_pyramid.value(first + i)); };
    score::envelope(last - first, cx, cy, m_pyramid, first, x0, x1, cols.count, line);
    for(auto& p : line)
      p = {p.x() * sz.width(), (1. - p.y()) * sz.height()};
    painter.drawPolyline(line.data(), int(line.size()));
  }
}

void View::setDefaultWidth(double w) noexcept
{
  m_defaultW = w;
  update();
}

void View::setRect(const QRectF& theRect) noexcept
{
  prepareGeometryChange();
  m_rect = theRect;
  const bool newVisible = m_rect.width() > 5;
  if(newVisible != this->isVisible())
    setVisible(newVisible);
  update();
}

QRectF View::boundingRect() const
{
  return m_rect;
}

void View::setValueTooltip(QPointF pos, const QString& s) noexcept
{
  m_tooltip = s;
  m_tooltipPos = pos;

  if(!m_tooltip.isEmpty())
  {
    // Compute position
    auto textrect = getTextRect(m_tooltip);

    QPointF pos = QPointF{
        m_tooltipPos.x() * m_defaultW, (1. - m_tooltipPos.y()) * m_rect.height()};
    pos += {10., 10.};
    if(pos.x() + textrect.width() > 0.95 * m_defaultW)
    {
      pos.rx() -= (textrect.width() + 20);
    }
    if(pos.y() + textrect.height() > 0.95 * m_rect.height())
    {
      pos.ry() -= (textrect.height() + 10);
    }

    if(!m_tooltipItem)
    {
      m_tooltipItem = new QGraphicsSimpleTextItem{this};
      m_tooltipItem->setZValue(100);
      const auto& style = Process::Style::instance();
      m_tooltipItem->setFont(score::Skin::instance().Bold10Pt);
      m_tooltipItem->setBrush(style.IntervalBase());
    }

    m_tooltipItem->setText(m_tooltip);
    m_tooltipItem->setPos(pos);
  }
  else
  {
    delete m_tooltipItem;
    m_tooltipItem = nullptr;
  }
}

QPixmap View::pixmap(const QRectF& area) noexcept
{
  const QRect rect = (area & boundingRect()).toRect();
  if(rect.isNull() || !rect.isValid())
  {
    return QPixmap();
  }

  // Create the pixmap
  QPixmap pixmap(rect.size());
  pixmap.fill(Qt::transparent);

  // Render
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  painter.translate(-rect.topLeft());
  QStyleOptionGraphicsItem option;
  option.exposedRect = rect;
  paint(&painter, &option, nullptr);
  const auto& items = childItems();
  for(QGraphicsItem* child : items)
  {
    painter.save();
    painter.translate(child->pos());
    child->paint(&painter, nullptr, nullptr);
    painter.restore();
  }

  painter.end();

  return pixmap;
}
}
