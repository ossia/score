#pragma once
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <ossia/sync/midi_clock.hpp>
#include <ossia/sync/mtc.hpp>
#include <ossia/sync/smpte.hpp>

#include <Advanced/MidiScaler/MidiCommon/EventQueue.hpp>
#include <halp/audio.hpp>
#include <halp/clock.hpp>
#include <halp/follow.hpp>
#include <halp/controls.hpp>
#include <halp/layout.hpp>
#include <halp/meta.hpp>
#include <halp/midi.hpp>
#include <libremidi/message.hpp>

#include <algorithm>
#include <atomic>
#include <span>

namespace mo
{

/**
 * Reads MTC and MIDI clock with the decoders of the MIDI sync endpoints, and
 * passes the clock on, divided, shifted and delayed.
 */
struct MIDISyncIn
{
  halp_meta(name, "MIDI Sync In")
  halp_meta(c_name, "midi_sync_input")
  halp_meta(category, "Timing/Midi")
  halp_meta(author, "ossia team")
  halp_meta(description, "Extract timecode from MIDI Time Code messages")
  halp_meta(manual_url, "https://ossia.io/score-docs/processes/midi-timecode-input.html")
  halp_meta(uuid, "f8c7e2a3-9b4d-4e5f-a1c2-3d4e5f6a7b8c")
  halp_flag(process_exec);

  enum class FrameRate
  {
    FPS_24 = 0,
    FPS_25 = 1,
    FPS_2997 = 2,
    FPS_30 = 3,
    Auto = 4
  };

  enum class OutputFormat
  {
    Seconds,
    Milliseconds,
    Microseconds,
    Nanoseconds,
    Flicks
  };

  enum class SyncMode
  {
    MTC_Only,
    Clock_Only,
    MTC_With_Clock_Interpolation
  };

  struct ins
  {
    halp::midi_bus<"MIDI in", libremidi::message> midi_in;

    struct : halp::combobox_t<"Sync Mode", SyncMode>
    {
      struct range
      {
        std::string_view values[3]{"MTC only", "Clock only", "MTC and clock"};
        SyncMode init{SyncMode::MTC_With_Clock_Interpolation};
      };
    } sync_mode{{{SyncMode::MTC_With_Clock_Interpolation}}};

    halp::spinbox_i32<"Offset (seconds)", halp::irange{-128000, 128000, 0}> offset{0};
    halp::combobox_t<"Output Format", OutputFormat> format{OutputFormat::Seconds};
    struct : halp::combobox_t<"Framerate", FrameRate>
    {
      struct range
      {
        std::string_view values[5]{"24", "25", "29.97", "30", "Auto"};
        FrameRate init{FrameRate::Auto};
      };
    } framerate{{{FrameRate::Auto}}};

    halp::spinbox_f32<"Base Tempo", halp::range{20.0, 300.0, 120.0}> base_tempo{120.0};
    halp::knob_f32<"Clock filter", halp::range{0., 1., 0.8}> clock_filter{0.8};
    halp::spinbox_i32<"Song Position", halp::irange{0, 16383, 0}> initial_song_position{
        0};

    struct : halp::spinbox_i32<"Clock divide", halp::irange{1, 48, 1}>
    {
      halp_meta(
          description,
          "Clock out passes 1 of every N clocks, counted from each Start or from "
          "the position a Song Position Pointer gives")
    } clock_divide;

    struct : halp::spinbox_i32<"Start shift", halp::irange{-48, 48, 0}>
    {
      halp_meta(
          description,
          "At each Start, Clock out drops this many clocks (positive, later) or "
          "inserts them right after the Start (negative, earlier)")
    } start_shift;

    struct : halp::spinbox_f32<"Clock delay (ms)", halp::range{0., 1000., 0.}>
    {
      halp_meta(description, "Delays everything Clock out sends")
    } clock_delay;

    struct : halp::toggle<"Pass SPP", halp::default_on_toggle>
    {
      halp_meta(
          description,
          "Clock out passes Song Position Pointer messages, counted in the "
          "divided and shifted clock")
    } pass_spp;

    halp::follow_controls interval_drive;
  } inputs;

  struct
  {
    halp::val_port<"Timecode", double> timecode{0.0};
    halp::val_port<"Tempo", double> estimated_tempo{120.0};
    halp::val_port<"Song Position", int> song_position{0};
    halp::val_port<"Valid", bool> valid{false};
    halp::val_port<"Frame Rate", double> frame_rate{30.0};

    halp::val_port<"MTC Active", bool> mtc_active{false};
    halp::val_port<"Clock Active", bool> clock_active{false};

    struct : halp::midi_bus<"Clock out", libremidi::message>
    {
      halp_meta(
          description,
          "The incoming clock, Start, Stop, Continue and Song Position, divided, "
          "shifted and delayed")
    } midi_clock_out;
  } outputs;

  //! The MTC, or the clock in Clock only, for the interval this process is in
  halp::clock_sample clock_out;

  struct ui
  {
    halp_meta(name, "MIDI Sync In")
    halp_meta(layout, halp::layouts::hbox)
    halp_meta(background, halp::colors::background_dark)

    struct
    {
      halp_meta(name, "Decode")
      halp_meta(layout, halp::layouts::section)
      halp_meta(background, halp::colors::background_mid)
      halp::item<&ins::sync_mode> sync_mode;
      struct
      {
        halp_meta(layout, halp::layouts::hbox)
        struct
        {
          halp_meta(layout, halp::layouts::vbox)
          halp::item<&ins::offset> offset;
          halp::item<&ins::format> format;
          halp::item<&ins::framerate> framerate;
        } timecode;
        struct
        {
          halp_meta(layout, halp::layouts::vbox)
          struct
          {
            halp_meta(layout, halp::layouts::vbox)
            static constexpr auto condition()
            {
              return halp::enabled_when<
                  &ins::sync_mode, SyncMode::Clock_Only,
                  SyncMode::MTC_With_Clock_Interpolation>{};
            }
            halp::item<&ins::base_tempo> base_tempo;
            halp::item<&ins::clock_filter> clock_filter;
          } tempo;
          struct
          {
            halp_meta(layout, halp::layouts::vbox)
            static constexpr auto condition()
            {
              return halp::enabled_when<&ins::sync_mode, SyncMode::Clock_Only>{};
            }
            halp::item<&ins::initial_song_position> initial_song_position;
          } song_position;
        } clock;
      } columns;
    } decode;

    struct
    {
      halp_meta(name, "Clock out")
      halp_meta(layout, halp::layouts::section)
      halp_meta(background, halp::colors::background_mid)
      halp::item<&ins::clock_divide> clock_divide;
      halp::item<&ins::start_shift> start_shift;
      halp::item<&ins::clock_delay> clock_delay;
      halp::item<&ins::pass_spp> pass_spp;
    } clock_out;
  };

  void prepare(halp::setup s) noexcept
  {
    if(s.rate > 0.)
      sample_rate = s.rate;
  }

  void stop() noexcept { stop_requested.store(true, std::memory_order_release); }

  using tick = halp::tick_flicks;
  void operator()(halp::tick_flicks tk)
  {
    const int frames = tk.frames;
    const int64_t last = frames > 0 ? frames - 1 : 0;
    m_clock.smoothing = 1. - double(inputs.clock_filter.value);
    m_clock.window = ossia::sync::midi_clock_decoder::max_window;
    m_clock.snap_first = false;

    for(const auto& msg : inputs.midi_in)
    {
      const int64_t at = clock_now + std::clamp<int64_t>(msg.timestamp, 0, last);
      const int64_t host_ns
          = tk.host_time_ns + to_ns(std::clamp<int64_t>(msg.timestamp, 0, last));
      m_last_message = at;
      decode(msg, at, host_ns);
    }

    if(m_has_mtc && sample_rate > 0.
       && double(clock_now + frames - m_last_message) / sample_rate > 0.5)
    {
      outputs.mtc_active = false;
      outputs.valid = false;
    }

    publish_clock(tk);
    run_clock_out(frames);
  }

private:
  using mode = SyncMode;

  int64_t to_ns(int64_t frames) const noexcept
  {
    return sample_rate > 0. ? int64_t(double(frames) / sample_rate * 1e9) : 0;
  }

  ossia::sync::frame_rate forced_rate(ossia::sync::frame_rate decoded) const noexcept
  {
    switch(inputs.framerate.value)
    {
      case FrameRate::FPS_24:
        return ossia::sync::frame_rate::fps_24;
      case FrameRate::FPS_25:
        return ossia::sync::frame_rate::fps_25;
      case FrameRate::FPS_2997:
        return ossia::sync::frame_rate::fps_29_97df;
      case FrameRate::FPS_30:
        return ossia::sync::frame_rate::fps_30;
      default:
        return decoded;
    }
  }

  double convert_output(double seconds) const noexcept
  {
    switch(inputs.format.value)
    {
      case OutputFormat::Milliseconds:
        return seconds * 1000.0;
      case OutputFormat::Microseconds:
        return seconds * 1e6;
      case OutputFormat::Nanoseconds:
        return seconds * 1e9;
      case OutputFormat::Flicks:
        return seconds * 705'600'000.0;
      default:
        return seconds;
    }
  }

  //! The decoded MTC position, in seconds, offset included
  void take_mtc(int64_t host_ns)
  {
    auto t = m_mtc.position();
    t.rate = forced_rate(t.rate);
    m_mtc_seconds = ossia::sync::to_seconds(t) + inputs.offset.value;
    m_mtc_fps = ossia::sync::exact_fps(t.rate);
    m_mtc_host_ns = host_ns;
    m_has_mtc = true;
    m_ticks_since_mtc = 0;
  }

  void decode(const libremidi::message& msg, int64_t at, int64_t host_ns)
  {
    if(msg.size() < 1)
      return;
    const double seconds = sample_rate > 0. ? double(at) / sample_rate : 0.;
    const auto status = msg.bytes[0];
    if(status == 0xF1 && msg.size() >= 2)
    {
      if(m_mtc.quarter_frame(msg.bytes[1]))
      {
        take_mtc(host_ns);
        m_mtc_running = true;
        update_outputs();
      }
      return;
    }
    if(status == 0xF0)
    {
      if(m_mtc.full_frame(std::span<const uint8_t>{msg.bytes.data(), msg.bytes.size()}))
      {
        take_mtc(host_ns);
        m_mtc_running = false;
        update_outputs();
      }
      return;
    }

    switch(status)
    {
      case ossia::sync::midi_start:
        if(!m_clock_started)
          m_clock.set_tempo(inputs.base_tempo.value);
        m_clock_started = true;
        m_clock.start();
        if(inputs.sync_mode.value == mode::Clock_Only)
        {
          m_song_position = inputs.initial_song_position.value;
          m_clock.song_position(m_song_position / 4.);
        }
        else if(inputs.sync_mode.value == mode::MTC_Only)
        {
          m_mtc_seconds = inputs.offset.value;
          m_has_mtc = true;
        }
        m_ticks_since_mtc = 0;
        update_outputs();
        break;
      case ossia::sync::midi_stop:
        m_clock.stop();
        update_outputs();
        break;
      case ossia::sync::midi_continue:
        m_clock.resume();
        update_outputs();
        break;
      case ossia::sync::midi_clock_tick:
        if(inputs.sync_mode.value == mode::MTC_Only)
          break;
        if(!m_clock_started)
        {
          m_clock.set_tempo(inputs.base_tempo.value);
          m_clock_started = true;
        }
        m_clock.tick(seconds);
        m_clock_active = true;
        m_clock_host_ns = host_ns;
        if(inputs.sync_mode.value == mode::Clock_Only)
          update_outputs();
        else if(m_has_mtc)
        {
          m_ticks_since_mtc++;
          update_outputs();
        }
        break;
      case ossia::sync::midi_song_position:
        if(msg.size() >= 3 && inputs.sync_mode.value != mode::MTC_Only)
        {
          m_song_position = (msg.bytes[2] << 7) | msg.bytes[1];
          m_clock.song_position(m_song_position / 4.);
          update_outputs();
        }
        break;
      default:
        break;
    }
  }

  void update_outputs()
  {
    outputs.song_position = m_song_position;
    const bool forced = inputs.framerate.value != FrameRate::Auto;
    switch(inputs.sync_mode.value)
    {
      case mode::MTC_Only:
        if(m_has_mtc)
        {
          outputs.frame_rate = m_mtc_fps;
          outputs.timecode = convert_output(m_mtc_seconds);
          outputs.valid = true;
          outputs.mtc_active = true;
          outputs.clock_active = false;
        }
        break;

      case mode::Clock_Only:
        if(m_clock_active)
        {
          outputs.frame_rate
              = forced ? ossia::sync::exact_fps(forced_rate({})) : 30.0;
          outputs.timecode = convert_output(
              m_clock.quarters() * 60. / m_clock.tempo() + inputs.offset.value);
          outputs.valid = m_clock.playing();
          outputs.mtc_active = false;
          outputs.clock_active = true;
          outputs.estimated_tempo = m_clock.tempo();
        }
        break;

      case mode::MTC_With_Clock_Interpolation:
        if(m_has_mtc)
        {
          outputs.frame_rate = m_mtc_fps;
          outputs.timecode = convert_output(
              m_mtc_seconds + m_ticks_since_mtc / double(ossia::sync::midi_clock_ppq) * 60.
                                  / m_clock.tempo());
          outputs.clock_active = m_clock_active;
          outputs.estimated_tempo = m_clock.tempo();
          outputs.valid = true;
          outputs.mtc_active = true;
        }
        break;
    }
  }

  void publish_clock(const halp::tick_flicks& tk)
  {
    if(inputs.sync_mode.value == mode::Clock_Only)
    {
      clock_out.musical = true;
      clock_out.valid = m_clock_active;
      clock_out.running = m_clock.playing();
      clock_out.position = m_clock.quarters();
      clock_out.tempo = m_clock.tempo();
      clock_out.speed = 1.;
      clock_out.wrap = 0.;
      clock_out.host_ns = m_clock_host_ns ? m_clock_host_ns : tk.host_time_ns;
      return;
    }
    clock_out.musical = false;
    clock_out.valid = bool(outputs.valid.value) && m_has_mtc;
    clock_out.running = clock_out.valid && m_mtc_running;
    clock_out.position = m_mtc_seconds;
    clock_out.speed = m_mtc.forward() ? 1. : -1.;
    clock_out.wrap = 0.;
    clock_out.host_ns = m_mtc_host_ns ? m_mtc_host_ns : tk.host_time_ns;
  }

  static constexpr int max_delayed = 512;
  mtk::event_queue<max_delayed> clock_queue;
  int64_t clock_now = 0;
  double sample_rate = 0.;
  int clock_counter = 0;
  int clocks_to_drop = 0;
  std::atomic_bool stop_requested{false};

  ossia::sync::mtc_decoder m_mtc;
  ossia::sync::midi_clock_decoder m_clock;
  double m_mtc_seconds{};
  double m_mtc_fps{30.};
  int64_t m_mtc_host_ns{};
  int64_t m_clock_host_ns{};
  int64_t m_last_message{};
  uint32_t m_ticks_since_mtc{};
  int m_song_position{};
  bool m_has_mtc{};
  bool m_mtc_running{};
  bool m_clock_active{};
  bool m_clock_started{};

  void schedule_clock_out(int64_t at, const libremidi::message& msg) noexcept
  {
    clock_queue.schedule(at, msg);
  }

  /**
   * Song Position: the divider and the shift take the phase they have at that
   * position, as if the clock had run from Start, and the position goes out
   * in sixteenths of the clock out, rounded down when it falls between two.
   */
  void song_position_out(int64_t at, const libremidi::message& msg) noexcept
  {
    if(msg.size() < 3)
      return;
    const int n = std::max(1, inputs.clock_divide.value);
    const int64_t spp = int64_t(msg.bytes[1] & 0x7F) | (int64_t(msg.bytes[2] & 0x7F) << 7);
    const int64_t c = spp * 6 - inputs.start_shift.value;
    clock_counter = c > 0 ? int(c % n) : 0;
    clocks_to_drop = c < 0 ? int(-c) : 0;

    if(!inputs.pass_spp.value)
      return;
    const int64_t out_clocks = c > 0 ? (c + n - 1) / n : 0;
    const int64_t out_spp = std::min<int64_t>(out_clocks / 6, 16383);
    libremidi::message m;
    m.bytes = {0xF2, uint8_t(out_spp & 0x7F), uint8_t((out_spp >> 7) & 0x7F)};
    schedule_clock_out(at, m);
  }

  void divide_clock(int64_t at, const libremidi::message& msg) noexcept
  {
    const int n = std::max(1, inputs.clock_divide.value);
    if(clock_counter % n == 0)
      schedule_clock_out(at, msg);
    clock_counter = (clock_counter + 1) % n;
  }

  void process_clock_out(const libremidi::message& msg, int64_t at) noexcept
  {
    if(msg.size() < 1)
      return;

    switch(msg.bytes[0])
    {
      case 0xFA: {
        clock_counter = 0;
        clocks_to_drop = std::max(0, inputs.start_shift.value);
        schedule_clock_out(at, msg);

        libremidi::message clk;
        clk.bytes = {0xF8};
        for(int i = 0; i < -inputs.start_shift.value; i++)
          divide_clock(at, clk);
        break;
      }
      case 0xFB:
      case 0xFC:
        schedule_clock_out(at, msg);
        break;
      case 0xF2:
        song_position_out(at, msg);
        break;
      case 0xF8:
        if(clocks_to_drop > 0)
          clocks_to_drop--;
        else
          divide_clock(at, msg);
        break;
      default:
        break;
    }
  }

  //! On stop the delayed transport messages go out at once and the delayed
  //! clocks are dropped, so that a delayed Stop is not lost.
  void flush_clock_out() noexcept
  {
    clock_queue.remove_if([this](const auto& ev) {
      if(ev.msg.size() > 0 && ev.msg.bytes[0] != 0xF8)
      {
        auto m = ev.msg;
        m.timestamp = 0;
        outputs.midi_clock_out.push_back(std::move(m));
      }
      return true;
    });
    clock_counter = 0;
    clocks_to_drop = 0;
  }

  void run_clock_out(int frames) noexcept
  {
    if(stop_requested.exchange(false, std::memory_order_acq_rel))
      flush_clock_out();

    const int64_t delay
        = sample_rate > 0. ? mtk::seconds_to_frames(
                                 double(inputs.clock_delay.value) / 1000., sample_rate)
                           : 0;
    const int64_t last = frames > 0 ? frames - 1 : 0;
    for(const auto& msg : inputs.midi_in)
      process_clock_out(
          msg, clock_now + std::clamp<int64_t>(msg.timestamp, 0, last) + delay);

    clock_queue.release(clock_now, frames, [this](libremidi::message&& m) {
      outputs.midi_clock_out.push_back(std::move(m));
    });
    if(frames > 0)
      clock_now += frames;
  }
};

}
