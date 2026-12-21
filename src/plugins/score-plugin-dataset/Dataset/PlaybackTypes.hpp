#pragma once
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

//! The rows played; last = -1: up to the end.
struct RowRange
{
  int64_t first{0};
  int64_t last{-1};
  bool operator==(const RowRange&) const noexcept = default;
};
}
