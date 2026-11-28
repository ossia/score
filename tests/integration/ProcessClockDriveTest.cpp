// A process that reads a clock drives the interval it is in: LTC played by a
// Sound process in the root reaches an LTC Input in a child interval, which
// then plays where the LTC is. With Drive interval off it plays by itself.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Sync/Clock.hpp>
#include <Sync/TimelineSync/Model.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <catch2/catch_all.hpp>

#include <cmath>

namespace
{
const auto ltc_input_uuid = QStringLiteral("31423401-13d3-4732-92a8-13e9d7aa56db");

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 5);
}

//! 25 fps LTC from `start` seconds, as a 16-bit mono WAV at 48 kHz
void write_ltc_wav(const QString& path, int start, double seconds)
{
  constexpr int rate = 48000;
  constexpr int fps = 25;
  constexpr int bit_len = rate / fps / 80;
  const int frames = int(seconds * fps);

  QByteArray pcm;
  pcm.reserve(frames * 80 * bit_len * 2);
  int16_t level = 16000;
  auto emit = [&](int n) {
    for(int i = 0; i < n; i++)
    {
      pcm.append(char(level & 0xff));
      pcm.append(char((level >> 8) & 0xff));
    }
  };
  for(int f = 0; f < frames; f++)
  {
    const int total = start * fps + f;
    const int ff = total % fps;
    const int ss = (total / fps) % 60;
    const int mm = (total / fps / 60) % 60;
    const int hh = total / fps / 3600;
    bool bits[80]{};
    auto put = [&](int at, int value, int count) {
      for(int i = 0; i < count; i++)
        bits[at + i] = (value >> i) & 1;
    };
    put(0, ff % 10, 4);
    put(8, ff / 10, 2);
    put(16, ss % 10, 4);
    put(24, ss / 10, 3);
    put(32, mm % 10, 4);
    put(40, mm / 10, 3);
    put(48, hh % 10, 4);
    put(56, hh / 10, 2);
    const bool sync[16]{0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1};
    for(int i = 0; i < 16; i++)
      bits[64 + i] = sync[i];
    for(bool b : bits)
    {
      level = -level;
      if(b)
      {
        emit(bit_len / 2);
        level = -level;
        emit(bit_len - bit_len / 2);
      }
      else
      {
        emit(bit_len);
      }
    }
  }

  QByteArray out;
  auto u32 = [&](quint32 v) {
    for(int i = 0; i < 4; i++)
      out.append(char((v >> (8 * i)) & 0xff));
  };
  auto u16 = [&](quint16 v) {
    out.append(char(v & 0xff));
    out.append(char((v >> 8) & 0xff));
  };
  out.append("RIFF");
  u32(36 + pcm.size());
  out.append("WAVE");
  out.append("fmt ");
  u32(16);
  u16(1);
  u16(1);
  u32(rate);
  u32(rate * 2);
  u16(2);
  u16(16);
  out.append("data");
  u32(pcm.size());
  out.append(pcm);
  score::test::write_file(path, out);
}

struct Rig
{
  score::Document* doc{};
  Scenario::IntervalModel* child{};
  Process::ProcessModel* ltc{};

  //! Where the child interval is, in seconds
  double date() const
  {
    return child->duration.playPercentage() * child->duration.defaultDuration().msec()
           / 1000.;
  }
};

Rig build(const score::GUIApplicationContext& ctx, const QString& wav)
{
  Rig r;
  r.doc = score::test::new_document(ctx);
  REQUIRE(r.doc);
  auto& dctx = r.doc->context();

  auto sound = score::test::add_process(*r.doc, score::test::sound_process_uuid, wav);
  REQUIRE(sound);

  auto& scenar = score::test::base_scenario(*r.doc);
  auto& root = score::test::base_interval(*r.doc);
  auto& doc_model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*r.doc);

  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewSlot, dctx};
  auto& child = m.createIntervalAfter(
      scenar, Scenario::startId<Scenario::StateModel>(),
      {TimeVal::fromMsecs(20000.), 0.3});
  auto ltc = m.createProcess(
      child, UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid), {}, {});
  REQUIRE(ltc);
  REQUIRE(!sound->outlets().empty());
  REQUIRE(!ltc->inlets().empty());
  m.createCable(
      doc_model, *sound->outlets().front(), *ltc->inlets().front(),
      Process::CableType::ImmediateGlutton);
  m.commit();
  (void)root;

  r.child = &child;
  r.ltc = ltc;
  return r;
}

double play_for(Rig& r, const score::GUIApplicationContext& ctx, int ms)
{
  auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
  exec.request_play_global(true);
  spin(ms);
  const double d = r.date();
  exec.request_stop();
  spin(300);
  return d;
}
}

TEST_CASE("a clock process drives the interval it is in", "[sync][integration][ltc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& procs = ctx.interfaces<Process::ProcessFactoryList>();
    if(!procs.get(UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid)))
      SKIP("score-addon-ltc is not built");

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto wav = dir.filePath("ltc.wav");
    write_ltc_wav(wav, 5, 10.);

    auto r = build(ctx, wav);
    REQUIRE(r.ltc->flags() & Process::ProcessFlags::ClockSource);
    REQUIRE(r.ltc->followSettings().drive);

    // Driven: the child plays where the LTC is, 5 s ahead of the root
    const double driven = play_for(r, ctx, 2000);
    INFO("driven " << driven);
    CHECK(driven > 6.2);
    CHECK(driven < 7.6);

    // Off: it plays by itself
    auto s = r.ltc->followSettings();
    s.drive = false;
    CommandDispatcher<>{r.doc->context().commandStack}.submit<Process::SetFollowSettings>(
        *r.ltc, s);
    const double own = play_for(r, ctx, 2000);
    INFO("own " << own);
    CHECK(own > 1.2);
    CHECK(own < 2.6);

    // Undone: driven again
    r.doc->commandStack().undo();
    REQUIRE(r.ltc->followSettings().drive);
    const double again = play_for(r, ctx, 2000);
    INFO("again " << again);
    CHECK(again > 6.2);
    CHECK(again < 7.6);

    // The root can follow it too, from the Clock menu
    bool listed = false;
    for(const auto& src : Sync::clockSources(r.doc->context()))
      listed |= src.process.valid() && src.process.try_find(r.doc->context()) == r.ltc;
    CHECK(listed);
  });
}
