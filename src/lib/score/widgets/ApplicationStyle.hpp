#pragma once
#include <QColor>
#include <QProxyStyle>

#include <score_lib_base_export.h>

#include <cstdint>

class QComboBox;
class QFont;
class QPainter;
class QStyleOptionMenuItem;
class QPalette;
class QPointF;
class QRectF;
namespace score
{
/**
 * @brief The levels of the window's surfaces, derived from a skin's palette.
 *
 * From the darkest, on a dark skin: the chrome around the documents (menu
 * bar, panel columns, transport), the header bands (pane titles, document
 * headers), the panes; and the 1 px lines between them. Light skins get the
 * same order, in shades of their own window colour.
 */
struct Surfaces
{
  QColor chrome;
  QColor header;
  QColor panel;
  QColor divider;
  //! Menus and the lists of combo boxes: a step out from the panes
  QColor popup;
  //! Their edge
  QColor popupEdge;
};
SCORE_LIB_BASE_EXPORT Surfaces surfaces(const QPalette& palette) noexcept;

//! The skin's accent: what is selected, current or on. Its palette's Accent
//! role (Qt 6.6), else its highlight, opaque.
SCORE_LIB_BASE_EXPORT QColor accent(const QPalette& palette) noexcept;

//! a, moved towards b by t (0..1), alpha included
SCORE_LIB_BASE_EXPORT QColor mix(const QColor& a, const QColor& b, double t) noexcept;

//! Whether the font's family has a bold face of its own: a synthesised bold
//! fills a pixel font's letters in
SCORE_LIB_BASE_EXPORT bool hasBold(const QFont& font);

//! The WCAG contrast ratio of two opaque colours, from 1 to 21
SCORE_LIB_BASE_EXPORT double contrast(const QColor& a, const QColor& b) noexcept;

//! fg, lighter or darker in its own hue until it reaches the given contrast
//! with bg (or as far as it can go)
SCORE_LIB_BASE_EXPORT QColor
readable(const QColor& fg, const QColor& bg, double ratio) noexcept;

//! The colour among the palette's text roles that reads best on bg
SCORE_LIB_BASE_EXPORT QColor inkOn(const QPalette& palette, const QColor& bg) noexcept;

//! What is selected in a list or a menu on a surface: the accent faded into
//! it, and a text colour that reads on that
struct SelectionColors
{
  QColor fill;
  QColor ink;
};
SCORE_LIB_BASE_EXPORT SelectionColors
selection(const QPalette& palette, const QColor& surface) noexcept;

//! The resting edge of the fields, buttons and check boxes: as quiet as can
//! still be told from both the field and the pane around it
SCORE_LIB_BASE_EXPORT QColor quietEdge(const QPalette& palette) noexcept;

//! The accent as a glyph: readable on the window, and on a light skin on the
//! accent's tile too
SCORE_LIB_BASE_EXPORT QColor accentInk(const QPalette& palette) noexcept;

//! What is behind the icon of a button
enum class ButtonTile : uint8_t
{
  None,
  Hovered,
  Pressed,
  //! In the accent, only in the tools and in the panels
  On
};
SCORE_LIB_BASE_EXPORT void paintButtonTile(
    QPainter& p, const QRectF& r, const QPalette& palette, ButtonTile tile);

//! A separator: one device pixel wide whatever the display's scale, so that
//! it stays sharp where a 1 px fill would be smeared over two pixels
SCORE_LIB_BASE_EXPORT void
drawHairline(QPainter& p, QPointF from, QPointF to, const QColor& color);

//! The height of the header bands (pane titles, document tabs and headers),
//! so that they line up across the window
SCORE_LIB_BASE_EXPORT int headerHeight() noexcept;

//! A combo box's property: the QSize its list may take, where the screen is
//! not the bound (a combo box in a graphics view). Its rows go in as many
//! columns as that room needs.
inline constexpr const char* comboListRoom = "scoreComboListRoom";

/**
 * @brief score's look over the base style, from the skin's palette: the
 * fields, buttons, check boxes, scroll bars, selections, headers, tabs and
 * tooltips, the checked tool buttons and the splitter handles; and
 * corrections for skins that ask for small text.
 *
 * QLineEdit::sizeHint and QComboBoxPrivate::recomputeSizeHint floor their
 * content height at 14 px whatever the font is, and floor it differently, so
 * each needs its own correction. Everything else is the wrapped style's.
 */
class SCORE_LIB_BASE_EXPORT ApplicationStyle final : public QProxyStyle
{
public:
  using QProxyStyle::QProxyStyle;

  QSize sizeFromContents(
      ContentsType type, const QStyleOption* option, const QSize& size,
      const QWidget* widget) const override;

  //! A checked flat tool button that picks one of several (a tool, a panel)
  //! sits on a tile of the skin's accent, a toggle that is on on a quieter one
  void drawPrimitive(
      PrimitiveElement element, const QStyleOption* option, QPainter* painter,
      const QWidget* widget) const override;
  //! Splitter handles: a 1 px divider; the menu bar: of the chrome
  void drawControl(
      ControlElement element, const QStyleOption* option, QPainter* painter,
      const QWidget* widget) const override;
  //! Combo boxes, spin boxes and scroll bars
  void drawComplexControl(
      ComplexControl control, const QStyleOptionComplex* option, QPainter* painter,
      const QWidget* widget = nullptr) const override;
  //! Scroll bars without arrow buttons
  QRect subControlRect(
      ComplexControl control, const QStyleOptionComplex* option, SubControl sub,
      const QWidget* widget = nullptr) const override;
  //! Thin splitter handles and scroll bars
  int pixelMetric(
      PixelMetric metric, const QStyleOption* option = nullptr,
      const QWidget* widget = nullptr) const override;
  //! The lists of combo boxes drop below their field rather than open over it
  int styleHint(
      StyleHint hint, const QStyleOption* option = nullptr, const QWidget* widget = nullptr,
      QStyleHintReturn* returnData = nullptr) const override;

  using QProxyStyle::polish;
  //! The rows of a combo box's list are drawn as a menu's
  void polish(QWidget* widget) override;

private:
  //! The rows of a combo box's list in columns that fit the room beside it:
  //! the rows per column go to the combo box, the cells' size to its list.
  //! The columns share `minWidth`, the field's. Returns the list's width.
  int layoutComboList(const QComboBox& cb, int minWidth) const;
  //! A row of a menu or of a combo box's list: on the popup's surface, the
  //! selection and the marks in the skin's colours
  void drawMenuItem(
      const QStyleOptionMenuItem& item, QPainter* painter, const QWidget* widget) const;
};
}
