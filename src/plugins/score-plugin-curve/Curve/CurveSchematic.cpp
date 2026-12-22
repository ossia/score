#include "CurveSchematic.hpp"

#include <Curve/CurveModel.hpp>

#include <QPainter>
#include <QPainterPath>

namespace Curve
{
void paintSchematic(
    QPainter& p, const Model& curve, const QRectF& rect, const QRectF& data,
    QColor color)
{
  if(rect.width() <= 0. || rect.height() <= 0.)
    return;
  QColor fill = color;
  fill.setAlphaF(0.18);
  p.fillRect(rect, fill);
  if(data.width() <= 0.)
    return;

  // One point per pixel across, where the curve has a value
  const int n = std::max(2, int(rect.width()) + 1);
  const double inner = std::max(rect.height() - 2., 1.);
  QPainterPath path;
  bool drawing = false;
  for(int i = 0; i < n; i++)
  {
    const double px = rect.left() + rect.width() * i / (n - 1);
    double x = (px - data.left()) / data.width();
    // The curve's last point, whatever the rounding
    if(x > 1. && x < 1. + 1e-9)
      x = 1.;
    if(const auto v = curve.valueAt(x))
    {
      const QPointF pt{
          px, rect.top() + 1. + (1. - std::clamp(*v, 0., 1.)) * inner};
      if(drawing)
        path.lineTo(pt);
      else
        path.moveTo(pt);
      drawing = true;
    }
    else
      drawing = false;
  }
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{color, 1.});
  p.setBrush(Qt::NoBrush);
  p.drawPath(path);
  p.restore();
}
}
