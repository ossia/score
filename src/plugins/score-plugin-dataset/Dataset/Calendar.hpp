#pragma once
#include <cstdint>

namespace Dataset
{
/**
 * @brief How the months or years of a time scale count the data's dates
 * (TimeScale::calendar).
 *
 * None: every month lasts the average one of std::chrono, 30.436875 days, a
 * year 365.2425 days; one ratio between data time and score time. Months,
 * Years: each month (year) of the calendar lasts the average one, whatever
 * its days: February is as long in score as January, and the ratio varies
 * with the date. Data times are then mapped through calendarShift().
 */
enum class Calendar : int8_t
{
  None,
  Months,
  Years
};

namespace calendar
{
struct Civil
{
  int64_t year;
  unsigned month; // 1..12
  unsigned day;   // 1..31
};

constexpr int64_t floorDiv(int64_t a, int64_t b) noexcept
{
  const int64_t q = a / b;
  return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

// Howard Hinnant's days_from_civil and civil_from_days
constexpr int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) noexcept
{
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + int64_t(doe) - 719468;
}

constexpr Civil civilFromDays(int64_t z) noexcept
{
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = unsigned(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = int64_t(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  return {y + (m <= 2), m, d};
}

inline constexpr int64_t secondsPerDay = 86'400;
inline constexpr int64_t nsPerSecond = 1'000'000'000;
//! std::chrono::months and years, in seconds
inline constexpr int64_t monthSeconds = 2'629'746;
inline constexpr int64_t yearSeconds = 31'556'952;

/**
 * @brief Where the date @p t (nanoseconds since 1970, UTC) lands when each
 * calendar month or year since 1970 lasts the average one, minus @p t.
 *
 * Within a month the time runs at its month's pace. A few days at most, so
 * that the difference of two dates keeps its nanoseconds. Bounded work, no
 * allocation: for the audio thread.
 */
constexpr double shift(int64_t t, Calendar c) noexcept
{
  if(c == Calendar::None)
    return 0.;
  const int64_t days = floorDiv(t, secondsPerDay * nsPerSecond);
  const Civil cv = civilFromDays(days);
  int64_t index{}, start{}, next{}, unit{};
  if(c == Calendar::Months)
  {
    index = (cv.year - 1970) * 12 + int64_t(cv.month) - 1;
    start = daysFromCivil(cv.year, cv.month, 1);
    next = cv.month == 12 ? daysFromCivil(cv.year + 1, 1, 1)
                          : daysFromCivil(cv.year, cv.month + 1, 1);
    unit = monthSeconds;
  }
  else
  {
    index = cv.year - 1970;
    start = daysFromCivil(cv.year, 1, 1);
    next = daysFromCivil(cv.year + 1, 1, 1);
    unit = yearSeconds;
  }
  // Where the period starts, averaged, minus where it starts: whole seconds,
  // a few days' worth, exact
  const int64_t base = index * unit - start * secondsPerDay;
  // Into the period: never past the range of int64, even near its ends
  constexpr int64_t nsPerDay = secondsPerDay * nsPerSecond;
  const int64_t inDay = t % nsPerDay < 0 ? t % nsPerDay + nsPerDay : t % nsPerDay;
  const int64_t into = inDay + (days - start) * nsPerDay;
  const double pace = double(unit) / double((next - start) * secondsPerDay) - 1.;
  return double(base) * double(nsPerSecond) + double(into) * pace;
}

//! The nanoseconds from @p first to @p last, as they play under @p c.
constexpr int64_t span(int64_t first, int64_t last, Calendar c) noexcept
{
  const double d = shift(last, c) - shift(first, c);
  return last - first + int64_t(d < 0. ? d - 0.5 : d + 0.5);
}
}
}
