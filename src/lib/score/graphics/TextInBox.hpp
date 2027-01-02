#pragma once
#include <QPointF>
#include <QRectF>
#include <Qt>

#include <score_lib_base_export.h>

class QFont;
class QPainter;
class QString;
class QTransform;
namespace score
{
/**
 * Text on one line in a box, for all that is drawn by hand: its capitals are in the
 * middle of the height, whatever letters it has, so that the texts of boxes side by
 * side are on one line. On whole pixels of the screen, at any scale. It never goes
 * out at the sides: see fittingText.
 */
SCORE_LIB_BASE_EXPORT
void drawTextIn(
    QPainter& p, const QRectF& box, Qt::Alignment align, const QString& text);

//! What there is room for: with an ellipsis if some letters are left before it, else
//! as many whole letters as there can be.
[[nodiscard]] SCORE_LIB_BASE_EXPORT QString
fittingText(const QFont& font, const QString& text, double width);

//! Where it does it: at the left of the text, on its base. For what is put beside it.
[[nodiscard]] SCORE_LIB_BASE_EXPORT QPointF textIn(
    const QFont& font, const QTransform& toPixels, const QRectF& box,
    Qt::Alignment align, const QString& text);
//! The height of its capitals there
[[nodiscard]] SCORE_LIB_BASE_EXPORT double
capitalsIn(const QFont& font, const QTransform& toPixels);
}
