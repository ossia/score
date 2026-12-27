// Patternist under stress: the audio thread's real-time safety, notes that
// must never be left sounding, hostile documents and pastes, undo, and the cost
// of painting. The [.][measure] cases print numbers and the [.][shots] ones
// render images into $PATTERNIST_SHOTS; both run on demand only.

#include <Process/Style/GridStyle.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <score_test/Events.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/graphics/InfiniteScroller.hpp>
#include <score/graphics/widgets/QGraphicsNoteChooser.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>

#include <score/model/Skin.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QShortcut>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternController.hpp>
#include <Patternist/PatternMidiImport.hpp>
#include <Patternist/PatternEdit.hpp>
#include <Patternist/PatternEditor.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternNode.hpp>
#include <Patternist/PatternView.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <libremidi/writer.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/PatternTabs.hpp>
#include <score_test/Project.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <thread>
#include <vector>


// ---------------------------------------------------------------------------
// Heap allocation counter, armed only on the thread that asks for it.
namespace
{
thread_local bool g_counting = false;
thread_local long g_allocations = 0;

void* counted_alloc(std::size_t n)
{
  if(g_counting)
    ++g_allocations;
  return std::malloc(n ? n : 1);
}

struct alloc_scope
{
  alloc_scope()
  {
    g_allocations = 0;
    g_counting = true;
  }
  ~alloc_scope() { g_counting = false; }
  long count() const { return g_allocations; }
};
}

void* operator new(std::size_t n)
{
  if(void* p = counted_alloc(n))
    return p;
  throw std::bad_alloc{};
}
void* operator new[](std::size_t n)
{
  if(void* p = counted_alloc(n))
    return p;
  throw std::bad_alloc{};
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept
{
  return counted_alloc(n);
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept
{
  return counted_alloc(n);
}
void operator delete(void* p) noexcept
{
  std::free(p);
}
void operator delete[](void* p) noexcept
{
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
  std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
  std::free(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept
{
  std::free(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept
{
  std::free(p);
}

namespace
{
using namespace Patternist;

constexpr int note_on = CMIDI2_STATUS_NOTE_ON;
constexpr int note_off = CMIDI2_STATUS_NOTE_OFF;

struct decoded
{
  int status{};
  int note{};
  int64_t timestamp{};
};

Lane lane(uint8_t note, std::vector<Note> steps)
{
  Lane l{std::move(steps), note};
  l.params.resize(l.pattern.size());
  return l;
}

//! What a receiving synth hears: the notes sounding, a note-on of a sounding
//! note counted as a second voice.
struct synth
{
  std::map<int, int> voices;
  int double_ons{};
  int64_t ons{};
  int64_t offs{};

  void hear(const std::vector<decoded>& msgs)
  {
    for(auto& m : msgs)
    {
      if(m.status == note_on)
      {
        ons++;
        if(voices[m.note] > 0)
          double_ons++;
        voices[m.note]++;
      }
      else if(m.status == note_off)
      {
        offs++;
        if(voices[m.note] > 0)
          voices[m.note]--;
      }
    }
  }
  std::set<int> sounding() const
  {
    std::set<int> s;
    for(auto [n, c] : voices)
      if(c > 0)
        s.insert(n);
    return s;
  }
  int voice_count() const
  {
    int c = 0;
    for(auto [n, v] : voices)
      c += v;
    return c;
  }
};

struct fixture
{
  pattern_node node;
  ossia::execution_state st; // modelToSamplesRatio == 1
  ossia::midi_port& port{*node.out.target<ossia::midi_port>()};

  fixture()
  {
    node.channel = to_midi_channel(1);
    node.in_flight_channel = node.channel;
    port.messages.reserve(8192);
  }

  Pattern& set(std::vector<Lane> lanes, int length, int division = 16)
  {
    Pattern p;
    p.lanes = std::move(lanes);
    p.length = length;
    p.division = division;
    node.patterns = {std::move(p)};
    node.current_pattern = 0;
    return node.patterns[0];
  }

  std::vector<decoded> collect()
  {
    std::vector<decoded> out;
    for(const auto& m : port.messages)
      out.push_back(
          {cmidi2_ump_get_status_code(m.data), cmidi2_ump_get_midi2_note_note(m.data),
           m.timestamp});
    return out;
  }

  //! [prev; date[ in model units, 1000 per quarter, with its musical positions:
  //! the process starts `start` quarters into the document.
  ossia::token_request musical(int64_t prev, int64_t date, double start = 0.)
  {
    ossia::token_request tk{
        ossia::time_value{prev},
        ossia::time_value{date},
        ossia::time_value{100000000},
        ossia::time_value{0},
        date >= prev ? 1. : -1.,
        ossia::time_signature{4, 4},
        120.};
    tk.musical_start_position = start + prev / 1000.;
    tk.musical_end_position = start + date / 1000.;
    tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
    tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
    return tk;
  }

  void run(const ossia::token_request& tk)
  {
    port.messages.clear();
    ossia::exec_state_facade fac{&st};
    static_cast<ossia::graph_node&>(node).begin_execution();
    static_cast<ossia::graph_node&>(node).run(tk, fac);
  }

  std::vector<decoded> tick(int64_t prev, int64_t date)
  {
    run(musical(prev, date));
    return collect();
  }

  //! A tick without musical time: one step per tick, played at once.
  std::vector<decoded> untimed()
  {
    ossia::token_request tk{
        ossia::time_value{0},
        ossia::time_value{100},
        ossia::time_value{100000},
        ossia::time_value{0},
        1.,
        ossia::time_signature{4, 4},
        120.};
    run(tk);
    return collect();
  }

  std::vector<decoded> stop()
  {
    node.all_notes_off();
    run(ossia::token_request{});
    return collect();
  }
};
}

// ===========================================================================
// 1. Real-time safety of pattern_node::run
// ===========================================================================

TEST_CASE(
    "patternist: a timed tick does not allocate",
    "[midi][pattern][rt]")
{
  fixture f;
  auto& p = f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Note, Note::Rest}),
       lane(38, {Note::Rest, Note::Note, Note::Rest, Note::Note})},
      4);
  for(auto& l : p.lanes)
    for(auto& s : l.params)
      s.gate = 0.5f;

  // Warm up: every buffer that can grow has grown.
  int64_t t = 0;
  for(int i = 0; i < 64; i++, t += 250)
    f.tick(t, t + 250);

  long allocs = 0;
  {
    alloc_scope a;
    for(int i = 0; i < 64; i++, t += 250)
    {
      f.port.messages.clear();
      ossia::exec_state_facade fac{&f.st};
      static_cast<ossia::graph_node&>(f.node).begin_execution();
      static_cast<ossia::graph_node&>(f.node).run(f.musical(t, t + 250), fac);
    }
    allocs = a.count();
  }
  UNSCOPED_INFO("heap allocations in 64 steady-state ticks: " << allocs);
  CHECK(allocs == 0);
}

TEST_CASE(
    "patternist: an untimed tick does not allocate",
    "[midi][pattern][rt]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest}), lane(38, {Note::Rest, Note::Note})}, 2);
  for(int i = 0; i < 16; i++)
    f.untimed();

  long allocs = 0;
  {
    alloc_scope a;
    for(int i = 0; i < 16; i++)
    {
      f.port.messages.clear();
      ossia::exec_state_facade fac{&f.st};
      ossia::token_request tk{
          ossia::time_value{0}, ossia::time_value{100}, ossia::time_value{100000},
          ossia::time_value{0}, 1., ossia::time_signature{4, 4}, 120.};
      static_cast<ossia::graph_node&>(f.node).begin_execution();
      static_cast<ossia::graph_node&>(f.node).run(tk, fac);
    }
    allocs = a.count();
  }
  UNSCOPED_INFO("heap allocations in 16 untimed ticks: " << allocs);
  CHECK(allocs == 0);
}

TEST_CASE(
    "patternist: 64 notes starting together do not allocate",
    "[midi][pattern][rt]")
{
  fixture f;
  std::vector<Lane> lanes;
  for(int i = 0; i < 64; i++)
    lanes.push_back(lane(uint8_t(i), {Note::Note, Note::Legato}));
  f.set(std::move(lanes), 2);

  long allocs = 0;
  {
    alloc_scope a;
    ossia::exec_state_facade fac{&f.st};
    f.port.messages.clear();
    static_cast<ossia::graph_node&>(f.node).begin_execution();
    static_cast<ossia::graph_node&>(f.node).run(f.musical(0, 250), fac);
    allocs = a.count();
  }
  UNSCOPED_INFO("allocations while 64 notes start: " << allocs);
  CHECK(allocs == 0);
  int held = 0;
  for(auto c : f.node.in_flight)
    held += c > 0;
  CHECK(held == 64);
}

TEST_CASE(
    "patternist: walking 16 grid points of a tick does not allocate",
    "[midi][pattern][rt]")
{
  fixture f;
  auto tk = f.musical(0, 1000); // one quarter: 16 points at 1/64
  long allocs = 0;
  int points = 0;
  {
    alloc_scope a;
    tk.for_each_quantification_date(64., [&](const auto&) { points++; });
    allocs = a.count();
  }
  CHECK(points == 16);
  UNSCOPED_INFO("allocations walking the points: " << allocs);
  CHECK(allocs == 0);
}

// ===========================================================================
// 2. Stuck and lost notes
// ===========================================================================

TEST_CASE(
    "patternist: an early step landing on a late one still releases it",
    "[midi][pattern][notes]")
{
  // Step 0 late by half a step, step 1 early by half: both land on the same
  // position. Step 1 releases what step 0 holds, but the release sorts before
  // the note-on it releases, finds nothing in flight and is dropped. Step 0
  // plays its first pass only, so nothing ever releases note 36 again.
  fixture f;
  auto& p = f.set({lane(36, {Note::Note, Note::Note})}, 2);
  auto& l = p.lanes[0];
  l.params[0].offset = 0.5f;
  l.params[0].condition = Condition::First;
  l.params[1].offset = -0.5f;
  l.params[1].pitch = 1;

  synth s;
  int64_t t = 0;
  for(int i = 0; i < 32; i++, t += 250)
    s.hear(f.tick(t, t + 250));

  const auto sounding = s.sounding();
  std::string str;
  for(int n : sounding)
    str += std::to_string(n) + " ";
  UNSCOPED_INFO("sounding after 32 steps of a one-voice lane: " << str);
  CHECK(sounding.count(36) == 0);
  CHECK(sounding.size() <= 1);
}

TEST_CASE(
    "patternist: two lanes on one note share a voice",
    "[midi][pattern][notes]")
{
  // Lane A holds 36 for the whole step, lane B strikes 36 short on the same step.
  fixture f;
  auto& p = f.set(
      {lane(36, {Note::Note, Note::Rest}), lane(36, {Note::Note, Note::Rest})}, 2);
  p.lanes[1].params[0].gate = 0.5f;

  synth s;
  int64_t t = 0;
  for(int i = 0; i < 8; i++, t += 250)
    s.hear(f.tick(t, t + 250));
  s.hear(f.stop());

  UNSCOPED_INFO(
      "note-ons over a sounding note: " << s.double_ons << ", ons " << s.ons << ", offs "
                                         << s.offs << ", voices left after stop "
                                         << s.voice_count());
  CHECK(s.double_ons == 0);
  CHECK(s.voice_count() == 0);
}

TEST_CASE(
    "patternist: a step of 48 lanes of 12 hits drops no note",
    "[midi][pattern][notes]")
{
  // 48 lanes, each striking a 12-hit ratchet (6 x the Ratchet input's 2) on
  // step 0 and resting after: 48 * 24 = 1152 events for a single step, well
  // within max_lanes (128) * max_ratchet (16).
  fixture f;
  std::vector<Lane> lanes;
  for(int i = 0; i < 48; i++)
  {
    auto l = lane(uint8_t(20 + i), {Note::Note, Note::Rest, Note::Rest, Note::Rest});
    l.params[0].ratchet = 6;
    l.params[0].gate = 0.5f;
    lanes.push_back(std::move(l));
  }
  f.set(std::move(lanes), 4);
  f.node.ratchet_scale = 2.f;

  synth s;
  int64_t t = 0;
  std::set<int> struck;
  for(int i = 0; i < 4; i++, t += 250)
  {
    auto m = f.tick(t, t + 250);
    for(auto& e : m)
      if(e.status == note_on)
        struck.insert(e.note);
    s.hear(m);
  }

  UNSCOPED_INFO(
      "lanes heard: " << struck.size() << " of 48; ons " << s.ons << " (expected "
                      << 48 * 12 << "), notes still sounding after the rests: "
                      << s.sounding().size());
  CHECK(struck.size() == 48);
  CHECK(s.sounding().empty());
}

TEST_CASE(
    "patternist: removing a lane releases what it held",
    "[midi][pattern][notes]")
{
  fixture f;
  f.set(
      {lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest}),
       lane(38, {Note::Note, Note::Rest, Note::Rest, Note::Rest})},
      4);

  synth s;
  s.hear(f.tick(0, 250)); // both lanes hold their note (gate 1)
  REQUIRE(s.sounding() == std::set<int>{36, 38});

  // What the executor's patternsChanged handler does once the lane is removed.
  {
    Pattern p = f.node.patterns[0];
    removeLane(p, 1);
    std::vector<Pattern> list{p};
    std::swap(f.node.patterns, list);
  }

  int64_t t = 250;
  for(int i = 0; i < 16; i++, t += 250)
    s.hear(f.tick(t, t + 250));

  std::string str;
  for(int n : s.sounding())
    str += std::to_string(n) + " ";
  UNSCOPED_INFO("sounding 16 steps after the removal (36 is lane 0's current step): " << str);
  CHECK(s.sounding().count(38) == 0);
}

TEST_CASE(
    "patternist: a NaN on the Swing or Pace input is ignored",
    "[midi][pattern][notes]")
{
  const auto run = [](auto setup) {
    fixture f;
    auto& p = f.set(
        {lane(36, {Note::Note, Note::Note, Note::Note, Note::Note})}, 4);
    for(auto& s : p.lanes[0].params)
      s.gate = 0.5f;
    setup(f);
    synth s;
    int64_t t = 0;
    for(int i = 0; i < 2048; i++, t += 250)
      s.hear(f.tick(t, t + 250));
    return std::make_tuple(s.ons, f.node.queue_size, s.sounding().size());
  };

  const auto [ons_ok, q_ok, _] = run([](fixture&) {});
  const auto [ons_swing, q_swing, stuck_swing] = run([](fixture& f) {
    f.node.swing_in->write_value(std::nanf(""), 0);
  });
  const auto [ons_pace, q_pace, stuck_pace] = run([](fixture& f) {
    f.node.pace_in->write_value(std::nanf(""), 0);
  });
  std::printf(
      "[measure] 2048 steps: note-ons %lld (queue %d) clean, %lld (queue %d) with NaN "
      "swing, %lld (queue %d) with NaN pace\n",
      (long long)ons_ok, q_ok, (long long)ons_swing, q_swing, (long long)ons_pace,
      q_pace);
  CHECK(ons_swing == ons_ok);
  CHECK(ons_pace == ons_ok);
  CHECK(q_swing < pattern_node::max_events);
}

TEST_CASE(
    "patternist: a NaN step parameter is reset when pasted",
    "[midi][pattern][load]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    // score's rapidjson accepts NaN (kParseNanAndInfFlag).
    QMimeData md;
    md.setText(QStringLiteral(
        R"({"Length":4,"Division":16,"Lanes":[{"Note":36,"Pattern":"1111",)"
        R"("Steps":[{"Step":0,"Offset":NaN,"Gate":NaN,"Velocity":NaN}]}]})"));
    auto p = patternFromMime(md);
    REQUIRE(p);
    const auto& s = p->lanes[0].params[0];
    UNSCOPED_INFO("offset " << s.offset << " gate " << s.gate << " velocity " << s.velocity);
    CHECK(std::isfinite(s.offset));
    CHECK(std::isfinite(s.gate));

    // And what it does once played: the step's events can never come due.
    fixture f;
    f.node.patterns = {*p};
    synth syn;
    int64_t t = 0;
    for(int i = 0; i < 2048; i++, t += 250)
      syn.hear(f.tick(t, t + 250));
    UNSCOPED_INFO(
        "queue " << f.node.queue_size << " / " << pattern_node::max_events << ", ons "
                 << syn.ons);
    CHECK(f.node.queue_size < pattern_node::max_events);
  });
}

TEST_CASE("patternist: a pattern holds at most the lanes the engine plays", "[midi][pattern][limits]")
{
  Pattern p;
  p.lanes.push_back(Lane{std::vector<Note>(16, Note::Rest), 36});
  normalize(p);
  for(int i = 0; i < 140; i++)
    addLane(p);
  UNSCOPED_INFO("addLane let the pattern grow to " << p.lanes.size() << " lanes");
  CHECK(int(p.lanes.size()) <= pattern_node::max_lanes);

  fixture f;
  p.lanes.back().note = 99;
  p.lanes.back().pattern[0] = Note::Note;
  f.node.patterns = {p};
  bool heard = false;
  for(auto& m : f.tick(0, 250))
    heard |= m.status == note_on && m.note == 99;
  CHECK(heard);
}

TEST_CASE(
    "patternist: a transport jump moves the pattern with the playhead",
    "[midi][pattern][notes]")
{
  // The layer draws step 0 at the first grid point from the process start
  // (timelineSlots), so after jumping back to the start the engine should
  // play step 0 again.
  auto node = std::make_shared<pattern_node>();
  pattern_node_process proc{node};
  fixture f; // for its execution state
  auto& port = *node->out.target<ossia::midi_port>();
  Pattern p;
  p.length = 4;
  p.division = 16;
  p.lanes = {
      lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest}),
      lane(37, {Note::Rest, Note::Note, Note::Rest, Note::Rest}),
      lane(38, {Note::Rest, Note::Rest, Note::Note, Note::Rest}),
      lane(39, {Note::Rest, Note::Rest, Note::Rest, Note::Note})};
  node->patterns = {p};

  const auto struck = [&](int64_t a, int64_t b) {
    port.messages.clear();
    ossia::exec_state_facade fac{&f.st};
    static_cast<ossia::graph_node&>(*node).begin_execution();
    static_cast<ossia::graph_node&>(*node).run(f.musical(a, b), fac);
    int n = -1;
    for(auto& m : port.messages)
      if(cmidi2_ump_get_status_code(m.data) == note_on)
        n = cmidi2_ump_get_midi2_note_note(m.data);
    return n;
  };
  CHECK(struck(0, 250) == 36);
  CHECK(struck(250, 500) == 37);
  CHECK(struck(500, 750) == 38);

  // The user clicks back to the start of the process.
  proc.transport(ossia::time_value{0});
  const int after = struck(0, 250);
  UNSCOPED_INFO("note struck at the start after jumping back: " << after);
  CHECK(after == 36);
}

TEST_CASE(
    "patternist: a pattern joining mid-bar plays the step of the bar it is on",
    "[midi][pattern][notes]")
{
  // A pattern dropped or added while the document plays, or a box that starts
  // mid-bar: its steps count from the bar line, not from where it joined.
  auto node = std::make_shared<pattern_node>();
  pattern_node_process proc{node};
  fixture f; // for its execution state
  auto& port = *node->out.target<ossia::midi_port>();
  std::vector<Note> kick(16, Note::Rest);
  kick[0] = Note::Note;
  std::vector<Note> hat(16, Note::Rest);
  hat[6] = Note::Note;
  Pattern p;
  p.length = 16;
  p.division = 16;
  p.lanes = {lane(36, kick), lane(42, hat)};
  node->patterns = {p};

  const auto struck = [&](int64_t a, int64_t b) {
    port.messages.clear();
    ossia::exec_state_facade fac{&f.st};
    static_cast<ossia::graph_node&>(*node).begin_execution();
    static_cast<ossia::graph_node&>(*node).run(f.musical(a, b), fac);
    std::set<int> notes;
    for(auto& m : port.messages)
      if(cmidi2_ump_get_status_code(m.data) == note_on)
        notes.insert(cmidi2_ump_get_midi2_note_note(m.data));
    return notes;
  };

  SECTION("its first tick is 1.5 quarters into the bar")
  {
    CHECK(struck(1500, 1750) == std::set<int>{42});
  }
  SECTION("a transport reaches it before its first tick")
  {
    // What a process added to a running interval receives.
    proc.transport(ossia::time_value{1500});
    CHECK(struck(1500, 1750) == std::set<int>{42});
  }
  SECTION("in a later bar")
  {
    CHECK(struck(9500, 9750) == std::set<int>{42});
    CHECK(struck(9750, 12000).empty());
    CHECK(struck(12000, 12250) == std::set<int>{36});
  }
  SECTION("starting on a bar line it starts at step 0")
  {
    CHECK(struck(4000, 4250) == std::set<int>{36});
    CHECK(struck(4250, 5500).empty());
    CHECK(struck(5500, 5750) == std::set<int>{42});
  }
}

TEST_CASE(
    "patternist: a pattern joining late plays what it would had it played from "
    "its start",
    "[midi][pattern][notes]")
{
  // Two bars of sixteenths, each step striking its index in binary over five
  // lanes: the notes struck tell which step played.
  auto node = std::make_shared<pattern_node>();
  pattern_node_process proc{node};
  fixture f; // for its execution state
  auto& port = *node->out.target<ossia::midi_port>();
  Pattern p;
  p.length = 32;
  p.division = 16;
  for(int bit = 0; bit < 5; bit++)
  {
    std::vector<Note> steps(32, Note::Rest);
    for(int i = 0; i < 32; i++)
      if(i & (1 << bit))
        steps[i] = Note::Note;
    p.lanes.push_back(lane(uint8_t(60 + bit), steps));
  }
  node->patterns = {p};

  const auto step_struck = [&](pattern_node& n, int64_t a, int64_t b, double start) {
    auto& out = *n.out.target<ossia::midi_port>();
    out.messages.clear();
    ossia::exec_state_facade fac{&f.st};
    static_cast<ossia::graph_node&>(n).begin_execution();
    static_cast<ossia::graph_node&>(n).run(f.musical(a, b, start), fac);
    int step = 0;
    for(auto& m : out.messages)
      if(cmidi2_ump_get_status_code(m.data) == note_on)
        step |= 1 << (cmidi2_ump_get_midi2_note_note(m.data) - 60);
    return step;
  };
  (void)port;

  // The process starts a quarter into the document: its bar line is at 0.
  // It joins a bar and a half later, 7 quarters into the document: 28
  // sixteenths from the bar line, in the second bar of the pattern.
  SECTION("its first tick is a bar and a half after its start")
  {
    CHECK(step_struck(*node, 6000, 6250, 1.) == 28);
  }
  SECTION("a transport reaches it before its first tick")
  {
    proc.transport(ossia::time_value{6000});
    CHECK(step_struck(*node, 6000, 6250, 1.) == 28);
  }
  SECTION("stopping and playing it from its start gives the same")
  {
    pattern_node from_start;
    from_start.channel = to_midi_channel(1);
    from_start.in_flight_channel = from_start.channel;
    from_start.patterns = {p};
    int64_t t = 0;
    std::vector<int> played;
    for(; t < 8000; t += 250)
      played.push_back(step_struck(from_start, t, t + 250, 1.));
    // Joined 5.5 quarters into the process, 6.5 into the document, in the
    // second bar of the pattern.
    const int joined = step_struck(*node, 5500, 5750, 1.);
    CHECK(joined == played[5500 / 250]);
    CHECK(joined == 26);
    CHECK(step_struck(*node, 5750, 6000, 1.) == played[5750 / 250]);
  }
  SECTION("the timeline highlights the step it plays")
  {
    // The layer of the same process, one pixel per sixteenth, its content
    // starting a quarter into the document.
    constexpr double sixteenth = ossia::quarter_duration<double> / 4.;
    TimeGrid g;
    g.origin = TimeVal{int64_t(4 * sixteenth)};
    g.playStart = g.origin;
    const auto slots = timelineSlots(p, g, sixteenth, 64.);
    REQUIRE(slots.size() == 64);
    CHECK(step_struck(*node, 5500, 5750, 1.) == 26);
    // 5.5 quarters into the process: its 22nd sixteenth.
    const int64_t last = node->lanes[1].last;
    CHECK(slotWithIndex(slots, last) == 22);
    CHECK(slots[22].step == 26);
  }
  SECTION("on a bar line from its start it starts at step 0")
  {
    CHECK(step_struck(*node, 0, 250, 4.) == 0);
    CHECK(step_struck(*node, 250, 500, 4.) == 1);
  }
}

TEST_CASE(
    "patternist: controls are held to their range, and NaN ignored",
    "[midi][pattern][notes]")
{
  // The inlets and the GUI side (the executor) both go through these.
  pattern_node n;
  n.set_swing(6.f);
  CHECK(n.swing == 1.f);
  n.set_swing(std::nanf(""));
  CHECK(n.swing == 1.f);
  n.set_density(-1.f);
  CHECK(n.density == 0.f);
  n.set_velocity_scale(std::numeric_limits<float>::infinity());
  CHECK(n.velocity_scale == 1.f);
  n.set_ratchet_scale(100.f);
  CHECK(n.ratchet_scale == 8.f);
  n.set_pace_offset(-std::numeric_limits<float>::infinity());
  CHECK(n.pace_offset == 0.f);
  n.set_repeat_time({std::nanf(""), 1.f});
  CHECK(n.repeat_time_value[0] == 0.f);
  n.set_switch_rate(std::nanf(""));
  CHECK(n.switch_rate == 1.);

  // What a swing of 6 used to do: notes left sounding.
  fixture f;
  f.set({lane(36, {Note::Note, Note::Note}), lane(38, {Note::Note, Note::Note})}, 2);
  for(auto& l : f.node.patterns[0].lanes)
    l.params[1].pitch = 1;
  f.node.set_swing(6.f);
  synth s;
  int64_t t = 0;
  for(int i = 0; i < 64; i++, t += 250)
    s.hear(f.tick(t, t + 250));
  CHECK(s.sounding().size() <= 2);
  CHECK(s.double_ons == 0);
}

// ===========================================================================
// 3. Cost of the engine
// ===========================================================================

TEST_CASE("patternist: worst-case run() cost", "[.][midi][pattern][measure]")
{
  // 128 lanes x 128 steps, every step a note with ratchet 8, Ratchet input 8,
  // pace bent, gate 0.5.
  fixture f;
  std::vector<Lane> lanes;
  for(int i = 0; i < 128; i++)
  {
    auto l = lane(uint8_t(i), std::vector<Note>(128, Note::Note));
    for(auto& s : l.params)
    {
      s.ratchet = 8;
      s.gate = 0.5f;
      s.pace = 0.5f;
      s.offset = 0.1f;
    }
    lanes.push_back(std::move(l));
  }
  f.set(std::move(lanes), 128);
  f.node.ratchet_scale = 8.f;

  using clk = std::chrono::steady_clock;
  const auto measure = [&](int64_t span, int n) {
    int64_t t = 0;
    double worst = 0, total = 0;
    for(int i = 0; i < n; i++, t += span)
    {
      auto t0 = clk::now();
      f.port.messages.clear();
      ossia::exec_state_facade fac{&f.st};
      static_cast<ossia::graph_node&>(f.node).begin_execution();
      static_cast<ossia::graph_node&>(f.node).run(f.musical(t, t + span), fac);
      const double us = std::chrono::duration<double, std::micro>(clk::now() - t0).count();
      worst = std::max(worst, us);
      total += us;
    }
    return std::make_pair(total / n, worst);
  };
  const auto [avg1, worst1] = measure(250, 512);
  const auto [avg4, worst4] = measure(1000, 512);
  std::printf(
      "[measure] worst-case pattern: one step per tick avg %.1f us worst %.1f us; four "
      "steps per tick avg %.1f us worst %.1f us; queue %d\n",
      avg1, worst1, avg4, worst4, f.node.queue_size);
  SUCCEED();
}

TEST_CASE(
    "patternist: a division read from a file is held to 1/64",
    "[midi][pattern][perf][load]")
{
  Pattern p;
  p.length = 16;
  p.division = 16;
  for(int i = 0; i < 128; i++)
  {
    Lane l{std::vector<Note>(16, Note::Note), uint8_t(i)};
    l.division = 1 << 24;
    p.lanes.push_back(std::move(l));
  }
  p.division = 1 << 24;
  normalize(p);
  CHECK(p.division == Pattern::maxDivision);
  CHECK(p.lanes[0].division == Pattern::maxDivision);

  fixture f;
  f.node.patterns = {p};
  using clk = std::chrono::steady_clock;
  int64_t t = 0;
  double total = 0;
  long allocs = 0;
  for(int i = 0; i < 32; i++, t += 250)
  {
    auto t0 = clk::now();
    alloc_scope a;
    f.port.messages.clear();
    ossia::exec_state_facade fac{&f.st};
    static_cast<ossia::graph_node&>(f.node).begin_execution();
    static_cast<ossia::graph_node&>(f.node).run(f.musical(t, t + 250), fac);
    allocs += a.count();
    total += std::chrono::duration<double, std::micro>(clk::now() - t0).count();
  }
  std::printf(
      "[measure] 128 lanes at 1/64: %.1f us per tick, %ld allocations in 32 ticks\n",
      total / 32, allocs);
  CHECK(allocs == 0);
}

// ===========================================================================
// 4. The data the GUI reads from the engine
// ===========================================================================

TEST_CASE(
    "patternist: the GUI reads what the engine publishes, never the pattern list",
    "[midi][pattern][race]")
{
  fixture f;
  std::vector<Pattern> four(1);
  four[0].length = 4;
  four[0].lanes = {
      lane(36, {Note::Note, Note::Rest, Note::Rest, Note::Rest}),
      lane(37, {Note::Rest, Note::Note, Note::Rest, Note::Rest}),
      lane(38, {Note::Rest, Note::Rest, Note::Note, Note::Rest}),
      lane(39, {Note::Rest, Note::Rest, Note::Rest, Note::Note})};
  auto one = four;
  one[0].lanes.resize(1);

  f.node.patterns = four;
  f.tick(0, 250);
  CHECK(f.node.shown.lane_count.load() == 4);
  CHECK(f.node.shown.pattern.load() == 0);
  CHECK(f.node.shown.lanes[0].load() == 0);

  // The executor swaps lists and runs ticks on the audio thread while its
  // timer reads on the GUI thread: what it reads is always some tick's.
  std::atomic<bool> done{false};
  std::thread audio([&] {
    int64_t t = 250;
    auto other = one;
    for(int i = 0; i < 20000; i++, t += 250)
    {
      std::swap(f.node.patterns, other);
      f.tick(t, t + 250);
    }
    done = true;
  });
  long bad = 0, reads = 0;
  while(!done.load())
  {
    const int count = f.node.shown.lane_count.load(std::memory_order_relaxed);
    const int pat = f.node.shown.pattern.load(std::memory_order_relaxed);
    reads++;
    if((count != 1 && count != 4) || pat != 0)
      bad++;
  }
  audio.join();
  UNSCOPED_INFO(bad << " inconsistent reads of " << reads);
  CHECK(bad == 0);
}

// ===========================================================================
// 5. Model, loading and commands
// ===========================================================================

namespace
{
Patternist::ProcessModel* add_pattern_process(score::Document& doc)
{
  auto& interval = score::test::base_interval(doc);
  auto* cmd = new Scenario::Command::AddOnlyProcessToInterval{
      interval, Metadata<ConcreteKey_k, Patternist::ProcessModel>::get(), QString{},
      QPointF{}};
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  auto it = interval.processes.find(cmd->processId());
  return it != interval.processes.end()
             ? dynamic_cast<Patternist::ProcessModel*>(&*it)
             : nullptr;
}
}

TEST_CASE(
    "patternist: a loaded document's selection and channel are held to range",
    "[midi][pattern][load]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    Patternist::ProcessModel proc{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{1}, owner};
    auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
    const Process::ProcessModel& as_base = proc;

    JSONReader reader;
    reader.readFrom(as_base);
    rapidjson::Document jdoc = toValue(reader);
    jdoc["Pattern"].SetInt(7);
    jdoc["Channel"].SetInt(99);

    JSONWriter writer{jdoc};
    auto clone = dynamic_cast<Patternist::ProcessModel*>(
        deserialize_interface(pl, writer, doc->context(), owner));
    REQUIRE(clone);
    UNSCOPED_INFO(
        "current " << clone->currentPattern() << " of " << clone->patterns().size()
                   << " patterns, channel " << clone->channel());
    CHECK(clone->currentPattern() < int(clone->patterns().size()));
    CHECK(clone->channel() <= 16);
    delete clone;
  });
}

TEST_CASE(
    "patternist: undoing a selection past the end gives the list back",
    "[midi][pattern][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Patternist::ProcessModel proc{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
    const auto before = proc.patterns();
    // A control-value command and its undo: the port goes to 5 and back to 0.
    proc.patternSelect->setValue(5);
    proc.patternSelect->setValue(0);
    UNSCOPED_INFO(
        "patterns before: " << before.size() << ", after the edit and its undo: "
                            << proc.patterns().size());
    CHECK(proc.patterns() == before);
  });
}

TEST_CASE(
    "patternist: an ongoing edit follows the pattern it is made on",
    "[midi][pattern][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);

    auto list = proc->patterns();
    list.push_back(list[0]);
    list[1].lanes[0].note = 50;
    proc->setPatterns(list);
    const Pattern original0 = proc->patterns()[0];

    // A paint drag: its first step is on pattern 0...
    auto& disp = doc->context().dispatcher;
    auto p0 = proc->patterns()[0];
    p0.lanes[0].pattern[0] = Note::Note;
    disp.submit<UpdatePattern>(*proc, 0, p0);

    // ...then the Pattern port, automated, switches the shown pattern, and the
    // drag continues on pattern 1, as Controller::paintStep submits it.
    proc->setCurrentPattern(1);
    auto p1 = proc->patterns()[1];
    p1.lanes[0].pattern[1] = Note::Note;
    disp.submit<UpdatePattern>(*proc, 1, p1);
    disp.commit();

    UNSCOPED_INFO(
        "pattern 0 lane note now " << int(proc->patterns()[0].lanes[0].note)
                                   << ", pattern 1 lane note "
                                   << int(proc->patterns()[1].lanes[0].note));
    CHECK(proc->patterns()[0].lanes[0].note == original0.lanes[0].note);
    CHECK(proc->patterns()[1] == p1);
  });
}

TEST_CASE(
    "patternist: a drag keeps what is edited in the other patterns",
    "[midi][pattern][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);
    auto list = proc->patterns();
    list.push_back(list[0]);
    proc->setPatterns(list);
    const auto before = proc->patterns();

    // A script that changes another pattern once
    bool reacted{};
    QObject::connect(proc, &ProcessModel::patternsChanged, proc, [&] {
      if(std::exchange(reacted, true))
        return;
      auto other = proc->patterns()[1];
      other.lanes[0].note = 77;
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new UpdatePattern{*proc, 1, other});
    });

    auto& disp = doc->context().dispatcher;
    const auto index = doc->commandStack().currentIndex();
    for(int note : {40, 41})
    {
      auto p = proc->patterns()[0];
      p.lanes[0].note = note;
      disp.submit<UpdatePattern>(*proc, 0, p);
    }
    disp.commit();
    const auto after = proc->patterns();
    CHECK(after[0].lanes[0].note == 41);
    CHECK(after[1].lanes[0].note == 77);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    doc->commandStack().undo();
    CHECK(proc->patterns() == before);
    doc->commandStack().redo();
    CHECK(proc->patterns() == after);
  });
}

// ===========================================================================
// 6. Painting
// ===========================================================================

namespace
{
Pattern big_pattern(int lanes, int steps)
{
  Pattern p;
  p.length = steps;
  p.division = 16;
  for(int i = 0; i < lanes; i++)
  {
    Lane l{std::vector<Note>(steps, Note::Note), uint8_t(i % 128)};
    l.params.resize(steps);
    for(int s = 0; s < steps; s++)
      l.params[s].ratchet = 1 + s % 8;
    p.lanes.push_back(std::move(l));
  }
  return p;
}

double paint_ms(Patternist::View& v, int n, QSize sz)
{
  QImage img{sz, QImage::Format_ARGB32_Premultiplied};
  QElapsedTimer t;
  t.start();
  for(int i = 0; i < n; i++)
  {
    QPainter painter{&img};
    static_cast<QGraphicsItem&>(v).paint(&painter, nullptr, nullptr);
  }
  return t.nsecsElapsed() / 1e6 / n;
}
}

TEST_CASE("patternist: the editor paints in linear time in the lanes", "[.][midi][pattern][measure]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const QSize sz{1600, 900};
    std::map<int, double> ms;
    for(int lanes : {16, 32, 64, 128})
    {
      Patternist::ProcessModel proc{
          TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
      proc.setPattern(0, big_pattern(lanes, 16));
      Patternist::View v{proc, nullptr};
      v.setMode(Patternist::View::Mode::Fit);
      v.setAdvanced(true);
      v.setWidth(sz.width());
      v.setHeight(sz.height());
      paint_ms(v, 3, sz);
      ms[lanes] = paint_ms(v, 20, sz);
    }
    // Same cell count throughout: lanes x steps grows, but at 16 steps the cells
    // are cheap next to the header, whose every button measures every lane name.
    std::printf(
        "[measure] editor paint, 16 steps: 16 lanes %.2f ms, 32 lanes %.2f ms, 64 "
        "lanes %.2f ms, 128 lanes %.2f ms\n",
        ms[16], ms[32], ms[64], ms[128]);

    Patternist::ProcessModel proc{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
    proc.setPattern(0, big_pattern(128, 128));
    Patternist::View v{proc, nullptr};
    v.setMode(Patternist::View::Mode::Fit);
    v.setAdvanced(true);
    v.setWidth(sz.width());
    v.setHeight(sz.height());
    paint_ms(v, 2, sz);
    std::printf("[measure] editor paint, 128 x 128: %.2f ms\n", paint_ms(v, 10, sz));
    // Doubling the lanes should at most double the time.
    CHECK(ms[128] < 8.5 * ms[16]);
  });
}

TEST_CASE("patternist: renders of the layer and the editor grid", "[.][midi][pattern][shots]")
{
  const QString dir = qEnvironmentVariable("PATTERNIST_SHOTS");
  if(dir.isEmpty())
    SKIP("PATTERNIST_SHOTS unset");
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    const auto shot = [&](const QString& name, int lanes, int steps, bool advanced,
                          Patternist::View::Mode mode, QSize sz) {
      Patternist::ProcessModel proc{
          TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
      auto p = big_pattern(lanes, steps);
      for(int i = 0; i < lanes; i++)
        for(int s = 0; s < steps; s++)
          p.lanes[i].pattern[s] = (s + i) % 3 == 0 ? Note::Note : Note::Rest;
      proc.setPattern(0, p);
      Patternist::View v{proc, nullptr};
      v.setMode(mode);
      v.setAdvanced(advanced);
      v.setZoom(ossia::quarter_duration<double> / 4. / 12.); // 12 px per sixteenth
      v.setWidth(sz.width());
      v.setHeight(sz.height());
      QImage img{sz, QImage::Format_ARGB32_Premultiplied};
      img.fill(score::Skin::instance().Background1.main.brush.color());
      {
        QPainter painter{&img};
        static_cast<QGraphicsItem&>(v).paint(&painter, nullptr, nullptr);
      }
      img.save(dir + "/" + name + ".png");
    };
    using M = Patternist::View::Mode;
    shot("editor_16x16_720x320", 16, 16, true, M::Fit, {720, 320});
    shot("editor_64x16_720x320", 64, 16, true, M::Fit, {720, 320});
    shot("editor_128x128_1600x900", 128, 128, true, M::Fit, {1600, 900});
    shot("editor_4x16_300x150", 4, 16, true, M::Fit, {300, 150});
    shot("layer_2x16_timeline_800x60", 2, 16, false, M::Timeline, {800, 60});
    shot("layer_32x16_timeline_800x120", 32, 16, false, M::Timeline, {800, 120});
    shot("node_8x16_fit_200x80", 8, 16, false, M::Fit, {200, 80});
    shot("node_8x128_fit_200x80", 8, 128, false, M::Fit, {200, 80});
  });
}

TEST_CASE("patternist: the editor window at its default size", "[.][midi][pattern][shots]")
{
  const QString dir = qEnvironmentVariable("PATTERNIST_SHOTS");
  if(dir.isEmpty())
    SKIP("PATTERNIST_SHOTS unset");
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    for(int lanes : {2, 8, 16, 32})
    {
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto proc = add_pattern_process(*doc);
      REQUIRE(proc);
      auto p = big_pattern(lanes, 16);
      for(int i = 0; i < lanes; i++)
        for(int s = 0; s < 16; s++)
          p.lanes[i].pattern[s] = (s + i) % 3 == 0 ? Note::Note : Note::Rest;
      proc->setPattern(0, p);
      auto editor = new Patternist::Editor{*proc, doc->context(), nullptr};
      editor->show();
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
      editor->grab().save(dir + QStringLiteral("/editor_window_%1_lanes.png").arg(lanes));
      delete editor;
    }
  });
}

TEST_CASE("patternist: the layer follows a skin change", "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto load = [](const QString& path) {
      QFile f{path};
      REQUIRE(f.open(QIODevice::ReadOnly));
      score::Skin::instance().load(QJsonDocument::fromJson(f.readAll()).object());
    };
    // One lane of rests, too low for a name: the first cell starts at x = 2
    // and takes the skin's cell colour as it is.
    Patternist::ProcessModel proc{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
    auto p = proc.patterns()[0];
    p.lanes.resize(1);
    std::fill(p.lanes[0].pattern.begin(), p.lanes[0].pattern.end(), Note::Rest);
    proc.setPattern(0, p);
    Patternist::View v{proc, nullptr};
    v.setWidth(400);
    v.setHeight(8);
    const auto cell = [&] {
      QImage img{400, 8, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QPainter painter{&img};
      static_cast<QGraphicsItem&>(v).paint(&painter, nullptr, nullptr);
      painter.end();
      return img.pixelColor(10, 3);
    };

    load(QStringLiteral(":/skin/DefaultSkin.json"));
    const QColor dark = cell();
    CHECK(dark == score::Skin::instance().Emphasis2.main.brush.color());

    load(QStringLiteral(":/skin/SolarizedLightSkin.json"));
    const QColor light = cell();
    CHECK(light == score::Skin::instance().Emphasis2.main.brush.color());
    CHECK(light != dark);

    load(QStringLiteral(":/skin/DefaultSkin.json"));
  });
}

TEST_CASE(
    "patternist: a mute or a solo that is on is seen in a lane of any size",
    "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto model = add_pattern_process(*doc);
    REQUIRE(model);
    auto& proc = *model;
    QGraphicsScene scene;
    auto v = new Patternist::View{proc, nullptr};
    scene.addItem(v);
    const auto set = [&](bool mute, bool solo) {
      auto p = proc.patterns()[0];
      p.lanes.resize(1);
      std::ranges::fill(p.lanes[0].pattern, Note::Rest);
      p.lanes[0].mute = mute;
      p.lanes[0].solo = solo;
      proc.setPattern(0, p);
    };
    Patternist::Controller controller{proc, doc->context(), nullptr};
    controller.attach(*v);
    const auto on = Process::GridStyle::instance().on.rgb();

    for(const bool advanced : {false, true})
    {
      v->setAdvanced(advanced);
      for(const double lane : {60., 24., 16., 13., 9., 5., 3.})
      {
        CAPTURE(advanced, lane);
        set(false, false);
        v->setWidth(400);
        v->setHeight(100.);
        const auto below = v->height() - v->laneHeight();
        v->setHeight(below + lane);
        for(int i = 0; i < 20 && v->laneHeight() != lane; i++)
          v->setHeight(v->height() + lane - v->laneHeight());
        REQUIRE(v->laneHeight() == Catch::Approx(lane));

        std::vector<QImage> seen;
        for(const auto& [mute, solo] :
            {std::pair{false, false}, {true, false}, {false, true}, {true, true}})
        {
          CAPTURE(mute, solo);
          set(mute, solo);
          const auto r = v->laneRect(0);
          // Without the accent of the lane that is selected
          const QRectF header{4., r.y(), v->headerWidth() - 4., r.height()};
          QImage img{400, int(std::ceil(v->height())), QImage::Format_ARGB32_Premultiplied};
          img.fill(Qt::black);
          {
            QPainter painter{&img};
            scene.render(&painter, img.rect(), QRectF{img.rect()}, Qt::IgnoreAspectRatio);
          }
          img = img.copy(header.toAlignedRect() & img.rect());
          int lit = 0;
          for(int y = 0; y < img.height(); y++)
            for(int x = 0; x < img.width(); x++)
              lit += img.pixel(x, y) == on;
          CHECK((lit > 0) == (mute || solo));
          CHECK(!ossia::contains(seen, img));
          seen.push_back(img);

          // A click on what is lit
          const auto shown = v->muteSolo(0);
          if(lane >= 13.)
          {
            CHECK((!mute || !shown.mute.isEmpty()));
            CHECK((!solo || !shown.solo.isEmpty()));
          }
          const auto before = proc.patterns();
          for(const auto& [at, on, member] :
              {std::tuple{shown.mute, mute, &Lane::mute},
               {shown.solo, solo, &Lane::solo}})
          {
            if(at.isEmpty() || !on)
              continue;
            CHECK(header.contains(at));
            QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMousePress};
            ev.setPos(at.center());
            ev.setScenePos(v->mapToScene(at.center()));
            ev.setButton(Qt::LeftButton);
            ev.setButtons(Qt::LeftButton);
            scene.sendEvent(v, &ev);
            auto expected = before;
            expected[0].lanes[0].*member = false;
            CHECK(proc.patterns() == expected);
            doc->commandStack().undo();
            CHECK(proc.patterns() == before);
          }
        }
      }
    }

    // The name stays beside the button when the header narrows with the view
    v->setAdvanced(false);
    set(true, false);
    v->setHeight(v->height() + 24. - v->laneHeight());
    for(const double width : {400., 60., 400.})
    {
      CAPTURE(width);
      v->setWidth(width);
      const auto button = v->muteSolo(0).mute;
      REQUIRE(!button.isEmpty());
      int names = 0;
      for(auto child : v->childItems())
      {
        if(auto name = dynamic_cast<score::QGraphicsNoteChooser*>(child))
        {
          names++;
          CHECK(name->isVisible());
          CHECK(child->mapRectToParent(child->boundingRect()).right() <= button.left());
        }
      }
      CHECK(names == 1);
    }
  });
}

TEST_CASE("patternist: Ctrl+D duplicates the lane that was clicked in a small view too", "[midi][pattern][ui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto model = add_pattern_process(*doc);
    REQUIRE(model);
    auto& proc = *model;
    auto p = proc.patterns()[0];
    p.lanes.resize(2);
    p.lanes[1].pattern[3] = Note::Note;
    proc.setPattern(0, p);
    QGraphicsScene scene;
    auto v = new Patternist::View{proc, nullptr};
    scene.addItem(v);
    v->setMode(Patternist::View::Mode::Fit);
    v->setWidth(400);
    v->setHeight(120);
    Patternist::Controller controller{proc, doc->context(), nullptr};
    controller.attach(*v);
    REQUIRE(!v->advanced());

    const auto press = [&](QEvent::Type t, QPointF at, Qt::KeyboardModifiers mods = {}) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(at);
      ev.setScenePos(v->mapToScene(at));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(t == QEvent::GraphicsSceneMousePress ? Qt::LeftButton : Qt::NoButton);
      ev.setModifiers(mods);
      scene.sendEvent(v, &ev);
    };
    const auto duplicate = [&] {
      for(const auto type : {QEvent::ShortcutOverride, QEvent::KeyPress})
      {
        QKeyEvent ev{type, Qt::Key_D, Qt::ControlModifier};
        ev.setAccepted(false);
        scene.sendEvent(v, &ev);
        CHECK(ev.isAccepted());
      }
    };
    auto& stack = doc->commandStack();

    // Its name, then one of its steps
    for(const double x : {2., 390.})
    {
      CAPTURE(x);
      const QPointF at{x, v->laneRect(1).center().y()};
      press(QEvent::GraphicsSceneMousePress, at, Qt::ShiftModifier);
      press(QEvent::GraphicsSceneMouseRelease, at, Qt::ShiftModifier);
      const auto before = proc.patterns()[0];
      const int n = stack.currentIndex();
      duplicate();
      CHECK(stack.currentIndex() == n + 1);
      REQUIRE(proc.patterns()[0].lanes.size() == 3);
      CHECK(proc.patterns()[0].lanes[2].pattern == before.lanes[1].pattern);
      CHECK(v->selectedLanes() == std::vector{2});
      stack.undo();
      CHECK(proc.patterns()[0] == before);
      v->setSelectedLanes({});
    }
  });
}

TEST_CASE("patternist: what is added during playback joins in time", "[midi][pattern][notes]")
{
  fixture f;
  std::vector<Note> rests(16, Note::Rest);
  auto kick = rests;
  kick[0] = Note::Note;
  f.set({lane(36, kick)}, 16);

  // Five steps in.
  int64_t t = 0;
  for(int i = 0; i < 5; i++, t += 250)
    f.tick(t, t + 250);

  const auto ons_at = [&](int64_t a) {
    std::set<int> notes;
    for(auto& m : f.tick(a, a + 250))
      if(m.status == note_on)
        notes.insert(m.note);
    return notes;
  };

  SECTION("a new lane plays the step the others are on")
  {
    auto list = f.node.patterns;
    auto hat = rests;
    hat[5] = Note::Note;
    list[0].lanes.push_back(lane(42, hat));
    f.node.replace_patterns(list);
    CHECK(ons_at(t) == std::set<int>{42});
  }
  SECTION("a lane at a new rate joins on its own grid")
  {
    // Eighths: five sixteenths in, the lane is on its third point.
    auto list = f.node.patterns;
    auto eighths = rests;
    eighths[3] = Note::Note;
    list[0].lanes[0].pattern = eighths;
    list[0].lanes[0].division = 8;
    f.node.replace_patterns(list);
    // 1.25 quarters in: points at 0, 0.5, 1.0 have passed, the next is 1.5.
    CHECK(ons_at(t).empty());
    CHECK(ons_at(t + 250) == std::set<int>{36});
  }
  SECTION("a shorter pattern goes on from where it is")
  {
    auto list = f.node.patterns;
    list[0].length = 4;
    list[0].lanes[0].pattern = {Note::Rest, Note::Note, Note::Rest, Note::Rest};
    f.node.replace_patterns(list);
    // Step 5 of a 4-step pattern is its step 1.
    CHECK(ons_at(t) == std::set<int>{36});
  }
}

TEST_CASE("patternist: random spreads, for the whole note or each hit", "[midi][pattern][notes]")
{
  // One quarter per tick of 1000 samples, four sixteenth steps: a 250-sample
  // step, its ratchet of 4 hits 62.5 samples apart.
  const auto run = [](uint8_t perHit, auto setup) {
    fixture f;
    auto& p = f.set({lane(60, {Note::Note, Note::Rest, Note::Rest, Note::Rest})}, 4);
    auto& sp = p.lanes[0].params[0];
    sp.ratchet = 4;
    sp.gate = 0.5f;
    p.lanes[0].randomPerHit = perHit;
    setup(sp);
    std::vector<std::vector<std::pair<int64_t, std::pair<int, int>>>> passes;
    synth s;
    int64_t t = 0;
    for(int i = 0; i < 64; i++, t += 1000)
    {
      f.port.messages.clear();
      ossia::exec_state_facade fac{&f.st};
      static_cast<ossia::graph_node&>(f.node).begin_execution();
      static_cast<ossia::graph_node&>(f.node).run(f.musical(t, t + 1000), fac);
      s.hear(f.collect());
      // On the absolute timeline, each hit with the pass whose step it
      // belongs to: a hit moved early can go out in the tick before.
      for(auto& m : f.port.messages)
      {
        if(cmidi2_ump_get_status_code(m.data) != note_on)
          continue;
        const int64_t at = t + m.timestamp;
        const auto pass = std::size_t(std::max<int64_t>(0, (at + 500) / 1000));
        if(passes.size() <= pass)
          passes.resize(pass + 1);
        passes[pass].push_back(
            {at - int64_t(pass) * 1000,
             {cmidi2_ump_get_midi2_note_note(m.data),
              cmidi2_ump_get_midi2_note_velocity(m.data)}});
      }
    }
    // The last pass may have started early in the last tick.
    passes.pop_back();
    return std::make_pair(passes, s.sounding().size());
  };
  const auto all_equal = [](const auto& ons, auto get) {
    for(auto& o : ons)
      if(get(o) != get(ons[0]))
        return false;
    return true;
  };

  SECTION("timing")
  {
    const auto [whole, stuck_whole] = run(0, [](StepParams& s) { s.offsetRandom = 0.4f; });
    const auto [each, stuck_each]
        = run(Lane::TimingPerHit, [](StepParams& s) { s.offsetRandom = 0.4f; });
    CHECK(stuck_whole == 0);
    CHECK(stuck_each == 0);
    bool moved = false, early = false, gaps_kept = true, gaps_varied = false;
    for(auto& ons : whole)
    {
      REQUIRE(ons.size() == 4);
      moved |= ons[0].first != 0;
      early |= ons[0].first < 0;
      for(int k = 1; k < 4; k++)
        gaps_kept &= std::abs((ons[k].first - ons[k - 1].first) - 62) <= 1;
    }
    for(auto& ons : each)
    {
      REQUIRE(ons.size() == 4);
      for(int k = 1; k < 4; k++)
        gaps_varied |= std::abs((ons[k].first - ons[k - 1].first) - 62) > 2;
    }
    CHECK(moved);
    CHECK(early);
    CHECK(gaps_kept);
    CHECK(gaps_varied);
  }
  SECTION("velocity")
  {
    const auto [whole, _1] = run(0, [](StepParams& s) { s.velocityRandom = 0.5f; });
    const auto [each, _2]
        = run(Lane::VelocityPerHit, [](StepParams& s) { s.velocityRandom = 0.5f; });
    bool shared = true, own = false;
    const auto vel = [](auto& o) { return o.second.second; };
    for(auto& ons : whole)
      shared &= all_equal(ons, vel);
    for(auto& ons : each)
      own |= !all_equal(ons, vel);
    CHECK(shared);
    CHECK(own);
  }
  SECTION("pitch")
  {
    const auto [whole, stuck_whole] = run(0, [](StepParams& s) { s.pitchRandom = 12; });
    const auto [each, stuck_each]
        = run(Lane::PitchPerHit, [](StepParams& s) { s.pitchRandom = 12; });
    bool shared = true, own = false;
    const auto note = [](auto& o) { return o.second.first; };
    for(auto& ons : whole)
      shared &= all_equal(ons, note);
    for(auto& ons : each)
      own |= !all_equal(ons, note);
    CHECK(shared);
    CHECK(own);
    // Each hit's release is for its own note.
    CHECK(stuck_whole == 0);
    CHECK(stuck_each == 0);
  }
}

// ===========================================================================
// 8. Lanes added and moved, MIDI files dropped: in the editor, with undo
// ===========================================================================

namespace
{
//! The editor of a pattern process in a new document, shown, with what a test
//! needs to act on it as a user does.
struct editor_rig
{
  score::Document* doc{};
  Patternist::ProcessModel* proc{};
  Patternist::Editor* editor{};
  Patternist::View* view{};
  QGraphicsView* graphics{};

  explicit editor_rig(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    proc = add_pattern_process(*doc);
    REQUIRE(proc);
    editor = new Patternist::Editor{*proc, doc->context(), nullptr};
    editor->show();
    settle();
    graphics = editor->findChild<QGraphicsView*>();
    REQUIRE(graphics);
    for(auto item : graphics->scene()->items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        view = v;
    REQUIRE(view);
  }
  ~editor_rig() { delete editor; }

  static void settle()
  {
    for(int i = 0; i < 20; i++)
      QApplication::processEvents();
  }

  const Pattern& pattern() const { return proc->patterns()[proc->currentPattern()]; }

  void click(const QString& text)
  {
    for(auto b : editor->findChildren<QToolButton*>())
    {
      if(b->text() == text)
      {
        b->click();
        settle();
        return;
      }
    }
    FAIL("no button " << text.toStdString());
  }

  //! Drops files on the grid, through the events a drag from a file manager
  //! sends.
  void drop(const QList<QUrl>& urls)
  {
    QMimeData md;
    md.setUrls(urls);
    auto vp = graphics->viewport();
    const QPoint pos = vp->rect().center();
    // Enter and move take a QPoint on every Qt 6.
    QDragEnterEvent enter{pos, Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &enter);
    QDragMoveEvent move{pos, Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &move);
    QDropEvent release{QPointF{pos}, Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &release);
    settle();
  }

  void shot(const QString& name)
  {
    const QString dir = qEnvironmentVariable("PATTERNIST_SHOTS");
    if(dir.isEmpty())
      return;
    settle();
    editor->grab().save(dir + "/" + name + ".png");
  }
};

std::vector<int> lane_notes(const Pattern& p)
{
  std::vector<int> res;
  for(const Lane& l : p.lanes)
    res.push_back(l.note);
  return res;
}

//! Two bars on the drum channel, as a type 1 file: kick, snare, closed and
//! open hats, with a clap on the last beat.
QByteArray two_bar_drums()
{
  struct ev
  {
    int tick;
    libremidi::message m;
  };
  std::vector<ev> events;
  const auto hit = [&](int tick, int pitch, int velocity) {
    events.push_back({tick, libremidi::channel_events::note_on(10, pitch, velocity)});
    events.push_back({tick + 40, libremidi::channel_events::note_off(10, pitch, 0)});
  };
  for(int bar = 0; bar < 2; bar++)
  {
    const int t = bar * 1920;
    for(int beat = 0; beat < 4; beat++)
      hit(t + beat * 480, 36, 115);
    hit(t + 1680, 36, 80);
    for(int beat : {1, 3})
      hit(t + beat * 480, 38, 120);
    for(int e = 0; e < 8; e++)
      hit(t + e * 240, e == 7 ? 46 : 42, e % 2 ? 60 : 95);
  }
  hit(1920 + 1440, 39, 100);
  std::stable_sort(events.begin(), events.end(), [](const ev& a, const ev& b) {
    return a.tick < b.tick;
  });

  libremidi::writer w;
  w.ticksPerQuarterNote = 480;
  w.add_event(0, 0, libremidi::meta_events::time_signature(4, 4, 24, 8));
  int prev = 0;
  for(const auto& e : events)
  {
    w.add_event(e.tick - prev, 1, e.m);
    prev = e.tick;
  }
  // libremidi's writer ends a track right after its last event: a controller
  // there holds the length of the file.
  w.add_event(2 * 1920 - prev, 1, libremidi::channel_events::control_change(10, 7, 100));
  std::ostringstream out;
  w.write(out);
  const auto s = std::move(out).str();
  return QByteArray(s.data(), qsizetype(s.size()));
}
}

namespace
{
//! The velocity of each note-on of a loop of 8 sixteenths, by note.
ossia::flat_map<int, std::vector<double>> heard(const Pattern& p)
{
  fixture f;
  f.node.patterns = {p};
  f.node.current_pattern = 0;
  f.node.velocity_scale = 1.f;
  ossia::flat_map<int, std::vector<double>> res;
  for(int64_t t = 0; t < 2000; t += 250)
  {
    f.run(f.musical(t, t + 250));
    for(const auto& m : f.port.messages)
      if(cmidi2_ump_get_status_code(m.data) == note_on)
        res[cmidi2_ump_get_midi2_note_note(m.data)].push_back(
            cmidi2_ump_get_midi2_note_velocity(m.data) / 65535.);
  }
  return res;
}
}

namespace
{
QImage paintedTab(const Scenario::PatternTab& tab, bool shown)
{
  QImage img{60, 20, QImage::Format_ARGB32_Premultiplied};
  img.fill(Process::GridStyle::instance().background);
  QPainter p{&img};
  tab.paint(p, {0., 0., 60., 20.}, shown, false, score::ButtonTile::None);
  return img;
}
}

TEST_CASE(
    "patternist: the sign that plays a pattern is light blue at rest",
    "[midi][pattern][ui][tabs]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto& style = Process::GridStyle::instance();
    Scenario::PatternTab tab{.pattern = 0, .number = 0};
    const auto sign = Scenario::PatternTab::launchRect({0., 0., 60., 20.}).center();
    const QPoint inside{int(sign.x()) - 1, int(sign.y())};
    CHECK(paintedTab(tab, false).pixelColor(inside) == style.playing(style.cell[0]));
    CHECK(paintedTab(tab, true).pixelColor(inside) == score::Skin::instance().Light.color());
    tab.look = Scenario::SceneLook::Waiting;
    CHECK(paintedTab(tab, false) != paintedTab({.pattern = 0, .number = 0}, false));
  });
}

TEST_CASE(
    "patternist: the tab of the pattern that plays has a border",
    "[midi][pattern][ui][tabs]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(const bool shown : {false, true})
    {
      CAPTURE(shown);
      const auto rest = paintedTab({.pattern = 0, .number = 0}, shown);
      const auto plays = paintedTab(
          {.pattern = 0, .number = 0, .look = Scenario::SceneLook::Playing}, shown);
      for(const QPoint p : {QPoint{30, 0}, QPoint{30, 19}, QPoint{0, 10}, QPoint{59, 10}})
      {
        CHECK(plays.pixelColor(p) != rest.pixelColor(p));
        CHECK(plays.pixelColor(p).green() > plays.pixelColor(p).blue());
      }
      CHECK(plays.pixelColor(56, 3) == rest.pixelColor(56, 3));
    }
  });
}

TEST_CASE(
    "patternist: a name that is typed goes to the pattern it was typed for",
    "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    Pattern a = r.pattern(), b = a;
    a.name = "A";
    b.name = "B";
    CommandDispatcher<>{r.doc->context().commandStack}.submit<Patternist::ReplacePatterns>(
        *r.proc, std::vector{a, b}, 0);
    r.settle();
    QLineEdit* name{};
    for(auto line : r.editor->findChildren<QLineEdit*>())
      if(line->text() == "A")
        name = line;
    REQUIRE(name);

    name->setText("Intro");
    name->textEdited("Intro");
    r.proc->setExecPattern(1, -1);
    CHECK(name->text() == "Intro");
    name->editingFinished();
    CHECK(r.proc->patterns()[0].name == "Intro");
    CHECK(r.proc->patterns()[1].name == "B");
    CHECK(r.proc->shownPattern() == 0);
    CHECK(name->text() == "Intro");
    // Once the editor is not seen, the others follow what plays
    r.editor->hide();
    CHECK(r.proc->shownPattern() == 1);
    r.editor->show();
    CHECK(name->text() == "B");
  });
}

TEST_CASE(
    "patternist: a drag up or down on a note sets its velocity",
    "[midi][pattern][ui][velocity]")
{
  using Catch::Approx;
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    constexpr auto N = Note::Note, o = Note::Rest, T = Note::Legato;
    Pattern p;
    p.length = 8;
    p.division = 16;
    p.lanes
        = {lane(40, {N, o, N, T, N, o, o, o}), lane(41, {N, N, o, o, o, o, o, o}),
           lane(accentLane, {o, o, o, o, o, o, N, o}),
           lane(slideLane, {o, N, o, o, o, o, o, o})};
    for(auto& l : p.lanes)
      for(auto& sp : l.params)
        sp.velocity = 0.5f;
    CommandDispatcher<>{r.doc->context().commandStack}
        .submit<Patternist::UpdatePattern>(*r.proc, r.proc->currentPattern(), p);
    r.settle();
    p = r.pattern();
    auto& stack = r.doc->commandStack();
    const auto start = stack.currentIndex();
    auto& vp = *r.graphics->viewport();

    double header = 0.;
    const auto y_of = [&](int lane) {
      double from = 0.;
      while(r.view->headerLaneAt({2., from}) != lane)
        REQUIRE((from += 1.) < 2000.);
      double to = from;
      while(r.view->headerLaneAt({2., to}) == lane)
        to += 1.;
      return (from + to) / 2.;
    };
    while(r.view->headerLaneAt({header, y_of(0)}) == 0)
      header += 1.;
    // Left of the middle: away from the ends of the blocks
    const auto at = [&](int lane, int step, double part = 0.3) {
      const double w = (r.view->width() - 2. - header) / 8.;
      return QPointF{header + (step + part) * w, y_of(lane)};
    };
    const auto send
        = [&](QEvent::Type t, QPointF on, Qt::MouseButtons b, Qt::KeyboardModifiers mods) {
      score::test::mouseEvent(
          vp, t, r.graphics->mapFromScene(r.view->mapToScene(on)),
          t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, b, mods);
    };
    const auto press = [&](QPointF on, Qt::KeyboardModifiers mods = {}) {
      send(QEvent::MouseButtonPress, on, Qt::LeftButton, mods);
    };
    const auto move = [&](QPointF on, Qt::KeyboardModifiers mods = {}) {
      send(QEvent::MouseMove, on, Qt::LeftButton, mods);
    };
    const auto release = [&](QPointF on) {
      send(QEvent::MouseButtonRelease, on, Qt::NoButton, {});
      r.settle();
    };
    const auto drag = [&](QPointF from, QPointF by, Qt::KeyboardModifiers mods = {}) {
      press(from, mods);
      for(double k : {0.25, 0.5, 1.})
        move(from + k * by, mods);
      release(from + by);
    };
    const auto vel = [&](int lane, int step) {
      return r.pattern().lanes[lane].params[step].velocity;
    };
    const auto notes = [&](int lane) { return r.pattern().lanes[lane].pattern; };
    const QPointF up{0., -15.}, down{0., 15.};

    SECTION("the note stays, and is heard louder: one undo")
    {
      const auto before = heard(r.pattern());
      REQUIRE(before.at(41).size() == 2);
      CHECK(before.at(41)[0] == Approx(before.at(41)[1]));
      drag(at(1, 0), up);
      CHECK(vel(1, 0) > 0.6f);
      CHECK(vel(1, 1) == 0.5f);
      CHECK(notes(1) == p.lanes[1].pattern);
      CHECK(stack.currentIndex() == start + 1);
      const auto after = heard(r.pattern());
      CHECK(after.at(41)[0] == Approx(before.at(41)[0] * vel(1, 0) / 0.5).margin(0.01));
      CHECK(after.at(41)[1] == Approx(before.at(41)[1]));
      stack.undo();
      CHECK(r.pattern() == p);
      stack.redo();
      CHECK(vel(1, 0) > 0.6f);
    }
    SECTION("the value is shown meanwhile, and to where it was is nothing")
    {
      const auto image = [&] {
        QImage img{r.view->boundingRect().size().toSize(),
                   QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::black);
        QPainter painter{&img};
        r.view->paint(&painter, nullptr, nullptr);
        return img;
      };
      press(at(1, 0));
      const auto pressed = image();
      CHECK(r.pattern() == p);
      move(at(1, 0) + 2. * up);
      move(at(1, 0));
      CHECK(r.pattern() == p);
      CHECK(image() != pressed);
      release(at(1, 0));
      CHECK(r.pattern() == p);
      CHECK(stack.currentIndex() == start);
    }
    SECTION("Alt: the whole lane")
    {
      drag(at(0, 0), down, Qt::AltModifier);
      for(int step : {0, 2, 4})
        CHECK(vel(0, step) < 0.4f);
      CHECK(vel(0, 1) == 0.5f);
      // It holds the note before
      CHECK(vel(0, 3) == 0.5f);
      CHECK(vel(1, 0) == 0.5f);
      CHECK(stack.currentIndex() == start + 1);
    }
    SECTION("the selected steps go together")
    {
      drag(at(0, 0), at(0, 2) - at(0, 0), Qt::ControlModifier);
      REQUIRE(r.view->selection().valid());
      CHECK(stack.currentIndex() == start);
      drag(at(0, 2), up);
      CHECK(vel(0, 0) > 0.6f);
      CHECK(vel(0, 2) == vel(0, 0));
      CHECK(vel(0, 4) == 0.5f);
      CHECK(r.view->selection().valid());
      CHECK(stack.currentIndex() == start + 1);
    }
    SECTION("sideways, clicks and empty steps are as before")
    {
      drag(at(1, 0), at(1, 1) - at(1, 0));
      CHECK(notes(1) == std::vector<Note>(8, o));
      CHECK(stack.currentIndex() == start + 1);
      stack.undo();
      press(at(1, 0));
      release(at(1, 0));
      CHECK(notes(1)[0] == o);
      CHECK(notes(1)[1] == N);
      press(at(1, 0));
      release(at(1, 0));
      CHECK(r.pattern() == p);
      drag(at(1, 4), up);
      CHECK(notes(1)[4] == N);
      CHECK(vel(1, 4) == 0.5f);
    }
    SECTION("the end of a block still moves, and goes up as the rest of it")
    {
      drag(at(1, 1, 0.98), at(1, 3, 0.98) - at(1, 1, 0.98));
      CHECK(notes(1) == std::vector<Note>{N, N, T, T, o, o, o, o});
      stack.undo();
      drag(at(1, 1, 0.98), up);
      CHECK(notes(1) == p.lanes[1].pattern);
      CHECK(vel(1, 1) > 0.6f);
    }
    SECTION("a tie which only holds, a slide: none; an accent: how much")
    {
      drag(at(0, 3), up);
      CHECK(notes(0)[3] == o);
      CHECK(vel(0, 2) == 0.5f);
      stack.undo();
      drag(at(3, 1), {0., -8.});
      CHECK(vel(3, 1) == 0.5f);
      CHECK(notes(3)[1] == o);
      stack.undo();
      drag(at(2, 6), up);
      CHECK(vel(2, 6) > 0.6f);
      CHECK(notes(2)[6] == N);
    }
    SECTION("the name of a lane still changes its note")
    {
      score::QGraphicsNoteChooser* name{};
      for(auto item : r.view->childItems())
        if(auto n = dynamic_cast<score::QGraphicsNoteChooser*>(item))
          if(r.view->headerLaneAt(n->mapToParent(QPointF{2., 2.})) == 0)
            name = n;
      REQUIRE(name);
      score::InfiniteScroller::cancel();
      const auto send_name = [&](QEvent::Type t, QPoint last, QPoint to) {
        QGraphicsSceneMouseEvent ev{t};
        ev.setScreenPos(to);
        ev.setLastScreenPos(last);
        ev.setButton(Qt::LeftButton);
        ev.setButtons(Qt::LeftButton);
        ev.setPos({1., 1.});
        ev.setScenePos(name->mapToScene(QPointF{1., 1.}));
        r.view->scene()->sendEvent(name, &ev);
      };
      send_name(QEvent::GraphicsSceneMousePress, {500, 500}, {500, 500});
      const auto from = score::InfiniteScroller::currentGeometry.center().toPoint();
      send_name(QEvent::GraphicsSceneMouseMove, from, from - QPoint{0, 30});
      send_name(
          QEvent::GraphicsSceneMouseRelease, from - QPoint{0, 30}, from - QPoint{0, 30});
      r.settle();
      CHECK(r.pattern().lanes[0].note == 43);
      CHECK(vel(0, 0) == 0.5f);
    }
  });
}

TEST_CASE(
    "patternist: Add lane puts an empty lane under the selected one",
    "[midi][pattern][ui][lanes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    const Pattern original = r.pattern();
    // The default pattern: the snare over the kick, both with notes.
    REQUIRE(lane_notes(original) == std::vector<int>{38, 36});

    r.view->setSelectedLane(0);
    r.click("Add lane");
    REQUIRE(lane_notes(r.pattern()) == std::vector<int>{38, 37, 36});
    const Lane& added = r.pattern().lanes[1];
    CHECK(added.pattern == std::vector<Note>(added.pattern.size(), Note::Rest));
    CHECK(added.params == std::vector<StepParams>(added.params.size()));
    CHECK(r.pattern().lanes[0] == original.lanes[0]);
    CHECK(r.pattern().lanes[2] == original.lanes[1]);
    // The user is on the new lane: the next one goes under it.
    CHECK(r.view->selectedLane() == 1);
    r.click("Add lane");
    CHECK(lane_notes(r.pattern()) == std::vector<int>{38, 37, 35, 36});
    CHECK(r.view->selectedLane() == 2);
    const Pattern twice = r.pattern();

    // Each a step of its own in the history.
    auto& stack = r.doc->commandStack();
    stack.undo();
    CHECK(lane_notes(r.pattern()) == std::vector<int>{38, 37, 36});
    stack.undo();
    CHECK(r.pattern() == original);
    stack.redo();
    stack.redo();
    CHECK(r.pattern() == twice);

    // From the menu of the layer, where no lane is selected: at the bottom.
    Patternist::Controller layer{*r.proc, r.doc->context(), nullptr};
    layer.addLane();
    CHECK(lane_notes(r.pattern()) == std::vector<int>{38, 37, 35, 36, 34});
    CHECK(r.pattern().lanes[4].pattern
          == std::vector<Note>(r.pattern().lanes[4].pattern.size(), Note::Rest));
  });
}

TEST_CASE(
    "patternist: a lane is moved up and down in the editor",
    "[midi][pattern][ui][lanes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    {
      auto p = r.pattern();
      Patternist::addLane(p);
      p.lanes[2].note = 42;
      p.lanes[2].pattern[3] = Note::Note;
      r.proc->setPattern(r.proc->currentPattern(), p);
    }
    const Pattern original = r.pattern();
    const Lane a = original.lanes[0], b = original.lanes[1], c = original.lanes[2];
    auto& stack = r.doc->commandStack();
    const auto undoable = [&] { return stack.undoable().size(); };
    const auto undoable_before = undoable();

    r.view->setSelectedLane(0);
    r.click(QStringLiteral("▼"));
    CHECK(r.pattern().lanes == std::vector<Lane>{b, a, c});
    CHECK(r.view->selectedLane() == 1);
    r.click(QStringLiteral("▼"));
    CHECK(r.pattern().lanes == std::vector<Lane>{b, c, a});
    CHECK(r.view->selectedLane() == 2);
    // At the bottom: it stays, and the history gets nothing.
    r.click(QStringLiteral("▼"));
    CHECK(r.pattern().lanes == std::vector<Lane>{b, c, a});
    CHECK(undoable() == undoable_before + 2);
    CHECK(r.view->selectedLane() == 2);
    r.click(QStringLiteral("▲"));
    CHECK(r.pattern().lanes == std::vector<Lane>{b, a, c});
    CHECK(r.view->selectedLane() == 1);

    // Three moves, three steps back.
    stack.undo();
    CHECK(r.pattern().lanes == std::vector<Lane>{b, c, a});
    stack.undo();
    stack.undo();
    CHECK(r.pattern() == original);
    CHECK(undoable() == undoable_before);
    stack.redo();
    CHECK(r.pattern().lanes == std::vector<Lane>{b, a, c});

    // The menu of a lane says where it can go.
    QMenu menu;
    Patternist::Controller layer{*r.proc, r.doc->context(), nullptr};
    layer.fillMenu(menu, 0);
    const auto entry = [&](const QString& text) -> QAction* {
      for(auto act : menu.actions())
        if(act->text() == text)
          return act;
      return nullptr;
    };
    REQUIRE(entry("Move lane up"));
    REQUIRE(entry("Move lane down"));
    CHECK(!entry("Move lane up")->isEnabled());
    CHECK(entry("Move lane down")->isEnabled());
    entry("Move lane down")->trigger();
    CHECK(r.pattern().lanes == std::vector<Lane>{a, b, c});
  });
}

TEST_CASE(
    "patternist: a MIDI file dropped on the editor is one step of the history",
    "[midi][pattern][ui][import]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto write = [&](const QString& name, const QByteArray& data) {
      QFile f{dir.filePath(name)};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(data);
      return QUrl::fromLocalFile(f.fileName());
    };

    editor_rig r{ctx};
    const Pattern original = r.pattern();
    auto& stack = r.doc->commandStack();
    r.shot("1_editor_default_pattern");

    // Nothing to read: nothing changes, nothing to undo.
    const auto undoable_before = stack.undoable().size();
    r.drop({write("garbage.mid", QByteArray(512, '\x7f')), write("empty.mid", {})});
    CHECK(r.pattern() == original);
    CHECK(stack.undoable().size() == undoable_before);

    r.drop({write("drums.mid", two_bar_drums())});
    const Pattern imported = r.pattern();
    // The pattern keeps its grid: of the two bars, the first fills its 16
    // steps; the clap, only in the second, gets no lane.
    CHECK(imported.division == original.division);
    CHECK(imported.length == original.length);
    CHECK(lane_notes(imported) == std::vector<int>{46, 42, 38, 36});
    int notes = 0;
    for(const Lane& l : imported.lanes)
      notes += int(std::count(l.pattern.begin(), l.pattern.end(), Note::Note));
    CHECK(notes == 15);
    r.shot("2_editor_after_midi_drop");

    stack.undo();
    CHECK(r.pattern() == original);
    CHECK(stack.undoable().size() == undoable_before);
    stack.redo();
    CHECK(r.pattern() == imported);
    CHECK(stack.undoable().size() == undoable_before + 1);

    // A pattern text file still goes the way it did.
    r.drop({write("kick.pat", "BD x---x---x---x---\n")});
    CHECK(lane_notes(r.pattern()) == std::vector<int>{36});
    stack.undo();
    CHECK(r.pattern() == imported);

    r.view->setSelectedLane(1);
    r.click("Add lane");
    r.shot("3_editor_after_add_lane_under_lane_2");
    r.click(QStringLiteral("▲"));
    r.click(QStringLiteral("▲"));
    r.shot("4_editor_after_moving_the_new_lane_to_the_top");
    CHECK(lane_notes(r.pattern()) == std::vector<int>{41, 46, 42, 38, 36});
  });
}

TEST_CASE(
    "patternist: a parameter is reset for the selected steps only",
    "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    auto p = r.pattern();
    for(Lane& l : p.lanes)
      for(StepParams& s : l.params)
        s.chance = 0.3f;
    CommandDispatcher<>{r.doc->context().commandStack}.submit(
        new Patternist::UpdatePattern{*r.proc, r.proc->currentPattern(), p});
    r.settle();
    const int field = int(StepField::Chance);
    const auto steps = [&](int lane, auto f) {
      std::vector<int> res;
      const auto& params = r.pattern().lanes[lane].params;
      for(int i = 0; i < std::ssize(params); i++)
        if(f(params[i].chance))
          res.push_back(i);
      return res;
    };
    const auto isReset = [](float v) { return v == 1.f; };
    const auto changed = [](float v) { return v != 0.3f; };

    r.view->setSelectedLane(0);
    const auto cell = [&](double k) {
      const double x0 = r.view->width() - 16. * (r.view->width() / 20.);
      return QPointF{x0 + k * (r.view->width() - x0) / 16., 30.};
    };
    const auto mouse = [&](QEvent::Type t, QPointF pos) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(r.view->mapToScene(pos));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      ev.setModifiers(Qt::ControlModifier);
      r.view->scene()->sendEvent(r.view, &ev);
    };
    mouse(QEvent::GraphicsSceneMousePress, cell(8.));
    mouse(QEvent::GraphicsSceneMouseMove, cell(11.));
    mouse(QEvent::GraphicsSceneMouseRelease, cell(11.));
    const auto& sel = r.view->selection();
    REQUIRE(sel.valid());
    REQUIRE(sel.lane0 == 0);
    const auto selected = sel.steps[0];
    REQUIRE(!selected.empty());
    REQUIRE(selected.size() < 16);

    r.view->fieldReset(0, field);
    CHECK(steps(0, isReset) == selected);
    CHECK(steps(1, isReset).empty());
    r.doc->commandStack().undo();
    r.view->fieldRandomized(0, field);
    for(int i : steps(0, changed))
      CHECK(ossia::contains(selected, i));
    CHECK(steps(1, changed).empty());
    r.doc->commandStack().undo();

    // With Shift, all the steps of all the lanes
    r.view->fieldReset(-1, field);
    CHECK(steps(0, isReset).size() == r.pattern().lanes[0].params.size());
    CHECK(steps(1, isReset).size() == r.pattern().lanes[1].params.size());
    r.doc->commandStack().undo();
    r.view->clearSelection();
    r.view->fieldReset(0, field);
    CHECK(steps(0, isReset).size() == r.pattern().lanes[0].params.size());
    CHECK(steps(1, isReset).empty());
  });
}

TEST_CASE(
    "patternist: the tools that have no room are in a menu", "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);
    Patternist::View grid{*proc, nullptr};
    QWidget parent;
    auto tools = new Patternist::Editor{*proc, doc->context(), &parent, &grid};
    CHECK(tools->minimumSizeHint().width() <= 340);
    parent.show();
    const auto button = [&](const QString& text) -> QToolButton* {
      for(auto b : tools->findChildren<QToolButton*>())
        if(b->text() == text)
          return b;
      return nullptr;
    };
    const auto settle = [] {
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
    };
    parent.resize(2000, 200);
    tools->resize(2000, 100);
    settle();
    REQUIRE(button("Select"));
    REQUIRE(button("Add lane"));
    CHECK(button("Select")->isVisible());
    CHECK(button("Add lane")->isVisible());
    auto more = tools->findChild<QToolButton*>("MoreTools");
    REQUIRE(more);
    CHECK_FALSE(more->isVisible());

    tools->resize(340, 100);
    settle();
    CHECK_FALSE(button("Add lane")->isVisible());
    CHECK(more->isVisible());
    for(auto child : tools->findChildren<QWidget*>())
      if(child->isVisible() && child->parentWidget() == more->parentWidget())
        CHECK(child->geometry().right() <= 340);
    const auto lanes = proc->patterns()[0].lanes.size();
    REQUIRE(more->menu());
    more->menu()->aboutToShow();
    QAction* add{};
    for(auto act : more->menu()->actions())
      if(act->text() == "Add lane")
        add = act;
    REQUIRE(add);
    add->trigger();
    CHECK(proc->patterns()[0].lanes.size() == lanes + 1);
    tools->resize(2000, 100);
    settle();
    CHECK(button("Add lane")->isVisible());
    CHECK_FALSE(more->isVisible());
  });
}

TEST_CASE(
    "patternist: the height of the step that is dragged is said in thin steps",
    "[midi][pattern][ui][velocity]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);
    Pattern p;
    p.length = 32;
    p.division = 16;
    std::vector<Note> steps(32, Note::Rest);
    steps[8] = Note::Note;
    p.lanes = {lane(40, steps)};
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Patternist::UpdatePattern>(*proc, 0, p);

    QGraphicsScene scene;
    auto view = new Patternist::View{*proc, nullptr};
    scene.addItem(view);
    view->setWidth(400.);
    view->setHeight(120.);
    Patternist::Controller controller{*proc, doc->context(), nullptr};
    controller.attach(*view);
    const double w = (view->width() - 2. - view->headerWidth()) / 32.;
    REQUIRE(w < 14.);
    const QPointF at{view->headerWidth() + 8.3 * w, view->laneRect(0).center().y()};
    const auto send = [&](QEvent::Type t, QPointF on) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(on);
      ev.setScenePos(view->mapToScene(on));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      scene.sendEvent(view, &ev);
    };
    // Beside the step: only the text goes there
    const auto beside = [&] {
      const QRectF r{at.x() + w, view->laneRect(0).y(), 12., 12.};
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      scene.render(&p, img.rect(), view->mapRectToScene(r));
      return img;
    };
    const auto rest = beside();
    send(QEvent::GraphicsSceneMousePress, at);
    send(QEvent::GraphicsSceneMouseMove, at + QPointF{0., 10.});
    send(QEvent::GraphicsSceneMouseMove, at + QPointF{0., 20.});
    CHECK(proc->patterns()[0].lanes[0].params[8].velocity < 1.f);
    CHECK(beside() != rest);
    send(QEvent::GraphicsSceneMouseRelease, at + QPointF{0., 20.});
    CHECK(beside() == rest);
  });
}

TEST_CASE(
    "patternist: the patterns are over the lanes, scenes or not", "[midi][pattern][scenes][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    const CommandDispatcher<> disp{r.doc->context().commandStack};
    auto list = r.proc->patterns();
    list.resize(2, list[0]);
    list[1].name = "Fill";
    disp.submit(new Patternist::UpdatePatterns{*r.proc, list});
    r.settle();
    const auto button = [&](const QString& text) {
      for(auto b : r.editor->findChildren<QToolButton*>())
        if(b->text() == text)
          return b;
      FAIL("no tab " << text.toStdString());
      return (QToolButton*)nullptr;
    };
    const int width = button("0")->width();
    CHECK(button("0")->toolTip() == "Pattern 0");
    CHECK(button("1 - Fill")->toolTip() == "Pattern 1 - Fill");
    const double height = r.view->minimumHeight();

    auto& itv = score::test::base_interval(*r.doc);
    for(auto name : {"Verse", "Outro"})
      disp.submit(new Scenario::Command::AddScene{itv, QString{name}});
    r.settle();
    CHECK(button("0")->width() == width);
    CHECK(button("0")->toolTip() == "Pattern 0");
    Scenario::toggleFollowsScenes(*r.proc->patternSelect, r.doc->context());
    r.settle();
    CHECK(button("0 - Verse")->toolTip() == "0 - Verse");
    CHECK(button("1 - Outro")->toolTip() == "1 - Outro");
    CHECK(r.view->minimumHeight() == height);
    CHECK(Scenario::scenePatterns(*r.proc->patternSelect) == std::vector{0, 1});
    // Over the steps and the rate
    CHECK(
        button("0 - Verse")->mapTo(r.editor, QPoint{}).y()
        < button("Copy")->mapTo(r.editor, QPoint{}).y());

    // As in the bar of the effect sequencer
    const auto& style = Process::GridStyle::instance();
    const auto fill = [&](const QString& text) {
      return button(text)->grab().toImage().pixelColor(3, 3).rgb();
    };
    const auto looks = Scenario::patternTabs(*r.proc->patternSelect);
    CHECK(fill("0 - Verse") == looks[0].ground(true, false).rgb());
    CHECK(looks[0].ground(true, false) != style.on);
    CHECK(fill("1 - Outro") == style.cell[0].rgb());
    CHECK(fill("Rings") == style.cell[0].rgb());

    CHECK(r.view->patternRect(0).isEmpty());
    score::test::check_pattern_bank(*r.editor, *r.proc, itv, r.doc->commandStack());
    CHECK(button("Rings")->grab().toImage().pixelColor(3, 3).rgb()
          == Process::GridStyle::instance().cell[0].rgb());
  });
}

TEST_CASE(
    "patternist: a layer has its patterns over its lanes", "[midi][pattern][scenes][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);
    auto& stack = doc->commandStack();
    const CommandDispatcher<> disp{doc->context().commandStack};
    auto list = proc->patterns();
    list.resize(2, list[0]);
    list[1].name = "Fill";
    disp.submit(new Patternist::UpdatePatterns{*proc, list});

    QGraphicsScene scene;
    auto view = new Patternist::View{*proc, nullptr};
    scene.addItem(view);
    view->setWidth(600.);
    view->setHeight(200.);
    Patternist::Controller controller{*proc, doc->context(), nullptr};
    controller.attach(*view);
    const auto send = [&](QPointF at) {
      for(auto t : {QEvent::GraphicsSceneMousePress, QEvent::GraphicsSceneMouseRelease})
      {
        QGraphicsSceneMouseEvent ev{t};
        ev.setPos(at);
        ev.setScenePos(view->mapToScene(at));
        ev.setButton(Qt::LeftButton);
        ev.setButtons(Qt::LeftButton);
        scene.sendEvent(view, &ev);
      }
    };

    REQUIRE(!view->patternRect(1).isEmpty());
    CHECK(view->patternRect(0).x() == 0.);
    CHECK(view->patternRect(1).bottom() < view->laneRect(0).y());
    CHECK(view->patternAt(view->patternRect(1).center()) == 1);
    CHECK(view->patternAt(view->laneRect(0).center()) == -1);

    const int n = stack.currentIndex();
    send(view->patternRect(1).center());
    CHECK(proc->currentPattern() == 1);
    CHECK(stack.currentIndex() == n + 1);
    // The + is after the last one: a copy of the one that is shown
    send(view->patternRect(1).center() + QPointF{view->patternRect(1).width() / 2. + 12., 0.});
    REQUIRE(proc->patterns().size() == 3);
    CHECK(proc->currentPattern() == 2);
    CHECK(proc->patterns()[2].lanes == proc->patterns()[1].lanes);
    CHECK(stack.currentIndex() == n + 2);
    stack.undo();
    stack.undo();
    CHECK(proc->patterns().size() == 2);
    CHECK(proc->currentPattern() == 0);

    // In time too
    const auto place = view->patternRect(1);
    view->setMode(Patternist::View::Mode::Timeline);
    CHECK(view->patternRect(1) == place);
    view->setMode(Patternist::View::Mode::Fit);

    // What plays, and what comes next
    const auto tab = [&](int i) {
      QImage img{view->patternRect(i).size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      scene.render(&p, img.rect(), view->mapRectToScene(view->patternRect(i)));
      return img;
    };
    const auto rest = tab(1);
    proc->execPattern(1, -1);
    const auto playing = tab(1);
    CHECK(playing != rest);
    proc->execPattern(0, 1);
    while(Scenario::sceneBlink())
      score::test::run_events_for(10);
    CHECK(tab(1) != rest);
    CHECK(tab(1) != playing);
    proc->execPattern(-1, -1);
    CHECK(tab(1) == rest);

    // What launches it is in the tab: it plays, as a scene does
    {
      auto& exec
          = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
      auto& around = score::test::base_interval(*doc);
      int current = -1;
      QObject player;
      QObject::connect(
          proc, &Patternist::ProcessModel::execPattern, &player,
          [&](int p, int) { current = p; });
      const auto plays = [&](int n) {
        for(int i = 0; i < 100 && current != n; i++)
          score::test::run_events_for(20);
        const bool res = current == n && around.executing();
        exec.stopDocument();
        score::test::run_events_for(200);
        REQUIRE(!around.executing());
        return res;
      };
      const auto launch = Scenario::PatternTab::launchRect(view->patternRect(1)).center();
      std::vector<int> asked;
      QObject receiver;
      QObject::connect(
          proc, &Patternist::ProcessModel::patternAsked, &receiver,
          [&](int p) { asked.push_back(p); });
      send(launch);
      CHECK(proc->currentPattern() == 1);
      CHECK(plays(1));
      send(launch);
      CHECK(asked == std::vector{1});
      CHECK(plays(1));
      stack.undo();
      CHECK(proc->currentPattern() == 0);
    }

    // The menu of a tab, as in the effect sequencer
    auto& itv = score::test::base_interval(*doc);
    disp.submit(new Scenario::Command::AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new Scenario::Command::AddScene{itv, QStringLiteral("Chorus")});
    Scenario::toggleFollowsScenes(*proc->patternSelect, doc->context());
    constexpr double limit = 3. * Scenario::PatternRow::Height;
    for(double height : {200., limit})
    {
      CAPTURE(height);
      view->setHeight(height);
      REQUIRE(!view->patternRect(1).isEmpty());
      score::test::check_scene_tabs(*proc, itv, stack, tab, [&](int i) {
        send(view->patternRect(i).center());
      });
    }
    // A pattern playing without its scene really does have a bottom mark.
    const auto stopped = tab(0);
    proc->execPattern(0, 1);
    const auto marked = tab(0);
    const auto ink = Process::GridStyle::instance().buttonText(true).rgb();
    CHECK(marked.pixel(8, marked.height() - 1) == ink);
    CHECK(marked.pixel(8, marked.height() - 2) == ink);
    CHECK(marked.pixel(1, marked.height() - 1) == stopped.pixel(1, stopped.height() - 1));
    const auto next = tab(1);
    CHECK(next.pixel(3, next.height() - 1) != next.pixel(6, next.height() - 1));
    proc->execPattern(-1, -1);
    CHECK(tab(0) == stopped);
    const auto where = view->patternRect(1).center();
    view->setHeight(limit - 1.);
    CHECK(view->patternRect(1).isEmpty());
    CHECK(view->patternAt(where) == -1);
    view->setHeight(200.);
    stack.undo(); // Follow the scenes
    stack.undo(); // Chorus

    controller.typeName = [&](int i) { controller.renameTab(i, "Break"); };
    const auto entry = [&](int tab, const QString& text, auto f) {
      QMenu menu;
      controller.fillPatternMenu(menu, tab);
      QStringList texts;
      QAction* found{};
      for(auto act : menu.actions())
        if(!act->isSeparator())
        {
          texts << act->text();
          if(act->text() == text)
            found = act;
        }
      if(!text.isEmpty())
      {
        REQUIRE(found);
        f(*found);
      }
      return texts;
    };
    const auto trigger = [](QAction& act) { act.trigger(); };
    CHECK(
        entry(1, {}, trigger)
        == QStringList{
            "Step length of the pattern", "Rename the pattern", "Copy the pattern",
            "Paste the pattern", "Duplicate the pattern", "Add an empty pattern",
            "Remove the pattern", "Follow the scenes"});
    entry(1, "Rename the pattern", trigger);
    CHECK(proc->patterns()[1].name == "Break");
    CHECK(proc->patterns()[0].name.isEmpty());

    entry(1, "Follow the scenes", trigger);
    CHECK(Scenario::scenePatterns(*proc->patternSelect) == std::vector{0});
    // The second one has no scene
    REQUIRE(controller.tabs().size() == 2);
    CHECK(controller.tabs()[1].text == "(1 - Break)");
    entry(1, "Give to", [](QAction& act) { act.menu()->actions()[0]->trigger(); });
    CHECK(proc->patterns().size() == 1);
    CHECK(proc->patterns()[0].name == "Break");
    stack.undo();
    CHECK(
        entry(0, {}, trigger)
        == QStringList{
            "Same as", "Duplicate the scene", "Rename the scene", "Remove the scene",
            "Step length of the pattern", "Copy the pattern", "Paste the pattern",
            "Clear the pattern", "Launch only this one", "Follow the scenes"});
    entry(0, "Rename the scene", trigger);
    CHECK(itv.scenes()->scenes[0].name == "Break");
    entry(0, "Duplicate the scene", trigger);
    CHECK(itv.scenes()->scenes.size() == 2);
    CHECK(proc->patterns().size() == 3);
    entry(1, "Remove the scene", trigger);
    CHECK(itv.scenes()->scenes.size() == 1);
    CHECK(proc->patterns().size() == 2);

    // "+", then undo: the one shown before
    stack.undo();
    controller.selectTab(0);
    const int shown = proc->shownPattern();
    controller.addTab();
    CHECK(itv.scenes()->scenes.size() == 3);
    CHECK(proc->shownPattern() != shown);
    stack.undo();
    CHECK(proc->shownPattern() == shown);
    CHECK(controller.shownTab() == 0);

    // Where the lanes need all the room
    view->setHeight(40.);
    CHECK(view->patternRect(0).isEmpty());
    CHECK(view->laneRect(0).y() < 5.);
  });
}

TEST_CASE(
    "patternist: a fast drag draws the steps it goes over", "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    auto p = r.pattern();
    p.lanes.resize(4, p.lanes[0]);
    for(Lane& l : p.lanes)
      std::ranges::fill(l.pattern, Note::Rest);
    CommandDispatcher<>{r.doc->context().commandStack}.submit(
        new Patternist::UpdatePattern{*r.proc, r.proc->currentPattern(), p});
    r.settle();
    auto& stack = r.doc->commandStack();
    const auto mouse = [&](QEvent::Type t, QPointF pos, Qt::KeyboardModifiers mods) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(r.view->mapToScene(pos));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      ev.setModifiers(mods);
      r.view->scene()->sendEvent(r.view, &ev);
    };
    const auto drag = [&](auto path, int moves, Qt::KeyboardModifiers mods) {
      mouse(QEvent::GraphicsSceneMousePress, path(0.), mods);
      for(int i = 1; i <= moves; i++)
        mouse(QEvent::GraphicsSceneMouseMove, path(double(i) / moves), mods);
      mouse(QEvent::GraphicsSceneMouseRelease, path(1.), mods);
    };
    const auto changed = [&](const Pattern& before) {
      int n = 0;
      const auto& now = r.pattern();
      for(std::size_t l = 0; l < now.lanes.size(); l++)
        for(std::size_t i = 0; i < now.lanes[l].pattern.size(); i++)
          n += now.lanes[l].pattern[i] != before.lanes[l].pattern[i];
      return n;
    };
    // What a mouse that stops everywhere draws, and a single move
    const auto same = [&](auto path, int least, Qt::KeyboardModifiers mods) {
      const auto before = r.pattern();
      drag(path, 3000, mods);
      const auto expected = r.pattern();
      stack.undo();
      REQUIRE(r.pattern() == before);
      const int n = stack.currentIndex();
      drag(path, 1, mods);
      CHECK(r.pattern() == expected);
      CHECK(changed(before) >= least);
      CHECK(stack.currentIndex() == n + 1);
    };

    const double w = r.view->width();
    const auto line = [](QPointF a, QPointF b) {
      return [=](double t) { return a + (b - a) * t; };
    };
    const double top = 30.;
    same(line({w * 0.4, top}, {w * 0.9, top}), 5, {});
    same(line({w * 0.8, top}, {w * 0.5, top}), 3, {});
    same(line({w * 0.4, top}, {w * 0.9, top}), 5, Qt::ShiftModifier);
    same(line({w * 0.3, top}, {w * 0.95, top + 80.}), 12, {});

    // The values under the steps, along the line
    for(int i = 0; i < 4; i++)
      stack.undo();
    REQUIRE(r.pattern() == p);
    const auto bars = [&](QPointF from, QPointF to) {
      const auto before = r.pattern();
      drag(line(from, to), 3000, {});
      const auto expected = r.pattern();
      stack.undo();
      const int n = stack.currentIndex();
      drag(line(from, to), 1, {});
      CHECK(stack.currentIndex() == n + 1);
      const auto& values = r.pattern().lanes[0].params;
      int edited = 0;
      for(std::size_t i = 0; i < values.size(); i++)
      {
        CHECK(std::abs(values[i].velocity - expected.lanes[0].params[i].velocity) < 0.06);
        edited += values[i].velocity != before.lanes[0].params[i].velocity;
      }
      CHECK(edited >= 5);
      stack.undo();
    };
    r.view->setSelectedLane(0);
    const double low = r.view->height() - 12., high = r.view->height() - 70.;
    bars({w * 0.4, low}, {w * 0.9, high});
    bars({w * 0.9, low}, {w * 0.4, high});

    // Around the rings, on the same one
    r.editor->resize(1100, 700);
    r.settle();
    REQUIRE(r.view->height() * 0.3 < 200.);
    r.view->setRings(true);
    double header = 0.;
    while(r.view->headerLaneAt({header, 30.}) == 0)
      header += 1.;
    const QRectF area{
        header + 6., 18., r.view->width() - 2. - header - 6.,
        r.view->height() * 0.7 - 2. - 8. - 18.};
    const double radius = std::min(area.width(), area.height()) / 2. - 26.;
    const auto before = r.pattern();
    same(
        [&](double t) {
      const double a = 2. * M_PI * (0.03 + 0.4 * t);
      return area.center() + radius * QPointF{std::sin(a), -std::cos(a)};
    }, 5, {});
    for(std::size_t l = 1; l < before.lanes.size(); l++)
      CHECK(r.pattern().lanes[l].pattern == before.lanes[l].pattern);
  });
}

TEST_CASE(
    "patternist: the tab of a pattern has a menu for it", "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    auto& stack = r.doc->commandStack();
    const auto tab = [&](int i) -> QToolButton* {
      for(auto b : r.editor->findChildren<QToolButton*>())
        if(b->text() == QString::number(i))
          return b;
      return nullptr;
    };
    const auto choose = [&](int i, const QString& text) {
      REQUIRE(tab(i));
      bool found = false;
      QTimer::singleShot(0, r.editor, [&] {
        const auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if(!menu)
          return;
        for(auto act : menu->actions())
          if(act->text() == text)
          {
            found = true;
            act->trigger();
            break;
          }
        menu->close();
      });
      const QPoint pos = tab(i)->rect().center();
      QContextMenuEvent ev{QContextMenuEvent::Mouse, pos, tab(i)->mapToGlobal(pos)};
      QApplication::sendEvent(tab(i), &ev);
      r.settle();
      REQUIRE(found);
    };
    const auto lit = [&](int i) {
      int n = 0;
      for(const auto& l : r.proc->patterns()[i].lanes)
        n += std::ranges::count_if(l.pattern, [](Note s) { return s != Note::Rest; });
      return n;
    };
    r.click("Random steps");
    REQUIRE(lit(0) > 0);

    // The button keeps what it did
    r.click("+");
    REQUIRE(r.proc->patterns().size() == 2);
    CHECK(r.proc->patterns()[1].lanes == r.proc->patterns()[0].lanes);

    const int n = stack.currentIndex();
    choose(0, "Add an empty pattern");
    CHECK(stack.currentIndex() == n + 1);
    REQUIRE(r.proc->patterns().size() == 3);
    CHECK(r.proc->currentPattern() == 1);
    CHECK(lit(1) == 0);
    CHECK(r.proc->patterns()[1].lanes.size() == r.proc->patterns()[0].lanes.size());
    CHECK(lit(2) == lit(0));

    // The one clicked, not the one shown
    choose(0, "Duplicate the pattern");
    REQUIRE(r.proc->patterns().size() == 4);
    CHECK(lit(1) == lit(0));
    CHECK(lit(2) == 0);
    choose(2, "Remove the pattern");
    REQUIRE(r.proc->patterns().size() == 3);
    CHECK(r.proc->currentPattern() == 1);
    CHECK(lit(2) > 0);
    for(int i = 0; i < 3; i++)
      stack.undo();
    CHECK(r.proc->patterns().size() == 2);
  });
}

TEST_CASE("patternist: a lane is duplicated and the pattern renamed with the keys of the other grids", "[midi][pattern][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    auto& stack = r.doc->commandStack();
    {
      auto p = r.pattern();
      while(p.lanes.size() < 3)
        REQUIRE(Patternist::addLane(p, -1) >= 0);
      CommandDispatcher<>{r.doc->context().commandStack}
          .submit<Patternist::UpdatePattern>(*r.proc, r.proc->currentPattern(), p);
    }
    r.click("Random steps");
    r.view->setSelectedLane(1);
    r.view->setFocus();
    const auto press = [&](int key, Qt::KeyboardModifiers mods = {}) {
      QKeyEvent ask{QEvent::ShortcutOverride, key, mods};
      ask.setAccepted(false);
      r.view->scene()->sendEvent(r.view, &ask);
      QKeyEvent ev{QEvent::KeyPress, key, mods};
      ev.setAccepted(false);
      r.view->scene()->sendEvent(r.view, &ev);
      CHECK(ask.isAccepted() == ev.isAccepted());
      return ev.isAccepted();
    };
    const auto before = r.pattern();
    REQUIRE(before.lanes.size() > 2);
    const int n = stack.currentIndex();
    CHECK(press(Qt::Key_D, Qt::ControlModifier));
    CHECK(stack.currentIndex() == n + 1);
    REQUIRE(r.pattern().lanes.size() == before.lanes.size() + 1);
    CHECK(r.view->selectedLane() == 2);
    const auto &from = r.pattern().lanes[1], &copy = r.pattern().lanes[2];
    CHECK(from == before.lanes[1]);
    CHECK(copy.pattern == from.pattern);
    CHECK(copy.params == from.params);
    CHECK(copy.note != from.note);
    stack.undo();
    CHECK(r.pattern() == before);

    // Those of master stay as they are: M chooses a tool, the arrows scroll
    for(int k : {Qt::Key_M, Qt::Key_Up, Qt::Key_Down, Qt::Key_D})
      CHECK_FALSE(press(k));
    CHECK(stack.currentIndex() == n);

    // Several of them, from the window
    r.view->setSelectedLanes({0, 2});
    for(auto s : r.editor->findChildren<QShortcut*>())
      if(s->key() == QKeySequence{Qt::CTRL | Qt::Key_D})
        s->activated();
    CHECK(stack.currentIndex() == n + 1);
    REQUIRE(r.pattern().lanes.size() == before.lanes.size() + 2);
    CHECK(r.view->selectedLanes() == std::vector{1, 4});
    CHECK(r.pattern().lanes[1].pattern == before.lanes[0].pattern);
    CHECK(r.pattern().lanes[4].pattern == before.lanes[2].pattern);

    r.editor->activateWindow();
    r.settle();
    CHECK(press(Qt::Key_F2));
    const auto name = qobject_cast<QLineEdit*>(r.editor->focusWidget());
    REQUIRE(name);
    CHECK(name->placeholderText() == "Name");
  });
}

TEST_CASE("patternist: the steps are there beside the lane panel, in a small window too", "[midi][pattern][ui]")
{
  const bool rings = GENERATE(false, true);
  const int lanes = GENERATE(1, 3, 8);
  const QSize size = GENERATE(QSize{430, 470}, QSize{336, 450}, QSize{320, 421}, QSize{900, 600});
  CAPTURE(rings, lanes, size.width());
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    editor_rig r{ctx};
    Pattern p = r.pattern();
    p.length = 16;
    p.lanes.clear();
    for(int i = 0; i < lanes; i++)
    {
      p.lanes.push_back(lane(36 + i, std::vector<Note>(16, Note::Rest)));
      for(int k = 0; k < 16; k += 4)
        p.lanes.back().pattern[k] = Note::Note;
    }
    CommandDispatcher<>{r.doc->context().commandStack}
        .submit<Patternist::UpdatePattern>(*r.proc, r.proc->currentPattern(), p);
    r.view->setSelectedLane(0);
    r.view->setRings(rings);
    r.editor->resize(size);
    r.settle();
    const auto button = r.editor->findChild<QToolButton*>("ShowLanePanel");
    REQUIRE(button);
    if(size.width() < 900)
      button->click();
    r.settle();
    REQUIRE(r.editor->lanePanel()->isVisible());

    // The hits of the first lane, over its bars
    const auto img = r.graphics->grab().toImage();
    const auto note = Process::GridStyle::instance().accent;
    const int left = int(r.view->headerWidth()) + 2;
    const int bottom = int(r.view->height() * 0.65);
    int hits = 0;
    for(int y = 0; y < std::min(bottom, img.height()); y++)
      for(int x = left; x < img.width(); x++)
      {
        const auto c = img.pixelColor(x, y);
        hits += std::abs(c.red() - note.red()) + std::abs(c.green() - note.green())
                    + std::abs(c.blue() - note.blue())
                < 40;
      }
    CHECK(hits > 60);
    // And room for each of the sixteen
    CHECK((r.view->width() - r.view->headerWidth()) / 16. > 6.);

    // The window can be as small as before without it
    if(size.width() < 900)
    {
      button->click();
      r.settle();
      r.editor->resize(size);
      r.settle();
      CHECK(r.editor->width() == size.width());
    }
  });
}

TEST_CASE("patternist: a pattern is copied from its tab", "[midi][pattern][ui][copy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = add_pattern_process(*doc);
    REQUIRE(proc);
    Pattern a;
    a.length = 4;
    a.division = 16;
    a.name = "Intro";
    a.lanes = {lane(40, {Note::Note, Note::Rest, Note::Rest, Note::Rest})};
    auto b = a;
    b.name = "Fill";
    b.lanes = {lane(41, {Note::Rest, Note::Note, Note::Note, Note::Rest})};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Patternist::ReplacePatterns>(*proc, std::vector{a, b}, 0);

    QGraphicsScene scene;
    auto view = new Patternist::View{*proc, nullptr};
    scene.addItem(view);
    view->setWidth(400.);
    view->setHeight(120.);
    Patternist::Controller controller{*proc, doc->context(), nullptr};
    controller.attach(*view);
    const auto click = [&](QPointF on) {
      for(auto t : {QEvent::GraphicsSceneMousePress, QEvent::GraphicsSceneMouseRelease})
      {
        QGraphicsSceneMouseEvent ev{t};
        ev.setPos(on);
        ev.setScenePos(view->mapToScene(on));
        ev.setButton(Qt::LeftButton);
        scene.sendEvent(view, &ev);
      }
    };
    const auto names = [&] {
      QStringList res;
      for(auto& p : proc->patterns())
        res.push_back(p.name);
      return res;
    };
    auto& stack = doc->commandStack();
    const int n = stack.currentIndex();
    click(view->patternRect(0).center());
    REQUIRE(controller.copySelection(*view));
    REQUIRE(controller.pasteInto(*view));
    CHECK(stack.currentIndex() == n + 1);
    CHECK(names() == QStringList{"Intro", "", "Fill"});
    CHECK(proc->patterns()[1].lanes == proc->patterns()[0].lanes);
    CHECK(proc->patterns()[1].id != proc->patterns()[0].id);
    CHECK(proc->shownPattern() == 1);
    stack.undo();

    click(view->patternRect(0).center());
    REQUIRE(controller.copySelection(*view));
    REQUIRE(controller.cutSelection(*view));
    CHECK(names() == QStringList{"Fill"});
    click(view->patternRect(0).center());
    REQUIRE(controller.pasteInto(*view));
    CHECK(names() == QStringList{"Fill", "Intro"});

    // Once a lane is clicked, the edit actions are for it
    click({2., view->laneRect(0).center().y()});
    REQUIRE(controller.copySelection(*view));
    REQUIRE(controller.cutSelection(*view));
    CHECK(proc->patterns().size() == 2);
  });
}
