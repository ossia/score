// The sound files score has loaded are shared (AudioFileManager): asking for
// the same path again gives the same file. A recording can write a new take
// to a path that was already loaded: the next request for it loads the new
// content, and invalidate() forgets a path at once.

#include <Media/AudioProbeCache.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/WavMetadata.hpp>

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <array>

namespace
{
void u32(QByteArray& o, quint32 v)
{
  for(int i = 0; i < 4; i++)
    o.append(char((v >> (8 * i)) & 0xff));
}
void u16(QByteArray& o, quint16 v)
{
  for(int i = 0; i < 2; i++)
    o.append(char((v >> (8 * i)) & 0xff));
}

//! 16-bit mono silence, or a signed impulse with ACID loop / one-shot intent.
void write_wav(const QString& path, int frames, int impulse = 0)
{
  const quint32 data_size = quint32(frames * 2);
  QByteArray out;
  out.append("RIFF");
  u32(out, 36 + data_size + (impulse ? 32 : 0));
  out.append("WAVE");
  out.append("fmt ");
  u32(out, 16);
  u16(out, 1);
  u16(out, 1);
  u32(out, 44100);
  u32(out, 44100 * 2);
  u16(out, 2);
  u16(out, 16);
  if(impulse)
  {
    out.append("acid");
    u32(out, 24);
    u32(out, impulse < 0 ? 1 : 0);
    out.append(QByteArray(20, 0));
  }
  out.append("data");
  u32(out, data_size);
  u16(out, quint16(impulse));
  out.append(QByteArray(data_size - 2, '\0'));
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  REQUIRE(f.write(out) == out.size());
}
}

TEST_CASE("A batch import reuses every WAV probe on subsequent passes", "[media][cache]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  std::array<std::shared_ptr<const Media::WavMetadata>, 128> metadata;
  for(int pass = 0; pass < 3; ++pass)
  {
    for(std::size_t i = 0; i < metadata.size(); ++i)
    {
      CAPTURE(pass, i);
      const auto path = dir.filePath(QString::number(int(i)) + ".wav");
      if(pass == 0)
        write_wav(path, 1000, 8192);
      const auto probe = Media::probe(path);
      REQUIRE(probe);
      REQUIRE(probe->wav);
      // Each backend read creates a distinct owner, even for identical bytes.
      if(pass == 0)
        metadata[i] = probe->wav;
      else
        REQUIRE(probe->wav == metadata[i]);
    }
  }
}

TEST_CASE("A sound file rewritten on disk is loaded again", "[media][cache]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("take.wav");
    auto& mgr = Media::AudioFileManager::instance();

    write_wav(path, 1000);
    auto a = mgr.get(path, -1);
    REQUIRE(a);
    CHECK(a->samples() == 1000);
    CHECK(mgr.get(path, -1) == a);

    // A new take recorded to the same path
    write_wav(path, 3000);
    {
      QFile f{path};
      REQUIRE(f.open(QIODevice::ReadWrite));
      REQUIRE(f.setFileTime(
          QDateTime::currentDateTime().addSecs(5), QFileDevice::FileModificationTime));
    }
    auto b = mgr.get(path, -1);
    REQUIRE(b);
    CHECK(b != a);
    CHECK(b->samples() == 3000);
    // What was given out keeps what it had
    CHECK(a->samples() == 1000);
    CHECK(mgr.get(path, -1) == b);

    // Forgotten on request
    REQUIRE(Media::probe(path));
    REQUIRE(Media::AudioDecoder::find_info(path));
    mgr.invalidate(path);
    CHECK_FALSE(Media::AudioDecoder::find_info(path));
    auto c = mgr.get(path, -1);
    REQUIRE(c);
    CHECK(c != b);
    CHECK(c->samples() == 3000);
  });
}

#ifndef _WIN32
TEST_CASE("Retargeting a WAV symlink changes both PCM and loop intent", "[media][cache]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto a = dir.filePath("a.wav");
    const auto b = dir.filePath("b.wav");
    const auto link = dir.filePath("current.wav");
    write_wav(a, 44100, 8192);
    write_wav(b, 44100, -8192);
    const auto time = QDateTime::fromSecsSinceEpoch(1700000000);
    for(const auto& path : {a, b})
    {
      QFile file{path};
      REQUIRE(file.open(QIODevice::ReadWrite));
      REQUIRE(file.setFileTime(time, QFileDevice::FileModificationTime));
    }
    REQUIRE(QFileInfo{a}.size() == QFileInfo{b}.size());
    REQUIRE(QFileInfo{a}.lastModified() == QFileInfo{b}.lastModified());

    auto& mgr = Media::AudioFileManager::instance();
    const auto check = [&](bool loop, float sample) {
      const auto info = Media::probe(link);
      REQUIRE(info);
      REQUIRE(info->wav);
      CHECK(info->wav->loop == loop);
      auto file = mgr.get(link, -1);
      REQUIRE(file);
      const auto pcm = file->getAudioArray();
      REQUIRE(pcm.size() == 1);
      REQUIRE_FALSE(pcm.front().empty());
      CHECK(pcm.front().front() == sample);
      return file;
    };
    REQUIRE(QFile::link(a, link));
    const auto first = check(true, 0.25f);
    REQUIRE(QFile::remove(link));
    REQUIRE(QFile::link(b, link));
    const auto second = check(false, -0.25f);
    CHECK(first != second);
    CHECK(mgr.get(link, -1) == second);

    const auto direct = mgr.get(b, -1);
    REQUIRE(Media::probe(b));
    mgr.invalidate(b);
    CHECK_FALSE(Media::AudioDecoder::find_info(link));
    CHECK_FALSE(Media::AudioDecoder::find_info(b));
    CHECK(mgr.get(link, -1) != second);
    const auto reloaded = mgr.get(b, -1);
    CHECK(reloaded != direct);
    mgr.invalidate(link);
    CHECK_FALSE(Media::AudioDecoder::find_info(b));
    const auto again = mgr.get(b, -1);
    CHECK(again != reloaded);
    REQUIRE(Media::probe(b));
    mgr.release(link);
    CHECK_FALSE(Media::AudioDecoder::find_info(b));
    CHECK(mgr.get(b, -1) != again);
    mgr.invalidate(b);
  });
}
#endif

TEST_CASE("Late metadata cannot repopulate an invalidated generation", "[media][cache]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("take.wav");
    write_wav(path, 1000);
    const Media::detail::ProbeRead pending{QFileInfo{path}};
    const auto old = Media::probe(path);
    REQUIRE(old);
    Media::AudioFileManager::instance().invalidate(path);
    pending.publish(*old);
    CHECK_FALSE(Media::AudioDecoder::find_info(path));

    // A second probe can finish first. Its metadata must remain cached even
    // when the slower reader saw exactly the same file generation.
    const Media::detail::ProbeRead slower{QFileInfo{path}};
    const auto faster = Media::probe(path);
    REQUIRE(faster);
    REQUIRE(faster->wav != old->wav);
    slower.publish(*old);
    const auto retained = Media::AudioDecoder::find_info(path);
    REQUIRE(retained);
    CHECK(retained->wav == faster->wav);

    const Media::detail::ProbeRead delayed{QFileInfo{path}};
    write_wav(path, 2000);
    delayed.publish(*old);
    CHECK_FALSE(Media::AudioDecoder::find_info(path));
    const auto current = Media::probe(path);
    REQUIRE(current);
    const auto cached = Media::AudioDecoder::find_info(path);
    REQUIRE(cached);
    CHECK(cached->fileLength == 2000);
  });
}
