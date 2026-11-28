// examples.cpp — Show control API usage (v3)
// Demonstrates polymorphic time positions across protocols, plus the v3
// additions (loop, punch, markers, cue paths, MSC SET) in v3_examples().

#include "show_control.hpp"
using namespace sc;

void examples(controller& ctl) {

  // ── SMPTE-based transport (MMC / MTC / media servers) ──

  // "Locate the media server to 01:23:45:12 at 25 fps"
  ctl.send_to("media", transport::locate{
    smpte_time{.hours = 1, .minutes = 23, .seconds = 45, .frames = 12, .fps = frame_rate::fps_25}
  });

  // "Jog forward 5 frames"
  ctl.send_to("media", transport::jog{5});


  // ── Musical-time transport (Ableton Link / DAW) ────────

  // "Go to beat 64 in the session, current tempo 128 BPM"
  ctl.send_to("ableton", transport::locate{
    musical_time{.beats = 64.0, .quantum = 4.0, .bpm = 128.0}
  });

  // "Start playing — quantized to next bar"
  ctl.send_to("ableton", transport::quantized_start{});

  // "Start playing on the next downbeat of an 8-beat quantum"
  ctl.send_to("ableton", transport::quantized_start{.quantum = 8.0});

  // "Jog forward 1 beat"  (device interprets `steps` per its primary domain)
  ctl.send_to("ableton", transport::jog{1});

  // "Set the shared tempo to 140"
  ctl.broadcast(tempo::set_bpm{140.0});


  // ── Seconds-based transport (generic) ──────────────────

  // "Locate to 45.3 seconds in"
  ctl.send_to("dawn-server", transport::locate{
    seconds_time{45.3}
  });


  // ── Chasing external sources ───────────────────────────

  // "Slave to LTC"
  ctl.send_to("media", transport::chase{
    .enable = true,
    .source = "ltc-1",
  });

  // "Slave the lighting console to Ableton Link"
  ctl.send_to("lighting", transport::chase{
    .enable = true,
    .source = "link",
  });

  // "Slave to MTC over RTP-MIDI"
  ctl.send_to("media", transport::chase{
    .enable = true,
    .source = "mtc",
  });


  // ── Subscribing to feedback ────────────────────────────

  ctl.on_device_state([](const state::snapshot& s) {
    // Different devices report position in different domains
    std::visit([&](const auto& pos) {
      using T = std::decay_t<decltype(pos)>;
      if constexpr (std::is_same_v<T, smpte_time>) {
        // Display as hh:mm:ss:ff
      } else if constexpr (std::is_same_v<T, musical_time>) {
        // Display as "Bar X, Beat Y" at Z BPM
      } else if constexpr (std::is_same_v<T, seconds_time>) {
        // Display as decimal seconds
      }
    }, s.transport_state.position);
  });


  // ── Cross-domain conversion when needed ────────────────

  // Suppose a Link device reports its position, but our lighting console
  // wants to know "what SMPTE time should the lighting cue fire at?"
  state::snapshot link_state = /* ... */;

  if (auto smpte = to_smpte(link_state.transport_state.position,
                            frame_rate::fps_30); smpte) {
    // Now we have an SMPTE address suitable for an MTC-slaved device
    ctl.send_to("lighting", transport::locate{*smpte});
  }
}


// ── Implementing a device that supports multiple domains ─

class my_media_server : public device {
public:
  state::device info() const override {
    return {
      .id    = "media-1",
      .name  = "Stage Media Server",
      .type  = "video",
      .primary_domain = time_domain::smpte,
      .supported_domains = {
        time_domain::smpte,
        time_domain::seconds,
      },
      .online = true,
    };
  }

  void receive(const message& msg) override {
    std::visit([this](const auto& m) {
      using T = std::decay_t<decltype(m)>;

      if constexpr (std::is_same_v<T, transport::locate>) {
        // Convert whatever domain the controller used into our native one
        if (auto s = to_seconds(m.position); s) {
          seek_to(*s);
        }
      } else if constexpr (std::is_same_v<T, transport::command>) {
        handle_transport(m);
      }
      // ... etc
    }, msg);
  }

  state::snapshot snapshot() const override {
    return {
      .info = info(),
      .transport_state = {
        .mode     = playing_ ? state::transport_mode::playing
                             : state::transport_mode::stopped,
        .position = smpte_time::from_seconds(position_seconds_, frame_rate::fps_25),
        .speed    = speed_,
      },
    };
  }

private:
  void seek_to(double seconds) { position_seconds_ = seconds; }
  void handle_transport(const transport::command&) { /* ... */ }

  double position_seconds_ = 0.0;
  double speed_ = 1.0;
  bool   playing_ = false;
};


// ── Implementing a Link-aware device ───────────────────────

class my_drum_machine : public device {
public:
  state::device info() const override {
    return {
      .id   = "drums-1",
      .name = "Drum Machine",
      .type = "sound",
      .primary_domain = time_domain::musical,
      .supported_domains = { time_domain::musical },
      .online = true,
    };
  }

  void receive(const message& msg) override {
    std::visit([this](const auto& m) {
      using T = std::decay_t<decltype(m)>;

      if constexpr (std::is_same_v<T, tempo::set_bpm>) {
        bpm_ = m.bpm;
      } else if constexpr (std::is_same_v<T, tempo::start>) {
        play_quantized();
      } else if constexpr (std::is_same_v<T, transport::quantized_start>) {
        play_quantized(m.quantum.value_or(4.0));
      } else if constexpr (std::is_same_v<T, transport::locate>) {
        // Only musical positions make sense for us
        if (auto* mt = std::get_if<musical_time>(&m.position)) {
          jump_to_beat(mt->beats);
        }
        // Other domains: we could convert via to_musical(), or ignore
      }
    }, msg);
  }

  state::snapshot snapshot() const override {
    return {
      .info = info(),
      .transport_state = {
        .mode     = playing_ ? state::transport_mode::playing
                             : state::transport_mode::stopped,
        .position = musical_time{
          .beats   = beats_,
          .quantum = 4.0,
          .bpm     = bpm_,
        },
      },
      .tempo_state = {
        .bpm     = bpm_,
        .beats   = beats_,
        .playing = playing_,
      },
    };
  }

private:
  void play_quantized(double quantum = 4.0) { /* wait for downbeat */ }
  void jump_to_beat(double beat) { beats_ = beat; }

  double bpm_   = 120.0;
  double beats_ = 0.0;
  bool   playing_ = false;
};


// ── v3 additions ──────────────────────────────────────────

void v3_examples(controller& ctl) {

  // Cycle bars 9–17 (beats 32–64 in 4/4) on a Link-slaved DAW, and turn it on
  ctl.send_to("daw", transport::loop{
    .range = time_range{
      .start = musical_time{.beats = 32.0},
      .end   = musical_time{.beats = 64.0},
    },
    .enabled = true,
  });

  // Auto-punch between two SMPTE points on a recorder
  ctl.send_to("recorder", transport::punch{
    .range = time_range{
      .start = smpte_time{.minutes = 2, .seconds = 10, .fps = frame_rate::fps_25},
      .end   = smpte_time{.minutes = 2, .seconds = 24, .fps = frame_rate::fps_25},
    },
    .enabled = true,
  });

  // Jump to the marker named "Chorus 2", then to the next marker
  ctl.send_to("daw", transport::marker{.action = transport::marker::what::go_to, .id = ref_id{"Chorus 2"}});
  ctl.send_to("daw", transport::marker{.action = transport::marker::what::next});

  // Cue-up with 5 s pre-roll, then roll (Sony Cue up + Preroll, MMC Locate + Deferred Play)
  ctl.send_to("media", transport::locate{
    .position        = smpte_time{.hours = 1, .fps = frame_rate::fps_29_97df},
    .preroll_seconds = 5.0,
    .play_after      = true,
  });

  // Varispeed at 0.98× (MMC Variable Play, Sony Var)
  ctl.send_to("media", transport::command{.what = transport::action::play, .speed = 0.98});

  // MSC GO with a cue path: cue 12 in list 3, path "stage-left"
  ctl.send_to("lighting", cue::command{
    .what = cue::action::go, .cue = "12", .list = "3", .path = "stage-left",
  });

  // MSC SET: control 129 to 50 % over 2 s
  ctl.send_to("lighting", param::set{.control = 129, .value = 0.5, .fade_time = 2.0});

  // MSC STANDBY_+ and OPEN_CUE_LIST
  ctl.send_to("lighting", cue::global_action::standby_next);
  ctl.send_to("lighting", cue::list_action{.action = cue::list_action::what::open, .list = "2"});
}
