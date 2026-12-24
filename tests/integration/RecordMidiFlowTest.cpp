// What a synth hears around a MIDI recording: the notes that were playing
// into it when the recording stops end, and the take placed into it plays
// from its first loop. Checked on what arrives at the synth's inlet, through
// taps of the running graph, not on the document.
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/PortTap.hpp>
#include <Process/Process.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/ExecutionContext.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Process/LiveTake.hpp>
#include <Recording/Session/RecordSession.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QPointer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include <map>
#include <random>
#include <memory>
#include <vector>
#include <Recording/Settings/RecordingSettings.hpp>

namespace
{
//! The Recording settings place takes at the start of their box, then as
//! they were
struct PlaceAtStart
{
  Recording::Settings::Model& s;
  QString before{s.getPlacement()};
  explicit PlaceAtStart(const score::GUIApplicationContext& ctx)
      : s{ctx.settings<Recording::Settings::Model>()}
  {
    s.setPlacement(Recording::Settings::Placements{}.atStart);
  }
  ~PlaceAtStart() { s.setPlacement(before); }
};
}

namespace
{
using score::test::spin;
using score::test::spin_until;
/**
 * What an inlet receives, note by note, with the wall-clock time it was seen
 * at (read every few milliseconds: precise to a tick or two).
 */
struct NoteLog
{
  std::unique_ptr<Execution::PortTap> tap;
  QElapsedTimer clock;
  std::shared_ptr<ossia::execution_state> state;
  //! When the tap was read that showed the note on and off: each happened
  //! at most the gap before, since the read before. The GUI thread reads, and
  //! a busy machine makes the gaps long: the checks use the bounds, not the
  //! reads.
  struct Note
  {
    int pitch{};
    qint64 on{};
    qint64 off{-1};
    qint64 onGap{};
    //! In what was played: surely on from there, and up to there
    qint64 playedOn{};
    qint64 playedOff{-1};
    qint64 earliestOn() const noexcept { return on - onGap; }
  };
  std::vector<Note> notes;
  qint64 lastRead{-1};
  //! What was played when the tap was last read, and the time before
  qint64 lastPlayed{};
  qint64 previousPlayed{};
  //! Note ons of a pitch already held: a missing note off before them
  int retriggers{};
  //! Note offs of a pitch that was not held
  int strayOffs{};

  NoteLog(const Process::Port& port, const Execution::Context& ctx, const QElapsedTimer& c)
      : tap{std::make_unique<Execution::PortTap>(port, ctx)}
      , clock{c}
      , state{ctx.execState}
  {
  }
  //! Milliseconds of audio played: stands still while the audio thread waits
  //! for the CPU, which makes a note longer on the wall clock
  qint64 played() const
  {
    return state ? state->samples_since_start * 1000 / state->sampleRate : 0;
  }
  bool linked() const { return tap && tap->monitor(); }
  void read()
  {
    auto* mon = tap ? tap->monitor() : nullptr;
    if(!mon)
      return;
    const qint64 now = clock.elapsed();
    const qint64 gap = lastRead < 0 ? 0 : now - lastRead;
    lastRead = now;
    previousPlayed = lastPlayed;
    lastPlayed = played();
    mon->midi.drain([&](const Execution::TapMonitor::Midi& m) {
      if(m.size < 3)
        return;
      const int st = m.bytes[0] & 0xF0;
      const int pitch = m.bytes[1];
      const bool on = st == 0x90 && m.bytes[2] > 0;
      const bool off = st == 0x80 || (st == 0x90 && m.bytes[2] == 0);
      if(on)
      {
        for(auto& n : notes)
          if(n.pitch == pitch && n.off < 0)
          {
            retriggers++;
            n.off = now;
            n.playedOff = previousPlayed;
          }
        notes.push_back({pitch, now, -1, gap, played()});
      }
      else if(off)
      {
        bool found = false;
        for(auto& n : notes)
          if(n.pitch == pitch && n.off < 0)
          {
            n.off = now;
            n.playedOff = previousPlayed;
            found = true;
          }
        if(!found)
          strayOffs++;
      }
    });
  }
  //! Notes surely held for more than `ms` of what was played, whatever the gaps
  //! between the reads. A note still held was so up to the read before the last;
  //! nothing is played once the transport stops.
  int heldLongerThan(qint64 ms) const
  {
    int r = 0;
    for(auto& n : notes)
      if((n.off < 0 ? previousPlayed : n.playedOff) - n.playedOn > ms)
        r++;
    return r;
  }
  //! Notes that may have started in [from, to[
  int onsBetween(qint64 from, qint64 to) const
  {
    int r = 0;
    for(auto& n : notes)
      if(n.on >= from && n.earliestOn() < to)
        r++;
    return r;
  }
};

void spinReading(int ms, std::vector<NoteLog*> logs)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
    for(auto* l : logs)
      l->read();
  }
}

UuidKey<Process::ProcessModel> processKey(
    const score::GUIApplicationContext& ctx, const QString& name)
{
  for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    if(f.prettyName() == name)
      return f.concreteKey();
  return {};
}

struct Setup
{
  score::Document* doc{};
  Midi::ProcessModel* source{};
  Process::ProcessModel* synth{};
};

//! A piano roll playing a note held for most of every quarter, cabled into
//! a process with a MIDI inlet standing for a synth, in the root box
Setup makeSetup(const score::GUIApplicationContext& ctx)
{
  Setup s;
  s.doc = score::test::new_document(ctx);
  REQUIRE(s.doc);
  auto& root = score::test::base_interval(*s.doc);
  auto& dm = static_cast<Scenario::ScenarioDocumentModel&>(s.doc->model().modelDelegate());
  const auto synth_key = processKey(ctx, "Midi scale");
  if(synth_key == UuidKey<Process::ProcessModel>{})
    SKIP("no Midi scale process in this build");
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, s.doc->context()};
  s.source = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
      root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
  REQUIRE(s.source);
  std::vector<Midi::NoteData> notes;
  const int quarters = int(s.source->duration().impl / 352800000);
  for(int i = 0; i < quarters; i++)
    notes.emplace_back(double(i) / quarters, 0.9 / quarters, 60 + (i % 4), 100);
  m.submit(new Midi::ReplaceNotes{*s.source, notes, 0, 127, s.source->duration()});
  s.synth = m.createProcessInNewSlot(root, synth_key, {});
  REQUIRE(s.synth);
  REQUIRE(!s.synth->inlets().empty());
  REQUIRE(s.synth->inlets()[0]->type() == Process::PortType::Midi);
  m.createCable(
      dm, *s.source->outlets()[0], *s.synth->inlets()[0],
      Process::CableType::ImmediateGlutton);
  m.commit();
  return s;
}

bool playSteadily(const score::GUIApplicationContext& ctx, score::Document& doc)
{
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  auto& exec = doc.context().plugin<Execution::DocumentPlugin>();
  // The first playback can be stopped by the audio engine starting
  for(int i = 0; i < 5; i++)
  {
    if(!exec.isPlaying())
      engine.execution().request_play_global(true);
    spin(1500);
    if(exec.isPlaying())
      return true;
  }
  return false;
}

// At 120: a quarter is 500 ms, a bar 2 s; the notes last 450 ms
constexpr qint64 noteMs = 450;
constexpr qint64 slackMs = 250;

void recordSynthInlet(
    const score::GUIApplicationContext& ctx, Setup& s, bool muteSource, int bars)
{
  auto& exec = s.doc->context().plugin<Execution::DocumentPlugin>();
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  REQUIRE(playSteadily(ctx, *s.doc));
  QElapsedTimer clock;
  clock.start();

  // What the synth gets from the source, from before the recording
  NoteLog before{*s.synth->inlets()[0], exec.context(), clock};
  REQUIRE(before.linked());

  auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
  auto opt = rec.defaultOptions();
  opt.startRate = 1.;
  opt.lengthBars = bars;
  opt.loopFixedLength = true;
  opt.placement = Recording::RecordOptions::Placement::AtStart;
  opt.muteSource = muteSource;
  opt.target = Recording::RecordOptions::Target::ThisBox;
  auto* session = rec.startSession(s.doc->context(), {s.synth->inlets()[0]}, opt);
  REQUIRE(session);
  bool finished = false;
  QPointer<Process::ProcessModel> take;
  QObject::connect(session, &Recording::RecordSession::finished, [&] {
    finished = true;
    if(!session->takes().empty())
      take = session->takes()[0].placed;
  });
  // The next bar, then the bars: it ends by itself
  QElapsedTimer t;
  t.start();
  while(!finished && t.elapsed() < (bars + 2) * 2000 + 2000)
    spinReading(20, {&before});
  REQUIRE(finished);
  REQUIRE(take);
  const qint64 placedAt = clock.elapsed();

  // What the synth gets once the take is cabled into it, and what the take
  // sends: the take repeats the source's notes, which overlap when both play
  spin(100);
  const qint64 linkedAt = clock.elapsed();
  NoteLog after{*s.synth->inlets()[0], exec.context(), clock};
  NoteLog out{*take->outlets()[0], exec.context(), clock};
  REQUIRE(after.linked());
  REQUIRE(out.linked());
  CHECK(!take->muted());
  spinReading(bars * 2000 + 2500, {&before, &after, &out});

  INFO("mute source: " << muteSource << ", bars: " << bars);
  // Every note the source played ends, the one held when the take was
  // placed included, and every note of the take
  CHECK(before.retriggers == 0);
  CHECK(before.heldLongerThan(noteMs + slackMs) == 0);
  CHECK(out.retriggers == 0);
  CHECK(out.heldLongerThan(noteMs + slackMs) == 0);
  if(muteSource)
  {
    // Only the take plays into the synth
    CHECK(after.retriggers == 0);
    CHECK(after.heldLongerThan(noteMs + slackMs) == 0);
  }

  // The take plays at once, from where its box is in its loop: a note every
  // quarter
  REQUIRE(!out.notes.empty());
  INFO("first note of the take " << out.notes.front().on - linkedAt << " ms after it was placed");
  CHECK(out.notes.front().earliestOn() - linkedAt < 500 + slackMs);
  CHECK(out.onsBetween(linkedAt, linkedAt + 2000) >= 3);
  CHECK(after.onsBetween(linkedAt, linkedAt + 2000) >= (muteSource ? 3 : 6));

  engine.execution().request_stop();
  spin(300);
}
}

TEST_CASE("A MIDI recording of a synth's inlet leaves no note stuck in it, source muted", "[recording][midi-flow][stuck]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    recordSynthInlet(ctx, s, true, 1);
  });
}

TEST_CASE("A MIDI recording of a synth's inlet leaves no note stuck in it, source playing", "[recording][midi-flow][stuck]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    recordSynthInlet(ctx, s, false, 1);
  });
}

TEST_CASE("Four bars of MIDI recorded into a synth play from their first loop", "[recording][midi-flow][first-loop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    recordSynthInlet(ctx, s, true, 4);
  });
}

TEST_CASE("A piano roll added to a box while it plays is heard at once", "[recording][midi-flow][added-live]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    for(bool loop : {false, true})
    {
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& root = score::test::base_interval(*doc);
      REQUIRE(playSteadily(ctx, *doc));
      // Past the first bar: a loop of a bar plays from its middle
      spin(2700);
      auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
      Midi::ProcessModel* roll{};
      {
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
            root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
        REQUIRE(roll);
        // A note every quarter of the first bar only: what a loop of a bar plays
        std::vector<Midi::NoteData> notes;
        const double quarters = double(roll->duration().impl) / 352800000.;
        for(int i = 0; i < 4; i++)
          notes.emplace_back(double(i) / quarters, 0.5 / quarters, 60, 100);
        if(!loop)
          for(int i = 4; i < int(quarters); i++)
            notes.emplace_back(double(i) / quarters, 0.5 / quarters, 60, 100);
        m.submit(new Midi::ReplaceNotes{*roll, notes, 0, 127, roll->duration()});
        if(loop)
        {
          m.submit(new Process::SetLoop{*roll, true});
          m.submit(new Process::SetLoopDuration{*roll, TimeVal{2 * 705600000LL}});
        }
        m.commit();
      }
      spin(300);
      QElapsedTimer clock;
      clock.start();
      NoteLog out{*roll->outlets()[0], exec.context(), clock};
      REQUIRE(out.linked());
      spinReading(1500, {&out});
      INFO("loop: " << loop);
      // A note every quarter from the first one
      CHECK(out.onsBetween(0, 1500) >= 2);
      ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
      spin(500);
    }
  });
}

namespace
{
//! Records the synth's inlet from now, and stops the recording by hand while
//! a note is held into the synth
void stopWhileHeld(const score::GUIApplicationContext& ctx, Setup& s, bool muteSource)
{
  auto& exec = s.doc->context().plugin<Execution::DocumentPlugin>();
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  REQUIRE(playSteadily(ctx, *s.doc));
  QElapsedTimer clock;
  clock.start();
  NoteLog before{*s.synth->inlets()[0], exec.context(), clock};
  REQUIRE(before.linked());
  // What the synth plays: what it got, whatever the graph does to its inlet
  NoteLog heard{*s.synth->outlets()[0], exec.context(), clock};
  REQUIRE(heard.linked());

  auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
  auto opt = rec.defaultOptions();
  opt.start = Recording::RecordOptions::Start::Now;
  opt.startRate = 0.;
  opt.lengthBars = 0.;
  opt.muteSource = muteSource;
  opt.target = Recording::RecordOptions::Target::ThisBox;
  auto* session = rec.startSession(s.doc->context(), {s.synth->inlets()[0]}, opt);
  REQUIRE(session);
  bool finished = false;
  QPointer<Process::ProcessModel> take;
  QObject::connect(session, &Recording::RecordSession::finished, [&] {
    finished = true;
    if(!session->takes().empty())
      take = session->takes()[0].placed;
  });
  spinReading(2200, {&before, &heard});
  // A note just started: stopped 100 ms into it
  const auto held = [&] {
    for(auto& n : before.notes)
      if(n.off < 0 && clock.elapsed() - n.on > 100)
        return true;
    return false;
  };
  QElapsedTimer t;
  t.start();
  while(!held() && t.elapsed() < 2000)
    spinReading(2, {&before, &heard});
  REQUIRE(held());
  const qint64 stoppedAt = clock.elapsed();
  rec.stopSession();
  while(!finished && t.elapsed() < 6000)
    spinReading(10, {&before, &heard});
  REQUIRE(finished);
  REQUIRE(take);
  spin(100);
  const qint64 linkedAt = clock.elapsed();
  NoteLog after{*s.synth->inlets()[0], exec.context(), clock};
  NoteLog out{*take->outlets()[0], exec.context(), clock};
  spinReading(3000, {&before, &after, &out, &heard});
  INFO("mute source: " << muteSource);
  CHECK(heard.heldLongerThan(noteMs + slackMs) == 0);
  CHECK(before.retriggers == 0);
  CHECK(before.heldLongerThan(noteMs + slackMs) == 0);
  CHECK(out.retriggers == 0);
  CHECK(out.heldLongerThan(noteMs + slackMs) == 0);
  if(muteSource)
    CHECK(after.heldLongerThan(noteMs + slackMs) == 0);
  (void)linkedAt;
  // Playback stopping is not looked at: a tap goes with the execution, before
  // its last tick
  engine.execution().request_stop();
  spin(300);
}
}

TEST_CASE("A MIDI recording stopped by hand while a note is held leaves it ending, source muted", "[recording][midi-flow][stuck][by-hand]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    stopWhileHeld(ctx, s, true);
  });
}

TEST_CASE("A MIDI recording stopped by hand while a note is held leaves it ending, source playing", "[recording][midi-flow][stuck][by-hand]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    stopWhileHeld(ctx, s, false);
  });
}

namespace
{
enum class Way
{
  NowMuted,
  NextBar,
  Alternatives,
  SideBySide,
  LastOnly,
  IntoSource,
  ReplacingSource,
  SynthInlet
};

const char* name(Way w)
{
  switch(w)
  {
    case Way::NowMuted: return "now, source muted";
    case Way::NextBar: return "from the next bar, source playing";
    case Way::Alternatives: return "passes as alternatives";
    case Way::SideBySide: return "passes side by side";
    case Way::LastOnly: return "passes keeping the last";
    case Way::IntoSource: return "into the piano roll itself";
    case Way::ReplacingSource: return "replacing the notes of the piano roll";
    case Way::SynthInlet: return "the synth's inlet, source muted";
  }
  return "";
}

//! One recording of the piano roll in `way`, stopped by hand `stopMs` after it
//! was asked, with the transport at the same time if `withTransport`
void recordAndStop(
    const score::GUIApplicationContext& ctx, Way way, qint64 stopMs, bool withTransport)
{
  auto s = makeSetup(ctx);
  auto& exec = s.doc->context().plugin<Execution::DocumentPlugin>();
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  REQUIRE(playSteadily(ctx, *s.doc));
  QElapsedTimer clock;
  clock.start();

  NoteLog source{*s.source->outlets()[0], exec.context(), clock};
  NoteLog synth{*s.synth->inlets()[0], exec.context(), clock};
  REQUIRE(source.linked());
  REQUIRE(synth.linked());

  auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
  auto opt = rec.defaultOptions();
  opt.target = Recording::RecordOptions::Target::ThisBox;
  const Process::Port* port = s.source->outlets()[0];
  // Whether only one producer plays into the synth at any time
  bool alone = true;
  switch(way)
  {
    case Way::NowMuted: opt.muteSource = true; break;
    case Way::NextBar:
      opt.startRate = 1.;
      alone = false;
      break;
    case Way::Alternatives:
      opt.passes = Recording::RecordOptions::Passes::Alternatives;
      opt.startRate = 1.;
      break;
    case Way::SideBySide:
      opt.passes = Recording::RecordOptions::Passes::SideBySide;
      opt.startRate = 1.;
      alone = false;
      break;
    case Way::LastOnly:
      opt.passes = Recording::RecordOptions::Passes::LastOnly;
      opt.startRate = 1.;
      break;
    case Way::IntoSource:
      opt.target = Recording::RecordOptions::Target::Into;
      opt.into = s.source;
      break;
    case Way::ReplacingSource:
      opt.target = Recording::RecordOptions::Target::Into;
      opt.into = s.source;
      opt.replace = true;
      break;
    case Way::SynthInlet:
      port = s.synth->inlets()[0];
      opt.muteSource = true;
      break;
  }
  auto* session = rec.startSession(s.doc->context(), {port}, opt);
  REQUIRE(session);
  bool finished = false;
  std::vector<QPointer<Process::ProcessModel>> takes;
  QObject::connect(session, &Recording::RecordSession::finished, [&] {
    finished = true;
    for(auto& t : session->takes())
      if(t.placed)
        takes.push_back(t.placed);
  });

  spinReading(int(stopMs), {&source, &synth});
  const qint64 stoppedAt = clock.elapsed();
  session->stop();
  // Once the transport stops, nothing runs to carry a note off to a tap:
  // releasing what is held then is checked on the outlets themselves, in
  // MidiNoteReleaseExecTest. Here, what was played up to there.
  if(withTransport)
    engine.execution().request_stop();
  QElapsedTimer t;
  t.start();
  while(!finished && t.elapsed() < 8000)
    spinReading(20, {&source, &synth});
  REQUIRE(finished);

  // What the takes play into the synth, for two bars
  std::vector<std::unique_ptr<NoteLog>> outs;
  if(!withTransport)
  {
    for(auto& take : takes)
      if(take && !take->outlets().empty()
         && take->outlets()[0]->type() == Process::PortType::Midi)
        outs.push_back(
            std::make_unique<NoteLog>(*take->outlets()[0], exec.context(), clock));
  }
  std::vector<NoteLog*> all{&source, &synth};
  for(auto& o : outs)
    all.push_back(o.get());
  spinReading(withTransport ? 600 : 4500, all);

  INFO("recording " << name(way) << ", stopped " << stopMs << " ms after it was asked ("
                    << stopMs % 500 << " ms into a quarter)"
                    << (withTransport ? " with the transport" : ""));
  INFO("stopped at " << stoppedAt << " ms, " << takes.size() << " take(s)");
  // Every note that reached the synth or left a process ended in time
  CHECK(source.heldLongerThan(noteMs + slackMs) == 0);
  CHECK(source.retriggers == 0);
  CHECK(synth.heldLongerThan(noteMs + slackMs) == 0);
  if(alone)
    CHECK(synth.retriggers == 0);
  // What was placed is heard, and checked
  if(!withTransport && !takes.empty())
    CHECK(!outs.empty());
  for(auto& o : outs)
  {
    CHECK(o->heldLongerThan(noteMs + slackMs) == 0);
    CHECK(o->retriggers == 0);
  }

  if(!withTransport)
  {
    engine.execution().request_stop();
    spin(300);
  }
}
}

TEST_CASE("A MIDI recording stopped at any moment, in any way, leaves no note on", "[recording][midi-flow][stuck][stress]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // Seeded: the same moments every run, inside notes and between them
    std::mt19937 rng{20261128};
    std::uniform_int_distribution<int> when{1200, 4600};
    for(Way way :
        {Way::NowMuted, Way::NextBar, Way::Alternatives, Way::SideBySide, Way::LastOnly,
         Way::IntoSource, Way::ReplacingSource, Way::SynthInlet})
    {
      for(bool withTransport : {false, true})
      {
        // One stop inside a note, one in the gap between two
        const int inside = (when(rng) / 500) * 500 + 200;
        const int between = (when(rng) / 500) * 500 + 470;
        recordAndStop(ctx, way, inside, withTransport);
        recordAndStop(ctx, way, between, withTransport);
      }
    }
  });
}


TEST_CASE("A tap let go of once playback stopped leaves the stopped execution alone", "[recording][midi-flow][tap-after-stop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    auto& exec = s.doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    REQUIRE(playSteadily(ctx, *s.doc));
    QElapsedTimer clock;
    clock.start();
    auto stopped = exec.contextData();
    auto log = std::make_unique<NoteLog>(*s.source->outlets()[0], exec.context(), clock);
    REQUIRE(log->linked());
    spinReading(600, {log.get()});
    CHECK(!log->notes.empty());

    engine.execution().request_stop();
    REQUIRE(spin_until([&] { return !exec.isPlaying(); }, 5000));
    spin(300);
    CHECK(stopped->context.retired);
    CHECK(!log->linked());
    log.reset();
    spin(500);
    stopped.reset();
    spin(100);
  });
}

TEST_CASE("An armed MIDI inlet is what the Record button records, again and again", "[recording][midi-flow][arm]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto s = makeSetup(ctx);
    auto& root = score::test::base_interval(*s.doc);
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& arm = Process::RecordArm::instance();
    const auto* inlet = s.synth->inlets()[0];
    REQUIRE(inlet->type() == Process::PortType::Midi);
    arm.setArmed(*inlet, true);
    // The inlet, not what the synth plays
    CHECK(arm.armed(*inlet));
    CHECK(arm.armed(*s.synth));
    CHECK(arm.armedIn(*s.doc) == std::vector<const Process::Port*>{inlet});
    s.doc->context().selectionStack.deselect();
    bool fromArm{};
    CHECK(plug.portsToRecord(s.doc->context(), &fromArm)
          == std::vector<const Process::Port*>{inlet});
    CHECK(fromArm);

    REQUIRE(playSteadily(ctx, *s.doc));
    for(int pass = 0; pass < 2; pass++)
    {
      INFO("recording " << pass + 1);
      s.doc->context().selectionStack.deselect();
      const auto before = root.processes.size();
      plug.recordSelection(s.doc->context());
      REQUIRE(plug.session());
      spin(1500);
      plug.stopSession();
      REQUIRE(spin_until([&] { return root.processes.size() == before + 1; }, 4000));
      // What reached the inlet: notes
      Process::ProcessModel* take{};
      for(auto& p : root.processes)
        take = &p;
      REQUIRE(take);
      CHECK(qobject_cast<Midi::ProcessModel*>(take));
      // Deleted, as by the user, and recorded again
      CommandDispatcher<>{s.doc->context().commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{root, take->id()});
      spin(300);
    }
    CHECK(arm.armedIn(*s.doc) == std::vector<const Process::Port*>{inlet});
    arm.setArmed(*inlet, false);
    CHECK(!arm.armed(*s.synth));
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    engine.execution().request_stop();
    spin(300);
  });
}

TEST_CASE("Capture of an armed MIDI inlet places what reached it", "[recording][capture][inlet]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    PlaceAtStart atStart{ctx};
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    // Armed; armed and recorded; only recorded, which arms it
    for(auto [armFirst, recording] : {std::pair{true, false}, {true, true}, {false, true}})
    {
      INFO("armed first: " << armFirst << ", a recording of the inlet running: " << recording);
      auto s = makeSetup(ctx);
      auto& root = score::test::base_interval(*s.doc);
      auto& exec = s.doc->context().plugin<Execution::DocumentPlugin>();
      auto& arm = Process::RecordArm::instance();
      if(armFirst)
        arm.setArmed(*s.synth->inlets()[0], true);
      const auto before = root.processes.size();

      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }, 5000));
      if(armFirst)
        REQUIRE(spin_until([&] { return rec.captureSession() != nullptr; }, 5000));
      if(recording)
      {
        Recording::RecordOptions opt = rec.defaultOptions();
        opt.start = Recording::RecordOptions::Start::Now;
        opt.startRate = 0.;
        opt.lengthBars = 0.;
        opt.passes = Recording::RecordOptions::Passes::One;
        REQUIRE(rec.startSession(s.doc->context(), {s.synth->inlets()[0]}, opt));
        // Recorded: armed, and captured from then on
        CHECK(arm.armed(*s.synth->inlets()[0]));
        REQUIRE(spin_until([&] { return rec.captureSession() != nullptr; }, 5000));
      }
      // Two bars at least
      spin(5500);
      REQUIRE(rec.captureSession());
      rec.capture();
      CHECK(spin_until([&] { return root.processes.size() > before; }, 3000));
      // The loop placed: a piano roll with notes
      const Midi::ProcessModel* take{};
      for(auto& p : root.processes)
        if(auto* m = qobject_cast<const Midi::ProcessModel*>(&p); m && m != s.source)
          take = m;
      REQUIRE(take);
      CHECK(!take->notes.empty());
      if(rec.session())
        rec.stopSession();
      spin_until([&] { return !rec.session(); }, 5000);
      engine.execution().request_stop();
      spin(300);
      arm.setArmed(*s.synth->inlets()[0], false);
      ctx.docManager.forceCloseDocument(ctx, *s.doc);
      spin(200);
    }
  });
}
