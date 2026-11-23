// How long the file of a video process plays on the timeline: the length of
// the file, whatever its native tempo, which the frames shown do not follow.
// The file is read again when it changes on disk, never on the GUI thread.

#include <Gfx/Video/Process.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/stat.h>

#include <fcntl.h>
#include <unistd.h>
#endif

namespace
{
//! `frames` 16x16 frames at 25 fps, as YUV4MPEG2: raw video libav reads
//! without any encoder.
QByteArray y4m(int frames)
{
  QByteArray out{"YUV4MPEG2 W16 H16 F25:1 Ip A1:1 C420jpeg\n"};
  for(int i = 0; i < frames; i++)
  {
    out.append("FRAME\n");
    out.append(QByteArray(16 * 16 * 3 / 2, char(16 + i)));
  }
  return out;
}

bool waitFor(auto condition)
{
  QElapsedTimer t;
  t.start();
  while(!condition())
  {
    if(t.elapsed() > 20000)
      return false;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
  }
  return true;
}

//! As a program that writes the file over, some time later
void replaceFile(const QString& path, int frames, int secondsLater)
{
  score::test::write_file(path, y4m(frames));
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadWrite));
  REQUIRE(f.setFileTime(
      QDateTime::currentDateTime().addSecs(secondsLater),
      QFileDevice::FileModificationTime));
}

Gfx::Video::Model* addVideo(score::Document& doc, const QString& path)
{
  return qobject_cast<Gfx::Video::Model*>(
      score::test::add_process(doc, score::test::video_process_uuid, path));
}

void lengthOfFile(const score::GUIApplicationContext& ctx)
{
  QTemporaryDir dir;
  const auto path = dir.filePath("clip.y4m");
  score::test::write_file(path, y4m(50));
  auto doc = score::test::new_document(ctx);
  auto vid = addVideo(*doc, path);
  REQUIRE(vid);
  CHECK(vid->contentDuration().msec() == 2000.);
  vid->setNativeTempo(240.);
  CHECK(vid->contentDuration().msec() == 2000.);
  vid->setNativeTempo(60.);
  CHECK(vid->contentDuration().msec() == 2000.);
  vid->setIgnoreTempo(true);
  CHECK(vid->contentDuration().msec() == 2000.);
}

void changedFile(const score::GUIApplicationContext& ctx)
{
  QTemporaryDir dir;
  const auto path = dir.filePath("clip.y4m");
  score::test::write_file(path, y4m(50));
  auto doc = score::test::new_document(ctx);
  auto vid = addVideo(*doc, path);
  REQUIRE(vid);
  REQUIRE(vid->contentDuration().msec() == 2000.);
  int told = 0;
  QObject::connect(vid, &Process::ProcessModel::contentDurationChanged, vid, [&] { told++; });

  replaceFile(path, 100, 10);
  CHECK(vid->contentDuration().msec() == 2000.);
  CHECK(told == 0);
  REQUIRE(waitFor([&] { return told > 0; }));
  CHECK(vid->contentDuration().msec() == 4000.);
  // The loop is what the user sees and saves: only a new file changes it.
  CHECK(vid->loopDuration().msec() == 2000.);

  const auto other = dir.filePath("other.y4m");
  score::test::write_file(other, y4m(75));
  vid->setPath(other);
  CHECK(vid->contentDuration().msec() == 3000.);
  CHECK(told == 2);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  // A file that takes forever to open: a pipe nobody writes to.
  REQUIRE(QFile::remove(other));
  const auto native = QFile::encodeName(other);
  REQUIRE(::mkfifo(native.constData(), 0600) == 0);
  timespec times[2]{};
  times[0].tv_nsec = UTIME_OMIT;
  times[1].tv_sec = QDateTime::currentSecsSinceEpoch() + 20;
  REQUIRE(::utimensat(AT_FDCWD, native.constData(), times, 0) == 0);
  int fd = -1;
  // Opening it to write works once somebody reads it.
  REQUIRE(waitFor([&] {
    fd = ::open(native.constData(), O_WRONLY | O_NONBLOCK);
    return fd >= 0;
  }));
  CHECK(vid->contentDuration().msec() == 3000.);
  ::close(fd);
  // It is opened several times before it is given up.
  CHECK(waitFor([&] {
    if(const int again = ::open(native.constData(), O_WRONLY | O_NONBLOCK); again >= 0)
      ::close(again);
    return vid->contentDuration() == TimeVal::zero();
  }));
#endif
}

void removedWhileRead(const score::GUIApplicationContext& ctx)
{
  QTemporaryDir dir;
  const auto path = dir.filePath("clip.y4m");
  score::test::write_file(path, y4m(50));
  auto doc = score::test::new_document(ctx);
  for(int i = 1; i <= 3; i++)
  {
    QPointer vid = addVideo(*doc, path);
    REQUIRE(vid);
    replaceFile(path, 50 + i, 10 * i);
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 400 + 100 * i)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
    doc->commandStack().undo();
    CHECK(!vid);
  }
  for(int i = 0; i < 50; i++)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

void loadedAndUndone(const score::GUIApplicationContext& ctx)
{
  QTemporaryDir dir;
  const auto path = dir.filePath("clip.y4m"), other = dir.filePath("other.y4m");
  score::test::write_file(path, y4m(50));
  score::test::write_file(other, y4m(75));
  auto doc = score::test::new_document(ctx);
  auto vid = addVideo(*doc, path);
  REQUIRE(vid);

  CommandDispatcher<> disp{doc->context().commandStack};
  disp.submit(new Gfx::ChangeVideo{*vid, other});
  CHECK(vid->contentDuration().msec() == 3000.);
  doc->commandStack().undo();
  CHECK(waitFor([&] { return vid->contentDuration().msec() == 2000.; }));

  const auto saved = dir.filePath("saved.score");
  REQUIRE(ctx.docManager.saveDocumentAs(*doc, saved));
  auto loaded = ctx.docManager.loadFile(ctx, saved);
  REQUIRE(loaded);
  Gfx::Video::Model* again{};
  for(auto& p : score::test::base_interval(*loaded).processes)
    if(auto v = qobject_cast<Gfx::Video::Model*>(&p))
      again = v;
  REQUIRE(again);
  CHECK(waitFor([&] { return again->contentDuration().msec() == 2000.; }));
}
}

// One application for all: the watcher of files is made once per process.
TEST_CASE("A video plays as long as its file is now", "[integration][gfx][video]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    lengthOfFile(ctx);
    changedFile(ctx);
    removedWhileRead(ctx);
    loadedAndUndone(ctx);
  });
}
