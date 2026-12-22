#include <Process/Schematic.hpp>

#include <Gfx/Video/Layer.hpp>

#include <QPainter>

namespace Gfx::Video
{
void LayerFactory::paintSchematic(
    QPainter& p, const Process::ProcessModel& proc, const QRectF& rect,
    const TimeVal&) const
{
  const QColor color = Process::schematicColor(proc);
  QColor fill = color;
  fill.setAlphaF(0.30);
  p.fillRect(rect, fill);

  // Perforations along both edges, when there is room for them
  if(rect.height() < 6. || rect.width() < 3.)
    return;
  const double hole = std::clamp(rect.height() / 6., 1., 3.);
  const double step = hole * 2.5;
  for(double x = rect.left() + hole / 2.; x + hole <= rect.right(); x += step)
  {
    p.fillRect(QRectF{x, rect.top() + hole / 2., hole, hole}, color);
    p.fillRect(QRectF{x, rect.bottom() - hole * 1.5, hole, hole}, color);
  }
}
}
