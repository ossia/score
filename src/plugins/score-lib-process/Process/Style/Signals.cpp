#include "Signals.hpp"

#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Style/GridStyle.hpp>

#include <score/model/Skin.hpp>

#include <QObject>
#include <QPainter>
#include <QStringList>

#include <bit>
#include <cmath>

namespace Process
{
static constexpr double margin = 4.;
static constexpr double circle = 6.;
static constexpr double circle_step = 8.;
static constexpr double arrow = 11.;
static constexpr double ring_width = 1.5;

double signalsWidth(Signals s) noexcept
{
  const int count = std::popcount(s.hears) + std::popcount(s.gives);
  return count > 0 ? circle_step * count + arrow : 0.;
}

void drawSignals(QPainter& p, QPointF left, Signals s, uint8_t rings)
{
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  const double y = std::round(left.y());
  double x = left.x();
  const auto circles = [&](uint8_t types, uint8_t rings) {
    for(std::size_t i = 0; i < signalTypes.size(); i++)
    {
      if(!(types >> i & 1))
        continue;
      const auto& brush = portBrush(signalTypes[i]).main.brush;
      const bool ring = rings >> i & 1;
      const double inside = ring ? ring_width / 2. : 0.;
      p.setPen(ring ? QPen{brush.color(), ring_width} : QPen{Qt::NoPen});
      p.setBrush(ring ? QBrush{Qt::NoBrush} : brush);
      p.drawEllipse(QRectF{x, y - circle / 2., circle, circle}.adjusted(
          inside, inside, -inside, -inside));
      x += circle_step;
    }
  };
  circles(s.hears, 0);
  p.setPen(GridStyle::instance().label);
  const double end = x + arrow - 4.;
  // Of one pixel: on it, and not over two
  const double line = y - 0.5;
  p.drawLine(QPointF{x, line}, QPointF{end, line});
  p.drawLine(QPointF{end, line}, QPointF{end - 2.5, line - 2.5});
  p.drawLine(QPointF{end, line}, QPointF{end - 2.5, line + 2.5});
  x += arrow - 1.;
  circles(s.gives, rings);
  p.restore();
}

bool hasRoomForSignals(const QRectF& line, double name, Signals s) noexcept
{
  const double width = signalsWidth(s);
  return width > 0. && line.width() - width >= name + margin;
}

double paintSignals(QPainter& p, const QRectF& line, double name, Signals s)
{
  if(!hasRoomForSignals(line, name, s))
    return 0.;
  const double width = signalsWidth(s);
  drawSignals(p, {line.right() - width, line.center().y()}, s);
  return width + margin;
}

std::optional<Signal>
signalAt(QPointF pos, const QRectF& line, double name, Signals s) noexcept
{
  const double width = signalsWidth(s);
  if(!hasRoomForSignals(line, name, s)
     || std::abs(pos.y() - line.center().y()) > circle_step)
    return std::nullopt;
  // Half of the gap on each side of a circle
  double x = line.right() - width - (circle_step - circle) / 2.;
  const auto in = [&](uint8_t types) -> std::optional<PortType> {
    for(std::size_t i = 0; i < signalTypes.size(); i++)
      if(types >> i & 1)
      {
        if(pos.x() >= x && pos.x() < x + circle_step)
          return signalTypes[i];
        x += circle_step;
      }
    return std::nullopt;
  };
  if(const auto type = in(s.hears))
    return Signal{*type, true};
  x += arrow - 1.;
  if(const auto type = in(s.gives))
    return Signal{*type, false};
  return std::nullopt;
}

QString signalsText(Signals s)
{
  const auto types = [](auto has) {
    QStringList res;
    for(auto t : signalTypes)
      if(has(t))
        res.push_back(portTypeKey(t));
    return res.join(QStringLiteral(", "));
  };
  const auto hears = types([s](auto t) { return s.hasIn(t); });
  const auto gives = types([s](auto t) { return s.hasOut(t); });
  if(hears.isEmpty() && gives.isEmpty())
    return {};
  if(gives.isEmpty())
    return QObject::tr("Hears: %1").arg(hears);
  if(hears.isEmpty())
    return QObject::tr("Gives: %1").arg(gives);
  return QObject::tr("Hears: %1. Gives: %2").arg(hears, gives);
}
}
