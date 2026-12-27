#include "StepLayout.hpp"

#include <ossia/detail/algorithms.hpp>

namespace Process
{
bool linesUp(
    std::span<const StepLoop> lanes, double span, double width, double minStep) noexcept
{
  return span > 0. && ossia::all_of(lanes, [&](const StepLoop& l) {
    return l.division > 0 && width * l.unit() / span >= minStep;
  });
}

int playedCell(int64_t played, StepLoop lane, double span) noexcept
{
  if(played < 0 || lane.length <= 0 || lane.division <= 0)
    return -1;
  const int step = int(played % lane.length);
  if(span <= 0.)
    return step;
  const auto at
      = int64_t(std::floor(std::fmod(played * lane.unit(), span) / lane.unit() + 1e-6));
  return at < lane.stepsIn(span) && at % lane.length == step ? int(at) : step;
}
}
