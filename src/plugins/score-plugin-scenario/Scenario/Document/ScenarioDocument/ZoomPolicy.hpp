#pragma once
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <algorithm>
#include <score_plugin_scenario_export.h>

namespace ZoomPolicy
{
//! Widest the scene of the scenario view gets, in pixels. QGraphicsView maps
//! the rect of every item it paints to the viewport and rounds it to a QRect,
//! so scene coordinates must stay well within int range: an item placed at
//! this width can still extend by as much again (an interval's max duration
//! is bounded by it as well) along with the view's own offsets.
inline constexpr double maxSceneWidth = 1 << 28;

//! Finest zoom whatever the duration: 1000 flicks per pixel, about 700 pixels
//! per millisecond
inline constexpr ZoomRatio finestZoomRatio = 1000.;

//! The finest zoom at which @p extent flicks fit in maxSceneWidth
constexpr ZoomRatio minZoomRatio(double extent) noexcept
{
  return std::max(finestZoomRatio, extent / maxSceneWidth);
}

//! How long zooming out may make the displayed interval, which has this content and
//! is this long: ten times the content, from an hour to a day.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_TEST_EXPORT TimeVal
longestShown(TimeVal shown, TimeVal content) noexcept;

//! How long it gets when its overview is pulled by some pixels past its end, in some
//! seconds. Faster when it is pulled faster, but less and less so: at most twice as
//! long after a second.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_TEST_EXPORT TimeVal
pulledPastEnd(TimeVal shown, TimeVal content, double pixels, double seconds) noexcept;

ZoomRatio sliderPosToZoomRatio(double sliderPos, double cstrMaxTime, int cstrMaxWidth);
double zoomRatioToSliderPos(ZoomRatio& z, double cstrMaxTime, int cstrMaxWidth);
}
