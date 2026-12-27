#include "ApplicationStyle.hpp"

#include <score/model/Skin.hpp>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QAbstractItemDelegate>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QStyleOptionComplex>
#include <QComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QListView>
#include <QScreen>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QStyleOption>
#include <QToolButton>
#include <QWidget>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace score
{
namespace
{
//! Between the names of a table's columns and their edges, over the wrapped
//! style's margin
int headerPad() noexcept
{
  return score::scaledPixels(5);
}

//! Room above and below a menu's rows, over the wrapped style's
int menuRowPad() noexcept
{
  return score::scaledPixels(2);
}

//! A combo box's list in columns: laid out again as soon as it is shown or
//! resized. Qt defers it by a tenth of a second, or not at all if a layout
//! was already pending: the columns then keep the height the list had for
//! the previous font, with empty room below them.
struct ComboListRelayout final : QObject
{
  using QObject::QObject;
  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if(ev->type() == QEvent::Show || ev->type() == QEvent::Resize)
      static_cast<QAbstractItemView*>(obj)->doItemsLayout();
    return false;
  }
};

/**
 * @brief The rows of a combo box's list, drawn as the rows of a menu: the
 * popup's surface, the selection, a tick by the current value.
 *
 * QComboMenuDelegate does that only with SH_ComboBox_Popup, which also
 * places the list over the field.
 */
class ComboRowDelegate final : public QAbstractItemDelegate
{
public:
  explicit ComboRowDelegate(QComboBox* combo)
      : QAbstractItemDelegate{combo}
      , m_combo{combo}
  {
  }

  void paint(
      QPainter* painter, const QStyleOptionViewItem& option,
      const QModelIndex& index) const override
  {
    const auto opt = menuOption(option, index);
    m_combo->style()->drawControl(QStyle::CE_MenuItem, &opt, painter, m_combo);
  }

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
  {
    const auto opt = menuOption(option, index);
    QSize sz = m_combo->style()->sizeFromContents(
        QStyle::CT_MenuItem, &opt, opt.fontMetrics.size(Qt::TextSingleLine, opt.text),
        m_combo);
    // A list picked from with the mouse: rows a little taller than a menu's
    if(opt.menuItemType != QStyleOptionMenuItem::Separator)
      sz.rheight() += 2 * menuRowPad();
    return sz;
  }

private:
  QStyleOptionMenuItem
  menuOption(const QStyleOptionViewItem& option, const QModelIndex& index) const
  {
    QStyleOptionMenuItem opt;
    opt.initFrom(m_combo);
    opt.palette = option.palette;
    opt.state = QStyle::State_None;
    if((option.state & QStyle::State_Enabled) && (index.flags() & Qt::ItemIsEnabled))
      opt.state |= QStyle::State_Enabled;
    if(option.state & QStyle::State_Selected)
      opt.state |= QStyle::State_Selected;
    // As QComboBoxDelegate::isSeparator
    if(index.data(Qt::AccessibleDescriptionRole).toString() == QLatin1String("separator"))
      opt.menuItemType = QStyleOptionMenuItem::Separator;
    else
      opt.menuItemType = QStyleOptionMenuItem::Normal;
    opt.checkType = QStyleOptionMenuItem::NonExclusive;
    if(const auto check = index.data(Qt::CheckStateRole); check.isValid())
      opt.checked = check.toInt() == Qt::Checked;
    else
      opt.checked = m_combo->currentIndex() == index.row()
                    && m_combo->rootModelIndex() == index.parent();
    const auto deco = index.data(Qt::DecorationRole);
    if(deco.canConvert<QIcon>())
      opt.icon = qvariant_cast<QIcon>(deco);
    opt.text = index.data(Qt::DisplayRole).toString().replace(u'&', QLatin1String("&&"));
    opt.font = m_combo->font();
    if(const auto f = index.data(Qt::FontRole); f.isValid())
      opt.font = qvariant_cast<QFont>(f);
    opt.fontMetrics = QFontMetrics{opt.font};
    opt.maxIconWidth = option.decorationSize.width() + 4;
    opt.reservedShortcutWidth = 0;
    opt.rect = option.rect;
    opt.menuRect = option.rect;
    return opt;
  }

  QComboBox* m_combo{};
};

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

    case CT_HeaderSection:
      // The names in from the edges, a little room above and below
      sz.rwidth() += 2 * headerPad();
      sz.rheight() += score::scaledPixels(4);
      break;

    case CT_MenuItem:
      // Rows a little apart; separators keep their height
      if(auto mi = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
         mi && mi->menuItemType != QStyleOptionMenuItem::Separator)
        sz.rheight() += 2 * menuRowPad();
      break;

    default:
      break;
  }

  return sz;
}

namespace
{
//! A button that picks one of several (the current tool, the panel shown),
//! rather than one that toggles a setting: those sit on the stronger tile.
bool isChoice(const QWidget* widget) noexcept
{
  auto btn = qobject_cast<const QToolButton*>(widget);
  if(!btn || !btn->defaultAction())
    return false;
  auto group = btn->defaultAction()->actionGroup();
  return group && group->isExclusive();
}
}

void paintButtonTile(
    QPainter& p, const QRectF& r, const QPalette& palette, ButtonTile tile)
{
  if(tile == ButtonTile::None || r.isEmpty())
    return;
  QColor color = tile == ButtonTile::On
                     ? accent(palette)
                     : palette.color(QPalette::Active, QPalette::ButtonText);
  color.setAlphaF(
      tile == ButtonTile::On        ? 0.24
      : tile == ButtonTile::Pressed ? 0.18
                                    : 0.09);
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawRoundedRect(r, 4., 4.);
  p.restore();
}

QColor accent(const QPalette& palette) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  QColor c = palette.color(QPalette::Accent);
#else
  QColor c = palette.color(QPalette::Highlight);
#endif
  c.setAlpha(255);
  return c;
}

QColor mix(const QColor& a, const QColor& b, double t) noexcept
{
  return QColor::fromRgbF(
      a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
      a.blueF() + (b.blueF() - a.blueF()) * t, a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}

bool hasBold(const QFont& font)
{
  // Asked when painting: the font database is read once per family, as the
  // fonts score uses do not change while it runs
  static std::vector<std::pair<QString, bool>> known;
  const QString family = QFontInfo{font}.family();
  for(const auto& [f, bold] : known)
    if(f == family)
      return bold;
  const auto styles = QFontDatabase::styles(family);
  const bool bold = std::any_of(styles.cbegin(), styles.cend(), [&](const QString& style) {
    return QFontDatabase::weight(family, style) >= QFont::DemiBold;
  });
  known.emplace_back(family, bold);
  return bold;
}

namespace
{

double luminance(const QColor& c) noexcept
{
  const auto lin = [](double v) {
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

QColor opaque(QColor c) noexcept
{
  c.setAlpha(255);
  return c;
}

//! The least mix of a towards ink that stands out from both a and b
QColor edgeBetween(
    const QColor& a, const QColor& b, const QColor& ink, double ratio) noexcept
{
  QColor e = a;
  for(double t = 0.12; t <= 0.6; t += 0.02)
  {
    e = mix(a, ink, t);
    if(contrast(e, a) >= ratio && contrast(e, b) >= ratio)
      break;
  }
  return e;
}
}

double contrast(const QColor& a, const QColor& b) noexcept
{
  const double la = luminance(a), lb = luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor readable(const QColor& fg, const QColor& bg, double ratio) noexcept
{
  if(contrast(fg, bg) >= ratio)
    return fg;
  // Away from the background: lighter on a dark one, darker on a light one
  const bool up = luminance(bg) < 0.18;
  float h{}, sat{}, l{}, a{};
  fg.getHslF(&h, &sat, &l, &a);
  QColor c = fg;
  for(int i = 1; i <= 20; i++)
  {
    const float nl = up ? l + (1.f - l) * i / 20.f : l * (1.f - i / 20.f);
    c = QColor::fromHslF(h, sat, nl, a);
    if(contrast(c, bg) >= ratio)
      break;
  }
  // In 8-bit RGB, as the palette's colours: QColor compares the spec and the
  // 16 bits of each channel
  return QColor::fromRgba(c.rgba());
}

QColor inkOn(const QPalette& palette, const QColor& bg) noexcept
{
  QColor best;
  double bestRatio = 0.;
  for(auto role :
      {QPalette::Text, QPalette::HighlightedText, QPalette::WindowText, QPalette::ButtonText,
       QPalette::Base, QPalette::Window})
  {
    const QColor c = opaque(palette.color(role));
    if(const double r = contrast(c, bg); r > bestRatio)
    {
      best = c;
      bestRatio = r;
    }
  }
  return best;
}

SelectionColors selection(const QPalette& palette, const QColor& surface) noexcept
{
  SelectionColors s;
  s.fill = mix(opaque(surface), accent(palette), 0.30);
  s.ink = readable(inkOn(palette, s.fill), s.fill, 4.5);
  return s;
}

QColor quietEdge(const QPalette& palette) noexcept
{
  return edgeBetween(
      opaque(palette.color(QPalette::Base)), opaque(palette.color(QPalette::Window)),
      opaque(palette.color(QPalette::Text)), 1.45);
}

QColor accentInk(const QPalette& palette) noexcept
{
  const QColor w = opaque(palette.color(QPalette::Window));
  const QColor acc = accent(palette);
  const QColor bg = w.lightnessF() < 0.5 ? w : mix(w, acc, 0.24);
  return readable(acc, bg, 3.0);
}

Surfaces surfaces(const QPalette& palette) noexcept
{
  const QColor w = opaque(palette.color(QPalette::Window));
  const QColor base = opaque(palette.color(QPalette::Base));
  const bool dark = w.lightnessF() < 0.5;
  Surfaces s;
  s.panel = w;
  // The chrome stands apart from the panes by itself, without lines
  s.chrome = dark ? w.darker(200) : w.darker(112);
  s.header = dark ? w.darker(140) : w.darker(105);
  // A pane near black has little to darken in proportion: its levels go
  // towards black instead, as far apart as the default skin's
  if(dark && contrast(w, s.header) < 1.09)
  {
    s.header = mix(w, Qt::black, 0.5);
    s.chrome = mix(w, Qt::black, 0.85);
  }
  s.divider = dark ? w.lighter(150) : w.darker(125);
  // Popups come forward: lighter than the pane on a dark skin, the field's
  // white-ish on a light one
  s.popup = dark ? w.lighter(118) : (base.lightnessF() > w.lightnessF() ? base : w.lighter(104));
  s.popupEdge
      = edgeBetween(s.popup, w, opaque(palette.color(QPalette::WindowText)), 1.6);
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

constexpr qreal radius = 4.;
namespace
{

//! The edge of a field or a button: quiet, stronger under the mouse, the
//! accent with the focus
QColor edge(const QStyleOption& o, bool focusable = true) noexcept
{
  const auto& pal = o.palette;
  const QColor quiet = quietEdge(pal);
  if(!(o.state & QStyle::State_Enabled))
    return mix(quiet, pal.color(QPalette::Window), 0.5);
  if(focusable && (o.state & QStyle::State_HasFocus))
    return accent(pal);
  if(o.state & QStyle::State_MouseOver)
    return mix(quiet, pal.color(QPalette::Text), 0.25);
  return quiet;
}

//! The focus came from the keyboard: show where it is
bool keyboardFocus(const QStyleOption& o) noexcept
{
  return (o.state & QStyle::State_HasFocus) && (o.state & QStyle::State_KeyboardFocusChange);
}

//! The resting face of a check box or a radio button, a step off the pane
QColor indicatorFace(const QStyleOption& o) noexcept
{
  const auto& pal = o.palette;
  return mix(pal.color(QPalette::Window), pal.color(QPalette::ButtonText), 0.06);
}

//! A button's face: a step above the window, lighter under the mouse, in
//! the accent when pressed or checked
QColor face(const QStyleOption& o) noexcept
{
  const auto& pal = o.palette;
  const QColor window = pal.color(QPalette::Window);
  const QColor text = pal.color(QPalette::ButtonText);
  if(!(o.state & QStyle::State_Enabled))
    return mix(window, text, 0.03);
  if(o.state & (QStyle::State_Sunken | QStyle::State_On))
    return mix(window, accent(pal), 0.35);
  if(o.state & QStyle::State_MouseOver)
    return mix(window, text, 0.12);
  return mix(window, text, 0.06);
}

void roundedBox(
    QPainter& p, const QRectF& r, const QColor& fill, const QColor& line,
    qreal radius = ::score::radius)
{
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(line.isValid() ? QPen{line, 1.} : QPen{Qt::NoPen});
  p.setBrush(fill.isValid() ? QBrush{fill} : QBrush{Qt::NoBrush});
  p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
  p.restore();
}

//! A chevron, as the arrows of the combo boxes and spin boxes
void chevron(QPainter& p, const QRectF& r, bool down, const QColor& c, qreal size = 0.36)
{
  const qreal w = std::min(r.width(), r.height()) * size;
  const QPointF ctr = r.center();
  const qreal h = w / 2.;
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen{c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
  if(down)
    p.drawPolyline(QPolygonF{
        {ctr.x() - w / 2., ctr.y() - h / 2.},
        {ctr.x(), ctr.y() + h / 2.},
        {ctr.x() + w / 2., ctr.y() - h / 2.}});
  else
    p.drawPolyline(QPolygonF{
        {ctr.x() - w / 2., ctr.y() + h / 2.},
        {ctr.x(), ctr.y() - h / 2.},
        {ctr.x() + w / 2., ctr.y() + h / 2.}});
  p.restore();
}

//! A chevron pointing to the right, as the submenus' arrows
void chevronRight(QPainter& p, const QRectF& r, const QColor& c)
{
  const qreal h = std::min(r.width(), r.height()) * 0.5;
  const qreal w = h / 2.;
  const QPointF ctr = r.center();
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen{c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
  p.drawPolyline(QPolygonF{
      {ctr.x() - w / 2., ctr.y() - h / 2.},
      {ctr.x() + w / 2., ctr.y()},
      {ctr.x() - w / 2., ctr.y() + h / 2.}});
  p.restore();
}

//! Ours, rather than the views and tab bars that draw themselves
bool ownTabBar(const QWidget* w) noexcept
{
  return w && (w->objectName() == QLatin1String("CentralViewTabs")
               || w->objectName() == QLatin1String("Documents"));
}
}

void ApplicationStyle::drawPrimitive(
    PrimitiveElement element, const QStyleOption* option, QPainter* painter,
    const QWidget* widget) const
{
  if(!option)
    return QProxyStyle::drawPrimitive(element, option, painter, widget);
  switch(element)
  {
    // Fields: the skin's field colour, a quiet edge, the accent with the focus
    case PE_PanelLineEdit:
      if(auto le = qstyleoption_cast<const QStyleOptionFrame*>(option); le && le->lineWidth > 0)
        roundedBox(*painter, option->rect, option->palette.color(QPalette::Base), edge(*option));
      else
        painter->fillRect(option->rect, option->palette.brush(QPalette::Base));
      return;
    case PE_FrameLineEdit:
      roundedBox(*painter, option->rect, {}, edge(*option));
      return;
    // Push buttons
    case PE_PanelButtonCommand: {
      const bool flat = (option->state & State_Raised) == 0
                        && !(option->state & (State_Sunken | State_On | State_MouseOver));
      if(auto b = qstyleoption_cast<const QStyleOptionButton*>(option);
         b && (b->features & QStyleOptionButton::Flat) && flat)
        return;
      roundedBox(
          *painter, option->rect, face(*option),
          keyboardFocus(*option) ? accent(option->palette) : edge(*option, false));
      return;
    }
    // Check boxes and radio buttons: filled with the accent when checked
    case PE_IndicatorCheckBox:
    case PE_IndicatorItemViewItemCheck: {
      const auto& pal = option->palette;
      const QRectF r = QRectF(option->rect).adjusted(1, 1, -1, -1);
      const bool on = option->state & State_On;
      const bool part = option->state & State_NoChange;
      const bool enabled = option->state & State_Enabled;
      // Square enough to tell from a radio button
      const qreal corner = std::max(1.5, r.width() * 0.18);
      const QColor acc
          = enabled ? accent(pal) : mix(pal.color(QPalette::Window), accent(pal), 0.45);
      if(on || part)
        roundedBox(*painter, r, acc, acc, corner);
      else
        roundedBox(*painter, r, indicatorFace(*option), edge(*option, false), corner);
      // The keyboard's focus: a ring around the box, rather than around its
      // label; in the text colour around a box that is already of the accent
      if(keyboardFocus(*option))
        roundedBox(
            *painter, QRectF(option->rect).adjusted(-1, -1, 1, 1), {},
            on || part ? pal.color(QPalette::Text) : accent(pal), corner + 1.5);
      if(on || part)
      {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen{
            readable(inkOn(pal, acc), acc, 3.0), 1.8, Qt::SolidLine, Qt::RoundCap,
            Qt::RoundJoin});
        if(part)
          painter->drawLine(
              QPointF{r.left() + r.width() * 0.25, r.center().y()},
              QPointF{r.right() - r.width() * 0.25, r.center().y()});
        else
          painter->drawPolyline(QPolygonF{
              {r.left() + r.width() * 0.22, r.top() + r.height() * 0.52},
              {r.left() + r.width() * 0.42, r.top() + r.height() * 0.72},
              {r.left() + r.width() * 0.78, r.top() + r.height() * 0.30}});
        painter->restore();
      }
      return;
    }
    case PE_IndicatorRadioButton: {
      const auto& pal = option->palette;
      const QRectF r = QRectF(option->rect).adjusted(1.5, 1.5, -1.5, -1.5);
      const bool on = option->state & State_On;
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing);
      painter->setPen(QPen{on ? accent(pal) : edge(*option, false), 1.});
      painter->setBrush(indicatorFace(*option));
      painter->drawEllipse(r);
      if(on)
      {
        painter->setPen(Qt::NoPen);
        painter->setBrush(accent(pal));
        const qreal d = r.width() * 0.25;
        painter->drawEllipse(r.adjusted(d, d, -d, -d));
      }
      // The keyboard's focus: a ring around it
      if(keyboardFocus(*option))
      {
        painter->setPen(QPen{accent(pal), 1.});
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(QRectF(option->rect).adjusted(-0.5, -0.5, 0.5, 0.5));
      }
      painter->restore();
      return;
    }
    // Selected rows: the accent faded into the field; a wash under the mouse
    case PE_PanelItemViewItem: {
      const auto& pal = option->palette;
      if(option->state & State_Selected)
      {
        painter->fillRect(option->rect, selection(pal, pal.color(QPalette::Base)).fill);
        return;
      }
      if((option->state & State_MouseOver) && (option->state & State_Enabled))
      {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        QColor wash = pal.color(QPalette::Text);
        wash.setAlphaF(0.07);
        painter->fillRect(option->rect, wash);
        return;
      }
      break;
    }
    // Menus and the lists of combo boxes: forward of the panes, one edge
    case PE_PanelMenu: {
      const auto s = surfaces(option->palette);
      painter->fillRect(option->rect, s.popup);
      painter->save();
      painter->setPen(QPen{s.popupEdge, 0});
      painter->setBrush(Qt::NoBrush);
      painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
      painter->restore();
      return;
    }
    case PE_Frame:
      // A combo box's list, on a menu's surface: around its rows as well
      if(widget && widget->inherits("QComboBoxPrivateContainer"))
      {
        const auto s = surfaces(option->palette);
        painter->save();
        painter->setBrush(s.popup);
        painter->setPen(QPen{s.popupEdge, 0});
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
        return;
      }
      break;
    // The mark of a tool button that opens a menu: a chevron that shows
    case PE_IndicatorArrowDown:
      // Also the arrow of a button split from its menu, which the wrapped
      // style draws with a plain option
      if(qstyleoption_cast<const QStyleOptionToolButton*>(option)
         || qobject_cast<const QToolButton*>(widget))
      {
        const QRectF r = QRectF(option->rect).adjusted(-4, -4, 4, 4);
        chevron(*painter, r, true, option->palette.color(QPalette::ButtonText));
        return;
      }
      break;
    // Where two scroll bars meet: of their colour, without lines
    case PE_PanelScrollAreaCorner:
      painter->fillRect(option->rect, option->palette.brush(QPalette::Base));
      return;
    case PE_PanelTipLabel:
      roundedBox(
          *painter, option->rect, option->palette.color(QPalette::ToolTipBase),
          mix(option->palette.color(QPalette::ToolTipBase),
              option->palette.color(QPalette::ToolTipText), 0.25));
      return;
    // Where the keyboard is: an accent contour. Fields show it on their own
    // edge, and the mouse needs none.
    case PE_FrameFocusRect: {
      if(!(option->state & State_KeyboardFocusChange))
        return;
      // Check boxes and radio buttons ring their indicator instead
      if(widget && (widget->inherits("QCheckBox") || widget->inherits("QRadioButton")))
        return;
      const QColor acc = accent(option->palette);
      if(option->state & State_Item)
      {
        painter->save();
        painter->setPen(QPen{acc, 0});
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
        return;
      }
      // A row of a list, whose focus a tree draws without a widget when it
      // spans all the columns: inside it, as the view cuts what is past its
      // edges. Around anything else.
      const bool row = !widget || qobject_cast<const QAbstractItemView*>(widget);
      roundedBox(
          *painter, row ? QRectF(option->rect) : QRectF(option->rect).adjusted(-1, -1, 1, 1),
          {}, acc, 3.);
      return;
    }
    case PE_FrameTabWidget:
      if(!ownTabBar(widget))
      {
        drawHairline(
            *painter, option->rect.topLeft(), option->rect.topRight(),
            surfaces(option->palette).divider);
        return;
      }
      break;
    default:
      break;
  }

  if(element == PE_PanelMenuBar && option)
  {
    // The menu bar is of the chrome around the documents, to its end
    painter->fillRect(option->rect, surfaces(QApplication::palette()).chrome);
    return;
  }
  if(element == PE_PanelButtonTool && option && (option->state & State_AutoRaise))
  {
    // Chosen: on the accent's tile; a toggle that is on and can be switched
    // off, on a quieter one.
    // Pressed, then under the mouse: on a neutral one, quieter than the
    // chosen tile.
    const bool enabled = option->state & State_Enabled;
    const bool hover = enabled && (option->state & State_MouseOver);
    QColor tile;
    if((option->state & State_On) && isChoice(widget))
    {
      tile = accent(option->palette);
      tile.setAlphaF(0.24);
    }
    else if(enabled && (option->state & State_On) && !(option->state & State_Sunken))
    {
      tile = accent(option->palette);
      tile.setAlphaF(hover ? 0.16 : 0.11);
    }
    else if(enabled && (option->state & State_Sunken))
    {
      tile = option->palette.color(QPalette::ButtonText);
      tile.setAlphaF(0.18);
    }
    else if(hover)
    {
      tile = option->palette.color(QPalette::ButtonText);
      tile.setAlphaF(0.09);
    }
    if(tile.isValid())
    {
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing);
      painter->setPen(Qt::NoPen);
      painter->setBrush(tile);
      painter->drawRoundedRect(QRectF(option->rect).adjusted(1, 1, -1, -1), 4, 4);
      painter->restore();
    }
    return;
  }
  QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void ApplicationStyle::drawControl(
    ControlElement element, const QStyleOption* option, QPainter* painter,
    const QWidget* widget) const
{
  if(option)
  {
    switch(element)
    {
      // Header sections: flat, with hairlines between them and below
      case CE_HeaderSection: {
        const auto s = surfaces(option->palette);
        const QRect r = option->rect;
        painter->fillRect(r, option->palette.brush(QPalette::Window));
        drawHairline(*painter, r.bottomLeft(), r.bottomRight(), s.divider);
        // Between the sections, not after the last one
        auto h = qstyleoption_cast<const QStyleOptionHeader*>(option);
        if(!h
           || (h->position != QStyleOptionHeader::End
               && h->position != QStyleOptionHeader::OnlyOneSection))
          drawHairline(
              *painter, QPointF(r.right(), r.top() + 4), QPointF(r.right(), r.bottom() - 4),
              s.divider);
        return;
      }
      // Their names: in from the edge, quieter than the rows they name
      case CE_HeaderLabel:
        if(auto h = qstyleoption_cast<const QStyleOptionHeader*>(option))
        {
          QStyleOptionHeader opt = *h;
          opt.rect = h->rect.adjusted(headerPad(), 0, -headerPad(), 0);
          const QColor bg = opt.palette.color(QPalette::Window);
          opt.palette.setColor(
              QPalette::ButtonText,
              readable(mix(bg, opt.palette.color(QPalette::WindowText), 0.7), bg, 4.5));
          QProxyStyle::drawControl(element, &opt, painter, widget);
          return;
        }
        break;
      // Rows of lists and trees: the text of selected ones in an ink that
      // reads on the selection
      case CE_ItemViewItem:
        if(auto vi = qstyleoption_cast<const QStyleOptionViewItem*>(option);
           vi && (vi->state & State_Selected))
        {
          QStyleOptionViewItem opt = *vi;
          const auto sel = selection(opt.palette, opt.palette.color(QPalette::Base));
          opt.palette.setColor(QPalette::HighlightedText, sel.ink);
          QProxyStyle::drawControl(element, &opt, painter, widget);
          return;
        }
        break;
      // Push buttons: the wrapped style draws its own frame, of the button
      // colour lightened (white on a light skin), and ignores flat buttons
      case CE_PushButton:
        if(auto btn = qstyleoption_cast<const QStyleOptionButton*>(option))
        {
          proxy()->drawPrimitive(PE_PanelButtonCommand, btn, painter, widget);
          QStyleOptionButton label = *btn;
          label.rect = proxy()->subElementRect(SE_PushButtonContents, btn, widget);
          proxy()->drawControl(CE_PushButtonLabel, &label, painter, widget);
          return;
        }
        break;
      case CE_MenuItem:
        if(auto mi = qstyleoption_cast<const QStyleOptionMenuItem*>(option))
        {
          drawMenuItem(*mi, painter, widget);
          return;
        }
        break;
      // Tabs of the dialogs and panels: the current one underlined
      case CE_TabBarTabShape:
        if(!ownTabBar(widget))
        {
          if(option->state & State_Selected)
          {
            const QRect r = option->rect;
            painter->fillRect(
                QRect{r.left() + 2, r.bottom() - 1, r.width() - 4, 2}, accent(option->palette));
          }
          else if(option->state & State_MouseOver)
          {
            const QRect r = option->rect;
            painter->fillRect(
                QRect{r.left() + 2, r.bottom(), r.width() - 4, 1},
                surfaces(option->palette).divider);
          }
          return;
        }
        break;
      default:
        break;
    }
  }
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
    // Under the mouse or dragged: the whole handle, so that it can be aimed at
    const bool active = option->state & (State_MouseOver | State_Sunken);
    if(active)
    {
      QColor c = (option->state & State_Sunken) ? accent(option->palette)
                                                : option->palette.color(QPalette::WindowText);
      c.setAlphaF((option->state & State_Sunken) ? 0.8 : 0.35);
      painter->fillRect(r, c);
      return;
    }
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
  // A tool bar's overflow button: a whole button's room
  if(metric == PM_ToolBarExtensionExtent)
    return score::scaledPixels(24);
  // Check boxes large enough to be seen when off
  if(metric == PM_IndicatorWidth || metric == PM_IndicatorHeight)
    return score::scaledPixels(14);
  // Thin scroll bars, with a handle long enough to grab
  if(metric == PM_ScrollBarExtent)
    return score::scaledPixels(10);
  if(metric == PM_ScrollBarSliderMin)
    return score::scaledPixels(24);
  // Room above and below the menus' names
  // The menus' rows inside their edge, with a little room above and below
  if(metric == PM_MenuPanelWidth)
    return 1;
  if(metric == PM_MenuVMargin)
    return score::scaledPixels(3);
  if(metric == PM_MenuBarVMargin)
    return score::scaledPixels(3);
  if(metric == PM_MenuBarItemSpacing)
    return score::scaledPixels(2);
  return QProxyStyle::pixelMetric(metric, option, widget);
}

int ApplicationStyle::styleHint(
    StyleHint hint, const QStyleOption* option, const QWidget* widget,
    QStyleHintReturn* returnData) const
{
  if(hint == SH_ComboBox_Popup)
    return 0;
  return QProxyStyle::styleHint(hint, option, widget, returnData);
}

void ApplicationStyle::polish(QWidget* widget)
{
  QProxyStyle::polish(widget);
  // The list of any combo box, whatever draws its rows: on the surface that its
  // container draws, not on a second one
  if(auto view = qobject_cast<QAbstractItemView*>(widget);
     view && view->parentWidget()
     && view->parentWidget()->inherits("QComboBoxPrivateContainer"))
    view->viewport()->setAutoFillBackground(false);
  // Only Qt's own delegate: a combo box may bring one that draws its rows
  if(auto cb = qobject_cast<QComboBox*>(widget);
     cb && cb->itemDelegate()
     && cb->itemDelegate()->metaObject()->className() == QByteArrayView{"QComboBoxDelegate"})
  {
    cb->setItemDelegate(new ComboRowDelegate{cb});
    // Room above the first row and below the last, as in a menu
    const int m = pixelMetric(PM_MenuVMargin, nullptr, cb);
    cb->view()->setContentsMargins(0, m, 0, m);
    // Long lists in columns rather than scrolled: see layoutComboList
    if(auto lv = qobject_cast<QListView*>(cb->view()))
    {
      lv->setFlow(QListView::TopToBottom);
      lv->setWrapping(true);
      lv->setResizeMode(QListView::Adjust);
      lv->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      lv->installEventFilter(new ComboListRelayout{lv});
    }
  }
}

void ApplicationStyle::drawComplexControl(
    ComplexControl control, const QStyleOptionComplex* option, QPainter* painter,
    const QWidget* widget) const
{
  if(!option)
    return QProxyStyle::drawComplexControl(control, option, painter, widget);

  switch(control)
  {
    case CC_ComboBox: {
      auto cb = qstyleoption_cast<const QStyleOptionComboBox*>(option);
      if(!cb)
        break;
      const auto& pal = option->palette;
      if(cb->frame)
      {
        // Editable: a field; otherwise a button
        if(cb->editable)
          roundedBox(*painter, option->rect, pal.color(QPalette::Base), edge(*option));
        else
          roundedBox(*painter, option->rect, face(*option), edge(*option));
      }
      const QRect arrow = proxy()->subControlRect(CC_ComboBox, cb, SC_ComboBoxArrow, widget);
      chevron(*painter, arrow, true, pal.color(QPalette::ButtonText));
      return;
    }
    case CC_SpinBox: {
      auto sb = qstyleoption_cast<const QStyleOptionSpinBox*>(option);
      if(!sb)
        break;
      const auto& pal = option->palette;
      if(sb->frame)
        roundedBox(*painter, option->rect, pal.color(QPalette::Base), edge(*option));
      else
        painter->fillRect(option->rect, pal.brush(QPalette::Base));
      if(sb->buttonSymbols != QAbstractSpinBox::NoButtons)
      {
        const QRect up = proxy()->subControlRect(CC_SpinBox, sb, SC_SpinBoxUp, widget);
        const QRect down = proxy()->subControlRect(CC_SpinBox, sb, SC_SpinBoxDown, widget);
        const QColor c = pal.color(QPalette::ButtonText);
        const QColor off = mix(pal.color(QPalette::Base), c, 0.35);
        // Each in half the field's height: as wide as they can be there
        const auto room = [](QRect r) {
          return QRectF(r).adjusted(0, -r.height() * 0.25, 0, r.height() * 0.25);
        };
        chevron(
            *painter, room(up), false,
            (sb->stepEnabled & QAbstractSpinBox::StepUpEnabled) ? c : off, 0.5);
        chevron(
            *painter, room(down), true,
            (sb->stepEnabled & QAbstractSpinBox::StepDownEnabled) ? c : off, 0.5);
      }
      return;
    }
    // A tool bar's overflow button: three dots, as large as the buttons
    case CC_ToolButton:
      if(widget && widget->objectName() == QLatin1String("qt_toolbar_ext_button"))
      {
        proxy()->drawPrimitive(PE_PanelButtonTool, option, painter, widget);
        const QPointF c = QRectF(option->rect).center();
        const qreal step = score::scaledPixels(5);
        const bool vertical = widget->parentWidget() && widget->parentWidget()->height()
                                                            > widget->parentWidget()->width();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(option->palette.color(QPalette::ButtonText));
        for(int i = -1; i <= 1; i++)
          painter->drawEllipse(
              vertical ? c + QPointF(0, i * step) : c + QPointF(i * step, 0), 1.6, 1.6);
        painter->restore();
        return;
      }
      break;
    case CC_ScrollBar: {
      auto sb = qstyleoption_cast<const QStyleOptionSlider*>(option);
      if(!sb)
        break;
      const auto& pal = option->palette;
      // On the view's own colour: no track of its own
      painter->fillRect(option->rect, pal.brush(QPalette::Base));
      QRectF handle = proxy()->subControlRect(CC_ScrollBar, sb, SC_ScrollBarSlider, widget);
      const bool horizontal = sb->orientation == Qt::Horizontal;
      const qreal inset = 2.;
      handle = horizontal ? handle.adjusted(1, inset, -1, -inset)
                          : handle.adjusted(inset, 1, -inset, -1);
      const bool active = sb->activeSubControls & SC_ScrollBarSlider;
      const bool dragged = active && (sb->state & State_Sunken);
      // At rest, still told from the view at a glance
      const QColor base = opaque(pal.color(QPalette::Base));
      const QColor rest = edgeBetween(base, base, opaque(pal.color(QPalette::Text)), 2.0);
      const QColor c = dragged  ? accent(pal)
                       : active ? mix(rest, pal.color(QPalette::Text), 0.3)
                                : rest;
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing);
      painter->setPen(Qt::NoPen);
      painter->setBrush(c);
      const qreal rr = (horizontal ? handle.height() : handle.width()) / 2.;
      painter->drawRoundedRect(handle, rr, rr);
      painter->restore();
      return;
    }
    default:
      break;
  }
  QProxyStyle::drawComplexControl(control, option, painter, widget);
}

QRect ApplicationStyle::subControlRect(
    ComplexControl control, const QStyleOptionComplex* option, SubControl sub,
    const QWidget* widget) const
{
  if(control == CC_ScrollBar && option)
  {
    if(auto sb = qstyleoption_cast<const QStyleOptionSlider*>(option))
    {
      const QRect r = sb->rect;
      const bool horizontal = sb->orientation == Qt::Horizontal;
      const int length = horizontal ? r.width() : r.height();
      switch(sub)
      {
        case SC_ScrollBarAddLine:
        case SC_ScrollBarSubLine:
          return {};
        case SC_ScrollBarGroove:
          return r;
        case SC_ScrollBarSlider:
        case SC_ScrollBarAddPage:
        case SC_ScrollBarSubPage: {
          // In 64 bits: Qt allows ranges up to the whole of int
          const qint64 range = qint64(sb->maximum) - sb->minimum;
          // Never more than the track: a short scroll bar is all slider
          const int minLen
              = std::min(pixelMetric(PM_ScrollBarSliderMin, sb, widget), length);
          int len = length;
          if(range > 0)
            len = int(std::clamp(
                qint64(sb->pageStep) * length / (range + sb->pageStep), qint64(minLen),
                qint64(length)));
          const int pos = sliderPositionFromValue(
              sb->minimum, sb->maximum, sb->sliderPosition, length - len, sb->upsideDown);
          const QRect slider = horizontal ? QRect{r.left() + pos, r.top(), len, r.height()}
                                          : QRect{r.left(), r.top() + pos, r.width(), len};
          QRect res;
          if(sub == SC_ScrollBarSlider)
            res = slider;
          else if(sub == SC_ScrollBarSubPage)
            res = horizontal ? QRect{r.left(), r.top(), pos, r.height()}
                             : QRect{r.left(), r.top(), r.width(), pos};
          else
            res = horizontal ? QRect{slider.right() + 1, r.top(), r.right() - slider.right(), r.height()}
                             : QRect{r.left(), slider.bottom() + 1, r.width(), r.bottom() - slider.bottom()};
          // Mirrored right to left, as Qt's own styles do
          return visualRect(sb->direction, sb->rect, res);
        }
        default:
          break;
      }
    }
  }
  // The list of a combo box: its rows in as many columns as it takes to
  // show them all in the room there is, or as near as can be
  if(control == CC_ComboBox && sub == SC_ComboBoxListBoxPopup)
  {
    QRect r = QProxyStyle::subControlRect(control, option, sub, widget);
    if(auto cb = qobject_cast<const QComboBox*>(widget))
      r.setWidth(std::max(r.width(), layoutComboList(*cb, r.width())));
    return r;
  }
  return QProxyStyle::subControlRect(control, option, sub, widget);
}


namespace
{
//! The width of a combo box's widest row. Qt asks for the list's rectangle
//! several times when it opens, and measuring means every row: once per
//! model, font and number of rows, until the model changes.
int comboColumnWidth(const QComboBox& cb, QListView& lv)
{
  static constexpr const char* key = "score_comboColumnWidth";
  static constexpr const char* watched = "score_comboColumnWatched";
  auto* model = lv.model();
  const QString signature = QStringLiteral("%1/%2/%3/%4")
                                .arg(quintptr(model))
                                .arg(model ? model->rowCount() : 0)
                                .arg(cb.modelColumn())
                                .arg(lv.font().key());
  const auto cached = lv.property(key).toList();
  if(cached.size() == 2 && cached[0].toString() == signature)
    return cached[1].toInt();
  // Text changed in place: measured again
  if(model && lv.property(watched).value<QObject*>() != model)
  {
    lv.setProperty(watched, QVariant::fromValue<QObject*>(model));
    const auto forget = [view = &lv] { view->setProperty(key, {}); };
    QObject::connect(model, &QAbstractItemModel::dataChanged, &lv, forget);
    QObject::connect(model, &QAbstractItemModel::modelReset, &lv, forget);
    QObject::connect(model, &QAbstractItemModel::layoutChanged, &lv, forget);
  }
  const int w = lv.sizeHintForColumn(cb.modelColumn());
  lv.setProperty(key, QVariantList{signature, w});
  return w;
}
}

int ApplicationStyle::layoutComboList(const QComboBox& cb, int minWidth) const
{
  auto lv = qobject_cast<QListView*>(cb.view());
  const int n = cb.count();
  if(!lv || n == 0)
    return 0;

  // The frames around the rows: the list's, its container's, and the room
  // above and below them
  int frameW = 2 * lv->frameWidth();
  if(auto container = qobject_cast<const QFrame*>(lv->parentWidget()))
    frameW += 2 * container->frameWidth();
  const QMargins m = lv->contentsMargins();
  const int frameH = frameW + m.top() + m.bottom();

  const int rowH = std::max(1, lv->sizeHintForRow(0));
  int colW = std::max(1, comboColumnWidth(cb, *lv));
  if(!lv->isWrapping())
    return colW + frameW
           + (n > cb.maxVisibleItems() ? pixelMetric(PM_ScrollBarExtent, nullptr, lv) : 0);

  // The room: what the owner says (a graphics view), else the screen beside
  // the field, below it or above it, wherever there is more
  QSize room = cb.property(comboListRoom).toSize();
  if(!room.isValid())
  {
    const QScreen* screen = cb.screen();
    const QRect avail = screen ? screen->availableGeometry() : QRect{0, 0, 1280, 800};
    const QPoint top = cb.mapToGlobal(QPoint{});
    const int below = avail.bottom() - (top.y() + cb.height());
    const int above = top.y() - avail.top();
    room = {avail.width() * 3 / 4, std::max(below, above)};
  }

  // A column no longer than a glance takes in, and than the room
  constexpr int longest = 20;
  const int maxCols = std::max(1, (room.width() - frameW) / colW);
  int fit = std::clamp((room.height() - frameH) / rowH, 1, longest);
  // Too many for the width as well: a bar to scroll sideways, under them
  if((n + fit - 1) / fit > maxCols)
    fit = std::clamp(
        (room.height() - frameH - pixelMetric(PM_ScrollBarExtent, nullptr, lv)) / rowH, 1,
        longest);
  int cols = std::min((n + fit - 1) / fit, maxCols);
  // A list as wide as its field: its columns share the width, as many as its
  // length takes whatever the font, so that a list keeps its shape from one
  // skin to the next
  colW = std::max(colW, (minWidth - frameW) / cols);
  // As even as can be: the last column not much shorter than the others
  const int rows = std::min(fit, (n + cols - 1) / cols);

  // Qt counts the list's height in rows, up to this many, right after
  // asking for this rectangle
  auto& combo = const_cast<QComboBox&>(cb);
  if(combo.maxVisibleItems() != rows)
    combo.setMaxVisibleItems(rows);
  if(lv->gridSize() != QSize{colW, rowH})
    lv->setGridSize({colW, rowH});
  // A bar only when there are more columns than room: Qt reserves its
  // height from the list's previous layout otherwise
  const bool overflow = (n + rows - 1) / rows > cols;
  const auto policy = overflow ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff;
  if(lv->horizontalScrollBarPolicy() != policy)
    lv->setHorizontalScrollBarPolicy(policy);
  // Qt makes the list exactly as tall as its rows, and QListView wraps a
  // column a pixel before its bottom (QRect::bottom): one more, or the last
  // row of each column goes to the next
  if(auto container = lv->parentWidget())
  {
    const int h = rows * rowH + 1 + frameH
                  + (overflow ? pixelMetric(PM_ScrollBarExtent, nullptr, lv) : 0);
    if(container->minimumHeight() != h)
      container->setMinimumHeight(h);
  }
  return cols * colW + frameW;
}

void ApplicationStyle::drawMenuItem(
    const QStyleOptionMenuItem& item, QPainter* painter, const QWidget* widget) const
{
  const auto& pal = item.palette;
  const auto s = surfaces(pal);
  const QRect full = item.rect;
  // Over what a combo box's delegate filled the row with
  painter->fillRect(full, s.popup);

  const int fh = item.fontMetrics.height();
  if(item.menuItemType == QStyleOptionMenuItem::Separator)
  {
    const int inset = std::max(4, fh / 2);
    drawHairline(
        *painter, QPointF(full.left() + inset, full.center().y()),
        QPointF(full.right() - inset, full.center().y()), mix(s.popup, s.popupEdge, 0.8));
    return;
  }

  const bool enabled = item.state & State_Enabled;
  const bool selected = enabled && (item.state & State_Selected);
  const bool combo = qobject_cast<const QComboBox*>(widget);
  const QColor text = inkOn(pal, s.popup);
  // A combo box's list follows the mouse: the row under it on a quiet wash,
  // its text unchanged; the value chosen keeps the accent's tick
  auto sel = selection(pal, s.popup);
  if(combo)
    sel = {mix(s.popup, text, 0.11), text};
  const QColor off = readable(mix(s.popup, text, 0.5), s.popup, 2.8);
  const QColor ink = selected ? sel.ink : enabled ? text : off;

  if(selected)
    roundedBox(
        *painter, QRectF(full).adjusted(4, combo ? 1 : 0, -4, combo ? -1 : 0), sel.fill, {},
        3.);

  // The wrapped style lays out the icon, the text and the shortcut, in a row
  // of its own height in the middle of ours; the marks are ours.
  QStyleOptionMenuItem opt = item;
  opt.rect = full.adjusted(0, menuRowPad(), 0, -menuRowPad());
  opt.palette.setColor(QPalette::Highlight, Qt::transparent);
  opt.palette.setColor(QPalette::HighlightedText, ink);
  opt.palette.setColor(QPalette::Text, ink);
  const bool checkable = item.checkType != QStyleOptionMenuItem::NotCheckable;
  const bool radio = item.checkType & QStyleOptionMenuItem::Exclusive;
  const bool sub = item.menuItemType == QStyleOptionMenuItem::SubMenu;
  opt.checkType = QStyleOptionMenuItem::NotCheckable;
  if(sub)
    opt.menuItemType = QStyleOptionMenuItem::Normal;
  if(!enabled)
  {
    // Drawn as enabled, in a muted ink the wrapped style would not choose
    // (it lightens the field colour, white on a light skin)
    opt.state |= State_Enabled;
    opt.state &= ~State_Selected;
    if(!item.icon.isNull())
    {
      const qreal dpr = widget ? widget->devicePixelRatioF() : qApp->devicePixelRatio();
      opt.icon = QIcon{item.icon.pixmap(
          QSize{fh, fh}, dpr, QIcon::Disabled, item.checked ? QIcon::On : QIcon::Off)};
    }
  }
  QProxyStyle::drawControl(CE_MenuItem, &opt, painter, widget);

  // Where the wrapped style keeps room for the mark
  const QRect inner = opt.rect;
  const int vInset = fh / 5;
  const int markH = std::max(0, fh - 2 * vInset);
  const int markW = int(markH * 0.875);
  const QRectF mark{
      qreal(inner.left() + 1 + fh / 4), inner.center().y() - markH / 2. + 0.5, qreal(markW),
      qreal(markH)};
  const QColor acc = selected && !combo ? sel.ink : enabled ? accentInk(pal) : off;
  if(checkable)
  {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    const qreal d = std::min(mark.width(), mark.height());
    const QRectF box{mark.center().x() - d / 2., mark.center().y() - d / 2., d, d};
    if(radio)
    {
      if(item.checked)
      {
        painter->setPen(Qt::NoPen);
        painter->setBrush(acc);
        const qreal r = d * 0.36;
        painter->drawEllipse(box.center(), r, r);
      }
      else
      {
        painter->setPen(QPen{selected ? sel.ink : quietEdge(pal), 1.});
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(box.center(), d * 0.38, d * 0.38);
      }
    }
    else if(item.checked)
    {
      painter->setPen(QPen{acc, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
      painter->drawPolyline(QPolygonF{
          {box.left() + d * 0.18, box.top() + d * 0.54},
          {box.left() + d * 0.42, box.top() + d * 0.76},
          {box.left() + d * 0.84, box.top() + d * 0.26}});
    }
    else if(!combo)
    {
      // A switch that is off: an empty box, not a command
      const QRectF b = box.adjusted(d * 0.12, d * 0.12, -d * 0.12, -d * 0.12);
      painter->setPen(QPen{selected ? sel.ink : quietEdge(pal), 1.});
      painter->setBrush(Qt::NoBrush);
      painter->drawRoundedRect(b.adjusted(0.5, 0.5, -0.5, -0.5), 2., 2.);
    }
    painter->restore();
  }

  if(sub)
  {
    const int w = std::max(6, fh / 2);
    const QRectF arrow{
        qreal(inner.right() - fh / 4 - w), qreal(inner.top()), qreal(w), qreal(inner.height())};
    chevronRight(*painter, arrow, ink);
  }
}

}
