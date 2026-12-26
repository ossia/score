// The "Audio recorder" process's writer: a recording runs from the moment it
// starts, whatever reaches the input and when, and leaves a finished WAV file.

#include <AvndProcesses/AudioRecorder.hpp>

#include <core/document/Document.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <cstring>

namespace
{
using recorder = avnd_tools::AudioRecorder::recorder_thread;
using buffer = avnd_tools::AudioRecorder::audio_buffer;

//! `frames` frames of `channels` channels, each sample set to `value`.
buffer block(int channels, int frames, double value)
{
  return buffer(std::size_t(channels * frames), value);
}

struct wav
{
  int channels{};
  uint32_t data_size{};
  std::vector<int16_t> samples;
};

wav read_wav(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  const auto d = f.readAll();
  REQUIRE(d.size() >= 44);
  REQUIRE(d.left(4) == "RIFF");
  wav w;
  uint16_t ch{};
  std::memcpy(&ch, d.data() + 22, 2);
  w.channels = ch;
  std::memcpy(&w.data_size, d.data() + 40, 4);
  w.samples.resize((d.size() - 44) / 2);
  std::memcpy(w.samples.data(), d.data() + 44, w.samples.size() * 2);
  return w;
}
}

TEST_CASE(
    "The audio recorder keeps the silence before the first audio and finishes its file",
    "[integration][avnd][recorder]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("take.wav");

    recorder r{doc->context()};
    r.filename = path.toStdString();
    r.rate = 48000;
    r.must_record = true;
    r.reopen();

    // Nothing reaches the input yet: no channel count, but time passes.
    for(int i = 0; i < 3; i++)
    {
      auto none = buffer{};
      r.write(10, none);
    }
    auto stereo = block(2, 100, 0.5);
    r.write(100, stereo);
    // One channel, then none: the file keeps two, silent where missing.
    auto mono = block(1, 50, 0.5);
    r.write(50, mono);
    auto none = buffer{};
    r.write(20, none);

    r.must_record = false;
    CHECK(r.reopen());

    const auto w = read_wav(path);
    CHECK(w.channels == 2);
    const std::size_t frames = 30 + 100 + 50 + 20;
    REQUIRE(w.samples.size() == frames * 2);
    CHECK(w.data_size == frames * 2 * 2);

    auto at = [&](std::size_t frame, int chan) { return w.samples[frame * 2 + chan]; };
    CHECK(at(0, 0) == 0);
    CHECK(at(29, 1) == 0);
    CHECK(at(30, 0) != 0);
    CHECK(at(30, 1) != 0);
    CHECK(at(130, 0) != 0);
    CHECK(at(130, 1) == 0);
    CHECK(at(199, 0) == 0);
  });
}

TEST_CASE(
    "The audio recorder takes the channel count of the first sound",
    "[integration][avnd][recorder]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("take.wav");

    recorder r{doc->context()};
    r.filename = path.toStdString();
    r.rate = 48000;
    r.must_record = true;
    r.reopen();

    for(int i = 0; i < 100; i++)
    {
      auto silence = block(2, 100, 0.);
      r.write(100, silence);
    }

    SECTION("a source heard late has more channels than the default")
    {
      auto quad = block(4, 100, 0.5);
      r.write(100, quad);
      auto silence = block(2, 100, 0.);
      r.write(100, silence);
      r.must_record = false;
      CHECK(r.reopen());

      const auto w = read_wav(path);
      CHECK(w.channels == 4);
      REQUIRE(w.samples.size() == 10200 * 4);
      CHECK(w.data_size == w.samples.size() * 2);
      CHECK(w.samples[10000 * 4 - 1] == 0);
      for(int c = 0; c < 4; c++)
        CHECK(w.samples[10000 * 4 + c] != 0);
      CHECK(w.samples.back() == 0);
    }
    SECTION("nothing is heard: the silence is recorded")
    {
      r.must_record = false;
      CHECK(r.reopen());
      const auto w = read_wav(path);
      CHECK(w.channels == 2);
      CHECK(w.samples.size() == 10000 * 2);
    }
  });
}
