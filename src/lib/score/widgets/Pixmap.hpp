#pragma once
#include <QPixmap>

#include <score_lib_base_export.h>

class QPainter;
namespace score
{
SCORE_LIB_BASE_EXPORT
QImage get_image(QString str, QString svg = {});
SCORE_LIB_BASE_EXPORT
QPixmap get_pixmap(QString str, QString svg = {});
//! The same shape, all in one colour
SCORE_LIB_BASE_EXPORT
QPixmap inked(QPixmap pix, const QColor& c);
//! On the pixels of the screen at its own size, smooth when the view is zoomed
SCORE_LIB_BASE_EXPORT
void drawIcon(QPainter& p, QPointF at, const QPixmap& pix);
SCORE_LIB_BASE_EXPORT
QCursor get_cursor(QString str, double hotspot_x, double hostpot_y);
}
