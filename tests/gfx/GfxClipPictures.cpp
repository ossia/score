// What clips show: the last image they hold, their fades and gain, what a drop
// makes of the files.

#include "GfxPlayedFixture.hpp"

#include <score_test/Movie.hpp>
#include <score_test/PlayedBy.hpp>

#include <Inspector/InspectorWidgetList.hpp>
#include <Process/Dataflow/MinMaxFloatPort.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Thumbnail.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioTick.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Thumbnail.hpp>
#include <Clips/Track/Drop.hpp>
#include <Gfx/Graph/Scale.hpp>
#include <Gfx/TexturePort.hpp>
#include <Gfx/Thumbnails.hpp>
#include <Gfx/Video/Process.hpp>
#include <Gfx/Widgets/TexturePreview.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/PadDrop.hpp>
#include <NoteRack/Process.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <fmt/format.h>

#include <chrono>
#include <thread>

#include <QDir>
#include <QFileInfo>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QImage>
#include <QMimeData>
#include <QPainter>
#include <QLabel>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>

namespace
{
//! One second at 25 frames per second: red, then blue from \p blue_at.
//! A key image every \p gop images.
QString two_colors(const char* name, double blue_at, int gop = 1)
{
  const auto dir = QDir::temp().filePath("score-clip-pictures");
  QDir{}.mkpath(dir);
  const QString out = dir + "/" + name;
  if(QFileInfo{out}.size() > 0)
    return out;
  const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg");
  if(ffmpeg.isEmpty())
    return {};
  const auto color = [&](const char* c, double d) {
    return QStringLiteral("color=c=%1:s=%2:r=25:d=%3").arg(c, "64x64").arg(d);
  };
  QProcess p;
  p.start(
      ffmpeg,
      {"-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
       color("0xFF0000", blue_at), "-f", "lavfi", "-i", color("0x0000FF", 1. - blue_at),
       "-filter_complex", "[0][1]concat=n=2:v=1[v]", "-map", "[v]", "-pix_fmt",
       "yuv444p", "-c:v", "ffv1", "-g", QString::number(gop), out});
  if(!p.waitForFinished(60000) || p.exitCode() != 0)
    return {};
  return out;
}

bool close(const rgb& a, const rgb& b, int by = 12)
{
  for(int i = 0; i < 3; i++)
    if(std::abs(a[i] - b[i]) > by)
      return false;
  return true;
}

//! Video is decoded in other threads: until it shows this, or for some seconds.
bool becomes(Fixture& f, const rgb& expected)
{
  for(int i = 0; i < 300; i++)
  {
    // An edit makes the clip again: nothing plays for some buffers.
    if(const auto img = f.image(); img.valid())
      if(const auto p = img.at(32, 32); close({p[0], p[1], p[2]}, expected))
        return true;
    QThread::msleep(5);
  }
  return false;
}

Clips::Track::Model& add_track(Fixture& f)
{
  return static_cast<Clips::Track::Model&>(
      f.add("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"));
}

Clips::TrackClip& drop(Clips::Track::Model& track, const QString& file)
{
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(file)});
  const auto clips = Clips::Track::drop(track, TimeVal::zero(), mime, {});
  REQUIRE(clips.size() == 1);
  return *clips[0];
}

void place(Fixture& f, const Clips::TrackClip& clip, auto change)
{
  Clips::EditBuilder edit{f.doc.context()};
  auto p = clip.placement();
  change(p);
  edit.place(clip, p);
  f.commands().submit(new Clips::Command::EditClips{edit.finish()});
}

int played(const Fixture& f, double seconds)
{
  return int(std::ceil(seconds * f.play->rate() / Played::buffer));
}
}

TEST_CASE("A clip that holds shows the last image of its video", "[gfx][clips][video]")
{
  // Read by seeking when each image is a key one, in order otherwise
  const auto file = GENERATE(as<int>{}, 1, 12) == 1 ? two_colors("hold.mkv", 0.8)
                                                    : two_colors("gop.mkv", 0.8, 12);
  if(file.isEmpty())
    SKIP("no ffmpeg");
  with_document([&](Fixture& f) {
    // The images are of the dates of the execution, as they are live.
    f.gfx.context.setStepRate(0.);
    auto& track = add_track(f);
    auto& clip = drop(track, file);
    REQUIRE(score::test::played_by(clip.clip().content()).front()->loops());
    place(f, clip, [](auto& p) {
      p.settings.length = TimeVal::fromMsecs(60000);
      p.settings.end = Clips::EndMode::Hold;
    });
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    CHECK(becomes(f, red));
    f.ticks(played(f, 0.9));
    CHECK(becomes(f, blue));

    f.ticks(played(f, 0.2));
    for(int i = 0; i < 40; i++)
    {
      QThread::msleep(5);
      const auto shown = f.center();
      CAPTURE(i, shown);
      REQUIRE(close(shown, blue));
    }

    // Its content again, from the start
    place(f, clip, [](auto& p) { p.settings.end = Clips::EndMode::Loop; });
    CHECK(becomes(f, red));
  });
}

namespace
{
void jump(Fixture& f, double ms)
{
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  f.play->plug.baseScenario()->baseInterval().OSSIAInterval()->transport(
      ossia::time_value{TimeVal::fromMsecs(ms).impl});
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
}
}

TEST_CASE("A held video is the same after a jump", "[gfx][clips][video]")
{
  const auto file = GENERATE(as<int>{}, 1, 12) == 1 ? two_colors("hold.mkv", 0.8)
                                                    : two_colors("gop.mkv", 0.8, 12);
  const bool loops = GENERATE(true, false);
  if(file.isEmpty())
    SKIP("no ffmpeg");
  CAPTURE(loops);
  with_document([&](Fixture& f) {
    f.gfx.context.setStepRate(0.);
    auto& track = add_track(f);
    auto& clip = drop(track, file);
    f.commands().submit(new Process::SetLoop{*score::test::played_by(clip.clip().content()).front(), loops});
    place(f, clip, [](auto& p) {
      p.settings.length = TimeVal::fromMsecs(60000);
      p.settings.end = Clips::EndMode::Hold;
    });
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    CHECK(becomes(f, red));
    for(const double at : {1000., 1500., 30000.})
    {
      CAPTURE(at);
      jump(f, 0.);
      CHECK(becomes(f, red));
      jump(f, at);
      CHECK(becomes(f, blue));
      for(int i = 0; i < 20; i++)
      {
        QThread::msleep(5);
        REQUIRE(close(f.center(), blue));
      }
    }
  });
}

TEST_CASE("A jump to where a video starts again shows its start", "[gfx][clips][video]")
{
  const auto file = two_colors("hold.mkv", 0.8);
  if(file.isEmpty())
    SKIP("no ffmpeg");
  with_document([&](Fixture& f) {
    f.gfx.context.setStepRate(0.);
    auto& track = add_track(f);
    auto& clip = drop(track, file);
    auto& content = clip.clip().content();
    clip.clip().setContentDuration(TimeVal::fromMsecs(10000));
    REQUIRE(score::test::played_by(content).front()->loops());
    place(f, clip, [](auto& p) { p.settings.length = TimeVal::fromMsecs(10000); });
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    CHECK(becomes(f, red));
    f.ticks(played(f, 0.9));
    CHECK(becomes(f, blue));
    jump(f, 3000.);
    CHECK(becomes(f, red));
  });
}

namespace
{
QString shader(const char* color)
{
  return QStringLiteral(R"_(/*{ "ISFVSN": "2", "INPUTS": [] }*/
void main() { gl_FragColor = vec4(%1); }
)_").arg(QString::fromUtf8(color));
}

//! A clip which draws one colour for a minute.
Clips::TrackClip&
colored(Fixture& f, Clips::Track::Model& track, const char* color)
{
  const auto& ctx = f.doc.context();
  Clips::EditBuilder edit{ctx};
  const auto id = edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(60000));
  f.commands().submit(new Clips::Command::AddClips{edit.finish()});
  auto& clip = track.clips.at(id);
  Scenario::Command::Macro m{new Clips::Command::DropInTrack, ctx};
  REQUIRE(m.createProcessInNewSlot(clip.content(), key(isf_filter), shader(color)));
  Clips::forwardOutlets(m, clip.content());
  m.commit();
  return clip;
}

//! The date at which the last buffer ended
double date(const Fixture& f)
{
  return double(f.play->frames) / f.play->rate();
}
}

TEST_CASE("The fades of clips are dissolves", "[gfx][clips][fades]")
{
  // Of a premultiplied image too
  const double alpha = GENERATE(1., 0.5);
  CAPTURE(alpha);
  with_document([&](Fixture& f) {
    auto& track = add_track(f);
    colored(f, track, "1., 0., 0., 1.");
    auto& above = colored(
        f, track, qPrintable(QStringLiteral("0., 1., 0., %1").arg(alpha, 0, 'f', 2)));
    place(f, above, [](auto& p) {
      p.settings.length = TimeVal::fromMsecs(1000);
      p.settings.fadeIn = TimeVal::fromMsecs(400);
      p.settings.fadeOut = TimeVal::fromMsecs(400);
      p.layer = 1;
    });
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();

    int dissolved = 0;
    while(date(f) < 0.95)
    {
      const auto shown = f.center();
      const double now = date(f);
      const double opacity
          = alpha * std::clamp(std::min(now / 0.4, (1. - now) / 0.4), 0., 1.);
      CAPTURE(now, opacity, shown);
      // A buffer earlier or later is already 3 / 255 away
      CHECK(std::abs(shown[1] - 255. * opacity) < 2.);
      CHECK(std::abs(shown[0] - 255. * (1. - opacity)) < 2.);
      dissolved += opacity > 0.1 * alpha && opacity < 0.9 * alpha;
      f.ticks(3);
    }
    CHECK(dissolved > 10);
    f.ticks(played(f, 0.1));
    CHECK(f.center() == red);
  });
}

TEST_CASE("A crossfade is a mix of the pictures", "[gfx][clips][fades][crossfade]")
{
  struct Pictures
  {
    const char* a;
    const char* b;
    std::array<double, 4> ca, cb;
  };
  const auto pictures = GENERATE(
      Pictures{"0.5, 1., 0.25, 1.", "0.5, 1., 0.25, 1.", {0.5, 1., 0.25, 1.}, {0.5, 1., 0.25, 1.}},
      Pictures{"1., 0., 0., 1.", "0., 1., 0., 1.", {1., 0., 0., 1.}, {0., 1., 0., 1.}},
      Pictures{"1., 0., 0., 0.5", "0., 1., 0., 0.25", {0.5, 0., 0., 0.5}, {0., 0.25, 0., 0.25}},
      Pictures{"1., 0., 0., 1.", "0., 1., 0., 0.", {1., 0., 0., 1.}, {0., 0., 0., 0.}});
  const bool firstAbove = GENERATE(false, true);
  const bool byHand = GENERATE(false, true);
  CAPTURE(pictures.a, pictures.b, firstAbove, byHand);
  with_document([&](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& track = add_track(f);
    colored(f, track, "0., 0., 1., 1.");
    auto& a = colored(f, track, pictures.a);
    auto& b = colored(f, track, pictures.b);
    place(f, a, [&](auto& p) {
      p.settings.length = TimeVal::fromMsecs(1000);
      p.layer = firstAbove ? 2 : 1;
    });
    place(f, b, [&](auto& p) {
      p.start = TimeVal::fromMsecs(400);
      p.settings.length = TimeVal::fromMsecs(1000);
      p.layer = firstAbove ? 1 : 2;
    });
    if(byHand)
    {
      place(f, a, [](auto& p) { p.settings.fadeOut = TimeVal::fromMsecs(600); });
      place(f, b, [](auto& p) { p.settings.fadeIn = TimeVal::fromMsecs(600); });
    }
    else
    {
      Clips::EditBuilder edit{ctx};
      Clips::crossfade(edit, track, {a.id(), b.id()});
      f.commands().submit(new Clips::Command::CrossfadeClips{edit.finish()});
    }
    CHECK(a.clip().settings().fadeOut == TimeVal::fromMsecs(600));
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();

    const auto mixed = [&](double t) {
      std::array<double, 3> res;
      const auto& [lower, upper] = firstAbove ? std::pair{pictures.cb, pictures.ca}
                                              : std::pair{pictures.ca, pictures.cb};
      const double wl = firstAbove ? t : 1. - t, wu = 1. - wl;
      const double left = byHand ? 1. - upper[3] * wu : 1.;
      const double alpha = lower[3] * wl * left + upper[3] * wu;
      for(int i = 0; i < 3; i++)
        res[i] = 255.
                 * (lower[i] * wl * left + upper[i] * wu + (i == 2 ? 1. - alpha : 0.));
      return res;
    };
    int during = 0;
    while(date(f) < 1.3)
    {
      const auto shown = f.center();
      const double now = date(f);
      const double t = std::clamp((now - 0.4) / 0.6, 0., 1.);
      if(t < 0.02 || t > 0.98)
      {
        f.ticks(3);
        continue;
      }
      const auto expected = mixed(t);
      CAPTURE(now, t, shown, expected);
      for(int i = 0; i < 3; i++)
        CHECK(std::abs(shown[i] - expected[i]) < 3.);
      during++;
      f.ticks(3);
    }
    CHECK(during > 15);
  });
}

TEST_CASE(
    "A crossfade of which a clip is cut is the same mix",
    "[gfx][clips][fades][crossfade][split]")
{
  struct Pictures
  {
    const char* a;
    const char* b;
  };
  const auto pictures = GENERATE(
      Pictures{"0.5, 1., 0.25, 1.", "0.5, 1., 0.25, 1."},
      Pictures{"1., 0., 0., 1.", "0., 1., 0., 1."},
      Pictures{"1., 0., 0., 0.5", "0., 1., 0., 0.25"});
  const bool firstAbove = GENERATE(false, true);
  using Cuts = std::vector<int>;
  enum When
  {
    Before,
    Undone,
    Playing
  };
  const auto shown = [&](const Cuts& cutsA, const Cuts& cutsB, When when) {
    std::vector<rgb> res;
    with_document([&](Fixture& f) {
      const auto& ctx = f.doc.context();
      auto& track = add_track(f);
      colored(f, track, "0., 0., 1., 1.");
      auto& a = colored(f, track, pictures.a);
      auto& b = colored(f, track, pictures.b);
      place(f, a, [&](auto& p) {
        p.settings.length = TimeVal::fromMsecs(1000);
        p.layer = firstAbove ? 2 : 1;
      });
      place(f, b, [&](auto& p) {
        p.start = TimeVal::fromMsecs(400);
        p.settings.length = TimeVal::fromMsecs(1000);
        p.layer = firstAbove ? 1 : 2;
      });
      Clips::EditBuilder edit{ctx};
      Clips::crossfade(edit, track, {a.id(), b.id()});
      f.commands().submit(new Clips::Command::CrossfadeClips{edit.finish()});
      const auto cut = [&](Id<Clips::TrackClip> id, const Cuts& dates) {
        for(const int at : dates)
        {
          Clips::EditBuilder edit{ctx};
          const auto rest = Clips::split(edit, track, id, TimeVal::fromMsecs(at));
          REQUIRE(rest);
          f.commands().submit(new Clips::Command::SplitClips{edit.finish()});
          id = *rest;
        }
      };
      const auto cuts = cutsA.size() + cutsB.size();
      const auto cutBoth = [&] {
        cut(a.id(), cutsA);
        cut(b.id(), cutsB);
        REQUIRE(track.clips.size() == 3 + cuts);
      };
      const auto undo = [&] {
        for(std::size_t i = 0; i < cuts; i++)
          f.doc.commandStack().undo();
        REQUIRE(track.clips.size() == 3);
      };
      if(when != Playing)
        cutBoth();
      if(when == Undone)
        undo();
      f.add_window();
      f.to_window(of_type(track.outlets(), PortType::Texture));
      f.start();
      while(date(f) < 0.38)
        f.ticks(1);
      // Of every buffer: one of them has the cut
      bool wasCut = false, wasUndone = false;
      while(date(f) < 1.05)
      {
        if(when == Playing && date(f) > 0.7 && !std::exchange(wasCut, true))
          cutBoth();
        if(when == Playing && date(f) > 0.9 && !std::exchange(wasUndone, true))
          undo();
        f.ticks(1);
        f.gfx.context.renderFrames(1);
        const auto p = Fixture::drawn(*(f.sink ? f.sink : f.window)).at(32, 32);
        res.push_back({p[0], p[1], p[2]});
      }
    });
    return res;
  };
  const auto same = [&](const Cuts& cutsA, const Cuts& cutsB, When when = Before) {
    CAPTURE(pictures.a, pictures.b, firstAbove, cutsA, cutsB, int(when));
    const auto whole = shown({}, {}, Before);
    const auto cut = shown(cutsA, cutsB, when);
    REQUIRE(whole.size() == cut.size());
    REQUIRE(whole.size() > 100);
    std::vector<std::string> different;
    for(std::size_t i = 0; i < whole.size(); i++)
      if(!close(whole[i], cut[i], 2))
        different.push_back(fmt::format(
            "{}: {} {} {}, was {} {} {}", i, cut[i][0], cut[i][1], cut[i][2], whole[i][0],
            whole[i][1], whole[i][2]));
    CHECK(different == std::vector<std::string>{});
  };

  SECTION("the first") { same({700}, {}); }
  SECTION("the second") { same({}, {700}); }
  SECTION("both at the same date") { same({700}, {700}); }
  SECTION("both") { same({600}, {800}); }
  SECTION("early in the first, late in the second") { same({450}, {950}); }
  SECTION("undone") { same({700}, {700}, Undone); }
  SECTION("ahead, while it plays") { same({800}, {}, Playing); }
  SECTION("ahead, both, while it plays") { same({800}, {800}, Playing); }
  SECTION("behind, while it plays") { same({600}, {}, Playing); }
  SECTION("behind, the second, while it plays") { same({}, {600}, Playing); }
}

TEST_CASE("A video is cut without a hole", "[gfx][clips][video][split]")
{
  const auto file = GENERATE(as<int>{}, 1, 12) == 1 ? two_colors("cut.mkv", 0.96)
                                                    : two_colors("cutgop.mkv", 0.96, 12);
  if(file.isEmpty())
    SKIP("no ffmpeg");
  // When it is cut, where, and when this is undone, in milliseconds
  struct Edits
  {
    int cut, at, undone;
  };
  const auto edits = GENERATE(
      Edits{0, 500, 10000}, Edits{300, 500, 10000}, Edits{300, 500, 400},
      Edits{500, 300, 10000}, Edits{500, 300, 700}, Edits{400, 402, 10000});
  CAPTURE(file, edits.cut, edits.at, edits.undone);
  with_document([&](Fixture& f) {
    f.gfx.context.setStepRate(0.);
    auto& track = add_track(f);
    colored(f, track, "0., 1., 0., 1.");
    auto& clip = drop(track, file);
    place(f, clip, [](auto& p) {
      p.start = TimeVal::zero();
      p.layer = 1;
    });
    const auto cut = [&] {
      Clips::EditBuilder edit{f.doc.context()};
      REQUIRE(Clips::split(edit, track, clip.id(), TimeVal::fromMsecs(edits.at)));
      f.commands().submit(new Clips::Command::SplitClips{edit.finish()});
    };
    bool isCut = edits.cut == 0, isUndone = false;
    if(isCut)
      cut();
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    const auto begin = std::chrono::steady_clock::now();
    std::vector<std::string> others;
    int images = 0;
    while(date(f) < 0.9)
    {
      if(1000. * date(f) >= edits.cut && !std::exchange(isCut, true))
        cut();
      if(1000. * date(f) >= edits.undone && !std::exchange(isUndone, true))
        f.doc.commandStack().undo();
      f.ticks(1);
      std::this_thread::sleep_until(begin + std::chrono::duration<double>(date(f)));
      f.gfx.context.renderFrames(1);
      const auto p = Fixture::drawn(*(f.sink ? f.sink : f.window)).at(32, 32);
      const rgb shown{p[0], p[1], p[2]};
      if(date(f) < 0.2)
        continue;
      images++;
      if(!close(shown, red))
        others.push_back(
            fmt::format("{:.0f} ms: {} {} {}", 1000. * date(f), shown[0], shown[1], shown[2]));
    }
    CHECK(images > 50);
    CHECK(others == std::vector<std::string>{});
  });
}

TEST_CASE("The preview of a track is what is seen above", "[gfx][clips][preview]")
{
  with_document([](Fixture& f) {
    auto& track = add_track(f);
    auto& a = colored(f, track, "1., 0., 0., 1.");
    auto& b = colored(f, track, "0., 1., 0., 1.");
    place(f, a, [](auto& p) { p.settings.length = TimeVal::fromMsecs(1000); });
    place(f, b, [](auto& p) {
      p.start = TimeVal::fromMsecs(400);
      p.settings.length = TimeVal::fromMsecs(2000);
      p.settings.fadeIn = TimeVal::fromMsecs(200);
      p.layer = 1;
    });
    f.add_window();
    auto& outlet = static_cast<Gfx::TextureOutlet&>(of_type(track.outlets(), PortType::Texture));
    f.to_window(outlet);
    f.start();
    const auto source = [&](const Clips::TrackClip& c) {
      return static_cast<Gfx::TextureOutlet&>(
                 of_type(
                     score::test::played_by(c.clip().content()).front()->outlets(), PortType::Texture))
          .graphicsPort();
    };
    (void)f.image();
    CHECK(outlet.graphicsPort() == source(a));

    while(date(f) < 0.5)
      f.ticks(1);
    (void)f.image();
    const auto fading = outlet.graphicsPort();
    CHECK(fading.node >= 0);
    CHECK(fading != source(a));
    CHECK(fading != source(b));

    Gfx::TexturePreview preview;
    preview.attach(&f.gfx.context, fading, QSize{32, 32});
    while(date(f) < 0.7)
      f.ticks(1);
    preview.setProducer(outlet.graphicsPort());
    QImage shown;
    for(int i = 0; i < 4; i++)
    {
      (void)f.image();
      shown = preview.image();
    }
    REQUIRE(!shown.isNull());
    const QColor c = shown.pixelColor(16, 16);
    CHECK(close({c.red(), c.green(), c.blue()}, green));
  });
}

TEST_CASE("The picture of a track is there without what draws it", "[gfx][clips][preview]")
{
  with_document([](Fixture& f) {
    // It has its own thread, which says that nothing plays.
    if(auto engine = std::exchange(
           f.doc.context().app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio,
           {}))
      engine->stop();
    auto& track = add_track(f);
    auto& a = colored(f, track, "1., 0., 0., 1.");
    auto& b = colored(f, track, "0., 1., 0., 1.");
    place(f, a, [](auto& p) { p.settings.length = TimeVal::fromMsecs(1000); });
    place(f, b, [](auto& p) {
      p.start = TimeVal::fromMsecs(400);
      p.settings.length = TimeVal::fromMsecs(2000);
      p.settings.fadeIn = TimeVal::fromMsecs(200);
      p.layer = 1;
    });
    auto& outlet = static_cast<Gfx::TextureOutlet&>(of_type(track.outlets(), PortType::Texture));
    CHECK(outlet.cables().empty());
    f.start();
    const auto status = Audio::execution_status.exchange(ossia::transport_status::playing);

    f.play->sync();
    Gfx::TexturePreview preview;
    preview.attach(&f.gfx.context, outlet.graphicsPort(), QSize{32, 32});
    const auto shown = [&]() -> std::optional<rgb> {
      QImage img;
      for(int i = 0; i < 6; i++)
      {
        f.ticks(1);
        preview.setProducer(outlet.graphicsPort());
        f.gfx.context.renderFrames(1);
        img = preview.image();
      }
      if(img.isNull())
        return std::nullopt;
      const QColor c = img.pixelColor(16, 16);
      return rgb{c.red(), c.green(), c.blue()};
    };
    const auto until = [&](double t) {
      while(date(f) < t)
        f.ticks(1);
    };
    REQUIRE(shown());
    CHECK(close(*shown(), red));
    until(0.7);
    REQUIRE(shown());
    CHECK(close(*shown(), green));
    until(1.2);
    REQUIRE(shown());
    CHECK(close(*shown(), green));
    until(2.6);
    CHECK(!shown());

    Audio::execution_status = status;
  });
}

TEST_CASE("The gain of a clip is its opacity, and costs nothing at one", "[gfx][clips][gain]")
{
  with_document([](Fixture& f) {
    auto& track = add_track(f);
    auto& clip = colored(f, track, "0., 1., 0., 1.");
    const auto gain = [&](double g) {
      place(f, clip, [g](auto& p) { p.settings.gain = g; });
    };
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();

    CHECK(f.center() == green);
    const auto plain = f.graph();
    CHECK(plain.nodes.size() == 2);
    CHECK(plain.passes == 1);

    gain(0.5);
    CHECK(close(f.center(), {0, 128, 0}, 1));
    CHECK(f.graph().nodes.size() == 3);
    CHECK(f.graph().passes == 2);

    gain(2.);
    CHECK(f.center() == green);
    CHECK(f.graph().nodes == plain.nodes);
    CHECK(f.graph().passes == plain.passes);
    CHECK(f.graph().renderers == plain.renderers);

    gain(0.);
    CHECK(f.center() == black);
    f.doc.commandStack().undo();
    CHECK(f.center() == green);
  });
}

TEST_CASE("A clip with pictures only has a volume", "[gfx][clips][gain][inspector]")
{
  with_document([](Fixture& f) {
    auto& clip = colored(f, add_track(f), "0., 1., 0., 1.");
    const auto& ctx = f.doc.context();
    const auto& factories = ctx.app.interfaces<Inspector::InspectorWidgetList>();
    const auto widgets = factories.make(
        ctx, QList<const IdentifiedObjectAbstract*>{&clip}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> inspector{widgets[0]};
    int volumes = 0;
    for(auto label : inspector->findChildren<QLabel*>())
      if(label->isVisibleTo(inspector.get()))
      {
        CHECK(label->text() != "Audio Out");
        volumes += label->text() == "Volume";
      }
    CHECK(volumes == 1);
  });
}

TEST_CASE("An automation of the gain of a clip dims its picture", "[gfx][clips][gain]")
{
  with_document([](Fixture& f) {
    auto& track = add_track(f);
    auto& clip = colored(f, track, "0., 1., 0., 1.");
    // In a box of 50 seconds: from 0 to 50, so 1 after the first one
    auto& automation
        = *f.nested({{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f", {}}}).processes.front();
    auto& outlet = safe_cast<Process::MinMaxFloatOutlet&>(
        of_type(automation.outlets(), PortType::Message));
    outlet.maxInlet->setValue(50.f);
    f.cable(
        outlet,
        *clip.content().outlet->gainInlet);
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();

    for(const double at : {0.2, 0.5, 0.8})
    {
      while(date(f) < at)
        f.ticks(3);
      const auto shown = f.center();
      const double level = date(f);
      CAPTURE(at, level, shown);
      CHECK(std::abs(shown[1] - 255. * level) < 3.);
    }
  });
}

TEST_CASE("The volume of a lane is the opacity of its clips", "[gfx][clips][gain]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& launcher = static_cast<Clips::Launcher::Model&>(
        f.add("6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58"));
    Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
    const auto id = Clips::Launcher::addEmptyClip(m, launcher, {0, 0}).at(0);
    auto& clip = launcher.clips.at(id);
    REQUIRE(m.createProcessInNewSlot(
        clip.content(), key(isf_filter), shader("0., 1., 0., 1.")));
    Clips::forwardOutlets(m, clip.content());
    m.commit();

    f.add_window();
    f.to_window(*launcher.lanePorts().find(clip.lane(), PortType::Texture));
    f.start();
    Clips::Launcher::launch(launcher, {.clip = id, .quantization = 0.});
    CHECK(f.center() == green);
    const auto plain = f.graph();

    const auto volume = [&](double g) {
      auto lanes = launcher.lanes();
      lanes[0].gain = g;
      Clips::EditBuilder edit{ctx};
      edit.setLanes(launcher, lanes);
      f.commands().submit(new Clips::Command::EditLanes{edit.finish()});
    };
    volume(0.25);
    CHECK(close(f.center(), {0, 64, 0}, 1));
    volume(1.);
    CHECK(f.center() == green);
    CHECK(f.graph().nodes == plain.nodes);
  });
}

namespace
{
//! Its size in blue; red at the left, green at the right. With two outputs, it is
//! drawn at its own size.
const QString sized_source = QStringLiteral(R"_(/*{ "ISFVSN": "2",
"OUTPUTS": [ { "NAME": "image", "WIDTH": "$size", "HEIGHT": "$size" },
             { "NAME": "unused", "WIDTH": "$size", "HEIGHT": "$size" } ],
"INPUTS": [ { "NAME": "size", "TYPE": "long", "DEFAULT": 32, "MIN": 2, "MAX": 512 } ] }*/
void main() {
  bool left = gl_FragCoord.x < 0.5 * size;
  image = vec4(left ? 1. : 0., left ? 0. : 1., float(size) / 255., 1.);
  unused = image;
}
)_");
const QString swapped = QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() { gl_FragColor = IMG_THIS_PIXEL(image).grba; }
)_");

//! Left, then right
struct Halves
{
  rgb left{}, right{};
};
Halves halves(Fixture& f)
{
  const auto img = f.image();
  // Nothing was drawn yet
  if(img.bytes.isEmpty())
    return {};
  REQUIRE(img.valid());
  const auto l = img.at(16, 32), r = img.at(48, 32);
  return {{l[0], l[1], l[2]}, {r[0], r[1], r[2]}};
}
bool shows(Fixture& f, const rgb& left, const rgb& right, int by = 2)
{
  const auto h = halves(f);
  UNSCOPED_INFO(
      "shown " << Catch::StringMaker<rgb>::convert(h.left) << " | "
               << Catch::StringMaker<rgb>::convert(h.right));
  return close(h.left, left, by) && close(h.right, right, by);
}
}

TEST_CASE("The clips of a track draw the image cabled to it", "[gfx][clips][inputs]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& track = add_track(f);
    auto& source = f.add(isf_filter, sized_source);
    const auto effect = [&](const QString& code, double start, double length, int layer) -> auto& {
      Scenario::Command::Macro m{new Clips::Command::DropInTrack, ctx};
      Clips::EditBuilder edit{ctx};
      const auto id
          = edit.create(track, TimeVal::fromMsecs(start), TimeVal::fromMsecs(length));
      m.submit(new Clips::Command::AddClips{edit.finish()});
      auto& clip = track.clips.at(id);
      REQUIRE(m.createProcessInNewSlot(clip.content(), key(isf_filter), code));
      Clips::forwardOutlets(m, clip.content());
      m.commit();
      place(f, clip, [&](auto& p) { p.layer = layer; });
      return clip;
    };
    // Alone, cut by the next, then two which cross
    effect(passthrough, 200., 800., 0);
    effect(swapped, 600., 800., 1);
    auto& c = effect(passthrough, 1600., 800., 0);
    auto& d = effect(swapped, 2000., 800., 1);
    {
      Clips::EditBuilder edit{ctx};
      Clips::crossfade(edit, track, {c.id(), d.id()});
      f.commands().submit(new Clips::Command::CrossfadeClips{edit.finish()});
    }
    REQUIRE(track.inlets().size() == 1);
    REQUIRE(track.inlets()[0]->type() == PortType::Texture);
    f.cable(of_type(source.outlets(), PortType::Texture), *track.inlets()[0]);

    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();

    auto& size = control_named(source, "size");
    int alone = 0, cut = 0, crossed = 0, none = 0, step = 0;
    while(date(f) < 3.)
    {
      const int s = std::array{32, 200, 7, 64}[step++ % 4];
      size.setValue(s);
      const double now0 = date(f);
      const auto h = halves(f);
      const double now = date(f);
      CAPTURE(now0, now, s, h.left, h.right);
      const rgb l{255, 0, s}, r{0, 255, s};
      const auto within = [&](double a, double b) { return now0 > a + 0.01 && now < b - 0.01; };
      if(within(0., 0.2) || within(1.4, 1.6) || within(2.8, 3.))
      {
        CHECK(h.left == black);
        CHECK(h.right == black);
        none++;
      }
      else if(within(0.2, 0.6) || within(1.6, 2.))
      {
        CHECK(close(h.left, l, 1));
        CHECK(close(h.right, r, 1));
        alone++;
      }
      else if(within(0.6, 1.4) || within(2.4, 2.8))
      {
        CHECK(close(h.left, r, 1));
        CHECK(close(h.right, l, 1));
        cut++;
      }
      else if(within(2., 2.4))
      {
        const double t = (now - 2.) / 0.4;
        const rgb ml{int(255 * (1. - t)), int(255 * t), s},
            mr{int(255 * t), int(255 * (1. - t)), s};
        CHECK(close(h.left, ml, 4));
        CHECK(close(h.right, mr, 4));
        crossed++;
      }
      f.ticks(2);
    }
    CHECK(none > 10);
    CHECK(alone > 20);
    CHECK(cut > 20);
    CHECK(crossed > 10);
  });
}

TEST_CASE("The clips of a lane draw the image cabled to it", "[gfx][clips][inputs][launcher]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& launcher = static_cast<Clips::Launcher::Model&>(
        f.add("6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58"));
    auto& source = f.add(isf_filter, sized_source);
    const auto effect = [&](int scene, const QString& code) {
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
      const auto id = Clips::Launcher::addEmptyClip(m, launcher, {0, scene}).at(0);
      auto& clip = launcher.clips.at(id);
      REQUIRE(m.createProcessInNewSlot(clip.content(), key(isf_filter), code));
      Clips::forwardOutlets(m, clip.content());
      m.commit();
      return id;
    };
    const auto a = effect(0, passthrough), b = effect(1, swapped);
    const auto lane = launcher.clips.at(a).lane();
    f.cable(
        of_type(source.outlets(), PortType::Texture),
        of_type(launcher.inlets(), PortType::Texture));
    f.add_window();
    f.to_window(*launcher.lanePorts().find(lane, PortType::Texture));
    f.start();

    auto& size = control_named(source, "size");
    CHECK(shows(f, black, black));
    for(const int s : {32, 200, 7})
    {
      CAPTURE(s);
      size.setValue(s);
      Clips::Launcher::launch(launcher, {.clip = a, .quantization = 0.});
      f.ticks(2);
      CHECK(shows(f, {255, 0, s}, {0, 255, s}));
      Clips::Launcher::launch(launcher, {.clip = b, .quantization = 0.});
      f.ticks(2);
      CHECK(shows(f, {0, 255, s}, {255, 0, s}));
      size.setValue(64);
      f.ticks(2);
      CHECK(shows(f, {0, 255, 64}, {255, 0, 64}));
      Clips::Launcher::launch(
          launcher, {.lane = lane, .quantization = 0., .kind = Clips::Launcher::Request::StopLane});
      f.ticks(2);
      CHECK(shows(f, black, black));
    }
  });
}

TEST_CASE("The cost of the fades of clips", "[.bench][clips]")
{
  const bool fades = GENERATE(false, true);
  with_document([&](Fixture& f) {
    auto& track = add_track(f);
    for(int i = 0; i < 8; i++)
    {
      auto& clip = colored(f, track, "0., 1., 0., 0.5");
      if(fades)
        place(f, clip, [](auto& p) { p.settings.gain = 0.5; });
    }
    f.add_window().setSize(QSize{1920, 1080});
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    (void)f.image();
    const auto measure = [](int n, auto run, auto after) {
      std::vector<double> us;
      us.reserve(n);
      for(int i = 0; i < n; i++)
      {
        const auto t0 = std::chrono::steady_clock::now();
        run();
        us.push_back(
            std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0)
                .count());
        after();
      }
      std::ranges::sort(us);
      return std::array{us[n / 2], us[n * 99 / 100], us.back()};
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    const auto tick = measure(4000, [&] {
      f.gfx.exec.startTick({});
      f.play->one_buffer();
      f.gfx.exec.endTick({});
    }, [&] { f.gfx.context.updateGraph(); });
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    const auto frame
        = measure(200, [&] { f.gfx.context.renderFrames(1); }, [&] { f.ticks(1); });
    const auto g = f.graph();
    WARN(
        (fades ? "gain 0.5" : "plain")
        << ": " << g.nodes.size() << " nodes, " << g.passes << " passes; tick median "
        << tick[0] << " us, p99 " << tick[1] << ", max " << tick[2] << "; frame median "
        << frame[0] << " us, p99 " << frame[1] << ", max " << frame[2]);
  });
}

namespace
{
int mode_of(const Process::ProcessModel& p)
{
  if(auto video = qobject_cast<const Gfx::Video::Model*>(&p))
    return int(video->scaleMode());
  auto& scale = static_cast<const Process::ControlInlet&>(*p.inlets()[7]);
  return ossia::convert<int>(scale.value());
}

//! Twice as wide as high: green on its sides, red in the middle.
QString wide_image()
{
  QDir{}.mkpath(QDir::temp().filePath("score-clip-pictures"));
  const auto path = QDir::temp().filePath("score-clip-pictures/still.png");
  QImage img{256, 128, QImage::Format_RGB32};
  img.fill(Qt::green);
  QPainter{&img}.fillRect(QRect{64, 0, 128, 128}, Qt::red);
  REQUIRE(img.save(path));
  return path;
}
}

TEST_CASE("What is dropped as a clip or a pad is fitted as a new video process is", "[gfx][clips][drop]")
{
  const auto still = wide_image();
  with_document([&](Fixture& f) {
    const auto& ctx = f.doc.context();
    const int usual = mode_of(f.add("32dc5341-7748-4c31-a226-82e6bd685744"));
    CHECK(usual == int(score::gfx::ScaleMode::Original));
    auto& track = add_track(f);
    auto& clip = drop(track, still);
    const auto& images = *score::test::played_by(clip.clip().content()).front();
    CHECK(mode_of(images) == usual);
    CHECK(images.metadata().getName() == "still");
    if(const auto file = two_colors("hold.mkv", 0.8); !file.isEmpty())
      CHECK(mode_of(*score::test::played_by(drop(add_track(f), file).clip().content()).front()) == usual);

    auto& rack = static_cast<NoteRack::Model&>(
        f.add("7a2b4c36-5a0e-4a8b-9f3e-3a1d9f0c6b55"));
    const auto undoable = f.doc.commandStack().size();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(still)});
    int32_t pad{};
    NoteRack::dropOnPads(rack, {}, mime, ctx, {.made = [&](int32_t id) { pad = id; }});
    REQUIRE(rack.pad(pad));
    CHECK(f.doc.commandStack().size() == undoable + 1);
    const auto sources = NoteRack::sourcesOf(rack, *rack.pad(pad), ctx);
    REQUIRE(sources.size() == 1);
    CHECK(mode_of(*sources[0]) == usual);
    CHECK(sources[0]->metadata().getName() == "still");

    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    const auto img = f.image();
    REQUIRE(img.valid());
    const auto at = [&](int x, int y) {
      const auto p = img.at(x, y);
      return rgb{p[0], p[1], p[2]};
    };
    CHECK(close(at(32, 32), red));
    CHECK(close(at(4, 32), red));
    CHECK(close(at(60, 32), red));
    CHECK(close(at(32, 4), red));
    CHECK(close(at(32, 60), red));
  });
}

TEST_CASE("Clips draw the images they play", "[gfx][clips][thumbnail]")
{
  const auto file = two_colors("hold.mkv", 0.8);
  if(file.isEmpty())
    SKIP("no ffmpeg");
  const auto still = wide_image();
  with_document([&](Fixture& f) {
    const auto& painters
        = f.doc.context().app.interfaces<Process::ThumbnailPainterList>();
    auto& track = add_track(f);
    const auto paint = [&](const Clips::ClipModel& clip, bool strip, QRectF seen) {
      QImage img{1000, 50, QImage::Format_RGB32};
      img.fill(Qt::black);
      QPainter p{&img};
      const QRectF r{0., 0., 1000., 50.};
      const bool complete
          = strip ? Clips::paintThumbnail(
                p, painters, clip, r, seen, TimeVal::fromMsecs(1).impl, Qt::white)
                  : Clips::paintFirstImage(p, painters, clip, r).value();
      return std::pair{complete, img};
    };
    const auto painted = [&](const Clips::ClipModel& clip, bool strip) {
      for(int i = 0; i < 400; i++)
      {
        if(auto [complete, img] = paint(clip, strip, {0., 0., 1000., 50.}); complete)
          return img;
        QThread::msleep(10);
      }
      FAIL("not decoded");
      return QImage{};
    };
    const auto color = [](const QImage& img, int x) {
      const QColor c = img.pixelColor(x, 25);
      return rgb{c.red(), c.green(), c.blue()};
    };

    auto& video = drop(track, file).clip();
    // Out of view, nothing is asked for
    CHECK(paint(video, true, {2000., 0., 10., 50.}).first);
    // Nothing waits for the file
    CHECK(!paint(video, true, {0., 0., 1000., 50.}).first);
    // A pixel is a millisecond, an image about 48 of them
    const auto strip = painted(video, true);
    CHECK(close(color(strip, 20), red));
    CHECK(close(color(strip, 700), red));
    CHECK(close(color(strip, 900), blue));

    // Whole images from one end to the other, with a line between them
    const int count = 21;
    for(int i = 1; i < count; i++)
    {
      CAPTURE(i);
      const int x = int(std::round(i * 1000. / count));
      CHECK(color(strip, x - 1) == black);
      CHECK(color(strip, x) != black);
      CHECK(color(strip, x - 2) != black);
    }
    CHECK(color(strip, 0) != black);
    CHECK(color(strip, 999) != black);
    // They stay where they are when less of the clip is in view.
    {
      const QRectF part{300., 0., 130., 50.};
      const auto [complete, img] = paint(video, true, part);
      CHECK(complete);
      CHECK(img.copy(part.toRect()) == strip.copy(part.toRect()));
      CHECK(color(img, 299) == black);
      CHECK(color(img, 431) == black);
    }

    const auto first = painted(video, false);
    CHECK(close(color(first, 500), red));
    CHECK(color(first, 20) == black);

    auto& placed = drop(track, still);
    auto& images = placed.clip();
    const auto stills = painted(images, true);
    CHECK(close(color(stills, 48), red));
    CHECK(close(color(stills, 4), green));
    // One image does not change: it is there once, where the clip begins
    CHECK(color(stills, 48 + 96) == black);
    CHECK(color(stills, 500) == black);
    {
      place(f, placed, [](auto& p) {
        p.settings.end = Clips::EndMode::Loop;
        p.settings.contentStart = TimeVal::fromMsecs(150);
      });
      const auto looped = painted(images, true);
      CHECK(close(color(looped, 4), green));
      CHECK(close(color(looped, 48), red));
      for(int x : {48 + 96, 250, 350, 500, 700, 900})
        CHECK(color(looped, x) == black);
      // Its start is out of view
      const auto [complete, end] = paint(images, true, {600., 0., 100., 50.});
      CHECK(complete);
      CHECK(color(end, 650) == black);
    }
    CHECK(close(color(painted(images, false), 500), red));

    auto& shader = colored(f, track, "1., 1., 1., 1.").clip();
    CHECK(paint(shader, true, {0., 0., 1000., 50.}).first);
    // Its node is drawn, as for an audio effect
    QImage none{100, 50, QImage::Format_RGB32};
    QPainter p{&none};
    CHECK(!Clips::paintFirstImage(p, painters, shader, {0., 0., 100., 50.}));
  });
}

TEST_CASE("The picture of a clip skips the black and is lighter if it is dark", "[gfx][clips][thumbnail]")
{
  QTemporaryDir dir;
  const auto file = score::test::movie(
      dir.path(), "fade.mkv",
      {"-f", "lavfi", "-i",
       "color=black:s=64x48:r=25:d=1[a];color=0x505050:s=64x48:r=25:d=3[b];[a][b]concat",
       "-c:v", "mjpeg", "-pix_fmt", "yuvj420p"});
  if(file.isEmpty())
    SKIP("no ffmpeg");
  with_document([&](Fixture& f) {
    const auto& painters
        = f.doc.context().app.interfaces<Process::ThumbnailPainterList>();
    auto& video = drop(add_track(f), file).clip();
    QImage img{64, 48, QImage::Format_RGB32};
    bool complete{};
    for(int i = 0; i < 400 && !complete; i++)
    {
      img.fill(Qt::green);
      QPainter p{&img};
      complete = Clips::paintFirstImage(p, painters, video, {0., 0., 64., 48.}).value();
      QThread::msleep(10);
    }
    REQUIRE(complete);
    const auto gray = qGray(img.pixel(32, 24));
    CHECK(gray > 0x58);
    CHECK(gray < 0xa0);

    // In a strip only the first one skips it: the others are true to their dates.
    QImage strip{1280, 48, QImage::Format_RGB32};
    complete = false;
    for(int i = 0; i < 400 && !complete; i++)
    {
      strip.fill(Qt::green);
      QPainter p{&strip};
      const QRectF r{0., 0., 1280., 48.};
      complete = Clips::paintThumbnail(
          p, painters, video, r, r, TimeVal::fromMsecs(4000).impl / 1280., Qt::white);
      QThread::msleep(10);
    }
    REQUIRE(complete);
    CHECK(qGray(strip.pixel(32, 24)) == gray);
    for(int x : {96, 160, 224})
      CHECK(qGray(strip.pixel(x, 24)) < 8);
    for(int x : {352, 736, 1248})
      CHECK(qGray(strip.pixel(x, 24)) == gray);
  });

  const auto of = [](QRgb c) {
    QImage img{16, 16, QImage::Format_RGB888};
    img.fill(c);
    return img;
  };
  CHECK(Gfx::isBlack({}));
  CHECK(Gfx::isBlack(of(qRgb(8, 8, 8))));
  CHECK(!Gfx::isBlack(of(qRgb(60, 60, 60))));
  CHECK(Gfx::lightened(of(qRgb(200, 180, 160))) == of(qRgb(200, 180, 160)));
  CHECK(Gfx::lightened(of(qRgb(0, 0, 0))) == of(qRgb(0, 0, 0)));
  CHECK(Gfx::lightened({}).isNull());
}

TEST_CASE("The preview of a clip that ended is empty", "[gfx][clips][preview]")
{
  with_document([](Fixture& f) {
    // It has its own thread, which says that nothing plays.
    if(auto engine = std::exchange(
           f.doc.context().app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio,
           {}))
      engine->stop();
    auto& track = add_track(f);
    auto& clip = colored(f, track, "1., 0., 0., 1.");
    place(f, clip, [](auto& p) { p.settings.length = TimeVal::fromMsecs(200); });
    f.add_window();
    f.to_window(of_type(track.outlets(), PortType::Texture));
    f.start();
    const auto status = Audio::execution_status.exchange(ossia::transport_status::playing);

    auto& outlet = static_cast<Gfx::TextureOutlet&>(
        of_type(score::test::played_by(clip.clip().content()).front()->outlets(), PortType::Texture));
    f.play->sync();
    Gfx::TexturePreview preview;
    preview.attach(&f.gfx.context, outlet.graphicsPort(), QSize{32, 32});
    const auto shown = [&] {
      for(int i = 0; i < 3; i++)
      {
        (void)f.image();
        (void)preview.image();
      }
      return preview.image();
    };
    CHECK(!shown().isNull());

    // It stays in a pause
    Audio::execution_status = ossia::transport_status::stopped;
    for(int i = 0; i < 20; i++)
    {
      f.gfx.exec.startTick({});
      f.gfx.exec.endTick({});
    }
    f.gfx.context.renderFrames(2);
    CHECK(!preview.image().isNull());

    Audio::execution_status = ossia::transport_status::playing;
    f.ticks(played(f, 0.3));
    CHECK(!f.image().valid());
    CHECK(shown().isNull());

    Audio::execution_status = status;
  });
}

TEST_CASE("What is dropped in a patch has the name of its file", "[gfx][nodal][drop]")
{
  const auto still = wide_image();
  const auto stripes = QDir::temp().filePath("score-clip-pictures/stripes.fs");
  {
    QFile f{stripes};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(shader("1., 1., 1., 1.").toUtf8());
  }
  with_document([&](Fixture& f) {
    auto& patch = f.add("f5678806-c431-45c5-ae3a-fae5183380fb");
    REQUIRE(patch.asHost());
    const auto& ctx
        = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc)
              ->context();
    const auto layer
        = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(patch);
    REQUIRE(layer);
    QGraphicsScene scene;
    QGraphicsRectItem root;
    scene.addItem(&root);
    const auto view = layer->makeLayerView(patch, ctx, &root);
    const std::unique_ptr<Process::LayerPresenter> presenter{
        layer->makeLayerPresenter(patch, view, ctx, nullptr)};
    presenter->setWidth(500., 500.);
    presenter->setHeight(300.);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(stripes), QUrl::fromLocalFile(still)});
    view->dropReceived({50., 50.}, mime);
    std::vector<QString> names;
    for(const auto& child : patch.asHost()->childProcesses())
      if(!child.madeByParent())
        names.push_back(child.metadata().getName());
    std::ranges::sort(names);
    CHECK(names == std::vector<QString>{"still", "stripes"});
  });
}
