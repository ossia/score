#pragma once

#include <ossia/sync/timecode_synchronizer.hpp>

#include <halp/audio.hpp>
#include <halp/clock.hpp>
#include <halp/follow.hpp>
#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <optional>

namespace ao
{

struct TimecodeSynchronizer
{
  halp_meta(name, "Timecode Synchronizer")
  halp_meta(c_name, "smooth_timecode_synchronizer")
  halp_meta(category, "Timing/Control")
  halp_meta(author, "ossia team")
  halp_meta(
      description,
      "Converts timecode and/or speed inputs into smooth speed variations "
      "with minimal position jumps, optimized for audio resampling.")
  halp_meta(
      manual_url, "https://ossia.io/score-docs/processes/timecode-synchronizer.html")
  halp_meta(uuid, "d479d5cc-d4cb-4180-80b1-44ec1786bca3")

  enum TimeFormat
  {
    Seconds,
    Milliseconds,
    Microseconds,
    Nanoseconds,
    Flicks
  };

  enum SyncMode
  {
    Both,
    Speed,
    Timecode,
  };

  enum NoSyncBehaviour
  {
    Stall,
    Zero,
    KeepSpeed,
  };

  struct
  {
    halp::val_port<"Timecode", double> estimatedTimecode{0.0};
    halp::val_port<"Speed", double> estimatedSpeed{1.0};
    halp::val_port<"Validity", bool> validInput{false};

    halp::combobox_t<"Sync Mode", SyncMode> syncMode{SyncMode::Both};
    halp::combobox_t<"Input format", TimeFormat> inputFormat{TimeFormat::Seconds};
    halp::combobox_t<"If no sync", NoSyncBehaviour> noSyncBehaviour{Stall};

    halp::knob_f32<"Jump threshold", halp::range{0.001, 10, 1.}> positionJumpThreshold{
        1.0};
    halp::knob_f32<"Max speed correction", halp::range{0., 10., 1.}> maxSpeedCorrection{
        0.1};
    halp::knob_f32<"Correction time constant", halp::range{0.001, 100., 1.}>
        correctionTimeConstant{1.0};
    halp::knob_f32<"Smoothing factor", halp::range{0., 1., 0.95}> speedSmoothingFactor{
        0.95};
    halp::knob_f32<"Dead reckoning timeout", halp::range{0., 10., 1.}>
        deadReckoningTimeout{2.0};

    halp::knob_f32<"Speed estimation window", halp::range{0.01, 2., 0.1}>
        speedEstimationWindow{0.1};
    halp::knob_f32<"Speed filter strength", halp::range{0., 1., 0.8}>
        speedFilterStrength{0.8};

    halp::combobox_t<"Output format", TimeFormat> outputFormat{TimeFormat::Seconds};

    struct : halp::toggle<"Drive interval", halp::toggle_setup{.init = true}>
    {
      static constexpr bool missing_value() noexcept { return false; }
    } drive;
  } inputs;

  //! The interval follows the timecode with this process's own controls
  halp::follow_settings follow_settings() const noexcept
  {
    return {
        .drive = inputs.drive.value,
        .mode = halp::follow_settings::mode_t(int(inputs.syncMode.value)),
        .if_no_clock = halp::follow_settings::no_clock_t(int(inputs.noSyncBehaviour.value)),
        .jump_threshold = inputs.positionJumpThreshold.value,
        .max_correction = inputs.maxSpeedCorrection.value,
        .time_constant = inputs.correctionTimeConstant.value,
        .smoothing = inputs.speedSmoothingFactor.value,
        .dead_reckoning = inputs.deadReckoningTimeout.value,
        .estimation_window = inputs.speedEstimationWindow.value,
        .filter_strength = inputs.speedFilterStrength.value};
  }

  struct
  {
    halp::val_port<"Speed", double> speed{1.0};
    halp::val_port<"Tempo", double> tempo{120.0};
    halp::val_port<"Timecode", std::optional<double>> timecode{};
    halp::val_port<"Estimated Speed", double> estimatedSpeed{1.0};
  } outputs;

  halp::setup config;
  void prepare(halp::setup s)
  {
    config = s;
    m_sync.prepare(s.rate, 16);
  }

  using tick = halp::tick_flicks;
  void operator()(halp::tick_flicks tk)
  {
    if(config.rate <= 0)
      return;

    auto& o = m_sync.opts;
    o.mode = ossia::sync::timecode_synchronizer::sync_mode(int(inputs.syncMode.value));
    o.if_no_sync
        = ossia::sync::timecode_synchronizer::no_sync(int(inputs.noSyncBehaviour.value));
    o.jump_threshold = inputs.positionJumpThreshold;
    o.max_speed_correction = inputs.maxSpeedCorrection;
    o.correction_time_constant = inputs.correctionTimeConstant;
    o.smoothing = inputs.speedSmoothingFactor;
    o.dead_reckoning_timeout = inputs.deadReckoningTimeout;
    o.estimation_window = inputs.speedEstimationWindow;
    o.filter_strength = inputs.speedFilterStrength;

    const double speed = inputs.estimatedSpeed;
    const auto res = m_sync.update(
        tk.frames / config.rate,
        {.timecode = to_seconds(inputs.estimatedTimecode),
         .speed = speed,
         .valid = inputs.validInput,
         .speed_valid = speed > -10. && speed < 10.});

    outputs.speed = res.speed;
    outputs.tempo = res.speed * 120.;
    outputs.estimatedSpeed = res.estimated_speed;
    if(res.timecode)
      outputs.timecode = from_seconds(*res.timecode);

    clock_out.valid = inputs.validInput;
    clock_out.running = inputs.validInput && speed != 0.;
    clock_out.position = to_seconds(inputs.estimatedTimecode);
    clock_out.speed = speed;
    clock_out.host_ns = tk.host_time_ns;
  }

  //! What comes in, as a clock: the interval this process is in can follow it
  halp::clock_sample clock_out;

  void reset() { m_sync.reset(); }

private:
  double to_seconds(double v) const noexcept
  {
    switch(inputs.inputFormat)
    {
      default:
      case Seconds:
        return v;
      case Milliseconds:
        return v / 1e3;
      case Microseconds:
        return v / 1e6;
      case Nanoseconds:
        return v / 1e9;
      case Flicks:
        return v / 705'600'000.0;
    }
  }

  double from_seconds(double v) const noexcept
  {
    switch(inputs.outputFormat)
    {
      default:
      case Seconds:
        return v;
      case Milliseconds:
        return v * 1e3;
      case Microseconds:
        return v * 1e6;
      case Nanoseconds:
        return v * 1e9;
      case Flicks:
        return v * 705'600'000.0;
    }
  }

  ossia::sync::timecode_synchronizer m_sync;
};

}
