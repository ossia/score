#pragma once
#include <Curve/Segment/Linear/LinearSegment.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <ossia/editor/curve/curve.hpp>
#include <ossia/editor/curve/curve_segment/empty.hpp>

#include <cmath>
#include <limits>
#include <type_traits>

namespace Engine
{
namespace score_to_ossia
{

template <typename Y_T>
struct CurveTraits;

template <>
struct CurveTraits<int>
{
  static const constexpr auto fun = &Curve::SegmentModel::makeIntFunction;
  static const constexpr auto scaled = &Curve::SegmentModel::makeScaledIntFunction;
};

template <>
struct CurveTraits<float>
{
  static const constexpr auto fun = &Curve::SegmentModel::makeFloatFunction;
  static const constexpr auto scaled = &Curve::SegmentModel::makeScaledFloatFunction;
};

template <>
struct CurveTraits<double>
{
  static const constexpr auto fun = &Curve::SegmentModel::makeDoubleFunction;
  static const constexpr auto scaled = &Curve::SegmentModel::makeScaledDoubleFunction;
};

namespace detail
{
//! A jump: the value before up to the point, the value after at it
template <typename Y>
struct curve_segment_jump
{
  Y operator()(double ratio, Y start, Y end) const noexcept
  {
    return ratio < 1. ? start : end;
  }
};

//! The smallest abscissa after x: one representable step, one unit for dates
template <typename X>
X nextAbscissa(X x) noexcept
{
  if constexpr(std::is_floating_point_v<X>)
    return std::nextafter(x, std::numeric_limits<X>::infinity());
  else
    return x + 1;
}

/**
 * The segments of a curve of the editor, in the order of their abscissas, into
 * an ossia curve, which has one value at an abscissa and goes to each from the
 * one before: what is drawn is what plays.
 * - A segment that does not start at the value the curve has where it starts
 *   (a vertical segment, the next one after a jump) is a jump there, placed
 *   one step after that abscissa when the curve already has a value at it.
 * - Where no segment is (a hole between two), the last value holds.
 * Whether values are the same is decided on the model's values, not on the
 * scaled ones, which -ffast-math may round differently where they are made.
 */
template <typename X_T, typename Y_T, typename XScaleFun, typename YScaleFun, typename Segments, typename Function>
void addSegments(
    ossia::curve<X_T, Y_T>& curve, XScaleFun scale_x, YScaleFun scale_y,
    const Segments& segments, Function function)
{
  // Where the curve begins, wherever that is. The first segment is not
  // required to start at 0: leaving x0/y0 at their defaults there made the
  // ossia curve ramp from (0, 0) to the first segment's end, which throws that
  // segment away and shifts everything after it.
  const auto start = segments[0]->start();
  X_T lastX = scale_x(start.x());
  Y_T lastY = scale_y(start.y());
  double lastModelX = start.x(), lastModelY = start.y();
  curve.set_x0(lastX);
  curve.set_y0(lastY);
  // The curve has a value at lastX: its start, or a point
  const auto jumpTo = [&](X_T at, Y_T y, double modelY) {
    curve.add_point(curve_segment_jump<Y_T>{}, at, y);
    lastX = at;
    lastY = y;
    lastModelY = modelY;
  };

  for(const auto& segment : segments)
  {
    const auto a = segment->start(), b = segment->end();
    const X_T sx = scale_x(a.x()), ex = scale_x(b.x());
    const Y_T sy = scale_y(a.y()), ey = scale_y(b.y());

    // A hole up to it: the last value, held
    if(a.x() > lastModelX && sx > lastX)
    {
      curve.add_point(ossia::curve_segment_empty<Y_T>{}, sx, lastY);
      lastX = sx;
      lastModelX = a.x();
    }
    // It starts elsewhere than where the curve is: a jump there
    if(a.y() != lastModelY)
      jumpTo(nextAbscissa(lastX), sy, a.y());
    if(ex > lastX)
    {
      curve.add_point(function(*segment), ex, ey);
      lastX = ex;
      lastY = ey;
      lastModelX = b.x();
      lastModelY = b.y();
    }
    // Vertical: a jump to its end
    else if(b.y() != lastModelY)
    {
      jumpTo(nextAbscissa(lastX), ey, b.y());
    }
  }
}
}

template <
    typename X_T, typename Y_T, typename XScaleFun, typename YScaleFun,
    typename Segments>
std::shared_ptr<ossia::curve<X_T, Y_T>> curve(
    XScaleFun scale_x, YScaleFun scale_y, const Segments& segments,
    const std::optional<ossia::destination>& tween)
{
  auto curve = std::make_shared<ossia::curve<X_T, Y_T>>();
  curve->reserve(segments.size() + 1);

  // scale_y is affine: sampled segments are given it as offset and factor.
  const double offset = scale_y(0.);
  const double factor = double(scale_y(1.)) - offset;
  detail::addSegments(*curve, scale_x, scale_y, segments, [&](const auto& segment) {
    return (segment.*CurveTraits<Y_T>::scaled)(offset, factor);
  });

  if(tween)
  {
    curve->set_y0_destination(*tween);
  }

  return curve;
}

// Simpler curve, between [0; 1]
template <typename Segments>
ossia::curve<double, float>
floatCurve(const Segments& segments, const std::optional<ossia::destination>& tween)
{
  ossia::curve<double, float> curve;
  detail::addSegments(
      curve, [](double x) { return x; }, [](double y) { return float(y); }, segments,
      [](const auto& segment) { return (segment.*CurveTraits<float>::scaled)(0., 1.); });

  if(tween)
  {
    curve.set_y0_destination(*tween);
  }

  return curve;
}

}
}
