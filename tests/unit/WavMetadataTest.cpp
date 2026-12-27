#include <Media/AiffMetadata.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/PathHints.hpp>
#include <Media/WavMetadata.hpp>

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtEndian>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <bit>
#include <initializer_list>
#include <limits>
#include <thread>
#include <vector>

namespace
{
QByteArray word(quint32 value)
{
  const auto le = qToLittleEndian(value);
  return QByteArray(reinterpret_cast<const char*>(&le), 4);
}

QByteArray chunk(const char* id, const QByteArray& data)
{
  return QByteArray(id, 4) + word(data.size()) + data + QByteArray(data.size() % 2, 0);
}

std::optional<Media::AudioProbe> probeWav(
    const QByteArray& metadata, const QString& name = QStringLiteral("sample 90bpm.wav"),
    int frames = 30000)
{
  QTemporaryDir dir;
  const QString path = dir.filePath(QStringLiteral("a/b/c/d/e/") + name);
  REQUIRE(QDir{}.mkpath(QFileInfo(path).path()));
  // By default 3.75 seconds, mono, 8 kHz. Keep the metadata after the PCM.
  const auto riff
      = "WAVE" + chunk("fmt ", QByteArray::fromHex("01000100401f0000803e000002001000"))
        + chunk("data", QByteArray(2 * frames, 0)) + metadata;
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(chunk("RIFF", riff)) == riff.size() + 8);
  f.close();
  return Media::probe(path);
}

QByteArray acid(int flags, quint32 bpmBits)
{
  return chunk(
      "acid",
      word(flags) + word(48) + word(0) + word(8) + word(0x00040004) + word(bpmBits));
}

QByteArray sampler(int first, int last, int mode = 0, int count = 0)
{
  return chunk(
      "smpl", QByteArray(28, 0) + word(1) + word(0) + word(7) + word(mode) + word(first)
                  + word(last) + word(0) + word(count));
}
}

TEST_CASE(
    "Apple waveform exports with a default one-shot grid and named phrases",
    "[media][wav]")
{
  const auto waveform = chunk("AFAn", "\x04\x0bstreamtyped");
  const auto tag = [](float bpm, int denominator = 4) {
    return chunk(
        "acid", word(1) + word(0x80000030) + word(0) + word(4)
                    + word(0x00040000 | denominator)
                    + word(std::bit_cast<quint32>(bpm)));
  };
  // The Bunker Sessions: four beats in the tag, but 24 at 206 BPM over
  // the source. Both labels give the slower, rounded 3:2 pulse.
  const auto name = QStringLiteral("137bpm F ThreeFour 2/137bpm Outro FullBand.wav");
  const auto tags = waveform + tag(206, 3);
  const auto file = probeWav(tags, name, 55928);
  REQUIRE(file);
  REQUIRE(file->wav);
  REQUIRE(file->wav->acid);
  CHECK(file->wav->acid->flags == 1);
  CHECK(file->wav->acid->numBeats == 4);
  CHECK(file->wav->storedTempo == 206.);
  CHECK(file->wav->beats == 16);
  CHECK(file->wav->countedTempo == 60. * 16 * 8000 / 55928);
  CHECK(file->wav->loop == true);
  CHECK(file->filenameTempo == 137.);
  CHECK(file->importTempo(false, true) == 137.);
  CHECK(file->importTempo(true) == 206.);
  CHECK(file->importFrames() == 55928);
  CHECK(file->importTempo(false, false) == file->wav->countedTempo);
  CHECK(file->timelineDuration(false, false) == TimeVal::fromMsecs(8000.));
  CHECK(file->timelineDuration(false, true) == TimeVal::fromMsecs(6991. * 137. / 120.));

  for(const int bpm : {60, 72, 109})
  {
    const auto path = QStringLiteral("%1bpm Take/%1bpm Intro BassOnly.wav").arg(bpm);
    const auto stem
        = probeWav(waveform + tag(bpm == 72 ? 144 : bpm), path, 480000 * 8 / bpm + 6);
    REQUIRE(stem);
    REQUIRE(stem->wav);
    CHECK(stem->wav->loop == true);
    CHECK(stem->wav->beats == 8);
    CHECK(stem->importTempo(false, true) == bpm);
  }

  for(const auto& hit :
      {probeWav(tag(206, 3), name, 55928),
       probeWav(chunk("AFAn", "other") + tag(206, 3), name, 55928),
       probeWav(tags + chunk("BWBM", "invalid"), name, 55928),
       probeWav(tags, name, 111856), // 48 stored beats, but the label drifts too far
       probeWav(tags, "137bpm Outro FullBand.wav", 55928),
       probeWav(tags, "137bpm Take/Outro.wav", 55928),
       probeWav(tags, "120bpm Take/137bpm Outro.wav", 55928),
       probeWav(tags, "137bpm One Shots/137bpm Outro.wav", 55928),
       probeWav(tags, name, 55200), probeWav(tags, name, 13982),
       probeWav(tags + sampler(100, 599), name, 55928),
       probeWav(waveform + tag(206), name, 55928),
       probeWav(tags, "120bpm Take/120bpm Outro.wav", 55928)})
  {
    REQUIRE(hit);
    REQUIRE(hit->wav);
    CHECK(hit->wav->loop == false);
    CHECK(hit->tempo == 206.);
  }
}

TEST_CASE("WAV probe retains the tags independently of the mapping", "[media][wav]")
{
  const auto tags = QByteArray::fromHex("040b747970656473747265616d84012b12")
                    + "instrumentCategory" + QByteArray::fromHex("869284979805")
                    + "Drums\x86\x86";
  const auto markers = word(28) + word(1) + QByteArray(20, 0) + word(2) + word(0)
                       + word(125) + word(0) + word(126) + QByteArray(12, 0);
  const auto info = probeWav(
      acid(0, 0x42f00000) + sampler(0, 29999)
      + chunk("inst", QByteArray::fromHex("3cfe00007f017f00"))
      + chunk("LIST", "INFO" + chunk("INAM", "Test")) + chunk("strc", markers)
      + chunk("AFmd", tags));
  REQUIRE(info);
  REQUIRE(info->wav);
  const auto& w = *info->wav;
  REQUIRE(w.acid);
  CHECK(w.acid->tempo == 120.f);
  CHECK(info->tempo == 128.);
  CHECK(w.loop == true);
  CHECK(w.dataSize == 60000);
  CHECK(w.format.bitsPerSample == 16);
  REQUIRE(w.region);
  CHECK(w.region->lastSampleOffset == 29999);
  REQUIRE(w.instrument);
  CHECK(w.instrument->fineTuneCents == -2);
  REQUIRE(w.markers.size() == 1);
  CHECK(w.markers[0].position == 125);
  CHECK(w.markers[0].position2 == 126);
  CHECK(w.instrumentCategory == QStringLiteral("Drums"));
  bool title = false;
  for(const auto& m : w.chunks)
    if(m.type == drwav_metadata_type_list_info_title)
      title = QByteArray(m.data.infoText.pString) == "Test";
  CHECK(title);
}

TEST_CASE("ACID intent and sample boundaries outrank filename guesses", "[media][wav]")
{
  const auto once = probeWav(acid(1, 0) + sampler(100, 599));
  REQUIRE(once);
  REQUIRE(once->wav);
  CHECK_FALSE(once->tempo);
  CHECK(once->wav->loop == false);
  CHECK_FALSE(once->wav->region);

  const auto partial = probeWav(
      sampler(100, 599)
      + chunk("strc", word(28) + word(0xffffffff) + QByteArray(20, 0)));
  REQUIRE(partial);
  REQUIRE(partial->wav);
  REQUIRE(partial->wav->region);
  CHECK(partial->wav->region->firstSampleOffset == 100);
  CHECK(partial->wav->region->lastSampleOffset == 599);
  CHECK(partial->wav->markers.empty());
  const auto range = partial->wav->range;
  REQUIRE(range);
  CHECK(range->start == 0.0125);
  CHECK(range->duration == 0.0625);

  for(const auto& data :
      {sampler(0, 30001), sampler(9, 8), sampler(0, 99, 1), sampler(0, 99, 0, 2)})
  {
    const auto unsupported = probeWav(data);
    REQUIRE(unsupported);
    REQUIRE(unsupported->wav);
    CHECK(unsupported->wav->loop == false);
    CHECK_FALSE(unsupported->wav->region);
  }
  const auto counted = probeWav(acid(0, 0));
  REQUIRE(counted);
  CHECK(counted->tempo == 128.);
}

TEST_CASE("Sampler conventions keep raw endpoints and ACID intent", "[media][wav]")
{
  const auto tag = acid(0, 0x43160000); // stored 150, counted 128 (over 10% apart)
  auto file = probeWav(tag + sampler(0, 30000));
  REQUIRE(file);
  REQUIRE(file->wav->region);
  CHECK(file->wav->region->lastSampleOffset == 30000);
  CHECK(file->wav->range->duration == 3.75);
  CHECK(file->wav->storedTempo == 150.);
  CHECK(file->tempo == 128.);
  CHECK(file->wav->tempoSource == Media::AudioLoopMetadata::TempoSource::Beats);
  file = probeWav(tag + sampler(0, 29999, 1024));
  REQUIRE(file);
  CHECK(file->wav->loop == true);
  CHECK_FALSE(file->wav->region);
  auto bad = sampler(10, 109);
  bad.replace(4, 4, word(84));
  bad.replace(8 + 32, 4, word(48));
  file = probeWav(bad + QByteArray(24, 0));
  REQUIRE(file);
  REQUIRE(file->wav->sampler84);
  REQUIRE(file->wav->region);
  CHECK(file->wav->region->firstSampleOffset == 10);
  CHECK(file->wav->sampler->samplerSpecificDataSizeInBytes == 24);
  CHECK(file->wav->range->duration == 0.0125);
}

TEST_CASE(
    "A loop collection can establish intent without inventing a tempo", "[media][wav]")
{
  const auto name
      = QStringLiteral("909 Loops From Mars/WAV/Kit/FX/Dry/BD_909Loops_01.wav");
  const auto file = probeWav({}, name);
  REQUIRE(file);
  CHECK(file->wav->loop == true);
  CHECK_FALSE(file->tempo);
  CHECK(file->timelineDuration(false) == file->physicalDuration());
  const auto cue = chunk(
      "LIST", "adtl" + chunk("labl", word(1) + "Tempo: 128.0" + QByteArray(2, 0)));
  const auto labelled = probeWav(cue, name);
  REQUIRE(labelled);
  CHECK(labelled->wav->loop == true);
  CHECK(labelled->tempo == 128.);
  CHECK(labelled->wav->tempoSource == Media::AudioLoopMetadata::TempoSource::Cue);
  const auto offGrid = probeWav(cue, name, 34000);
  REQUIRE(offGrid);
  CHECK(offGrid->wav->loop == true);
  CHECK(offGrid->wav->cueTempo == 128.);
  CHECK_FALSE(offGrid->tempo);
  const auto mixed = probeWav({}, "Loops & One Shots/WAV/Kit_Loops_02.wav");
  REQUIRE(mixed);
  CHECK(mixed->wav->loop == true);
  const auto effect = probeWav(cue, "effect.wav");
  REQUIRE(effect);
  CHECK(effect->wav->loop != true);
  CHECK_FALSE(effect->tempo);
  for(const auto* other :
      {"Loops/Hit.wav", "Drums/BD_909Loops_01.wav", "Loops/Feedback Loop.wav",
       "Loops/One Shots/Loops 1.wav", "Loops/Loopsmith.wav",
       "Loopsmith/BD_909Loops_01.wav"})
  {
    const auto hit = probeWav({}, other);
    REQUIRE(hit);
    CHECK(hit->wav->loop != true);
  }
  for(const auto* path :
      {"Trap Loops Vol 2/Hits/Trap Loops Vol 2 - Crash 01.wav",
       "Loops/FX/Kit_Loops_01.wav", "Loops/Fills/Kit_Loops_02.wav"})
  {
    const auto hit = probeWav({}, path);
    REQUIRE(hit);
    CHECK(hit->wav->loop != true);
  }
  const auto drums = probeWav({}, "Loops/DrumLoops_01.wav");
  REQUIRE(drums);
  CHECK(drums->wav->loop == true);
  const auto placeholder = probeWav(sampler(-1, -1), name);
  REQUIRE(placeholder);
  CHECK(placeholder->wav->loop == true);
  CHECK_FALSE(placeholder->tempo);
  const auto shortHit = probeWav({}, name, 400);
  REQUIRE(shortHit);
  CHECK(shortHit->wav->loop != true);
  const auto once = probeWav(acid(1, 0), name);
  REQUIRE(once);
  CHECK(once->wav->loop == false);
}

TEST_CASE(
    "Only grid-confirmed complete loops can bypass sampler placeholders", "[media][wav]")
{
  const auto name = QStringLiteral("lead 128bpm.wav");
  for(const auto& tag :
      {sampler(-1, -1), sampler(0, -1), sampler(0, -1, 255), sampler(0, 29999, 1024)})
  {
    auto file = probeWav(tag, name);
    REQUIRE(file);
    REQUIRE(file->wav->sampler);
    CHECK_FALSE(file->wav->region);
    CHECK(file->wav->loop == true);
    CHECK(file->tempo == 128.);
    file = probeWav(tag, "off grid 130bpm.wav");
    REQUIRE(file);
    CHECK(file->wav->loop == false);
    CHECK_FALSE(file->tempo);
    file = probeWav(tag + acid(1, 0), name);
    REQUIRE(file);
    CHECK(file->wav->loop == false);
  }
  for(const auto& tag :
      {sampler(0, -1, 2), sampler(0, -1, 255, 1), sampler(1, 29999, 1024),
       sampler(0, 29999, 1025), sampler(0, 30001), sampler(8, -1)})
  {
    const auto file = probeWav(tag, name);
    REQUIRE(file);
    CHECK(file->wav->loop == false);
    CHECK_FALSE(file->tempo);
  }
}

TEST_CASE(
    "A corroborated FL Studio grid excludes the render tail, not the PCM",
    "[media][wav]")
{
  const auto tag
      = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("FL Studio 10\0", 13)));
  const auto marker = [](int last, int count = 0) {
    auto smpl = sampler(0, last, 1024, count);
    smpl.replace(44, 4, word(0x20000));
    return smpl;
  };
  const auto name = QStringLiteral("128 BPM C#/Bassline.wav");
  const auto clip = probeWav(tag + marker(29999), name, 30431);
  REQUIRE(clip);
  CHECK(clip->fileLength == 30431);
  CHECK(clip->wav->loop == true);
  CHECK(clip->wav->beats == 8);
  CHECK(clip->tempo == 128.);
  CHECK(clip->timelineDuration(false).sec() == 4.);
  REQUIRE(clip->wav->range);
  CHECK(clip->wav->range->start == 0.);
  CHECK(clip->wav->range->duration == 3.75);
  for(const auto& other :
      {probeWav(marker(29999), name, 30431), probeWav(tag + marker(29997), name, 30431),
       probeWav(tag + marker(29999, 1), name, 30431),
       probeWav(tag + marker(29999), "128 BPM/One Shots/Hit.wav", 30431),
       probeWav(tag + sampler(0, 29999, 1024), name, 30431),
       probeWav(tag + marker(29999) + acid(1, 0), name, 30431)})
  {
    REQUIRE(other);
    CHECK(other->wav->loop == false);
    CHECK_FALSE(other->wav->range);
  }
}

TEST_CASE(
    "Edison default ACID metadata needs independent whole-bar evidence", "[media][wav]")
{
  const auto software = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("Edison\0", 7)));
  const auto name = QStringLiteral("Loops/full/big 128bpm.wav");
  for(int flags : {1, 5})
  {
    const auto tag = chunk(
        "acid",
        word(flags) + word(0x80003c) + word(0) + word(7) + word(0x40004) + word(0));
    const auto file = probeWav(tag + software, name);
    REQUIRE(file);
    REQUIRE(file->wav->acid);
    CHECK(file->wav->acid->numBeats == 7);
    CHECK(file->wav->acid->flags == flags);
    CHECK(file->wav->beats == 8);
    CHECK(file->wav->loop == true);
    CHECK(file->timelineDuration(false).sec() == 4.);
    for(const auto* other :
        {"one shots/big 128bpm.wav", "Loops/full/big 129bpm.wav",
         "Loops/full/big 96bpm.wav", "Loops/128bpm/big.wav"})
    {
      const auto hit = probeWav(tag + software, other);
      REQUIRE(hit);
      CHECK(hit->wav->loop == false);
    }
    for(const auto& conflict :
        {chunk(
             "iXML",
             "<BWFXML><STEINBERG><ATTR_LIST><ATTR><NAME>MusicalTempo</NAME>"
             "<VALUE>128</VALUE></ATTR></ATTR_LIST></STEINBERG></BWFXML>"),
         chunk(
             "LIST",
             "adtl" + chunk("labl", word(1) + "Tempo: 128.0" + QByteArray(2, 0))),
         chunk("BWBM", QByteArray(40, 0))})
    {
      const auto hit = probeWav(tag + software + conflict, name);
      REQUIRE(hit);
      CHECK(hit->wav->loop == false);
    }
    for(int offset : {12, 14, 28})
    {
      auto altered = tag;
      altered[offset] = 1;
      const auto hit = probeWav(altered + software, name);
      REQUIRE(hit);
      CHECK(hit->wav->loop == false);
    }
    for(const auto& veto : std::initializer_list<QByteArray>{
            tag, tag + software + sampler(100, 599), acid(flags, 0x43000000) + software})
    {
      const auto hit = probeWav(veto, name);
      REQUIRE(hit);
      CHECK(hit->wav->loop == false);
    }
  }
}

TEST_CASE(
    "An ACID bar shorter than one stored beat is not stretched to a bar", "[media][wav]")
{
  const auto tag = chunk(
      "acid",
      word(0) + word(0x80003c) + word(0) + word(4) + word(0x40004) + word(0x43000000));
  const auto hit = probeWav(tag, "Percussion.wav", 2694);
  REQUIRE(hit);
  CHECK(hit->wav->countedTempo > 700.);
  CHECK(hit->tempo == 128.);
  CHECK(hit->importTempo(true) == 128.);
  CHECK(hit->timelineDuration(false) == hit->physicalDuration());
  CHECK(hit->wav->loop == false);
  const auto shorter = probeWav(tag, "Percussion.wav", 1500);
  REQUIRE(shorter);
  CHECK_FALSE(shorter->wav->countedTempo);
  CHECK(shorter->tempo == 128.);
  CHECK(shorter->wav->loop == false);
  const auto fast = probeWav(tag, "fast 713bpm.wav", 2694);
  REQUIRE(fast);
  CHECK(fast->wav->loop == true);
  CHECK(fast->tempo == fast->wav->countedTempo);
  CHECK(fast->importTempo(true) == 128.);
  const auto region = probeWav(tag + sampler(0, 2693), "Beat.wav", 2694);
  REQUIRE(region);
  CHECK(region->wav->loop == true);
}

namespace
{
QByteArray beatPoint(double beat, double seconds)
{
  const auto bits = [](double d) {
    const auto n = qToLittleEndian(std::bit_cast<quint64>(d));
    return QByteArray(reinterpret_cast<const char*>(&n), sizeof n);
  };
  return bits(beat) + bits(seconds);
}
}

TEST_CASE("Only full, constant Bitwig maps set the loop grid", "[media][wav]")
{
  const auto start = beatPoint(0., 0.);
  const auto end = beatPoint(8., 3.75);
  const QByteArray header = word(1) + word(2);
  const auto map = chunk("BWBM", header + start + end);
  for(const auto& prefix : {QByteArray{}, chunk("JUNK", QByteArray(4 * 1024 * 1024, 0))})
  {
    auto clip = probeWav(prefix + map, "DigiNoise.wav");
    REQUIRE(clip);
    REQUIRE(clip->wav->bitwigBeatMap.size() == 2);
    CHECK(clip->wav->bitwigBeatMap.back().beat == 8.);
    CHECK(clip->wav->bitwigBeatMap.back().seconds == 3.75);
    CHECK(clip->wav->loop == true);
    CHECK(clip->tempo == 128.);
    CHECK(clip->timelineDuration(false).sec() == 4.);
  }
  for(const auto& data : std::initializer_list<QByteArray>{
          header + start + beatPoint(8., 3.74), header + beatPoint(1., 0.) + end,
          header + start + beatPoint(7.5, 3.75),
          header + start + beatPoint(8., std::numeric_limits<double>::quiet_NaN()),
          word(2) + word(2) + start + end, word(1) + word(0xffffffff) + start + end,
          word(1) + word(3) + start + beatPoint(3., 1.) + end,
          header + start + end.chopped(1)})
  {
    const auto file = probeWav(chunk("BWBM", data), "Vocal.wav");
    REQUIRE(file);
    CHECK(file->wav->loop != true);
    CHECK_FALSE(file->tempo);
  }
  for(double invalid :
      {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::max()})
  {
    const auto extreme
        = probeWav(chunk("BWBM", header + start + beatPoint(8., invalid)), "Vocal.wav");
    REQUIRE(extreme);
    CHECK(extreme->wav->loop != true);
    CHECK_FALSE(extreme->tempo);
  }
  const auto variable = probeWav(
      chunk("BWBM", word(1) + word(3) + start + beatPoint(3., 1.) + end), "Vocal.wav");
  REQUIRE(variable);
  REQUIRE(variable->wav->bitwigBeatMap.size() == 3);
  CHECK(variable->wav->bitwigBeatMap[1].seconds == 1.);
  CHECK_FALSE(variable->tempo);
  const auto repeated = probeWav(map + map, "Vocal.wav");
  REQUIRE(repeated);
  CHECK(repeated->wav->bitwigBeatMap.empty());
  CHECK_FALSE(repeated->tempo);
  const auto once = probeWav(acid(1, 0) + map, "DigiNoise.wav");
  REQUIRE(once);
  CHECK(once->wav->loop == false);
  const auto partial = probeWav(sampler(1, 99) + map, "DigiNoise.wav");
  REQUIRE(partial);
  CHECK_FALSE(partial->tempo);
  CHECK(partial->wav->region);
}

TEST_CASE("WAV tempo labels stop at the declared byte count", "[media][wav]")
{
  const auto bytes = chunk(
      "RIFF",
      "WAVE" + chunk("fmt ", QByteArray::fromHex("01000100401f0000803e000002001000"))
          + chunk("data", QByteArray(2, 0))
          + chunk("LIST", "adtl" + chunk("labl", word(1) + "Tempo: 140")));
  ossia::drwav_handle handle{bytes.constData(), std::size_t(bytes.size())};
  REQUIRE(handle);
  auto& wav = *handle.wav();
  REQUIRE(wav.metadataCount == 1);
  REQUIRE(wav.pMetadata->type == drwav_metadata_type_list_label);
  auto& text = wav.pMetadata->data.labelOrNote;
  // Model a system reader that exposes the label without appending a NUL.
  char label[]{'T', 'e', 'm', 'p', 'o', ':', ' ', '1', '4', '0'};
  text.pString = label;
  text.stringLength = sizeof(label);
  SECTION("unterminated")
  {
    Media::WavMetadata metadata{wav, {}, {}};
    CHECK(metadata.cueTempo == 140.);
  }
  SECTION("a following digit is not part of the label")
  {
    char adjacent[] = "Tempo: 1409";
    text.pString = adjacent;
    Media::WavMetadata metadata{wav, {}, {}};
    CHECK(metadata.cueTempo == 140.);
  }
}

TEST_CASE("Record variants and tempo labels are bounded", "[media][wav]")
{
  const QByteArray shortTable
      = word(28) + word(1) + QByteArray(20, 0) + word(2) + word(444) + QByteArray(16, 0);
  const QByteArray detected = word(1) + word(12) + word(0) + word(0x3f800000);
  const QByteArray beats
      = word(1) + QByteArray(16, 0) + word(24) + QByteArray(28, 0) + word(0x3f800000);
  const auto label = chunk(
      "LIST", "adtl" + chunk("labl", word(1) + "Tempo: 140.0" + QByteArray(2, 0)));
  auto file = probeWav(
      chunk("strc", shortTable) + chunk("dtbt", detected) + chunk("bmrk", beats) + label
      + sampler(0, 29999));
  REQUIRE(file);
  REQUIRE(file->wav->markers.size() == 1);
  CHECK(file->wav->markers[0].position == 444);
  REQUIRE(file->wav->transients.size() == 1);
  CHECK(file->wav->transients[0] == 12);
  REQUIRE(file->wav->beatMarkers.size() == 1);
  CHECK(file->wav->beatMarkers[0].position == 24);
  CHECK(file->wav->cueTempo == 140.);
  CHECK(file->tempo == 140.);
  file = probeWav(
      chunk("dtbt", word(0xffffffff)) + chunk("bmrk", beats.chopped(1)) + acid(1, 0)
      + label);
  REQUIRE(file);
  CHECK(file->wav->transients.empty());
  CHECK(file->wav->beatMarkers.empty());
  CHECK_FALSE(file->tempo);
}

TEST_CASE("Repeated small WAV marker tables grow geometrically", "[media][wav]")
{
  constexpr int count = 2049;
  QByteArray tables;
  for(int i = 0; i < count; ++i)
  {
    tables += chunk("dtbt", word(1) + word(i) + word(0) + word(0x3f800000));
    tables += chunk(
        "bmrk",
        word(1) + QByteArray(16, 0) + word(i) + QByteArray(28, 0) + word(0x3f800000));
  }
  const auto file = probeWav(tables);
  REQUIRE(file);
  REQUIRE(file->wav);
  const auto& w = *file->wav;
  REQUIRE(w.transients.size() == count);
  REQUIRE(w.transientValues.size() == count);
  REQUIRE(w.beatMarkers.size() == count);
  CHECK(w.transients.back() == count - 1);
  CHECK(w.transientValues.back() == 1.f);
  CHECK(w.beatMarkers.back().position == count - 1);
  // Just past a power of two, appending one more must not copy the whole table.
  CHECK(w.transients.capacity() > count);
  CHECK(w.transientValues.capacity() > count);
  CHECK(w.beatMarkers.capacity() > count);
}

TEST_CASE("Steinberg project data needs independent loop evidence", "[media][wav]")
{
  const auto attrs = [](int beats, int sync) {
    return chunk(
        "iXML", QByteArray("<BWFXML><STEINBERG><ATTR_LIST>")
                    + "<ATTR><NAME>TempoSync</NAME><VALUE>" + QByteArray::number(sync)
                    + "</VALUE></ATTR><ATTR><NAME>MusicalBeats</NAME><VALUE>"
                    + QByteArray::number(beats)
                    + "</VALUE></ATTR><ATTR><NAME>MusicalTempo</NAME><VALUE>128</VALUE>"
                      "</ATTR></ATTR_LIST></STEINBERG></BWFXML>");
  };
  const auto name = QStringLiteral("Additive G# 128BPM.wav");
  auto file = probeWav(attrs(8, 0), name);
  REQUIRE(file);
  REQUIRE(file->wav);
  CHECK(file->wav->ixmlTempoSync == false);
  CHECK(file->wav->tempoSync == true);
  CHECK(file->wav->loop == true);
  CHECK(file->wav->beats == 8);
  CHECK(file->tempo == 128.);
  CHECK(file->timelineDuration(false).sec() == 4.);

  const auto signature = chunk(
      "iXML",
      "<BWFXML><STEINBERG><ATTR_LIST>"
      "<ATTR><DENOMINATOR>8</DENOMINATOR><NAME>MusicalSignature</NAME>"
      "<NUMERATOR>6</NUMERATOR><TYPE>rational</TYPE></ATTR>"
      "<ATTR><NAME>MusicalTempo</NAME><VALUE>128</VALUE></ATTR>"
      "<ATTR><NAME>MusicalBeats</NAME><VALUE>8</VALUE></ATTR>"
      "<ATTR><NAME>TempoSync</NAME><VALUE>0</VALUE></ATTR>"
      "</ATTR_LIST></STEINBERG></BWFXML>");
  file = probeWav(signature, "128bpm Loops n Lines/Drums A/JC_Beat128-04.wav");
  REQUIRE(file);
  CHECK(file->wav->ixmlTempoSync == false);
  CHECK(file->wav->tempoSync == true);
  CHECK(file->wav->loop == true);
  CHECK(file->wav->numerator == 6);
  CHECK(file->wav->denominator == 8);
  CHECK(file->timelineDuration(false).sec() == 4.);
  for(const auto* other :
      {"128bpm/FX.wav", "128bpm Loops/One Shots/hit.wav", "128bpm Loops/140bpm.wav",
       "130bpm Loops/Clip.wav"})
  {
    file = probeWav(signature, other);
    REQUIRE(file);
    CHECK(file->wav->tempoSync == false);
    CHECK(file->wav->loop != true);
  }
  file = probeWav(signature + acid(1, 0), "128bpm Loops/Beat.wav");
  REQUIRE(file);
  CHECK(file->wav->loop == false);
  CHECK(file->wav->numerator == 4);
  CHECK(file->wav->denominator == 4);

  // Even a perfectly aligned sound effect can carry project tempo and beats.
  for(const auto& other : {QStringLiteral("effect.wav"), QStringLiteral("90bpm.wav")})
  {
    file = probeWav(attrs(8, 0), other);
    REQUIRE(file);
    CHECK(file->wav->loop != true);
    CHECK(file->wav->tempoSync == false);
    CHECK(file->timelineDuration(false).sec() == 3.75);
  }
  file = probeWav(attrs(16, 0), name);
  REQUIRE(file);
  CHECK(file->wav->ixmlBeats == 16);
  CHECK(file->wav->beats == 0);
  CHECK(file->timelineDuration(false).sec() == 3.75);
  file = probeWav(attrs(8, 1), QStringLiteral("clip.wav"));
  REQUIRE(file);
  CHECK(file->wav->loop == true);
  file = probeWav(attrs(8, 0) + acid(1, 0), name);
  REQUIRE(file);
  CHECK(file->wav->loop == false);
  CHECK(file->timelineDuration(false).sec() == 3.75);
  file = probeWav(attrs(8, 0) + sampler(0, 100, 1), name);
  REQUIRE(file);
  CHECK(file->wav->loop == false);
  file = probeWav(attrs(16, 0) + acid(0, 0), name);
  REQUIRE(file);
  CHECK(file->wav->loop == true);
  CHECK(file->timelineDuration(false).sec() == 4.);
}

TEST_CASE(
    "Steinberg trailing beat requires sample-accurate bars and no pickup",
    "[media][wav]")
{
  const auto tag = [](int beats, int pickup) {
    return chunk(
        "iXML", QByteArray(
                    "<BWFXML><STEINBERG><ATTR_LIST>"
                    "<ATTR><NAME>MusicalSignature</NAME><NUMERATOR>4</NUMERATOR>"
                    "<DENOMINATOR>4</DENOMINATOR></ATTR>"
                    "<ATTR><NAME>MusicalTempo</NAME><VALUE>128</VALUE></ATTR>"
                    "<ATTR><NAME>MusicalUpbeat</NAME><VALUE>")
                    + QByteArray::number(pickup)
                    + "</VALUE></ATTR><ATTR><NAME>MusicalBeats</NAME><VALUE>"
                    + QByteArray::number(beats)
                    + "</VALUE></ATTR></ATTR_LIST></STEINBERG></BWFXML>");
  };
  const auto path = QStringLiteral("128bpm Loops n Lines/Drums C/Beat.wav");
  const auto clip = probeWav(tag(9, 0), path);
  REQUIRE(clip);
  CHECK(clip->wav->ixmlBeats == 9);
  CHECK(clip->wav->beats == 8);
  CHECK(clip->wav->loop == true);
  CHECK(clip->timelineDuration(false).sec() == 4.);
  for(const auto& other :
      {probeWav(tag(9, 1), path), probeWav(tag(10, 0), path),
       probeWav(tag(9, 0), path, 30002), probeWav(tag(9, 0), "128bpm/FX.wav")})
  {
    REQUIRE(other);
    CHECK(other->wav->tempoSync == false);
    CHECK(other->wav->loop != true);
  }
}

TEST_CASE("Steinberg native tempo is not a request to stretch", "[media][wav]")
{
  const auto file = probeWav(chunk(
      "iXML",
      "<BWFXML><STEINBERG><ATTR_LIST>"
      "<ATTR><NAME>TempoSync</NAME><VALUE>0</VALUE></ATTR>"
      "<ATTR><NAME>MusicalTempo</NAME><VALUE>70.0</VALUE></ATTR>"
      "</ATTR_LIST></STEINBERG></BWFXML>"));
  REQUIRE(file);
  CHECK(file->tempo == 70.);
  CHECK(file->wav->tempoSync == false);
  CHECK(file->timelineDuration(false).sec() == 3.75);
}

TEST_CASE(
    "Apple Loops resolve marker IDs, not marker order or inclusive offsets",
    "[media][aiff]")
{
  const auto be = [](quint32 u) {
    const auto n = qToBigEndian(u);
    return QByteArray(reinterpret_cast<const char*>(&n), 4);
  };
  const auto iff = [&](const char* id, const QByteArray& data) -> QByteArray {
    return QByteArray(id, 4) + be(data.size()) + data + QByteArray(data.size() % 2, 0);
  };
  const auto probe = [&](int type, bool truncate) {
    const QByteArray basic = be(1) + be(8) + be(0x003c0002) + be(0x00040004)
                             + be(type << 16) + QByteArray(64, 0);
    const QByteArray inst
        = QByteArray::fromHex("3c00007f017f0000000100070003000000000000");
    // Two Pascal strings, odd then even lengths, and end ID before start ID.
    QByteArray mark = QByteArray::fromHex("00020003") + be(30000)
                      + QByteArray::fromHex("01450007") + be(8000)
                      + QByteArray::fromHex("02414200");
    if(truncate)
      mark.chop(1);
    const QByteArray trns
        = QByteArray(72, 0) + be(1) + be(0) + be(100) + QByteArray(16, 0);
    const QByteArray cate = be(1) + QByteArray("Drums").leftJustified(50, 0)
                            + QByteArray(166, 0) + QByteArray::fromHex("0001")
                            + QByteArray("Dry").leftJustified(50, 0);
    const QByteArray form
        = "AIFF"
          + iff("COMM", QByteArray::fromHex("0001000075300010400bfa00000000000000"))
          + iff("SSND", QByteArray(60008, 0)) + iff("basc", basic) + iff("INST", inst)
          + iff("MARK", mark) + iff("trns", trns) + iff("cate", cate);
    QTemporaryDir dir;
    QFile f(dir.filePath("apple.aif"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    REQUIRE(f.write(iff("FORM", form)) == form.size() + 8);
    f.close();
    return Media::AiffMetadata::read(f.fileName(), 30000, 8000);
  };
  auto m = probe(1, false);
  REQUIRE(m);
  CHECK(m->tempo == 128.);
  REQUIRE(m->range);
  CHECK(m->range->start == 1.);
  CHECK(m->range->duration == 2.75);
  REQUIRE(m->markers.size() == 2);
  CHECK(m->markers[1].name == QStringLiteral("AB"));
  REQUIRE(m->transients.size() == 1);
  CHECK(m->transients.front() == 100);
  CHECK(m->instrumentCategory == QStringLiteral("Drums"));
  REQUIRE(m->descriptors.size() == 1);
  CHECK(m->descriptors.front() == QStringLiteral("Dry"));
  // Zero-G Maximum Force type-2 files can carry nominal beats. A positive
  // count must not revive an explicit one-shot, even with a sampler region.
  m = probe(2, false);
  REQUIRE(m);
  CHECK(m->appleType == 2);
  CHECK(m->beats == 8);
  CHECK(m->loop == false);
  CHECK_FALSE(m->tempo);
  CHECK_FALSE(m->range);
  m = probe(1, true);
  REQUIRE(m);
  CHECK(m->markers.empty());
  CHECK_FALSE(m->range);
}

TEST_CASE(
    "Structured catalogue tempos need a complete, tightly timed phrase",
    "[media][tempo]")
{
  // Millisecond-resolution renders can be half a millisecond off either way.
  for(const int frames : {63996, 64000, 64004})
  {
    const auto file = probeWav({}, "PHF_120-ABSTRACT.wav", frames);
    REQUIRE(file);
    CHECK(file->fileLength == frames);
    CHECK(file->tempo == 16. * 60. * 8000. / frames);
    CHECK(
        std::abs(file->timelineDuration(false).impl - TimeVal::fromMsecs(8000.).impl)
        <= 1);
  }
  for(const auto* name :
      {"THP-120-dmloop-1.wav", "PHF_120-1999.wav", "SKA_120_BEAT_17.wav"})
  {
    const auto file = probeWav({}, name, 16000);
    REQUIRE(file);
    CHECK(file->tempo == 120.);
  }
  for(const auto* name :
      {"One Shots/PHF_120-FOG.wav", "PHF_ABSTRACT.wav", "PHF_120-.wav", "PHF_120-01.wav",
       "A-120-pad.wav", "alarm-120-tone.wav", "ALARM-120-tone.wav", "SFX_120-Door.wav",
       "PHF_120-Title_140.wav", "PHF_120-Bass_140-Pad.wav", "PHF_120-140-pad.wav",
       "Hits/FX/PHF_120-NOISE.wav"})
  {
    CAPTURE(name);
    const auto file = probeWav({}, name, 64000);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
  for(const int frames : {8000, 48000, 63995, 64005})
  {
    const auto file = probeWav({}, "PHF_120-ABSTRACT.wav", frames);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
  const auto samplerClip = probeWav(sampler(0, 63999), "PHF_120-ABSTRACT.wav", 64000);
  REQUIRE(samplerClip);
  CHECK(samplerClip->wav->loop == true);
  CHECK_FALSE(samplerClip->tempo);
  const auto tagged = probeWav(acid(1, 0), "PHF_120-ABSTRACT.wav", 64000);
  REQUIRE(tagged);
  CHECK(tagged->wav->loop == false);
  CHECK_FALSE(tagged->tempo);
}

TEST_CASE(
    "Construction kits qualify numbered stems, not neighbouring hits or demos",
    "[media][tempo]")
{
  for(const auto* name :
      {"01 070 Cmaj/WAV/01 white noise.wav", "01 070 C#min/01 bass.wav"})
  {
    const auto file = probeWav({}, name, 219429);
    REQUIRE(file);
    CHECK(file->tempo == 32. * 60. * 8000. / 219429.);
    CHECK(
        std::abs(file->timelineDuration(false).impl - TimeVal::fromMsecs(16000.).impl)
        <= 1);
  }
  for(const auto* name :
      {"01 070 Cmaj.wav", "01 070 Cmaj/WAV/02 bass.wav", "01 070 Cmaj/demo.wav",
       "01 070 Cmaj/Hits/01 bass.wav", "01 070 Cmaj/FX/01 bass.wav",
       "01 070 invalid/WAV/01 bass.wav", "01 070 Cmaj/WAV/01 OneShot.wav"})
  {
    CAPTURE(name);
    const auto file = probeWav({}, name, 219429);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
  const auto off = probeWav({}, "01 070 Cmaj/WAV/01 kick.wav", 219431);
  REQUIRE(off);
  CHECK_FALSE(off->tempo);
}

TEST_CASE(
    "Only a corroborated FL Studio full-file region overrides one-shot ACID",
    "[media][wav]")
{
  const auto writer
      = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("FL Studio 20\0", 13)));
  auto defaults = acid(1, 0);
  defaults.replace(12, 4, word(0x0080003c));
  const auto region = [](int start, int end, int mode = 0, int count = 0) {
    auto sample = sampler(start, end, mode, count);
    sample.replace(44, 4, word(0x20000));
    return sample;
  };
  const auto full = region(0, 29999);
  const auto name = QStringLiteral("keys 128bpm.wav");
  const auto clip = probeWav(writer + defaults + full, name);
  REQUIRE(clip);
  REQUIRE(clip->wav->acid);
  CHECK(clip->wav->acid->flags == 1);
  CHECK(clip->wav->loop == true);
  REQUIRE(clip->wav->range);
  CHECK(clip->wav->range->duration == 3.75);
  CHECK(clip->tempo == 128.);
  auto wrongMarker = full;
  wrongMarker.replace(44, 4, word(0));
  auto fractional = full;
  fractional.replace(60, 4, word(1));
  auto twice = defaults;
  twice.replace(20, 4, word(16));
  for(const auto& tags : std::initializer_list<QByteArray>{
          defaults + full, writer + defaults, writer + twice + full,
          writer + defaults + wrongMarker, writer + defaults + fractional,
          writer + defaults + region(1, 29999), writer + defaults + region(0, 29998),
          writer + defaults + region(0, 29999, 2),
          writer + defaults + region(0, 29999, 0, 1),
          writer + defaults + full + chunk("BWBM", QByteArray(40, 0))})
  {
    const auto hit = probeWav(tags, name);
    REQUIRE(hit);
    CHECK(hit->wav->loop == false);
    CHECK_FALSE(hit->wav->range);
  }
  const auto wrongLength = probeWav(writer + defaults + region(0, 30001), name, 30002);
  REQUIRE(wrongLength);
  CHECK(wrongLength->wav->loop == false);
  for(const auto* path :
      {"keys.wav", "keys 64bpm.wav", "One Shots/keys 128bpm.wav", "128bpm/keys.wav",
       "120bpm/keys 128bpm.wav", "PHF_128-KEYS.wav"})
  {
    CAPTURE(path);
    const auto hit = probeWav(writer + defaults + full, path);
    REQUIRE(hit);
    CHECK(hit->wav->loop == false);
  }
}

TEST_CASE(
    "Embedded tempo and key formats require independent musical context",
    "[media][tempo]")
{
  for(const auto* name :
      {"Single_note_arps/06_120_(E).wav", "Loops/Keys/SK_Piano01_120_F.wav",
       "Pad Loops/Stripped/GV_VocPad_120-Fmin.wav", "beats/120-022.wav",
       "guitar/120Dm018.wav", "Lo-Fi DrumLoops/Foam(120).wav",
       "Major/Bass/Bass120mj01-Bb.wav", "Chord_arps/04_120_(c).wav"})
  {
    CAPTURE(name);
    const auto file = probeWav({}, name, 32000);
    REQUIRE(file);
    CHECK(file->tempo == 120.);
  }
  for(const int frames : {48000, 80000})
  {
    const auto file = probeWav({}, "Major/Brass/Brass120mj01-Bb1.wav", frames);
    REQUIRE(file);
    CHECK(file->tempo == 120.);
  }
  for(const auto* name :
      {"06_120_(E).wav", "120-022.wav", "foo(120).wav", "guitar/120Z002.wav",
       "Loops/Keys/SK_Piano01_120_F3.wav", "Chord Hits/SK_Piano01_120_F.wav",
       "Single_note_arps/06_120_(X).wav", "Minor/Brass/Brass120mj01-Bb1.wav",
       "One Shots/Loops/19(120).wav", "Loopless/Foam(120).wav",
       "Single_note_arps/63_120_(C]).wav", "Loops/Keys/SK_Piano01_120_FX.wav"})
  {
    CAPTURE(name);
    const auto file = probeWav({}, name, 32000);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
}

TEST_CASE(
    "Bare tempo labels require a structured name and a frame-exact grid",
    "[media][tempo]")
{
  // The Apple Loop edition of the same stem has 16 beats. The WAV is
  // one sample longer than nominal, so derive the native rate from frames.
  const auto stem = probeWav({}, "128-Merkz-Full.wav", 60001);
  REQUIRE(stem);
  CHECK(stem->tempo == 16. * 60. * 8000. / 60001.);
  CHECK(stem->timelineDuration(false).sec() == 8.);
  CHECK(stem->fileLength == 60001);
  const auto texture = probeWav({}, "95_Cs_BedroomSequence4_SP.wav", 80843);
  REQUIRE(texture);
  CHECK(texture->timelineDuration(false).sec() == 8.);
  const auto repeated = probeWav({}, "drumwise 080/bell_01_80.wav", 96000);
  REQUIRE(repeated);
  CHECK(repeated->tempo == 80.);
  const auto loop = probeWav({}, "DSS_Drum_Loop01_140.wav", 54857);
  REQUIRE(loop);
  CHECK(loop->timelineDuration(false).sec() == 8.);

  for(const auto* name :
      {"128-001.wav", "128-hat.wav", "128-alarm-01.wav", "128_Merkz_140.wav",
       "128-Merkz-.wav", "128--Full.wav", "One Shots/128-Merkz-Full.wav",
       "Hits/128-Merkz-Full.wav", "128-Hat-OneShot.wav", "90 BPM/128-Merkz-Full.wav",
       "drumwise 090/bell_01_128.wav", "bell_01_128.wav", "feedback_128.wav",
       "blooper_128.wav"})
  {
    CAPTURE(name);
    const auto file = probeWav({}, name, 60000);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
  for(int frames : {15000, 37500, 45000, 59998, 60002, 480000})
  {
    const auto file = probeWav({}, "128-Merkz-Full.wav", frames);
    REQUIRE(file);
    CHECK_FALSE(file->tempo);
  }
  const auto region = probeWav(sampler(0, 59999), "128-Merkz-Full.wav", 60000);
  REQUIRE(region);
  CHECK(region->wav->loop == true);
  CHECK_FALSE(region->tempo);
  const auto labelled = probeWav({}, "128-Merkz-Full 96bpm.wav", 60000);
  REQUIRE(labelled);
  CHECK(labelled->tempo == 96.);
  for(int frames : {63999, 64000, 64001})
  {
    const auto catalogue = probeWav({}, "120-field-RECORDING.wav", frames);
    REQUIRE(catalogue);
    CHECK_FALSE(catalogue->tempo);
  }
  const auto abbreviated = probeWav({}, "120-field-FX.wav", 64000);
  REQUIRE(abbreviated);
  CHECK(abbreviated->tempo == 120.);
  const auto capitalized = probeWav({}, "120-field-Fx.wav", 64000);
  REQUIRE(capitalized);
  CHECK_FALSE(capitalized->tempo);
  const auto hit = probeWav(acid(1, 0), "128-Merkz-Full.wav", 60000);
  REQUIRE(hit);
  CHECK(hit->wav->loop == false);
  CHECK_FALSE(hit->tempo);
  const auto stored = probeWav(acid(0, 0x42f00000), "128-Merkz-Full.wav", 60000);
  REQUIRE(stored);
  CHECK(stored->importTempo(false) == 64.);
  CHECK(stored->importTempo(true) == 120.);
}

TEST_CASE("Tempo and take suffixes require frame-confirmed bars", "[media][tempo]")
{
  using Media::estimateTempo;
  CHECK_FALSE(estimateTempo("take-137-02.wav", 240 * 48000, 48000));
  CHECK(estimateTempo("Loops & One-Shots/Loops/drums-128-01.wav", 30000, 8000) == 128.);
  CHECK_FALSE(estimateTempo("alarm-120-01.wav", 441000, 44100));
  CHECK_FALSE(estimateTempo("sine-100-12.wav", 529200, 44100));
  CHECK_FALSE(estimateTempo("drums-120-01.wav", 4410000, 44100));
  CHECK(estimateTempo("stretta-THD-112-08.wav", 189000, 44100) == 112.);
  CHECK(estimateTempo("stretta-THD-100-005.wav", 317520, 44100) == 100.);
  CHECK(estimateTempo("drums-128-01.wav", 30000, 8000) == 128.);
  CHECK_FALSE(estimateTempo("drums-128-01.wav"));
  CHECK_FALSE(estimateTempo("drums-128-01.wav", 30002, 8000));
  CHECK_FALSE(estimateTempo("drums-128-01.wav", 1500, 8000));
  CHECK_FALSE(estimateTempo("drums-128-01.wav", 22500, 8000));
  CHECK_FALSE(estimateTempo("drums-128-01.wav", 30000, 0));
  CHECK_FALSE(estimateTempo("one shots/drums-128-01.wav", 30000, 8000));
  CHECK_FALSE(estimateTempo("drums-128-01a.wav", 30000, 8000));
  CHECK_FALSE(estimateTempo("drums-128-01-03.wav", 30000, 8000));
  CHECK_FALSE(estimateTempo("drums-128.wav", 30000, 8000));
  CHECK_FALSE(estimateTempo("125bpm/drums-128-01.wav", 30000, 8000));
  CHECK(estimateTempo("drums 96bpm-128-01.wav", 30000, 8000) == 96.);
  const auto once = probeWav(acid(1, 0), "drums-128-01.wav");
  REQUIRE(once);
  CHECK_FALSE(once->tempo);
}

TEST_CASE("Tempo tokens are complete, decimal and bounded", "[media][tempo]")
{
  using Media::estimateTempo;
  CHECK_FALSE(estimateTempo("bassnote 29 --bpm E.wav"));
  CHECK(estimateTempo("100,5 bpmVinyl.wav") == 100.5);
  CHECK(estimateTempo("lead 127.5bpm.wav") == 127.5);
  CHECK(estimateTempo("loop_127,50_BpM.aif") == 127.5);
  CHECK(estimateTempo("loop-90-BPM.wav") == 90.);
  CHECK(estimateTempo("loop120bpm_03.wav") == 120.);
  CHECK(estimateTempo("128bpm 128 BPM.wav") == 128.);
  for(const auto* name :
      {"loop.wav", "120bpm/hat.wav", "90bpm/0bpm.wav", "0.1bpm.wav", "1001bpm.wav",
       "1.2.3bpm.wav", "100bpmish.wav", "123bpm5.wav", "110bpm 130bpm.wav",
       "-120bpm.wav", "999999999999999bpm.wav"})
    CHECK_FALSE(estimateTempo(name));
}

TEST_CASE(
    "A parent BPM is weaker than a filename or an embedded beat count", "[media][tempo]")
{
  using Media::estimateTempo;
  // Same conflicting names, 72 beats at the directory or the file tempo.
  CHECK(estimateTempo("175 BPM/mix 174bpm.wav", 1088641, 44100) == 175.);
  CHECK(estimateTempo("175 BPM/mix 174bpm.wav", 1094897, 44100) == 174.);
  CHECK(estimateTempo("125 BPM/100,5 bpmVinyl.wav", 210627, 44100) == 100.5);
  CHECK_FALSE(estimateTempo("120 bpm/Drums/Hat.wav", 4000, 48000));   // sub-beat
  CHECK_FALSE(estimateTempo("120 bpm/FX.wav", 60000, 48000));         // 2.5 beats
  CHECK(estimateTempo("120 bpm/kit/odd.wav", 120000, 48000) == 120.); // 5 beats
  CHECK(estimateTempo("120 bpm/kit/odd.wav", 120001, 48000) == 120.);
  CHECK(estimateTempo("120bpm/90bpm/bass.wav", 96000, 48000) == 90.);
  CHECK_FALSE(estimateTempo("120bpm/90bpm/bass.wav", 48000, 48000));
  CHECK(estimateTempo("120bpm/clip 96.5bpm.wav", 48000, 48000) == 96.5);
  CHECK_FALSE(estimateTempo("120bpm/clip 0bpm.wav", 48000, 48000));
  CHECK_FALSE(estimateTempo("120bpm/clip.wav", 0, 48000));
  CHECK_FALSE(estimateTempo("120bpm/clip.wav", 48000, 0));

  const auto tagged = probeWav(acid(4, 0x43160000), "clip 96.5bpm.wav");
  REQUIRE(tagged);
  REQUIRE(tagged->wav->acid);
  CHECK(tagged->wav->acid->flags == 4);
  CHECK(tagged->wav->storedTempo == 150.);
  CHECK(tagged->wav->tempoSource == Media::AudioLoopMetadata::TempoSource::Beats);
  CHECK(tagged->tempo == 128.);
  auto noBeats = acid(4, 0x43160000);
  noBeats.replace(8 + 12, 4, word(0));
  const auto stored = probeWav(noBeats);
  REQUIRE(stored);
  CHECK(stored->tempo == 150.);
}

TEST_CASE("Tempo hints do not quantize file duration to 100 ms", "[media][tempo]")
{
  auto file = probeWav({}, "clip 127.5bpm.wav");
  REQUIRE(file);
  CHECK(file->tempo == 127.5);
  CHECK(file->timelineDuration(false) == TimeVal::fromMsecs(3984.375));
  file->fileLength = 80;
  file->tempo = 120.;
  CHECK(file->timelineDuration(false) == TimeVal::fromMsecs(10.));
}

TEST_CASE(
    "Stretch hints prioritize instrument, category, descriptor, name then folder",
    "[media][stretch]")
{
  using C = Media::StretchCharacter;
  using Media::stretchCharacter;
  Media::AudioLoopMetadata m;
  CHECK(stretchCharacter(nullptr, "beatus/monkey.wav") == C::Rhythm);
  CHECK(stretchCharacter(nullptr, "Ambient/DrumKit01.wav") == C::Rhythm);
  CHECK(stretchCharacter(nullptr, "Drums/StratusChords_SP01.aif") == C::Melody);
  CHECK(stretchCharacter(nullptr, "Drums/Pads/part.wav") == C::Melody);
  m.descriptors = QStringList{"Processed", "Melodic"};
  CHECK(stretchCharacter(&m, "drum.wav") == C::Melody);
  m.instrumentCategory = "Percussion";
  CHECK(stretchCharacter(&m, "piano.wav") == C::Rhythm);
  m.instrumentName = "Texture/Atmosphere";
  CHECK(stretchCharacter(&m, "drum.wav") == C::Melody);
  m.instrumentName.clear();
  m.descriptors.clear();
  for(const auto* cat :
      {"Strings", "Keyboards", "Bass", "Guitars", "Vocals", "Texture/Atmosphere",
       "Horn/Wind"})
  {
    m.instrumentCategory = cat;
    CHECK(stretchCharacter(&m, "Drums/kick.wav") == C::Melody);
  }
  m.instrumentCategory = "dRuMs";
  CHECK(stretchCharacter(&m, "Pads/lead.wav") == C::Rhythm);
}

TEST_CASE(
    "Oversized WAV chunks cannot override one-shot or sampler intent", "[media][wav]")
{
  const QByteArray bulk(4 * 1024 * 1024, 0);
  auto file = probeWav(
      chunk("JUNK", bulk) + acid(1, 0) + sampler(101, 600)
      + chunk("inst", QByteArray::fromHex("3cfe00007f017f00")));
  REQUIRE(file);
  REQUIRE(file->wav);
  CHECK_FALSE(file->tempo);
  CHECK(file->wav->loop == false);
  REQUIRE(file->wav->sampler);
  CHECK(file->wav->sampler->pLoops[0].firstSampleOffset == 101);
  REQUIRE(file->wav->instrument);
  CHECK(file->wav->instrument->fineTuneCents == -2);
  CHECK_FALSE(file->wav->region);

  file = probeWav(sampler(101, 600) + chunk("id3 ", bulk) + acid(0, 0));
  REQUIRE(file);
  REQUIRE(file->wav);
  CHECK(file->tempo == 128.);
  REQUIRE(file->wav->region);
  CHECK(file->wav->region->lastSampleOffset == 600);
}

TEST_CASE(
    "Cached WAV payloads are read only and padded iXML stays intact", "[media][wav]")
{
  const QByteArray xml = QByteArray(
                             "<BWFXML><STEINBERG><ATTR_LIST><ATTR>"
                             "<NAME>MusicalTempo</NAME><VALUE>110</VALUE>"
                             "</ATTR></ATTR_LIST></STEINBERG></BWFXML>")
                         + QByteArray(8, 0);
  const auto file = probeWav(chunk("iXML", xml) + sampler(1, 20));
  REQUIRE(file);
  REQUIRE(file->wav);
  const auto& w = *file->wav;
  CHECK(w.ixmlTempo == 110.);
  REQUIRE(w.sampler);
  CHECK(std::is_const_v<std::remove_pointer_t<decltype(w.sampler->pLoops)>>);
  CHECK(
      std::is_const_v<std::remove_pointer_t<decltype(w.sampler->pSamplerSpecificData)>>);
  REQUIRE(w.chunks.size() == 2);
  const auto& m = w.chunks[0];
  CHECK(std::is_const_v<std::remove_pointer_t<decltype(m.data.infoText.pString)>>);
  CHECK(std::is_const_v<std::remove_pointer_t<decltype(m.data.labelOrNote.pString)>>);
  CHECK(std::is_const_v<std::remove_pointer_t<decltype(m.data.unknown.pData)>>);
  REQUIRE(m.type == drwav_metadata_type_unknown);
  CHECK(
      QByteArray(
          reinterpret_cast<const char*>(m.data.unknown.pData),
          m.data.unknown.dataSizeInBytes)
      == xml);
}

TEST_CASE(
    "Project defaults need explicit corroboration outside a loop folder", "[media][wav]")
{
  const auto edison = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("Edison\0", 7)));
  const auto studio
      = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("FL Studio 20\0", 13)));
  const auto tag = [](int beats, int flags = 1) {
    return chunk(
        "acid",
        word(flags) + word(0x80003c) + word(0) + word(beats) + word(0x40004) + word(0));
  };
  // 16 beats at 100 BPM, rounded by the editor to 19 beats at 120.
  for(int flags : {1, 5})
  {
    const QByteArray tags = edison + tag(19, flags);
    const auto clip = probeWav(tags, "Melodies/descending f 100bpm.wav", 76800);
    REQUIRE(clip);
    REQUIRE(clip->wav->acid);
    CHECK(clip->wav->acid->numBeats == 19);
    CHECK(clip->wav->beats == 16);
    CHECK(clip->wav->loop == true);
    CHECK(clip->tempo == 100.);
    for(const auto* name :
        {"Melodies/tone 100bpm.wav", "Hits/crash f 100bpm.wav",
         "One Shots/choir f 100bpm.wav", "100bpm/piano f.wav",
         "Chords/one-shot f 100bpm.wav", "Chords/piano f 101bpm.wav",
         "Chords/110bpm/piano f 100bpm.wav"})
    {
      CAPTURE(name);
      const auto hit = probeWav(tags, name, 76800);
      REQUIRE(hit);
      CHECK(hit->wav->loop == false);
    }
  }
  for(const auto& tags : std::initializer_list<QByteArray>{
          edison + tag(22), edison + tag(19) + sampler(0, 76799), studio + tag(16),
          tag(19)})
  {
    const auto hit = probeWav(tags, "Chords/piano a 100bpm.wav", 76800);
    REQUIRE(hit);
    CHECK(hit->wav->loop == false);
  }
  const auto longClip = probeWav(studio + tag(64), "Loops/A/take (160bpm).wav", 192000);
  REQUIRE(longClip);
  CHECK(longClip->wav->loop == true);
  CHECK_FALSE(longClip->wav->range);
  CHECK(longClip->tempo == 160.);
  for(const auto* name :
      {"Loops/A/take 80bpm.wav", "A/take 160bpm.wav", "Loops/A/one shot 160bpm.wav",
       "Loops/160bpm/take.wav"})
  {
    const auto hit = probeWav(studio + tag(64), name, 192000);
    REQUIRE(hit);
    CHECK(hit->wav->loop == false);
  }
}

TEST_CASE("Long full-file FL Studio regions can corroborate an octave", "[media][wav]")
{
  const auto writer
      = chunk("LIST", "INFO" + chunk("ISFT", QByteArray("FL Studio 20\0", 13)));
  auto defaults = acid(1, 0);
  defaults.replace(12, 4, word(0x0080003c));
  defaults.replace(20, 4, word(32));
  auto region = sampler(0, 119999);
  region.replace(44, 4, word(0x20000));
  const QByteArray tags = writer + defaults + region;
  const auto clip = probeWav(tags, "chords/keys e 64bpm.wav", 120000);
  REQUIRE(clip);
  CHECK(clip->wav->loop == true);
  CHECK(clip->wav->beats == 32);
  CHECK(clip->tempo == 128.);
  REQUIRE(clip->wav->range);
  CHECK(clip->wav->range->duration == 15.);
  for(const auto* name :
      {"keys e 63bpm.wav", "keys e 32bpm.wav", "Hits/keys e 64bpm.wav"})
  {
    const auto hit = probeWav(tags, name, 120000);
    REQUIRE(hit);
    CHECK(hit->wav->loop == false);
  }
}

TEST_CASE("Series labels bound editing drift without changing the PCM", "[media][tempo]")
{
  for(const auto* name :
      {"120_16th_Twist_AB01.wav", "120_Bass_AB01_deci.wav", "120_G_NearBass_AB.wav",
       "120_TripledKeys_AB01.wav", "120_Two Words_AB02.wav", "120_Chop_AB01_FX.wav",
       "120_Hats_AB01_.wav", "120_S-loop_AB01.wav"})
  {
    CAPTURE(name);
    const auto stem = probeWav({}, name, 64040);
    REQUIRE(stem);
    CHECK(stem->fileLength == 64040);
    CHECK(stem->tempo == 60. * 16 * 8000 / 64040);
  }
  for(const auto* name :
      {"One Shots/120_Piano_AB01.wav", "120_test_001.wav", "120_16th_Twist_AB01_140.wav",
       "120_field_recording.wav", "120_OneShot_AB01.wav", "120_Piano_AB01_090.wav"})
  {
    CAPTURE(name);
    const auto hit = probeWav({}, name, 64040);
    REQUIRE(hit);
    CHECK_FALSE(hit->tempo);
  }
  // The tighter of 0.1% and 10 ms applies, and no existing playback
  // region can acquire stretch from a bare series number.
  for(int frames : {64065, 128081})
  {
    const auto miss = probeWav({}, "120_Piano_AB01.wav", frames);
    REQUIRE(miss);
    CHECK_FALSE(miss->tempo);
  }
  const auto tagged = probeWav(sampler(0, 64039), "120_Piano_AB01.wav", 64040);
  REQUIRE(tagged);
  CHECK_FALSE(tagged->tempo);
}

TEST_CASE(
    "Apple octave preferences are confined to complete 4/4 phrases", "[media][aiff]")
{
  const auto probe = [](const QString& name, int beats, int frames = 60000,
                        int numerator = 4, int type = 1) {
    QTemporaryDir dir;
    const auto path = dir.filePath(name);
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    QDataStream out{&f};
    out.writeRawData("FORM", 4);
    out << quint32(30);
    out.writeRawData("AIFFbasc", 8);
    out << quint32(18) << quint32(1) << quint32(beats) << quint32(0x003c0002)
        << quint16(numerator) << quint16(4) << quint16(type);
    f.close();
    Media::AudioProbe info;
    info.fileRate = 8000;
    info.fileLength = frames;
    info.aiff = Media::AiffMetadata::read(path, frames, 8000);
    REQUIRE(info.aiff);
    info.resolveImportMetadata(path);
    return info;
  };
  for(const int beats : {8, 32})
  {
    const auto clip = probe("128_Bass_AB01.aif", beats);
    CHECK(clip.importTempo(false) == beats * 8.);
    CHECK(clip.importTempo(false, true) == 128.);
    CHECK(clip.timelineDuration(false, true).sec() == 8.);
    CHECK(clip.timelineDuration(false).sec() == beats * 0.5);
    CHECK(clip.aiff->beats == beats);
    CHECK(clip.tempo == beats * 8.);
  }
  const auto edited = probe("128_Bass_AB01.aif", 8, 60020);
  CHECK(edited.importTempo(false, true) == 60. * 16 * 8000 / 60020);
  CHECK(probe("riff 128bpm.aif", 8).importTempo(false, true) == 128.);
  for(const auto& file :
      {probe("127_Bass_AB01.aif", 8), probe("riff 128bpm.aif", 12),
       probe("128_Bass_AB01.aif", 8, 60000, 3), probe("128_Bass_AB01.aif", 8, 60061),
       probe("riff 128bpm.aif", 8, 60002), probe("128_Bass_AB01.aif", 8, 60000, 4, 2),
       probe("128_Bass_AB01.aif", 4)})
    CHECK_FALSE(file.filenameTempo);
}

TEST_CASE("A validated WAV filename and its exact grid stay independent", "[media][wav]")
{
  const auto tag = acid(0, std::bit_cast<quint32>(90.f));
  const auto rounded = probeWav(tag, "riff 137bpm.wav", 27964);
  REQUIRE(rounded);
  CHECK(rounded->importTempo(false, true) == 137.);
  CHECK(rounded->importTempo(false, false) == 60. * 8 * 8000 / 27964);
  CHECK(rounded->timelineDuration(false, false) == TimeVal::fromMsecs(4000.));
  CHECK(rounded->importTempo(true, false) == 90.);
  const auto exact = probeWav(tag, "riff 120bpm.wav", 48000); // 12 beats, not 8
  REQUIRE(exact);
  CHECK(exact->importTempo(false, true) == 120.);
  CHECK(exact->importTempo(false, false) == 80.);
  auto noCount = tag;
  noCount.replace(20, 4, word(0));
  const auto stored = probeWav(noCount, "riff 120bpm.wav", 48000);
  REQUIRE(stored);
  CHECK(stored->importTempo(false, true) == 120.);
  CHECK(stored->importTempo(true, false) == 90.);
  for(const auto& clip :
      {probeWav(tag, "riff 137bpm.wav", 27500),
       probeWav(tag, "135bpm/riff 137bpm.wav", 27964),
       probeWav(tag, "One Shots/riff 137bpm.wav", 27964),
       probeWav(tag + sampler(100, 27963), "riff 137bpm.wav", 27964),
       probeWav(acid(1, std::bit_cast<quint32>(90.f)), "riff 137bpm.wav", 27964)})
  {
    REQUIRE(clip);
    CHECK_FALSE(clip->filenameTempo);
    CHECK(clip->importTempo(false, true) == clip->tempo);
  }
}

TEST_CASE(
    "Stored tempo and partial loops constrain filename alternatives", "[media][wav]")
{
  const auto tag = acid(0, 0x42b40000); // 90 stored, 64 counted
  const auto clip = probeWav(tag, "riff 128bpm.wav", 60000);
  REQUIRE(clip);
  CHECK(clip->importTempo(false, false) == 64.);
  CHECK(clip->importTempo(false, true) == 128.);
  CHECK(clip->importTempo(true, true) == 90.);
  CHECK(clip->timelineDuration(false, true).sec() == 8.);
  CHECK(clip->timelineDuration(true, true).sec() == 5.625);
  const auto partial = probeWav(tag + sampler(100, 59999), "riff 128bpm.wav", 60000);
  REQUIRE(partial);
  CHECK_FALSE(partial->filenameTempo);
  CHECK(partial->importTempo(false, true) == 64.);
}

TEST_CASE("A direct Loops category identifies patterns without a tempo", "[media][wav]")
{
  for(const auto* name :
      {"WAV/Loops/Full Patterns/Bossa Nova.wav", "Loops/No Kicks/March No Kick.wav",
       "loops/drum patterns/Shuffle.wav", "Loops/Full Mixes/Track.wav",
       "Loops/Variations/B.wav", "Loops/Stems/Synth.wav"})
  {
    CAPTURE(name);
    const auto pattern = probeWav({}, name);
    REQUIRE(pattern);
    CHECK(pattern->wav->loop == true);
    CHECK_FALSE(pattern->tempo);
    CHECK(pattern->importFrames() == pattern->fileLength);
    CHECK(pattern->timelineDuration(false) == pattern->physicalDuration());
  }
  for(const auto* name :
      {"Loops/Kit/Full Patterns/Bossa.wav", "Sample Loops/Stems/Take.wav",
       "Loops/Full Patterns/One Shot.wav", "Loops/Full Patterns/FX/Hit.wav",
       "Individual Hits/No Kicks/Click.wav", "Loops/Kits/Sample.wav"})
  {
    CAPTURE(name);
    const auto other = probeWav({}, name);
    REQUIRE(other);
    CHECK(other->wav->loop != true);
  }
  const auto name = QStringLiteral("Loops/Full Patterns/March.wav");
  const auto hit = probeWav(acid(1, 0), name);
  REQUIRE(hit);
  CHECK(hit->wav->loop == false);
  CHECK_FALSE(Media::namedLoopCollection(name, 7999, 8000));
  CHECK_FALSE(Media::namedLoopCollection(name, 480001, 8000));
}

TEST_CASE(
    "Numbered titles need a frame-confirmed phrase, not a sampler region",
    "[media][wav]")
{
  // Some editors allocate a record after the smpl header but declare no loops.
  const auto empty = chunk("smpl", QByteArray(60, 0));
  const auto check = [&](const char* name, int frames, int beats) {
    CAPTURE(name, frames);
    const auto file = probeWav(empty, name, frames);
    REQUIRE(file);
    REQUIRE(file->wav->sampler);
    CHECK(file->wav->sampler->sampleLoopCount == 0);
    CHECK_FALSE(file->wav->range);
    CHECK(file->tempo == 60. * beats * 8000 / frames);
    CHECK(file->importFrames() == frames);
    CHECK(std::abs(file->timelineDuration(false).sec() - beats * .5) < 1e-6);
  };
  check("100 Massive Heart.wav", 76800, 16);
  check("128 Freelander Breaks.wav", 60002, 16);
  check("120 Scratchim.wav", 32000, 8);
  check("120 NSYNC Freaked.wav", 80000, 20);
  const auto plain = probeWav({}, "128 Freelander Breaks.wav", 60000);
  REQUIRE(plain);
  CHECK(plain->tempo == 128.);
  const auto round = probeWav({}, "120 field recording.wav", 64000);
  REQUIRE(round);
  CHECK_FALSE(round->tempo);
  for(const auto* name :
      {"128.wav", "128 001.wav", "128 Take 120.wav", "129 Off Grid.wav",
       "One Shots/128 Clap.wav", "Hits/128 Chord.wav", "128 one-shot.wav",
       "128-Title.wav", "128 Title 96.wav", "90 BPM/128 Title.wav"})
  {
    CAPTURE(name);
    const auto hit = probeWav(empty, name, 60000);
    REQUIRE(hit);
    CHECK_FALSE(hit->tempo);
  }
  const auto title = QStringLiteral("128 Title.wav");
  for(int frames : {15000, 59997, 60003})
  {
    const auto miss = probeWav(empty, title, frames);
    REQUIRE(miss);
    CHECK_FALSE(miss->tempo);
  }
  for(const auto& tags : {acid(1, 0), sampler(0, 59999), sampler(100, 59999)})
  {
    const auto explicitTag = probeWav(tags, title, 60000);
    REQUIRE(explicitTag);
    CHECK_FALSE(explicitTag->tempo);
  }
}

TEST_CASE("Labelled files can be probed from several threads", "[media][wav]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const std::pair<const char*, double> files[]{
      {"Pack_arps/06_120_(E).wav", 120.},      {"Beats/120-001.wav", 120.},
      {"Major/WAV/Brass120mj02-D2.wav", 120.}, {"Guitar/120Am001.wav", 120.},
      {"Loops/Piano_120_F.wav", 120.},         {"120_16th_Twist_AB01.wav", 120.}};

  const auto pcm
      = "WAVE" + chunk("fmt ", QByteArray::fromHex("01000100401f0000803e000002001000"))
        + chunk("data", QByteArray(2 * 32000, 0));
  const auto riff = chunk("RIFF", pcm);
  for(const auto& [name, tempo] : files)
  {
    const auto path = dir.filePath(name);
    REQUIRE(QDir{}.mkpath(QFileInfo(path).path()));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    REQUIRE(f.write(riff) == riff.size());
  }

  std::atomic_int wrong{};
  std::vector<std::thread> threads;
  for(int t = 0; t < 4; ++t)
  {
    threads.emplace_back([&] {
      for(int i = 0; i < 50; ++i)
      {
        for(const auto& [name, tempo] : files)
        {
          const auto info = Media::AudioDecoder::do_probe(dir.filePath(name));
          if(!info || info->tempo != tempo)
            ++wrong;
        }
      }
    });
  }
  for(auto& thread : threads)
    thread.join();
  CHECK(wrong == 0);
}
