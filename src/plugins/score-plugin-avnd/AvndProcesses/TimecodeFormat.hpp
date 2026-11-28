#pragma once
#include <AvndProcesses/TimecodeRate.hpp>

#include <ossia/sync/smpte.hpp>

#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <optional>
#include <string>

namespace ao
{
//! Seconds to a timecode such as 01:00:10:12, and a timecode to seconds
struct TimecodeFormat
{
  halp_meta(name, "Timecode Format")
  halp_meta(c_name, "timecode_format")
  halp_meta(category, "Timing/Control")
  halp_meta(author, "ossia team")
  halp_meta(description, "Converts seconds to an SMPTE timecode, and a timecode to seconds")
  halp_meta(manual_url, "https://ossia.io/score-docs/processes/timecode-format.html")
  halp_meta(uuid, "6df48d7e-c0c6-451a-aaac-1687f232f16e")

  struct
  {
    halp::val_port<"Seconds", std::optional<double>> seconds{};
    halp::val_port<"Timecode", std::optional<std::string>> text{};
    TimecodeRateControl rate;
  } inputs;

  struct
  {
    halp::val_port<"Timecode", std::optional<std::string>> text{};
    halp::val_port<"Seconds", std::optional<double>> seconds{};
    halp::val_port<"Frames", std::optional<int>> frames{};
  } outputs;

  void operator()()
  {
    const auto r = to_frame_rate(inputs.rate.value);
    if(inputs.seconds.value)
    {
      const auto t = ossia::sync::from_seconds(*inputs.seconds.value, r);
      outputs.text = ossia::sync::to_string(t);
      outputs.frames = int(ossia::sync::to_frame_count(t));
    }
    if(inputs.text.value)
    {
      if(auto t = ossia::sync::parse_smpte(*inputs.text.value, r))
      {
        outputs.seconds = ossia::sync::to_seconds(*t);
        outputs.frames = int(ossia::sync::to_frame_count(*t));
      }
    }
  }
};
}
