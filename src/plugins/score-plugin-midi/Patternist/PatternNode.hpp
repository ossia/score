#pragma once
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/step_grid.hpp>
#include <ossia/dataflow/step_pattern_switch.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <Patternist/PatternModel.hpp>
#include <libremidi/ump_events.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <random>

namespace Patternist
{
// The model stores channels as 1-16, the wire format as 0-15
inline uint8_t to_midi_channel(int c) noexcept
{
  return std::clamp(c - 1, 0, 15);
}

//! What the step walker reads of a pattern.
struct pattern_grid
{
  const Pattern& pattern;

  int length() const noexcept { return pattern.length; }
  int division() const noexcept { return pattern.division; }
  int lane_count() const noexcept { return int(pattern.lanes.size()); }
  int lane_length(int i) const noexcept { return laneLength(pattern, pattern.lanes[i]); }
  int lane_division(int i) const noexcept
  {
    return laneDivision(pattern, pattern.lanes[i]);
  }
  //! The accent and slide lanes first, so that the notes they act on find them
  //! on their step.
  bool leads(int i) const noexcept { return isControlLane(pattern.lanes[i]); }
};

struct pattern_lane_state
    : ossia::step_lane_counter
    , ossia::step_timing
{
  //! Note the lane holds until its next step, or -1.
  int16_t held{-1};
  //! The one written in the step that struck it, before anything drawn.
  int16_t held_written{-1};
  //! Position of the note-on of `held`: its release goes after it, even when
  //! the next step lands before it - a late step followed by an early one.
  double held_on{-std::numeric_limits<double>::infinity()};
  //! The note held is slid into the next step: it strikes before the
  //! release, and the same note carries on.
  bool slid{};
  //! A control lane's last steps: whether each is on, and its value, drawn
  //! once so that its outlet and the notes it acts on agree.
  struct decided
  {
    int64_t n{-1};
    float value{};
  };
  std::array<decided, 2> decisions{};
};

class pattern_node
    : public ossia::nonowning_graph_node
    , public ossia::step_scene_switch
    , public ossia::step_walker<pattern_lane_state>
    , public ossia::step_controls
{
public:
  ossia::value_inlet pattern_select;
  ossia::value_inlet switch_quantification;
  ossia::value_inlet fill_in;
  ossia::value_inlet density_in;
  ossia::value_inlet velocity_in;
  ossia::value_inlet swing_in;
  ossia::value_inlet ratchet_in;
  ossia::value_inlet pace_in;
  ossia::value_inlet repeat_time_in;
  ossia::midi_outlet out;
  ossia::value_outlet accent_out;
  ossia::value_outlet slide_out;

  // The whole list, so that switching pattern moves an index rather than
  // copying lanes - which would allocate, on the audio thread.
  std::vector<Pattern> patterns;
  //! For each note, how many of the lanes' notes are sounding on it: two
  //! lanes on one note share a single voice, released by the last of them.
  std::array<uint8_t, 128> in_flight{};

  static constexpr int max_ratchet = ossia::max_step_hits;

  uint8_t channel{1};
  // Channel the notes currently in flight were started on: a channel change
  // must not leave them stranded on the previous one.
  uint8_t in_flight_channel{1};
  bool release_pending{};
  bool mustStop{};
  //! The inlets are read by the first tick of a buffer.
  bool m_reads{true};

  static constexpr int max_lanes = Pattern::maxLanes;
  using lane_state = pattern_lane_state;

  //! At the same position, in this order: an accent is set before the notes
  //! it acts on, a slide changes once the note it glides into is struck.
  enum class event_kind : uint8_t
  {
    accent,
    note_off,
    note_on,
    slide
  };
  //! A message waiting for the tick its musical position falls in.
  struct event
  {
    double position{};
    //! Order it was pushed in: what goes out at the same position goes out in
    //! that order, which is the order the lanes meant.
    uint32_t order{};
    event_kind kind{};
    uint8_t note{};
    uint8_t velocity{};
    float value{};
  };
  //! Once half full, what is due goes out before the next grid point, so the
  //! queue holds at most the steps around the one playing: the one before
  //! (late offset and swing delay it by up to a step), this one and the next
  //! (scheduled early), with room to spare - each a note-on and a note-off per
  //! hit, and a release.
  static constexpr int max_events = 4 * max_lanes * (2 * max_ratchet + 1);
  std::array<event, max_events> queue{};
  int queue_size{};
  uint32_t next_order{};
  //! What a step without musical time sends, all at the same date.
  std::array<event, 2 * max_lanes> immediate{};
  int immediate_size{};

  std::minstd_rand rng{0x5eed};

  //! The accent and slide lanes of the pattern playing.
  std::array<int16_t, max_lanes> control_lanes{};
  int control_lane_count{};

  //! What the GUI draws, written at the end of every tick and read by its
  //! refresh timer: the only state both threads touch, so the GUI never reads
  //! `patterns` while a new list is swapped in.
  struct display_state
  {
    std::atomic<int> pattern{-1};
    std::atomic<int> pending{-1};
    std::atomic<int> lane_count{0};
    std::array<std::atomic<int64_t>, max_lanes> lanes;
  };
  display_state shown;

  pattern_node()
  {
    reserve_requests(split_requests);
    for(auto& l : shown.lanes)
      l.store(-1, std::memory_order_relaxed);
    m_inlets.push_back(&pattern_select);
    m_inlets.push_back(&switch_quantification);
    m_inlets.push_back(&fill_in);
    m_inlets.push_back(&density_in);
    m_inlets.push_back(&velocity_in);
    m_inlets.push_back(&swing_in);
    m_inlets.push_back(&ratchet_in);
    m_inlets.push_back(&pace_in);
    m_inlets.push_back(&repeat_time_in);
    m_outlets.push_back(&out);
    m_outlets.push_back(&accent_out);
    m_outlets.push_back(&slide_out);
  }

  std::string label() const noexcept override { return "pattern_node"; }

  const Pattern& pattern() const noexcept { return patterns[current_pattern]; }

  //! Ask for a pattern: it takes effect at the next quantification point.
  void request_pattern(int idx) noexcept
  {
    ossia::step_pattern_switch::request_pattern(idx, int(patterns.size()));
  }

  void release_all(int64_t timestamp) noexcept
  {
    auto& mess = out.target<ossia::midi_port>()->messages;
    for(int note = 0; note < 128; note++)
    {
      if(in_flight[note] == 0)
        continue;
      mess.push_back(libremidi::from_midi1::note_off(in_flight_channel, note, 0));
      mess.back().timestamp = timestamp;
      in_flight[note] = 0;
    }

    // What was scheduled belongs to what is being released.
    queue_size = 0;
    for(auto& l : lanes)
    {
      l.held = -1;
      l.held_on = -std::numeric_limits<double>::infinity();
      l.early = -1;
      l.slid = false;
    }
  }

  //! Takes a new list, swapped in so that the old one is freed elsewhere.
  void replace_patterns(std::vector<Pattern>& list) noexcept
  {
    if(ossia::valid_index(current_pattern, patterns)
       && ossia::valid_index(current_pattern, list))
    {
      // Lanes are told apart by their note: a tie carries on with its own, and
      // a step already scheduled is not played again. What a lane that is gone
      // holds is left past the last one, where release_removed_lanes ends it.
      follow(
          pattern_grid{patterns[current_pattern]}, pattern_grid{list[current_pattern]},
          [](const pattern_grid& g, int i) { return g.pattern.lanes[i].note; });
    }
    std::swap(patterns, list);
  }

  void set_channel(uint8_t c) noexcept
  {
    if(c == channel)
      return;
    channel = c;
    // Released from run(), where a timestamp inside the tick is available
    release_pending = true;
  }

  //! The controls, from the inlets or from the GUI: each one keeps its value
  //! when given something that is not a finite number, and is held to its
  //! range otherwise.
  static bool finite(float v) noexcept { return ossia::safe_isfinite(v); }
  void set_switch_rate(float v) noexcept
  {
    if(finite(v))
      switch_rate = std::clamp(v, 0.f, 64.f);
  }

  void read_controls() noexcept
  {
    read_patterns(*pattern_select, int(patterns.size()));
    if(auto& d = switch_quantification->get_data(); !d.empty())
      set_switch_rate(ossia::convert<float>(d.back().value));
    if(auto& d = fill_in->get_data(); !d.empty())
      fill = ossia::convert<bool>(d.back().value);
    if(auto& d = density_in->get_data(); !d.empty())
      set_density(ossia::convert<float>(d.back().value));
    if(auto& d = velocity_in->get_data(); !d.empty())
      set_velocity_scale(ossia::convert<float>(d.back().value));
    if(auto& d = swing_in->get_data(); !d.empty())
      set_swing(ossia::convert<float>(d.back().value));
    if(auto& d = ratchet_in->get_data(); !d.empty())
      set_ratchet_scale(ossia::convert<float>(d.back().value));
    if(auto& d = pace_in->get_data(); !d.empty())
      set_pace_offset(ossia::convert<float>(d.back().value));
    if(auto& d = repeat_time_in->get_data(); !d.empty())
      set_repeat_time(ossia::convert<ossia::vec2f>(d.back().value));
  }

  //! The playhead moved somewhere else: the next tick follows it.
  void transport() noexcept { transport_requested = true; }

  void begin_execution() noexcept override { m_reads = true; }
  void run(const ossia::token_request& tk, ossia::exec_state_facade st) noexcept override
  {
    using namespace ossia;

    // Before every early return below: the inlets are cleared once the node has
    // run, so a request read later than this is a request lost.
    if(std::exchange(m_reads, false))
      read_controls();
    update_tempo(tk.tempo);

    const double samplesratio = st.modelToSamples();
    const ossia::step_tick tick{tk, samplesratio};
    const int64_t tick_start = tick.start;

    // Before the empty-tick check: the token requested by stop() is empty.
    if(mustStop)
    {
      release_all(tick_start);
      mustStop = false;
      transport_requested = false;
      settle(tick_start, int(patterns.size()));
      return;
    }

    if(tk.model_read_duration() == 0_tv)
    {
      settle(tick_start, int(patterns.size()));
      return;
    }

    play(tk, tick);

    // The run is cut at the end of the tick. A message outside of
    // [tick_start; tick_start + frames[ is dropped by the consumers that window
    // on it, and since in_flight is cleared here the note would never be
    // released again.
    if(tk.end_discontinuous)
    {
      const int64_t frames = std::abs(tk.physical_write_duration(samplesratio));
      release_all(tick_start + std::max<int64_t>(frames - 1, 0));
    }
  }

  void play(const ossia::token_request& tk, const ossia::step_tick& tick) noexcept
  {
    const double samplesratio = tick.ratio;
    const int64_t tick_start = tick.start;

    if(tk.restarts)
    {
      // The steps count from the bar in which this run starts.
      release_all(tick_start);
      restart(std::numeric_limits<double>::quiet_NaN());
      forget_pattern();
    }
    if(tk.discontinuity)
      transport_requested = true;

    if(release_pending)
    {
      release_all(tick_start);
      in_flight_channel = channel;
      release_pending = false;
    }

    // The list can be replaced while a switch is waiting on it.
    if(patterns.empty())
      return;
    current_pattern = std::clamp(current_pattern, 0, int(patterns.size()) - 1);
    begin_tick(tk, tick_start, samplesratio, int(patterns.size()));
    release_removed_lanes(tick_start);

    // Wherever the pattern joins - dropped or added while the document plays,
    // or played from the middle of its box - it plays what it would had it
    // been playing from the start of its process. Before the transport below,
    // which a process added to a running interval receives ahead of its first
    // tick.
    const bool joining = join(tk);
    if(joining)
      start_on_request(int(patterns.size()));

    if(turn(pattern_grid{pattern()}, tk))
      for(auto& l : lanes)
        l.early = -1;

    if(transport_requested)
    {
      transport_requested = false;
      release_all(tick_start);
      reposition(pattern_grid{pattern()}, tk);
    }
    else if(joining && tick.timed)
    {
      reposition(pattern_grid{pattern()}, tk);
    }
    if(tick.timed)
      resync(pattern_grid{pattern()}, tk, [this](int i) { lanes[i].early = -1; });

    constexpr auto never = std::numeric_limits<int64_t>::max();
    // Two patterns can have different divisions, so the steps around a switch
    // are walked on their own grids rather than on a single one.
    int64_t from = 0;
    while(const auto at = next_switch(tk, samplesratio, int(patterns.size())))
    {
      play_steps(tk, tick, from, at->offset);
      if(tick.timed)
        emit_until(tk, tick_start, samplesratio, at->position);
      apply_switch(tick_start + at->offset, at->position);
      from = at->offset;
    }
    play_steps(tk, tick, from, never);

    if(tick.timed)
      emit_until(tk, tick_start, samplesratio, tk.musical_end_position);
    publish();
  }

  void publish() noexcept
  {
    const int count
        = patterns.empty() ? 0 : std::min(int(pattern().lanes.size()), max_lanes);
    for(int i = 0; i < count; i++)
      shown.lanes[i].store(lanes[i].last, std::memory_order_relaxed);
    shown.lane_count.store(count, std::memory_order_relaxed);
    shown.pattern.store(
        patterns.empty() || waiting() ? -1 : current_pattern, std::memory_order_relaxed);
    shown.pending.store(pending_pattern, std::memory_order_relaxed);
  }

  //! Plays the steps of the current pattern whose offset in the tick falls in
  //! [from; to[.
  void play_steps(
      const ossia::token_request& tk, const ossia::step_tick& tick, int64_t from,
      int64_t to) noexcept
  {
    if(waiting())
      return;
    const Pattern& pat = pattern();
    const int lane_count = std::min(int(pat.lanes.size()), max_lanes);
    control_lane_count = 0;
    for(int i = 0; i < lane_count; i++)
      if(isControlLane(pat.lanes[i]))
        control_lanes[control_lane_count++] = int16_t(i);

    struct visitor
    {
      pattern_node& self;
      const Pattern& pat;
      const ossia::token_request& tk;
      const ossia::step_tick& tick;
      bool solo;

      // The points come in time order, so what goes out here can never be
      // later than what the points still to come push.
      void before(double position) const noexcept
      {
        if(tick.timed && self.queue_size >= max_events / 2)
          self.emit_until(tk, tick.start, tick.ratio, position);
      }
      void main_point() const noexcept { self.in_flight_channel = self.channel; }
      void step(
          int i, int64_t n, double position, double unit, int64_t offset) const noexcept
      {
        self.play_lane(pat, i, n, position, unit, tick.timed, solo, tick.start + offset);
      }
      void after_point(int64_t offset) const noexcept
      {
        self.flush_immediate(tick.start + offset);
      }
    };
    walk(pattern_grid{pat}, tk, tick, from, to, visitor{*this, pat, tk, tick, anySolo(pat)});
  }

  //! A lane that is gone cannot release what it held: release it here.
  void release_removed_lanes(int64_t date) noexcept
  {
    const int lane_count = std::min(int(pattern().lanes.size()), max_lanes);
    for(int i = lane_count; i < max_lanes; i++)
    {
      auto& ls = lanes[i];
      if(ls.held >= 0)
        emit({0., 0, event_kind::note_off, uint8_t(ls.held), 0, 0.f}, date);
      ls = lane_state{};
    }
  }

  //! Lane `i` reaches a point of its grid at musical position `position`, in
  //! quarters, and starts its n-th step; `unit` is the length of its step in
  //! quarters.
  void play_lane(
      const Pattern& pat, int i, int64_t n, double position, double unit, bool timed,
      bool solo, int64_t date) noexcept
  {
    const Lane& l = pat.lanes[i];
    auto& ls = lanes[i];
    const int len = laneLength(pat, l);
    const int step = int(n % len);

    if(!timed)
    {
      play_step(pat, i, step, n / len, 0., 0., 0., false, solo, date);
      return;
    }

    play_in_time(
        ls, n, len, position, unit,
        [&](int s) { return stepParams(l, s).offset; },
        [&](int s) { return note_shift(l, s); },
        [&](int64_t k, double grid, double at) {
      play_step(pat, i, int(k % len), k / len, grid, at, unit, true, solo, date);
    });
  }

  //! The timing random a whole note moves by, in steps: none when each hit
  //! draws its own.
  double note_shift(const Lane& l, int step) noexcept
  {
    const float r = stepParams(l, step).offsetRandom;
    if(r <= 0.f || (l.randomPerHit & Lane::TimingPerHit))
      return 0.;
    return std::uniform_real_distribution<double>{-r, r}(rng);
  }

  using hit = ossia::step_hit;
  template <typename Gate>
  int hits(
      const StepParams& p, double unit, bool scheduled, std::array<hit, max_ratchet>& out,
      Gate&& gate_of) const noexcept
  {
    if(scheduled && unit > 0.)
      return step_controls::hits(p.ratchet, p.pace, unit, out, gate_of);
    out[0] = {0., scheduled ? std::clamp(gate_of(0), 0.05f, 1.f) : 1.};
    return 1;
  }

  //! Step `n` of control lane `i`: 0 when it does not play, otherwise its
  //! accent amount, or its glide time for a slide. Drawn once per step.
  float control_value(const Pattern& pat, int i, int64_t n) noexcept
  {
    auto& ls = lanes[i];
    for(const auto& d : ls.decisions)
      if(d.n == n)
        return d.value;

    const Lane& l = pat.lanes[i];
    const int len = laneLength(pat, l);
    if(len <= 0 || n < 0)
      return 0.f;
    const int step = int(n % len);
    const StepParams& p = stepParams(l, step);
    float v = 0.f;
    // The solo of a note lane leaves the accents and slides on it.
    if(audibleNote(pat, l, step, false) != Note::Rest && condition_holds(p.condition, p.cycleA, p.cycleB, n / len))
    {
      const float chance = p.chance * density;
      if(chance >= 1.f || std::uniform_real_distribution<float>{0.f, 1.f}(rng) < chance)
      {
        if(l.note == accentLane)
        {
          const float spread
              = p.velocityRandom > 0.f
                    ? std::uniform_real_distribution<float>{
                          -p.velocityRandom, p.velocityRandom}(rng)
                    : 0.f;
          v = std::clamp(p.velocity + spread, 0.f, 1.f) * std::clamp(l.velocity, 0.f, 1.f);
        }
        else
        {
          v = std::clamp(p.gate, 0.05f, 1.f);
        }
      }
    }
    auto& slot = ls.decisions[0].n < ls.decisions[1].n ? ls.decisions[0] : ls.decisions[1];
    slot = {n, v};
    return v;
  }

  //! What the control lanes do to a note on the grid at `grid`: the steps of
  //! theirs it falls in.
  struct accent_and_slide
  {
    float accent{};
    bool slide{};
  };
  accent_and_slide controls_at(const Pattern& pat, double grid, bool scheduled) noexcept
  {
    accent_and_slide c;
    for(int k = 0; k < control_lane_count; k++)
    {
      const int i = control_lanes[k];
      const Lane& l = pat.lanes[i];
      const auto& at = lanes[i];
      // Played before the note lanes on every point: without a position, the
      // step it played last is the one.
      int64_t n = at.last;
      if(scheduled && at.last >= 0)
      {
        const double unit = 4. / laneDivision(pat, l);
        n += int64_t(std::floor((grid - at.last_at) / unit + 1e-6));
      }
      else if(at.last < 0)
        n = at.played;
      const float v = control_value(pat, i, n);
      if(l.note == accentLane)
        c.accent = std::max(c.accent, v);
      else
        c.slide |= v > 0.f;
    }
    return c;
  }

  //! Plays step `step` of lane `i` at musical position `at`, its point on the
  //! grid being `grid`. When `scheduled` is false everything goes out at once,
  //! at `date`.
  void play_step(
      const Pattern& pat, int i, int step, int64_t pass, double grid, double at,
      double unit, bool scheduled, bool solo, int64_t date) noexcept
  {
    const Lane& l = pat.lanes[i];
    auto& ls = lanes[i];
    const StepParams& p = stepParams(l, step);

    const auto push = [&](double position, event_kind k, int note, int velocity,
                          float value = 0.f) {
      push_event(
          {position, 0, k, uint8_t(note), uint8_t(velocity), value}, scheduled, date);
    };

    if(isControlLane(l))
    {
      const auto kind = l.note == accentLane ? event_kind::accent : event_kind::slide;
      const float v = control_value(pat, i, pass * laneLength(pat, l) + step);
      push(at, kind, 0, 0, v);
      // An accent's gate ends it within the step.
      if(kind == event_kind::accent && v > 0.f && scheduled && p.gate < 1.f)
        push(at + std::max(p.gate, 0.05f) * unit, kind, 0, 0, 0.f);
      return;
    }
    if(l.note > 127)
      return;

    Note kind = audibleNote(pat, l, step, solo);
    if(kind != Note::Rest)
    {
      if(!condition_holds(p.condition, p.cycleA, p.cycleB, pass))
        kind = Note::Rest;
      else if(const float chance = p.chance * density; chance < 1.f)
        if(std::uniform_real_distribution<float>{0.f, 1.f}(rng) >= chance)
          kind = Note::Rest;
    }
    const accent_and_slide controls = control_lane_count > 0 && kind != Note::Rest
                                       ? controls_at(pat, grid, scheduled)
                                       : accent_and_slide{};

    // Pitch and velocity spreads: drawn once for the whole note, or by each
    // hit for itself when the lane says so.
    const auto draw_pitch = [&] {
      return p.pitchRandom > 0
                 ? std::uniform_int_distribution<int>{-p.pitchRandom, p.pitchRandom}(rng)
                 : 0;
    };
    const auto draw_velocity = [&] {
      return p.velocityRandom > 0.f
                 ? std::uniform_real_distribution<float>{
                       -p.velocityRandom, p.velocityRandom}(rng)
                 : 0.f;
    };
    const bool pitch_per_hit = l.randomPerHit & Lane::PitchPerHit;
    const bool velocity_per_hit = l.randomPerHit & Lane::VelocityPerHit;
    const int note_pitch = kind != Note::Rest && !pitch_per_hit ? draw_pitch() : 0;
    const float note_velocity
        = kind != Note::Rest && !velocity_per_hit ? draw_velocity() : 0.f;
    const auto to_note = [&](int pitch) {
      return std::clamp(int(l.note) + p.pitch + pitch, 0, 127);
    };
    // An accent takes the step's velocity part of the way to the top.
    const auto to_velocity = [&](float spread) {
      float v = std::clamp(p.velocity + spread, 0.f, 1.f);
      v += controls.accent * (1.f - v);
      return std::clamp(
          int(std::lround(v * l.velocity * velocity_scale * 127.f)), 1, 127);
    };
    // The note and velocity of hit k.
    const auto strike = [&](int k) {
      return std::make_pair(
          to_note(pitch_per_hit ? draw_pitch() : note_pitch),
          to_velocity(velocity_per_hit ? draw_velocity() : note_velocity));
    };
    const int note = to_note(note_pitch);

    const bool gate_per_hit = l.randomPerHit & Lane::GatePerHit;
    const auto draw_gate = [&] {
      return p.gateRandom > 0.f ? std::uniform_real_distribution<float>{
                                      -p.gateRandom, p.gateRandom}(rng)
                                : 0.f;
    };
    const float note_gate = kind != Note::Rest && !gate_per_hit ? draw_gate() : 0.f;
    const auto gate_of
        = [&](int) { return p.gate + (gate_per_hit ? draw_gate() : note_gate); };

    // Timing spread of each hit, when each hit draws its own: within its own
    // gap, and never before the step for the first one.
    const bool timing_per_hit
        = scheduled && p.offsetRandom > 0.f && (l.randomPerHit & Lane::TimingPerHit);
    const auto hit_shift = [&](const std::array<hit, max_ratchet>& h, int k, int n) {
      if(!timing_per_hit)
        return 0.;
      const double gap = (k + 1 < n ? h[k + 1].on : 1.) - h[k].on;
      const double r = p.offsetRandom * gap;
      const double d = std::uniform_real_distribution<double>{-r, r}(rng);
      return k == 0 ? std::max(0., d) : d;
    };

    constexpr auto inf = std::numeric_limits<double>::infinity();
    // Released where this step starts, or right after it was struck when this
    // step starts first.
    const auto release_held = [&] {
      if(ls.held >= 0)
        push(
            std::max(at, std::nextafter(ls.held_on, inf)), event_kind::note_off, ls.held,
            0);
      ls.held = -1;
    };
    // Slid into: struck at `on` first, the held note released right after;
    // the same note just carries on.
    const bool slid = ls.slid && ls.held >= 0;
    ls.slid = false;
    const auto glide_to = [&](double on, int hit_note, int hit_velocity) {
      if(ls.held != hit_note)
      {
        push(on, event_kind::note_on, hit_note, hit_velocity);
        push(
            std::nextafter(std::max(on, ls.held_on), inf), event_kind::note_off, ls.held,
            0);
        ls.held_on = on;
      }
      ls.held = hit_note;
    };

    switch(kind)
    {
      case Note::Rest:
        release_held();
        break;

      case Note::Legato: {
        // The first hit ties on from the step before; a ratchet strikes the
        // others, each released after its gate, and the last is held into the
        // next step unless the gate ends it first.
        std::array<hit, max_ratchet> h;
        const int n = hits(p, unit, scheduled, h, gate_of);
        // With a pitch drawn by each hit, the tie holds whatever was struck,
        // unless another one is written.
        if(slid)
          glide_to(at, note, strike(0).second);
        else if(ls.held < 0 || (pitch_per_hit ? ls.held_written : ls.held) != note)
        {
          const bool other = ls.held >= 0;
          release_held();
          const auto [hit_note, hit_velocity] = strike(0);
          ls.held = pitch_per_hit && other ? hit_note : note;
          push(at, event_kind::note_on, ls.held, hit_velocity);
          ls.held_on = at;
        }
        int sounding = ls.held;
        double off = at + h[0].off * unit;
        for(int k = 1; k < n; k++)
        {
          const double shift = hit_shift(h, k, n);
          const auto [hit_note, hit_velocity] = strike(k);
          push(off, event_kind::note_off, sounding, 0);
          push(at + (h[k].on + shift) * unit, event_kind::note_on, hit_note, hit_velocity);
          ls.held = sounding = hit_note;
          ls.held_on = at + (h[k].on + shift) * unit;
          off = at + (h[k].off + shift) * unit;
        }
        // A gate under a step ends the tied note there, unless it slides on.
        if(h[n - 1].off < 1. && !controls.slide)
        {
          push(off, event_kind::note_off, sounding, 0);
          ls.held = -1;
        }
        break;
      }

      case Note::Note: {
        if(!slid)
          release_held();

        std::array<hit, max_ratchet> h;
        const int n = hits(p, unit, scheduled, h, gate_of);
        for(int k = 0; k < n; k++)
        {
          const double shift = hit_shift(h, k, n);
          const auto [hit_note, hit_velocity] = strike(k);
          const double on = at + (h[k].on + shift) * unit;
          if(k == 0 && slid)
            glide_to(on, hit_note, hit_velocity);
          else
            push(on, event_kind::note_on, hit_note, hit_velocity);
          // The last hit with a full gate, or sliding on, holds until the
          // next step.
          if(k + 1 == n && (h[k].off >= 1. || controls.slide))
          {
            if(!(k == 0 && slid && ls.held_on < on))
              ls.held_on = on;
            ls.held = hit_note;
          }
          else
          {
            push(at + (h[k].off + shift) * unit, event_kind::note_off, hit_note, 0);
            if(k == 0 && slid)
              ls.held = -1;
          }
        }
        break;
      }
    }
    ls.slid = controls.slide && ls.held >= 0;
    ls.held_written = int16_t(to_note(0));
  }

  //! The queue keeps room for releases: when it is that full, a note that
  //! could not be released later is not struck at all.
  static constexpr int release_reserve = 2 * max_lanes;
  void push_event(event e, bool scheduled, int64_t date) noexcept
  {
    e.order = next_order++;
    if(!scheduled)
    {
      if(immediate_size < int(immediate.size()))
        immediate[immediate_size++] = e;
      return;
    }
    // A position that is not a number would never come due.
    if(!ossia::safe_isfinite(e.position))
      return;
    if(e.kind == event_kind::note_on && queue_size >= max_events - release_reserve)
      return;
    if(queue_size < max_events)
      queue[queue_size++] = e;
  }

  //! Every lane's releases go before any lane strikes.
  void flush_immediate(int64_t date) noexcept
  {
    std::sort(
        immediate.begin(), immediate.begin() + immediate_size,
        [](const event& a, const event& b) {
      if(a.kind != b.kind)
        return a.kind < b.kind;
      return a.order < b.order;
    });
    for(int i = 0; i < immediate_size; i++)
      emit(immediate[i], date);
    immediate_size = 0;
  }

  //! Sends what is due before musical position `end`, in order: at the same
  //! position a note-off goes before a note-on, so that a note restarted on
  //! the step that ends it is heard; then in the order they were pushed.
  void emit_until(
      const ossia::token_request& tk, int64_t tick_start, double samplesratio,
      double end) noexcept
  {
    const auto due_end = std::partition(
        queue.begin(), queue.begin() + queue_size,
        [end](const event& e) { return e.position < end - 1e-9; });
    std::sort(queue.begin(), due_end, [](const event& a, const event& b) {
      if(a.position != b.position)
        return a.position < b.position;
      if(a.kind != b.kind)
        return a.kind < b.kind;
      return a.order < b.order;
    });

    // Late arrivals are stamped at the start of the tick rather than before it,
    // where every consumer would drop them.
    for(auto it = queue.begin(); it != due_end; ++it)
      emit(
          *it, tick_start
                   + tk.physical_position(
                       std::max(it->position, tk.musical_start_position), samplesratio));

    const int remaining = int((queue.begin() + queue_size) - due_end);
    std::move(due_end, queue.begin() + queue_size, queue.begin());
    queue_size = remaining;
  }

  void emit(const event& e, int64_t date) noexcept
  {
    auto& mess = out.target<ossia::midi_port>()->messages;
    switch(e.kind)
    {
      case event_kind::note_off:
        if(e.note < 128 && in_flight[e.note] > 0 && --in_flight[e.note] == 0)
        {
          mess.push_back(libremidi::from_midi1::note_off(in_flight_channel, e.note, 0));
          mess.back().timestamp = date;
        }
        break;
      case event_kind::note_on:
        if(e.note >= 128)
          break;
        // Struck again while another lane holds it: the voice restarts.
        if(in_flight[e.note] > 0)
        {
          mess.push_back(libremidi::from_midi1::note_off(in_flight_channel, e.note, 0));
          mess.back().timestamp = date;
        }
        mess.push_back(libremidi::from_midi1::note_on(channel, e.note, e.velocity));
        mess.back().timestamp = date;
        if(in_flight[e.note] < 255)
          in_flight[e.note]++;
        in_flight_channel = channel;
        break;
      case event_kind::accent:
        accent_out->write_value(e.value, date);
        break;
      case event_kind::slide:
        slide_out->write_value(e.value, date);
        break;
    }
  }

  void apply_switch(int64_t date, double position) noexcept
  {
    // Everything in flight belongs to the pattern going away: the new one only
    // ever releases the notes its own lanes carry, so the rest would hang.
    release_all(date);
    in_flight_channel = channel;

    take_pending();
    restart(position);
  }

  // Writing to the outlet from here would be pointless: this runs outside of a
  // tick, and init_outlet() clears every outlet before the node runs again.
  void all_notes_off() noexcept override { mustStop = true; }
};

//! node_process::stop() only calls all_notes_off(), whose messages nothing
//! would ever read. Request a tick so the node can flush them itself, the way
//! ossia::nodes::midi_node_process does.
class pattern_node_process final : public ossia::node_process
{
public:
  using ossia::node_process::node_process;

  void start() override
  {
    node_process::start();
    node->request_restart();
  }

  void stop() override
  {
    auto& n = *static_cast<pattern_node*>(node.get());
    node_process::stop();
    n.request_stop_token();
  }

  void transport_impl(ossia::time_value date) override
  {
    // What was requested before the jump plays first, and the next token
    // carries it.
    if(node->requested_tokens.empty())
      static_cast<pattern_node*>(node.get())->transport();
  }
};
}
