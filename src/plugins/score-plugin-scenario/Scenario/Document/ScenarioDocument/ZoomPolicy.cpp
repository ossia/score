// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ZoomPolicy.hpp"

#include <Process/ZoomHelper.hpp>

#include <cmath>

ZoomRatio
ZoomPolicy::sliderPosToZoomRatio(double sliderPos, double cstrMaxTime, int cstrMaxWidth)
{
  // sliderPos is in [0;1] : 0 is zoom max, 1 zoom min.
  /*    auto zMax = std::max(
                          96.,
                          20 + cstrMaxTime/cstrMaxWidth
                          );
  */
  auto zMax = 1.1 * cstrMaxTime / cstrMaxWidth;

  auto mapZoom
      = [](double val, double min, double max) { return (max - min) * val + min; };

  auto zMin = zMax * 0.001;
  return mapZoom(1 - sliderPos, zMin, zMax);
}

double
ZoomPolicy::zoomRatioToSliderPos(ZoomRatio& z, double cstrMaxTime, int cstrMaxWidth)
{
  ZoomRatio zMax = cstrMaxTime / cstrMaxWidth * 1.1;
  if(z == 0)
    z = zMax;

  auto zMin = zMax * 0.001;
  return ((zMax - z) / (zMax - zMin));
}

TimeVal ZoomPolicy::longestShown(TimeVal shown, TimeVal content) noexcept
{
  constexpr double hour = 3600. * 1000.;
  const auto end = std::clamp(
      TimeVal{content * 10.}, TimeVal::fromMsecs(hour), TimeVal::fromMsecs(24. * hour));
  return std::max(shown, end);
}

TimeVal ZoomPolicy::pulledPastEnd(
    TimeVal shown, TimeVal content, double pixels, double seconds) noexcept
{
  // Pixels per second from which it does not get faster, and where it starts to slow down
  constexpr double fastest = 1000., knee = 100.;
  if(pixels <= 0. || seconds <= 0.)
    return shown;
  // A pause between two moves is not a long pull
  seconds = std::min(seconds, 0.1);
  const double doublings
      = seconds * std::min(1., std::log1p(pixels / seconds / knee) / std::log1p(fastest / knee));
  return std::min(TimeVal{shown * std::exp2(doublings)}, longestShown(shown, content));
}
