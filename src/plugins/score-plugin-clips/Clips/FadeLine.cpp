#include "FadeLine.hpp"

#include <Process/Style/GridStyle.hpp>

#include <Automation/AutomationColors.hpp>

#include <Clips/Commands/Operations.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score/model/Skin.hpp>

#include <QPainter>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace Clips
{
namespace
{
constexpr double point_radius = 4.;
//! How far from its middle a point is still taken
constexpr double point_reach = 7.;
constexpr double line_reach = 6.;
//! Between two points of a line which bends
constexpr double step = 2.;

//! How much of a fade is done
double
done(TimeVal before, TimeVal fade, TimeVal after, double at) noexcept
{
  const double whole = double((before + fade + after).impl);
  return whole > 0. ? std::clamp((double(before.impl) + at) / whole, 0., 1.) : 1.;
}
double bent(double ratio, double bend) noexcept
{
  return bend == 0. ? ratio : std::pow(ratio, ClipSettings::fadePower(bend));
}

const Curve::Style& curves()
{
  static const Automation::Colors colors{score::Skin::instance()};
  return colors.style();
}
}

FadePoints fadePoints(QSizeF clip) noexcept
{
  if(clip.width() < 60. || clip.height() < 24.)
    return FadePoints::Nothing;
  return clip.height() < 48. ? FadePoints::Ends : FadePoints::All;
}

QString helpOf(FadePoint point)
{
  switch(point)
  {
    case FadePoint::None:
      break;
    case FadePoint::In:
      return QObject::tr("Drag to fade in, with Shift to bend the fade");
    case FadePoint::Out:
      return QObject::tr("Drag to fade out, with Shift to bend the fade");
    case FadePoint::InBend:
    case FadePoint::OutBend:
      return QObject::tr("Drag up or down to bend the fade. Double-click for a straight one");
    case FadePoint::Volume:
      return QObject::tr("Drag up or down to change the volume");
  }
  return {};
}

FadeLine::FadeLine(const ClipSettings& s, const QRectF& area, ZoomRatio zoom) noexcept
    : m_settings{s}
    , m_area{area}
    , m_in{s.fadeIn.toPixelsRaw(zoom)}
    , m_out{s.fadeOut.toPixelsRaw(zoom)}
{
}

bool FadeLine::flat() const noexcept
{
  return m_in <= 0. && m_out <= 0. && m_settings.gain == 1.;
}

double FadeLine::gain(double x) const noexcept
{
  const auto& s = m_settings;
  double res = s.gain;
  if(m_in > 0. && x <= inEnd())
    res *= bent(
        done(s.fadeInBefore, s.fadeIn, s.fadeInAfter,
             (x - m_area.left()) / m_in * double(s.fadeIn.impl)),
        s.fadeInBend);
  if(m_out > 0. && x >= outStart())
    res *= bent(
        done(s.fadeOutAfter, s.fadeOut, s.fadeOutBefore,
             (m_area.right() - x) / m_out * double(s.fadeOut.impl)),
        s.fadeOutBend);
  return res;
}

std::optional<QPointF> FadeLine::point(FadePoint point, FadePoints shown) const noexcept
{
  if(shown == FadePoints::Nothing)
    return std::nullopt;
  switch(point)
  {
    case FadePoint::None:
    case FadePoint::InBend:
    case FadePoint::OutBend:
      break;
    case FadePoint::In:
      if(m_in > 1.)
        return at(inEnd());
      if(m_out < m_area.width() - 1.)
        return QPointF{m_area.left() + point_reach, std::round(y(m_settings.gain))};
      break;
    case FadePoint::Out:
      if(m_out > 1.)
        return at(outStart());
      if(m_in < m_area.width() - 1.)
        return QPointF{m_area.right() - point_reach, std::round(y(m_settings.gain))};
      break;
    case FadePoint::Volume:
      if(shown == FadePoints::All && outStart() - inEnd() > 40.)
        return QPointF{std::round((inEnd() + outStart()) / 2.), std::round(y(m_settings.gain))};
      break;
  }
  return std::nullopt;
}

FadePoint FadeLine::hit(QPointF pos, FadePoints shown) const noexcept
{
  auto best = FadePoint::None;
  double distance = 0.;
  for(const auto p : {FadePoint::In, FadePoint::Out, FadePoint::Volume})
  {
    const auto where = point(p, shown);
    if(!where)
      continue;
    const auto d = pos - *where;
    if(std::abs(d.x()) > point_reach || std::abs(d.y()) > point_reach)
      continue;
    const double handleDistance = std::hypot(d.x(), d.y());
    if(best == FadePoint::None || handleDistance < distance)
    {
      best = p;
      distance = handleDistance;
    }
  }
  return best;
}

FadePoint FadeLine::slope(QPointF pos) const noexcept
{
  const bool in = m_in > 1. && pos.x() >= m_area.left() && pos.x() <= inEnd();
  const bool out = m_out > 1. && pos.x() >= outStart() && pos.x() <= m_area.right();
  if(!in && !out)
    return FadePoint::None;
  // Between the points of the line too: a short fade over a tall clip is steep
  const double first = in ? m_area.left() : outStart();
  const double last = in ? inEnd() : m_area.right();
  const auto on = [&](double x) { return at(std::clamp(x, first, last)); };
  auto a = on(pos.x() - line_reach);
  for(double x = pos.x() - line_reach + 1.; x <= pos.x() + line_reach; x += 1.)
  {
    const auto b = on(x);
    const auto along = b - a;
    const double length = QPointF::dotProduct(along, along);
    const double t = length > 0. ? std::clamp(
                                       QPointF::dotProduct(pos - a, along) / length, 0., 1.)
                                 : 0.;
    const auto d = a + t * along - pos;
    if(std::hypot(d.x(), d.y()) <= line_reach)
      return in ? FadePoint::InBend : FadePoint::OutBend;
    a = b;
  }
  return FadePoint::None;
}

double FadeLine::bend(FadePoint slope, double by) const noexcept
{
  if(m_area.height() <= 0.)
    return 0.;
  const double before
      = slope == FadePoint::InBend ? m_settings.fadeInBend : m_settings.fadeOutBend;
  return std::clamp(before - 2. * by / m_area.height(), -1., 1.) - before;
}

namespace
{
QPolygonF& reused()
{
  static thread_local QPolygonF points;
  points.clear();
  return points;
}
}

template <typename F>
void FadeLine::walk(double from, double to, double shared, const F& add) const
{
  const auto& s = m_settings;
  double x = from;
  while(x < to)
  {
    add(x);
    const bool in = x < inEnd() && m_in > 0.;
    const bool out = x >= outStart() && m_out > 0.;
    if(x < shared || (in && s.fadeInBend != 0.) || (out && s.fadeOutBend != 0.)
       || (in && out))
    {
      x += step;
      continue;
    }
    double next = to;
    if(in)
      next = std::min(next, inEnd());
    if(x < outStart() && m_out > 0.)
      next = std::min(next, outStart());
    x = std::max(next, x + 0.01);
  }
  add(to);
}

void FadeLine::paintSilence(
    QPainter& p, double from, double to, const FadeLine* other) const
{
  if(to <= from || (flat() && !other))
    return;
  auto& points = reused();
  points.push_back({from, m_area.top()});
  const double shared = other ? other->m_area.right() : m_area.left();
  walk(from, to, shared, [&](double x) {
    double g = gain(x);
    if(x <= shared && other)
      g = std::max(g, other->gain(x));
    points.push_back({x, y(g)});
  });
  points.push_back({to, m_area.top()});

  auto color = Process::GridStyle::instance().background;
  color.setAlphaF(0.55f);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.drawPolygon(points);
  p.setRenderHint(QPainter::Antialiasing, false);
}

void FadeLine::stroke(QPainter& p, double from, double to, const QPen& pen) const
{
  if(to <= from)
    return;
  auto& points = reused();
  walk(from, to, m_area.left(), [&](double x) { points.push_back(at(x)); });
  p.setBrush(Qt::NoBrush);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(pen);
  p.drawPolyline(points);
  p.setRenderHint(QPainter::Antialiasing, false);
}

void FadeLine::paintLine(QPainter& p, double from, double to) const
{
  stroke(p, from, to, curves().PenSegment);
}

void FadeLine::paintLit(QPainter& p, FadePoint point, double from, double to) const
{
  const auto& pen = curves().PenSegmentSelected;
  switch(point)
  {
    // The point is lit
    case FadePoint::None:
    case FadePoint::In:
    case FadePoint::Out:
      return;
    case FadePoint::InBend:
      return stroke(p, from, std::min(to, inEnd()), pen);
    case FadePoint::OutBend:
      return stroke(p, std::max(from, outStart()), to, pen);
    case FadePoint::Volume:
      return stroke(p, std::max(from, inEnd()), std::min(to, outStart()), pen);
  }
}

void FadeLine::paintPoint(QPainter& p, QPointF at, bool lit)
{
  const auto& style = curves();
  p.setRenderHint(QPainter::Antialiasing, true);
  if(lit)
  {
    auto around = style.PointSelected.color();
    around.setAlphaF(0.35f);
    p.setPen(Qt::NoPen);
    p.setBrush(around);
    p.drawEllipse(at, point_reach, point_reach);
  }
  p.setPen(lit ? style.PenPointSelected : style.PenPoint);
  p.setBrush(lit ? style.BrushPointSelected : style.BrushPoint);
  p.drawEllipse(at, point_radius, point_radius);
  p.setRenderHint(QPainter::Antialiasing, false);
}

QPointF crossing(const FadeLine& out, const FadeLine& in) noexcept
{
  double from = in.area().left();
  double to = std::max(from, out.area().right());
  for(int i = 0; i < 24; i++)
  {
    const double x = (from + to) / 2.;
    (in.gain(x) < out.gain(x) ? from : to) = x;
  }
  return in.at((from + to) / 2.);
}

ClipSettings dragged(ClipSettings s, const FadeDrag& drag) noexcept
{
  constexpr auto zero = TimeVal::zero();
  switch(drag.point)
  {
    case FadePoint::None:
      break;
    case FadePoint::In:
      if(drag.time != zero)
        s.setFadeIn(std::clamp(
            s.fadeIn + drag.time, zero,
            s.fadeOutBefore > zero ? s.length : s.length - s.fadeOut));
      break;
    case FadePoint::Out:
      if(drag.time != zero)
        s.setFadeOut(std::clamp(
            s.fadeOut - drag.time, zero,
            s.fadeInAfter > zero ? s.length : s.length - s.fadeIn));
      break;
    case FadePoint::InBend:
      s.fadeInBend += drag.bend;
      break;
    case FadePoint::OutBend:
      s.fadeOutBend += drag.bend;
      break;
    case FadePoint::Volume:
      s.gain += drag.gain;
      break;
  }
  return s.bounded();
}

ClipSettings withFirstValue(ClipSettings s, FadePoint point) noexcept
{
  switch(point)
  {
    case FadePoint::None:
      break;
    case FadePoint::In:
      s.setFadeIn(TimeVal::zero());
      break;
    case FadePoint::Out:
      s.setFadeOut(TimeVal::zero());
      break;
    case FadePoint::InBend:
      s.fadeInBend = 0.;
      break;
    case FadePoint::OutBend:
      s.fadeOutBend = 0.;
      break;
    case FadePoint::Volume:
      s.gain = 1.;
      break;
  }
  return s.bounded();
}

FadePoint removedWith(FadePoint point) noexcept
{
  switch(point)
  {
    case FadePoint::InBend:
      return FadePoint::In;
    case FadePoint::OutBend:
      return FadePoint::Out;
    default:
      return point;
  }
}

bool crossfades(const Placement& out, const Placement& in) noexcept
{
  constexpr auto zero = TimeVal::zero();
  const auto& a = out.settings;
  const auto& b = in.settings;
  const auto overlap = out.end() - in.start;
  return out.start < in.start && out.end() < in.end() && overlap > zero
         && a.fadeOut == overlap && b.fadeIn == overlap && a.fadeOutBefore == zero
         && a.fadeOutAfter == zero && b.fadeInBefore == zero && b.fadeInAfter == zero;
}

void moveCrossfade(
    Placement& out, Placement& in, const ClipModel& comesIn, TimeVal start,
    TimeVal end) noexcept
{
  // One never starts before the other, nor ends after it
  constexpr auto least = TimeVal::fromMsecs(1);
  const auto earliest = out.start + least - in.start;
  const auto latest = in.end() - least - out.end();
  if(start == end)
    start = end = std::max(earliest, std::min(start, latest));
  start = std::max(earliest, start);
  end = std::min(end, latest);
  const auto from = in.start + start;
  const auto to = std::max(out.end() + end, out.start + least);
  const double bendOut = out.settings.fadeOutBend;
  const double bendIn = in.settings.fadeInBend;

  if(start != TimeVal::zero())
    in = trimmedStart(in, end == TimeVal::zero() ? std::min(from, to) : from, comesIn);
  if(end != TimeVal::zero())
    out = trimmedEnd(out, start == TimeVal::zero() ? std::max(from, to) : to);

  auto& a = out.settings;
  auto& b = in.settings;
  const auto overlap = std::max(out.end() - in.start, TimeVal::zero());
  a.setFadeOut(overlap);
  a.fadeOutBend = bendOut;
  if(a.fadeInAfter == TimeVal::zero())
    a.fadeIn = std::min(a.fadeIn, a.length - overlap);
  b.setFadeIn(overlap);
  b.fadeInBend = bendIn;
  if(b.fadeOutBefore == TimeVal::zero())
    b.fadeOut = std::min(b.fadeOut, b.length - overlap);
  a = a.bounded();
  b = b.bounded();
}
}
