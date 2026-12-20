#include "ApplicationStyle.hpp"

#include <score/model/Skin.hpp>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QFontMetrics>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QStyleOption>
#include <QToolButton>
#include <QWidget>
#include <QtMath>

#include <algorithm>

namespace score
{
namespace
{
//! Mirrors QComboBoxPrivate::recomputeSizeHint: the policy counts as a
//! promise of an icon even before an item carries one.
bool comboHasIcon(const QComboBox& cb) noexcept
{
  if(cb.sizeAdjustPolicy() == QComboBox::AdjustToMinimumContentsLengthWithIcon)
    return true;

  const int n = cb.count();
  for(int i = 0; i < n; i++)
    if(!cb.itemIcon(i).isNull())
      return true;
  return false;
}
}

QSize ApplicationStyle::sizeFromContents(
    ContentsType type, const QStyleOption* option, const QSize& size,
    const QWidget* widget) const
{
  auto sz = QProxyStyle::sizeFromContents(type, option, size, widget);
  if(!option)
    return sz;

  switch(type)
  {
    case CT_LineEdit: {
      // QLineEdit::sizeHint applies qMax(fm.height(), qMax(14, smallIcon - 2))
      // before the style sees it. Hand back the difference.
      const int floor = qMax(14, pixelMetric(PM_SmallIconSize, option, widget) - 2);
      const int text = option->fontMetrics.height();
      if(text < floor)
        sz.rheight() -= floor - text;
      break;
    }

    case CT_ComboBox: {
      // recomputeSizeHint floors against a literal 14, not PM_SmallIconSize,
      // then raises it again for the item icon. That second floor is the
      // icon's room, not slack.
      const int text = qCeil(QFontMetricsF{option->fontMetrics}.height());
      if(text >= 14)
        break;

      int had = qMax(text, 14) + 2;
      int want = text + 2;
      if(const auto* cb = qobject_cast<const QComboBox*>(widget); cb && comboHasIcon(*cb))
      {
        const int icon = cb->iconSize().height() + 2;
        had = qMax(had, icon);
        want = qMax(want, icon);
      }
      sz.rheight() -= had - want;
      break;
    }

    default:
      break;
  }

  return sz;
}

namespace
{
//! A button that picks one of several (the current tool, the panel shown),
//! rather than one that toggles a setting: only those sit on a tile, a
//! toggle says it is on with its own icon.
bool isChoice(const QWidget* widget) noexcept
{
  auto btn = qobject_cast<const QToolButton*>(widget);
  if(!btn || !btn->defaultAction())
    return false;
  auto group = btn->defaultAction()->actionGroup();
  return group && group->isExclusive();
}
}

Surfaces surfaces(const QPalette& palette) noexcept
{
  const QColor w = palette.color(QPalette::Window);
  const bool dark = w.lightnessF() < 0.5;
  Surfaces s;
  s.panel = w;
  // The chrome stands apart from the panes by itself, without lines
  s.chrome = dark ? w.darker(200) : w.darker(112);
  s.header = dark ? w.darker(140) : w.darker(105);
  s.divider = dark ? w.lighter(150) : w.darker(125);
  return s;
}

void drawHairline(QPainter& p, QPointF from, QPointF to, const QColor& color)
{
  p.save();
  p.setRenderHint(QPainter::Antialiasing, false);
  // Width 0: a cosmetic pen, one device pixel
  p.setPen(QPen{color, 0});
  p.drawLine(from, to);
  p.restore();
}

int headerHeight() noexcept
{
  // Room for the panes' titles, in the skin's title font, and for the
  // document headers' controls
  // (before the skin exists, as the main window is built first, the titles
  // are in the application's font, in bold)
  QFont titleFont = defaultApplicationFont();
  titleFont.setBold(true);
  if(Skin::exists())
    titleFont = Skin::instance().TitleFont;
  const int title = QFontMetrics{titleFont}.height() + 4;
  const int text = QFontMetrics{QApplication::font()}.height() + 14;
  return std::max({title, text, score::scaledPixels(32)});
}

void ApplicationStyle::drawPrimitive(
    PrimitiveElement element, const QStyleOption* option, QPainter* painter,
    const QWidget* widget) const
{
  if(element == PE_PanelMenuBar && option)
  {
    // The menu bar is of the chrome around the documents, to its end
    painter->fillRect(option->rect, surfaces(QApplication::palette()).chrome);
    return;
  }
  if(element == PE_PanelButtonTool && option && (option->state & State_On)
     && (option->state & State_AutoRaise) && isChoice(widget))
  {
    // Light is the palette's orange
    QColor tile = option->palette.color(QPalette::Light);
    tile.setAlphaF(0.24);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(tile);
    painter->drawRoundedRect(QRectF(option->rect).adjusted(1, 1, -1, -1), 4, 4);
    painter->restore();
    return;
  }
  QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void ApplicationStyle::drawControl(
    ControlElement element, const QStyleOption* option, QPainter* painter,
    const QWidget* widget) const
{
  if(element == CE_MenuBarEmptyArea && option)
  {
    painter->fillRect(option->rect, surfaces(QApplication::palette()).chrome);
    return;
  }
  if(element == CE_Splitter && option)
  {
    // A line between the panes, in the panes' colour around it: the handle
    // is wider than the line only to be grabbed
    const auto s = surfaces(QApplication::palette());
    const QRect r = option->rect;
    painter->fillRect(r, s.panel);
    if(option->state & State_Horizontal)
      drawHairline(
          *painter, QPointF(r.center().x(), r.top()),
          QPointF(r.center().x(), r.bottom()), s.divider);
    else
      drawHairline(
          *painter, QPointF(r.left(), r.center().y()),
          QPointF(r.right(), r.center().y()), s.divider);
    return;
  }
  QProxyStyle::drawControl(element, option, painter, widget);
}

int ApplicationStyle::pixelMetric(
    PixelMetric metric, const QStyleOption* option, const QWidget* widget) const
{
  if(metric == PM_SplitterWidth)
    return 3;
  // Room above and below the menus' names
  if(metric == PM_MenuBarVMargin)
    return score::scaledPixels(3);
  if(metric == PM_MenuBarItemSpacing)
    return score::scaledPixels(2);
  return QProxyStyle::pixelMetric(metric, option, widget);
}
}
