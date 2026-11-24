#pragma once
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/flicks.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace Recording
{
//! Dates of the box further apart than this between two ticks are a jump
//! (2 ms): a take ends where it was
inline constexpr int64_t seek_tolerance = 2 * ossia::flicks_per_millisecond<int64_t>;

/**
 * The sample of a tick a date of the box falls on, as
 * token_request::to_physical_time_in_tick, with exact integers: the dates
 * where a take of a given length ends land on the sample they are on, not
 * one before it where a floating point product falls just short.
 */
inline int64_t sample_in_tick(
    const ossia::token_request& tk, int64_t date, double ratio) noexcept
{
  if(tk.start_sample < 0 || tk.length_sample < 0)
    return tk.to_physical_time_in_tick(ossia::time_value{date}, ratio);
  const int64_t dt = std::abs((tk.date - tk.prev_date).impl);
  if(dt <= 0)
    return tk.start_sample;
  const int64_t in_tick
      = tk.speed < 0. ? (tk.prev_date.impl - date) : (date - tk.prev_date.impl);
  const int64_t s = tk.start_sample + in_tick * tk.length_sample / dt;
  return std::clamp<int64_t>(s, tk.start_sample, int64_t(tk.start_sample) + tk.length_sample);
}

/**
 * The date of the box a musical position of a tick is at, to the nearest
 * flick: a line of the grid a take starts on is dated where it is, not a flick
 * before it, which would end a take of a given length a sample early.
 */
inline int64_t date_at_position(const ossia::token_request& tk, double position) noexcept
{
  const double span = tk.musical_end_position - tk.musical_start_position;
  if(!(std::abs(span) > 0.))
    return tk.prev_date.impl;
  const double t = (position - tk.musical_start_position) / span;
  return tk.prev_date.impl
         + int64_t(std::llround(t * double((tk.date - tk.prev_date).impl)));
}

/**
 * When a take waiting for a line of the grid starts. Counted in, the lines
 * closer than `bars` bars to where it began waiting go by: the count-in
 * clicks a whole bar at least, playing or starting playback.
 */
struct StartGate
{
  //! Musical position, in quarters, where the take began waiting
  double from{-1.};

  void reset() noexcept { from = -1.; }
  void waitFrom(const ossia::token_request& tk) noexcept
  {
    if(from < 0.)
      from = tk.musical_start_position;
  }
  bool accepts(
      double position, double bars, const ossia::time_signature& sig) const noexcept
  {
    if(bars <= 0.)
      return true;
    const double quarters_per_bar
        = (sig.upper > 0 && sig.lower > 0) ? 4. * sig.upper / sig.lower : 4.;
    return position >= from + bars * quarters_per_bar - 1e-6;
  }
};
}
