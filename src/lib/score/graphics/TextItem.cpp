// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TextItem.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/graphics/GraphicsItem.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QPainter>
#include <QFontMetricsF>
#include <QTextLayout>


#include <wobjectimpl.h>
W_OBJECT_IMPL(score::TextItem)
W_OBJECT_IMPL(score::SimpleTextItem)
W_OBJECT_IMPL(score::ClickableTextItem)

namespace score
{

TextItem::TextItem(QString text, QGraphicsItem* parent)
    : QGraphicsTextItem{std::move(text), parent}
{
  this->setFlag(QGraphicsItem::ItemIsFocusable);
  // The skin's canvas text, as the other texts of the canvas
  auto& skin = score::Skin::instance();
  this->setDefaultTextColor(skin.Light.color());
  QObject::connect(&skin, &score::Skin::changed, this, [this, &skin] {
    setDefaultTextColor(skin.Light.color());
  });
}

void TextItem::focusOutEvent(QFocusEvent* event)
{
  focusOut();
}

SimpleTextItem::SimpleTextItem(const score::BrushSet& col, QGraphicsItem* p)
    : QGraphicsItem{p}
    , m_color{&col}
{
  auto& skin = score::Skin::instance();
  setFont(skin.Medium8Pt);

  // The glyphs are cached into m_line, so nothing re-renders without this.
  QObject::connect(&skin, &score::Skin::changed, this, [this] { updateImpl(); });
}

QRectF SimpleTextItem::boundingRect() const
{
  return m_rect;
}

std::optional<qreal> SimpleTextItem::baseline() const noexcept
{
  static const bool vector_gui = score::AppContext().applicationSettings.vector_gui;
  if(!vector_gui)
    return std::nullopt;
  return (float)m_rect.height() - 2.;
}

void SimpleTextItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  if(const auto y = baseline())
  {
    static const auto& skin = score::Skin::instance();
    if(m_color)
      painter->setPen(m_color->pen1);
    painter->setFont(m_paintFont);
    painter->setBrush(skin.NoBrush);
    painter->drawText(QPointF{0, *y}, m_shown);
  }
  else if(!m_string.isEmpty())
  {
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->drawImage(QPointF{0, 0}, m_line);
  }
}

void SimpleTextItem::setFont(const QFont& f)
{
  // Deliberately no setStyleStrategy(PreferAntialias): that also turns on
  // subpixel glyph positioning, and these items sit at fractional device
  // offsets, which splits a pixel font's 1 px stems across two columns.
  m_font = &f;
  updateImpl();
}

const QString& SimpleTextItem::text() const noexcept
{
  return m_string;
}
void SimpleTextItem::setText(const QString& s)
{
  m_string = s;
  updateImpl();
}

void SimpleTextItem::setText(std::string_view s)
{
  m_string = QString::fromUtf8(s.data(), s.size());
  updateImpl();
}

void SimpleTextItem::setMaximumWidth(qreal w)
{
  if(w == m_maximumWidth)
    return;
  m_maximumWidth = w;
  updateImpl();
}

void SimpleTextItem::setColor(const score::BrushSet& c)
{
  m_color = &c;
  updateImpl();
}

void SimpleTextItem::updateImpl()
{
  prepareGeometryChange();

  // The skin's fonts disable merging, right for a widget label in a pixel
  // font. These carry names the user typed, in any script, so it comes back
  // on here and only here.
  m_paintFont = m_font ? *m_font : QFont{};
  m_paintFont.setStyleStrategy(QFont::StyleStrategy(
      int(m_paintFont.styleStrategy()) & ~int(QFont::NoFontMerging)));

  m_elided = false;
  m_shown = m_string;
  if(m_string.isEmpty())
  {
    m_rect = QRectF{};
    m_line = QImage{};
  }
  else
  {
    const auto layOut = [this](const QString& text, QTextLayout& layout) {
      layout.setText(text);
      layout.setFont(m_paintFont);
      layout.beginLayout();
      layout.createLine();
      layout.endLayout();
      return layout.lineAt(0);
    };

    QTextLayout layout;
    auto line = layOut(m_string, layout);
    if(m_maximumWidth > 0. && line.naturalTextWidth() > m_maximumWidth)
    {
      m_elided = true;
      const QFontMetricsF metrics{m_paintFont};
      for(qreal w = m_maximumWidth; w > 0.; w -= 4.)
      {
        m_shown = metrics.elidedText(m_string, Qt::ElideRight, w);
        line = layOut(m_shown, layout);
        if(line.naturalTextWidth() <= m_maximumWidth)
          break;
      }
    }

    const QFontMetricsF metrics{m_paintFont};
    m_rect = QRectF{0., 0., line.naturalTextWidth(), metrics.height()};
    const auto runs = line.glyphRuns();

    if(!runs.empty() && m_rect.width() > 0.)
    {
      m_line = newImage(m_rect.width(), m_rect.height());

      QPainter p{&m_line};
      auto& skin = score::Skin::instance();

      if(m_color)
        p.setPen(m_color->pen1);
      p.setBrush(skin.NoBrush);
      const QPointF origin{0., metrics.ascent() - line.ascent()};
      for(const auto& run : runs)
        p.drawGlyphRun(origin, run);
    }
    else
    {
      m_line = QImage{};
    }
  }

  update();
}

ClickableTextItem::ClickableTextItem(const score::BrushSet& brush, QGraphicsItem* parent)
    : score::SimpleTextItem{brush, parent}
{
  this->setAcceptedMouseButtons(Qt::LeftButton);
}

void ClickableTextItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  clicked();
  event->accept();
}

void ClickableTextItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}
}
