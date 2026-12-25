#include <Fx/Looper/MidiLooper.hpp>

#include <ossia/dataflow/execution_state.hpp>

#include <libremidi/reader.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include "AllocCounter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <random>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

using Catch::Approx;

namespace
{
using Looper = Nodes::MidiLooper::Node;
using LoopMode = Looper::LoopMode;
using Passthrough = Looper::Passthrough;
using OverdubMode = Looper::OverdubMode;
using HeldNotes = Looper::HeldNotes;

struct out_note
{
  int64_t at; //!< frame on the harness' count
  bool on;
  int channel;
  int pitch;
};

//! Drives the MIDI looper like the ossia binding does: one tick per buffer,
//! input timestamps relative to the tick.
struct midi_harness
{
  Looper node;
  ossia::execution_state st;
  int buffer_size{64};
  int64_t now{0};
  double tempo{120.};
  //! Ticks carry their place in the bars, 4/4 from the start, for the grid.
  bool musical{false};
  std::vector<libremidi::message> pending;
  std::vector<libremidi::message> controls_out;
  std::vector<out_note> out;

  explicit midi_harness(int bs = 64, int rate = 48000)
      : buffer_size{bs}
  {
    st.sampleRate = rate;
    st.bufferSize = bs;
    st.modelToSamplesRatio = 1.;
    st.samplesToModelRatio = 1.;
    node.ossia_state = {&st};
    node.inputs.quantif.value = halp::grid_value{};
    node.inputs.late.value = 0;
    node.inputs.grace.value = 0;
    // The cases here were written when a change of mode read the loop from
    // its start and the two oldest passes merged past Max layers.
    node.inputs.start_from = Nodes::Looper::StartFrom::LoopStart;
    node.inputs.at_max_layers = Nodes::Looper::AtMaxLayers::MergeOldest;
    node.inputs.passthrough = Passthrough::None;
    // And when a note held across the loop's end carried on from its start.
    node.inputs.held = HeldNotes::Wrap;
    node.inputs.midi.midi_messages.reserve(64);
    node.outputs.midi.midi_messages.reserve(1024);
  }

  void note_on(int pitch, int at = 0, int vel = 100, int ch = 1)
  {
    auto m = libremidi::channel_events::note_on(ch, pitch, vel);
    m.timestamp = at;
    pending.push_back(m);
  }
  void note_off(int pitch, int at = 0, int ch = 1)
  {
    auto m = libremidi::channel_events::note_off(ch, pitch, 0);
    m.timestamp = at;
    pending.push_back(m);
  }
  void cc(int control, int value, int at = 0, int ch = 1)
  {
    auto m = libremidi::channel_events::control_change(ch, control, value);
    m.timestamp = at;
    pending.push_back(m);
  }

  ossia::token_request tick(int64_t frames)
  {
    ossia::token_request tk;
    tk.prev_date = ossia::time_value{now};
    tk.date = ossia::time_value{now + frames};
    tk.start_sample = 0;
    tk.length_sample = frames;
    tk.tempo = tempo;
    if(musical)
    {
      const double qps = tempo / 60. / st.sampleRate;
      tk.musical_start_position = now * qps;
      tk.musical_end_position = (now + frames) * qps;
      tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
      tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
      // The engine's clock is at the end of the buffer while it runs.
      st.samples_since_start = now + frames;
    }
    return tk;
  }

  void run(int64_t frames = -1)
  {
    if(frames < 0)
      frames = buffer_size;
    auto& in = node.inputs.midi.midi_messages;
    in.clear();
    for(auto& m : pending)
      in.push_back(m);
    pending.clear();
    node.outputs.midi.midi_messages.clear();
    node(tick(frames));
    for(auto& m : node.outputs.midi.midi_messages)
    {
      const auto kind = mtk::classify(m);
      if(kind == mtk::midi_kind::note_on || kind == mtk::midi_kind::note_off)
        out.push_back(
            {now + m.timestamp, kind == mtk::midi_kind::note_on, mtk::channel_of(m),
             m.bytes[1]});
      else
        controls_out.push_back(m);
    }
    now += frames;
  }

  void run_frames(int64_t total)
  {
    while(total > 0)
    {
      const int64_t n = std::min<int64_t>(buffer_size, total);
      run(n);
      total -= n;
    }
  }

  std::vector<out_note> ons() const
  {
    std::vector<out_note> r;
    for(auto& n : out)
      if(n.on)
        r.push_back(n);
    return r;
  }
  std::vector<out_note> offs() const
  {
    std::vector<out_note> r;
    for(auto& n : out)
      if(!n.on)
        r.push_back(n);
    return r;
  }

  void press(auto& button)
  {
    button.value.emplace();
    run();
    button.value.reset();
  }
};

//! Records a loop of `len` frames with the notes `f` plays, then plays it.
void record(midi_harness& h, int64_t len, auto f)
{
  h.node.inputs.mode = LoopMode::Record;
  f(h);
  h.run_frames(len);
  h.node.inputs.mode = LoopMode::Play;
}
}

TEST_CASE("MIDI looper: a recorded phrase comes back at the same place every loop",
          "[fx][midi][looper]")
{
  midi_harness h;
  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 40);
  });
  // The first note-on was 10 frames into the first buffer, the note-off 40.
  // 3 more notes along the loop.
  REQUIRE(h.node.loop.note_count == 1);
  REQUIRE(h.node.loop.length == 640);

  const int64_t start = h.now;
  h.out.clear();
  h.run_frames(640 * 100);

  const auto ons = h.ons();
  const auto offs = h.offs();
  REQUIRE(ons.size() == 100);
  REQUIRE(offs.size() == 100);
  for(int i = 0; i < 100; i++)
  {
    CHECK(ons[i].at == start + i * 640 + 10);
    CHECK(offs[i].at == start + i * 640 + 40);
    CHECK(ons[i].pitch == 60);
  }
}

TEST_CASE("MIDI looper: a note held across the loop's end wraps or is truncated",
          "[fx][midi][looper]")
{
  for(auto held : {HeldNotes::Wrap, HeldNotes::Truncate})
  {
    midi_harness h;
    h.node.inputs.held = held;
    h.node.inputs.mode = LoopMode::Record;
    h.run_frames(500);
    h.note_on(64, 0); // at 500
    h.run_frames(140);
    // Recording ends at 640 with the key still down; let go 60 frames later.
    h.node.inputs.mode = LoopMode::Play;
    h.run(60);
    h.note_off(64, 0);
    h.run(4);
    REQUIRE(h.node.loop.length == 640);
    REQUIRE(h.node.loop.note_count == 1);
    CHECK(h.node.loop.notes[0].length == 200);

    h.out.clear();
    const int64_t start = h.now; // loop position 64
    h.run_frames(640 * 2);
    const auto ons = h.ons();
    const auto offs = h.offs();
    REQUIRE(ons.size() >= 1);
    REQUIRE(offs.size() >= 1);
    // The note-on is at loop position 500.
    CHECK(ons[0].at == start + (500 - 64));
    if(held == HeldNotes::Wrap)
      CHECK(offs.front().at == start + (60 - 64 + 640)); // position 60 of the next round
    else
      CHECK(offs.front().at == start + (640 - 64)); // the loop's end
  }
}

TEST_CASE("MIDI looper: a note played just before the recording belongs to its start",
          "[fx][midi][looper]")
{
  midi_harness h{64, 1000}; // a frame is a millisecond
  h.node.inputs.grace.value = 60;
  h.node.inputs.mode = LoopMode::Stop;
  h.note_on(60, 30); // 34 ms before the recording starts
  h.run();
  h.node.inputs.mode = LoopMode::Record;
  h.note_off(60, 20);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run();

  REQUIRE(h.node.loop.note_count == 1);
  CHECK(h.node.loop.notes[0].start == 0);
}

TEST_CASE("MIDI looper: replace silences a pitch of earlier passes where the pass went, "
          "merge keeps it",
          "[fx][midi][looper]")
{
  for(auto mode : {OverdubMode::Merge, OverdubMode::Replace})
  {
    midi_harness h;
    h.node.inputs.overdub_mode = mode;
    h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
    record(h, 640, [](midi_harness& h) {
      h.note_on(60, 10);
      h.note_off(60, 20);
    });
    // Pass 2: over the whole loop, plays 60 at 300.
    h.node.inputs.mode = LoopMode::Overdub;
    h.run_frames(300);
    h.note_on(60, 0);
    h.run(10);
    h.note_off(60, 0);
    h.run_frames(330);
    h.node.inputs.mode = LoopMode::Play;
    h.run();

    h.out.clear();
    h.run_frames(640);
    const auto ons = h.ons();
    if(mode == OverdubMode::Merge)
      CHECK(ons.size() == 2);
    else
      CHECK(ons.size() == 1);
  }
}

TEST_CASE("MIDI looper: an overdub moving one controller leaves the others alone",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) {
    h.cc(1, 10, 5);
    h.cc(74, 20, 6);
  });
  h.node.inputs.mode = LoopMode::Overdub;
  h.cc(74, 99, 5);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run();

  h.controls_out.clear();
  h.run_frames(640);
  int cc1 = 0, cc74_old = 0, cc74_new = 0;
  for(auto& m : h.controls_out)
  {
    if(m.bytes[1] == 1)
      cc1++;
    if(m.bytes[1] == 74 && m.bytes[2] == 20)
      cc74_old++;
    if(m.bytes[1] == 74 && m.bytes[2] == 99)
      cc74_new++;
  }
  CHECK(cc1 == 1);
  CHECK(cc74_old == 0);
  CHECK(cc74_new == 1);
}

TEST_CASE("MIDI looper: undo hides a pass and redo brings it back", "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 10);
  h.note_off(67, 20);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.count == 2);

  h.press(h.node.inputs.undo);
  h.out.clear();
  h.run_frames(640);
  CHECK(h.ons().size() == 1);

  h.press(h.node.inputs.redo);
  h.out.clear();
  h.run_frames(640);
  CHECK(h.ons().size() == 2);
}

TEST_CASE("MIDI looper: quantize pulls the notes to the grid and keeps the recording",
          "[fx][midi][looper]")
{
  midi_harness h{64, 48000};
  // A sixteenth at 120 bpm and 48 kHz is 6000 frames.
  h.node.inputs.grid.value = halp::grid_value::note(1.f / 16.f);
  h.node.inputs.strength.value = 1.f;
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(5900);
  h.note_on(60, 0); // at 5900, 100 frames early
  h.run(64);
  h.note_off(60, 0);
  h.run_frames(24000 - 5964);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.length == 24000);

  h.out.clear();
  const int64_t start = h.now; // loop position 64
  h.run_frames(24000);
  const auto ons = h.ons();
  REQUIRE(ons.size() == 1);
  CHECK(ons[0].at == start + 6000 - 64);
  CHECK(h.node.loop.notes[0].start == 5900);
}

TEST_CASE("MIDI looper: stopping the process ends the notes the loop was playing",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run_frames(576);
  h.note_off(60, 24); // frame 600
  h.run_frames(64);
  h.node.inputs.mode = LoopMode::Play;
  h.out.clear();
  h.run(64); // plays the note-on
  REQUIRE(h.ons().size() == 1);

  h.node.stop();
  // The host runs one empty tick after the process stops.
  ossia::token_request tk = h.tick(0);
  h.node.outputs.midi.midi_messages.clear();
  h.node(tk);
  int offs = 0;
  for(auto& m : h.node.outputs.midi.midi_messages)
    offs += mtk::classify(m) == mtk::midi_kind::note_off;
  CHECK(offs == 1);
}

TEST_CASE("MIDI looper: nothing is allocated while recording, overdubbing and playing",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.passthrough = Passthrough::Full;
  h.pending.reserve(64);
  h.out.reserve(100000);
  h.controls_out.reserve(100000);

  int allocated = 0;
  {
    alloc_counter::scope counter;
    h.node.inputs.mode = LoopMode::Record;
    for(int i = 0; i < 20; i++)
    {
      h.note_on(60 + i % 12, 3);
      h.cc(1, i, 4);
      h.note_off(60 + i % 12, 50);
      h.run();
    }
    h.node.inputs.mode = LoopMode::Overdub;
    for(int i = 0; i < 40; i++)
    {
      h.note_on(48 + i % 12, 3);
      h.note_off(48 + i % 12, 50);
      h.run();
    }
    h.node.inputs.mode = LoopMode::Play;
    for(int i = 0; i < 40; i++)
      h.run();
    h.press(h.node.inputs.undo);
    h.press(h.node.inputs.redo);
    h.press(h.node.inputs.clear);
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
}

TEST_CASE("MIDI looper: a take is a MIDI file as long as the loop",
          "[fx][midi][looper][takes]")
{
  Nodes::Looper::midi_export e;
  e.rate = 48000.;
  e.tempo = 90.;
  // Four bars at 90 bpm: 16 quarters.
  const double fpq = 48000. * 60. / 90.;
  e.length = int64_t(16 * fpq);
  e.notes[0] = {.start = 0, .length = int64_t(fpq), .channel = 1, .pitch = 60, .velocity = 100, .pass = 0, .replaced_by = 0};
  e.notes[1] = {.start = int64_t(15.5 * fpq), .length = int64_t(fpq), .channel = 2, .pitch = 62, .velocity = 90, .pass = 0, .replaced_by = 0};
  e.note_count = 2;

  const auto bytes = e.to_smf();
  libremidi::reader r{true};
  std::vector<uint8_t> raw(bytes.begin(), bytes.end());
  REQUIRE(r.parse(raw) != libremidi::reader::invalid);
  REQUIRE(r.tracks.size() == 1);
  CHECK(r.ticksPerBeat == Approx(480.));
  // 16 quarters: 8 seconds of score's time.
  CHECK(r.get_end_time() == Approx(16. * 480.));

  int ons = 0;
  int last_on_tick = -1;
  for(auto& ev : r.tracks[0])
  {
    if(mtk::classify(ev.m) == mtk::midi_kind::note_on)
    {
      ons++;
      last_on_tick = ev.tick;
    }
  }
  // The second note wraps: its tail is a note at the start.
  CHECK(ons == 3);
  CHECK(last_on_tick == int(15.5 * 480));
}

TEST_CASE("MIDI looper: capture makes a loop of the last bars played",
          "[fx][midi][looper][capture]")
{
  midi_harness h{64, 1000}; // a bar is 2000 frames
  h.node.inputs.capture_bars.value = 1;
  h.node.inputs.mode = LoopMode::Stop;
  h.run_frames(448);
  h.note_on(60, 52); // frame 500
  h.run();
  h.run_frames(128);
  h.note_off(60, 60); // frame 700
  h.run();
  h.run_frames(768);
  h.note_on(64, 12); // frame 1484
  h.run();
  h.note_off(64, 20);
  h.run();
  while(h.now < 2048)
    h.run();

  h.node.inputs.capture.value.emplace();
  h.run();
  h.node.inputs.capture.value.reset();

  REQUIRE(h.node.loop.length == 2000);
  REQUIRE(h.node.loop.note_count == 2);
  // The loop is frames 48 to 2048.
  CHECK(h.node.loop.notes[0].start == 500 - 48);
  CHECK(h.node.loop.notes[0].length == 200);
  CHECK(h.node.loop.notes[1].start == 1484 - 48);
  CHECK(h.node.transport.actualMode == LoopMode::Play);
}

namespace
{
//! Stops the process the way the host does: the notes still sounding end in
//! one more, empty tick.
void stop_and_collect(midi_harness& h)
{
  h.node.stop();
  h.node.outputs.midi.midi_messages.clear();
  h.node(h.tick(0));
  for(auto& m : h.node.outputs.midi.midi_messages)
    if(mtk::classify(m) == mtk::midi_kind::note_off)
      h.out.push_back({h.now, false, 1, m.bytes[1]});
}

//! Every note-on has its note-off, by pitch.
bool balanced(const std::vector<out_note>& out)
{
  std::map<int, int> s;
  for(auto& n : out)
    s[n.pitch] += n.on ? 1 : -1;
  for(auto& [p, c] : s)
    if(c != 0)
      return false;
  return true;
}
}

TEST_CASE("MIDI looper: a note held longer than the loop ends once it is let go",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.passthrough = Passthrough::Full;
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(640 * 3); // still held
  h.note_off(60, 5);
  h.run();
  h.run_frames(640 * 3);
  stop_and_collect(h);
  CHECK(balanced(h.out));
}

TEST_CASE("MIDI looper: a note replaced while it sounds still ends",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 50);
  });
  h.run();
  h.out.clear();
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(600);
  // The loop's C4 starts at 10 of the next round; play C4 over it.
  h.run(32);
  h.note_on(60, 0);
  h.run(4);
  h.note_off(60, 0);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(640 * 2);
  stop_and_collect(h);
  // The note of the first pass played once, the one replacing it each round.
  CHECK(h.ons().front().at < h.ons()[1].at - 600);
  CHECK(balanced(h.out));
}

TEST_CASE("MIDI looper: quantizing the ends never makes a note vanish",
          "[fx][midi][looper]")
{
  // A sixteenth is 6000 frames. A 400-frame note around a grid point has its
  // start and its end pulled to the same point: it keeps its length.
  midi_harness h{64, 48000};
  h.node.inputs.grid.value = halp::grid_value::note(1.f / 16.f);
  h.node.inputs.strength.value = 1.f;
  h.node.inputs.quantize_ends.value = true;
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(5760);
  h.note_on(60, 0); // 5760
  h.run_frames(384);
  h.note_off(60, 16); // 6160
  h.run_frames(24000 - 6144);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.length == 24000);

  h.out.clear();
  const int64_t start = h.now; // loop position 64
  h.run_frames(24000);
  const auto ons = h.ons();
  const auto offs = h.offs();
  REQUIRE(ons.size() == 1);
  REQUIRE(offs.size() == 1);
  CHECK(ons[0].at == start + 6000 - 64);
  CHECK(offs[0].at - ons[0].at == 400);
}

TEST_CASE("MIDI looper: full passthrough lets the input through in every mode",
          "[fx][midi][looper][passthrough]")
{
  for(auto mode : {LoopMode::Stop, LoopMode::Play, LoopMode::Record, LoopMode::Overdub})
  {
    midi_harness h;
    h.node.inputs.passthrough = Passthrough::Full;
    h.node.inputs.mode = mode;
    h.run();
    h.out.clear();
    h.note_on(62, 3);
    h.run();
    h.note_off(62, 5);
    h.run();
    INFO(int(mode));
    REQUIRE(h.out.size() == 2);
    CHECK(h.out[0].on);
    CHECK(h.out[0].pitch == 62);
    CHECK(!h.out[1].on);
  }
}

TEST_CASE("MIDI looper: overdubbing an empty loop records it", "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(60, 10);
  h.run();
  h.note_off(60, 20);
  h.run();
  h.run_frames(512);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  CHECK(h.node.loop.length == 640);
  CHECK(h.node.loop.note_count == 1);
}

TEST_CASE("MIDI looper: a take can be written as its mix, its passes, or both",
          "[fx][midi][looper][takes]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  auto writer = std::make_shared<Nodes::Looper::take_writer>();
  writer->folder = dir.path();
  writer->prefix = "m";
  writer->extension = "mid";
  h.node.writer = writer;
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    Looper::worker_t::work(std::move(job))(h.node);
  };
  h.node.inputs.exported.value = Nodes::Looper::TakeFiles::Layers;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;

  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 10);
  h.note_off(67, 20);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  for(int i = 0; i < 4; i++)
    h.run();

  const auto files = QDir{dir.path()}.entryList({"*.mid"}, QDir::Files, QDir::Name);
  CHECK(!files.contains("m-take2.mid"));
  REQUIRE(files.contains("m-take2-layer1.mid"));
  REQUIRE(files.contains("m-take2-layer2.mid"));

  auto pitches = [&](const char* name) {
    QFile f{dir.path() + "/" + name};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto bytes = f.readAll();
    libremidi::reader r;
    std::vector<uint8_t> raw(bytes.begin(), bytes.end());
    r.parse(raw);
    std::vector<int> res;
    for(auto& ev : r.tracks[0])
      if(mtk::classify(ev.m) == mtk::midi_kind::note_on)
        res.push_back(ev.m.bytes[1]);
    return res;
  };
  CHECK(pitches("m-take2-layer1.mid") == std::vector<int>{60});
  CHECK(pitches("m-take2-layer2.mid") == std::vector<int>{67});
}

TEST_CASE("MIDI looper: after a tempo change, the loop keeps its beats, and follows the "
          "tempo when asked",
          "[fx][midi][looper][tempo]")
{
  for(const bool follow : {false, true})
  {
    midi_harness h{64, 48000};
    h.node.inputs.follow_tempo.value = follow;
    h.node.inputs.grid.value = halp::grid_value::note(1.f / 16.f);
    h.node.inputs.strength.value = 1.f;
    h.node.inputs.mode = LoopMode::Record;
    h.run_frames(5900);
    h.note_on(60, 0); // 100 frames before the second sixteenth at 120
    h.run(64);
    h.note_off(60, 0);
    h.run_frames(24000 - 5964);
    h.node.inputs.mode = LoopMode::Play;
    h.run();

    // At 90, a sixteenth would be 8000 frames: quantize stays on the loop's
    // 6000. Following the tempo, the loop goes at 90 / 120 of its speed.
    h.tempo = 90.;
    h.out.clear();
    const int64_t start = h.now; // loop position 64
    h.run_frames(32000);
    const auto ons = h.ons();
    REQUIRE(!ons.empty());
    if(follow)
      CHECK(ons[0].at == start + int64_t((6000 - 64) / 0.75));
    else
      CHECK(ons[0].at == start + 6000 - 64);
  }
}

TEST_CASE("MIDI looper: following the tempo, a loop recorded at 120 lasts its bars at 60",
          "[fx][midi][looper][tempo]")
{
  midi_harness h{64, 48000};
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 0);
  h.run();
  h.note_off(60, 10);
  h.run();
  h.run_frames(48000 - 128); // one bar at 120
  h.node.inputs.mode = LoopMode::Play;
  h.run(); // the recording closes at 120
  h.tempo = 60.;
  h.out.clear();
  h.run_frames(96000 * 3);
  const auto ons = h.ons();
  REQUIRE(ons.size() == 3);
  CHECK(ons[1].at - ons[0].at == 96000);
  CHECK(ons[2].at - ons[1].at == 96000);
}

TEST_CASE("MIDI looper: an extending overdub makes the loop longer, the first pass "
          "repeating under it",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.past_end.value = Nodes::Looper::PastEnd::Extend;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.node.inputs.mode = LoopMode::Overdub;
  for(int i = 0; i < 40; i++) // four lengths
  {
    if(i == 25) // in the third length
    {
      h.note_on(67, 5);
      h.note_off(67, 15);
    }
    h.run();
  }
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  CHECK(h.node.loop.length == 2560);

  stop_and_collect(h);
  h.out.clear();
  h.node.inputs.mode = LoopMode::Play;
  h.node.stop();
  h.node(h.tick(0));
  h.run_frames(2560);
  int c4 = 0, g4 = 0;
  for(auto& n : h.ons())
    (n.pitch == 60 ? c4 : g4)++;
  CHECK(c4 == 4);
  CHECK(g4 == 1);

  h.press(h.node.inputs.undo);
  CHECK(h.node.loop.length == 640);
}

TEST_CASE("MIDI looper: an extending overdub stopped just past the end does not add a "
          "loop, on the grid and restarting",
          "[fx][midi][looper][musical]")
{
  // The defaults: the loop is read from its start on every change, and the
  // stop waits for the grid -- a bar, which the overdub has just grown the
  // loop by.
  midi_harness h{4800, 48000};
  h.musical = true;
  h.node.inputs.quantif.value = halp::grid_value::bars(1);
  h.node.inputs.late.value = 120;
  h.node.inputs.past_end.value = Nodes::Looper::PastEnd::Extend;
  const int64_t bar = 96000;

  h.node.inputs.mode = LoopMode::Stop;
  h.run_frames(bar);
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.note_off(60, 20);
  h.run_frames(bar);
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(2 * bar); // the loop grows on each of the two bar lines
  REQUIRE(h.node.loop.length == 3 * bar);

  // 100 ms past the bar line the loop last grew on: the stop is late.
  h.note_on(64, 10); // in the part the stop drops
  h.note_off(64, 20);
  h.run();
  h.node.inputs.mode = LoopMode::Play;
  h.run();

  CHECK(h.node.transport.actualMode == LoopMode::Play);
  CHECK(h.node.loop.length == 2 * bar);
  CHECK(h.node.transport.playbackPos == 2 * h.buffer_size);
  for(int i = 0; i < h.node.loop.note_count; i++)
    CHECK(h.node.loop.notes[i].pitch != 64);
}

TEST_CASE("MIDI looper: a note sounding in the part an extending overdub is cut back "
          "from ends when it is cut",
          "[fx][midi][looper][musical]")
{
  midi_harness h{4800, 48000};
  h.musical = true;
  h.node.inputs.quantif.value = halp::grid_value::bars(1);
  h.node.inputs.late.value = 120;
  h.node.inputs.past_end.value = Nodes::Looper::PastEnd::Extend;
  const int64_t bar = 96000;

  // A note of 20000 frames at the start of a loop of one bar.
  h.node.inputs.mode = LoopMode::Stop;
  h.run_frames(bar);
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run_frames(19200);
  h.note_off(60, 810);
  h.run_frames(bar - 19200);
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(2 * bar);
  REQUIRE(h.node.loop.length == 3 * bar);

  // 100 ms past the bar line the loop last grew on, the note sounds again.
  h.run();
  h.out.clear();
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.length == 2 * bar);

  // It ends with the part it was played in, not a round later.
  const int64_t cut = h.now;
  h.run_frames(bar / 2);
  const auto offs = h.offs();
  REQUIRE(offs.size() >= 1);
  CHECK(offs[0].pitch == 60);
  CHECK(offs[0].at <= cut);
  h.run_frames(4 * bar);
  for(auto& n : h.out)
    if(n.on)
    {
      h.out.erase(h.out.begin(), h.out.begin() + (&n - h.out.data()));
      break;
    }
  CHECK(h.out.size() % 2 == 0);
}

TEST_CASE("MIDI looper: an extending overdub cut back to the loop replaces only where "
          "it went",
          "[fx][midi][looper]")
{
  midi_harness h;
  h.node.inputs.past_end.value = Nodes::Looper::PastEnd::Extend;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.late.value = 50; // 2400 frames

  // A note at 10 and one at 330 of a 640-frame loop.
  h.node.inputs.mode = LoopMode::Record;
  for(int i = 0; i < 10; i++)
  {
    if(i == 0 || i == 5)
    {
      h.note_on(60, 10);
      h.note_off(60, 20);
    }
    h.run();
  }
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(320);

  // An overdub from the middle of the loop plays the pitch at 350, grows the
  // loop at its end and is stopped a tick later.
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(60, 30);
  h.note_off(60, 40);
  h.run_frames(320 + 64);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.length == 640);

  // The pass went over the second half of the loop only.
  int checked = 0;
  for(int i = 0; i < h.node.loop.note_count; i++)
  {
    const auto& n = h.node.loop.notes[i];
    if(n.pass != 0)
      continue;
    INFO(n.start);
    if(n.start == 10)
      CHECK(n.replaced_by == 0);
    else if(n.start == 330)
      CHECK(n.replaced_by == (uint64_t(1) << 1));
    checked++;
  }
  CHECK(checked == 2);
}

TEST_CASE("MIDI looper: an overdub at another tempo goes over the frames the loop went "
          "over",
          "[fx][midi][looper][tempo]")
{
  midi_harness h;
  record(h, 48000, [](midi_harness&) {});
  h.run(); // the recording closes at 120

  // 1.3 times as fast: a tick of 64 frames goes over 83.2 frames of the loop.
  h.tempo = 156.;
  h.node.inputs.mode = LoopMode::Overdub;
  for(int i = 0; i < 100; i++)
  {
    // A note at the start: the pass is a layer.
    if(i == 0)
    {
      h.note_on(64, 0);
      h.note_off(64, 5);
    }
    h.run();
  }
  REQUIRE(h.node.loop.count == 2);
  CHECK(std::abs(h.node.loop.pass_written - 8320) <= 1);
}

TEST_CASE("MIDI looper: an extending overdub stops growing the loop at an hour",
          "[fx][midi][looper]")
{
  midi_harness h{100, 100}; // an hour is 360000 frames
  h.node.inputs.past_end.value = Nodes::Looper::PastEnd::Extend;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 1000, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(400000);
  CHECK(h.node.loop.length == 360000);

  // The first pass plays at each of its repeats, the last ones as well.
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  h.out.clear();
  h.run_frames(360000);
  CHECK(h.ons().size() == 360);
  CHECK(h.offs().size() == 360);
  REQUIRE(!h.ons().empty());
  CHECK(h.ons().back().at - h.ons().front().at == 359000);
}

TEST_CASE("MIDI looper: the files of a take are the loop as it was when it closed",
          "[fx][midi][looper][takes]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  auto writer = std::make_shared<Nodes::Looper::take_writer>();
  writer->folder = dir.path();
  writer->prefix = "m";
  writer->extension = "mid";
  h.node.writer = writer;
  // Written when the test says, as a worker thread would at its own pace.
  std::vector<Nodes::Looper::midi_take_job> jobs;
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    jobs.push_back(std::move(job));
  };
  auto finish = [&] {
    while(!jobs.empty())
    {
      auto job = std::move(jobs.front());
      jobs.erase(jobs.begin());
      Looper::worker_t::work(std::move(job))(h.node);
    }
  };
  h.node.inputs.exported.value = Nodes::Looper::TakeFiles::Layers;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;

  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.run();
  finish();

  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 10);
  h.note_off(67, 20);
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  // The take of the overdub is being written when a new loop is recorded.
  REQUIRE(!jobs.empty());
  record(h, 640, [](midi_harness& h) {
    h.note_on(72, 10);
    h.note_off(72, 20);
  });
  h.run();
  finish();

  auto pitches = [&](const char* name) {
    QFile f{dir.path() + "/" + name};
    if(!f.open(QIODevice::ReadOnly))
      return std::vector<int>{-1};
    const auto bytes = f.readAll();
    libremidi::reader r;
    std::vector<uint8_t> raw(bytes.begin(), bytes.end());
    r.parse(raw);
    std::vector<int> res;
    for(auto& ev : r.tracks[0])
      if(mtk::classify(ev.m) == mtk::midi_kind::note_on)
        res.push_back(ev.m.bytes[1]);
    return res;
  };
  CHECK(pitches("m-take2-layer1.mid") == std::vector<int>{60});
  CHECK(pitches("m-take2-layer2.mid") == std::vector<int>{67});
}

// ---------------------------------------------------------------------------
// Erasing a pass.
// ---------------------------------------------------------------------------

namespace
{
//! One more overdub pass of `len` frames with the notes `f` plays, then play.
void overdub(midi_harness& h, int64_t len, auto f)
{
  h.node.inputs.mode = LoopMode::Overdub;
  f(h);
  h.run_frames(len);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
}

void erase_layer(midi_harness& h, int layer)
{
  h.node.inputs.layer.value = layer;
  h.press(h.node.inputs.erase_layer);
}

std::multiset<int> round_pitches(midi_harness& h, int64_t len)
{
  h.out.clear();
  h.run_frames(len);
  std::multiset<int> r;
  for(auto& n : h.ons())
    r.insert(n.pitch);
  return r;
}

//! Plays the loop until `pitch` has started, and a little more: the output
//! is then what came since it started.
void sound(midi_harness& h, int pitch)
{
  h.out.clear();
  int64_t started = -1;
  for(int i = 0; i < 40 && started < 0; i++)
  {
    h.run();
    for(auto& n : h.ons())
      if(n.pitch == pitch)
        started = n.at;
  }
  REQUIRE(started >= 0);
  h.run();
  h.run();
  for(auto& n : h.offs())
    REQUIRE((n.pitch != pitch || n.at < started));
  h.out.clear();
}

void short_note(midi_harness& h, int pitch, int at)
{
  h.note_on(pitch, at);
  h.note_off(pitch, at + 5);
}

//! Three passes with Replace: 60 and 64; then 60, 64 and 67, replacing both
//! notes of the first; then 60, replacing the 60 of the first two.
void three_replacing_passes(midi_harness& h)
{
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) {
    short_note(h, 60, 10);
    short_note(h, 64, 30);
  });
  overdub(h, 640, [](midi_harness& h) {
    short_note(h, 60, 10);
    short_note(h, 64, 20);
    short_note(h, 67, 40);
  });
  overdub(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
}

//! What a view message shows: lane, pitch and whether it is heard.
std::multiset<std::tuple<int, int, bool>> shown(const Nodes::Looper::view_message& v)
{
  std::multiset<std::tuple<int, int, bool>> r;
  for(int i = 0; i < v.notes; i++)
    r.insert({v.note[i].lane, v.note[i].pitch, bool(v.note[i].heard)});
  return r;
}
}

TEST_CASE("MIDI looper: erasing the middle pass brings back what only it replaced",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  three_replacing_passes(h);
  REQUIRE(h.node.loop.count == 3);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64, 67});

  const int64_t length = h.node.loop.length;
  erase_layer(h, 2);
  CHECK(h.node.loop.count == 2);
  CHECK(h.node.loop.total == 2);
  CHECK(h.node.loop.length == length);
  // Its notes are gone, kept apart for undo; the 60 of the first pass is
  // still replaced by the last one, and its 64 is heard again.
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64});
  constexpr uint64_t heard_passes = 0b11;
  for(int i = 0; i < h.node.loop.note_count; i++)
  {
    const auto& n = h.node.loop.notes[i];
    CHECK((n.pass < 2 || n.pass >= h.node.loop.max_passes));
    if(n.pass == 0 && n.pitch == 60)
      CHECK((n.replaced_by & heard_passes) == (uint64_t(1) << 1));
    if(n.pass == 0 && n.pitch == 64)
      CHECK((n.replaced_by & heard_passes) == 0);
  }

  // Undo brings it back with its notes, and what they replace; redo takes
  // it out again.
  h.press(h.node.inputs.undo);
  CHECK(h.node.loop.count == 3);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64, 67});
  for(int i = 0; i < h.node.loop.note_count; i++)
  {
    const auto& n = h.node.loop.notes[i];
    CHECK(n.pass < 3);
    if(n.pass == 0)
      CHECK(n.replaced_by
            == (n.pitch == 60 ? (uint64_t(1) << 1) | (uint64_t(1) << 2) : uint64_t(1) << 1));
  }
  h.press(h.node.inputs.redo);
  CHECK(h.node.loop.count == 2);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64});
  h.press(h.node.inputs.undo);
  h.press(h.node.inputs.undo);
  CHECK(h.node.loop.count == 2);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64, 67});
}

TEST_CASE("MIDI looper: the view shows a lane per pass, and follows an erase",
          "[fx][midi][looper][erase][view]")
{
  midi_harness h;
  Nodes::Looper::view_message last{};
  h.node.send_message = [&](Nodes::Looper::view_message v) { last = v; };
  three_replacing_passes(h);
  h.run_frames(2000);
  CHECK(last.layers == 3);
  CHECK(last.lanes == 3);
  using shown_t = std::multiset<std::tuple<int, int, bool>>;
  CHECK(
      shown(last)
      == shown_t{
          {0, 60, false},
          {0, 64, false},
          {1, 60, false},
          {1, 64, true},
          {1, 67, true},
          {2, 60, true}});

  erase_layer(h, 2);
  h.run_frames(2000);
  CHECK(last.layers == 2);
  CHECK(last.lanes == 2);
  CHECK(shown(last) == shown_t{{0, 60, false}, {0, 64, true}, {1, 60, true}});
}

TEST_CASE("MIDI looper: a lane per pass, and the notes shared out between the lanes",
          "[fx][midi][looper][erase][view]")
{
  midi_harness h;
  Nodes::Looper::view_message last{};
  h.node.send_message = [&](Nodes::Looper::view_message v) { last = v; };
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.inputs.max_layers.value = 12;
  // A first pass with far more notes than the view holds, then nine with one.
  record(h, 6400, [](midi_harness&) { });
  for(int i = 0; i < 2000; i++)
    h.node.loop.add_note(i * 3, 1, 40 + i % 20, 100)->length = 2;
  for(int p = 0; p < 9; p++)
    overdub(h, 6400, [p](midi_harness& h) { short_note(h, 70 + p, 10); });
  REQUIRE(h.node.loop.count == 10);
  h.run_frames(2000);

  CHECK(last.lanes == 10);
  std::array<int, 10> per_lane{};
  for(int i = 0; i < last.notes; i++)
    per_lane[last.note[i].lane]++;
  // The first pass gets what the others leave of the message.
  CHECK(per_lane[0] == Nodes::Looper::view_message::max_notes - 9);
  for(int l = 1; l < 10; l++)
    CHECK(per_lane[l] == 1);
}

TEST_CASE("MIDI looper: erasing the pass being overdubbed is undoing it",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
  h.node.inputs.mode = LoopMode::Overdub;
  short_note(h, 67, 10);
  h.run_frames(128);
  REQUIRE(h.node.loop.count == 2);

  erase_layer(h, 2);
  // The pass was dropped, and overdubbing carries on in a new one, a layer
  // once something comes in.
  CHECK(h.node.loop.count == 1);
  CHECK(h.node.transport.is_taking());
  for(int i = 0; i < h.node.loop.note_count; i++)
    CHECK(h.node.loop.notes[i].pitch != 67);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  CHECK(round_pitches(h, 640) == std::multiset<int>{60});
}

TEST_CASE("MIDI looper: erasing the only pass empties the loop and ends its notes",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run_frames(576);
  h.note_off(60, 0);
  h.run_frames(64);
  h.node.inputs.mode = LoopMode::Play;
  sound(h, 60);

  erase_layer(h, 1);
  CHECK(h.node.loop.empty());
  CHECK(h.offs().size() == 1);
  h.press(h.node.inputs.redo);
  CHECK(h.node.loop.empty());
}

TEST_CASE("MIDI looper: the notes of an erased pass that are sounding end at once",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
  // A pass with a note held over most of the loop.
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 1);
  h.run_frames(576);
  h.note_off(67, 0);
  h.run_frames(64);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  overdub(h, 640, [](midi_harness& h) { short_note(h, 72, 10); });
  sound(h, 67);

  erase_layer(h, 2);
  CHECK(h.offs().size() == 1);
  CHECK(h.offs()[0].pitch == 67);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 72});
}

namespace
{
//! Every note-off comes after the note-on it ends, and nothing is left
//! sounding: by pitch, in the order the events went out.
bool every_note_ends(const std::vector<out_note>& out)
{
  std::map<int, int> s;
  for(auto& n : out)
  {
    auto& c = s[n.pitch];
    c += n.on ? 1 : -1;
    if(c < 0)
      return false;
  }
  for(auto& [p, c] : s)
    if(c != 0)
      return false;
  return true;
}

//! A loop of four beats, its second pass holding a note from 100 frames
//! before the second beat; played up to 1000 frames before that beat, with
//! the changes of layers waiting for the beat.
void loop_with_note_before_a_beat(midi_harness& h)
{
  constexpr int64_t beat = 24000;
  h.musical = true;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 4 * beat, [](midi_harness& h) { short_note(h, 60, 10); });
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(beat - 100);
  h.note_on(67, 0);
  h.run_frames(20000);
  h.note_off(67, 0);
  h.run_frames(4 * beat - (beat - 100) - 20000);
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(4 * beat);
  REQUIRE(h.node.loop.count == 2);
  REQUIRE(h.now % (4 * beat) == 0);

  h.node.inputs.quantif.value = halp::grid_value::note(0.25);
  h.run_frames(beat - 1000);
  h.out.clear();
}
}

TEST_CASE("MIDI looper: a pass erased on a beat inside a tick ends the note it started "
          "earlier in that tick",
          "[fx][midi][looper][erase]")
{
  midi_harness h{4096};
  loop_with_note_before_a_beat(h);

  // The tick holds the start of the note, at 900, and the beat, at 1000.
  h.node.inputs.layer.value = 2;
  h.node.inputs.erase_layer.value.emplace();
  h.run(2000);
  h.node.inputs.erase_layer.value.reset();
  h.run_frames(48000);

  REQUIRE(h.node.loop.count == 1);
  REQUIRE(h.ons().size() >= 1);
  CHECK(h.ons()[0].pitch == 67);
  CHECK(every_note_ends(h.out));
}

TEST_CASE("MIDI looper: a pass muted on a beat inside a tick ends the note it started "
          "earlier in that tick",
          "[fx][midi][looper][mute]")
{
  midi_harness h{4096};
  loop_with_note_before_a_beat(h);

  h.node.inputs.layer.value = 2;
  h.node.inputs.mute_layer.value.emplace();
  h.run(2000);
  h.node.inputs.mute_layer.value.reset();
  h.run_frames(48000);

  REQUIRE(h.ons().size() >= 1);
  CHECK(h.ons()[0].pitch == 67);
  CHECK(every_note_ends(h.out));
}

TEST_CASE("MIDI looper: a pass soloed away on a beat inside a tick ends the note it "
          "started earlier in that tick",
          "[fx][midi][looper][solo]")
{
  midi_harness h{4096};
  loop_with_note_before_a_beat(h);

  h.node.inputs.layer.value = 1;
  h.node.inputs.solo_layer.value.emplace();
  h.run(2000);
  h.node.inputs.solo_layer.value.reset();
  h.run_frames(48000);

  REQUIRE(h.ons().size() >= 1);
  CHECK(h.ons()[0].pitch == 67);
  CHECK(every_note_ends(h.out));
}

TEST_CASE("MIDI looper: whatever takes away or moves what plays ends the note that "
          "sounds, at once and once",
          "[fx][midi][looper][release]")
{
  enum Action
  {
    Clear,
    Undo,
    UndoRedo,
    ModeStop,
    Reverse,
    Retrigger,
    Transpose,
    OutChannel,
    StopButton,
    ScoreStop
  };
  static constexpr const char* names[] = {
      "Clear", "Undo", "Undo then Redo", "Mode to Stop", "Reverse",
      "Retrigger", "Transpose", "Out channel", "Stop button", "the score stopping"};

  for(const Action action :
      {Clear, Undo, UndoRedo, ModeStop, Reverse, Retrigger, Transpose,
       OutChannel, StopButton, ScoreStop})
  {
    DYNAMIC_SECTION(names[action])
    {
      midi_harness h;
      h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
      record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
      // A second pass with a note held over most of the loop.
      h.node.inputs.mode = LoopMode::Overdub;
      h.note_on(67, 1);
      h.run_frames(576);
      h.note_off(67, 0);
      h.run_frames(64);
      h.node.inputs.mode = LoopMode::Play;
      h.run();
      REQUIRE(h.node.loop.count == 2);

      // From here on everything that goes out is kept: the note-on of the
      // round being played, then what the action does to it.
      h.out.clear();
      int64_t started = -1;
      for(int i = 0; i < 40 && started < 0; i++)
      {
        h.run();
        for(auto& n : h.ons())
          if(n.pitch == 67)
            started = n.at;
      }
      REQUIRE(started >= 0);
      // Kept from the note-on of this round: what came before belongs to the
      // rounds already played.
      std::erase_if(h.out, [&](const out_note& n) {
        return n.at < started || (n.at == started && n.pitch != 67);
      });
      h.run();
      for(auto& n : h.offs())
        REQUIRE(n.pitch != 67);

      const int64_t before = h.now;
      switch(action)
      {
        case Clear:
          h.press(h.node.inputs.clear);
          break;
        case Undo:
          h.press(h.node.inputs.undo);
          break;
        case UndoRedo:
          h.press(h.node.inputs.undo);
          h.press(h.node.inputs.redo);
          break;
        case ModeStop:
          h.node.inputs.mode = LoopMode::Stop;
          h.run();
          break;
        case Reverse:
          h.node.inputs.reverse.value = true;
          h.run();
          break;
        case Retrigger:
          h.press(h.node.inputs.retrigger);
          break;
        case Transpose:
          h.node.inputs.transpose.value = 3;
          h.run();
          break;
        case OutChannel:
          h.node.inputs.out_channel.value = 5;
          h.run();
          break;
        case StopButton:
          h.press(h.node.inputs.stop);
          break;
        case ScoreStop:
          h.node.stop();
          h.run(0);
          break;
      }

      // The note that sounded ends in the tick of the action, on the channel
      // it went out on.
      std::vector<out_note> offs;
      for(auto& n : h.offs())
        if(n.pitch == 67)
          offs.push_back(n);
      REQUIRE(offs.size() >= 1);
      CHECK(offs[0].channel == 1);
      CHECK(offs[0].at >= before);
      CHECK(offs[0].at <= before + h.buffer_size);

      // And whatever the loop plays afterwards ends too.
      h.run_frames(3 * 640);
      h.node.inputs.mode = LoopMode::Stop;
      h.run();
      h.run();
      std::map<std::pair<int, int>, int> sounding;
      bool ordered = true;
      for(auto& n : h.out)
      {
        auto& c = sounding[{n.channel, n.pitch}];
        c += n.on ? 1 : -1;
        ordered &= c >= 0;
      }
      CHECK(ordered);
      for(auto& [key, c] : sounding)
      {
        INFO("channel " << key.first << " pitch " << key.second);
        CHECK(c == 0);
      }
    }
  }
}

TEST_CASE("MIDI looper: erasing a pass is done after what undo took back, which redo "
          "does not bring back any more",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
  overdub(h, 640, [](midi_harness& h) { short_note(h, 64, 10); });
  overdub(h, 640, [](midi_harness& h) { short_note(h, 67, 10); });
  h.press(h.node.inputs.undo);
  REQUIRE(h.node.loop.count == 2);
  REQUIRE(h.node.loop.total == 3);

  erase_layer(h, 1);
  CHECK(h.node.loop.count == 1);
  CHECK(h.node.loop.total == 1);
  CHECK(round_pitches(h, 640) == std::multiset<int>{64});
  h.press(h.node.inputs.redo);
  CHECK(h.node.loop.count == 1);
  h.press(h.node.inputs.undo);
  CHECK(h.node.loop.count == 2);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64});
}

TEST_CASE("MIDI looper: the view asks for a pass to be erased, a changed loop is left alone",
          "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
  overdub(h, 640, [](midi_harness& h) { short_note(h, 64, 10); });

  h.node.process_message(Nodes::Looper::erase_request{.pass = 0, .layers = 3});
  h.run();
  CHECK(h.node.loop.count == 2);
  h.node.process_message(Nodes::Looper::erase_request{.pass = 0, .layers = 2});
  h.run();
  CHECK(h.node.loop.count == 1);
  CHECK(round_pitches(h, 640) == std::multiset<int>{64});
}

TEST_CASE("MIDI looper: erasing a pass allocates nothing", "[fx][midi][looper][erase]")
{
  midi_harness h;
  h.pending.reserve(64);
  h.out.reserve(100000);
  h.controls_out.reserve(100000);
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.send_message = [](const Nodes::Looper::view_message&) { };

  int allocated = 0;
  {
    alloc_counter::scope counter;
    record(h, 640, [](midi_harness& h) { short_note(h, 60, 10); });
    for(int p = 0; p < 3; p++)
    {
      h.node.inputs.mode = LoopMode::Overdub;
      h.cc(1, p, 5);
      short_note(h, 60 + p, 10);
      h.run_frames(640);
      h.node.inputs.mode = LoopMode::Play;
      h.run();
    }
    h.run_frames(2000);
    erase_layer(h, 2);
    h.node.process_message(Nodes::Looper::erase_request{.pass = 0, .layers = 3});
    h.run();
    h.run_frames(2000);
    erase_layer(h, 1);
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
}

TEST_CASE("Looper view: the x of a lane asks to erase its pass, and starts no drag",
          "[fx][looper][erase][view]")
{
  Looper::ui ui;
  Looper::ui::bus bus;
  std::vector<Nodes::Looper::erase_request> sent;
  bus.send_message = [&](Nodes::Looper::erase_request r) { sent.push_back(r); };
  bus.init(ui);
  auto& v = ui.view.view;

  Nodes::Looper::view_message m{};
  m.midi = true;
  m.layers = 3;
  m.lanes = 3;
  m.length_seconds = 2.f;
  m.take = 1;
  m.set_take("/tmp/looper-take", "mid", true, 0);
  v.receive(m);

  const auto b = v.erase_box(1);
  const double cx = b.x + b.size / 2., cy = b.y + b.size / 2.;
  // Inside its lane, under the header and its Send button.
  CHECK(b.y >= Nodes::Looper::looper_view::header);
  CHECK(cy > v.lanes_top + v.lane_height());
  CHECK(cy < v.lanes_top + 2. * v.lane_height());
  CHECK(!v.in_send(cx, cy));
  CHECK(v.mouse_press(cx, cy));
  REQUIRE(sent.size() == 1);
  CHECK(sent[0].pass == 1);
  CHECK(sent[0].layers == 3);
  CHECK(v.drag_payload(cx, cy).files.empty());
  // Elsewhere on a lane, a press is the start of a drag of its pass alone,
  // which the take, a mix only, does not have a file of: it is asked for.
  const double lx = 100., ly = v.lanes_top + v.lane_height() / 2.;
  CHECK(v.drag_payload(lx, ly).files.empty());
  CHECK(v.mouse_press(lx, ly));
  REQUIRE(sent.size() == 2);
  CHECK(sent[1].take > 0);
  CHECK(sent[1].pass == 0);
  CHECK(sent[1].last == 0);
  CHECK(sent[1].layers == 3);
  CHECK(v.preparing(0));
  CHECK(v.drag_payload(lx, ly).files.empty());
  // Answered with nothing: the loop changed meanwhile.
  m.part_answered = sent[1].take;
  v.receive(m);
  CHECK(!v.preparing(0));
  CHECK(v.drag_payload(lx, ly).files.empty());
  m.part_answered = 0;

  // Ten passes on eight lanes: the first lane holds three, and has no x.
  m.layers = 10;
  m.lanes = 8;
  v.receive(m);
  CHECK(v.pass_of_lane(0) == -1);
  CHECK(v.pass_of_lane(1) == 3);
  CHECK(v.pass_of_lane(7) == 9);
  const auto b0 = v.erase_box(0);
  v.mouse_press(b0.x + b0.size / 2., b0.y + b0.size / 2.);
  // A press there is on the lane, which drags its three passes.
  REQUIRE(sent.size() == 3);
  CHECK(sent[2].pass == 0);
  CHECK(sent[2].last == 2);
  CHECK(sent[2].take > 0);
  const auto b7 = v.erase_box(7);
  v.mouse_press(b7.x + b7.size / 2., b7.y + b7.size / 2.);
  REQUIRE(sent.size() == 4);
  CHECK(sent[3].pass == 9);
  CHECK(sent[3].layers == 10);
  CHECK(sent[3].take == 0);

  // An empty loop has nothing to erase.
  m.empty = true;
  v.receive(m);
  v.mouse_press(b7.x + b7.size / 2., b7.y + b7.size / 2.);
  CHECK(sent.size() == 4);
}

// ---------------------------------------------------------------------------
// Reverse, speed, a pass per cycle, and playing in phase with the timeline.
// ---------------------------------------------------------------------------

namespace
{
//! Runs one tick at a time over `frames`, the controllers sent then as
//! {frame on the harness' count, value}.
std::vector<std::pair<int64_t, int>> controller_values(midi_harness& h, int64_t frames)
{
  std::vector<std::pair<int64_t, int>> r;
  while(frames > 0)
  {
    const int64_t n = std::min<int64_t>(h.buffer_size, frames);
    const int64_t at = h.now;
    h.node.outputs.midi.midi_messages.clear();
    h.run(n);
    for(auto& m : h.node.outputs.midi.midi_messages)
      if(mtk::classify(m) == mtk::midi_kind::control_change)
        r.emplace_back(at + m.timestamp, m.bytes[2]);
    frames -= n;
  }
  return r;
}

//! Runs a tick whose musical position goes on from `quarters`, at the
//! harness' tempo.
void musical_run(midi_harness& h, double& quarters, int64_t frames)
{
  auto& in = h.node.inputs.midi.midi_messages;
  in.clear();
  h.node.outputs.midi.midi_messages.clear();
  ossia::token_request tk;
  tk.prev_date = ossia::time_value{h.now};
  tk.date = ossia::time_value{h.now + frames};
  tk.start_sample = 0;
  tk.length_sample = frames;
  tk.tempo = h.tempo;
  tk.musical_start_position = quarters;
  quarters += double(frames) / h.st.sampleRate * h.tempo / 60.;
  tk.musical_end_position = quarters;
  tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
  tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
  h.node(tk);
  h.now += frames;
}
}

TEST_CASE("MIDI looper: reversed, a note plays where it ended and controllers go back",
          "[fx][midi][looper][reverse]")
{
  midi_harness h;
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.note_off(60, 40);
  h.run(); // 0
  h.cc(1, 10, 36);
  h.run(); // 64: the controller at 100
  h.run_frames(128);
  h.cc(1, 90, 44);
  h.run(); // 256: at 300
  h.run_frames(320);
  REQUIRE(h.node.loop.length == 640);
  h.node.inputs.mode = LoopMode::Play;
  h.node.inputs.reverse.value = true;

  // The loop is read from its start, backwards: the note [10; 40[ is
  // [600; 630[ of it.
  h.out.clear();
  const int64_t start = h.now;
  const auto values = controller_values(h, 640);
  REQUIRE(h.ons().size() == 1);
  REQUIRE(h.offs().size() == 1);
  CHECK(h.ons()[0].at == start + 600);
  CHECK(h.offs()[0].at == start + 630);
  CHECK(h.node.transport.playbackPos == 0);

  // Going back over 300, the controller is 10 again, as it was before 300;
  // over 100, it is what it was before 100, round the loop: 90.
  REQUIRE(values.size() == 2);
  CHECK(values[0] == std::pair<int64_t, int>{start + 340, 10});
  CHECK(values[1] == std::pair<int64_t, int>{start + 540, 90});

  // The playhead and the phase go backwards.
  h.run();
  CHECK(h.node.transport.playbackPos == 576);
  CHECK(h.node.outputs.phase.value == Approx(0.9));
}

TEST_CASE("MIDI looper: reversed, a note held across the loop's end wraps or is "
          "truncated as it was forwards",
          "[fx][midi][looper][reverse]")
{
  for(auto held : {HeldNotes::Wrap, HeldNotes::Truncate})
  {
    INFO(int(held));
    midi_harness h;
    h.node.inputs.held = held;
    h.node.inputs.mode = LoopMode::Record;
    h.run_frames(500);
    h.note_on(64, 0); // at 500
    h.run_frames(140);
    h.node.inputs.mode = LoopMode::Play;
    h.run(60);
    h.note_off(64, 0);
    h.run(4);
    REQUIRE(h.node.loop.notes[0].length == 200);

    // From position 64, backwards: 576 of the loop read from its end.
    h.node.inputs.reverse.value = true;
    h.out.clear();
    const int64_t start = h.now;
    h.run_frames(640 * 2);
    const auto ons = h.ons();
    const auto offs = h.offs();
    REQUIRE(ons.size() >= 1);
    REQUIRE(offs.size() >= 1);
    // Heard forwards over [500; 640[ then [0; 60[: backwards, from 580 of
    // the reversed loop to 140 of its next round. Truncated, what was heard
    // is [500; 640[: the reversed loop's [0; 140[.
    if(held == HeldNotes::Wrap)
      CHECK(ons[0].at == start + 4);
    else
      CHECK(ons[0].at == start + 64);
    CHECK(offs[0].at == start + 64 + 140);
  }
}

TEST_CASE("MIDI looper: an overdub over the reversed loop is taken in forwards and comes back "
          "reversed",
          "[fx][midi][looper][reverse]")
{
  midi_harness h;
  record(h, 640, [](midi_harness&) {});
  h.run();
  h.node.inputs.reverse.value = true;
  h.node.inputs.mode = LoopMode::Overdub;
  // The loop is read backwards from its start while the pass records
  // forwards from there: frame f of the overdub is at position f.
  h.run(); // 0
  h.note_on(62, 36);
  h.run(); // 64: on at 100
  h.note_off(62, 22);
  h.cc(7, 50, 22);
  h.run(); // 128: off and 50 at 150
  h.run(); // 192
  h.cc(7, 90, 16);
  h.run(); // 256: 90 at 272
  h.run_frames(640 - 320);
  h.node.inputs.mode = LoopMode::Play;
  h.run(); // frames [0; 64[ of the next round, still backwards

  REQUIRE(h.node.loop.note_count == 1);
  const auto& n = h.node.loop.notes[0];
  CHECK(n.pass == 1);
  CHECK(n.start == 100);
  CHECK(n.length == 50);

  REQUIRE(h.node.loop.control_count == 2);
  std::map<int64_t, int> ctl;
  for(int i = 0; i < h.node.loop.control_count; i++)
    ctl[h.node.loop.controls[i].pos] = h.node.loop.controls[i].data2;
  CHECK(ctl == std::map<int64_t, int>{{150, 50}, {272, 90}});

  // Reverse still on: the note comes back reversed, starting where it was
  // let go. Frame f of the round reads position 640 - f.
  {
    h.out.clear();
    const int64_t start = h.now; // frame 64 of the round
    h.run_frames(640);
    REQUIRE(h.ons().size() == 1);
    REQUIRE(h.offs().size() == 1);
    CHECK(h.ons()[0].at == start + (640 - 150) - 64);
    CHECK(h.offs()[0].at == start + (640 - 100) - 64);
  }

  // Reverse off: it plays as it was played. The playhead is at position
  // 640 - 64 and goes forwards from there.
  {
    h.node.inputs.reverse.value = false;
    h.out.clear();
    const int64_t start = h.now;
    h.run_frames(640);
    REQUIRE(h.ons().size() == 1);
    REQUIRE(h.offs().size() == 1);
    CHECK(h.ons()[0].at == start + 64 + 100);
    CHECK(h.offs()[0].at == start + 64 + 150);
  }
}

TEST_CASE("MIDI looper: at double speed the loop takes half as long, at half twice",
          "[fx][midi][looper][speed]")
{
  for(float speed : {2.f, 0.5f})
  {
    INFO(speed);
    midi_harness h;
    record(h, 640, [](midi_harness& h) {
      h.note_on(60, 10);
      h.note_off(60, 40);
    });
    h.node.inputs.speed.value = speed;
    h.out.clear();
    const int64_t start = h.now;
    h.run();
    CHECK(h.node.transport.playbackPos == int64_t(64 * speed));
    h.run_frames(int64_t(640 / speed));
    REQUIRE(h.ons().size() >= 1);
    REQUIRE(h.offs().size() >= 1);
    CHECK(h.ons()[0].at == start + int64_t(10 / speed));
    CHECK(h.offs()[0].at == start + int64_t(40 / speed));
    // A whole round later, the same note.
    REQUIRE(h.ons().size() == 2);
    CHECK(h.ons()[1].at == start + int64_t(650 / speed));
  }
}

TEST_CASE("MIDI looper: an overdub at half speed is twice as fast at x1",
          "[fx][midi][looper][speed]")
{
  midi_harness h;
  record(h, 640, [](midi_harness&) {});
  h.run();
  h.node.inputs.speed.value = 0.5f;
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(64);
  h.note_on(62, 36); // frame 100: position 50
  h.run();
  h.note_off(62, 32); // frame 160: position 80
  h.run();
  h.run_frames(1280 - 192);
  h.node.inputs.mode = LoopMode::Play;
  h.node.inputs.speed.value = 1.f;
  h.run();
  REQUIRE(h.node.loop.note_count == 1);
  CHECK(h.node.loop.notes[0].start == 50);
  CHECK(h.node.loop.notes[0].length == 30);
}

TEST_CASE("MIDI looper: a pass per cycle makes a pass of each round, and a muted one "
          "replaces nothing",
          "[fx][midi][looper][comp]")
{
  midi_harness h;
  record(h, 640, [](midi_harness&) {});
  h.run();
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.passes.value = Nodes::Looper::Passes::PerCycle;
  h.node.inputs.mode = LoopMode::Overdub;
  for(int pitch : {60, 60, 64})
  {
    short_note(h, pitch, 10);
    h.run_frames(640);
  }
  h.node.inputs.mode = LoopMode::Play;
  h.run();

  // Three rounds, three passes; the overdub stopped where a fourth would
  // start, and left none.
  REQUIRE(h.node.loop.count == 4);
  REQUIRE(h.node.loop.note_count == 3);
  std::map<int, int> pass_of;
  for(int i = 0; i < 3; i++)
    pass_of[h.node.loop.notes[i].pass] = h.node.loop.notes[i].pitch;
  CHECK(pass_of == std::map<int, int>{{1, 60}, {2, 60}, {3, 64}});
  // The second 60 replaces the first.
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64});
  auto heard = [&](int pass) {
    for(int i = 0; i < h.node.loop.note_count; i++)
      if(h.node.loop.notes[i].pass == pass)
        return h.node.loop.heard(h.node.loop.notes[i], OverdubMode::Replace);
    return false;
  };
  CHECK(!heard(1));
  CHECK(heard(2));

  // Muted, the second round is not heard, and the first is heard again.
  h.node.inputs.layer.value = 3;
  h.press(h.node.inputs.mute_layer);
  CHECK(h.node.loop.layers[2].muted);
  CHECK(heard(1));
  CHECK(!heard(2));
  CHECK(round_pitches(h, 640) == std::multiset<int>{60, 64});

  // Unmuted, it replaces the first again; erased, the first is back.
  h.press(h.node.inputs.mute_layer);
  CHECK(!heard(1));
  CHECK(heard(2));
  erase_layer(h, 3);
  CHECK(h.node.loop.count == 3);
  CHECK(heard(1));
}

TEST_CASE("MIDI looper: a take of passes per cycle has a file for each, the muted ones "
          "out of its mix",
          "[fx][midi][looper][comp][takes]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  auto writer = std::make_shared<Nodes::Looper::take_writer>();
  writer->folder = dir.path();
  writer->prefix = "m";
  writer->extension = "mid";
  h.node.writer = writer;
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    Looper::worker_t::work(std::move(job))(h.node);
  };
  h.node.inputs.exported.value = Nodes::Looper::TakeFiles::Both;
  h.node.inputs.passes.value = Nodes::Looper::Passes::PerCycle;

  record(h, 640, [](midi_harness&) {});
  h.run();
  h.node.inputs.mode = LoopMode::Overdub;
  short_note(h, 60, 10);
  h.run_frames(640);
  short_note(h, 62, 10);
  h.run_frames(640);
  // The second round is muted while the third is played.
  h.node.inputs.layer.value = 3;
  h.node.inputs.mute_layer.value.emplace();
  short_note(h, 64, 10);
  h.run();
  h.node.inputs.mute_layer.value.reset();
  h.run_frames(640 - 64);
  h.node.inputs.mode = LoopMode::Play;
  for(int i = 0; i < 8; i++)
    h.run();

  auto pitches = [&](const QString& name) {
    QFile f{dir.path() + "/" + name};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto bytes = f.readAll();
    libremidi::reader r;
    std::vector<uint8_t> raw(bytes.begin(), bytes.end());
    r.parse(raw);
    std::multiset<int> res;
    for(auto& ev : r.tracks[0])
      if(mtk::classify(ev.m) == mtk::midi_kind::note_on)
        res.insert(ev.m.bytes[1]);
    return res;
  };
  // A take each time a round's pass closes, the recording's first: the last
  // one has every pass.
  int last = 1;
  while(QFileInfo::exists(dir.path() + QString("/m-take%1.mid").arg(last + 1)))
    last++;
  CHECK(last == 4);
  // A take closing as the next round starts is the passes it closed: the
  // round just begun is not one of its files.
  CHECK(QFileInfo::exists(dir.path() + "/m-take2-layer2.mid"));
  CHECK(!QFileInfo::exists(dir.path() + "/m-take2-layer3.mid"));
  const QString take = QString("m-take%1").arg(last);
  CHECK(pitches(take + ".mid") == std::multiset<int>{60, 64});
  CHECK(pitches(take + "-layer2.mid") == std::multiset<int>{60});
  CHECK(pitches(take + "-layer3.mid") == std::multiset<int>{62});
  CHECK(pitches(take + "-layer4.mid") == std::multiset<int>{64});
}

TEST_CASE("MIDI looper: in phase, a loop played again is where it would be had it kept "
          "playing",
          "[fx][midi][looper][phase]")
{
  midi_harness h;
  // Following the tempo, as by default: at one tempo, the timeline's
  // quarters go as its frames.
  h.musical = true;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::InPhase;
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(512);
  short_note(h, 72, 18); // at 530
  h.run_frames(128);
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(192);
  REQUIRE(h.node.transport.playbackPos == 192);

  // Stopped for 320 frames: it comes back 512 frames on.
  h.node.inputs.mode = LoopMode::Stop;
  h.run_frames(320);
  h.node.inputs.mode = LoopMode::Play;
  h.out.clear();
  const int64_t start = h.now;
  h.run();
  CHECK(h.node.transport.playbackPos == 576);
  REQUIRE(h.ons().size() == 1);
  // The loop's tempo comes from the quarters it was recorded over, which
  // round: a frame either way.
  CHECK(std::abs(h.ons()[0].at - (start + 18)) <= 1);

  // The score stopped and started again 100 frames after the loop's start.
  h.node.stop();
  h.now = 640 * 7 + 100;
  h.run();
  CHECK(h.node.transport.playbackPos == 164);
}

TEST_CASE("MIDI looper: in phase and following the tempo, a loop keeps to the bars "
          "across a tempo change",
          "[fx][midi][looper][phase][tempo]")
{
  midi_harness h{4800, 48000};
  h.node.inputs.start_from = Nodes::Looper::StartFrom::InPhase;
  double quarters = 0.;
  h.node.inputs.mode = LoopMode::Stop;
  for(int i = 0; i < 20; i++)
    musical_run(h, quarters, 4800);
  h.node.inputs.mode = LoopMode::Record;
  for(int i = 0; i < 20; i++)
    musical_run(h, quarters, 4800);
  h.node.inputs.mode = LoopMode::Play;
  for(int i = 0; i < 10; i++)
    musical_run(h, quarters, 4800);
  REQUIRE(h.node.loop.length == 96000);
  REQUIRE(quarters == Approx(10.));

  // Twice as slow, stopped for three quarters.
  h.tempo = 60.;
  h.node.inputs.mode = LoopMode::Stop;
  for(int i = 0; i < 30; i++)
    musical_run(h, quarters, 4800);
  h.node.inputs.mode = LoopMode::Play;
  musical_run(h, quarters, 4800);
  // 13 quarters, five after the loop's start: a bar and a quarter. Then a
  // buffer at half the loop's speed.
  CHECK(h.node.transport.playbackPos == 24000 + 2400);
}

TEST_CASE("MIDI looper: reverse, speed, passes per cycle and mutes allocate nothing",
          "[fx][midi][looper][reverse][speed][comp]")
{
  midi_harness h;
  h.pending.reserve(64);
  h.out.reserve(100000);
  h.controls_out.reserve(100000);
  h.node.inputs.passes.value = Nodes::Looper::Passes::PerCycle;
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::InPhase;

  int allocated = 0;
  {
    alloc_counter::scope counter;
    h.node.inputs.mode = LoopMode::Record;
    for(int i = 0; i < 10; i++)
    {
      h.note_on(60 + i % 12, 3);
      h.cc(1, i, 4);
      h.note_off(60 + i % 12, 50);
      h.run();
    }
    h.node.inputs.reverse.value = true;
    h.node.inputs.mode = LoopMode::Overdub;
    for(int i = 0; i < 30; i++)
    {
      h.note_on(48 + i % 12, 3);
      h.cc(1, 100 - i, 5);
      h.note_off(48 + i % 12, 50);
      h.run();
    }
    h.node.inputs.speed.value = 0.5f;
    h.node.inputs.reverse.value = false;
    for(int i = 0; i < 30; i++)
    {
      h.cc(2, i, 5);
      h.run();
    }
    h.node.inputs.mode = LoopMode::Play;
    h.node.inputs.reverse.value = true;
    for(int i = 0; i < 20; i++)
      h.run();
    h.node.inputs.layer.value = 2;
    h.press(h.node.inputs.mute_layer);
    h.node.inputs.mode = LoopMode::Stop;
    h.run();
    h.node.inputs.mode = LoopMode::Play;
    for(int i = 0; i < 20; i++)
      h.run();
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
  CHECK(h.node.loop.count > 3);
}

namespace
{
struct timed_note
{
  int64_t on, off;
  int pitch;
};

//! Runs the harness to frame `to`, sending each note of `notes` on the frame
//! it is at, ticks cut at the buffer size.
void play_to(midi_harness& h, int64_t to, const std::vector<timed_note>& notes)
{
  while(h.now < to)
  {
    const int64_t n = std::min<int64_t>(h.buffer_size, to - h.now);
    for(auto& t : notes)
    {
      if(t.on >= h.now && t.on < h.now + n)
        h.note_on(t.pitch, int(t.on - h.now));
      if(t.off >= h.now && t.off < h.now + n)
        h.note_off(t.pitch, int(t.off - h.now));
    }
    h.run(n);
  }
}
}

TEST_CASE("MIDI looper: every note of an overdub started on a bar line is heard, the "
          "first one too",
          "[fx][midi][looper][grace]")
{
  // How the overdub starts: asked for in the middle of a bar while the loop
  // plays; after the recording an Overdub on the empty loop made, at the end
  // of its bars; asked for 100 ms after the bar line that ends a recording.
  enum flow
  {
    from_play,
    from_postaction,
    late
  };
  for(const flow how : {from_play, from_postaction, late})
  for(const double tempo : {120., 124.7})
  for(const int64_t offset : {-960, -81, -1, 0, 1, 16, 960})
  {
    CAPTURE(int(how), tempo, offset);
    midi_harness h{512, 48000};
    // As the object is made in the app.
    h.musical = true;
    h.tempo = tempo;
    h.node.inputs.quantif.value = halp::grid_value::bars(1);
    h.node.inputs.grid.value = halp::grid_value::note(1.f);
    h.node.inputs.late.value = 120;
    h.node.inputs.grace.value = 60;
    h.node.inputs.passthrough = Passthrough::Full;
    if(how == late)
      h.node.inputs.postaction_bars.value = 0;

    const double bar = 4. * 60. / tempo * 48000.;
    auto bar_frame = [&](double b) { return int64_t(std::ceil(b * bar - 1e-6)); };
    const int64_t beat = int64_t(bar / 4.);
    const int64_t note = 9600;

    // Four notes recorded from bar 1, then four more over the loop from the
    // bar line `pass`, the first `offset` frames from it.
    play_to(h, bar_frame(0.5), {});
    h.node.inputs.mode = how == from_postaction ? LoopMode::Overdub : LoopMode::Record;
    std::vector<timed_note> first;
    for(int i = 0; i < 4; i++)
    {
      const int64_t on = bar_frame(1 + i) + beat;
      first.push_back({on, on + note, 60 + i});
    }
    int64_t pass = bar_frame(5);
    std::vector<timed_note> second{{pass + offset, pass + offset + note, 72}};
    if(how == from_play)
    {
      play_to(h, bar_frame(5.5), first);
      REQUIRE(h.node.transport.actualMode == LoopMode::Play);
      h.node.inputs.mode = LoopMode::Overdub;
      pass = bar_frame(6);
      second[0] = {pass + offset, pass + offset + note, 72};
      first.clear();
    }
    else if(how == late)
    {
      first.push_back(second[0]);
      play_to(h, pass + 4800, first);
      h.node.inputs.mode = LoopMode::Overdub;
      first.clear();
      second = first;
      second.push_back({-1, pass + offset + note, 72});
    }
    for(int i = 1; i < 4; i++)
    {
      const int64_t on = pass + int64_t(i * bar) + beat;
      second.push_back({on, on + note, 72 + i});
    }
    second.insert(second.end(), first.begin(), first.end());
    play_to(h, pass + bar_frame(4.5), second);
    REQUIRE(h.node.transport.actualMode == LoopMode::Overdub);
    REQUIRE(h.node.loop.count == 2);
    CHECK(h.node.loop.note_count == 8);
    int in_second = 0;
    for(int i = 0; i < h.node.loop.note_count; i++)
    {
      CHECK(h.node.loop.notes[i].length > 0);
      in_second += h.node.loop.notes[i].pass == 1;
    }
    // Played before a recording ended, a note is the recording's.
    if(how == from_play || offset >= 0)
      CHECK(in_second == 4);

    // Rounds counted from a point of the loop where nothing starts, still
    // overdubbing, then playing.
    const int64_t len = h.node.loop.length;
    for(const auto mode : {LoopMode::Overdub, LoopMode::Play})
    {
      CAPTURE(int(mode));
      h.node.inputs.mode = mode;
      play_to(h, h.now + len, {});
      while(std::abs(h.node.transport.playbackPos - len * 3 / 32) > 512)
        h.run();
      h.out.clear();
      play_to(h, h.now + 3 * len, {});
      std::map<int, int> heard;
      for(auto& n : h.ons())
        heard[n.pitch]++;
      CHECK(heard == std::map<int, int>{
                {60, 3}, {61, 3}, {62, 3}, {63, 3}, {72, 3}, {73, 3}, {74, 3}, {75, 3}});
    }
  }
}

namespace
{
//! The looper of the switch scenarios: a quarter-note grid, ticks of a fifth
//! of a beat, the ticks carrying their place in the bars. Unless `playing` is
//! unset, a short note is played on each tick, its pitch going round an
//! octave.
struct switches_harness : midi_harness
{
  static constexpr int64_t beat = 24000;
  static constexpr int64_t frames = 4800;
  std::string_view shown{};
  int shown_count{};
  bool playing{true};
  int pitch{};

  switches_harness()
      : midi_harness{int(frames)}
  {
    musical = true;
    pending.reserve(64);
    node.inputs.quantif.value = halp::grid_value::note(0.25);
    node.inputs.postaction_bars.value = 0;
    // The looper's own defaults.
    node.inputs.start_from = decltype(node.inputs.start_from){}.value;
    node.inputs.at_max_layers = decltype(node.inputs.at_max_layers){}.value;
    node.inputs.mode = LoopMode::Stop;
    node.inputs.mode.update_controller = [this](std::string_view s) {
      shown = s;
      shown_count++;
    };
    for(int i = 0; i < 5; i++)
      tick_once();
  }

  void tick_once()
  {
    if(marking)
      return mark_tick(0);
    if(playing)
    {
      note_on(84 + pitch, 100);
      note_off(84 + pitch, 1000);
      pitch = (pitch + 1) % 12;
    }
    run(frames);
  }

  //! Marks: with `marking`, nothing is played but the mark a tick is given,
  //! over the whole tick; `heard` is the marks the loop plays, by the start
  //! of the tick they start in.
  bool marking{};
  std::vector<std::pair<int64_t, int>> heard;
  //! Notes add up, and stay.
  static constexpr bool overdub_replaces = false;
  void playing_marks() noexcept { playing = false; }
  void mark_tick(int id)
  {
    if(id > 0)
    {
      note_on(60 + id, 0);
      note_off(60 + id, int(frames) - 1);
    }
    const std::size_t seen = out.size();
    const int64_t at = now;
    run(frames);
    for(std::size_t i = seen; i < out.size(); i++)
      if(out[i].on)
        heard.emplace_back(at, out[i].pitch - 60);
  }
  int passes() const { return node.loop.count; }
  bool muted(int k) const { return node.loop.layers[k].muted; }
  bool stopped(int k) const { return node.loop.layers[k].stopped; }
  int undo_steps() const { return node.loop.done; }
  int64_t length() const { return node.loop.length; }
  int64_t position() const
  {
    return node.transport.playbackPos % std::max<int64_t>(1, node.loop.length);
  }
  //! The events of layer k.
  double signature(int k) const
  {
    int n = 0;
    for(int i = 0; i < node.loop.note_count; i++)
      n += node.loop.notes[i].pass == k;
    for(int i = 0; i < node.loop.control_count; i++)
      n += node.loop.controls[i].pass == k;
    return n;
  }
  void set_max_layers(int n) { node.inputs.max_layers.value = n; }
  void enable_capture() { }
  //! The score stops, and the binding gives the looper its empty tick; the
  //! next tick starts the score again from its start.
  void stop_score()
  {
    node.stop();
    run(0);
    now = 0;
  }
  //! Merges of MIDI passes are done at once.
  void slow_merges() { }
  //! Takes written in a folder of their own, as the worker would; how many
  //! the view was told of.
  std::unique_ptr<QTemporaryDir> take_dir;
  int take_count{};
  void enable_takes()
  {
    take_dir = std::make_unique<QTemporaryDir>();
    auto w = std::make_shared<Nodes::Looper::take_writer>();
    w->folder = take_dir->path();
    w->prefix = "t";
    w->extension = "take";
    node.writer = w;
    node.worker.request = [this](auto job) { Looper::worker_t::work(std::move(job))(node); };
    node.send_message = [this](const Nodes::Looper::view_message& m) { take_count = m.take; };
  }
  int takes() const { return take_count; }
};
}

#include "LooperSwitchesScenarios.hpp"

TEST_CASE("MIDI looper switches: an overdub pass is a layer from its first event on",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::lazy_layers(h);
}

TEST_CASE("MIDI looper: a muted pass merged into the one under it leaves what that one "
          "plays alone",
          "[fx][midi][looper][layers]")
{
  auto loop = std::make_unique<Nodes::Looper::midi_loop>();
  auto& l = *loop;
  auto heard_controls = [&] {
    int n = 0;
    for(int i = 0; i < l.control_count; i++)
      n += l.heard(l.controls[i]);
    return n;
  };
  l.begin_recording();
  l.add_control(100, 0xB0, 7, 10);
  l.length = 1000;
  l.pass_written = 1000;
  l.end_pass(OverdubMode::Merge);
  // The second pass moves the same controller where the first did.
  l.begin_overdub(0);
  l.add_control(100, 0xB0, 7, 90);
  l.advance_pass(1000.);
  l.end_pass(OverdubMode::Merge);
  REQUIRE(heard_controls() == 1);
  REQUIRE(l.heard(l.controls[1]));
  // Muted, it replaces nothing; merged, it is lost, and what it replaced is
  // heard as it was.
  l.set_muted(1, true);
  REQUIRE(l.heard(l.controls[0]));
  l.merge(0);
  CHECK(l.count == 1);
  CHECK(heard_controls() == 1);
  CHECK(l.controls[0].data2 == 10);
  CHECK(l.heard(l.controls[0]));
}

TEST_CASE("MIDI looper: the events of an erased pass make room for new ones once the "
          "store is full",
          "[fx][midi][looper][erase][undo]")
{
  using Nodes::Looper::midi_loop;
  for(const bool notes : {true, false})
  {
    INFO((notes ? "notes" : "controls"));
    auto loop = std::make_unique<midi_loop>();
    auto& l = *loop;
    const int max = notes ? midi_loop::max_notes : midi_loop::max_controls;
    const int& used = notes ? l.note_count : l.control_count;
    auto add = [&](int64_t pos) {
      if(notes)
        return l.add_note(pos, 1, 60, 100) != nullptr;
      l.full = false;
      l.add_control(pos, 0xB0, 7, uint8_t(pos & 127));
      return !l.full;
    };
    l.begin_recording();
    REQUIRE(add(0));
    l.length = 1000;
    l.pass_written = 1000;
    l.end_pass(OverdubMode::Merge);

    // A second pass fills the store, then is erased: undo can bring it back
    l.begin_overdub(0);
    while(used < max)
      REQUIRE(add(used % 1000));
    l.advance_pass(1000.);
    l.end_pass(OverdubMode::Merge);
    REQUIRE(l.erase(1));
    REQUIRE(l.count == 1);
    REQUIRE(used == max);
    REQUIRE(l.kept_used != 0);

    // A new pass records: the erased pass goes for good for it
    l.begin_overdub(0);
    CHECK(add(10));
    CHECK(!l.full);
    CHECK(l.kept_used == 0);
    CHECK(used == 2);
    l.advance_pass(1000.);
    l.end_pass(OverdubMode::Merge);
    CHECK(l.count == 2);

    // Without anything kept for undo, a full store drops what comes in
    while(used < max)
      REQUIRE(add(used % 1000));
    CHECK(!add(20));
    CHECK(l.full);
  }
}

TEST_CASE("MIDI looper switches: recording a loop", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::record_a_loop(h);
}

TEST_CASE("MIDI looper switches: a recording into an overdub, by After record or by Overdub on an empty loop", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::record_then_overdub(h);
}

TEST_CASE("MIDI looper switches: play and stop", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::play_and_stop(h);
}

TEST_CASE("MIDI looper switches: overdub", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::overdub(h);
}

TEST_CASE("MIDI looper switches: a new layer while overdubbing, without a jump", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::new_layer(h);
}

TEST_CASE("MIDI looper switches: Retrigger", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::retrigger(h);
}

TEST_CASE("MIDI looper switches: Start from", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::start_from(h);
}

TEST_CASE("MIDI looper switches: Undo and Redo", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::undo_redo(h);
}

TEST_CASE("MIDI looper switches: Mute layer and Erase layer, the newest or a stepped back one", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::mute_and_erase(h);
}

TEST_CASE("MIDI looper switches: Play / Stop layer, on the grid, nothing for Undo",
          "[fx][midi][looper][switches][stop]")
{
  switches_harness h;
  looper_switches::stop_and_play(h);
}

TEST_CASE("MIDI looper switches: with Reverse, a recording and the overdub after it come back "
          "reversed",
          "[fx][midi][looper][switches][reverse]")
{
  switches_harness h;
  looper_switches::reverse_record_then_overdub(h);
}

TEST_CASE("MIDI looper switches: Reverse turned on after recording, then an overdub",
          "[fx][midi][looper][switches][reverse]")
{
  switches_harness h;
  looper_switches::reverse_after_recording(h);
}

TEST_CASE("MIDI looper switches: with Reverse, an overdub going round several times",
          "[fx][midi][looper][switches][reverse]")
{
  for(const bool per_cycle : {false, true})
  {
    CAPTURE(per_cycle);
    switches_harness h;
    looper_switches::reverse_continuous_overdub(h, per_cycle);
  }
}

TEST_CASE("MIDI looper switches: Undo takes back the last action, an erase or a mute as a pass",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::undo_actions(h);
}

TEST_CASE("MIDI looper switches: Solo layer", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::solo(h);
}

TEST_CASE("MIDI looper switches: Toggle reverse, Half speed, Double speed", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::reverse_and_speed(h);
}

TEST_CASE("MIDI looper switches: At max layers", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::at_max_layers(h);
}

TEST_CASE("MIDI looper switches: Capture shows Play in Loop", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::capture_shows_play(h);
}

TEST_CASE("MIDI looper switches: presses before the grid queue", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::presses_queue(h);
}

TEST_CASE("MIDI looper switches: a cable on Loop asks once", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::cable_on_loop(h);
}

TEST_CASE("MIDI looper switches: the lanes' m and x act on the grid", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::lanes_on_the_grid(h);
}

TEST_CASE("MIDI looper switches: Per cycle with Extend", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::per_cycle_extend(h);
}

TEST_CASE("MIDI looper switches: Layer follows the two oldest layers merging",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::layer_follows_merges(h);
}

TEST_CASE("MIDI looper switches: a late stop just after a cycle cut leaves no empty layer",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::late_stop_after_cycle_cut(h);
}

TEST_CASE("MIDI looper switches: undo brings back the layer a pass replaced",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::replace_muted_undo(h);
}

TEST_CASE("MIDI looper switches: the score stopping closes the layer", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::stop_closes_layer(h);
}

TEST_CASE("MIDI looper switches: the score started again after a stop plays the loop, Mode untouched",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::restart_after_stop(h);
}

TEST_CASE("MIDI looper switches: undo while a pass is taken in over a merge into newest keeps the merge",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  looper_switches::undo_while_taking_over_a_merge(h);
}

TEST_CASE("MIDI looper switches: a solo made while the two oldest layers merge is undone by soloing again",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  looper_switches::solo_while_merging(h);
}

TEST_CASE("MIDI looper switches: what a recording's bars cut off goes into the overdub after it",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  looper_switches::bars_cut_carried_into_the_overdub(h);
}

TEST_CASE("MIDI looper switches: a merge loses a muted layer until it is undone, and keeps two muted ones",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  looper_switches::merge_with_muted_layers(h);
}

TEST_CASE("MIDI looper switches: Record on a loop overdubs it, and records once it is cleared",
          "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::record_overdubs_a_loop(h);
}

TEST_CASE("MIDI looper switches: Undo or Clear while recording starts it again",
          "[fx][midi][looper][switches]")
{
  for(const bool clear : {false, true})
  {
    INFO(clear);
    switches_harness h;
    looper_switches::undo_while_recording(h, clear);
  }
}

TEST_CASE("MIDI looper switches: Layer reaches every layer, and Next layer stops at the "
          "newest",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  auto& in = h.node.inputs;
  h.set_max_layers(12);
  looper_switches::record_loop(h);
  looper_switches::at_beat(h, in.overdub);
  for(int i = 0; i < 9; i++)
    looper_switches::at_beat(h, in.new_layer);
  looper_switches::at_beat(h, in.play);
  REQUIRE(h.passes() == 11);
  CHECK(in.layer.value == 11);
  in.layer.value = 1;
  for(int i = 0; i < 20; i++)
    looper_switches::press(h, in.next_layer);
  CHECK(in.layer.value == 11);
  looper_switches::at_beat(h, in.mute_layer);
  CHECK(h.muted(10));
  // Past the most layers there can be, a new one merges into the newest.
  for(int i = 0; i < 3; i++)
  {
    looper_switches::at_beat(h, in.overdub);
    looper_switches::at_beat(h, in.play);
  }
  CHECK(h.passes() == 12);
}

TEST_CASE("MIDI looper switches: a merged layer keeps what it replaced, muted or not",
          "[fx][midi][looper][switches][layers]")
{
  switches_harness h;
  h.playing = false;
  auto& in = h.node.inputs;
  in.overdub_mode.value = Looper::OverdubMode::Replace;
  h.set_max_layers(2);
  // A note on each beat, the same pitch over every pass: each pass replaces
  // the ones under it where it went.
  auto beat_note = [&] {
    while(h.now % switches_harness::beat != 0)
      h.tick_once();
    h.note_on(60, 10);
    h.note_off(60, 2000);
  };
  looper_switches::press_off_beat(h, in.rec_play_dub);
  for(int i = 0; i < 4; i++)
  {
    beat_note();
    h.tick_once();
  }
  looper_switches::press(h, in.rec_play_dub);
  looper_switches::next_beat(h);
  REQUIRE(h.length() == 4 * switches_harness::beat);
  auto heard = [&] {
    int n = 0;
    for(int i = 0; i < h.node.loop.note_count; i++)
      n += h.node.loop.heard(h.node.loop.notes[i], Looper::OverdubMode::Replace);
    return n;
  };
  REQUIRE(heard() == 4);
  // Two overdubs over the first beat: the second is past Max layers and goes
  // into the first.
  for(int k = 0; k < 2; k++)
  {
    while(h.position() != 0)
      h.tick_once();
    in.mode = LoopMode::Overdub;
    beat_note();
    h.tick_once();
    in.mode = LoopMode::Play;
    looper_switches::next_beat(h);
  }
  REQUIRE(h.passes() == 2);
  CHECK(heard() == 4);
  // Muted, the merged layer replaces nothing; unmuted, it replaces again what
  // both of its passes did.
  in.layer.value = 2;
  looper_switches::at_beat(h, in.mute_layer);
  CHECK(heard() == 4);
  looper_switches::at_beat(h, in.mute_layer);
  CHECK(heard() == 4);
  // Erased, what it replaced is heard again.
  looper_switches::at_beat(h, in.erase_layer);
  CHECK(h.passes() == 1);
  CHECK(heard() == 4);
}

TEST_CASE("MIDI looper switches: a recording ends into an overdub on the frame it ends on",
          "[fx][midi][looper][switches]")
{
  for(const bool on_empty : {false, true})
  {
    switches_harness h;
    h.playing = false;
    auto& in = h.node.inputs;
    if(on_empty)
    {
      looper_switches::press_off_beat(h, in.overdub);
    }
    else
    {
      in.after_record.value = Nodes::Looper::AfterRecord::Overdub;
      looper_switches::press_off_beat(h, in.rec_play_dub);
    }
    looper_switches::next_beat(h);
    // A note held from the second tick of the recording.
    h.note_on(60, 100);
    h.tick_once();
    looper_switches::press(h, in.rec_play_dub);
    while(h.now % switches_harness::beat != switches_harness::beat - switches_harness::frames)
      h.tick_once();
    // One on the last frame of the recording, one on the first of the overdub.
    h.note_on(64, switches_harness::frames - 1);
    h.tick_once();
    REQUIRE(looper_switches::mode(h) == Nodes::Looper::LoopMode::Record);
    h.note_on(67, 0);
    h.tick_once();
    REQUIRE(looper_switches::mode(h) != Nodes::Looper::LoopMode::Record);
    // The held note let go a tick into the overdub.
    h.note_off(60, 0);
    h.note_off(64, 0);
    h.note_off(67, 10);
    h.tick_once();
    looper_switches::press_off_beat(h, in.play);
    looper_switches::next_beat(h);

    const int64_t len = switches_harness::beat;
    REQUIRE(h.length() == len);
    REQUIRE(h.passes() == 2);
    auto find = [&](int pitch) -> const Nodes::Looper::midi_note& {
      for(int i = 0; i < h.node.loop.note_count; i++)
        if(h.node.loop.notes[i].pitch == pitch)
          return h.node.loop.notes[i];
      FAIL("no note " << pitch);
      throw;
    };
    int count60 = 0;
    for(int i = 0; i < h.node.loop.note_count; i++)
      count60 += h.node.loop.notes[i].pitch == 60;
    CHECK(count60 == 1);
    // Held across the end of the loop: one note of the recording, which wraps
    // round to where it was let go.
    const auto& held = find(60);
    CHECK(held.pass == 0);
    CHECK(held.start == switches_harness::frames + 100);
    CHECK(held.length == len - (switches_harness::frames + 100) + switches_harness::frames);
    CHECK(find(64).pass == 0);
    CHECK(find(64).start == len - 1);
    CHECK(find(67).pass == 1);
    CHECK(find(67).start == 0);
  }
}

TEST_CASE("MIDI looper switches: the actions allocate nothing", "[fx][midi][looper][switches]")
{
  switches_harness h;
  h.playing = false;
  int layer{};
  bool reverse{};
  float speed{};
  h.node.inputs.layer.update_controller = [&layer](int v) { layer = v; };
  h.node.inputs.reverse.update_controller = [&reverse](bool v) { reverse = v; };
  h.node.inputs.speed.update_controller = [&speed](float v) { speed = v; };
  int allocated = -1;
  {
    alloc_counter::scope counter;
    looper_switches::exercise(h);
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
  // The last recording, overdubbed with nothing: no layer.
  CHECK(h.passes() == 1);
  CHECK(h.shown_count > 5);
}

namespace
{
//! Four bars at 120 bpm and 48 kHz; a whole note of the grid is a bar.
constexpr int64_t quantize_loop_length = 384000;

//! Records a four-bar loop with one note of `pitch` at `at`, `length` frames
//! long, and plays it from its start. The grid is a whole note.
void quantize_loop(midi_harness& h, int64_t at, int64_t length, int pitch = 60)
{
  constexpr int64_t len = quantize_loop_length;
  h.node.inputs.grid.value = halp::grid_value::note(1.f);
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(at);
  h.note_on(pitch, 0);
  if(at + length <= len)
  {
    h.run_frames(length);
    h.note_off(pitch, 0);
    h.run_frames(len - at - length);
    h.node.inputs.mode = LoopMode::Play;
  }
  else
  {
    // Let go after the recording ended: the note wraps to the loop's start.
    h.run_frames(len - at);
    h.node.inputs.mode = LoopMode::Play;
    h.run_frames(at + length - len);
    h.note_off(pitch, 0);
    h.run_frames(len - (at + length - len));
  }
  REQUIRE(h.node.loop.length == len);
  REQUIRE(h.node.loop.note_count == 1);
  REQUIRE(h.node.loop.notes[0].length == length);
}

//! The note-ons and note-offs of `pitch` alternate, an on first.
bool alternates(const std::vector<out_note>& out, int pitch)
{
  bool sounding = false;
  for(auto& n : out)
  {
    if(n.pitch != pitch)
      continue;
    if(n.on == sounding)
      return false;
    sounding = n.on;
  }
  return true;
}

int ons_of(const midi_harness& h, int pitch, int64_t from, int64_t to)
{
  int k = 0;
  for(auto& n : h.out)
    k += n.on && n.pitch == pitch && n.at >= from && n.at < to;
  return k;
}

//! Plays to loop position `pos` of the round that starts at `round`.
void play_to_position(midi_harness& h, int64_t round, int64_t pos)
{
  h.run_frames(round + pos - h.now);
}

//! A note pulled later while it sounds: a second note-on for it, then, as
//! Quantize goes back to 0 in the middle of the pulled note, its note-off
//! behind the playhead.
void quantize_later_and_back(midi_harness& h)
{
  constexpr int64_t len = quantize_loop_length;
  quantize_loop(h, 60000, 20000);
  const int64_t start = h.now;
  play_to_position(h, start, 70000);
  // Pulled half way to the bar line at 96000: it starts at 78000.
  h.node.inputs.strength.value = 0.5f;
  play_to_position(h, start + len, 85000);
  h.node.inputs.strength.value = 0.f;
  h.run_frames(start + 5 * len - h.now);
}
}

TEST_CASE("MIDI looper: a note Quantize moves later while it sounds starts once, and "
          "plays every round after",
          "[fx][midi][looper][quantize]")
{
  constexpr int64_t len = quantize_loop_length;
  midi_harness h{500};
  h.out.clear();
  quantize_later_and_back(h);
  const int64_t start = h.now - 5 * len;
  stop_and_collect(h);
  CHECK(alternates(h.out, 60));
  CHECK(balanced(h.out));
  for(int k = 0; k < 5; k++)
  {
    INFO(k);
    CHECK(ons_of(h, 60, start + k * len, start + (k + 1) * len) == 1);
  }
  // At Quantize 0 again, where it was recorded.
  for(auto& n : h.out)
    if(n.on && n.at >= start + 2 * len)
      CHECK((n.at - start) % len == 60000);
}

TEST_CASE("MIDI looper: a note Quantize moves earlier while it sounds still ends, and "
          "plays every round after",
          "[fx][midi][looper][quantize]")
{
  constexpr int64_t len = quantize_loop_length;
  midi_harness h{500};
  quantize_loop(h, 40000, 20000);
  h.out.clear();
  const int64_t start = h.now;
  play_to_position(h, start, 50000);
  // Pulled to the bar line at 0: its end, at 20000, is behind the playhead.
  h.node.inputs.strength.value = 1.f;
  h.run_frames(start + 4 * len - h.now);
  stop_and_collect(h);
  CHECK(alternates(h.out, 60));
  CHECK(balanced(h.out));
  for(int k = 0; k < 4; k++)
  {
    INFO(k);
    CHECK(ons_of(h, 60, start + k * len, start + (k + 1) * len) == 1);
  }
  for(auto& n : h.out)
    if(n.at >= start + len)
      CHECK((n.at - start) % len == (n.on ? 0 : 20000));
}

TEST_CASE("MIDI looper: a note Quantize pulls across the loop's end while it sounds "
          "starts once",
          "[fx][midi][looper][quantize]")
{
  constexpr int64_t len = quantize_loop_length;
  for(auto held : {HeldNotes::Wrap, HeldNotes::Truncate})
  {
    INFO(int(held));
    midi_harness h{500};
    h.node.inputs.held = held;
    quantize_loop(h, 380000, 10000);
    // Past the end of the note the last round left sounding.
    const int64_t start = h.now;
    play_to_position(h, start, 20000);
    h.out.clear();
    play_to_position(h, start, 382000);
    // Pulled to the bar line at the loop's end, which is its start.
    h.node.inputs.strength.value = 1.f;
    h.run_frames(start + 4 * len - h.now);
    stop_and_collect(h);
    CHECK(alternates(h.out, 60));
    CHECK(balanced(h.out));
    // The round it was pulled in, it started at 380000. Wrapped, it still
    // sounds at 0 of the next round, where it would start again: it goes on
    // to its end instead. Then it starts at 0.
    CHECK(ons_of(h, 60, start, start + len) == 1);
    CHECK(ons_of(h, 60, start + len, start + 2 * len) == (held == HeldNotes::Wrap ? 0 : 1));
    for(int k = 2; k < 4; k++)
    {
      INFO(k);
      CHECK(ons_of(h, 60, start + k * len, start + (k + 1) * len) == 1);
    }
  }
}

TEST_CASE("MIDI looper: after Quantize moved a sounding note, the same key played live "
          "is heard",
          "[fx][midi][looper][quantize]")
{
  constexpr int64_t len = quantize_loop_length;
  for(const bool earlier : {false, true})
  {
    INFO(earlier);
    midi_harness h{500};
    h.node.inputs.passthrough = Passthrough::Full;
    if(earlier)
    {
      quantize_loop(h, 40000, 20000);
      play_to_position(h, h.now, 50000);
      h.node.inputs.strength.value = 1.f;
      h.run_frames(2 * len);
    }
    else
    {
      quantize_later_and_back(h);
    }
    // Where the loop plays nothing. The rounds start on multiples of the
    // loop's length.
    const int64_t round = h.now - h.now % len;
    play_to_position(h, round + len, 200000);
    h.out.clear();
    h.note_on(60, 0);
    h.run_frames(1000);
    h.note_off(60, 0);
    h.run_frames(1000);
    REQUIRE(h.out.size() == 2);
    CHECK(h.out[0].on);
    CHECK(h.out[0].at == round + len + 200000);
    CHECK(!h.out[1].on);
    CHECK(h.out[1].at == round + len + 201000);
  }
}

TEST_CASE("MIDI looper: Quantize ends and the grid changed while a note sounds leave it "
          "playing every round",
          "[fx][midi][looper][quantize]")
{
  constexpr int64_t len = quantize_loop_length;
  // The note is at 40000 for 20000 frames, Quantize 0.5 on a whole note: it
  // plays from 20000 to 40000, to 78000 with its end pulled.
  enum change
  {
    ends_off,
    ends_on,
    grid_half
  };
  for(const change what : {ends_off, ends_on, grid_half})
  {
    INFO(int(what));
    midi_harness h{500};
    quantize_loop(h, 40000, 20000);
    h.node.inputs.strength.value = 0.5f;
    h.node.inputs.quantize_ends.value = what == ends_off;
    h.out.clear();
    const int64_t start = h.now;
    switch(what)
    {
      case ends_off:
        // Its end goes from 78000 back to 40000, behind the playhead.
        play_to_position(h, start, 60000);
        h.node.inputs.quantize_ends.value = false;
        break;
      case ends_on:
        // Its end goes from 40000 to 78000.
        play_to_position(h, start, 30000);
        h.node.inputs.quantize_ends.value = true;
        break;
      case grid_half:
        // Its start goes from 20000 to 44000, ahead of the playhead.
        play_to_position(h, start, 30000);
        h.node.inputs.grid.value = halp::grid_value::note(0.5f);
        break;
    }
    h.run_frames(start + 4 * len - h.now);
    stop_and_collect(h);
    CHECK(alternates(h.out, 60));
    CHECK(balanced(h.out));
    // Moved ahead of the playhead once it ended, it plays there as well the
    // round it was moved in.
    CHECK(ons_of(h, 60, start, start + len) == (what == grid_half ? 2 : 1));
    for(int k = 1; k < 4; k++)
    {
      INFO(k);
      CHECK(ons_of(h, 60, start + k * len, start + (k + 1) * len) == 1);
    }
  }
}

TEST_CASE("MIDI looper: Quantize changed while notes sound allocates nothing",
          "[fx][midi][looper][quantize]")
{
  midi_harness h{500};
  h.pending.reserve(64);
  h.out.reserve(100000);
  h.controls_out.reserve(100000);
  int allocated = -1;
  {
    alloc_counter::scope counter;
    quantize_later_and_back(h);
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
  CHECK(alternates(h.out, 60));
}

namespace
{
//! The pitches of the note-ons of a MIDI file of the takes folder.
std::vector<int> take_pitches(const QString& path)
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return {};
  const auto bytes = f.readAll();
  libremidi::reader r;
  std::vector<uint8_t> raw(bytes.begin(), bytes.end());
  r.parse(raw);
  std::vector<int> res;
  for(auto& ev : r.tracks[0])
    if(mtk::classify(ev.m) == mtk::midi_kind::note_on)
      res.push_back(ev.m.bytes[1]);
  std::sort(res.begin(), res.end());
  return res;
}

std::shared_ptr<Nodes::Looper::take_writer> temp_writer(const QTemporaryDir& dir)
{
  auto writer = std::make_shared<Nodes::Looper::take_writer>();
  writer->folder = dir.path();
  writer->prefix = "m";
  writer->extension = "mid";
  return writer;
}
}

TEST_CASE("MIDI looper: a take asked for while a pass is taken in has it as far as it "
          "went",
          "[fx][midi][looper][takes]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  h.node.writer = temp_writer(dir);
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    Looper::worker_t::work(std::move(job))(h.node);
  };
  auto view = std::make_unique<Nodes::Looper::view_message>();
  h.node.send_message = [&](const Nodes::Looper::view_message& m) { *view = m; };

  // Asked for while recording: what was recorded so far.
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run();
  h.note_off(60, 20);
  h.run_frames(320);
  h.node.process_message({.pass = -1, .layers = -1, .mute = false, .take = 1});
  h.run_frames(320);
  CHECK(h.node.transport.actualMode == LoopMode::Record);
  REQUIRE(view->answered == 1);
  CHECK(take_pitches(dir.path() + "/m-take1.mid") == std::vector<int>{60});
  // Every file: Export only chooses which of them Send places.
  CHECK(
      view->take_files()
      == std::vector<std::string>{
          QString(dir.path() + "/m-take1.mid").toStdString(),
          QString(dir.path() + "/m-take1-layer1.mid").toStdString()});

  // The recording closes with a take of its own.
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(640);
  REQUIRE(view->take == 2);

  // Asked for while overdubbing: both passes, the open one with the note it
  // has so far and the one still held.
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 10);
  h.run();
  h.note_off(67, 20);
  h.note_on(72, 30);
  h.run_frames(128);
  h.node.process_message({.pass = -1, .layers = -1, .mute = false, .take = 2});
  h.run_frames(128);
  CHECK(h.node.transport.actualMode == LoopMode::Overdub);
  REQUIRE(view->answered == 2);
  CHECK(view->take == 3);
  CHECK(take_pitches(dir.path() + "/m-take3.mid") == std::vector<int>{60, 67, 72});
  // Overdubbing goes on into the same pass.
  CHECK(h.node.loop.count == 2);
  CHECK(h.node.loop.taking);
}

TEST_CASE("MIDI looper: the files of a pass alone, asked for by a lane's drag",
          "[fx][midi][looper][takes][drag]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  h.node.writer = temp_writer(dir);
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    Looper::worker_t::work(std::move(job))(h.node);
  };
  auto view = std::make_unique<Nodes::Looper::view_message>();
  h.node.send_message = [&](const Nodes::Looper::view_message& m) { *view = m; };

  // A recording, then an overdub that goes on: the takes are of the mix.
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 10);
  h.run();
  h.note_off(60, 20);
  h.run_frames(320);
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(320);
  REQUIRE(view->take == 1);
  h.note_on(67, 10);
  h.run();
  h.note_off(67, 20);
  h.run_frames(64);
  REQUIRE(h.node.loop.count == 2);

  // The open pass alone, as far as it went.
  h.node.process_message({.pass = 1, .layers = 2, .mute = false, .take = 1, .last = 1});
  h.run_frames(64);
  REQUIRE(view->part_answered == 1);
  REQUIRE(view->part_answer == 1);
  const auto files = view->part_files();
  REQUIRE(files.size() == 1);
  CHECK(QFileInfo::exists(QString::fromStdString(files[0])));
  CHECK(take_pitches(QString::fromStdString(files[0])) == std::vector<int>{67});
  // Only that file: no mix, no other layer. The last take is still the one.
  CHECK(files[0] == dir.path().toStdString() + "/m-take2-layer2.mid");
  CHECK(!QFileInfo::exists(dir.path() + "/m-take2.mid"));
  CHECK(!QFileInfo::exists(dir.path() + "/m-take2-layer1.mid"));
  CHECK(view->take == 1);
  CHECK(view->answered == 0);

  // The first pass alone; a later take does not take the number of a part.
  h.node.process_message({.pass = 0, .layers = 2, .mute = false, .take = 2, .last = 0});
  h.run_frames(64);
  REQUIRE(view->part_answer == 2);
  REQUIRE(view->part_files().size() == 1);
  CHECK(take_pitches(QString::fromStdString(view->part_files()[0])) == std::vector<int>{60});
  CHECK(view->part_files()[0] == dir.path().toStdString() + "/m-take3-layer1.mid");
  h.node.process_message({.pass = -1, .layers = -1, .mute = false, .take = 3});
  h.run_frames(64);
  REQUIRE(view->answered == 3);
  CHECK(
      view->take_files()
      == std::vector<std::string>{
          dir.path().toStdString() + "/m-take4.mid",
          dir.path().toStdString() + "/m-take4-layer1.mid",
          dir.path().toStdString() + "/m-take4-layer2.mid"});

  // Asked of a loop that changed since: answered with nothing.
  h.node.process_message({.pass = 0, .layers = 5, .mute = false, .take = 4, .last = 0});
  h.run_frames(64);
  CHECK(view->part_answered == 4);
  CHECK(view->part_answer == 2);
}

TEST_CASE("MIDI looper: the score stopping while a pass is taken in writes a take of the "
          "loop as it is heard and of each pass",
          "[fx][midi][looper][takes]")
{
  for(const bool recording : {false, true})
  {
    INFO(recording);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // The jobs run once the looper is gone, as when the process is removed
    // as the score stops.
    std::vector<Nodes::Looper::midi_take_job> jobs;
    {
      auto h = std::make_unique<midi_harness>();
      h->node.writer = temp_writer(dir);
      h->node.worker.request = [&](Nodes::Looper::midi_take_job job) {
        jobs.push_back(std::move(job));
      };
      if(recording)
      {
        h->node.inputs.mode = LoopMode::Record;
        h->note_on(60, 10);
        h->run();
        h->note_off(60, 20);
        h->run_frames(320);
      }
      else
      {
        record(*h, 640, [](midi_harness& h) {
          h.note_on(60, 10);
          h.note_off(60, 20);
        });
        h->run_frames(640);
        jobs.clear();
        h->node.inputs.mode = LoopMode::Overdub;
        h->note_on(67, 10);
        h->run();
        h->note_off(67, 20);
        h->run_frames(128);
      }
      REQUIRE(jobs.empty());
      stop_and_collect(*h);
    }
    REQUIRE(jobs.size() == 1);
    CHECK(jobs[0].alone);
    REQUIRE(jobs[0].run());
    const auto files = QDir{dir.path()}.entryList({"*.mid"}, QDir::Files, QDir::Name);
    if(recording)
      CHECK(files == QStringList{"m-take1-layer1.mid", "m-take1.mid"});
    else
      CHECK(
          files == QStringList{"m-take1-layer1.mid", "m-take1-layer2.mid", "m-take1.mid"});
    CHECK(
        take_pitches(dir.path() + "/m-take1.mid")
        == (recording ? std::vector<int>{60} : std::vector<int>{60, 67}));
    CHECK(take_pitches(dir.path() + "/m-take1-layer1.mid") == std::vector<int>{60});
    if(!recording)
      CHECK(take_pitches(dir.path() + "/m-take1-layer2.mid") == std::vector<int>{67});
  }
}

TEST_CASE("MIDI looper: the score stopping leaves a take of the mix and of each pass "
          "unless the last take has them, without allocating; the views are told",
          "[fx][midi][looper][takes][stopped]")
{
  for(const auto files : {Nodes::Looper::TakeFiles::Mix, Nodes::Looper::TakeFiles::Both})
  {
    INFO(int(files));
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    std::vector<Nodes::Looper::midi_take_job> jobs;
    jobs.reserve(16);
    std::vector<Nodes::Looper::view_message> told;
    {
      auto h = std::make_unique<midi_harness>();
      h->node.inputs.exported.value = files;
      h->node.writer = temp_writer(dir);
      h->node.writer->tell_views
          = [&](const Nodes::Looper::view_message& m) { told.push_back(m); };
      h->node.worker.request = [&](Nodes::Looper::midi_take_job job) {
        jobs.push_back(std::move(job));
      };
      auto write = [&] {
        for(int i = 0; i < 8 && !jobs.empty(); i++)
        {
          auto done = std::move(jobs);
          jobs.clear();
          jobs.reserve(16);
          for(auto& j : done)
            Looper::worker_t::work(std::move(j))(h->node);
        }
      };
      h->pending.reserve(64);
      h->out.reserve(10000);
      record(*h, 640, [](midi_harness& h) {
        h.note_on(60, 10);
        h.note_off(60, 20);
      });
      h->run_frames(640);
      write();
      h->node.inputs.mode = LoopMode::Overdub;
      h->note_on(67, 10);
      h->run();
      h->note_off(67, 20);
      h->run_frames(640);
      h->node.inputs.mode = LoopMode::Play;
      h->run_frames(640);
      write();
      REQUIRE(h->node.loop.count == 2);
      REQUIRE(jobs.empty());

      // Played, the score stops: the looper is gone after it.
      int allocated = -1;
      {
        alloc_counter::scope counter;
        h->node.stop();
        h->node(h->tick(0));
        allocated = counter.allocations();
      }
      CHECK(allocated == 0);
    }

    if(files == Nodes::Looper::TakeFiles::Both)
    {
      // The last take has the mix and each pass as they are.
      CHECK(jobs.empty());
      continue;
    }

    REQUIRE(jobs.size() == 1);
    REQUIRE(jobs[0].stop);
    REQUIRE(jobs[0].run());
    const QString base = dir.path() + "/m-take3";
    CHECK(take_pitches(base + ".mid") == std::vector<int>{60, 67});
    CHECK(take_pitches(base + "-layer1.mid") == std::vector<int>{60});
    CHECK(take_pitches(base + "-layer2.mid") == std::vector<int>{67});

    REQUIRE(told.size() == 1);
    const auto& m = told[0];
    CHECK(m.stopped);
    CHECK(m.take == 3);
    CHECK(m.take_mix);
    CHECK(m.take_layers == 2);
    CHECK(m.layers == 2);
    CHECK(m.take_version == m.version);
    CHECK(m.mode == int(LoopMode::Stop));
    CHECK(
        m.take_files()
        == std::vector<std::string>{
            QString(base + ".mid").toStdString(), QString(base + "-layer1.mid").toStdString(),
            QString(base + "-layer2.mid").toStdString()});
  }
}

TEST_CASE("MIDI looper: a take asked for allocates nothing", "[fx][midi][looper][takes]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  midi_harness h;
  h.node.writer = temp_writer(dir);
  std::vector<Nodes::Looper::midi_take_job> jobs;
  jobs.reserve(16);
  h.node.worker.request = [&](Nodes::Looper::midi_take_job job) {
    jobs.push_back(std::move(job));
  };
  h.pending.reserve(64);
  h.out.reserve(10000);
  record(h, 640, [](midi_harness& h) {
    h.note_on(60, 10);
    h.note_off(60, 20);
  });
  h.run_frames(640);
  h.node.inputs.mode = LoopMode::Overdub;
  h.run();
  // The takes the passes closed with are written.
  for(int i = 0; i < 8 && !jobs.empty(); i++)
  {
    auto done = std::move(jobs);
    jobs.clear();
    jobs.reserve(16);
    for(auto& j : done)
      Looper::worker_t::work(std::move(j))(h.node);
  }
  jobs.clear();
  int allocated = -1;
  {
    alloc_counter::scope counter;
    h.node.process_message({.pass = -1, .layers = -1, .mute = false, .take = 1});
    h.run();
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
  CHECK(jobs.size() == 1);
}

TEST_CASE("MIDI looper switches: Quantif on Loop waits for the loop's start", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::quantif_loop(h);
}

TEST_CASE("MIDI looper switches: Quantif on Loop before there is a loop is Bars bars", "[fx][midi][looper][switches]")
{
  switches_harness h;
  looper_switches::quantif_loop_empty(h);
}

// ---------------------------------------------------------------------------
// Replace over three layers.
// ---------------------------------------------------------------------------

namespace
{
constexpr int64_t replace_len = 1280;

//! Replace's overdub settings, without a grid: a loop of replace_len
//! frames, Replace per pitch, notes wrapping, passes whole.
void replace_preset(midi_harness& h)
{
  h.node.inputs.overdub_mode = OverdubMode::Replace;
  h.node.inputs.held = HeldNotes::Wrap;
  h.node.inputs.strength.value = 0.f;
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.inputs.at_max_layers = Nodes::Looper::AtMaxLayers::MergeIntoNewest;
  h.node.inputs.max_layers.value = 8;
}

struct played
{
  int64_t at; //!< frames from the start of `perform`
  int pitch;
  int channel{1};
};

//! Runs `len` frames, playing each note 20 frames long at its time.
void perform(midi_harness& h, int64_t len, std::vector<played> notes)
{
  struct ev
  {
    int64_t at;
    bool on;
    int pitch, ch;
  };
  std::vector<ev> evs;
  for(auto& n : notes)
  {
    evs.push_back({n.at, true, n.pitch, n.channel});
    evs.push_back({n.at + 20, false, n.pitch, n.channel});
  }
  int64_t t = 0;
  while(t < len)
  {
    const int64_t n = std::min<int64_t>(h.buffer_size, len - t);
    for(auto& e : evs)
      if(e.at >= t && e.at < t + n)
      {
        if(e.on)
          h.note_on(e.pitch, int(e.at - t), 100, e.ch);
        else
          h.note_off(e.pitch, int(e.at - t), e.ch);
      }
    h.run(n);
    t += n;
  }
}

//! Four notes a quarter of the loop apart, from 100 on.
std::vector<played> melody(std::array<int, 4> pitches, int ch = 1)
{
  std::vector<played> r;
  for(int i = 0; i < 4; i++)
    r.push_back({100 + i * replace_len / 4, pitches[i], ch});
  return r;
}

std::multiset<std::pair<int, int>> round_notes(midi_harness& h)
{
  h.out.clear();
  h.run_frames(replace_len);
  std::multiset<std::pair<int, int>> r;
  for(auto& n : h.ons())
    r.insert({n.channel, n.pitch});
  return r;
}

std::multiset<int> pitches_of(const std::multiset<std::pair<int, int>>& notes)
{
  std::multiset<int> r;
  for(auto& [ch, p] : notes)
    r.insert(p);
  return r;
}
}

TEST_CASE("MIDI looper Replace: a third layer silences the pitches it plays, of both "
          "layers under it, and only those",
          "[fx][midi][looper][replace]")
{
  struct variant
  {
    const char* name;
    std::array<int, 4> third;
    std::multiset<int> heard;
  };
  // Layer 1: 60 62 64 65. Layer 2: 60 62 67 69, replacing the 60 and the 62
  // of layer 1.
  const variant variants[] = {
      // Pitches only layer 1 had, still heard: layer 3 replaces them.
      {"layer 1's unreplaced pitches", {64, 65, 64, 65}, {60, 62, 67, 69, 64, 65, 64, 65}},
      // Pitches layer 2 replaced in layer 1 already: they do not come back.
      {"layer 1's replaced pitches", {60, 62, 60, 62}, {67, 69, 64, 65, 60, 62, 60, 62}},
      // Pitches only layer 2 had.
      {"layer 2's pitches", {67, 69, 67, 69}, {60, 62, 64, 65, 67, 69, 67, 69}},
      // New pitches replace nothing: every earlier note is still heard.
      {"new pitches", {72, 74, 76, 77}, {60, 62, 67, 69, 64, 65, 72, 74, 76, 77}},
  };
  for(const auto& v : variants)
  {
    DYNAMIC_SECTION(v.name)
    {
      midi_harness h;
      replace_preset(h);
      h.node.inputs.mode = LoopMode::Record;
      perform(h, replace_len, melody({60, 62, 64, 65}));
      h.node.inputs.mode = LoopMode::Play;
      REQUIRE(h.node.loop.length == replace_len);

      h.node.inputs.mode = LoopMode::Overdub;
      perform(h, replace_len, melody({60, 62, 67, 69}));
      h.node.inputs.mode = LoopMode::Play;
      h.run();
      REQUIRE(h.node.loop.count == 2);
      CHECK(pitches_of(round_notes(h)) == std::multiset<int>{60, 62, 64, 65, 67, 69});

      h.node.inputs.mode = LoopMode::Overdub;
      perform(h, replace_len, melody(v.third));
      h.node.inputs.mode = LoopMode::Play;
      h.run();
      REQUIRE(h.node.loop.count == 3);
      CHECK(pitches_of(round_notes(h)) == v.heard);
      // And the round after.
      CHECK(pitches_of(round_notes(h)) == v.heard);
    }
  }
}

TEST_CASE("MIDI looper Replace: an overdub going on round the loop is one layer, which "
          "replaces nothing of its own first round",
          "[fx][midi][looper][replace]")
{
  // The preset's flow: four bars of recording, then overdubbing until told
  // otherwise. What is played on the second round of that overdub is in the
  // same layer as the first round.
  midi_harness h;
  replace_preset(h);
  h.node.inputs.mode = LoopMode::Record;
  perform(h, replace_len, melody({60, 62, 64, 65}));
  h.node.inputs.mode = LoopMode::Overdub;
  perform(h, replace_len, melody({60, 62, 67, 69}));
  perform(h, replace_len, melody({67, 69, 71, 72}));
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.length == replace_len);
  CHECK(h.node.loop.count == 2);
  // 60 and 62 of layer 1 replaced; 64 and 65 heard; both rounds of the
  // overdub heard together.
  CHECK(
      pitches_of(round_notes(h))
      == std::multiset<int>{64, 65, 60, 62, 67, 69, 67, 69, 71, 72});
}

TEST_CASE("MIDI looper Replace: a pass replaces only where it went, from where the "
          "overdub started, not from its first note",
          "[fx][midi][looper][replace]")
{
  SECTION("started at the loop's start, first note half way")
  {
    midi_harness h;
    replace_preset(h);
    h.node.inputs.mode = LoopMode::Record;
    perform(h, replace_len, melody({60, 60, 60, 60}));
    h.node.inputs.mode = LoopMode::Overdub;
    // Stops three quarters of the way round: the 60 at 3/4 + 100 is past it.
    perform(h, replace_len * 3 / 4, {{replace_len / 2 + 200, 60}});
    h.node.inputs.mode = LoopMode::Play;
    h.run();
    REQUIRE(h.node.loop.count == 2);
    int replaced = 0;
    for(int i = 0; i < h.node.loop.note_count; i++)
    {
      const auto& n = h.node.loop.notes[i];
      if(n.pass == 0)
      {
        CHECK(bool(n.replaced_by) == (n.start < replace_len * 3 / 4));
        replaced += bool(n.replaced_by);
      }
    }
    CHECK(replaced == 3);
    CHECK(pitches_of(round_notes(h)) == std::multiset<int>{60, 60});
  }
  SECTION("started half way, once round")
  {
    midi_harness h;
    replace_preset(h);
    h.node.inputs.mode = LoopMode::Record;
    perform(h, replace_len, melody({60, 60, 60, 60}));
    h.node.inputs.mode = LoopMode::Play;
    h.run_frames(replace_len / 2);
    h.node.inputs.mode = LoopMode::Overdub;
    perform(h, replace_len, {{10, 60}});
    h.node.inputs.mode = LoopMode::Play;
    h.run();
    REQUIRE(h.node.loop.count == 2);
    CHECK(pitches_of(round_notes(h)) == std::multiset<int>{60});
  }
}

TEST_CASE("MIDI looper Replace: a pitch replaces that pitch on every channel",
          "[fx][midi][looper][replace]")
{
  midi_harness h;
  replace_preset(h);
  h.node.inputs.mode = LoopMode::Record;
  perform(h, replace_len, melody({60, 62, 64, 65}, 1));
  h.node.inputs.mode = LoopMode::Play;
  h.node.inputs.mode = LoopMode::Overdub;
  perform(h, replace_len, melody({60, 72, 74, 76}, 2));
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.count == 2);
  const auto heard = round_notes(h);
  CHECK(heard.count({1, 60}) == 0);
  CHECK(heard.count({2, 60}) == 1);
  CHECK(heard.count({1, 62}) == 1);
}

TEST_CASE("MIDI looper Replace: on the round a pass is played, the notes under it still "
          "sound; they are silent from the next round",
          "[fx][midi][looper][replace]")
{
  midi_harness h;
  replace_preset(h);
  h.node.inputs.mode = LoopMode::Record;
  perform(h, replace_len, melody({60, 62, 64, 65}));
  h.node.inputs.mode = LoopMode::Play;
  h.run_frames(replace_len);
  // The pass plays 64 and 65 before layer 1 plays them: layer 1's are still
  // ahead of the pass when the playhead reaches them.
  h.node.inputs.mode = LoopMode::Overdub;
  h.out.clear();
  perform(h, replace_len, {{340, 64}, {840, 65}});
  CHECK(pitches_of([&] {
          std::multiset<std::pair<int, int>> r;
          for(auto& n : h.ons())
            r.insert({n.channel, n.pitch});
          return r;
        }()) == std::multiset<int>{60, 62, 64, 65});
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  CHECK(pitches_of(round_notes(h)) == std::multiset<int>{60, 62, 64, 65});
  REQUIRE(h.node.loop.count == 2);
}

TEST_CASE("MIDI looper switches: Capture on an empty loop, undone as a first recording",
          "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_on_empty(h);
}

TEST_CASE("MIDI looper switches: Capture over a loop adds its last round as a layer",
          "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_adds_layer(h);
}

TEST_CASE("MIDI looper switches: Capture over a stopped loop", "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_over_stopped_loop(h);
}

TEST_CASE("MIDI looper switches: a captured layer at Max layers", "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_at_max_layers(h);
}

TEST_CASE("MIDI looper switches: Capture keeps the mutes", "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_keeps_mutes(h);
}

TEST_CASE("MIDI looper switches: Capture while taking in does nothing",
          "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_while_taking(h);
}

TEST_CASE("MIDI looper switches: a round with nothing played captures no layer",
          "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  looper_switches::capture_lazy_layers(h);
}

TEST_CASE("MIDI looper switches: Capture allocates nothing", "[fx][midi][looper][switches][capture]")
{
  switches_harness h;
  h.enable_capture();
  h.out.reserve(1 << 16);
  int allocated = -1;
  {
    alloc_counter::scope counter;
    looper_switches::capture_exercise(h);
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
  CHECK(h.passes() >= 2);
}

TEST_CASE("MIDI looper: Capture over a loop lays its last round where it was played",
          "[fx][midi][looper][capture]")
{
  using H = switches_harness;
  for(const bool late : {false, true})
  {
    CAPTURE(late);
    H h;
    auto& in = h.node.inputs;
    looper_switches::record_loop(h);
    in.late.value = late ? 150 : 0;
    looper_switches::beats(h, 3);
    // One tick past a grid point: with Late, the round ends on that point.
    while(h.now % H::beat != H::frames)
      h.tick_once();
    const int64_t now = h.now, p0 = h.position(), len = h.length();
    const int next_pitch = h.pitch;
    looper_switches::press(h, in.capture);
    REQUIRE(h.passes() == 2);
    REQUIRE(h.length() == len);

    const int64_t end = late ? now - H::frames : now;
    std::multiset<std::pair<int64_t, int>> expected, got;
    for(int j = 1; j <= 30; j++)
    {
      const int64_t t = now - j * H::frames + 100;
      if(t < end - len || t >= end)
        continue;
      const int64_t pos = ((p0 - (now - t)) % len + len) % len;
      expected.insert({pos, 84 + ((next_pitch - j) % 12 + 12) % 12});
    }
    for(int i = 0; i < h.node.loop.note_count; i++)
    {
      const auto& n = h.node.loop.notes[i];
      if(n.pass != 1)
        continue;
      got.insert({n.start, n.pitch});
      CHECK(n.length == 900);
    }
    CHECK(expected.size() == 20);
    CHECK(got == expected);
  }
}

TEST_CASE("MIDI looper: a key held when a quantized recording starts is recorded from "
          "its start",
          "[fx][midi][looper][grace]")
{
  for(const auto pt : {Passthrough::None, Passthrough::Record, Passthrough::Full})
  {
    CAPTURE(int(pt));
    midi_harness h{512, 48000};
    h.musical = true;
    h.node.inputs.quantif.value = halp::grid_value::bars(1);
    h.node.inputs.grace.value = 60;
    h.node.inputs.passthrough = pt;
    const int64_t bar = 96000; // 4 beats at 120 bpm

    // Pressed half a bar before the bar line, far outside the grace window,
    // and Record asked for while it is held.
    h.run_frames(bar / 2);
    h.note_on(60, 0);
    h.run_frames(bar / 4);
    h.node.inputs.mode = LoopMode::Record;
    h.run_frames(bar / 4 + 4096);
    REQUIRE(h.node.transport.actualMode == LoopMode::Record);
    REQUIRE(h.node.loop.note_count == 1);
    CHECK(h.node.loop.notes[0].start == 0);

    // Heard from the bar line when the passthrough kept it silent before;
    // once only when it was already heard.
    const auto ons = h.ons();
    if(pt == Passthrough::None)
      CHECK(ons.empty());
    else if(pt == Passthrough::Record)
    {
      REQUIRE(ons.size() == 1);
      CHECK(ons[0].pitch == 60);
      CHECK(ons[0].at >= bar);
      CHECK(ons[0].at < bar + 512);
    }
    else
    {
      REQUIRE(ons.size() == 1);
      CHECK(ons[0].at == bar / 2);
    }

    // Let go during the recording: it ends there, and is not left sounding.
    h.out.clear();
    h.note_off(60, 0);
    h.run();
    CHECK(h.node.loop.notes[0].length > 0);
    if(pt != Passthrough::None)
    {
      REQUIRE(h.offs().size() == 1);
      CHECK(h.offs()[0].pitch == 60);
    }
    else
      CHECK(h.offs().empty());
  }
}

TEST_CASE("MIDI looper: a key held when an overdub starts is recorded from its start",
          "[fx][midi][looper][grace]")
{
  midi_harness h{64, 1000};
  h.node.inputs.grace.value = 60;
  record(h, 640, [](midi_harness& h) {
    h.note_on(48, 10);
    h.note_off(48, 40);
  });
  h.run_frames(100);
  h.note_on(60, 0);
  h.run_frames(300); // 300 ms before the overdub starts
  h.node.inputs.mode = LoopMode::Overdub;
  h.run_frames(64);
  h.note_off(60, 0);
  h.run();

  REQUIRE(h.node.loop.note_count == 2);
  const auto& n = h.node.loop.notes[1];
  CHECK(n.pitch == 60);
  CHECK(n.pass == 1);
  CHECK(n.length > 0);
}

TEST_CASE("MIDI looper: a note let go long before the recording is not in it",
          "[fx][midi][looper][grace]")
{
  midi_harness h{64, 1000};
  h.node.inputs.grace.value = 60;
  h.note_on(60, 0);
  h.run();
  h.note_off(60, 0);
  h.run_frames(200);
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(640);
  CHECK(h.node.loop.note_count == 0);
}

TEST_CASE("MIDI looper: a held key outlasts the notes played over it before the "
          "recording",
          "[fx][midi][looper][grace]")
{
  midi_harness h{64, 1000};
  h.node.inputs.grace.value = 60;
  h.note_on(36, 0);
  h.run();
  // More notes than the looper keeps from before a recording.
  for(int i = 0; i < 40; i++)
  {
    h.note_on(60 + i, 0);
    h.note_off(60 + i, 10);
    h.run();
  }
  h.run_frames(200);
  h.node.inputs.mode = LoopMode::Record;
  h.run_frames(128);
  h.note_off(36, 0);
  h.run();

  REQUIRE(h.node.loop.note_count == 1);
  CHECK(h.node.loop.notes[0].pitch == 36);
  CHECK(h.node.loop.notes[0].start == 0);
  CHECK(h.node.loop.notes[0].length >= 128);
}

// Erasing and undoing, by the x of a lane and by Layer and Erase layer, the
// same scenarios for the three loopers.
TEST_CASE("MIDI looper switches: Undo brings an erased layer back, Redo erases it again",
          "[fx][midi][looper][switches][undo]")
{
  for(const bool by_x : {true, false})
    DYNAMIC_SECTION((by_x ? "the x" : "Erase layer"))
    {
      switches_harness h;
      looper_switches::erase_undo(h, by_x);
    }
}

TEST_CASE("MIDI looper switches: Undo takes back an erase still waiting for the grid",
          "[fx][midi][looper][switches][undo]")
{
  for(const bool by_x : {true, false})
    DYNAMIC_SECTION((by_x ? "the x" : "Erase layer"))
    {
      switches_harness h;
      looper_switches::undo_waiting_erase(h, by_x);
    }
}

TEST_CASE("MIDI looper switches: erase and Undo while stopped", "[fx][midi][looper][switches][undo]")
{
  for(const bool by_x : {true, false})
    DYNAMIC_SECTION((by_x ? "the x" : "Erase layer"))
    {
      switches_harness h;
      looper_switches::erase_undo_stopped(h, by_x);
    }
}

TEST_CASE("MIDI looper switches: erase and Undo while overdubbing", "[fx][midi][looper][switches][undo]")
{
  for(const bool by_x : {true, false})
    DYNAMIC_SECTION((by_x ? "the x" : "Erase layer"))
    {
      switches_harness h;
      looper_switches::erase_undo_overdubbing(h, by_x);
    }
}

// ---------------------------------------------------------------------------
// Stopping a layer and playing it again.
// ---------------------------------------------------------------------------

namespace
{
//! Two passes, each holding one note over most of the loop: 60 then 67.
void two_held_passes(midi_harness& h)
{
  h.node.inputs.start_from = Nodes::Looper::StartFrom::WhereItWas;
  h.node.inputs.mode = LoopMode::Record;
  h.note_on(60, 1);
  h.run_frames(512);
  h.note_off(60, 0);
  h.run_frames(128);
  h.node.inputs.mode = LoopMode::Overdub;
  h.note_on(67, 1);
  h.run_frames(512);
  h.note_off(67, 0);
  h.run_frames(128);
  h.node.inputs.mode = LoopMode::Play;
  h.run();
  REQUIRE(h.node.loop.count == 2);
}

//! Plays until both notes sound: the output is then empty.
void both_sounding(midi_harness& h)
{
  sound(h, 60);
  REQUIRE(h.node.transport.playbackPos % 640 < 400);
}

std::vector<int> pitches(const std::vector<out_note>& v)
{
  std::vector<int> r;
  for(auto& n : v)
    r.push_back(n.pitch);
  return r;
}
}

TEST_CASE("MIDI looper: a new looper truncates the notes held across the loop's end",
          "[fx][midi][looper][held]")
{
  Looper n;
  CHECK(n.inputs.held.value == HeldNotes::Truncate);
  // The choices keep the places saved documents and presets know them by.
  CHECK(int(HeldNotes::Wrap) == 0);
  CHECK(int(HeldNotes::Truncate) == 1);
  using range = decltype(n.inputs.held)::range;
  CHECK(range{}.init == HeldNotes::Truncate);
  CHECK(range{}.values[0] == "Wrap");
  CHECK(range{}.values[1] == "Truncate");
}

TEST_CASE("MIDI looper: a stopped layer ends the notes it holds, the others go on, "
          "and it plays again in time",
          "[fx][midi][looper][stop]")
{
  midi_harness h;
  two_held_passes(h);
  both_sounding(h);
  const auto history = h.node.loop.done;

  h.node.inputs.layer.value = 2;
  h.press(h.node.inputs.stop_layer);
  CHECK(h.node.loop.layers[1].stopped);
  CHECK(!h.node.loop.layers[1].muted);
  // Its note ends; the one of the first layer is not touched.
  CHECK(pitches(h.offs()) == std::vector<int>{67});
  CHECK(h.ons().empty());
  CHECK(h.node.loop.done == history);

  // The rounds after have the first layer only, each note ended.
  h.run_frames(640 - h.node.transport.playbackPos % 640);
  CHECK(round_pitches(h, 640) == std::multiset<int>{60});
  CHECK(round_pitches(h, 640) == std::multiset<int>{60});

  // Played again in the middle of its note: the note is not started there,
  // it comes back where it is in the loop on the next round.
  h.run_frames(320);
  h.out.clear();
  h.press(h.node.inputs.stop_layer);
  CHECK(!h.node.loop.layers[1].stopped);
  h.run_frames(640 - h.node.transport.playbackPos % 640);
  for(auto& n : h.ons())
    CHECK(n.pitch != 67);
  h.out.clear();
  const int64_t round = h.now;
  h.run_frames(640);
  int at60 = -1, at67 = -1;
  for(auto& n : h.ons())
    (n.pitch == 60 ? at60 : at67) = int(n.at - round);
  CHECK(at60 == 1);
  CHECK(at67 == 1);
  CHECK(h.node.loop.done == history);
}

TEST_CASE("MIDI looper: a muted layer ends the notes it holds, the others go on",
          "[fx][midi][looper][mute]")
{
  midi_harness h;
  two_held_passes(h);
  both_sounding(h);

  h.node.inputs.layer.value = 2;
  h.press(h.node.inputs.mute_layer);
  CHECK(h.node.loop.layers[1].muted);
  CHECK(pitches(h.offs()) == std::vector<int>{67});
  CHECK(h.ons().empty());
  // The note of the first layer ends where it ends, and the rounds after
  // have that layer only.
  h.run_frames(640 - h.node.transport.playbackPos % 640);
  CHECK(pitches(h.offs()) == std::vector<int>{67, 60});
  CHECK(round_pitches(h, 640) == std::multiset<int>{60});
  CHECK(every_note_ends(h.out));
}

TEST_CASE("MIDI looper: a layer stopped on a beat inside a tick ends the note it "
          "started earlier in that tick",
          "[fx][midi][looper][stop]")
{
  midi_harness h{4096};
  loop_with_note_before_a_beat(h);

  h.node.inputs.layer.value = 2;
  h.node.inputs.stop_layer.value.emplace();
  h.run(2000);
  h.node.inputs.stop_layer.value.reset();
  h.run_frames(48000);

  CHECK(h.node.loop.layers[1].stopped);
  REQUIRE(h.ons().size() >= 1);
  CHECK(h.ons()[0].pitch == 67);
  CHECK(every_note_ends(h.out));
}

TEST_CASE("MIDI looper: a stopped layer keeps replacing what it replaced",
          "[fx][midi][looper][stop]")
{
  midi_harness h;
  three_replacing_passes(h);
  const auto before = round_pitches(h, 640);
  // The last pass replaced the 60 of the two under it: stopped, it is
  // silent and they stay replaced, where muting it brings them back.
  h.node.inputs.layer.value = 3;
  h.press(h.node.inputs.stop_layer);
  h.run_frames(640 - h.node.transport.playbackPos % 640);
  auto stopped = round_pitches(h, 640);
  auto expected = before;
  expected.erase(expected.find(60));
  CHECK(stopped == expected);

  h.press(h.node.inputs.stop_layer);
  h.run_frames(640 - h.node.transport.playbackPos % 640);
  CHECK(round_pitches(h, 640) == before);
}

TEST_CASE("MIDI looper: stopping and playing a layer allocates nothing",
          "[fx][midi][looper][stop]")
{
  midi_harness h;
  two_held_passes(h);
  h.node.inputs.layer.value = 2;
  int allocated = 0;
  {
    alloc_counter::scope counter;
    for(int i = 0; i < 4; i++)
    {
      h.node.inputs.stop_layer.value.emplace();
      h.node.inputs.midi.midi_messages.clear();
      h.node.outputs.midi.midi_messages.clear();
      h.node(h.tick(64));
      h.now += 64;
      h.node.inputs.stop_layer.value.reset();
      for(int k = 0; k < 12; k++)
      {
        h.node.outputs.midi.midi_messages.clear();
        h.node(h.tick(64));
        h.now += 64;
      }
    }
    allocated = counter.allocations();
  }
  CHECK(allocated == 0);
}

TEST_CASE("MIDI looper: Reverse turned on and off at random over overdubs leaves no note "
          "sounding",
          "[fx][midi][looper][reverse]")
{
  for(const auto held : {HeldNotes::Wrap, HeldNotes::Truncate})
    for(const auto passes : {Nodes::Looper::Passes::Whole, Nodes::Looper::Passes::PerCycle})
      for(const unsigned seed : {1u, 2u, 3u, 4u, 5u})
      {
        CAPTURE(int(held), int(passes), seed);
        std::mt19937 rng{seed};
        auto chance = [&](int percent) {
          return std::uniform_int_distribution<int>{0, 99}(rng) < percent;
        };
        auto pick = [&](int lo, int hi) {
          return std::uniform_int_distribution<int>{lo, hi}(rng);
        };

        midi_harness h;
        h.node.inputs.held = held;
        h.node.inputs.passes.value = passes;

        // Keys the player holds: each one is let go before the run ends.
        std::set<int> down;
        auto play = [&] {
          for(int k = 0; k < 2; k++)
          {
            const int at = pick(0, h.buffer_size - 1);
            if(!down.empty() && chance(50))
            {
              auto it = down.begin();
              std::advance(it, pick(0, int(down.size()) - 1));
              h.note_off(*it, at);
              down.erase(it);
            }
            else if(chance(60))
            {
              const int pitch = pick(48, 72);
              if(down.insert(pitch).second)
                h.note_on(pitch, at);
            }
          }
        };

        h.node.inputs.reverse.value = chance(50);
        h.node.inputs.mode = LoopMode::Record;
        for(int b = 0; b < 10; b++)
        {
          play();
          h.run();
        }
        h.node.inputs.mode = LoopMode::Play;

        for(int b = 0; b < 200; b++)
        {
          if(chance(8))
            h.node.inputs.reverse.value = !h.node.inputs.reverse.value;
          if(chance(4))
            h.node.inputs.mode = h.node.inputs.mode == LoopMode::Overdub
                                     ? LoopMode::Play
                                     : LoopMode::Overdub;
          play();
          h.run();
        }
        for(int pitch : down)
          h.note_off(pitch);
        down.clear();
        h.node.inputs.mode = LoopMode::Play;
        h.run_frames(64 * 24);
        h.node.inputs.mode = LoopMode::Stop;
        h.run_frames(64 * 4);

        // The run took notes in and played them back.
        REQUIRE(h.node.loop.note_count > 4);
        REQUIRE(h.ons().size() > 20);

        // Every note on has its note off after it, and none is left sounding.
        std::map<std::pair<int, int>, int> sounding;
        bool off_without_on = false;
        for(const auto& n : h.out)
        {
          auto& count = sounding[{n.channel, n.pitch}];
          if(n.on)
            count++;
          else if(count > 0)
            count--;
          else
            off_without_on = true;
        }
        CHECK_FALSE(off_without_on);
        for(const auto& [key, count] : sounding)
        {
          CAPTURE(key.first, key.second);
          CHECK(count == 0);
        }
      }
}

// Fails under UBSan otherwise: the playhead was taken modulo no length
TEST_CASE("MIDI looper: Play without a loop follows Passthrough", "[fx][midi][looper]")
{
  const auto pt = GENERATE(Passthrough::None, Passthrough::Record, Passthrough::Full);
  const auto mode = GENERATE(LoopMode::Stop, LoopMode::Play);
  CAPTURE(int(pt), int(mode));
  midi_harness h;
  h.node.inputs.passthrough = pt;
  h.node.inputs.mode = mode;
  h.note_on(60, 10);
  h.run();
  h.note_off(60, 20);
  h.run();
  REQUIRE(h.node.loop.empty());
  if(pt != Passthrough::Full)
  {
    CHECK(h.out.empty());
    return;
  }
  REQUIRE(h.ons().size() == 1);
  CHECK(h.ons()[0].at == 10);
  REQUIRE(h.offs().size() == 1);
  CHECK(h.offs()[0].at == 84);
  for(const auto& n : h.out)
  {
    CHECK(n.pitch == 60);
    CHECK(n.channel == 1);
  }
}
