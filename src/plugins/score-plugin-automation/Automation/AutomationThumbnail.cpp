#include <Curve/CurveModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/AutomationThumbnail.hpp>

#include <QPainter>
#include <QPolygonF>

#include <cmath>

namespace Automation
{
bool ThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, ProcessModel>::get();
}

bool ThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush& brush) const
{
  auto& automation = static_cast<const ProcessModel&>(proc);
  const double duration = double(automation.duration().impl);
  if(!(duration > 0.) || end <= begin)
    return true;
  const double loop = automation.loops() ? double(automation.loopDuration().impl) : 0.;
  const double offset = double(automation.startOffset().impl);

  constexpr double step = 2.;
  const double per_pixel = double((end - begin).impl) / rect.width();
  static thread_local QPolygonF line;
  line.clear();
  line.reserve(int(rect.width() / step) + 2);
  for(double x = 0.; x <= rect.width(); x += step)
  {
    double t = double(begin.impl) + x * per_pixel;
    if(loop > 0.)
      t = std::fmod(t, loop);
    if(const auto y = automation.curve().valueAt((t + offset) / duration))
      line.push_back({rect.x() + x, rect.bottom() - *y * rect.height()});
  }

  painter.setPen(QPen{brush, 1.});
  painter.setBrush(Qt::NoBrush);
  painter.drawPolyline(line);
  return true;
}
}
