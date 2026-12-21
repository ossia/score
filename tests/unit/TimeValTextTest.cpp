// A TimeVal's text, as the inspector's dates and durations and the playing
// interval's counter show it: hours keep counting past a day.

#include <Process/TimeValue.hpp>

#include <ossia/detail/flicks.hpp>

#include <catch2/catch_test_macros.hpp>

namespace
{
constexpr int64_t ms = ossia::flicks_per_millisecond<int64_t>;
constexpr int64_t second = 1000 * ms;
constexpr int64_t minute = 60 * second;
constexpr int64_t hour = 60 * minute;
}

TEST_CASE("A TimeVal's text counts hours past a day", "[time]")
{
  // As before under a day
  CHECK(TimeVal{int64_t(0)}.toString() == "0 s 0 ms");
  CHECK(TimeVal{3 * second + 500 * ms}.toString() == "3 s 500 ms");
  CHECK(TimeVal{2 * minute}.toString() == "2 min 0 s 0 ms");
  CHECK(
      TimeVal{hour + 2 * minute + 3 * second + 4 * ms}.toString()
      == "1 h 2 min 3 s 4 ms");
  CHECK(TimeVal{24 * hour - ms}.toString() == "23 h 59 min 59 s 999 ms");
  CHECK(TimeVal{ossia::time_value::infinity}.toString() == "23 h 59 min 59 s 999 ms");

  // A day and more
  CHECK(TimeVal{24 * hour}.toString() == "24 h 0 s 0 ms");
  CHECK(TimeVal{18'015'200 * second}.toString() == "5004 h 13 min 20 s 0 ms");

  // Before zero: signed, not wrapped to the previous day
  CHECK(TimeVal{-(second + 500 * ms)}.toString() == "-1 s 500 ms");
}
