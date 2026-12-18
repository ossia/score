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

//! An extra outlet with the time of the row playing, in this unit: from the
//! start of the recording, or from the first row for absolute dates.
enum class TimeOutput : int8_t
{
  None,
  Milliseconds,
  Seconds
};

//! How the layer and the node show the data: curves along time, a strip of
//! the values played at the timeline's grid, or the rows as a table.
enum class ViewMode : int8_t
{
  Curves,
  Strip,
  Rows
};

//! The rows played; last = -1: up to the end.
struct RowRange
{
  int64_t first{0};
  int64_t last{-1};
  bool operator==(const RowRange&) const noexcept = default;
};
}
