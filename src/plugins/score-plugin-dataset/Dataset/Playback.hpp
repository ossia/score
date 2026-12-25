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

//! How far back from the last row of a frame (or bucket) the node looks for
//! one an outlet plays under Skip or Flag. Bounds the work of a frame of many
//! rows; past it, the outlet plays nothing for that frame.
inline constexpr int64_t maxBucketScan = 64;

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
  //! Rows::calendar: calendar::shift() of t0
  double shift0{};

  bool empty() const noexcept { return last < first; }
};

//! The range clamped to the table: last = -1 or past the end is the last row.
SCORE_PLUGIN_DATASET_EXPORT
Span computeSpan(const Rows& t, RowRange range);

//! The median of the intervals between consecutive rows of [first, last], as
//! they play (Rows::calendar); 0 when there is none. Samples at most 65536
//! intervals.
SCORE_PLUGIN_DATASET_EXPORT
int64_t medianInterval(const Rows& t, int64_t first, int64_t last);

inline int64_t rowTime(const Rows& t, const Span& s, int64_t row) noexcept
{
  if(!t.time.empty())
  {
    if(t.calendar == Calendar::None)
      return t.time[row] - s.t0;
    // A few days at most: added to the exact difference
    return t.time[row] - s.t0
           + std::llround(calendar::shift(t.time[row], t.calendar) - s.shift0);
  }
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

//! Internal: the rows play at their own times scaled by `scale`
//! (TimeScale::ratio(), score time per data time), `speed` times faster.
//! 0: stopped.
inline double internalFlicksPerNs(double speed, double scale = 1.) noexcept
{
  return speed > 0. && scale > 0. ? flicksPerNs * scale / speed : 0.;
}

//! What the node's clock runs at: data time per score time.
inline double dataPerScore(double speed, double scale) noexcept
{
  return speed > 0. && scale > 0. ? speed / scale : 0.;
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

/**
 * Internal timing: the data time at a date of the node, and the date a row is
 * due, both mapped from one anchor so that no error builds up tick after tick.
 *
 * The unit is 1/625 flick = 1/441 ns: at speed 1 a date and a data time are
 * both whole numbers of it, and the mapping is exact. At another speed it is
 * computed in double from the anchor and rounded to the nearest unit
 * (1.4 ps): deterministic, and exact for speeds such as 2 or 0.5.
 *
 * A row is due at the flick nearest to its exact date (half a flick, 0.7 ns,
 * absorbs the rounding of row times to the nanosecond, e.g. 1 / 96 kHz). It
 * plays in the tick whose [prev_date, date) holds that flick, at the frame
 * whose span holds it: with 1 ms rows, row k at floor(k · rate / 1000 / speed).
 *
 * The anchor moves only on a jump, a scrub, a speed change (rounded there to
 * the nearest unit) and when the data is shifted by whole loops.
 */
struct InternalClock
{
  static constexpr int64_t unitsPerFlick = 625;
  static constexpr int64_t unitsPerNs = 441;

  //! Anchor date: flicks + flicksFrac / 625
  int64_t flicks{};
  int64_t flicksFrac{};
  //! Data time at the anchor: ns + nsFrac / 441
  int64_t ns{};
  int64_t nsFrac{};
  double speed{1.};

  static constexpr int64_t floorDiv(int64_t a, int64_t b) noexcept
  {
    const int64_t q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
  }
  static constexpr int64_t floorMod(int64_t a, int64_t b) noexcept
  {
    return a - floorDiv(a, b) * b;
  }

  //! Distances past this (in flicks or ns, 85 days) are mapped in double.
  static constexpr int64_t exactLimit = (int64_t(1) << 62) / unitsPerFlick;
  static constexpr bool exact(double s, int64_t a) noexcept
  {
    return s == 1. && a < exactLimit && a > -exactLimit;
  }
  //! A count in double, clamped where int64 arithmetic stays safe.
  static int64_t toInt(double v) noexcept
  {
    constexpr double lim = double(int64_t(1) << 61);
    return std::llround(v < -lim ? -lim : v > lim ? lim : v);
  }
  //! `whole` + `frac` / `per` += u / `per`, u in double.
  static void
  add(int64_t& whole, int64_t& frac, double u, int64_t per) noexcept
  {
    const double q = std::floor(u / double(per));
    int64_t r = std::llround(u - q * double(per));
    int64_t w = toInt(q);
    if(r >= per)
    {
      r -= per;
      w++;
    }
    else if(r < 0)
    {
      r += per;
      w--;
    }
    whole += w;
    frac = r;
  }

  void reset(int64_t date, int64_t dataNs, double s) noexcept
  {
    flicks = date;
    flicksFrac = 0;
    ns = dataNs;
    nsFrac = 0;
    speed = s;
  }

  //! Data time at `date`, for searches, interpolation and display.
  double dataAt(int64_t date) const noexcept
  {
    const double rel
        = double(date - flicks) * double(unitsPerFlick) - double(flicksFrac);
    return double(ns) + (double(nsFrac) + rel * speed) / double(unitsPerNs);
  }

  //! The date at which the data reaches `dataNs`, to the nearest flick.
  int64_t dueFlick(int64_t dataNs) const noexcept
  {
    const int64_t d = dataNs - ns;
    if(exact(speed, d))
    {
      const int64_t u = flicksFrac + d * unitsPerNs - nsFrac;
      return flicks + floorDiv(u + unitsPerFlick / 2, unitsPerFlick);
    }
    if(speed <= 0.)
      return flicks + toInt(1e300);
    return flicks
           + toInt(
               (double(flicksFrac)
                + (double(d) * double(unitsPerNs) - double(nsFrac)) / speed)
               / double(unitsPerFlick));
  }

  //! Whether `dataNs` is due at or before `date`.
  bool reached(int64_t date, int64_t dataNs) const noexcept
  {
    return dueFlick(dataNs) <= date;
  }

  //! The anchor moved to `date`, from where the data goes on at `s`.
  void reanchorAtDate(int64_t date, double s) noexcept
  {
    const int64_t d = date - flicks;
    if(exact(speed, d))
    {
      const int64_t u = nsFrac + d * unitsPerFlick - flicksFrac;
      ns += floorDiv(u, unitsPerNs);
      nsFrac = floorMod(u, unitsPerNs);
    }
    else
    {
      add(ns, nsFrac,
          double(nsFrac)
              + (double(d) * double(unitsPerFlick) - double(flicksFrac)) * speed,
          unitsPerNs);
    }
    flicks = date;
    flicksFrac = 0;
    speed = s;
  }

  //! The anchor moved to when the data reaches `dataNs`.
  void reanchorAtData(int64_t dataNs) noexcept
  {
    const int64_t d = dataNs - ns;
    if(exact(speed, d))
    {
      const int64_t u = flicksFrac + d * unitsPerNs - nsFrac;
      flicks += floorDiv(u, unitsPerFlick);
      flicksFrac = floorMod(u, unitsPerFlick);
    }
    else if(speed > 0.)
    {
      add(flicks, flicksFrac,
          double(flicksFrac)
              + (double(d) * double(unitsPerNs) - double(nsFrac)) / speed,
          unitsPerFlick);
    }
    ns = dataNs;
    nsFrac = 0;
  }

  //! The data shifted back by `count` loops. The anchor moves to the start
  //! of the loop only once it is far from it (2^40 ns, 18 min), to keep its
  //! products within the exact range without rounding it at every loop.
  void shiftLoops(int64_t count, int64_t loopNs) noexcept
  {
    ns -= count * loopNs;
    constexpr int64_t reanchorPast = int64_t(1) << 40;
    if(ns > reanchorPast || ns < -reanchorPast)
      reanchorAtData(0);
  }
};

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

//! The last row a look back for a valid cell started from, and what it
//! found: a look back from a later row of the same column and span scans the
//! rows after it only. For lookups in the order of the rows, as the cells of a
//! strip from left to right: without it each missing cell looks back
//! maxMissingScan rows again.
struct Lookback
{
  std::size_t col{std::size_t(-1)};
  int64_t from{-1};
  int64_t found{-1};
  //! The cells looked at back from a missing one, all the look backs together
  int64_t scanned{};
};

//! The nearest row from `row` on, in direction `dir` (+1 / -1), whose cell is
//! not missing, within the span and `limit` rows (at most maxMissingScan);
//! -1 when none. Backwards, @p lb saves the rows already looked at.
SCORE_PLUGIN_DATASET_EXPORT
int64_t findValid(
    const Rows& t, const Span& s, std::size_t col, int64_t row, int dir,
    int64_t limit = maxMissingScan, Lookback* lb = nullptr) noexcept;

//! The row whose cell a non-numeric column (or a step) emits for `row` under
//! the policy: the row itself, the last valid one before (Hold, Interpolate),
//! or -1 (Skip, Flag, nothing valid).
SCORE_PLUGIN_DATASET_EXPORT
int64_t heldRow(
    const Rows& t, const Span& s, std::size_t col, int64_t row,
    MissingPolicy policy, Lookback* lb = nullptr) noexcept;

//! The floats a numeric column emits for `row` under the policy, in `out`
//! (the column's width). False: nothing to emit.
//! Interpolate is linear in time between the valid neighbours, when at most
//! `maxGap` missing rows are between them; across a longer gap it holds.
//! @p copied: the row whose cell `out` is, -1 when it is between two rows.
SCORE_PLUGIN_DATASET_EXPORT
bool cell(
    const Rows& t, const Span& s, std::size_t col, int64_t row, MissingPolicy policy,
    std::span<float> out, int64_t maxGap = maxMissingScan, Lookback* lb = nullptr,
    int64_t* copied = nullptr) noexcept;

//! The floats of a numeric column at data time `ns`, between the rows around
//! it. Cubic is a monotone cubic Hermite over the rows' own times: no
//! overshoot between rows of sensor data, however unevenly spaced. Bool
//! columns are always step. Past the last row: the last row.
//! Before the first one: false. Under Interpolate, missing rows are crossed
//! when there are at most `maxGap` of them, as by cell(). @p copied: as by
//! cell().
SCORE_PLUGIN_DATASET_EXPORT
bool sample(
    const Rows& t, const Span& s, std::size_t col, double ns, Interpolation interp,
    MissingPolicy policy, std::span<float> out, int64_t maxGap = maxMissingScan,
    Lookback* lb = nullptr, int64_t* copied = nullptr) noexcept;
}
