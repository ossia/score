#pragma once

// show_control.hpp — Unified Show Control API (v3)
//
// One message type that MSC, MMC, Art-Net ArtTrigger / ArtTimeCode,
// Ableton Link, MIDI Clock, MTC / LTC, Sony 9-pin and the MIDI 2.0
// Transport Control and Location Profile can all be translated into.
//
// v3 changes:
//   • transport::loop, transport::punch, transport::marker
//     (MIDI 2.0 Transport profile: cycle markers, punch points, markers)
//   • transport::locate gains pre-roll and play-after (cue-up)
//   • cue::command gains `path`; cue::global_action gains restore and
//     standby/sequence navigation; cue::list_action, cue::path_action
//   • param::set (MSC SET)
//   • safety::two_phase (MSC 1.1)
//   • smpte_time gains subframes; frame_rate covers 23.976 … 60
//   • time_range; state reports loop and punch

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace sc {

// ─── Time domains ───────────────────────────────────────────────────
//
//   • SMPTE   — MMC, MTC, LTC, Art-Net TimeCode, Sony 9-pin
//   • Musical — Ableton Link, MIDI Clock + Song Position Pointer
//   • Seconds — generic players, DAWs, media servers
//
// A position is any one of the three. Devices declare which they accept.

enum class frame_rate : uint8_t {
  fps_23_976,    // 24 × 1000/1001 (not representable in MTC)
  fps_24,
  fps_25,
  fps_29_97,     // non-drop (not representable in MTC)
  fps_29_97df,   // drop-frame
  fps_30,
  fps_48,
  fps_50,
  fps_59_94,
  fps_59_94df,
  fps_60,
};

[[nodiscard]] constexpr int  nominal_fps(frame_rate) noexcept;   // 24, 25, 30, 48, 50, 60
[[nodiscard]] constexpr bool is_drop_frame(frame_rate) noexcept;
[[nodiscard]] constexpr double exact_fps(frame_rate) noexcept;   // e.g. 30000.0 / 1001.0

struct smpte_time {
  uint8_t    hours     = 0;   // 0–23
  uint8_t    minutes   = 0;   // 0–59
  uint8_t    seconds   = 0;   // 0–59
  uint8_t    frames    = 0;   // 0 … nominal_fps − 1
  uint8_t    subframes = 0;   // 0–99 (1/100 frame; MMC Locate carries these)
  frame_rate fps       = frame_rate::fps_30;

  auto operator<=>(const smpte_time&) const = default;

  [[nodiscard]] double to_seconds() const noexcept;
  [[nodiscard]] static smpte_time from_seconds(double s, frame_rate fps) noexcept;
};

// Beats since an agreed origin (the Link session timeline, or MIDI Start).
// Conversion to seconds assumes a constant `bpm` since beat 0; tempo maps
// are out of scope for v3 (see the spec's open questions).
struct musical_time {
  double beats   = 0.0;     // fractional, unbounded
  double quantum = 4.0;     // beats per quantum (4 = one 4/4 bar)
  double bpm     = 120.0;

  auto operator<=>(const musical_time&) const = default;

  [[nodiscard]] double phase() const noexcept;        // beats mod quantum
  [[nodiscard]] double to_seconds() const noexcept;   // beats * 60 / bpm
  [[nodiscard]] static musical_time from_seconds(double s, double bpm, double quantum) noexcept;
};

struct seconds_time {
  double seconds = 0.0;
  auto operator<=>(const seconds_time&) const = default;
};

using time_position = std::variant<smpte_time, musical_time, seconds_time>;

// A region on a timeline: loop / cycle, punch, selection.
struct time_range {
  time_position start{};
  time_position end{};
};

enum class time_domain : uint8_t { smpte, musical, seconds };


// ─── Identifiers ────────────────────────────────────────────────────

// Strings, because real systems use "1", "17.5", "A3".
using cue_id      = std::string;
using cue_list_id = std::string;
using cue_path_id = std::string;

// Either a number (MSC macro, ArtTrigger SubKey, MMC locate point)
// or a name (QLab, Eos labels, DAW markers).
using ref_id = std::variant<int, std::string>;

struct device_address {
  std::string id{};      // empty = not a single device
  std::string group{};   // empty = not a group; both empty = everyone

  [[nodiscard]] static device_address all()                    { return {}; }
  [[nodiscard]] static device_address named(std::string n)     { return {.id = std::move(n)}; }
  [[nodiscard]] static device_address in_group(std::string g)  { return {.group = std::move(g)}; }
};


// ─── Cues ───────────────────────────────────────────────────────────
// The theatrical model. MSC, ArtTrigger KeyMacro, vendor OSC namespaces.

namespace cue {

  enum class action : uint8_t {
    go,         // MSC GO
    stop,       // MSC STOP
    resume,     // MSC RESUME
    load,       // MSC LOAD (standby a cue)
    release,    // MSC GO_OFF
    timed_go,   // MSC TIMED_GO
    go_jam,     // MSC GO/JAM_CLOCK
  };

  struct command {
    action                     what;
    std::optional<cue_id>      cue{};         // nullopt = next / all
    std::optional<cue_list_id> list{};
    std::optional<cue_path_id> path{};
    std::optional<double>      fade_time{};   // seconds, for timed_go

    [[nodiscard]] static command go(cue_id c = {}, cue_list_id l = {});
    [[nodiscard]] static command stop(cue_id c = {});
    [[nodiscard]] static command resume(cue_id c = {});
    [[nodiscard]] static command load(cue_id c, cue_list_id l = {});
    [[nodiscard]] static command release(cue_id c = {});
    [[nodiscard]] static command timed_go(cue_id c, double fade, cue_list_id l = {});
  };

  enum class global_action : uint8_t {
    release_all,     // MSC ALL_OFF
    restore,         // MSC RESTORE
    reset,           // MSC RESET
    standby_next,    // MSC STANDBY_+
    standby_prev,    // MSC STANDBY_-
    sequence_next,   // MSC SEQUENCE_+
    sequence_prev,   // MSC SEQUENCE_-
  };

  struct list_action {
    enum class what : uint8_t { open, close };
    what        action;
    cue_list_id list{};
  };

  struct path_action {
    enum class what : uint8_t { open, close };
    what        action;
    cue_path_id path{};
  };

  struct macro { ref_id id; };   // MSC FIRE, ArtTrigger KeyMacro
}


// ─── Parameters ─────────────────────────────────────────────────────
// Direct control where a cue is the wrong model. MSC SET, faders.

namespace param {
  struct set {
    ref_id                control{};     // MSC control number, or a named parameter
    double                value;       // normalized 0.0–1.0
    std::optional<double> fade_time{};   // seconds
  };
}


// ─── Transport ──────────────────────────────────────────────────────
// The tape-machine model. MMC, Sony 9-pin, MIDI Clock, Link start/stop,
// MIDI 2.0 Transport Control and Location Profile.

namespace transport {

  enum class action : uint8_t { play, stop, pause, resume, eject };

  struct command {
    action                what;
    std::optional<double> speed{};   // play only: 1.0 = normal. ≠ 1 = varispeed
                                   // (MMC Variable Play, Sony Var)
  };

  // Go to a position. With pre-roll: land that many seconds early.
  // With play_after: cue-up and roll (MMC Locate + Deferred Play).
  //
  //   locate{smpte_time{1,23,45,12,0, fps_25}}        → MMC Locate, Sony Cue up
  //   locate{musical_time{.beats = 64, .bpm = 120}}   → SPP, DAW "go to beat 64"
  //   locate{seconds_time{45.3}}                      → generic seek
  struct locate {
    time_position         position{};
    std::optional<double> preroll_seconds{};
    bool                  play_after = false;
  };

  // Start on the next quantum boundary. On SMPTE / seconds devices: play.
  // Device-level; tempo::start is the session-level (Link) equivalent.
  struct quantized_start { std::optional<double> quantum; };

  // Sustained signed speed: −32 … +32, 0 = still. MMC Shuttle, Sony Shuttle.
  struct shuttle { double speed; };

  // Discrete steps in the device's primary domain: frames, beats or ms.
  // MMC Step, Sony Jog.
  struct jog { int steps; };

  // 1:1 position following with continuous output.
  struct scrub { time_position position; };

  // Slave to an external clock: "ltc-1", "mtc", "link", "artnet-tc", "midi-clock".
  struct chase {
    bool                       enable;
    std::optional<std::string> source{};
  };

  struct record {
    enum class what : uint8_t { start, stop, arm, disarm };
    what               action;
    std::optional<int> track{};          // arm / disarm only
  };

  // Cycle region (MIDI 2.0 profile "cycle markers"). Omitted fields stay.
  struct loop {
    std::optional<time_range> range{};
    std::optional<bool>       enabled{};
  };

  // Auto-punch region: record starts at range.start, stops at range.end.
  struct punch {
    std::optional<time_range> range{};
    std::optional<bool>       enabled{};
  };

  // Named or numbered locate targets (DAW markers, MMC locate points).
  struct marker {
    enum class what : uint8_t { go_to, next, prev, add, remove };
    what                         action;
    std::optional<ref_id>        id{};         // go_to / add / remove
    std::optional<time_position> position{};   // add; nullopt = playhead
  };
}


// ─── Tempo (session-level, peer-to-peer) ────────────────────────────
// Ableton Link, MIDI Clock. Any peer may write; all peers converge.

namespace tempo {
  struct state {
    double bpm     = 120.0;
    double phase   = 0.0;    // 0 … quantum
    double quantum = 4.0;
    double beats   = 0.0;    // since session start
    bool   playing = false;
    int    peers   = 0;
  };

  struct set_bpm     { double bpm; };
  struct set_quantum { double beats_per_quantum; };
  struct start       {};
  struct stop        {};
}


// ─── Show / scene ───────────────────────────────────────────────────
// ArtTrigger KeyShow, vendor scene recall.

namespace show {
  struct load { ref_id id; };
  struct save { std::optional<std::string> name; };
}

namespace scene {
  struct recall { ref_id id; };
  struct store  { ref_id id; };
}


// ─── Timecode distribution ──────────────────────────────────────────
// MTC, LTC, Art-Net TimeCode (SMPTE); MIDI Clock + SPP, Link (musical).

namespace tc {
  struct position { time_position time; };   // streamed by a master clock

  enum class clock_action : uint8_t { start, stop, zero, jam };

  struct clock_command {
    clock_action                 what;
    std::optional<time_position> jam_to{};      // jam only (MSC SET_CLOCK)
    std::optional<cue_list_id>   list{};        // MSC per-list clocks
  };
}


// ─── Safety (MSC 1.1 two-phase commit) ──────────────────────────────
// Controller: standby → device: standing_by → controller: go →
// device: complete | cancelled | abort. Field layout to be verified
// against the MSC 1.1 specification before a backend is written.

namespace safety {
  enum class phase : uint8_t {
    standby, standing_by, go, complete, cancel, cancelled, abort,
  };

  struct two_phase {
    phase                      what;
    uint16_t                   sequence = 0;   // pairs replies with requests
    std::optional<cue_id>      cue{};
    std::optional<cue_list_id> list{};
    std::optional<cue_path_id> path{};
    std::optional<uint16_t>    status{};         // device status on reply
  };
}


// ─── The unified message ────────────────────────────────────────────

using message = std::variant<
  cue::command, cue::global_action, cue::list_action, cue::path_action, cue::macro,
  param::set,
  transport::command, transport::locate, transport::quantized_start,
  transport::shuttle, transport::jog, transport::scrub, transport::chase,
  transport::record, transport::loop, transport::punch, transport::marker,
  tempo::set_bpm, tempo::set_quantum, tempo::start, tempo::stop,
  show::load, show::save, scene::recall, scene::store,
  tc::position, tc::clock_command,
  safety::two_phase
>;

struct addressed_message {
  device_address target;
  message        msg;
};


// ─── Device state (feedback) ────────────────────────────────────────

namespace state {

  enum class transport_mode : uint8_t {
    stopped, playing, paused, recording, shuttling, jogging, locating, chasing, error,
  };

  struct transport {
    transport_mode            mode = transport_mode::stopped;
    time_position             position{};          // device's native domain
    double                    speed = 0.0;
    bool                      chase_locked = false;
    std::optional<time_range> loop{};
    bool                      loop_enabled = false;
    std::optional<time_range> punch{};
    bool                      punch_enabled = false;
  };

  struct cue {
    std::optional<cue_id>      current{};
    std::optional<cue_id>      standby{};           // loaded / next
    std::optional<cue_list_id> current_list{};
    std::optional<double>      progress{};          // 0.0–1.0
  };

  struct device {
    std::string                id{};
    std::string                name{};
    std::string                type{};              // "lighting", "sound", "video", "machinery", …
    time_domain                primary_domain = time_domain::smpte;
    std::vector<time_domain>   supported_domains{};
    bool                       online = false;
    std::optional<std::string> error{};
  };

  struct snapshot {
    device       info;
    transport    transport_state;
    cue          cue_state;
    tempo::state tempo_state;
  };
}


// ─── Time conversions ───────────────────────────────────────────────
// Fallible: musical ↔ SMPTE needs a tempo, SMPTE → MTC needs a rate MTC has.

[[nodiscard]] std::optional<double>       to_seconds(const time_position&) noexcept;
[[nodiscard]] std::optional<smpte_time>   to_smpte(const time_position&, frame_rate) noexcept;
[[nodiscard]] std::optional<musical_time> to_musical(const time_position&, double bpm, double quantum) noexcept;

[[nodiscard]] constexpr time_domain domain_of(const time_position& t) noexcept {
  if (std::holds_alternative<smpte_time>(t))   return time_domain::smpte;
  if (std::holds_alternative<musical_time>(t)) return time_domain::musical;
  return time_domain::seconds;
}


// ─── Callbacks ──────────────────────────────────────────────────────
// Called from backend I/O threads, never from an audio thread.
// std::string and std::function allocate: see the spec's real-time notes.

using on_message  = std::function<void(const addressed_message&)>;
using on_state    = std::function<void(const state::snapshot&)>;
using on_timecode = std::function<void(const tc::position&)>;
using on_tempo    = std::function<void(const tempo::state&)>;


// ─── Controller / device ────────────────────────────────────────────

class controller {
public:
  virtual ~controller() = default;

  virtual void send(const addressed_message& msg) = 0;

  void broadcast(message msg) {
    send({.target = device_address::all(), .msg = std::move(msg)});
  }
  void send_to(std::string_view dev, message msg) {
    send({.target = device_address::named(std::string(dev)), .msg = std::move(msg)});
  }

  virtual void on_receive(on_message) = 0;
  virtual void on_device_state(on_state) = 0;
  virtual void on_timecode_received(on_timecode) = 0;
  virtual void on_tempo_changed(on_tempo) = 0;
};

class device {
public:
  virtual ~device() = default;
  virtual state::device   info() const = 0;
  virtual void            receive(const message&) = 0;
  virtual state::snapshot snapshot() const = 0;
};


// ─── Backends ───────────────────────────────────────────────────────
// Pure translators between native bytes and sc::message. Sockets, MIDI
// ports and threads belong to a separate I/O layer.

namespace backends {

  struct capabilities {
    bool cue_commands    = false;
    bool transport       = false;
    bool loops_and_punch = false;
    bool markers         = false;
    bool timecode        = false;
    bool tempo_sync      = false;
    bool show_management = false;
    bool parameters      = false;
    bool two_phase       = false;
    bool state_feedback  = false;
    std::vector<time_domain> time_domains{};
  };

  class backend {
  public:
    virtual ~backend() = default;
    virtual std::string_view name() const = 0;
    virtual capabilities     caps() const = 0;

    // Native → unified. One native packet may yield several messages
    // (an MTC full frame and a locate), or none (an incomplete quarter-frame run).
    virtual std::vector<addressed_message> decode(std::span<const uint8_t>) = 0;

    // Unified → native. nullopt = not expressible in this protocol.
    virtual std::optional<std::vector<uint8_t>> encode(const addressed_message&) = 0;
  };
}

} // namespace sc
