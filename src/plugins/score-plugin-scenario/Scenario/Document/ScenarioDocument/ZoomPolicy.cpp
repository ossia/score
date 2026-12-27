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
  constexpr double day = 24. * 3600. * 1000.;
  return std::max({shown, TimeVal::fromMsecs(day), TimeVal{content * 2.}});
}

TimeVal ZoomPolicy::pulledPastEnd(
    TimeVal shown, TimeVal content, double pixels, double seconds) noexcept
{
  // Pixels from which it does not get faster, and where it starts to slow down. Near
  // the border of the screen there are only some to pull it by.
  constexpr double fastest = 200., knee = 20., slowest = 0.25;
  if(pixels <= 0. || seconds <= 0.)
    return shown;
  // A pause between two moves is not a long pull
  seconds = std::min(seconds, 0.1);
  const double doublings
      = seconds
        * std::lerp(
            slowest, 1.,
            std::min(1., std::log1p(pixels / knee) / std::log1p(fastest / knee)));
  return std::min(TimeVal{shown * std::exp2(doublings)}, longestShown(shown, content));
}
