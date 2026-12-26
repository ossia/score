// The audio recorder of the recording engine, driven tick by tick as the
// graph drives it: its clock is the node of a box's interval, whose requested
// tokens say which dates of the box each buffer covers.
//
// The input carries, on every sample, the index of that sample since the
// start (plus the channel), so what was recorded says exactly which samples
// it holds:
//  - started at once, it records every sample from the tick it starts in;
//  - before its box plays, nothing;
//  - started on the next bar, its first sample is the bar's;
//  - with a length, it stops on the sample the length ends at;
//  - with its blocks all in use, it counts what it could not record.

#include <atomic>
#include <chrono>
#include <thread>
#include <Recording/Engine/AudioRecorder.hpp>
#include <Recording/Takes/Passes.hpp>
#include <Recording/Takes/WavStreamWriter.hpp>

#include <ossia/dataflow/audio_port.hpp>
#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>

#include <ossia/dataflow/nodes/sound_utils.hpp>

#include <span>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/Recording.hpp>

#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Recording;

namespace
{
constexpr int rate = 48000;
constexpr int buffer = 480; // 10 ms
constexpr int64_t flicks_per_second = 705600000;
constexpr int64_t tick_flicks = flicks_per_second / 100;
constexpr double Q = 352800000.0; // flicks per quarter at 120 bpm

float value(int64_t sample, int channel)
{
  return float(sample * 1e-6 + channel);
}

struct Rig
{
  ossia::execution_state st;
  std::shared_ptr<ossia::nodes::forward_node> clock
      = std::make_shared<ossia::nodes::forward_node>();
  std::shared_ptr<AudioTake> take;
  std::unique_ptr<audio_record_node> node;
  int64_t sample = 0;   // since the start, in the input
  int64_t boxDate = 0;  // where the box is, in flicks
  std::vector<std::vector<float>> recorded;
  //! Channels the source gives
  int channels = 2;
  //! Frames the last channel has in a buffer; -1: all of them
  int lastChannelFrames = -1;
  //! The tempo of the box, and the speed it plays at
  double tempo = 120.;
  double speed = 1.;

  //! Where a date of the box is in its music, in quarters
  double quarters(int64_t date) const { return date / Q * tempo / 120.; }

  explicit Rig(int blocks = 64)
  {
    st.sampleRate = rate;
    st.bufferSize = buffer;
    st.modelToSamplesRatio = double(rate) / flicks_per_second;
    st.samplesToModelRatio = flicks_per_second / double(rate);
    take = std::make_shared<AudioTake>(2, 512, blocks);
    node = std::make_unique<audio_record_node>(take, clock);
    recorded.resize(2);
  }

  //! The meter the box plays in
  ossia::time_signature signature{4, 4};

  //! One buffer; the box plays during it when `plays`, for its first `frames`
  void tick(bool plays, int frames = buffer)
  {
    const int64_t flicks = frames * flicks_per_second / rate;
    auto& in = *node->root_inputs()[0]->target<ossia::audio_port>();
    in.set_channels(channels);
    for(int c = 0; c < channels; c++)
    {
      const int size
          = (c == channels - 1 && lastChannelFrames >= 0) ? lastChannelFrames : buffer;
      in.channel(c).resize(size);
      for(int k = 0; k < size; k++)
        in.channel(c)[k] = value(sample + k, c);
    }

    clock->requested_tokens.clear();
    if(plays)
    {
      ossia::token_request tk;
      tk.prev_date = ossia::time_value{boxDate};
      tk.date = ossia::time_value{boxDate + flicks};
      tk.speed = speed;
      tk.tempo = tempo * speed;
      tk.signature = signature;
      tk.start_sample = 0;
      tk.length_sample = frames;
      tk.musical_start_position = quarters(boxDate);
      tk.musical_end_position = quarters(boxDate + flicks);
      tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
      tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
      clock->requested_tokens.push_back(tk);
      boxDate += flicks;
    }

    node->run(ossia::token_request{}, ossia::exec_state_facade{&st});
    sample += buffer;
  }

  //! What the writer thread would do
  void drain()
  {
    take->drain([&](AudioTake::Block& b) {
      if(int(recorded.size()) < b.channels)
        recorded.resize(b.channels);
      for(int c = 0; c < b.channels; c++)
      {
        const float* p = b.channel(c);
        recorded[c].insert(recorded[c].end(), p, p + b.frames);
      }
    });
  }

  //! The input sample each recorded frame of channel 0 came from
  int64_t sampleOf(std::size_t frame) const
  {
    return std::llround(recorded[0][frame] * 1e6);
  }
};
}

TEST_CASE("Started at once, the recorder records every sample", "[recording][audio]")
{
  Rig r;
  r.take->startRequested = true;
  for(int i = 0; i < 10; i++)
  {
    r.tick(true);
    r.drain();
  }
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();

  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->startDate == 0);
  CHECK(r.take->endDate == 10 * tick_flicks);
  CHECK(r.take->frames == 10 * buffer);
  REQUIRE(r.recorded[0].size() == std::size_t(10 * buffer));
  int wrong = 0;
  for(std::size_t i = 0; i < r.recorded[0].size(); i++)
  {
    wrong += r.sampleOf(i) != int64_t(i);
    wrong += r.recorded[1][i] != value(int64_t(i), 1);
  }
  CHECK(wrong == 0);
  CHECK(r.take->droppedFrames == 0);
}

TEST_CASE("The recorder waits for its box to play", "[recording][audio]")
{
  Rig r;
  r.take->startRequested = true;
  for(int i = 0; i < 5; i++)
    r.tick(false);
  CHECK(r.take->state == AudioTake::Waiting);
  CHECK(r.take->frames == 0);
  for(int i = 0; i < 3; i++)
    r.tick(true);
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();
  REQUIRE(r.recorded[0].size() == std::size_t(3 * buffer));
  CHECK(r.sampleOf(0) == 5 * buffer);
  CHECK(r.take->startDate == 0);
}

TEST_CASE("Started on the next bar, the take begins on the bar's sample", "[recording][audio]")
{
  Rig r;
  // Half a second into the box: the next bar is at 2 s, sample 96000
  for(int i = 0; i < 50; i++)
    r.tick(true);
  r.take->startRate = 1.;
  r.take->startRequested = true;
  for(int i = 0; i < 200; i++)
  {
    r.tick(true);
    r.drain();
  }
  CHECK(r.take->state == AudioTake::Recording);
  // Stopped: the block being filled goes to the writer too
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->startPosition == Catch::Approx(4.));
  CHECK(std::abs(r.take->startDate - int64_t(4 * Q)) <= 1);
  REQUIRE(!r.recorded[0].empty());
  CHECK(r.sampleOf(0) == 2 * rate);
  CHECK(r.sampleOf(r.recorded[0].size() - 1) == 250 * buffer - 1);
}

TEST_CASE("A take with a length stops on the sample it ends at", "[recording][audio]")
{
  Rig r;
  // Started 0.25 s in, one bar long: 2 s, 96000 samples
  for(int i = 0; i < 25; i++)
    r.tick(true);
  r.take->length = int64_t(4 * Q);
  r.take->startRequested = true;
  for(int i = 0; i < 300; i++)
  {
    r.tick(true);
    r.drain();
  }
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->frames == 2 * rate);
  REQUIRE(r.recorded[0].size() == std::size_t(2 * rate));
  CHECK(r.sampleOf(0) == 25 * buffer);
  CHECK(r.sampleOf(r.recorded[0].size() - 1) == 25 * buffer + 2 * rate - 1);
  CHECK(r.take->endDate == r.take->startDate + int64_t(4 * Q));
}

TEST_CASE("A recorder whose blocks are all in use counts what it loses", "[recording][audio]")
{
  Rig r{2}; // two blocks of 512 frames, never given back
  r.take->startRequested = true;
  for(int i = 0; i < 10; i++)
    r.tick(true);
  CHECK(r.take->frames == 2 * 512);
  CHECK(r.take->frames + r.take->droppedFrames == 10 * buffer);
}

TEST_CASE("What a recorder loses is silence where it was", "[recording][audio]")
{
  Rig r{4}; // blocks of 512 frames
  r.take->startRequested = true;
  // The writer is away twice in the take, and at its end. A block is not a
  // buffer long: what is lost starts and ends within buffers.
  for(int i = 0; i < 40; i++)
  {
    r.tick(true);
    const bool away = (i >= 5 && i < 15) || (i >= 22 && i < 28) || i >= 33;
    if(!away)
      r.drain();
  }
  r.drain();
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();

  CHECK(r.take->state == AudioTake::Done);
  const int64_t lost = r.take->droppedFrames;
  CHECK(lost > 3000);
  CHECK(r.take->frames + lost == 40 * buffer);
  REQUIRE(r.recorded[0].size() == std::size_t(40 * buffer));
  // Each frame is its own or silent, on both channels, and as many are silent
  // as were lost (the input is 0 on its first sample only)
  int wrong = 0;
  int64_t silent = 0;
  for(std::size_t i = 1; i < r.recorded[0].size(); i++)
  {
    const float x = r.recorded[0][i];
    const float y = r.recorded[1][i];
    if(x == 0.f && y == 0.f)
      silent++;
    else
      wrong += x != value(int64_t(i), 0) || y != value(int64_t(i), 1);
  }
  CHECK(wrong == 0);
  CHECK(silent == lost);
}

TEST_CASE(
    "A take of a length goes on for what its input gives late",
    "[recording][audio][latency]")
{
  // It ends in the middle of a buffer; what follows is in that buffer, or in
  // several, the box playing or not
  constexpr int64_t frames = 1234;
  const int64_t late = GENERATE(0, 10, 206, 1000);
  const bool plays = GENERATE(true, false);
  CAPTURE(late, plays);
  Rig r;
  r.take->length = frames * flicks_per_second / rate;
  r.node->recordAfterEnd(late, buffer);
  r.take->startRequested = true;
  for(int i = 0; i < 10; i++)
  {
    r.tick(i < 3 || plays);
    r.drain();
    CHECK((r.take->state == AudioTake::Done) == ((i + 1) * buffer >= frames + late));
  }
  // Its dates are those of its length
  CHECK(r.take->startDate == 0);
  CHECK(r.take->endDate == frames * flicks_per_second / rate);
  REQUIRE(r.recorded[0].size() == std::size_t(frames + late));

  // Cut as the session cuts a loop: heard late, it has its whole length
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString whole = dir.filePath("take.wav");
  const QString loop = dir.filePath("loop.wav");
  {
    WavStreamWriter w;
    REQUIRE(w.open(whole.toStdString(), 2, rate, WavStreamWriter::Format::Float32));
    const float* channels[]{r.recorded[0].data(), r.recorded[1].data()};
    REQUIRE(w.write(channels, int64_t(r.recorded[0].size())));
    REQUIRE(w.close());
  }
  REQUIRE(writeWavSegment(
      whole, loop, late, frames, 0, WavStreamWriter::Format::Float32));
  int channels{};
  const auto cut = score::test::read_wav(loop, channels);
  REQUIRE(channels == 2);
  REQUIRE(cut.size() == std::size_t(2 * frames));
  int wrong = 0;
  for(int64_t i = 0; i < frames; i++)
    for(int c = 0; c < 2; c++)
      wrong += cut[2 * i + c] != value(late + i, c);
  CHECK(wrong == 0);
}

TEST_CASE("What is lost at the very end is silence, no block being free", "[recording][audio]")
{
  Rig r{2}; // blocks of 512 frames
  r.take->startRequested = true;
  for(int i = 0; i < 10; i++)
    r.tick(true);
  if(GENERATE(true, false))
  {
    r.take->stopRequested = true;
    r.tick(true);
  }
  else
  {
    REQUIRE(r.node->flushStopped());
  }
  // The writer comes only now
  r.drain();
  r.drain();
  CHECK(r.take->droppedFrames == 10 * buffer - 2 * 512);
  REQUIRE(r.recorded[0].size() == std::size_t(10 * buffer));
  CHECK(r.recorded[1][2 * 512 - 1] == value(2 * 512 - 1, 1));
  CHECK(std::all_of(r.recorded[1].begin() + 2 * 512, r.recorded[1].end(), [](float x) {
    return x == 0.f;
  }));
}

TEST_CASE(
    "A take whose box ends goes on for what its input gives late",
    "[recording][audio][latency][idle]")
{
  // The box ends with a buffer or within it, and may not play for a tick before
  const int last = GENERATE(buffer, 100);
  const int64_t late = GENERATE(10, 700, 2000);
  const bool gap = GENERATE(false, true);
  CAPTURE(last, late, gap);
  Rig r;
  r.node->recordAfterEnd(late, buffer);
  r.take->startRequested = true;
  r.tick(true);
  if(gap)
    r.tick(false);
  r.tick(true);
  r.tick(true, last);
  const int64_t end = r.sample - buffer + last;
  for(int i = 0; i < 10; i++)
  {
    r.tick(false);
    r.drain();
  }
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->endDate == 2 * tick_flicks + last * flicks_per_second / rate);
  // The gap is not the take's, as without what is late
  const int64_t in_box = 2 * buffer + last;
  REQUIRE(r.recorded[0].size() == std::size_t(in_box + late));
  int wrong = 0;
  for(int64_t i = 0; i < in_box + late; i++)
  {
    const int64_t from = i < buffer || !gap ? i : i + buffer;
    wrong += r.recorded[1][i] != value(from, 1);
  }
  CHECK(wrong == 0);
  CHECK(r.sampleOf(std::size_t(in_box)) == end);
}

TEST_CASE("A take whose box goes back round has what its input gives late", "[recording][audio][latency][seek]")
{
  // It jumps at the next tick, or after one it did not play in; at the end of a
  // buffer or within it
  const int last = GENERATE(buffer, 100);
  const bool gap = GENERATE(false, true);
  const int64_t late = GENERATE(10, 700, 2000);
  CAPTURE(last, gap, late);
  Rig r;
  r.node->recordAfterEnd(late, buffer);
  r.take->startRequested = true;
  r.tick(true);
  r.tick(true);
  r.tick(true, last);
  if(gap)
    r.tick(false);
  r.boxDate = 0;
  for(int i = 0; i < 8; i++)
    r.tick(true);
  r.drain();
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->endDate == 2 * tick_flicks + last * flicks_per_second / rate);
  // The input goes on from the last frame of the take, whatever the box does
  const int64_t frames = 2 * buffer + last + late;
  REQUIRE(r.recorded[0].size() == std::size_t(frames));
  int wrong = 0;
  for(int64_t i = 0; i < frames; i++)
    wrong += r.recorded[1][i] != value(i, 1);
  CHECK(wrong == 0);
}

TEST_CASE("Bars that are not a whole number of frames are recorded to their last one", "[recording][audio][latency][tempo]")
{
  const double tempo = GENERATE(140., 133., 97.3);
  const int64_t latency = GENERATE(0, 4800);
  const int bars = GENERATE(1, 3);
  // At once, or from the next bar line, which may not be on a frame either
  const double from_line = GENERATE(0., 1.);
  CAPTURE(tempo, latency, bars, from_line);
  Rig r;
  r.tempo = tempo;
  r.node->recordAfterEnd(latency + 2, buffer);
  r.take->startRate = from_line;
  r.take->lengthBars = bars;
  r.tick(true);
  r.take->startRequested = true;
  for(int i = 0; i < 2000 && r.take->state != AudioTake::Done; i++)
  {
    r.tick(true);
    r.drain();
  }
  REQUIRE(r.take->state == AudioTake::Done);
  // The frames the session cuts the last pass of a bar at
  const auto frame_of
      = [&](double b) { return std::llround(b * 4. * 60. / tempo * rate); };
  CHECK(
      int64_t(r.recorded[0].size()) >= frame_of(bars - 1) + latency + frame_of(1.));
}

TEST_CASE("Asked to stop, a take ends at once whatever its input gives late", "[recording][audio][latency]")
{
  Rig r;
  r.take->length = 10 * tick_flicks;
  r.node->recordAfterEnd(5 * buffer, buffer);
  r.take->startRequested = true;
  // Within its length, or after it
  const int ticks = GENERATE(4, 12);
  CAPTURE(ticks);
  for(int i = 0; i < ticks; i++)
    r.tick(true);
  CHECK(r.take->state == AudioTake::Recording);
  r.take->stopRequested = true;
  r.tick(true);
  r.tick(true);
  r.drain();
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->endDate == std::min(ticks, 10) * tick_flicks);
  CHECK(r.recorded[0].size() == std::size_t(ticks * buffer));
}

TEST_CASE("A seek of the box ends the take where it was", "[recording][audio][seek]")
{
  Rig r;
  r.take->startRequested = true;
  for(int i = 0; i < 10; i++)
    r.tick(true);
  // The box is put elsewhere: what follows is not the take's
  r.boxDate += 50 * tick_flicks;
  r.tick(true);
  r.tick(true);
  r.drain();
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->endDate == 10 * tick_flicks);
  CHECK(r.take->frames == 10 * buffer);
  REQUIRE(r.recorded[0].size() == std::size_t(10 * buffer));
  CHECK(r.sampleOf(10 * buffer - 1) == 10 * buffer - 1);
}

TEST_CASE("A take ends when its box stops playing, and not for one tick without it", "[recording][audio][idle]")
{
  Rig r;
  r.take->startRequested = true;
  for(int i = 0; i < 6; i++)
    r.tick(true);
  // One tick without the box (it is between two of its tokens): still recording
  r.tick(false);
  CHECK(r.take->state == AudioTake::Recording);
  r.tick(true);
  CHECK(r.take->state == AudioTake::Recording);
  // The box over
  r.tick(false);
  r.tick(false);
  r.drain();
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->endDate == 7 * tick_flicks);
  CHECK(r.recorded[0].size() == std::size_t(7 * buffer));
}

TEST_CASE("Bars are the box's: at 90, a take of one bar from the next bar", "[recording][audio][tempo]")
{
  Rig r;
  r.tempo = 90.;
  r.take->startRate = 1.;
  r.take->lengthBars = 1.;
  // A bar at 90 is 4 quarters of 2/3 s: 8/3 s. From 0.5 s in, the next bar
  // line is at 8/3 s, the take ends at 16/3 s.
  for(int i = 0; i < 50; i++)
    r.tick(true);
  r.take->startRequested = true;
  for(int i = 0; i < 600 && r.take->state != AudioTake::Done; i++)
  {
    r.tick(true);
    r.drain();
  }
  REQUIRE(r.take->state == AudioTake::Done);
  const int64_t bar = flicks_per_second * 8 / 3;
  // Within a sample
  CHECK(std::abs(r.take->startDate - bar) <= flicks_per_second / rate);
  CHECK(std::abs(r.take->endDate - 2 * bar) <= flicks_per_second / rate);
  CHECK(r.take->startPosition == Catch::Approx(4.).margin(1e-3));
  CHECK(r.take->tempo == Catch::Approx(90.));
  CHECK(!r.take->tempoChanged);
  // 8/3 s of frames
  CHECK(std::abs(int64_t(r.recorded[0].size()) - int64_t(rate) * 8 / 3) <= 2);
  // From the frame the bar line is on
  CHECK(std::abs(r.sampleOf(0) - int64_t(rate) * 8 / 3) <= 1);
}

TEST_CASE("Counted in, a take lets the nearest bar line go by", "[recording][audio][countin]")
{
  // Asked a quarter before a bar line: counted in for one bar, it starts on
  // the line after; not counted in, on that line.
  for(double lead : {0., 1.})
  {
    Rig r;
    r.take->startRate = 1.;
    r.take->leadBars = lead;
    // 1.5 s in: 3 quarters, a quarter before the bar line at 2 s
    for(int i = 0; i < 150; i++)
      r.tick(true);
    r.take->startRequested = true;
    for(int i = 0; i < 500 && r.take->state != AudioTake::Recording; i++)
      r.tick(true);
    REQUIRE(r.take->state == AudioTake::Recording);
    INFO("lead " << lead);
    CHECK(r.take->startDate == (lead > 0. ? 4 : 2) * flicks_per_second);
  }
}

TEST_CASE("A take says when the tempo or the speed changed, not that they are not 120 and 1", "[recording][audio][tempo]")
{
  {
    // 90 all along: nothing to say
    Rig r;
    r.tempo = 90.;
    r.take->startRequested = true;
    for(int i = 0; i < 10; i++)
      r.tick(true);
    CHECK(!r.take->tempoChanged);
    CHECK(r.take->tempo == Catch::Approx(90.));
  }
  {
    // A box played at half speed all along: 60, and nothing to say either
    Rig r;
    r.speed = 0.5;
    r.take->startRequested = true;
    for(int i = 0; i < 10; i++)
      r.tick(true);
    CHECK(!r.take->tempoChanged);
    CHECK(r.take->tempo == Catch::Approx(60.));
  }
  {
    Rig r;
    r.take->startRequested = true;
    for(int i = 0; i < 5; i++)
      r.tick(true);
    CHECK(!r.take->tempoChanged);
    r.tempo = 100.;
    for(int i = 0; i < 5; i++)
      r.tick(true);
    CHECK(r.take->tempoChanged);
    // The one it started at
    CHECK(r.take->tempo == Catch::Approx(120.));
  }
  {
    Rig r;
    r.take->startRequested = true;
    for(int i = 0; i < 5; i++)
      r.tick(true);
    r.speed = 2.;
    for(int i = 0; i < 5; i++)
      r.tick(true);
    CHECK(r.take->tempoChanged);
  }
}

TEST_CASE("A source of more channels than a block was sized for is recorded whole, in smaller blocks", "[recording][audio][channels]")
{
  Rig r;
  r.channels = 16;
  r.take->startRequested = true;
  for(int i = 0; i < 40; i++)
  {
    r.tick(true);
    r.drain();
  }
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();
  CHECK(r.take->activeChannels == 16);
  CHECK(r.take->lostChannels == 0);
  CHECK(r.take->droppedFrames == 0);
  REQUIRE(r.recorded.size() == 16);
  const std::size_t frames = r.recorded[0].size();
  REQUIRE(frames >= std::size_t(40 * buffer));
  for(int c = 0; c < 16; c++)
  {
    REQUIRE(r.recorded[c].size() == frames);
    int64_t wrong = 0;
    for(std::size_t k = 0; k < frames; k++)
      wrong += std::abs(r.recorded[c][k] - value(int64_t(k), c)) > 1e-4;
    INFO("channel " << c);
    CHECK(wrong == 0);
  }
}

TEST_CASE("Channels beyond the most a take keeps are counted, the others recorded", "[recording][audio][channels]")
{
  // The setting: as many as asked, fewer or more than the default
  for(int most : {64, 4, 100})
  {
    INFO("most " << most);
    Rig r;
    r.take->maxChannels = most;
    r.channels = most + 6;
    r.take->startRequested = true;
    for(int i = 0; i < 4; i++)
    {
      r.tick(true);
      r.drain();
    }
    r.take->stopRequested = true;
    r.tick(true);
    r.drain();
    CHECK(r.take->activeChannels == most);
    CHECK(r.take->lostChannels == 6);
    REQUIRE(int(r.recorded.size()) == most);
    CHECK(r.recorded[0].size() >= std::size_t(4 * buffer));
    CHECK(std::abs(r.recorded[most - 1][10] - value(10, most - 1)) < 1e-4);
  }
}

TEST_CASE("A channel shorter than the buffer is recorded with silence after it", "[recording][audio][channels]")
{
  Rig r;
  r.lastChannelFrames = buffer / 2;
  r.take->startRequested = true;
  for(int i = 0; i < 4; i++)
  {
    r.tick(true);
    r.drain();
  }
  r.take->stopRequested = true;
  r.tick(true);
  r.drain();
  REQUIRE(r.recorded.size() == 2);
  REQUIRE(r.recorded[1].size() >= std::size_t(4 * buffer));
  int64_t wrong = 0;
  for(int k = 0; k < 4 * buffer; k++)
  {
    const float expected = (k % buffer) < buffer / 2 ? value(k, 1) : 0.f;
    wrong += std::abs(r.recorded[1][k] - expected) > 1e-4;
  }
  CHECK(wrong == 0);
  // The whole channel beside it is untouched
  for(int k = 0; k < 4 * buffer; k++)
    wrong += std::abs(r.recorded[0][k] - value(k, 0)) > 1e-4;
  CHECK(wrong == 0);
}

// A sound is set to loop and given its loop length by two commands, which a
// tick can fall between: looping without a length yet reads the plain sound.
TEST_CASE("A sound looping without a loop length yet is read as the plain sound", "[sound][loop]")
{
  constexpr int64_t len = 64;
  std::vector<float> left(len);
  for(int64_t i = 0; i < len; i++)
    left[i] = 1.f + i;
  ossia::audio_span<float> data;
  data.push_back(std::span<const float>(left.data(), len));

  constexpr int64_t n = 16;
  for(int64_t start : {int64_t(0), int64_t(8), len - 4})
  {
    std::vector<float> out_l(n, -1.f);
    float* out[1] = {out_l.data()};
    ossia::read_audio_from_buffer<float>(data, start, n, 0, 0, true, out);
    for(int64_t k = 0; k < n; k++)
    {
      const int64_t pos = start + k;
      CHECK(out_l[k] == (pos < len ? left[pos] : 0.f));
    }
  }
}

TEST_CASE("A take that starts and ends inside buffers keeps the samples it covers", "[recording][audio][cut]")
{
  Rig r;
  // Past sample 24000: the next 1/32 of a bar (3000 frames) is 27000, inside
  // the buffer from 26880
  for(int i = 0; i < 51; i++)
    r.tick(true);
  r.take->startRate = 32.;
  // 2500 frames long: it ends at 29500, inside the buffer from 29280
  r.take->length = 2500 * flicks_per_second / rate;
  r.take->startRequested = true;
  for(int i = 0; i < 20; i++)
  {
    r.tick(true);
    r.drain();
  }
  CHECK(r.take->state == AudioTake::Done);
  CHECK(r.take->startDate == 27000 * flicks_per_second / rate);
  CHECK(r.take->frames == 2500);
  REQUIRE(r.recorded[0].size() == 2500u);
  CHECK(r.sampleOf(0) == 27000);
  CHECK(r.sampleOf(2499) == 29499);
  int wrong = 0;
  for(std::size_t i = 0; i < r.recorded[0].size(); i++)
    wrong += r.sampleOf(i) != int64_t(27000 + i);
  CHECK(wrong == 0);
}

TEST_CASE("A meter that changes while a take records is said", "[recording][audio][meter]")
{
  Rig r;
  r.take->startRequested = true;
  for(int i = 0; i < 20; i++)
    r.tick(true);
  CHECK(!r.take->meterChanged);
  r.signature = ossia::time_signature{3, 4};
  for(int i = 0; i < 5; i++)
    r.tick(true);
  CHECK(r.take->meterChanged);
  CHECK(r.take->meterNumerator == 4);
}

TEST_CASE("A recorder stopped from another thread gives the block it was filling, and no more", "[recording][audio][flush]")
{
  {
    Rig r;
    r.take->startRequested = true;
    // 1440 frames: two blocks of 512 handed over, 416 in the one being filled
    for(int i = 0; i < 3; i++)
      r.tick(true);
    r.drain();
    CHECK(r.recorded[0].size() == 1024u);
    REQUIRE(r.node->flushStopped());
    r.drain();
    CHECK(r.recorded[0].size() == 1440u);
    // Still run by the engine: nothing more
    for(int i = 0; i < 5; i++)
      r.tick(true);
    r.drain();
    CHECK(r.recorded[0].size() == 1440u);
    CHECK(r.take->frames == 1440);
  }
  // While the engine runs it on its own thread
  for(int attempt = 0; attempt < 20; attempt++)
  {
    Rig r;
    r.take->startRequested = true;
    std::atomic<bool> go{true};
    std::thread engine{[&] {
      for(int i = 0; i < 50 && go; i++)
        r.tick(true);
    }};
    std::this_thread::sleep_for(std::chrono::microseconds(50 * attempt));
    REQUIRE(r.node->flushStopped());
    go = false;
    engine.join();
    r.drain();
    // Every frame recorded is handed over once, in order
    INFO("attempt " << attempt);
    CHECK(int64_t(r.recorded[0].size()) == r.take->frames);
    int wrong = 0;
    for(std::size_t i = 0; i < r.recorded[0].size(); i++)
      wrong += r.sampleOf(i) != int64_t(i);
    CHECK(wrong == 0);
  }
}
