#include "ClipLine.hpp"

#include <Process/Style/GridStyle.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/model/Skin.hpp>

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Clips
{
static const QBrush& playedBrush() noexcept
{
  return Process::Style::instance().IntervalPlayFill().lighter.brush;
}

void paintClipLine(QPainter& p, const QRectF& r, const ClipLine& line)
{
  constexpr double dot = 3., arrow = 6., tip = 4., ring = 4.3;
  if(r.width() < 4. * dot + arrow)
    return;
  const double y = std::round(r.center().y());
  const double from = r.x() + dot, to = r.right() - dot;
  const QBrush& played = playedBrush();

  p.save();
  p.setRenderHint(QPainter::Antialiasing, false);
  const double head = from + (to - from) * std::clamp(line.played, 0., 1.);
  const double half = std::min(line.gap, to - from) / 2., middle = std::round(r.center().x());
  for(const auto& [a, b] : {std::pair{from, middle - half}, {middle + half, to}})
  {
    p.fillRect(QRectF{a, y - 1., b - a, 2.}, line.color);
    if(head > a)
      p.fillRect(QRectF{a, y - 1., std::min(head, b) - a, 2.}, played);
  }

  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(line.played > 0. ? played : QBrush{line.color});
  p.drawEllipse(QPointF{from, y}, dot, dot);
  p.setBrush(line.color);
  const QBrush& follow = score::Skin::instance().Light.main.brush;
  switch(line.end)
  {
    case LineEnd::Once:
      p.drawEllipse(QPointF{to, y}, dot, dot);
      break;
    case LineEnd::Loop: {
      const QPointF t[3]{
          {r.right() - arrow, y}, {r.right(), y - tip}, {r.right(), y + tip}};
      p.drawPolygon(t, 3);
      break;
    }
    case LineEnd::Stop:
      p.setBrush(follow);
      p.drawRect(QRectF{r.right() - 2., y - tip, 2., 2. * tip});
      break;
    case LineEnd::Next: {
      p.setBrush(follow);
      const QPointF t[3]{
          {r.right(), y}, {r.right() - arrow, y - tip}, {r.right() - arrow, y + tip}};
      p.drawPolygon(t, 3);
      break;
    }
    case LineEnd::Previous: {
      p.setBrush(follow);
      const QPointF t[3]{
          {r.right() - arrow, y}, {r.right(), y - tip}, {r.right(), y + tip}};
      p.drawPolygon(t, 3);
      break;
    }
    case LineEnd::Elsewhere: {
      p.setBrush(follow);
      const double x = r.right() - tip;
      const QPointF t[4]{{x - tip, y}, {x, y - tip}, {x + tip, y}, {x, y + tip}};
      p.drawPolygon(t, 4);
      break;
    }
  }
  p.setBrush(Qt::NoBrush);
  for(const auto& [x, color] :
      {std::pair{from, line.startMessages}, {to, line.endMessages}})
    if(color)
    {
      p.setPen(QPen{*color, 1.4});
      p.drawEllipse(QPointF{x, y}, ring, ring);
    }
  p.restore();
}

void paintTrackLine(QPainter& p, const QRectF& r, const QRectF& seen, const TrackLine& line)
{
  const double left = std::max(r.left(), seen.left());
  const double right = std::min(r.right(), seen.right());
  if(right <= left)
    return;

  const double head = r.left() + r.width() * std::clamp(line.played, 0., 1.);
  const auto fill = [&](double from, double to) {
    from = std::max(from, left);
    to = std::min(to, right);
    if(from < std::min(to, head))
      p.fillRect(
          QRectF{from, r.top(), std::min(to, head) - from, r.height()}, playedBrush());
    if(const double rest = std::max(from, head); rest < to)
      p.fillRect(QRectF{rest, r.top(), to - rest, r.height()}, line.color);
  };

  // Closer than that, there would be more cuts than line
  if(line.period < 6.)
    return fill(left, right);

  const auto turn = [&](double k) { return std::round(line.origin + k * line.period); };
  double from = left;
  for(double k = std::max(0., std::floor((left - line.origin) / line.period)); turn(k) - 1. < right;
      k++)
  {
    if(const double at = turn(k); at > r.left() + 1.)
    {
      fill(from, at - 1.);
      from = at + 1.;
    }
  }
  fill(from, right);
}
}
