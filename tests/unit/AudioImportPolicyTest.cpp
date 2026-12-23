#include <Media/AiffMetadata.hpp>
#include <Media/Libav.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/PathHints.hpp>
#include <Media/WavMetadata.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <catch2/catch_test_macros.hpp>

namespace
{
QByteArray number(quint32 n, bool big = false)
{
  const auto x = big ? qToBigEndian(n) : qToLittleEndian(n);
  return QByteArray(reinterpret_cast<const char*>(&x), 4);
}

QByteArray part(const char* id, const QByteArray& data, bool big = false)
{
  return QByteArray(id, 4) + number(data.size(), big) + data
         + QByteArray(data.size() % 2, 0);
}

void save(const QString& path, const QByteArray& bytes)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes) == bytes.size());
}

QByteArray wave(int flags, int frames = 8000)
{
  const QByteArray acid
      = flags < 0
            ? QByteArray{}
            : part(
                  "acid",
                  number(flags) + QByteArray(8, 0) + number(2) + number(0x00040004)
                      + number(0x42b40000)); // 90 stored, 120 counted for one second
  return part(
      "RIFF", "WAVE"
                  + part("fmt ", QByteArray::fromHex("01000100401f0000803e000002001000"))
                  + acid + part("data", QByteArray(2 * frames, 0)));
}
}

TEST_CASE("A cached probe keeps its full tags", "[media][import]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = dir.filePath("once.wav");
  save(path, wave(1));
  const auto full = Media::probe(path);
  REQUIRE(full);
  CHECK(full->fileLength == 8000);
  CHECK(full->tempo == 90.);
  const auto cached = Media::AudioDecoder::find_info(path);
  REQUIRE(cached);
  REQUIRE(cached->wav);
  CHECK(cached->wav->loop == false);
  CHECK(full->wav == cached->wav);
  CHECK(full->physicalDuration() == TimeVal::fromMsecs(1000.));
  CHECK(full->timelineDuration(false) == full->physicalDuration());
  CHECK(full->timelineDuration(true) == full->physicalDuration());
}

TEST_CASE("Dot-delimited tempo tokens are not decimal fragments", "[media][import]")
{
  CHECK(Media::estimateTempo("Pad.120bpm.wav") == 120.);
  CHECK(Media::estimateTempo("Pad.127.5bpm.wav") == 127.5);
  CHECK_FALSE(Media::estimateTempo("Pad.1.2.3bpm.wav"));
  CHECK_FALSE(Media::estimateTempo(".5bpm.wav"));
}

TEST_CASE("WAV intent also survives sndfile container detection", "[media][import]")
{
  QTemporaryDir dir;
  // Use an alternate supported suffix to force the non-dr_wav backend.
  for(int flags : {1, 0})
  {
    const auto path = dir.filePath(QString::number(flags) + " pad 140bpm.aiff");
    save(path, wave(flags));
    const auto file = Media::probe(path);
    REQUIRE(file);
    if(!(file->flags & Media::AudioInfo::SndfileCanDecode))
      SKIP("sndfile unavailable");
    REQUIRE(file->musicalMetadata());
    CHECK(file->musicalMetadata()->loop == !flags);
    if(flags)
      CHECK(file->tempo == 90.); // stored native tempo, not the filename or beat count
    else
      CHECK(file->tempo == 120.);
  }
}

namespace
{
QByteArray appleFile(
    int type, int beats, const QByteArray& before = {}, const QByteArray& after = {})
{
  const QByteArray basc = number(1, true) + number(beats, true)
                          + number(0x003c0002, true) + number(0x00070008, true)
                          + number(type << 16, true) + QByteArray(64, 0);
  return part(
      "FORM",
      "AIFF"
          + part(
              "COMM", QByteArray::fromHex("0001000075300010400bfa00000000000000"), true)
          + before + part("basc", basc, true) + after
          + part("SSND", QByteArray(60008, 0), true),
      true);
}
}

TEST_CASE("AIFF collection names cannot override Apple type", "[media][import]")
{
  QTemporaryDir dir;
  REQUIRE(QDir{dir.path()}.mkdir("Drum Loops"));
  for(const int type : {0, 1, 2})
  {
    const auto path
        = dir.filePath(QStringLiteral("Drum Loops/Kit_Loops_%1.aif").arg(type));
    auto bytes = appleFile(type, 0);
    if(!type)
      bytes.replace("basc", "JUNK");
    save(path, bytes);
    const auto tags = Media::AiffMetadata::read(path, 30000, 8000);
    REQUIRE(tags);
    CHECK(tags->loop == (type != 2));
    CHECK_FALSE(tags->tempo);
  }
}

TEST_CASE("AIFF optional data cannot displace loop intent", "[media][import]")
{
  QTemporaryDir dir;
  const auto path = dir.filePath("Pad.120bpm.aiff");
  const auto appl = part("APPL", QByteArray(4194268, 0), true);
  SECTION("An unrelated application chunk leaves the one-shot veto intact")
  {
    save(path, appleFile(2, 8, appl));
    const auto file = Media::probe(path);
    REQUIRE(file);
    REQUIRE(file->aiff);
    CHECK(file->aiff->appleType == 2);
    CHECK(file->aiff->loop == false);
    CHECK_FALSE(file->tempo);
  }
  SECTION("Even a full optional budget leaves room for sustain markers")
  {
    const auto inst = part(
        "INST", QByteArray::fromHex("3c00007f017f0000000100070003000000000000"), true);
    const auto mark = part(
        "MARK", QByteArray::fromHex("0002000700001f4001410003000075300142"), true);
    save(
        path, appleFile(
                  1, 8, appl + part("coll", QByteArray(4 * 1024 * 1024, 0), true),
                  inst + mark));
    const auto file = Media::probe(path);
    REQUIRE(file);
    REQUIRE(file->aiff);
    CHECK(file->tempo == 128.);
    CHECK(file->aiff->loop == true);
    REQUIRE(file->aiff->range);
    CHECK(file->aiff->range->start == 1.);
    CHECK(file->aiff->range->duration == 2.75);
  }
}

TEST_CASE("Apple fallback uses the raw type and unscaled beats", "[media][import]")
{
  QTemporaryDir dir;
  for(int type : {1, 2})
  {
    const auto path = dir.filePath(QString::number(type) + " Pad.120bpm.aif");
    auto bytes = appleFile(type, 8);
    // sndfile repairs the oversized FORM; the mapped reader rejects it.
    bytes.replace(4, 4, number(bytes.size(), true));
    save(path, bytes);
    const auto file = Media::probe(path);
    REQUIRE(file);
    if(!(file->flags & Media::AudioInfo::SndfileCanDecode))
      SKIP("sndfile unavailable");
    REQUIRE_FALSE(file->aiff);
    REQUIRE(file->fallback);
    CHECK(file->fallback->beats == 8);
    CHECK(file->fallback->loop == (type == 1));
    if(type == 1)
      CHECK(file->tempo == 128.);
    else
      CHECK_FALSE(file->tempo);
  }
}

TEST_CASE("Apple beats are not scaled by meter", "[media][import]")
{
  QTemporaryDir dir;
  for(int beats : {8, 80})
  {
    const auto path = dir.filePath(QString::number(beats) + ".aif");
    save(path, appleFile(1, beats));
    const auto file = Media::probe(path);
    REQUIRE(file);
    REQUIRE(file->aiff);
    CHECK(file->aiff->beats == beats);
    if(beats == 8)
      CHECK(file->tempo == 128.);
    else
      CHECK_FALSE(file->tempo); // 1280 rejected; sndfile reports 640
  }
}

TEST_CASE("A probe belongs to the requested name and file generation", "[media][import]")
{
  QTemporaryDir dir;
  const auto path = dir.filePath("source.wav");
  save(path, wave(-1));
#ifndef _WIN32
  for(const int bpm : {120, 140})
  {
    const auto link = dir.filePath(QString::number(bpm) + "bpm.wav");
    REQUIRE(QFile::link(path, link));
    const auto alias = Media::probe(link);
    REQUIRE(alias);
    CHECK(alias->tempo == bpm);
  }
#endif
  const auto original = Media::probe(path);
  REQUIRE(original);
  CHECK_FALSE(original->tempo);
  save(path, wave(0, 8000));
  const auto loop = Media::probe(path);
  REQUIRE(loop);
  REQUIRE(loop->wav);
  CHECK(loop->wav->loop == true);
  save(path, wave(1, 4000));
  const auto shot = Media::probe(path);
  REQUIRE(shot);
  REQUIRE(shot->wav);
  CHECK(shot->wav->loop == false);
  CHECK(shot->fileLength == 4000);
}

TEST_CASE("Scanning a folder releases old metadata allocations", "[media][import]")
{
  QTemporaryDir dir;
  std::weak_ptr<const Media::WavMetadata> first;
  for(int i = 0; i < 512; ++i)
  {
    const auto path = dir.filePath(QString::number(i) + ".wav");
    save(path, wave(0));
    const auto file = Media::probe(path);
    REQUIRE(file);
    REQUIRE(file->wav);
    if(i == 0)
      first = file->wav;
    CHECK(Media::AudioDecoder::find_info(path).has_value());
  }
  CHECK(first.expired());
}

TEST_CASE("Bulk WAV payloads share a bounded retention budget", "[media][import]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto padded
      = part("RIFF", wave(0).mid(8) + part("JUNK", QByteArray(1024 * 1024, 0)));
  std::weak_ptr<const Media::WavMetadata> first;
  for(int i = 0; i < 12; ++i)
  {
    const auto path = dir.filePath(QString::number(i) + ".wav");
    save(path, padded);
    const auto file = Media::probe(path);
    REQUIRE(file);
    REQUIRE(file->wav);
    REQUIRE(file->wav->loop == true);
    if(i == 0)
      first = file->wav;
  }
  CHECK(first.expired());
}

#if SCORE_HAS_LIBAV
TEST_CASE(
    "A libav probe keeps WAV intent without changing decoder choice", "[media][import]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  for(int flags : {1, 0})
  {
    const auto path = dir.filePath(QString::number(flags) + " pad 140bpm.wav");
    save(path, wave(flags));
    const auto file = Media::AudioDecoder::do_probe(path);
    REQUIRE(file);
    CHECK(file->flags == Media::AudioInfo::LibavCanDecode);
    REQUIRE(file->musicalMetadata());
    CHECK(file->musicalMetadata()->loop == !flags);
    CHECK(file->tempo == (flags ? 90. : 120.));
  }
}
#endif

TEST_CASE("Stretch hints ignore unrelated ancestors", "[media][import]")
{
  using namespace Media;
  CHECK(
      stretchCharacter(nullptr, "/home/bass/pack/vol1/files/clip.wav")
      == stretchCharacter(nullptr, "pack/vol1/files/clip.wav"));
  CHECK(
      stretchCharacter(nullptr, "pack/Vocal/Samples/clip.wav")
      == StretchCharacter::Melody);
}

TEST_CASE(
    "ACID preference is applied after probing, not cached in the file",
    "[media][import]")
{
  QTemporaryDir dir;
  const auto path = dir.filePath("loop.wav");
  save(path, wave(0));
  auto file = Media::probe(path);
  REQUIRE(file);
  CHECK(file->importTempo(false) == 120.);
  CHECK(file->importTempo(true) == 90.);
  CHECK(file->timelineDuration(false) == TimeVal::fromMsecs(1000.));
  CHECK(file->timelineDuration(true) == TimeVal::fromMsecs(750.));
  CHECK(Media::probe(path)->tempo == 120.);
  CHECK(file->physicalDuration() == TimeVal::fromMsecs(1000.));
}
