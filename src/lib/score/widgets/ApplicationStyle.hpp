#pragma once
#include <QColor>
#include <QProxyStyle>

#include <score_lib_base_export.h>

class QPalette;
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
};
SCORE_LIB_BASE_EXPORT Surfaces surfaces(const QPalette& palette) noexcept;

/**
 * @brief Corrections over the base style for skins that ask for small text,
 * and the drawing of the checked tool buttons and of the splitter handles.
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
  //! sits on a tile of the palette's orange
  void drawPrimitive(
      PrimitiveElement element, const QStyleOption* option, QPainter* painter,
      const QWidget* widget) const override;
  //! Splitter handles: a 1 px divider; the menu bar: of the chrome
  void drawControl(
      ControlElement element, const QStyleOption* option, QPainter* painter,
      const QWidget* widget) const override;
  //! Thin splitter handles
  int pixelMetric(
      PixelMetric metric, const QStyleOption* option = nullptr,
      const QWidget* widget = nullptr) const override;
};
}
