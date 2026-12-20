#include "GraphicsBoxLayout.hpp"

#include <score/model/Skin.hpp>

#include <QEvent>
#include <QFontMetricsF>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QPen>

#include <algorithm>

namespace score
{
namespace
{
constexpr int layout_stretch_key = 0x5c0e;
constexpr int layout_excluded_key = 0x5c0f;
constexpr int layout_saved_scale_key = 0x5c10;

bool isLayoutStretch(const QGraphicsItem* item)
{
  return item->data(layout_stretch_key).toBool();
}
}

void setLayoutStretch(QGraphicsItem& item)
{
  item.setData(layout_stretch_key, true);
}

bool isLayoutExcluded(const QGraphicsItem& item) noexcept
{
  return item.data(layout_excluded_key).toBool();
}

QList<QGraphicsItem*> layoutItems(const QGraphicsItem& parent)
{
  auto items = parent.childItems();
  items.removeIf([](const QGraphicsItem* item) { return isLayoutExcluded(*item); });
  return items;
}

void setLayoutExcluded(QGraphicsItem& item, bool excluded)
{
  if(item.data(layout_excluded_key).toBool() == excluded)
    return;
  item.setData(layout_excluded_key, excluded);
  if(excluded)
  {
    item.setData(layout_saved_scale_key, item.scale());
    // Collapse descendants too for QGraphicsItem::childrenBoundingRect(),
    // which includes invisible items when enclosing layouts fit themselves.
    item.setScale(0.);
    item.setPos(0., 0.);
    item.setVisible(false);
  }
  else
  {
    item.setScale(item.data(layout_saved_scale_key).toDouble());
    item.setVisible(true);
  }
}

GraphicsHBoxLayout::~GraphicsHBoxLayout() { }

void GraphicsHBoxLayout::layout()
{
  double x = 0;
  const double y = 0 + m_padding;

  auto items = layoutItems(*this);
  updateChildrenRects(items);

  double max_h = 0.;
  bool first = true;
  for(auto item : std::as_const(items))
  {
    const auto r = item->boundingRect();
    max_h = std::max(max_h, r.height());
    const auto item_x = x + (first ? m_padding : spacing());
    item->setPos(item_x, y);
    x = item_x + r.width();
    first = false;
  }

  // Make them fit the height
  for(auto item : std::as_const(items))
  {
    if(auto it = dynamic_cast<score::GraphicsLayout*>(item))
    {
      QRectF cur = it->rect();
      cur.setHeight(max_h);
      it->setRect(cur);
    }
  }
}

void GraphicsHBoxLayout::centerContent()
{
  const auto items = layoutItems(*this);

  // Center things vertically
  double total_h = boundingRect().height();
  for(auto item : items)
  {
    auto h = item->boundingRect().height();
    double rem = (total_h - h) / 2.;
    item->setPos(item->pos().x(), rem);
  }

  if(items.isEmpty())
    return;
  double left = items.front()->pos().x();
  double right = left;
  for(auto item : items)
  {
    left = std::min(left, item->pos().x());
    right = std::max(right, item->pos().x() + item->boundingRect().width());
  }

  // A stretch takes the width a parent may have stretched the row to: what
  // comes after it goes to the right edge. Once done, there is none left, so
  // centering again does not move anything.
  if(auto st = std::find_if(items.begin(), items.end(), isLayoutStretch);
     st != items.end())
  {
    const double extra = rect().width() - 2. * m_padding - (right - left);
    if(extra > 0.)
    {
      for(auto it = std::next(st); it != items.end(); ++it)
        (*it)->moveBy(extra, 0.);
      right += extra;
    }
  }

  // The row as a whole, in the width a parent may have stretched it to
  if(!m_alignment)
    return;
  const double content_w = right - left;
  const double avail = std::max(content_w, rect().width() - 2. * m_padding);
  const double dx = m_padding + alignedOffset(m_alignment, avail, content_w) - left;
  for(auto item : items)
    item->moveBy(dx, 0.);
}

GraphicsVBoxLayout::~GraphicsVBoxLayout() { }

//! A column is as wide as its widest item: one that fills it is measured at its
//! smallest, as what it filled the last time is no reason to stay that wide
static void shrinkFillingItems(const QList<QGraphicsItem*>& items)
{
  for(auto item : items)
    if(auto fill = dynamic_cast<FillsWidth*>(item))
      fill->fillWidth(0.);
}

//! The width of the column: that of its widest item, the ones that fill it
//! measured at their smallest, and at least `minWidth`, e.g. the width a
//! node's title gives it. Its filling items are given it before being stacked,
//! as a wider item can be shorter, e.g. text that wraps on fewer lines.
static double fillColumn(const QList<QGraphicsItem*>& items, double minWidth)
{
  shrinkFillingItems(items);
  double max_w = 0.;
  for(auto item : items)
    max_w = std::max(max_w, item->boundingRect().width());
  for(auto item : items)
    if(auto fill = dynamic_cast<FillsWidth*>(item))
      fill->fillWidth(std::max(max_w, minWidth));
  return max_w;
}

void GraphicsVBoxLayout::layout()
{
  const double x = 0 + m_padding;
  double y = 0;

  auto items = layoutItems(*this);
  updateChildrenRects(items);
  const double max_w = fillColumn(items, minimumWidth() - 2. * m_padding);

  bool first = true;
  for(auto item : std::as_const(items))
  {
    const auto r = item->boundingRect();
    const auto item_y = y + (first ? m_padding : spacing());
    item->setPos(x, item_y);
    y = item_y + r.height();
    first = false;
  }

  // Make them fit the width
  for(auto item : std::as_const(items))
  {
    if(auto it = dynamic_cast<score::GraphicsLayout*>(item))
    {
      QRectF cur = it->rect();
      cur.setWidth(max_w);
      it->setRect(cur);
    }
  }
}

void GraphicsVBoxLayout::centerContent()
{
  const auto items = layoutItems(*this);

  // Items that fill the column: as wide as it, with the margin they have on
  // its left on their right as well
  for(auto item : items)
    if(auto fill = dynamic_cast<FillsWidth*>(item))
      fill->fillWidth(rect().width() - 2. * item->pos().x());

  // Default: against the left edge, where layout() put them
  if(!m_alignment)
    return;

  // In the width a parent may have stretched the column to
  double max_w = 0.;
  for(auto item : items)
    max_w = std::max(max_w, item->boundingRect().width());
  const double avail = std::max(max_w, rect().width() - 2. * m_padding);
  for(auto item : items)
  {
    const double w = item->boundingRect().width();
    item->setPos(m_padding + alignedOffset(m_alignment, avail, w), item->pos().y());
  }
}

GraphicsSectionLayout::~GraphicsSectionLayout() { }

void GraphicsSectionLayout::setTitle(const QString& title)
{
  m_title = title;
  setTitleFont(score::Skin::instance().Medium8Pt);
}

void GraphicsSectionLayout::updateTitleFont()
{
  // Compares the shared font data first: cheap until the skin replaces it
  if(const QFont& base = score::Skin::instance().Medium8Pt; base != m_titleFontBase)
    setTitleFont(base);
}

void GraphicsSectionLayout::setTitleFont(const QFont& base)
{
  m_titleFontBase = base;
  m_titleFont = base;
  m_titleFont.setCapitalization(QFont::AllUppercase);
  m_titleAscent = QFontMetricsF{m_titleFont}.ascent();
}

qreal GraphicsSectionLayout::titleHeight() const
{
  return m_title.isEmpty() ? 0. : QFontMetricsF{m_titleFont}.height() + 2.;
}

void GraphicsSectionLayout::layout()
{
  updateTitleFont();
  auto items = layoutItems(*this);
  updateChildrenRects(items);
  const double max_w = fillColumn(items, minimumWidth() - 2. * m_padding);

  const double x = m_padding;
  double y = m_padding + titleHeight();
  bool first = true;
  for(auto item : std::as_const(items))
  {
    const auto r = item->boundingRect();
    if(!first)
      y += spacing();
    item->setPos(x, y);
    y += r.height();
    first = false;
  }

  // Make them fit the width, like a vbox
  for(auto item : std::as_const(items))
  {
    if(auto it = dynamic_cast<score::GraphicsLayout*>(item))
    {
      QRectF cur = it->rect();
      cur.setWidth(max_w);
      it->setRect(cur);
    }
  }

  const double title_w
      = m_title.isEmpty() ? 0. : QFontMetricsF{m_titleFont}.horizontalAdvance(m_title);
  setRect({0., 0., std::max(max_w, title_w) + 2. * m_padding, y + m_padding});
}

void GraphicsSectionLayout::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  GraphicsLayout::paint(painter, option, widget);
  if(m_title.isEmpty())
    return;

  updateTitleFont();
  auto& skin = score::Skin::instance();
  painter->setFont(m_titleFont);
  painter->setPen(skin.LightGray.main.pen1);
  painter->drawText(QPointF{m_padding, m_padding + m_titleAscent}, m_title);
}

GraphicsSelectableRow::GraphicsSelectableRow(QGraphicsItem* parent)
    : GraphicsHBoxLayout{parent}
{
  // Presses on the row's controls select it too
  setFiltersChildEvents(true);
  setAcceptHoverEvents(true);
  // For the table to see background presses; ignored, so the node still drags
  setAcceptedMouseButtons(Qt::LeftButton);
}

GraphicsSelectableRow::~GraphicsSelectableRow() { }

void GraphicsSelectableRow::activate()
{
  if(onActivated)
    onActivated();
}

void GraphicsSelectableRow::setSelected(bool selected)
{
  m_selected = selected;
  update();
}

bool GraphicsSelectableRow::sceneEventFilter(QGraphicsItem* watched, QEvent* event)
{
  if(event->type() == QEvent::GraphicsSceneMousePress)
    activate();
  // The control still gets the press
  return false;
}

void GraphicsSelectableRow::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = true;
  update();
  GraphicsHBoxLayout::hoverEnterEvent(event);
}

void GraphicsSelectableRow::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = false;
  update();
  GraphicsHBoxLayout::hoverLeaveEvent(event);
}

void GraphicsSelectableRow::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  GraphicsHBoxLayout::paint(painter, option, widget);
  if(!m_selected && !m_hovered)
    return;

  // Outline, not fill, for contrast. Stays within bounds: no repaint artifacts
  auto& skin = score::Skin::instance();
  const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
  painter->setRenderHint(QPainter::Antialiasing, true);
  QColor line = m_selected ? skin.Base4.main.brush.color() : skin.Gray.main.brush.color();
  line.setAlphaF(m_selected ? 0.55 : 0.35);
  painter->setPen(QPen{line, 1.});
  painter->setBrush(Qt::NoBrush);
  painter->drawRoundedRect(r, 3., 3.);
  if(m_selected)
    painter->fillRect(QRectF{r.x() + 1., r.y() + 3., 2., r.height() - 6.}, skin.Base4);
  painter->setRenderHint(QPainter::Antialiasing, false);
}
}
