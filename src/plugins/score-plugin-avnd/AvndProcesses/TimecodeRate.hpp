#pragma once
#include <ossia/sync/smpte.hpp>

#include <halp/controls.hpp>

namespace ao
{
//! The frame rates a timecode is shown in
enum class TimecodeRate
{
  F23_976,
  F24,
  F25,
  F29_97,
  F29_97DF,
  F30,
  F50,
  F59_94,
  F59_94DF,
  F60
};

struct TimecodeRateControl : halp::combobox_t<"Frame rate", TimecodeRate>
{
  struct range
  {
    std::string_view values[10]{"23.976", "24",    "25",    "29.97", "29.97 DF",
                                "30",     "50",    "59.94", "59.94 DF", "60"};
    TimecodeRate init{TimecodeRate::F25};
  };
};

inline ossia::sync::frame_rate to_frame_rate(TimecodeRate r) noexcept
{
  using f = ossia::sync::frame_rate;
  switch(r)
  {
    case TimecodeRate::F23_976:
      return f::fps_23_976;
    case TimecodeRate::F24:
      return f::fps_24;
    case TimecodeRate::F29_97:
      return f::fps_29_97;
    case TimecodeRate::F29_97DF:
      return f::fps_29_97df;
    case TimecodeRate::F30:
      return f::fps_30;
    case TimecodeRate::F50:
      return f::fps_50;
    case TimecodeRate::F59_94:
      return f::fps_59_94;
    case TimecodeRate::F59_94DF:
      return f::fps_59_94df;
    case TimecodeRate::F60:
      return f::fps_60;
    default:
      return f::fps_25;
  }
}
}
