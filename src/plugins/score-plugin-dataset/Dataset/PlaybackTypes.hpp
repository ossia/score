#pragma once
#include <Dataset/Calendar.hpp>

#include <cstdint>

namespace Dataset
{
//! Whether the .score keeps a reference to the file or the table itself.
enum class StorageMode : int8_t
{
  Reference,
  Embedded
};

//! FollowsParent: the data span is stretched over the process duration.
//! Internal: the rows play at their own times, scaled by Speed.
enum class Timing : int8_t
{
  FollowsParent,
  Internal
};

enum class Interpolation : int8_t
{
  Step,
  Linear,
  Cubic
};

//! What a missing cell (NaN, empty list, none) plays. Hold: the last valid
//! value again. Interpolate: linear between the valid neighbours. Skip:
//! nothing. Flag: nothing, and the column is listed on the Flags outlet.
enum class MissingPolicy : int8_t
{
  Hold,
  Interpolate,
  Skip,
  Flag
};

//! Where automations made together go in the slots of their interval
enum class AutomationSlots : int8_t
{
  //! Each in a slot of its own, after the slots there are
  Each,
  //! All in one slot, drawn over each other
  One
};

//! An extra outlet with the whole row.
enum class RowOutput : int8_t
{
  None,
  List,
  Map
};

/**
 * @brief An extra outlet with the time of the row playing.
 *
 * As score does for units: with a unit (Milliseconds, Seconds) the time is
 * converted to it, and the outlet declares it; Raw has no unit and sends the
 * number of the file as it is.
 *
 * - Milliseconds, Seconds: from the start of the recording, or from the
 *   first row for absolute dates; a float.
 * - Raw: the row's time as a number of the file's time unit, not shifted:
 *   seconds, milliseconds... as written, Unix times as written, sample
 *   indices as written; seconds since 1970 for dates written as text. The
 *   time the row plays at: a late row played at once (RowOrder::AsStored)
 *   sends the time it plays at. An int when every time of the table is a
 *   whole number of the unit that fits an int (32 bits), else a float.
 *   Rows at the rate have no time in the file: their time in seconds.
 *
 * Saved as its number: new ones go at the end.
 */
enum class TimeOutput : int8_t
{
  None,
  Milliseconds,
  Seconds,
  Raw
};

//! How the layer and the node show the data: curves along time, a strip of
//! the values played at the timeline's grid, or the rows as a table.
enum class ViewMode : int8_t
{
  Curves,
  Strip,
  Rows
};

//! The entries of the choice of how the data is shown: Strip is offered as
//! its values and as their changes (ProcessModel::stripDelta).
struct Reading
{
  ViewMode mode{ViewMode::Curves};
  bool delta{};

  static constexpr int count = 4;
  static constexpr Reading at(int index) noexcept
  {
    switch(index)
    {
      case 1:
        return {ViewMode::Strip, false};
      case 2:
        return {ViewMode::Strip, true};
      case 3:
        return {ViewMode::Rows, false};
      default:
        return {ViewMode::Curves, false};
    }
  }
  constexpr int index() const noexcept
  {
    switch(mode)
    {
      case ViewMode::Strip:
        return delta ? 2 : 1;
      case ViewMode::Rows:
        return 3;
      default:
        return 0;
    }
  }
  constexpr bool operator==(const Reading&) const noexcept = default;
};

//! The units of a TimeScale. Month and Year are those of std::chrono: a
//! twelfth of 365.2425 days, and 365.2425 days; or, for the data's dates
//! with TimeScale::calendar, those of the calendar. Saved as their number.
enum class ScaleUnit : int8_t
{
  Millisecond,
  Second,
  Minute,
  Hour,
  Day,
  Week,
  Month,
  Year
};
inline constexpr ScaleUnit lastScaleUnit = ScaleUnit::Year;

constexpr int64_t scaleUnitNs(ScaleUnit u) noexcept
{
  constexpr int64_t s = 1'000'000'000;
  switch(u)
  {
    case ScaleUnit::Millisecond:
      return 1'000'000;
    case ScaleUnit::Second:
      return s;
    case ScaleUnit::Minute:
      return 60 * s;
    case ScaleUnit::Hour:
      return 3600 * s;
    case ScaleUnit::Day:
      return 86400 * s;
    case ScaleUnit::Week:
      return 7 * 86400 * s;
    case ScaleUnit::Month:
      return 2'629'746 * s;
    case ScaleUnit::Year:
      return 31'556'952 * s;
  }
  return s;
}

/**
 * @brief How long the data lasts in score: `data` of the data's time last
 * `score` in the score ("1 day of data in 1 minute").
 *
 * The static mapping of the process, chosen at import: the box's length at
 * the drop and with "Resize the box", and, under Timing::Internal, when each
 * row plays. The Speed control multiplies it live: at speed 1 the rows play
 * at this scale. The units are kept as chosen, to be shown again.
 *
 * Months and years of data are the average ones by default: one ratio. With
 * `calendar`, and dates as the times, each month (year) of the calendar is
 * one: a 28-day February lasts in score as long as a 31-day January
 * (calendarOf(), Calendar).
 */
struct TimeScale
{
  static constexpr int32_t maxCount = 1'000'000;
  int32_t data{1};
  ScaleUnit dataUnit{ScaleUnit::Second};
  int32_t score{1};
  ScaleUnit scoreUnit{ScaleUnit::Second};
  //! Months or years of data counted on the calendar
  bool calendar{};

  //! Score time per data time
  constexpr double ratio() const noexcept
  {
    return (double(score) * double(scaleUnitNs(scoreUnit)))
           / (double(data) * double(scaleUnitNs(dataUnit)));
  }
  constexpr bool identity() const noexcept { return ratio() == 1.; }
  //! The unit of data can be counted on the calendar
  constexpr bool calendarUnit() const noexcept
  {
    return dataUnit == ScaleUnit::Month || dataUnit == ScaleUnit::Year;
  }
  constexpr bool operator==(const TimeScale&) const noexcept = default;
};

//! How the times of a table play under @p s: on the calendar when it asks
//! for it, counts months or years, and the times are dates (@p dates).
constexpr Calendar calendarOf(const TimeScale& s, bool dates) noexcept
{
  if(!s.calendar || !dates)
    return Calendar::None;
  return s.dataUnit == ScaleUnit::Month  ? Calendar::Months
         : s.dataUnit == ScaleUnit::Year ? Calendar::Years
                                         : Calendar::None;
}

//! The rows played; last = -1: up to the end.
struct RowRange
{
  int64_t first{0};
  int64_t last{-1};
  bool operator==(const RowRange&) const noexcept = default;
};
}
