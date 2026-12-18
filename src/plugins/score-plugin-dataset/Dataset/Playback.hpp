#pragma once
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Rows.hpp>
#include <Dataset/Table.hpp>

#include <cmath>
#include <score_plugin_dataset_export.h>

#include <cstdint>
#include <limits>
#include <span>

/**
 * Timing and interpolation of a table being played, as pure functions: the
 * node runs them on the audio thread, the tests call them directly.
 *
 * Times are in nanoseconds of data time, relative to the first row played.
 * The rows are those of a table, or those of a streamed table loaded now:
 * a row that is not loaded reads as missing.
 */
namespace Dataset::Playback
{
inline constexpr double flicksPerNs = 705'600'000. / 1'000'000'000.;

//! How far a missing cell looks for a valid neighbour. Bounds the work done
//! for one cell on the audio thread; past it the cell has no neighbour.
inline constexpr int64_t maxMissingScan = 4096;

//! a - b in out; true when it does not fit.
constexpr bool subOverflows(int64_t a, int64_t b, int64_t& out) noexcept
{
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_sub_overflow(a, b, &out);
#else
  constexpr int64_t hi = std::numeric_limits<int64_t>::max();
  constexpr int64_t lo = std::numeric_limits<int64_t>::min();
  if((b < 0 && a > hi + b) || (b > 0 && a < lo + b))
    return true;
  out = a - b;
  return false;
#endif
}

//! a + b in out; true when it does not fit.
constexpr bool addOverflows(int64_t a, int64_t b, int64_t& out) noexcept
{
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_add_overflow(a, b, &out);
#else
  constexpr int64_t hi = std::numeric_limits<int64_t>::max();
  constexpr int64_t lo = std::numeric_limits<int64_t>::min();
  if((b > 0 && a > hi - b) || (b < 0 && a < lo - b))
    return true;
  out = a + b;
  return false;
#endif
}

//! The rows played and their times.
struct Span
{
  int64_t first{0};
  int64_t last{-1};
  //! Time column: the time of the first row played.
  int64_t t0{};
  //! No time column: nanoseconds between two rows.
  double nsPerRow{};
  //! Time of the last row.
  int64_t dataNs{};
  //! What one loop lasts: the last row is held for one median row interval.
  int64_t loopNs{};

  bool empty() const noexcept { return last < first; }
};

//! The range clamped to the table: last = -1 or past the end is the last row.
SCORE_PLUGIN_DATASET_EXPORT
Span computeSpan(const Rows& t, RowRange range);

//! The median of the intervals between consecutive rows of [first, last];
//! 0 when there is none. Samples at most 65536 intervals.
SCORE_PLUGIN_DATASET_EXPORT
int64_t medianInterval(const Rows& t, int64_t first, int64_t last);

inline int64_t rowTime(const Rows& t, const Span& s, int64_t row) noexcept
{
  if(!t.time.empty())
    return t.time[row] - s.t0;
  return std::llround(double(row - s.first) * s.nsPerRow);
}

//! The first row of the span at or after `ns`; last + 1 when there is none.
SCORE_PLUGIN_DATASET_EXPORT
int64_t lowerBound(const Rows& t, const Span& s, double ns) noexcept;

//! The first row of the span after `ns`; last + 1 when there is none.
SCORE_PLUGIN_DATASET_EXPORT
int64_t upperBound(const Rows& t, const Span& s, double ns) noexcept;

//! The row playing at `ns`: the last one at or before it; first - 1 if none.
inline int64_t rowAt(const Rows& t, const Span& s, double ns) noexcept
{
  return upperBound(t, s, ns) - 1;
}

//! FollowsParent: the span [0, dataNs] is stretched over the parent's
//! duration. Without a duration, or with all the rows at one time, the rows
//! play at their own pace.
inline double followsParentFlicksPerNs(const Span& s, int64_t parentDuration) noexcept
{
  if(parentDuration <= 0 || s.dataNs <= 0)
    return flicksPerNs;
  return double(parentDuration) / double(s.dataNs);
}

//! Internal: the rows play at their own times, `speed` times faster.
//! 0: stopped.
inline double internalFlicksPerNs(double speed) noexcept
{
  return speed > 0. ? flicksPerNs / speed : 0.;
}

//! Where a data time lands on the node's timeline, rounded to a flick.
inline int64_t toFlicks(double ns, double flicksPerNs) noexcept
{
  return std::llround(ns * flicksPerNs);
}

//! The data time at a date of the node. A division, so that a date that
//! stands for a whole number of nanoseconds gives exactly that number.
inline double toData(int64_t flicks, double flicksPerNs) noexcept
{
  return flicksPerNs > 0. ? double(flicks) / flicksPerNs : 0.;
}

//! Into [0, loopNs).
inline double wrap(double ns, int64_t loopNs) noexcept
{
  if(loopNs <= 0)
    return ns;
  double r = std::fmod(ns, double(loopNs));
  return r < 0. ? r + double(loopNs) : r;
}

constexpr float lerp(float a, float b, float u) noexcept
{
  return a + (b - a) * u;
}

//! The tangent of a monotone cubic at a row between a segment of slope dPrev
//! lasting hPrev and one of slope dNext lasting hNext (Fritsch-Butland, as in
//! PCHIP): 0 at a local extremum, else the harmonic mean of the slopes
//! weighted by the intervals. It is never more than 3 times either slope, so
//! the curve stays within its rows and keeps their monotony.
constexpr double
monotoneTangent(double dPrev, double hPrev, double dNext, double hNext) noexcept
{
  if(dPrev * dNext <= 0.)
    return 0.;
  const double w1 = 2. * hNext + hPrev;
  const double w2 = hNext + 2. * hPrev;
  return (w1 + w2) / (w1 / dPrev + w2 / dNext);
}

//! Cubic Hermite from v1 (u = 0) to v2 (u = 1) over an interval h, with
//! tangents m1, m2 per unit of h.
constexpr double
hermite(double v1, double v2, double m1, double m2, double h, double u) noexcept
{
  const double u2 = u * u;
  const double u3 = u2 * u;
  return (2. * u3 - 3. * u2 + 1.) * v1 + (u3 - 2. * u2 + u) * h * m1
         + (-2. * u3 + 3. * u2) * v2 + (u3 - u2) * h * m2;
}

//! A numeric cell whose floats are all NaN, an empty ragged list, a none value.
SCORE_PLUGIN_DATASET_EXPORT
bool missing(const Rows& t, std::size_t col, int64_t row) noexcept;

//! The nearest row from `row` on, in direction `dir` (+1 / -1), whose cell is
//! not missing, within the span and maxMissingScan rows; -1 when none.
SCORE_PLUGIN_DATASET_EXPORT
int64_t
findValid(const Rows& t, const Span& s, std::size_t col, int64_t row, int dir) noexcept;

//! The row whose cell a non-numeric column (or a step) emits for `row` under
//! the policy: the row itself, the last valid one before (Hold, Interpolate),
//! or -1 (Skip, Flag, nothing valid).
SCORE_PLUGIN_DATASET_EXPORT
int64_t heldRow(
    const Rows& t, const Span& s, std::size_t col, int64_t row,
    MissingPolicy policy) noexcept;

//! The floats a numeric column emits for `row` under the policy, in `out`
//! (the column's width). False: nothing to emit.
//! Interpolate is linear in time between the valid neighbours.
SCORE_PLUGIN_DATASET_EXPORT
bool cell(
    const Rows& t, const Span& s, std::size_t col, int64_t row, MissingPolicy policy,
    std::span<float> out) noexcept;

//! The floats of a numeric column at data time `ns`, between the rows around
//! it. Cubic is a monotone cubic Hermite over the rows' own times: no
//! overshoot between rows of sensor data, however unevenly spaced. Bool
//! columns are always step. Past the last row: the last row.
//! Before the first one: false.
SCORE_PLUGIN_DATASET_EXPORT
bool sample(
    const Rows& t, const Span& s, std::size_t col, double ns, Interpolation interp,
    MissingPolicy policy, std::span<float> out) noexcept;
}
