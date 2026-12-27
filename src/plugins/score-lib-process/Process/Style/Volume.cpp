#include "Volume.hpp"

#include <ossia/math/safe_math.hpp>

#include <algorithm>

namespace Process
{
double boundedVolume(double gain) noexcept
{
  static const double max = volumeScale.positionToGain(1.);
  return ossia::safe_isfinite(gain) ? std::clamp(gain, 0., max) : 1.;
}
}
