// Gfx/Video and Gfx/Text process models.
//
// Both are "leaf" processes — no shader to edit — so what matters is the
// property commands a live edit drives (the clip, the
// scale/playback/tonemap/output-format enums, the tempo overrides), each of
// which is an undoable PROPERTY_COMMAND_T, and what the model does with a file
// that is missing or is not decodable.
//
// FINDING pinned here (see "Text process control surface" below):
// Gfx::Text::ProcessExecutorComponent walks `element.inlets()[i]` for a
// hard-coded i in [0, 8) and dereferences the qobject_cast result without a
// null check, while Gfx::Text::Model has no version-upgrade path in its JSON
// writer (unlike Gfx::Images::Model, which explicitly appends the ports newer
// versions added). A document saved by a build whose Text process had fewer
// than 8 inlets therefore reads out of bounds and null-derefs the moment it is
// executed. The test below cannot construct that document through the public
// API, so it pins the invariant the executor silently depends on instead.

#include "GfxProcessDoc.hpp"

#include <Gfx/Graph/Scale.hpp>
#include <Gfx/Text/Process.hpp>
#include <Gfx/Video/Process.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExternalFiles.hpp>

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>

#include <QDateTime>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTcpServer>

#include <catch2/catch_test_macros.hpp>

#if defined(__linux__)
#include <sys/inotify.h>
#include <unistd.h>
#endif

using namespace score::test;
using namespace score::test::gfxproc;

namespace
{
constexpr auto UUID_VIDEO = "32dc5341-7748-4c31-a226-82e6bd685744";
constexpr auto UUID_TEXT = "88bd9718-2a36-42ba-8eab-da5f84e3978e";

/// A short H.264 clip. Prefers the one the media wrapper provisions
/// (SCORE_TEST_MEDIA_DIR), else makes one with ffmpeg, else returns {} and the
/// caller SKIPs — a clip is genuinely optional on a build host.
QString test_clip()
{
  // A clip that EXISTS is not a clip that DECODES.
  //
  // `ffmpeg -y` creates its output before it encodes anything, so a run whose
  // ffmpeg died -- a full disk, say -- leaves a zero-byte clip.mp4 behind. That
  // run returns {} and SKIPs correctly, but every later run in the same scratch
  // dir passes the existence check below and hands the stub to the decoder, on
  // every backend: ffprobe says "moov atom not found", makeDecoder() returns
  // null, and the case fails.
  //
  // So: size-check what we hand back, and never leave a non-clip behind.
  const auto usable = [](const QString& path) {
    const QFileInfo fi{path};
    return fi.isFile() && fi.size() > 1024;
  };

  if(const auto d = qEnvironmentVariable("SCORE_TEST_MEDIA_DIR"); !d.isEmpty())
  {
    const QString p = d + QStringLiteral("/h264.mp4");
    if(usable(p))
      return p;
  }

  const QString dir = scratch_dir("video");
  const QString out = dir + QStringLiteral("/clip.mp4");
  if(usable(out))
    return out;
  QFile::remove(out);

  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if(ffmpeg.isEmpty())
    return {};

  QProcess p;
  p.start(
      ffmpeg,
      {"-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
       "testsrc=size=160x120:rate=25:duration=1", "-pix_fmt", "yuv420p", "-c:v",
       "libx264", "-preset", "ultrafast", out});
  if(!p.waitForFinished(60000) || p.exitCode() != 0 || !usable(out))
  {
    QFile::remove(out);
    return {};
  }
  return out;
}

/// An .mp4 whose bytes are not a video stream.
QString bogus_clip()
{
  const QString dir = scratch_dir("video");
  const QString out = dir + QStringLiteral("/bogus.mp4");
  QFile f{out};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(QByteArray(4096, 'Z'));
  f.close();
  return out;
}
}

TEST_CASE("Changing the video clip is undoable", "[gfx][video][command][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    const QString first = bogus_clip();
    auto* proc = add_process(ctx, *doc, UUID_VIDEO, first);
    REQUIRE(proc != nullptr);
    auto& m = static_cast<Gfx::Video::Model&>(*proc);

    CHECK(m.path() == first);
    CHECK(m.outlets().size() == 1);

    const QString second = first + QStringLiteral(".other.mp4");
    score::CommandStack& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Gfx::ChangeVideo{m, second});

    CHECK(m.path() == second);
    REQUIRE(stack.canUndo());
    stack.undo();
    CHECK(m.path() == first);
    REQUIRE(stack.canRedo());
    stack.redo();
    CHECK(m.path() == second);
  });
}

TEST_CASE("A missing or undecodable clip never yields a decoder", "[gfx][video][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* proc = add_process(
        ctx, *doc, UUID_VIDEO, scratch_dir("video") + QStringLiteral("/nope.mp4"));
    REQUIRE(proc != nullptr);
    auto& m = static_cast<Gfx::Video::Model&>(*proc);

    // makeDecoder() is what the executor calls; it must swallow libav's failure
    // rather than throw into the execution thread.
    CHECK(m.makeDecoder() == nullptr);
    CHECK_FALSE(m.absolutePath().isEmpty());

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Gfx::ChangeVideo{m, bogus_clip()});
    CHECK(m.makeDecoder() == nullptr);
  });
}

TEST_CASE("Loading a real clip picks up its duration", "[gfx][video][gui]")
{
  const QString clip = test_clip();
  if(clip.isEmpty())
    SKIP("no test clip: neither SCORE_TEST_MEDIA_DIR nor ffmpeg is available");

  run_in_gui_app([clip](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* proc = add_process(ctx, *doc, UUID_VIDEO, clip);
    REQUIRE(proc != nullptr);
    auto& m = static_cast<Gfx::Video::Model&>(*proc);

    // setPath() probes the file (Gfx::Video::guessVideoProps) and pushes the
    // stream duration into the process' loop duration. A 1s clip must not
    // leave the default duration behind.
    CHECK(m.loopDuration().impl > 0);
    CHECK(m.loops());
    CHECK(m.makeDecoder() != nullptr);

    // Switching to a file that is not decodable must not resurrect a decoder.
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Gfx::ChangeVideo{m, bogus_clip()});
    CHECK(m.makeDecoder() == nullptr);

    doc->commandStack().undo();
    CHECK(m.path() == clip);
    CHECK(m.makeDecoder() != nullptr);
  });
}

namespace
{
//! Raw video libav reads without any encoder: every rate has the same size.
QByteArray y4m(int frames, int rate = 25)
{
  QByteArray out{"YUV4MPEG2 W16 H16 F"};
  out.append(QByteArray::number(rate)).append(":1 Ip A1:1 C420jpeg\n");
  for(int i = 0; i < frames; i++)
    out.append("FRAME\n").append(QByteArray(16 * 16 * 3 / 2, char(16 + i)));
  return out;
}

void write(const QString& path, const QByteArray& content)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(content) == content.size());
}

void setModified(const QString& path, const QDateTime& date)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadWrite));
  REQUIRE(f.setFileTime(date, QFileDevice::FileModificationTime));
}

//! The loop length a process made on this file gets; without its view, which
//! reads thumbnails.
double loopOf(score::Document& doc, const QString& path)
{
  const Gfx::Video::Model proc{
      TimeVal::fromMsecs(777), path, Id<Process::ProcessModel>{1234},
      &base_interval(doc)};
  return proc.loopDuration().msec();
}

const Gfx::Video::Model& videoOf(score::Document& doc)
{
  for(auto& p : base_interval(doc).processes)
    if(auto video = qobject_cast<Gfx::Video::Model*>(&p))
      return *video;
  FAIL("no video in the document");
  throw;
}
}

TEST_CASE("The loop length a person set survives loading and undo", "[gfx][video][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);
    const QString dir = scratch_dir("video-loop");
    const QString clip = dir + "/two.y4m", other = dir + "/three.y4m";
    write(clip, y4m(50));
    write(other, y4m(75));

    auto* proc = add_process(ctx, *doc, UUID_VIDEO, clip);
    REQUIRE(proc != nullptr);
    auto& m = static_cast<Gfx::Video::Model&>(*proc);
    CHECK(m.loopDuration().msec() == 2000.);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Process::SetLoopDuration{m, TimeVal::fromMsecs(500)});

    SECTION("Undo and redo of another file")
    {
      disp.submit(new Gfx::ChangeVideo{m, other});
      CHECK(m.loopDuration().msec() == 3000.);
      doc->commandStack().undo();
      CHECK(m.path() == clip);
      CHECK(m.loopDuration().msec() == 500.);
      doc->commandStack().redo();
      CHECK(m.path() == other);
      CHECK(m.loopDuration().msec() == 3000.);
    }

    SECTION("The same file in another place")
    {
      Process::ExternalFileMap map{[&](const Process::ExternalFileRef& ref) {
        CHECK(ref.path == clip);
        CHECK(ref.kind == score::FileKind::Video);
        return other;
      }};
      m.mapExternalFiles(map);
      const auto commands = map.takeCommands();
      REQUIRE(commands.size() == 1);
      disp.submit(commands[0]);
      CHECK(m.path() == other);
      CHECK(m.loopDuration().msec() == 500.);
      doc->commandStack().undo();
      CHECK(m.path() == clip);
      CHECK(m.loopDuration().msec() == 500.);
    }

    SECTION("Undo of a removal")
    {
      auto& itv = base_interval(*doc);
      disp.submit(new Scenario::Command::RemoveProcessFromInterval{itv, m.id()});
      doc->commandStack().undo();
      CHECK(videoOf(*doc).path() == clip);
      CHECK(videoOf(*doc).loopDuration().msec() == 500.);
    }

    SECTION("Saved and loaded")
    {
      const QString path = dir + "/saved.score";
      QFile::remove(path);
      REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));
      // What was chosen stays, also when the file is another one since
      write(clip, y4m(100));
      auto* loaded = ctx.docManager.loadFile(ctx, path);
      REQUIRE(loaded != nullptr);
      CHECK(videoOf(*loaded).path().endsWith("two.y4m"));
      CHECK(videoOf(*loaded).loopDuration().msec() == 500.);
    }

    SECTION("Saved before the loop length was")
    {
      const QString path = dir + "/old.score";
      QFile::remove(path);
      REQUIRE(ctx.docManager.saveDocumentAs(*doc, path));
      QByteArray json;
      {
        QFile f{path};
        REQUIRE(f.open(QIODevice::ReadOnly));
        json = f.readAll();
      }
      REQUIRE(json.contains("\"LoopDuration\""));
      write(path, json.replace("\"LoopDuration\"", "\"NotThereYet\""));
      auto* loaded = ctx.docManager.loadFile(ctx, path);
      REQUIRE(loaded != nullptr);
      CHECK(videoOf(*loaded).loopDuration().msec() == 2000.);
    }
  });
}

TEST_CASE("The interface does not wait for a video stream", "[gfx][video][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    // A server nobody answers from: whoever connects waits.
    QTcpServer server;
    REQUIRE(server.listen(QHostAddress::LocalHost));
    const auto url
        = QStringLiteral("tcp://127.0.0.1:%1?timeout=3000000").arg(server.serverPort());

    CHECK(loopOf(*doc, url) == 777.);
    CHECK_FALSE(server.waitForNewConnection(200));
  });
}

TEST_CASE("The length of a video follows what its path leads to", "[gfx][video][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);
    const QString dir = scratch_dir("video-cache");
    const auto date = QDateTime::currentDateTime().addSecs(-60);
    const auto put = [&](const QString& name, const QByteArray& content) {
      const QString path = dir + "/" + name;
      write(path, content);
      setModified(path, date);
      return path;
    };

#if !defined(_WIN32)
    // Another file of the same size and date behind the same link
    const QString slow = put("slow.y4m", y4m(50, 25)), fast = put("fast.y4m", y4m(50, 50));
    REQUIRE(QFileInfo{slow}.size() == QFileInfo{fast}.size());
    const QString link = dir + "/link.y4m";
    QFile::remove(link);
    REQUIRE(QFile::link(slow, link));
    CHECK(loopOf(*doc, link) == 2000.);
    REQUIRE(QFile::remove(link));
    REQUIRE(QFile::link(fast, link));
    CHECK(loopOf(*doc, link) == 1000.);
#endif

    // A playlist does not change with its files
    put("part.y4m", y4m(50));
    const QString list
        = put("list.ffconcat", "ffconcat version 1.0\nfile part.y4m\nfile part.y4m\n");
    const auto before = loopOf(*doc, list);
    if(before == 777.)
      SKIP("this libav does not read playlists");
    CHECK(before == 4000.);
    put("part.y4m", y4m(100));
    CHECK(loopOf(*doc, list) == 8000.);
  });
}

#if defined(__linux__)
TEST_CASE("A video which did not change is not opened again", "[gfx][video][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);
    const QString dir = scratch_dir("video-reopened");

    const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    REQUIRE(fd >= 0);
    const auto closed = qScopeGuard([&] { ::close(fd); });
    const auto watch = [&](const QString& path) {
      REQUIRE(inotify_add_watch(fd, path.toUtf8().constData(), IN_OPEN) >= 0);
    };
    const auto opened = [&] {
      alignas(inotify_event) char events[4096];
      bool any = false;
      while(::read(fd, events, sizeof(events)) > 0)
        any = true;
      return any;
    };

    const QString clip = dir + "/clip.y4m";
    write(clip, y4m(50));
    watch(clip);
    CHECK(loopOf(*doc, clip) == 2000.);
    CHECK(opened());
    CHECK(loopOf(*doc, clip) == 2000.);
    CHECK_FALSE(opened());

    write(clip, y4m(75));
    opened();
    CHECK(loopOf(*doc, clip) == 3000.);
    CHECK(opened());

    // As many files as are kept: one that changes takes no other's place, and
    // one more takes the place of the one that was not used for longest.
    const auto file = [&](int i) -> QString { return dir + QStringLiteral("/%1.y4m").arg(i); };
    for(int i = 0; i < 256; i++)
    {
      write(file(i), y4m(25));
      CHECK(loopOf(*doc, file(i)) == 1000.);
    }
    write(file(255), y4m(50));
    CHECK(loopOf(*doc, file(255)) == 2000.);
    watch(file(0));
    watch(file(1));
    opened();
    CHECK(loopOf(*doc, file(0)) == 1000.);
    CHECK_FALSE(opened());

    write(file(256), y4m(25));
    CHECK(loopOf(*doc, file(256)) == 1000.);
    CHECK(loopOf(*doc, file(0)) == 1000.);
    CHECK_FALSE(opened());
    CHECK(loopOf(*doc, file(1)) == 1000.);
    CHECK(opened());
  });
}
#endif

TEST_CASE("Every video playback property is undoable", "[gfx][video][command][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* proc = add_process(ctx, *doc, UUID_VIDEO, bogus_clip());
    REQUIRE(proc != nullptr);
    auto& m = static_cast<Gfx::Video::Model&>(*proc);

    score::CommandStack& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};

    const auto scale0 = m.scaleMode();
    const auto play0 = m.playbackMode();
    const auto tempo0 = m.nativeTempo();
    const auto ignore0 = m.ignoreTempo();

    disp.submit(new Gfx::ChangeVideoScaleMode{m, score::gfx::ScaleMode::Stretch});
    disp.submit(new Gfx::ChangePlaybackMode{m, score::gfx::PlaybackMode::FrameQueue});
    disp.submit(new Gfx::ChangeTempo{m, tempo0 + 37.5});
    disp.submit(new Gfx::ChangeIgnoreTempo{m, !ignore0});

    CHECK(m.scaleMode() == score::gfx::ScaleMode::Stretch);
    CHECK(m.playbackMode() == score::gfx::PlaybackMode::FrameQueue);
    CHECK(m.nativeTempo() == tempo0 + 37.5);
    CHECK(m.ignoreTempo() == !ignore0);

    stack.undo();
    stack.undo();
    stack.undo();
    stack.undo();

    CHECK(m.scaleMode() == scale0);
    CHECK(m.playbackMode() == play0);
    CHECK(m.nativeTempo() == tempo0);
    CHECK(m.ignoreTempo() == ignore0);

    stack.redo();
    stack.redo();
    stack.redo();
    stack.redo();

    CHECK(m.scaleMode() == score::gfx::ScaleMode::Stretch);
    CHECK(m.playbackMode() == score::gfx::PlaybackMode::FrameQueue);
    CHECK(m.ignoreTempo() == !ignore0);
  });
}

TEST_CASE("Text process control surface", "[gfx][text][gui]")
{
  // Gfx::Text::ProcessExecutorComponent indexes inlets()[0..7] unconditionally
  // and calls value() on the qobject_cast result. This pins the two invariants
  // it depends on. If a future edit adds, removes or reorders a Text inlet
  // without touching the executor, this test goes red instead of the
  // application crashing on play.
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* proc = add_process(ctx, *doc, UUID_TEXT);
    REQUIRE(proc != nullptr);

    REQUIRE(proc->inlets().size() == 8);
    for(std::size_t i = 0; i < 8; i++)
      CHECK(qobject_cast<Process::ControlInlet*>(proc->inlets()[i]) != nullptr);

    CHECK(inlet_names(*proc)
          == std::vector<QString>{
              "Text", "Font", "Point size", "Opacity", "Position", "Scale X", "Scale Y",
              "Color"});
    CHECK(proc->outlets().size() == 1);
  });
}

TEST_CASE("Text process survives a save / reload round trip", "[gfx][text][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* proc = add_process(ctx, *doc, UUID_TEXT);
    REQUIRE(proc != nullptr);
    const auto names = inlet_names(*proc);

    score::Document* reloaded = reload_via_bytes(ctx, *doc);
    REQUIRE(reloaded != nullptr);

    Process::ProcessModel* back{};
    for(auto& p : base_interval(*reloaded).processes)
      if(p.concreteKey()
         == UuidKey<Process::ProcessModel>::fromString(QString::fromUtf8(UUID_TEXT)))
        back = &p;

    REQUIRE(back != nullptr);
    // The executor's hard-coded 8 must hold after deserialization too — this is
    // the path a document from an older build takes.
    CHECK(back->inlets().size() == 8);
    CHECK(inlet_names(*back) == names);
  });
}
