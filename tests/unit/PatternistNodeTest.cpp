// Unit tests for Patternist's step engine.
//
// The node is driven directly: with the musical fields of the token left at
// zero, get_quantification_date() returns prev_date, so every tick advances the
// pattern by exactly one step. That keeps these tests about note pairing rather
// than about the quantization arithmetic, which token_request owns and
// QuantificationTest covers.

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/flat_map.hpp>

#include <Patternist/PatternNode.hpp>
#include <set>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <vector>

namespace
{
using namespace Patternist;

constexpr int note_on = CMIDI2_STATUS_NOTE_ON;
constexpr int note_off = CMIDI2_STATUS_NOTE_OFF;

struct decoded
{
  int status{};
  int channel{};
  int note{};
  int64_t timestamp{};
};

decoded decode(const libremidi::ump& u)
{
  return {
      cmidi2_ump_get_status_code(u.data), cmidi2_ump_get_channel(u.data),
      cmidi2_ump_get_midi2_note_note(u.data), u.timestamp};
}

Lane lane(uint8_t note, std::initializer_list<Note> steps)
{
  return Lane{std::vector<Note>{steps}, note};
}

struct fixture
{
  pattern_node node;
  ossia::execution_state st; // modelToSamplesRatio == 1
  ossia::midi_port& port{*node.out.target<ossia::midi_port>()};

  fixture()
  {
    node.channel = to_midi_channel(1);
    node.in_flight_channel = node.channel;
  }

  void set(std::vector<Lane> lanes, int length)
  {
    Pattern p;
    p.lanes = std::move(lanes);
    p.length = length;
    p.division = 16;
    node.patterns = {std::move(p)};
    node.current_pattern = 0;
  }

  //! Appends a pattern the node can be switched to.
  int add(std::vector<Lane> lanes, int length, int division = 16)
  {
    Pattern p;
    p.lanes = std::move(lanes);
    p.length = length;
    p.division = division;
    node.patterns.push_back(std::move(p));
    return int(node.patterns.size()) - 1;
  }

  //! Runs one tick, which plays exactly one step.
  std::vector<decoded>
  step(int64_t offset = 0, bool discontinuous = false, double speed = 1.)
  {
    port.messages.clear();

    ossia::exec_state_facade fac{&st};
    ossia::token_request tk{
        ossia::time_value{0},
        ossia::time_value{100},
        ossia::time_value{100000},
        ossia::time_value{offset},
        speed,
        ossia::time_signature{4, 4},
        120.};
    tk.end_discontinuous = discontinuous;
    static_cast<ossia::graph_node&>(node).begin_execution();
    static_cast<ossia::graph_node&>(node).run(tk, fac);

    std::vector<decoded> out;
    out.reserve(port.messages.size());
    for(const auto& m : port.messages)
      out.push_back(decode(m));
    return out;
  }

  //! Runs one rewinding tick, which steps back through exactly one step.
  std::vector<decoded> step_backward()
  {
    port.messages.clear();

    ossia::exec_state_facade fac{&st};
    ossia::token_request tk{
        ossia::time_value{100},
        ossia::time_value{0},
        ossia::time_value{100000},
        ossia::time_value{0},
        -1.,
        ossia::time_signature{4, 4},
        120.};
    static_cast<ossia::graph_node&>(node).begin_execution();
    static_cast<ossia::graph_node&>(node).run(tk, fac);

    std::vector<decoded> out;
    out.reserve(port.messages.size());
    for(const auto& m : port.messages)
      out.push_back(decode(m));
    return out;
  }
};
}

TEST_CASE("patternist: a step releases what the previous one held", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].status == note_on);
  CHECK(s0[0].note == 36);

  auto s1 = f.step();
  REQUIRE(s1.size() == 1);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 36);
}

TEST_CASE("patternist: notes alternating between two lanes", "[midi][pattern]")
{
  // 36 38 36 38 ... : every step must release the previous lane's note before
  // the new one is struck.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest}), lane(38, {Note::Rest, Note::Note})}, 2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].status == note_on);
  CHECK(s0[0].note == 36);

  auto s1 = f.step();
  REQUIRE(s1.size() == 2);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 36);
  CHECK(s1[1].status == note_on);
  CHECK(s1[1].note == 38);

  auto s2 = f.step();
  REQUIRE(s2.size() == 2);
  CHECK(s2[0].status == note_off);
  CHECK(s2[0].note == 38);
  CHECK(s2[1].status == note_on);
  CHECK(s2[1].note == 36);
}

TEST_CASE(
    "patternist: a repeated note is released before being struck", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Note})}, 2);

  REQUIRE(f.step().size() == 1);

  auto s1 = f.step();
  REQUIRE(s1.size() == 2);
  CHECK(s1[0].status == note_off);
  CHECK(s1[1].status == note_on);
  CHECK(s1[0].note == 36);
  CHECK(s1[1].note == 36);
}

TEST_CASE("patternist: legato holds a note across steps", "[midi][pattern]")
{
  // 36 38-38 36: the legato step emits nothing, the note is released only when
  // the lane goes back to Rest.
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Note}),
       lane(38, {Note::Rest, Note::Note, Note::Legato, Note::Rest})},
      4);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].note == 36);
  CHECK(s0[0].status == note_on);

  auto s1 = f.step();
  REQUIRE(s1.size() == 2);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 36);
  CHECK(s1[1].status == note_on);
  CHECK(s1[1].note == 38);

  auto s2 = f.step();
  CHECK(s2.empty()); // held through the legato step

  auto s3 = f.step();
  REQUIRE(s3.size() == 2);
  CHECK(s3[0].status == note_off);
  CHECK(s3[0].note == 38);
  CHECK(s3[1].status == note_on);
  CHECK(s3[1].note == 36);
}

TEST_CASE(
    "patternist: a legato step re-strikes a note that is not held", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Legato, Note::Rest})}, 2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].status == note_on);
  CHECK(s0[0].note == 36);

  auto s1 = f.step();
  REQUIRE(s1.size() == 1);
  CHECK(s1[0].status == note_off);
}

TEST_CASE("patternist: end_discontinuous releases inside the tick", "[midi][pattern]")
{
  // Stamping at 0 puts the release before the start of the tick as soon as the
  // interval does not begin on a buffer boundary; consumers that window on
  // [tick_start; tick_start + frames[ drop it, and in_flight is cleared here so
  // the note would never be released again.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  REQUIRE(f.step().size() == 1);

  auto disc = f.step(/* offset */ 32, /* discontinuous */ true);
  REQUIRE(disc.size() == 1);
  CHECK(disc[0].status == note_off);
  CHECK(disc[0].note == 36);
  CHECK(disc[0].timestamp == 32);

  // The tick has played: the pattern goes on with its first step, and nothing
  // is released a second time.
  const auto next = f.step();
  REQUIRE(next.size() == 1);
  CHECK(next[0].status == note_on);
}

TEST_CASE("patternist: a run cut inside the buffer plays until there", "[midi][pattern]")
{
  // Restarted at 60 and 80 in a buffer of 100, stopped at its end.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);
  auto n = std::shared_ptr<pattern_node>{&f.node, [](auto*) {}};
  pattern_node_process proc{n};

  const auto request = [&](int64_t start, int64_t length, bool jump) {
    ossia::token_request tk{
        ossia::time_value{0},
        ossia::time_value{length},
        ossia::time_value{100000},
        ossia::time_value{start},
        1.,
        ossia::time_signature{4, 4},
        120.};
    tk.start_sample = int32_t(start);
    tk.length_sample = int32_t(length);
    tk.discontinuity = jump;
    n->request(tk);
  };
  request(0, 60, true);
  proc.stop();
  request(60, 20, true);
  proc.stop();
  request(80, 20, true);
  proc.stop();

  ossia::exec_state_facade fac{&f.st};
  const auto tokens = n->requested_tokens;
  REQUIRE(tokens.size() == 6);
  for(std::size_t i = 0; i < tokens.size(); i++)
  {
    if(tokens[i].stops_notes)
      n->all_notes_off();
    static_cast<ossia::graph_node&>(*n).run(tokens[i], fac);
  }

  std::vector<std::pair<int, int64_t>> got;
  for(const auto& m : f.port.messages)
    got.emplace_back(decode(m).status, decode(m).timestamp);
  CHECK(
      got
      == std::vector<std::pair<int, int64_t>>{
          {note_on, 0}, {note_off, 59}, {note_on, 60}, {note_off, 79}, {note_on, 80},
          {note_off, 99}});
}

TEST_CASE("patternist: each run in a buffer starts from the first step", "[midi][pattern]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Rest}),
       lane(38, {Note::Rest, Note::Note, Note::Rest})},
      3);
  auto n = std::shared_ptr<pattern_node>{&f.node, [](auto*) {}};
  pattern_node_process proc{n};
  CHECK(n->requested_tokens.capacity() >= ossia::graph_node::split_requests);

  const auto request = [&](int64_t start, int64_t length) {
    ossia::token_request tk{
        ossia::time_value{0},
        ossia::time_value{length},
        ossia::time_value{100000},
        ossia::time_value{start},
        1.,
        ossia::time_signature{4, 4},
        120.};
    tk.start_sample = int32_t(start);
    tk.length_sample = int32_t(length);
    n->request(tk);
  };
  proc.start();
  request(0, 60);
  for(int64_t at : {60, 80})
  {
    proc.stop();
    proc.start();
    request(at, 20);
  }

  ossia::exec_state_facade fac{&f.st};
  const auto tokens = n->requested_tokens;
  for(const auto& tk : tokens)
  {
    if(tk.stops_notes)
      n->all_notes_off();
    static_cast<ossia::graph_node&>(*n).run(tk, fac);
  }
  std::vector<std::pair<int, int64_t>> on;
  for(const auto& m : f.port.messages)
    if(const auto d = decode(m); d.status == note_on)
      on.emplace_back(d.note, d.timestamp);
  CHECK(on == std::vector<std::pair<int, int64_t>>{{36, 0}, {36, 60}, {36, 80}});
}

TEST_CASE("patternist: stopping releases what is held", "[midi][pattern]")
{
  // all_notes_off() runs outside of a tick, and init_outlet() clears every
  // outlet before the node runs again - so writing the note-offs there sends
  // them nowhere. The flag is consumed on the next tick instead, and the
  // process requests one so that tick actually happens.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  REQUIRE(f.step().size() == 1);

  f.port.messages.clear();
  f.node.all_notes_off();
  CHECK(f.port.messages.empty()); // nothing written outside the tick

  auto msgs = f.step();
  REQUIRE(msgs.size() == 1);
  CHECK(msgs[0].status == note_off);
  CHECK(msgs[0].note == 36);

  // and it is not released a second time
  CHECK(f.step().empty());
}

TEST_CASE("patternist: the stop flag is honoured on an empty tick", "[midi][pattern]")
{
  // What node_process::stop() requests is a default token: prev_date == date,
  // which the step engine otherwise skips.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  REQUIRE(f.step().size() == 1);

  f.node.mustStop = true;

  f.port.messages.clear();
  ossia::exec_state_facade fac{&f.st};
  static_cast<ossia::graph_node&>(f.node).begin_execution();
  static_cast<ossia::graph_node&>(f.node).run(ossia::token_request{}, fac);

  REQUIRE(f.port.messages.size() == 1);
  CHECK(decode(f.port.messages[0]).status == note_off);
  CHECK(decode(f.port.messages[0]).note == 36);
}

TEST_CASE("patternist: channels are converted to the wire range", "[midi][pattern]")
{
  CHECK(to_midi_channel(1) == 0);
  CHECK(to_midi_channel(10) == 9);
  CHECK(to_midi_channel(16) == 15);
  CHECK(to_midi_channel(0) == 0);   // clamped
  CHECK(to_midi_channel(99) == 15); // clamped
}

TEST_CASE("patternist: changing channel releases on the old one", "[midi][pattern]")
{
  // The note-on went out on the previous channel: sending its note-off on the
  // new one leaves the synth holding it forever.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Note})}, 2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].channel == 0);

  f.node.set_channel(to_midi_channel(10));

  auto s1 = f.step();
  REQUIRE(s1.size() == 2);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 36);
  CHECK(s1[0].channel == 0); // released on the channel it was struck on
  CHECK(s1[1].status == note_on);
  CHECK(s1[1].channel == 9);
}

TEST_CASE("patternist: a degenerate pattern does not divide by zero", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note})}, 0);

  CHECK(f.step().empty());
}

TEST_CASE(
    "patternist: steps past the end of a lane release held notes", "[midi][pattern]")
{
  // The pattern is longer than the lane: those steps have no content, but a
  // note held from an earlier one still has to come back off.
  fixture f;
  f.set({lane(36, {Note::Note})}, 4);

  REQUIRE(f.step().size() == 1);

  auto s1 = f.step();
  REQUIRE(s1.size() == 1);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 36);

  CHECK(f.step().empty());
}

TEST_CASE("patternist: a null speed does not produce a bad timestamp", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  auto s0 = f.step(/* offset */ 16, /* discontinuous */ false, /* speed */ 0.);
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].timestamp == 16);
}

TEST_CASE("patternist: notes above the MIDI range are ignored", "[midi][pattern]")
{
  // 255 and 254 are the accent and slide lanes, they must not be struck.
  fixture f;
  f.set(
      {lane(255, {Note::Note, Note::Rest}), lane(254, {Note::Note, Note::Rest}),
       lane(36, {Note::Note, Note::Rest})},
      2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].note == 36);
}

TEST_CASE("patternist: a tick covering several steps plays them all", "[midi][pattern]")
{
  // With the single-date version only the first step of the tick was played:
  // a small division, a large buffer or a high tempo were enough to drop the
  // rest, silently.
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Note, Note::Rest}),
       lane(38, {Note::Rest, Note::Note, Note::Rest, Note::Note})},
      4);

  f.port.messages.clear();

  ossia::exec_state_facade fac{&f.st};
  ossia::token_request tk{
      ossia::time_value{0},
      ossia::time_value{1000},
      ossia::time_value{100000},
      ossia::time_value{0},
      1.,
      ossia::time_signature{4, 4},
      120.};
  // One quarter note of music: four sixteenths, so four steps.
  tk.musical_start_position = 0.;
  tk.musical_end_position = 1.;
  static_cast<ossia::graph_node&>(f.node).begin_execution();
  static_cast<ossia::graph_node&>(f.node).run(tk, fac);

  std::vector<decoded> msgs;
  for(const auto& m : f.port.messages)
    msgs.push_back(decode(m));

  // step 0: on 36 | step 1: off 36, on 38 | step 2: off 38, on 36 | step 3: off 36, on 38
  REQUIRE(msgs.size() == 7);
  CHECK(msgs[0].status == note_on);
  CHECK(msgs[0].note == 36);
  CHECK(msgs[0].timestamp == 0);

  CHECK(msgs[1].status == note_off);
  CHECK(msgs[1].note == 36);
  CHECK(msgs[2].status == note_on);
  CHECK(msgs[2].note == 38);
  CHECK(msgs[1].timestamp == 250);
  CHECK(msgs[2].timestamp == 250);

  CHECK(msgs[3].status == note_off);
  CHECK(msgs[3].note == 38);
  CHECK(msgs[4].status == note_on);
  CHECK(msgs[4].note == 36);
  CHECK(msgs[4].timestamp == 500);

  CHECK(msgs[5].status == note_off);
  CHECK(msgs[5].note == 36);
  CHECK(msgs[6].status == note_on);
  CHECK(msgs[6].note == 38);
  CHECK(msgs[6].timestamp == 750);
}

TEST_CASE("patternist: rewinding walks the pattern backwards", "[midi][pattern]")
{
  // The step used to come from a counter that only ever incremented, so a
  // rewinding timeline still marched the sequence forwards.
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest}),
       lane(37, {Note::Rest, Note::Note, Note::Rest, Note::Rest}),
       lane(38, {Note::Rest, Note::Rest, Note::Note, Note::Rest}),
       lane(39, {Note::Rest, Note::Rest, Note::Rest, Note::Note})},
      4);

  const auto struck = [](const std::vector<decoded>& v) {
    int n = -1;
    for(const auto& m : v)
      if(m.status == note_on)
        n = m.note;
    return n;
  };

  CHECK(struck(f.step()) == 36);
  CHECK(struck(f.step()) == 37);
  CHECK(struck(f.step()) == 38);
  CHECK(struck(f.step()) == 39);

  // Rewinding retraces the steps it just played, in reverse.
  CHECK(struck(f.step_backward()) == 39);
  CHECK(struck(f.step_backward()) == 38);
  CHECK(struck(f.step_backward()) == 37);
  CHECK(struck(f.step_backward()) == 36);

  // And going forward again resumes where the rewind left off.
  CHECK(struck(f.step()) == 36);
  CHECK(struck(f.step()) == 37);
}

namespace
{
//! Drives a node over real musical ticks: [prev; date] in model units with the
//! matching musical positions, the way time_interval::tick_impl fills them.
//! 1000 model units per quarter, 4/4.
void musical_tick(fixture& f, int64_t prev_units, int64_t date_units)
{
  f.port.messages.clear();
  ossia::exec_state_facade fac{&f.st};
  ossia::token_request tk{
      ossia::time_value{prev_units},
      ossia::time_value{date_units},
      ossia::time_value{100000},
      ossia::time_value{0},
      date_units >= prev_units ? 1. : -1.,
      ossia::time_signature{4, 4},
      120.};
  tk.musical_start_position = prev_units / 1000.;
  tk.musical_end_position = date_units / 1000.;
  tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
  tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
  static_cast<ossia::graph_node&>(f.node).begin_execution();
  static_cast<ossia::graph_node&>(f.node).run(tk, fac);
}
}

TEST_CASE(
    "patternist: out and back over a real grid returns to the same step",
    "[midi][pattern]")
{
  // Pattern length 3 does not divide the 16 sixteenths of a 4/4 bar, so any
  // bookkeeping that counts per-bar rather than per-crossing drifts.
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Rest}),
       lane(37, {Note::Rest, Note::Note, Note::Rest}),
       lane(38, {Note::Rest, Note::Rest, Note::Note})},
      3);
  f.node.patterns[0].division = 16;

  SECTION("turnaround exactly on a grid point")
  {
    // Forward 0 -> 6 quarters in ticks of 0.6, back the same way. 6.0 sits on
    // the sixteenth grid: the forward pass leaves it to the next tick, and so
    // does the backward pass, which turned before it was reached.
    for(int i = 0; i < 10; i++)
      musical_tick(f, i * 600, (i + 1) * 600);
    const int after_forward = f.node.current;
    // 24 crossings from 0 included to 6.0 excluded
    CHECK(after_forward == 24 % 3);

    for(int i = 10; i > 0; i--)
      musical_tick(f, i * 600, (i - 1) * 600);
    // As below: step 0 plays, step 1 is next
    CHECK(f.node.current == 1);
    musical_tick(f, 0, 100);
    CHECK(f.node.current == 1);
    musical_tick(f, 100, 300);
    CHECK(f.node.current == 2);
  }

  SECTION("turnaround off the grid")
  {
    // Forward 0 -> 6.1 quarters: 25 crossings (0 through 6.0). Back down to 0:
    // 24 crossings (6.0 through 0.25; 0 was crossed on the way out and is
    // never uncrossed). Net one step forward, which is where a playhead
    // standing at 0 belongs: step 0 already played, step 1 next.
    for(int i = 0; i < 10; i++)
      musical_tick(f, i * 610, (i + 1) * 610);
    CHECK(f.node.current == 25 % 3);

    for(int i = 10; i > 0; i--)
      musical_tick(f, i * 610, (i - 1) * 610);
    CHECK(f.node.current == 1);
  }
}

TEST_CASE(
    "patternist: a rewinding stop stamps its releases inside the tick",
    "[midi][pattern]")
{
  // A note is playing; the interval stops while the timeline rewinds, with a
  // tick offset. The note-off must carry a timestamp inside the tick's window:
  // a negative one is dropped by every consumer that windows on
  // [tick_start; tick_start + frames[, and the note hangs forever.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  REQUIRE(s0[0].status == note_on);

  f.port.messages.clear();
  ossia::exec_state_facade fac{&f.st};
  ossia::token_request tk{
      ossia::time_value{100},
      ossia::time_value{0},
      ossia::time_value{100000},
      ossia::time_value{50},
      -1.,
      ossia::time_signature{4, 4},
      120.};
  tk.end_discontinuous = true;
  static_cast<ossia::graph_node&>(f.node).begin_execution();
  static_cast<ossia::graph_node&>(f.node).run(tk, fac);

  // The span plays, then what it leaves is released on its last sample.
  int sounding = 1;
  for(const auto& m : f.port.messages)
  {
    const auto d = decode(m);
    CHECK(d.note == 36);
    CHECK(d.timestamp >= 50);
    CHECK(d.timestamp < 150);
    sounding += d.status == note_on ? 1 : -1;
  }
  CHECK(sounding == 0);
  const auto off = decode(f.port.messages.back());
  CHECK(off.status == note_off);
  CHECK(off.timestamp == 149);
}

TEST_CASE(
    "patternist: a pattern switch waits for the quantization point", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note})}, 1);
  const int p1 = f.add({lane(38, {Note::Note})}, 1);
  f.node.switch_rate = 1.; // one bar

  const auto struck = [&] {
    std::vector<int> notes;
    for(const auto& m : f.port.messages)
      if(const auto d = decode(m); d.status == note_on)
        notes.push_back(d.note);
    return notes;
  };

  musical_tick(f, 0, 1000);
  f.node.request_pattern(p1);

  // The rest of the bar keeps running the pattern that was playing.
  for(int q = 1; q < 4; q++)
  {
    musical_tick(f, q * 1000, (q + 1) * 1000);
    const auto notes = struck();
    REQUIRE(!notes.empty());
    for(int n : notes)
      CHECK(n == 36);
  }

  // The bar line at four quarters falls in this tick.
  musical_tick(f, 4000, 5000);
  const auto notes = struck();
  REQUIRE(!notes.empty());
  for(int n : notes)
    CHECK(n == 38);
}

TEST_CASE(
    "patternist: a switch releases what the previous pattern held", "[midi][pattern]")
{
  // The new pattern has no lane for 36, so nothing in it would ever release it.
  fixture f;
  f.set({lane(36, {Note::Note})}, 1);
  const int p1 = f.add({lane(38, {Note::Note})}, 1);
  f.node.switch_rate = 0.; // free: as soon as the tick starts

  musical_tick(f, 0, 1000);
  REQUIRE(f.node.in_flight[36] > 0);

  f.node.request_pattern(p1);
  musical_tick(f, 1000, 2000);

  bool released = false;
  for(const auto& m : f.port.messages)
    if(const auto d = decode(m); d.status == note_off && d.note == 36)
      released = true;
  CHECK(released);
  CHECK(f.node.in_flight[36] == 0);
  CHECK(f.node.current_pattern == p1);
}

TEST_CASE("patternist: a switch still happens without a tempo map", "[midi][pattern]")
{
  // A score with no tempo never advances musical time, so there is no bar line
  // to quantize against. The switch has to fall back to the start of the tick
  // rather than wait for a grid that will never arrive.
  fixture f;
  f.set({lane(36, {Note::Note})}, 1);
  const int p1 = f.add({lane(38, {Note::Note})}, 1);
  f.node.switch_rate = 1.; // one bar, and no bar will ever come

  auto before = f.step();
  REQUIRE(before.size() == 1);
  CHECK(before[0].note == 36);

  f.node.request_pattern(p1);

  auto after = f.step();
  REQUIRE(!after.empty());
  bool struck_new = false;
  for(const auto& m : after)
    if(m.status == note_on && m.note == 38)
      struck_new = true;
  CHECK(struck_new);
  CHECK(f.node.current_pattern == p1);
}

TEST_CASE(
    "patternist: a muted lane plays nothing and releases what it held",
    "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Note}), lane(38, {Note::Note, Note::Note})}, 2);

  auto s0 = f.step();
  CHECK(s0.size() == 2);

  f.node.patterns[0].lanes[0].mute = true;
  auto s1 = f.step();
  // 36 is released and not played again, 38 is restarted.
  int on36 = 0, off36 = 0, on38 = 0;
  for(auto& m : s1)
  {
    on36 += m.note == 36 && m.status == note_on;
    off36 += m.note == 36 && m.status == note_off;
    on38 += m.note == 38 && m.status == note_on;
  }
  CHECK(on36 == 0);
  CHECK(off36 == 1);
  CHECK(on38 == 1);
}

TEST_CASE("patternist: a soloed lane silences the others", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note}), lane(38, {Note::Note}), lane(42, {Note::Note})}, 1);
  f.node.patterns[0].lanes[1].solo = true;

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].status == note_on);
  CHECK(s0[0].note == 38);
}

TEST_CASE("patternist: a muted accent lane writes no accent", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note}), lane(255, {Note::Note})}, 1);
  f.node.patterns[0].lanes[1].mute = true;
  auto& accent = *f.node.accent_out.target<ossia::value_port>();
  accent.get_data().clear();

  f.step();
  REQUIRE(!accent.get_data().empty());
  CHECK(ossia::convert<float>(accent.get_data().back().value) == 0.f);
}

namespace
{
std::vector<decoded> sent(fixture& f)
{
  std::vector<decoded> out;
  for(const auto& m : f.port.messages)
    out.push_back(decode(m));
  return out;
}

std::vector<decoded> ons(const std::vector<decoded>& msgs)
{
  std::vector<decoded> out;
  for(const auto& m : msgs)
    if(m.status == note_on)
      out.push_back(m);
  return out;
}

//! Gives every lane its parameters, so that they can be set by step.
void with_params(fixture& f)
{
  for(auto& l : f.node.patterns[0].lanes)
    l.params.resize(l.pattern.size());
}
}

TEST_CASE("patternist: a step with no chance never plays", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Note})}, 2);
  with_params(f);
  f.node.patterns[0].lanes[0].params[1].chance = 0.f;

  CHECK(ons(f.step()).size() == 1);
  // The note of step 0 is released and nothing is struck.
  auto s1 = f.step();
  CHECK(ons(s1).empty());
  REQUIRE(s1.size() == 1);
  CHECK(s1[0].status == note_off);
}

TEST_CASE("patternist: density scales every chance", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note})}, 1);
  f.node.density = 0.f;
  for(int i = 0; i < 8; i++)
    CHECK(ons(f.step()).empty());

  f.node.density = 1.f;
  CHECK(ons(f.step()).size() == 1);
}

TEST_CASE("patternist: conditions count the lane's passes", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note})}, 1);
  with_params(f);
  auto& p = f.node.patterns[0].lanes[0].params[0];

  SECTION("first")
  {
    p.condition = Condition::First;
    CHECK(ons(f.step()).size() == 1);
    for(int i = 0; i < 4; i++)
      CHECK(ons(f.step()).empty());
  }
  SECTION("not first")
  {
    p.condition = Condition::NotFirst;
    CHECK(ons(f.step()).empty());
    CHECK(ons(f.step()).size() == 1);
  }
  SECTION("2 of 3")
  {
    p.condition = Condition::Cycle;
    p.cycleA = 2;
    p.cycleB = 3;
    std::vector<int> played;
    for(int i = 0; i < 9; i++)
      played.push_back(int(ons(f.step()).size()));
    CHECK(played == std::vector<int>{0, 1, 0, 0, 1, 0, 0, 1, 0});
  }
  SECTION("fill")
  {
    p.condition = Condition::Fill;
    CHECK(ons(f.step()).empty());
    f.node.fill = true;
    CHECK(ons(f.step()).size() == 1);
    p.condition = Condition::NotFill;
    CHECK(ons(f.step()).empty());
  }
}

TEST_CASE("patternist: velocity and pitch come from the step and the lane", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest})}, 2);
  with_params(f);
  auto& l = f.node.patterns[0].lanes[0];
  l.velocity = 0.5f;
  l.params[0].velocity = 0.5f;
  l.params[0].pitch = 2;
  f.node.velocity_scale = 1.f;

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].note == 38);
  CHECK(
      cmidi2_ump_get_midi2_note_velocity(f.port.messages[0].data)
      == libremidi::from_midi1::note_on(0, 38, 32).data[1] >> 16);

  // The release is for the note that was struck.
  auto s1 = f.step();
  REQUIRE(s1.size() == 1);
  CHECK(s1[0].status == note_off);
  CHECK(s1[0].note == 38);
}

TEST_CASE("patternist: velocity and pitch vary within the step's range", "[midi][pattern]")
{
  fixture f;
  f.set({lane(60, {Note::Note})}, 1);
  with_params(f);
  auto& l = f.node.patterns[0].lanes[0];
  l.velocity = 1.f;
  l.params[0].velocity = 0.5f;
  l.params[0].velocityRandom = 0.25f;
  l.params[0].pitchRandom = 2;
  f.node.velocity_scale = 1.f;

  std::set<int> notes, velocities;
  for(int i = 0; i < 64; i++)
  {
    f.step();
    for(const auto& m : f.port.messages)
    {
      if(cmidi2_ump_get_status_code(m.data) != note_on)
        continue;
      notes.insert(cmidi2_ump_get_midi2_note_note(m.data));
      velocities.insert(cmidi2_ump_get_midi2_note_velocity(m.data));
    }
  }
  CHECK(notes.size() > 1);
  CHECK(*notes.begin() >= 58);
  CHECK(*notes.rbegin() <= 62);
  CHECK(velocities.size() > 1);
  // 0.25 to 0.75 of 127, in 16 bits.
  const auto v16 = [](int v) {
    return int(libremidi::from_midi1::note_on(0, 60, v).data[1] >> 16);
  };
  CHECK(*velocities.begin() >= v16(31));
  CHECK(*velocities.rbegin() <= v16(96));
}

TEST_CASE("patternist: ratchets, gates and offsets are timed in the step", "[midi][pattern]")
{
  // One quarter per tick, 1000 samples: a sixteenth step is 250 samples.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest})}, 4);
  with_params(f);
  auto& p = f.node.patterns[0].lanes[0].params[0];

  SECTION("ratchet")
  {
    p.ratchet = 4;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 4);
    CHECK(on[0].timestamp == 0);
    CHECK(std::abs(on[1].timestamp - 62) <= 1);
    CHECK(std::abs(on[2].timestamp - 125) <= 1);
    CHECK(std::abs(on[3].timestamp - 187) <= 1);
    // Each one released before the next.
    int offs = 0;
    for(auto& m : sent(f))
      offs += m.status == note_off;
    CHECK(offs == 4);
  }
  SECTION("the Ratchet input multiplies every step's")
  {
    p.ratchet = 2;
    f.node.ratchet_scale = 3;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 6);
    CHECK(std::abs(on[1].timestamp - 42) <= 1);
  }
  SECTION("a fractional Ratchet input cuts the last gap short")
  {
    f.node.ratchet_scale = 1.5f;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 2);
    CHECK(std::abs(on[1].timestamp - 167) <= 1);
  }
  SECTION("pace bends the spacing")
  {
    p.ratchet = 4;
    p.pace = 1.f;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 4);
    // (k / 4) ^ 0.25: wide first, then tighter and tighter.
    CHECK(std::abs(on[1].timestamp - 177) <= 1);
    CHECK(std::abs(on[2].timestamp - 210) <= 1);
    CHECK(std::abs(on[3].timestamp - 233) <= 1);

    // The Pace input adds to it: back to even spacing.
    f.node.pace_offset = -1.f;
    musical_tick(f, 1000, 2000);
    const auto even = ons(sent(f));
    REQUIRE(even.size() == 4);
    CHECK(std::abs(even[1].timestamp - even[0].timestamp - 62) <= 1);
  }
  SECTION("a repeat time, in seconds, for the steps that ratchet")
  {
    p.ratchet = 2;
    // 50 ms at 120 BPM is a tenth of a quarter: 100 samples here.
    f.node.repeat_time_value = {0.05f, 0.f};
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 3);
    CHECK(std::abs(on[1].timestamp - 100) <= 1);
    CHECK(std::abs(on[2].timestamp - 200) <= 1);
  }
  SECTION("a synced repeat time leaves the steps that do not ratchet alone")
  {
    f.node.repeat_time_value = {1.f / 32.f, 1.f};
    musical_tick(f, 0, 1000);
    CHECK(ons(sent(f)).size() == 1);

    p.ratchet = 2;
    musical_tick(f, 1000, 2000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 2);
    CHECK(std::abs(on[1].timestamp - on[0].timestamp - 125) <= 1);
  }
  SECTION("multiplied ratchets are capped")
  {
    p.ratchet = 8;
    f.node.ratchet_scale = 8;
    musical_tick(f, 0, 1000);
    CHECK(ons(sent(f)).size() == pattern_node::max_ratchet);
  }
  SECTION("ratchet on a tied step")
  {
    auto& l = f.node.patterns[0].lanes[0];
    l.pattern = {Note::Note, Note::Legato, Note::Rest, Note::Rest};
    l.params[1].ratchet = 3;
    musical_tick(f, 0, 1000);
    const auto msgs = sent(f);
    std::vector<int64_t> on, off;
    for(auto& m : msgs)
      (m.status == note_on ? on : off).push_back(m.timestamp);
    // The tie carries the first hit, the other two strike again.
    REQUIRE(on.size() == 3);
    CHECK(on[0] == 0);
    CHECK(std::abs(on[1] - 333) <= 1);
    CHECK(std::abs(on[2] - 417) <= 1);
    REQUIRE(off.size() == 3);
    CHECK(std::abs(off[0] - 333) <= 1);
    CHECK(std::abs(off[1] - 417) <= 1);
    CHECK(std::abs(off[2] - 500) <= 1);
  }
  SECTION("a gate ends a tied note")
  {
    auto& l = f.node.patterns[0].lanes[0];
    l.pattern = {Note::Note, Note::Legato, Note::Rest, Note::Rest};
    l.params[1].gate = 0.5f;
    musical_tick(f, 0, 1000);
    const auto msgs = sent(f);
    std::vector<int64_t> on, off;
    for(auto& m : msgs)
      (m.status == note_on ? on : off).push_back(m.timestamp);
    REQUIRE(on.size() == 1);
    REQUIRE(off.size() == 1);
    CHECK(std::abs(off[0] - 375) <= 1);
  }
    SECTION("ratchet on a tied step that changes pitch")
  {
    auto& l = f.node.patterns[0].lanes[0];
    l.pattern = {Note::Note, Note::Legato, Note::Rest, Note::Rest};
    l.params[1].ratchet = 2;
    l.params[1].pitch = 3;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 3);
    CHECK(on[1].timestamp == 250);
    CHECK(on[1].note == 39);
    CHECK(on[2].timestamp == 375);
  }
  SECTION("gate")
  {
    p.gate = 0.5f;
    musical_tick(f, 0, 1000);
    const auto msgs = sent(f);
    REQUIRE(msgs.size() == 2);
    CHECK(msgs[0].status == note_on);
    CHECK(msgs[0].timestamp == 0);
    CHECK(msgs[1].status == note_off);
    CHECK(std::abs(msgs[1].timestamp - 125) <= 1);
  }
  SECTION("late")
  {
    p.offset = 0.5f;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 1);
    CHECK(std::abs(on[0].timestamp - 125) <= 1);
  }
  SECTION("late, across a tick boundary")
  {
    p.offset = 0.5f;
    musical_tick(f, 0, 100);
    CHECK(ons(sent(f)).empty());
    musical_tick(f, 100, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 1);
    CHECK(std::abs(on[0].timestamp - 25) <= 1);
  }
  SECTION("early")
  {
    auto& l = f.node.patterns[0].lanes[0];
    l.pattern = {Note::Rest, Note::Note, Note::Rest, Note::Rest};
    l.params[1].offset = -0.5f;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 1);
    CHECK(std::abs(on[0].timestamp - 125) <= 1);
  }
  SECTION("swing")
  {
    auto& l = f.node.patterns[0].lanes[0];
    l.pattern = {Note::Note, Note::Note, Note::Rest, Note::Rest};
    f.node.swing = 1.f;
    musical_tick(f, 0, 1000);
    const auto on = ons(sent(f));
    REQUIRE(on.size() == 2);
    CHECK(on[0].timestamp == 0);
    CHECK(std::abs(on[1].timestamp - 375) <= 1);
  }
}

TEST_CASE("patternist: a tie with its own pitch strikes with a pitch drawn by each hit", "[midi][pattern]")
{
  fixture f;
  f.set({lane(38, {Note::Note, Note::Legato, Note::Legato, Note::Legato})}, 4);
  auto& l = f.node.patterns[0].lanes[0];
  l.randomPerHit = Lane::PitchPerHit;
  l.params.resize(4);
  const auto struck = [&] {
    musical_tick(f, 0, 1000);
    std::vector<std::pair<int, int64_t>> res;
    for(auto& m : ons(sent(f)))
      res.emplace_back(m.note, m.timestamp);
    return res;
  };
  using list = std::vector<std::pair<int, int64_t>>;

  SECTION("its pitch")
  {
    l.params[1].pitch = 17;
    CHECK(struck() == list{{38, 0}, {55, 250}, {38, 500}});
  }
  SECTION("held by the ties of the same pitch")
  {
    l.params[1].pitch = l.params[2].pitch = l.params[3].pitch = 17;
    CHECK(struck() == list{{38, 0}, {55, 250}});
  }
  SECTION("the ties without a pitch of their own keep the one that was drawn")
  {
    for(auto& p : l.params)
      p.pitchRandom = 12;
    CHECK(struck().size() == 1);
  }
  SECTION("a ratchet does not count as another pitch")
  {
    l.params[0].ratchet = 2;
    l.params[0].pitchRandom = 12;
    const auto on = struck();
    REQUIRE(on.size() == 2);
    CHECK(on[1].second == 125);
  }
}

TEST_CASE("patternist: lanes with their own length and division", "[midi][pattern]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Note, Note::Note, Note::Note}),
       lane(38, {Note::Note, Note::Rest, Note::Rest, Note::Rest})},
      4);

  SECTION("division")
  {
    // Eighths against sixteenths: two steps per quarter.
    f.node.patterns[0].lanes[1].division = 8;
    f.node.patterns[0].lanes[1].pattern = {Note::Note, Note::Note};
    f.node.patterns[0].lanes[1].length = 2;
    musical_tick(f, 0, 1000);
    std::vector<int64_t> at38;
    for(auto& m : ons(sent(f)))
      if(m.note == 38)
        at38.push_back(m.timestamp);
    CHECK(at38 == std::vector<int64_t>{0, 500});
  }
  SECTION("length")
  {
    // A three-step lane over a four-step pattern: 38 again on step 3.
    f.node.patterns[0].lanes[1].length = 3;
    musical_tick(f, 0, 1000);
    std::vector<int64_t> at38;
    for(auto& m : ons(sent(f)))
      if(m.note == 38)
        at38.push_back(m.timestamp);
    CHECK(at38 == std::vector<int64_t>{0, 750});
  }
}

namespace
{
int velocity7(const libremidi::ump& u)
{
  // The node converts from MIDI 1: back to 7 bits.
  return int(cmidi2_ump_get_midi2_note_velocity(u.data) >> 9);
}

std::vector<std::pair<int64_t, float>> values(ossia::value_outlet& out)
{
  std::vector<std::pair<int64_t, float>> res;
  for(const auto& v : out.target<ossia::value_port>()->get_data())
    res.emplace_back(v.timestamp, ossia::convert<float>(v.value));
  return res;
}
}

TEST_CASE("patternist: an accent raises the notes of its step", "[midi][pattern]")
{
  fixture f;
  // The accent lane after the note lane: it still applies on the same step.
  f.set({lane(36, {Note::Note, Note::Note}), lane(accentLane, {Note::Note, Note::Rest})}, 2);
  with_params(f);
  auto& l = f.node.patterns[0].lanes[0];
  l.velocity = 0.5f;
  l.params[0].velocity = l.params[1].velocity = 0.5f;
  auto& a = f.node.patterns[0].lanes[1];
  a.velocity = 1.f;
  a.params[0].velocity = 0.5f;

  f.step();
  std::vector<int> v;
  for(auto& m : f.port.messages)
    if(decode(m).status == note_on)
      v.push_back(velocity7(m));
  f.step();
  for(auto& m : f.port.messages)
    if(decode(m).status == note_on)
      v.push_back(velocity7(m));
  REQUIRE(v.size() == 2);
  // Half way from 0.5 to the top, then scaled by the lane: 0.75 * 0.5.
  CHECK(v[0] == 48);
  CHECK(v[1] == 32);
  CHECK(values(f.node.accent_out).back().second == 0.f);
}

TEST_CASE("patternist: what an accent lane acts on", "[midi][pattern]")
{
  fixture f;
  const auto struck = [&] {
    std::vector<std::pair<int64_t, int>> res;
    for(auto& m : f.port.messages)
      if(decode(m).status == note_on)
        res.emplace_back(m.timestamp, velocity7(m));
    return res;
  };

  SECTION("the steps of a slower accent lane cover several notes")
  {
    f.set(
        {lane(36, {Note::Note, Note::Note, Note::Note, Note::Note}),
         lane(accentLane, {Note::Note, Note::Rest})},
        4);
    with_params(f);
    f.node.patterns[0].lanes[1].division = 8;
    f.node.patterns[0].lanes[0].velocity = 1.f;
    for(auto& p : f.node.patterns[0].lanes[0].params)
      p.velocity = 0.5f;
    f.node.patterns[0].lanes[1].velocity = 1.f;
    musical_tick(f, 0, 1000);
    const auto s = struck();
    REQUIRE(s.size() == 4);
    CHECK(s[0].second == 127);
    CHECK(s[1].second == 127);
    CHECK(s[2].second == 64);
    CHECK(s[3].second == 64);
  }
  SECTION("a note scheduled early finds the accent of its own step")
  {
    f.set(
        {lane(36, {Note::Rest, Note::Note, Note::Rest, Note::Rest}),
         lane(accentLane, {Note::Rest, Note::Note, Note::Rest, Note::Rest})},
        4);
    with_params(f);
    f.node.patterns[0].lanes[0].params[1].offset = -0.25f;
    f.node.patterns[0].lanes[0].velocity = 1.f;
    f.node.patterns[0].lanes[1].velocity = 1.f;
    musical_tick(f, 0, 1000);
    const auto s = struck();
    REQUIRE(s.size() == 1);
    CHECK(std::abs(s[0].first - 187) <= 1);
    CHECK(s[0].second == 127);
  }
  SECTION("its outlet carries the amount, back to 0 when its gate ends")
  {
    f.set(
        {lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest}),
         lane(accentLane, {Note::Note, Note::Rest, Note::Rest, Note::Rest})},
        4);
    with_params(f);
    auto& a = f.node.patterns[0].lanes[1];
    a.velocity = 1.f;
    a.params[0].velocity = 0.5f;
    a.params[0].gate = 0.5f;
    f.node.accent_out.target<ossia::value_port>()->get_data().clear();
    musical_tick(f, 0, 1000);
    const auto v = values(f.node.accent_out);
    REQUIRE(v.size() >= 2);
    CHECK(v[0].first == 0);
    CHECK(v[0].second == 0.5f);
    CHECK(std::abs(v[1].first - 125) <= 1);
    CHECK(v[1].second == 0.f);
  }
  SECTION("a note lane's solo leaves the accents on")
  {
    f.set({lane(36, {Note::Note}), lane(accentLane, {Note::Note})}, 1);
    f.node.patterns[0].lanes[0].solo = true;
    f.node.patterns[0].lanes[0].velocity = 1.f;
    f.node.patterns[0].lanes[1].velocity = 1.f;
    musical_tick(f, 0, 250);
    const auto s = struck();
    REQUIRE(s.size() == 1);
    CHECK(s[0].second == 127);
  }
}

TEST_CASE("patternist: a slide glides into the next step", "[midi][pattern]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Note, Note::Rest, Note::Rest}),
       lane(slideLane, {Note::Note, Note::Rest, Note::Rest, Note::Rest})},
      4);
  with_params(f);
  auto& l = f.node.patterns[0].lanes[0];

  SECTION("to another note: struck before the held one is released")
  {
    l.params[1].pitch = 7;
    musical_tick(f, 0, 1000);
    const auto s = sent(f);
    REQUIRE(s.size() == 4);
    CHECK((s[0].status == note_on && s[0].note == 36 && s[0].timestamp == 0));
    CHECK((s[1].status == note_on && s[1].note == 43 && s[1].timestamp == 250));
    CHECK((s[2].status == note_off && s[2].note == 36 && s[2].timestamp == 250));
    CHECK((s[3].status == note_off && s[3].note == 43 && s[3].timestamp == 500));
  }
  SECTION("to the same note: it carries on")
  {
    musical_tick(f, 0, 1000);
    const auto s = sent(f);
    REQUIRE(s.size() == 2);
    CHECK((s[0].status == note_on && s[0].timestamp == 0));
    CHECK((s[1].status == note_off && s[1].timestamp == 500));
  }
  SECTION("past a short gate, and from the last hit of a ratchet")
  {
    l.params[0].gate = 0.5f;
    l.params[0].ratchet = 2;
    l.params[1].pitch = 7;
    musical_tick(f, 0, 1000);
    const auto s = sent(f);
    // 36 at 0, off at 62; 36 at 125 held, 43 at 250, then 36 off, 43 off.
    REQUIRE(s.size() == 6);
    CHECK((s[2].status == note_on && s[2].note == 36 && s[2].timestamp == 125));
    CHECK((s[3].status == note_on && s[3].note == 43 && s[3].timestamp == 250));
    CHECK((s[4].status == note_off && s[4].note == 36 && s[4].timestamp == 250));
  }
  SECTION("without a slide the gate still ends the note")
  {
    f.node.patterns[0].lanes[1].pattern[0] = Note::Rest;
    l.params[0].gate = 0.5f;
    musical_tick(f, 0, 1000);
    const auto s = sent(f);
    REQUIRE(s.size() == 4);
    CHECK((s[1].status == note_off && s[1].timestamp == 125));
  }
  SECTION("its outlet changes once the note it glides into is struck")
  {
    auto& port = *f.node.slide_out.target<ossia::value_port>();
    port.get_data().clear();
    l.params[1].pitch = 7;
    f.node.patterns[0].lanes[1].params[0].gate = 0.25f;
    musical_tick(f, 0, 1000);
    const auto v = values(f.node.slide_out);
    REQUIRE(v.size() == 4);
    CHECK(v[0] == std::pair<int64_t, float>{0, 0.25f});
    CHECK(v[1] == std::pair<int64_t, float>{250, 0.f});
  }
}

TEST_CASE("patternist: accents and slides leave no note stuck", "[midi][pattern]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Legato, Note::Note, Note::Rest, Note::Note, Note::Note,
                 Note::Legato, Note::Note}),
       lane(38, {Note::Rest, Note::Note, Note::Note, Note::Note, Note::Rest, Note::Legato,
                 Note::Note, Note::Rest}),
       lane(slideLane, {Note::Note, Note::Rest, Note::Note, Note::Note, Note::Rest,
                        Note::Note, Note::Note, Note::Rest}),
       lane(accentLane, {Note::Note, Note::Rest, Note::Rest, Note::Note, Note::Note,
                         Note::Rest, Note::Note, Note::Rest})},
      8);
  with_params(f);
  for(auto& l : f.node.patterns[0].lanes)
    for(int k = 0; k < 8; k++)
    {
      auto& p = l.params[k];
      p.chance = 0.6f;
      p.ratchet = uint8_t(1 + k % 3);
      p.gate = 0.3f + 0.1f * k;
      p.offset = (k % 4 - 1.5f) * 0.2f;
      p.pitch = int8_t(k % 5);
      p.pitchRandom = uint8_t(k % 2) * 3;
    }
  f.node.patterns[0].lanes[2].division = 8;

  std::array<int, 128> balance{};
  for(int i = 0; i < 400; i++)
  {
    musical_tick(f, i * 333, (i + 1) * 333);
    for(auto& m : sent(f))
      balance[m.note] += m.status == note_on ? 1 : m.status == note_off ? -1 : 0;
    for(int n = 0; n < 128; n++)
    {
      REQUIRE(balance[n] >= 0);
      REQUIRE(balance[n] <= 1);
    }
  }
  f.node.all_notes_off();
  musical_tick(f, 400 * 333, 400 * 333 + 1);
  for(auto& m : sent(f))
    balance[m.note] += m.status == note_on ? 1 : m.status == note_off ? -1 : 0;
  for(int n = 0; n < 128; n++)
    CHECK(balance[n] == 0);
}

TEST_CASE("patternist: a gate random moves the release", "[midi][pattern]")
{
  fixture f;
  f.set({lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest})}, 4);
  with_params(f);
  auto& l = f.node.patterns[0].lanes[0];
  l.params[0].gate = 0.5f;
  l.params[0].gateRandom = 0.25f;
  l.params[0].ratchet = 2;

  const auto releases = [&] {
    std::vector<int64_t> res;
    for(auto& m : sent(f))
      if(m.status == note_off)
        res.push_back(m.timestamp);
    return res;
  };

  SECTION("by one amount for the whole note")
  {
    std::set<int64_t> seen;
    for(int i = 0; i < 40; i++)
    {
      musical_tick(f, i * 1000, (i + 1) * 1000);
      const auto r = releases();
      REQUIRE(r.size() == 2);
      // Each hit's gap is 125 samples: 0.25 - 0.75 of it.
      CHECK(r[0] >= 30);
      CHECK(r[0] <= 94 + 1);
      CHECK(std::abs((r[1] - 125) - r[0]) <= 1);
      seen.insert(r[0]);
    }
    CHECK(seen.size() > 5);
  }
  SECTION("or by each hit for itself")
  {
    l.randomPerHit = Lane::GatePerHit;
    int differ = 0;
    for(int i = 0; i < 40; i++)
    {
      musical_tick(f, i * 1000, (i + 1) * 1000);
      const auto r = releases();
      REQUIRE(r.size() == 2);
      differ += std::abs((r[1] - 125) - r[0]) > 1;
    }
    CHECK(differ > 10);
  }
}

TEST_CASE("patternist: what a lane holds follows it when lanes move", "[midi][pattern]")
{
  fixture f;
  const Lane tied = lane(36, {Note::Note, Note::Legato, Note::Legato, Note::Legato});
  const Lane silent = lane(38, {Note::Rest, Note::Rest, Note::Rest, Note::Rest});
  f.set({tied, silent}, 4);

  auto s0 = f.step();
  REQUIRE(s0.size() == 1);
  CHECK(s0[0].status == note_on);
  CHECK(s0[0].note == 36);

  const auto replace = [&](std::vector<Lane> lanes) {
    std::vector<Pattern> list = f.node.patterns;
    list[0].lanes = std::move(lanes);
    f.node.replace_patterns(list);
  };

  // Moved under the other lane: the tie holds its note, nothing is struck
  // again and nothing is cut.
  replace({silent, tied});
  CHECK(f.step().empty());

  // A lane added above both, in the middle of the pattern: it is on the
  // step the others are on.
  const Lane added = lane(40, {Note::Note, Note::Rest, Note::Rest, Note::Note});
  replace({added, silent, tied});
  CHECK(f.step().empty());
  auto s3 = f.step();
  REQUIRE(s3.size() == 1);
  CHECK(s3[0].status == note_on);
  CHECK(s3[0].note == 40);

}

TEST_CASE("patternist: a lane removed among others ends its note alone", "[midi][pattern]")
{
  fixture f;
  const Lane tied = lane(36, {Note::Note, Note::Legato, Note::Legato, Note::Legato});
  const Lane other = lane(40, {Note::Note, Note::Rest, Note::Rest, Note::Note});
  const Lane silent = lane(38, {Note::Rest, Note::Rest, Note::Rest, Note::Rest});
  f.set({tied, other, silent}, 4);
  auto t0 = f.step();
  REQUIRE(t0.size() == 2);

  std::vector<Pattern> list = f.node.patterns;
  list[0].lanes = {other, silent};
  f.node.replace_patterns(list);
  auto t1 = f.step();
  std::multiset<std::pair<int, int>> got;
  for(const auto& m : t1)
    got.insert({m.status, m.note});
  CHECK(got == std::multiset<std::pair<int, int>>{{note_off, 36}, {note_off, 40}});
  CHECK(f.step().empty());
  auto t3 = f.step();
  REQUIRE(t3.size() == 1);
  CHECK(t3[0].status == note_on);
  CHECK(t3[0].note == 40);
}

TEST_CASE("patternist: at any speed, notes end and steps are where they should", "[midi][pattern][speed]")
{
  constexpr double quarter = 6000.;
  constexpr double all[]{0.,    1.,  1.,   -1.,  -1.,   0.5,     -0.5,  0.001, 5.,
                         -5.,   20., -20., 200., -200., 1000.,   -1000., 1.,   -1.};
  for(unsigned seed = 0; seed < 200; seed++)
  {
    CAPTURE(seed);
    std::mt19937 rng{seed};
    fixture f;
    const auto patterns = [](fixture& f) {
      f.set(
          {lane(36, {Note::Note, Note::Rest, Note::Note, Note::Legato}),
           lane(38, {Note::Rest, Note::Note, Note::Note})},
          4);
      f.node.patterns[0].lanes[1].length = 3;
      f.node.patterns[0].lanes[1].division = 7;
    };
    patterns(f);
    const int size = std::array{32, 64, 512, 2048}[seed % 4];
    ossia::flat_map<int, int> held;
    double date = 0.;
    const auto play = [&](fixture& f, double& date, double speed) {
      const auto from = int64_t(date);
      date = std::max(0., date + std::floor(speed * size));
      const auto to = int64_t(date);
      ossia::token_request tk{
          ossia::time_value{from}, ossia::time_value{to}, ossia::time_value{1 << 30},
          ossia::time_value{0},    speed, ossia::time_signature{4, 4}, 120.};
      tk.start_sample = 0;
      tk.length_sample = size;
      tk.musical_start_position = from / quarter;
      tk.musical_end_position = to / quarter;
      tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
      tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
      f.port.messages.clear();
      static_cast<ossia::graph_node&>(f.node).begin_execution();
      static_cast<ossia::graph_node&>(f.node).run(
          tk, ossia::exec_state_facade{&f.st});
      std::vector<decoded> out;
      for(const auto& m : f.port.messages)
        out.push_back(decode(m));
      return out;
    };
    double speed = 1.;
    for(int i = 0; i < 300; i++)
    {
      if(rng() % 5 == 0)
        speed = all[rng() % std::size(all)];
      int64_t last = 0;
      for(const auto& m : play(f, date, speed))
      {
        REQUIRE(m.timestamp >= last);
        REQUIRE(m.timestamp < size);
        last = m.timestamp;
        auto& n = held[m.note];
        n = m.status == note_on ? n + 1 : 0;
        REQUIRE(n <= 1);
      }
    }
    while(date > 200 * quarter)
      play(f, date, -20.);
    for(int n = 0; n < 4 * quarter; n += size)
      play(f, date, 1.);

    fixture there;
    patterns(there);
    there.node.transport();
    double other = date;
    for(int n = 0; n < 2 * quarter; n += size)
    {
      play(f, date, 1.);
      play(there, other, 1.);
    }
    for(int n = 0; n < 8 * quarter; n += size)
    {
      const auto a = play(f, date, 1.);
      const auto b = play(there, other, 1.);
      REQUIRE(a.size() == b.size());
      for(std::size_t k = 0; k < a.size(); k++)
      {
        REQUIRE(a[k].note == b[k].note);
        REQUIRE(a[k].status == b[k].status);
        REQUIRE(a[k].timestamp == b[k].timestamp);
      }
    }
  }
}
