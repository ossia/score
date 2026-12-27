#pragma once
// A document whose tracks play a sound where each sample says its position.

#include <Process/Dataflow/Port.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Execution/TrackComponent.hpp>
#include <Clips/Track/Metadata.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <QTemporaryDir>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/OfflinePlayback.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <stdexcept>

using namespace Clips;

namespace
{
constexpr int rate = 48000;

TimeVal samples(int64_t n)
{
  return TimeVal{n * ossia::flicks_per_second<int64_t> / rate};
}

//! What a sample of the test file is: its own position, exactly.
float value(int64_t n)
{
  return float(n + 1) / float(1 << 22);
}

//! The position in the file a sample comes from; -1 for silence.
int64_t position(float v)
{
  return std::llround(double(v) * (1 << 22)) - 1;
}

QString writeRamp(const QTemporaryDir& dir, int frames)
{
  QByteArray out;
  const auto u32 = [&](quint32 v) { out.append((const char*)&v, 4); };
  const auto u16 = [&](quint16 v) { out.append((const char*)&v, 2); };
  out.append("RIFF");
  u32(36 + frames * 4);
  out.append("WAVEfmt ");
  u32(16);
  u16(3); // float
  u16(1);
  u32(rate);
  u32(rate * 4);
  u16(4);
  u16(32);
  out.append("data");
  u32(frames * 4);
  for(int i = 0; i < frames; i++)
  {
    const float f = value(i);
    out.append((const char*)&f, 4);
  }
  const auto path = dir.filePath("ramp.wav");
  score::test::write_file(path, out);
  return path;
}

void audioSettings(const score::GUIApplicationContext& ctx)
{
  auto& set = ctx.settings<Audio::Settings::Model>();
  set.setRate(rate);
  set.setBufferSize(512);
  set.changed();
}

struct Fixture
{
  explicit Fixture(const score::GUIApplicationContext& app)
      : doc{(audioSettings(app), score::test::new_document(app))}
      , ctx{doc->context()}
      , file{writeRamp(dir, 4 * rate)}
  {
  }

  Track::Model& track()
  {
    auto proc = score::test::add_process(
        *doc, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", {});
    REQUIRE(proc);
    return static_cast<Track::Model&>(*proc);
  }

  void addSound(TrackClip& c)
  {
    Scenario::Command::AddOnlyProcessToInterval cmd{
        c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), file,
        QPointF{}};
    auto& snd = static_cast<Media::Sound::ProcessModel&>(cmd.redo(c.content(), ctx));
    snd.setStretchMode(ossia::audio_stretch_mode::None);
  }

  //! A clip of `content` samples of the file at `start`
  TrackClip& sound(Track::Model& t, int64_t start, int64_t content)
  {
    EditBuilder edit{ctx};
    const auto id = edit.create(
        t, samples(start), samples(content), [&](TrackClip& c) { addSound(c); });
    submit<Command::AddClips>(edit);
    return t.clips.at(id);
  }

  template <typename Cmd>
  void submit(EditBuilder& edit)
  {
    CommandDispatcher<>{ctx.commandStack}.submit(new Cmd{edit.finish()});
  }

  void place(TrackClip& c, const Placement& p)
  {
    EditBuilder edit{ctx};
    edit.place(c, p);
    submit<Command::MoveClips>(edit);
  }

  QByteArray json() { return score::test::save_as_json(*doc); }
  QByteArray binary() { return doc->saveAsByteArray(); }

  QTemporaryDir dir;
  score::Document* doc{};
  const score::DocumentContext& ctx;
  QString file;
};

template <typename F>
void inApp(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Fixture fix{ctx};
    f(fix);
  });
}

//! Every 2 s a sound of 1 s, for more than what always has nodes
Track::Model& longTrack(Fixture& f, Track::Model& t)
{
  EditBuilder edit{f.ctx};
  for(int i = 0; i < 40; i++)
    edit.create(t, samples(i * 2 * rate), samples(rate), [&](TrackClip& c) {
      f.addSound(c);
    });
  f.submit<Command::AddClips>(edit);
  return t;
}

Track::Component& executionOf(Execution::DocumentPlugin& plug)
{
  for(auto& [id, proc] : plug.baseScenario()->baseInterval().processes())
    if(auto c = dynamic_cast<Track::Component*>(proc.get()))
      return *c;
  throw std::runtime_error("no track");
}
}
