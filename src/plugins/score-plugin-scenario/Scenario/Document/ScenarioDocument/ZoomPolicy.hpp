#pragma once
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <algorithm>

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

//! How long zooming out may make the displayed interval: past
//! TimeVal::infinite_min, a duration counts as infinite and is drawn with no
//! width at all.
inline constexpr TimeVal maxGuiDuration{ossia::time_value::infinite_min / 2};

ZoomRatio sliderPosToZoomRatio(double sliderPos, double cstrMaxTime, int cstrMaxWidth);
double zoomRatioToSliderPos(ZoomRatio& z, double cstrMaxTime, int cstrMaxWidth);
}
