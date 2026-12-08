#pragma once
#include <AvndProcesses/TimecodeRate.hpp>

#include <ossia/sync/smpte.hpp>

#include <halp/audio.hpp>
#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <cmath>
#include <string>

namespace ao
{
/**
 * Where the interval this process is in stands: its position, timecode, bar,
 * beat, tempo and speed, in its own time base.
 */
struct Transport
{
  halp_meta(name, "Transport")
  halp_meta(c_name, "transport_info")
  halp_meta(category, "Timing/Control")
  halp_meta(author, "ossia team")
  halp_meta(description, "The position, timecode, bar, beat, tempo and speed of the interval it is in")
  halp_meta(manual_url, "https://ossia.io/score-docs/processes/transport.html")
  halp_meta(uuid, "11d04672-2761-4d57-8b93-68c077b334e4")

  struct
  {
    TimecodeRateControl rate;
    halp::spinbox_f32<"Offset (s)", halp::range{-86400., 86400., 0.}> offset;
  } inputs;

  struct
  {
    halp::val_port<"Position", double> position{};
    halp::val_port<"Timecode", std::string> timecode{};
    halp::val_port<"Quarters", double> quarters{};
    halp::val_port<"Bar", int> bar{1};
    halp::val_port<"Beat", int> beat{1};
    halp::val_port<"Subdivision", int> subdivision{1};
    halp::val_port<"Tempo", double> tempo{120.};
    halp::val_port<"Speed", double> speed{1.};
    halp::val_port<"Playing", bool> playing{};
  } outputs;

  double rate{};
  void prepare(halp::setup s) { rate = s.rate; }

  using tick = halp::tick_flicks;
  void operator()(const halp::tick_flicks& tk)
  {
    constexpr double flicks = 705'600'000.;
    const double seconds = tk.start_in_flicks / flicks;
    outputs.position = seconds;
    outputs.timecode = ossia::sync::to_string(ossia::sync::from_seconds(
        seconds + inputs.offset.value, to_frame_rate(inputs.rate.value)));
    outputs.quarters = tk.start_position_in_quarters;

    const int num = tk.signature.num > 0 ? tk.signature.num : 4;
    const int denom = tk.signature.denom > 0 ? tk.signature.denom : 4;
    const double beat_len = 4. / denom;
    const double in_bar = std::max(0., tk.start_position_in_quarters - tk.bar_at_start);
    const double beats = in_bar / beat_len;
    outputs.bar = int(tk.bar_index) + 1;
    outputs.beat = std::clamp(int(std::floor(beats)) + 1, 1, num);
    outputs.subdivision
        = std::clamp(int(std::floor((beats - std::floor(beats)) * 4.)) + 1, 1, 4);
    outputs.tempo = tk.tempo;

    const double played = (tk.end_in_flicks - tk.start_in_flicks) / flicks;
    const double real = rate > 0. ? tk.frames / rate : 0.;
    outputs.speed = real > 0. ? played / real : 0.;
    outputs.playing = played != 0.;
  }
};
}
