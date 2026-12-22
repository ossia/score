#pragma once
#include <QColor>
#include <QRectF>

#include <score_plugin_curve_export.h>

class QPainter;
namespace Curve
{
class Model;
//! The part in `rect` of the curve drawn across `data`, as in the overview
//! beside the timeline
SCORE_PLUGIN_CURVE_EXPORT
void paintSchematic(
    QPainter& p, const Model& curve, const QRectF& rect, const QRectF& data,
    QColor color);
}
