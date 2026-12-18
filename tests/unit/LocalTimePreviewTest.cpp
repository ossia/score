#include <Library/Preview/TimeMedia.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
void saveTimeMedia(const QString& path, const QByteArray& bytes)
{
  QFile file{path};
  REQUIRE(file.open(QIODevice::WriteOnly));
  REQUIRE(file.write(bytes) == bytes.size());
}

QByteArray twoTrackMidi()
{
  // Track 0 changes from 120 to 240 bpm after a quarter. Track 1 plays
  // middle C, then C5, each for a quarter, using running status and zero
  // velocity note-offs. The first note must take 2/3 of the timeline.
  return QByteArray::fromHex(
      "4d546864 00000006 0001 0002 0060"
      "4d54726b 00000012 00ff510307a120 60ff510303d090 60ff2f00"
      "4d54726b 00000011 00903c64 603c00 004864 604800 00ff2f00");
}

int firstNoteRow(const QImage& roll, int x)
{
  for(int y = 0; y < roll.height(); ++y)
    if(roll.pixel(x, y) != roll.pixel(0, 0))
      return y;
  return -1;
}
}

TEST_CASE("Local MIDI preview follows conductor tempo and note pitches", "[library][preview][midi]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("song.mid");
  saveTimeMedia(path, twoTrackMidi());
  const auto r = Library::Preview::inspectMidi(path, {});
  CAPTURE(r.blocker.toStdString(), r.description.toStdString());
  REQUIRE(r.blocker.isEmpty());
  REQUIRE(r.description.contains("2 track"));
  REQUIRE(r.description.contains("0.750 s"));
  REQUIRE(r.description.contains("2 note"));
  REQUIRE_FALSE(r.image.isNull());
  const int start = firstNoteRow(r.image, r.image.width() / 4);
  const int middle = firstNoteRow(r.image, r.image.width() * 3 / 5);
  const int end = firstNoteRow(r.image, r.image.width() * 4 / 5);
  REQUIRE(end >= 0);
  REQUIRE(end < start);
  REQUIRE(middle == start);
  REQUIRE(r.excerpt.isEmpty());
}

TEST_CASE("Local MIDI preview supports SMPTE timing without inventing notes", "[library][preview][midi]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("clock.mid");
  // 25 frames/s, 40 ticks/frame; End Of Track after 1000 ticks.
  saveTimeMedia(path, QByteArray::fromHex(
      "4d546864 00000006 0000 0001 e728 4d54726b 00000005 8768ff2f00"));
  const auto r = Library::Preview::inspectMidi(path, {});
  REQUIRE(r.description.contains("1.000 s"));
  REQUIRE(r.image.isNull());
  REQUIRE_FALSE(r.blocker.isEmpty());
}

TEST_CASE("Local MIDI preview rejects malformed, oversized and cancelled input", "[library][preview][midi]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("input.mid");
  std::stop_source stop;
  SECTION("truncated track") { saveTimeMedia(path, twoTrackMidi().chopped(1)); }
  SECTION("invalid running status")
  {
    saveTimeMedia(path, QByteArray::fromHex(
        "4d546864 00000006 0000 0001 0060 4d54726b 00000007 003c01 00ff2f00"));
  }
  SECTION("invalid variable length delta")
  {
    saveTimeMedia(path, QByteArray::fromHex(
        "4d546864 00000006 0000 0001 0060 4d54726b 00000008 ffffffff00ff2f00"));
  }
  SECTION("expanded event count")
  {
    // Running-status program changes: small file, more than 131072 events.
    QByteArray track = QByteArray::fromHex("00c001");
    track += QByteArray::fromHex("0001").repeated(131072);
    track += QByteArray::fromHex("00ff2f00");
    REQUIRE(track.size() == 0x40007);
    saveTimeMedia(path, QByteArray::fromHex(
        "4d546864 00000006 0000 0001 0060 4d54726b 00040007") + track);
  }
  SECTION("file size")
  {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.resize(4 * 1024 * 1024 + 1));
  }
  SECTION("cancelled valid file")
  {
    saveTimeMedia(path, twoTrackMidi());
    stop.request_stop();
  }
  const auto r = Library::Preview::inspectMidi(path, stop.get_token());
  REQUIRE_FALSE(r.blocker.isEmpty());
  REQUIRE(r.image.isNull());
}

TEST_CASE("Local video preview cannot open a playlist or a network URL", "[library][preview][video]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  for(const auto& suffix : {"m3u8", "mp4", "mkv", "avi"})
  {
    const auto path = dir.filePath(QString("playlist.%1").arg(suffix));
    saveTimeMedia(path, "#EXTM3U\n#EXTINF:1,\nhttps://example.invalid/child.mp4\n");
    const auto r = Library::Preview::inspectVideo(path, true, {});
    REQUIRE_FALSE(r.blocker.isEmpty());
    REQUIRE(r.image.isNull());
    REQUIRE(r.excerpt.isEmpty());
  }
  REQUIRE_FALSE(Library::Preview::inspectVideo("https://example.invalid/source.mp4", false, {}).blocker.isEmpty());
}

TEST_CASE("Local video preview decodes real pixels, and only excerpts on request", "[library][preview][video]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("ramp.y4m");
  // A real YUV4MPEG2 stream: no external ffmpeg program, encoder, or fixture.
  QByteArray bytes{"YUV4MPEG2 W16 H16 F4:1 Ip A1:1 C420jpeg\n"};
  for(int i = 0; i < 12; ++i)
    bytes += "FRAME\n" + QByteArray(16 * 16, char(16 + 16 * i)) + QByteArray(2 * 8 * 8, char(128));
  saveTimeMedia(path, bytes);
  std::stop_source stop;
  stop.request_stop();
  REQUIRE_FALSE(Library::Preview::inspectVideo(path, true, stop.get_token()).blocker.isEmpty());
  const auto poster = Library::Preview::inspectVideo(path, false, {});
  CAPTURE(poster.blocker.toStdString(), poster.description.toStdString());
  REQUIRE(poster.excerpt.isEmpty());
#if SCORE_DISCOVER_FFMPEG
  REQUIRE(poster.blocker.isEmpty());
  REQUIRE(poster.description.contains("16 × 16"));
  REQUIRE(poster.image.size() == QSize(16, 16));
  const auto clip = Library::Preview::inspectVideo(path, true, {});
  CAPTURE(clip.blocker.toStdString());
  REQUIRE(clip.blocker.isEmpty());
  REQUIRE(clip.excerpt.size() == 8);
  REQUIRE(clip.excerpt.front() == poster.image);
  for(qsizetype i = 1; i < clip.excerpt.size(); ++i)
    REQUIRE(qRed(clip.excerpt[i].pixel(8, 8)) > qRed(clip.excerpt[i - 1].pixel(8, 8)));
#else
  REQUIRE(poster.image.isNull());
  REQUIRE_FALSE(poster.blocker.isEmpty());
#endif
}

TEST_CASE("Local video preview rejects excessive frame dimensions", "[library][preview][video]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("large.y4m");
  saveTimeMedia(path, "YUV4MPEG2 W4096 H4096 F4:1 Ip A1:1 C420jpeg\nFRAME\n");
  const auto r = Library::Preview::inspectVideo(path, true, {});
  REQUIRE_FALSE(r.blocker.isEmpty());
  REQUIRE(r.image.isNull());
  REQUIRE(r.excerpt.isEmpty());
}
