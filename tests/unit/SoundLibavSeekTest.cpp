// Positioning the libav streaming sound node: seeks have to land where they
// are asked to, and fetch_audio() has to read from its `start` argument rather
// than from wherever the demuxer happens to sit.
//
// The fixture is a ramp, sample[i] == i / frames, so a sample read back names
// the file frame it came from.

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/sound_libav.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/libav.hpp>
#include <ossia/detail/thread.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_all.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

namespace
{
constexpr int rate = 44100;
constexpr int64_t frames = int64_t(rate) * 10;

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

//! 32-bit float mono, sample[i] = i / frames.
void make_ramp(const QString& path)
{
  const quint32 data_size = quint32(frames * 4);
  QByteArray out;
  out.append("RIFF");
  u32(out, 36 + data_size);
  out.append("WAVE");
  out.append("fmt ");
  u32(out, 16);
  u16(out, 3); // IEEE float
  u16(out, 1);
  u32(out, rate);
  u32(out, rate * 4);
  u16(out, 4);
  u16(out, 32);
  out.append("data");
  u32(out, data_size);

  out.reserve(out.size() + data_size);
  for(int64_t i = 0; i < frames; i++)
  {
    const float v = float(double(i) / double(frames));
    const char* p = reinterpret_cast<const char*>(&v);
    out.append(p, 4);
  }

  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(out) == out.size());
}

//! The file frame a sample value came from.
double frame_of(double value)
{
  return value * double(frames);
}
} // namespace

TEST_CASE("a libav seek lands where it was asked to", "[libav][seek]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);

  ossia::libav_handle h;
  h.open(path.toStdString(), 0, 0);
  REQUIRE(bool(h));
  REQUIRE(h.rate() == rate);

  auto* packet = av_packet_alloc();
  auto* frame = av_frame_alloc();

  //! Seeks, then returns the timestamp of the first frame decoded after it.
  auto seek_and_tell = [&](double seconds) -> int64_t {
    const int64_t flicks = int64_t(ossia::flicks_per_second<double> * seconds);
    if(!ossia::seek_to_flick(h.format, h.codec, h.stream, flicks, AVSEEK_FLAG_BACKWARD))
      return -1;

    while(av_read_frame(h.format, packet) >= 0)
    {
      if(packet->stream_index != h.stream->index)
      {
        av_packet_unref(packet);
        continue;
      }
      if(avcodec_send_packet(h.codec, packet) == 0
         && avcodec_receive_frame(h.codec, frame) == 0)
      {
        const int64_t pts = frame->best_effort_timestamp;
        av_packet_unref(packet);
        return pts;
      }
      av_packet_unref(packet);
    }
    return -1;
  };

  // Landing at or just before the target is the contract.
  for(double seconds : {1.0, 5.0, 9.0, 2.5})
  {
    const int64_t pts = seek_and_tell(seconds);
    const int64_t want = int64_t(seconds * rate);
    INFO("seeking to " << seconds << " s, i.e. frame " << want);
    REQUIRE(pts >= 0);
    CHECK(pts <= want);
    CHECK(want - pts < 8192);
  }

  av_frame_free(&frame);
  av_packet_free(&packet);
}

TEST_CASE("sound_libav reads from where it is asked", "[libav][seek]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);

  ossia::libav_handle h;
  h.open(path.toStdString(), 0, rate);
  REQUIRE(bool(h));

  ossia::nodes::sound_libav snd;
  snd.set_sound(std::move(h));

  constexpr int N = 128;
  std::vector<double> buf(N);
  double* out[1] = {buf.data()};

  //! Reads N samples at `start` and says which file frame they came from.
  auto read_at = [&](int64_t start) {
    std::fill(buf.begin(), buf.end(), -1.);
    snd.fetch_audio(start, N, out);
    return frame_of(buf[0]);
  };

  SECTION("sequentially, as raw_stretcher walks it")
  {
    for(int i = 0; i < 6; i++)
      CHECK(read_at(int64_t(i) * N) == Catch::Approx(double(i * N)).margin(1.0));
  }

  SECTION("after a jump forward")
  {
    CHECK(read_at(rate) == Catch::Approx(double(rate)).margin(1.0));
    CHECK(read_at(5 * rate) == Catch::Approx(double(5 * rate)).margin(1.0));
  }

  SECTION("after a jump backward")
  {
    read_at(5 * rate);
    CHECK(read_at(rate) == Catch::Approx(double(rate)).margin(1.0));
    CHECK(read_at(0) == Catch::Approx(0.).margin(1.0));
  }

  SECTION("re-reading just behind, as repitch does every buffer")
  {
    // src_process consumes fewer frames than it is handed, so the next fetch
    // asks for a position inside what the last one returned.
    const int64_t base = 40 * N;
    read_at(base);
    for(int back : {17, 64, 100, 127})
    {
      const int64_t s = base + N - back;
      INFO("re-reading " << back << " samples behind");
      CHECK(read_at(s) == Catch::Approx(double(s)).margin(1.0));
    }
  }

  SECTION("at arbitrary positions")
  {
    for(int64_t s : {int64_t(1), int64_t(4097), int64_t(123457), int64_t(7 * rate + 13),
                     int64_t(3 * rate)})
    {
      INFO("start " << s);
      CHECK(read_at(s) == Catch::Approx(double(s)).margin(1.0));
    }
  }

  SECTION("every sample of a block, not just its first")
  {
    constexpr int64_t s = 2 * rate + 555;
    std::fill(buf.begin(), buf.end(), -1.);
    snd.fetch_audio(s, N, out);
    for(int k = 0; k < N; k++)
    {
      INFO("offset " << k);
      REQUIRE(frame_of(buf[k]) == Catch::Approx(double(s + k)).margin(1.0));
    }
  }

  SECTION("backward playback reads the span ending at start, reversed")
  {
    constexpr int64_t s = 6 * rate;
    std::fill(buf.begin(), buf.end(), -1.);
    snd.fetch_audio_backward(s, N, out);

    // buf[0] is `start`, walking down to start - N + 1.
    for(int k = 0; k < N; k++)
    {
      INFO("offset " << k);
      REQUIRE(frame_of(buf[k]) == Catch::Approx(double(s - k)).margin(1.0));
    }
  }

  SECTION("large reads cross the prepared window in either direction")
  {
    constexpr int count = 100000;
    std::vector<float> samples(count);
    float* dest[] = {samples.data()};
    snd.fetch_audio(rate, count, dest);
    for(int k = 0; k < count; k += 511)
      REQUIRE(frame_of(samples[k]) == Catch::Approx(rate + k).margin(1.));
    snd.fetch_audio_backward(rate + count - 1, count, dest);
    for(int k = 0; k < count; k += 511)
      REQUIRE(frame_of(samples[k]) == Catch::Approx(rate + count - 1 - k).margin(1.));
  }

  SECTION("past the end gives silence rather than whatever was there")
  {
    std::fill(buf.begin(), buf.end(), -1.);
    snd.fetch_audio(frames + 10 * rate, N, out);
    for(int k = 0; k < N; k++)
      REQUIRE(buf[k] == 0.);
  }
}

TEST_CASE("sound_libav returns the old decoder to the swapping command", "[libav][seek]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);

  bool released = false;
  ossia::libav_handle h;
  h.open(path.toStdString(), 0, rate);
  REQUIRE(bool(h));
  REQUIRE_FALSE(h.io_owner);
  h.io_owner = &released;
  h.io_free = [](void* owner) { *static_cast<bool*>(owner) = true; };

  using node = ossia::nodes::sound_libav;
  node snd;
  snd.set_sound(std::move(h));
  constexpr int graph_rate = 48000;
  constexpr int offset = 2 * graph_rate;
  double sample{};
  double* out[] = {&sample};
  snd.fetch_audio(offset, 1, out);
  CHECK(frame_of(sample) == Catch::Approx(offset).margin(1.));

  REQUIRE_FALSE(node::prepare_sound(path.toStdString(), 1, graph_rate));
  auto replacement = node::prepare_sound(path.toStdString(), 0, graph_rate);
  REQUIRE(replacement);
  snd.swap_sound(replacement);
  REQUIRE(replacement);
  CHECK_FALSE(released);
  snd.fetch_audio(offset, 1, out);
  CHECK(frame_of(sample) == Catch::Approx(2 * rate).margin(2.));

  replacement.reset();
  CHECK(released);
  snd.swap_sound(replacement);
  CHECK(snd.channels() == 0);
  snd.swap_sound(replacement);
  snd.fetch_audio(offset + 1, 1, out);
  CHECK(frame_of(sample) == Catch::Approx(2 * rate + 1).margin(2.));
}

TEST_CASE("sound_libav positions in the rate it outputs at", "[libav][seek]")
{
  // The handle resamples to the graph's rate, so positions count in that rate.
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);

  constexpr int graph_rate = 48000;
  ossia::libav_handle h;
  h.open(path.toStdString(), 0, graph_rate);
  REQUIRE(bool(h));
  CHECK(h.rate() == rate);
  CHECK(h.out_rate() == graph_rate);

  ossia::nodes::sound_libav snd;
  snd.set_sound(std::move(h));
  // Duration is in the output rate too, or it will not line up with them.
  CHECK(
      double(snd.duration())
      == Catch::Approx(double(frames) * graph_rate / rate).margin(64.));

  constexpr int N = 128;
  std::vector<double> buf(N);
  double* out[1] = {buf.data()};

  for(int64_t s : {int64_t(0), int64_t(graph_rate), int64_t(5 * graph_rate),
                   int64_t(123457)})
  {
    std::fill(buf.begin(), buf.end(), -1.);
    snd.fetch_audio(s, N, out);
    // Output sample s corresponds to file frame s * rate / graph_rate.
    const double want = double(s) * rate / graph_rate;
    INFO("output sample " << s);
    CHECK(frame_of(buf[0]) == Catch::Approx(want).margin(2.0));
  }
}

TEST_CASE("sound_libav restarts inside a buffer", "[libav][restart]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);
  ossia::libav_handle h;
  h.open(path.toStdString(), 0, 0);
  REQUIRE(bool(h));
  ossia::nodes::sound_libav snd;
  snd.set_sound(std::move(h));

  constexpr int buffer = 512;
  const double per_sample = ossia::flicks_per_second<double> / rate;
  ossia::execution_state e;
  e.bufferSize = buffer;
  e.sampleRate = rate;
  e.modelToSamplesRatio = 1. / per_sample;
  e.samplesToModelRatio = per_sample;

  auto& out = *snd.root_outputs()[0]->target<ossia::audio_port>();
  const auto play = [&](int64_t from, int start, int length, bool jump) {
    ossia::token_request tk;
    tk.prev_date = ossia::time_value{int64_t(from * per_sample)};
    tk.date = ossia::time_value{int64_t((from + length) * per_sample)};
    tk.offset = ossia::time_value{int64_t(start * per_sample)};
    tk.speed = 1.;
    tk.tempo = 120.;
    tk.start_sample = start;
    tk.length_sample = length;
    tk.discontinuity = jump;
    static_cast<ossia::graph_node&>(snd).run(tk, ossia::exec_state_facade{&e});
  };
  play(0, 0, buffer, true);
  play(buffer, 0, buffer, false);
  out.get().clear();
  play(2 * buffer, 0, 300, false);
  play(0, 300, 100, true);
  play(100000, 400, 112, true);

  REQUIRE(out.channels() == 1);
  REQUIRE(out.channel(0).size() >= buffer);
  const auto at = [&](int i) { return std::lround(frame_of(out.channel(0)[i])); };
  for(int i = 0; i < 300; i++)
    REQUIRE(std::abs(at(i) - (2 * buffer + i)) <= 1);
  for(int i = 0; i < 100; i++)
    REQUIRE(std::abs(at(300 + i) - i) <= 1);
  for(int i = 0; i < 112; i++)
    REQUIRE(std::abs(at(400 + i) - (100000 + i)) <= 1);
}

TEST_CASE("sound_libav goes back over its loops", "[libav][loop]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);
  ossia::libav_handle h;
  h.open(path.toStdString(), 0, 0);
  REQUIRE(bool(h));
  ossia::nodes::sound_libav snd;
  snd.set_sound(std::move(h));
  snd.set_loop_info({}, {}, true);
  snd.m_loop_duration_samples = 100;
  snd.m_start_offset_samples = 5000;

  std::vector<double> buf(512);
  double* out[1] = {buf.data()};
  snd.fetch_audio_backward(130, 512, out);
  for(int i = 0; i < 512; i++)
    REQUIRE(std::lround(frame_of(buf[i])) == 5000 + (((130 - i) % 100) + 100) % 100);
}

TEST_CASE("sound_libav repeats a few samples", "[libav][loop]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  const int loop = GENERATE(1, 10, 100, 230);
  const bool backwards = GENERATE(false, true);
  CAPTURE(loop, backwards);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.path() + "/ramp.wav";
  make_ramp(path);
  ossia::libav_handle h;
  h.open(path.toStdString(), 0, 0);
  REQUIRE(bool(h));
  auto snd = std::make_shared<ossia::nodes::sound_libav>();
  snd->set_sound(std::move(h));

  constexpr int buffer = 512;
  constexpr int begin = 100000;
  const auto at = [](int64_t n) {
    return ossia::time_value{n * (ossia::flicks_per_second<int64_t> / rate)};
  };
  ossia::execution_state e;
  e.bufferSize = buffer;
  e.sampleRate = rate;
  e.modelToSamplesRatio = double(rate) / ossia::flicks_per_second<double>;
  e.samplesToModelRatio = ossia::flicks_per_second<double> / rate;

  // As sound_process::set_repeat does
  snd->m_repeat_start = at(begin);
  snd->m_repeat_duration = at(loop);
  auto& out = *snd->root_outputs()[0]->target<ossia::audio_port>();
  // Back from the end of the third pass
  int64_t date = backwards ? 3 * loop : 0;
  for(int k = 0; k < 40; k++)
  {
    ossia::token_request tk;
    tk.prev_date = at(begin + ((date % loop) + loop) % loop);
    tk.date = tk.prev_date + at(backwards ? -buffer : buffer);
    tk.speed = backwards ? -1. : 1.;
    tk.tempo = 120.;
    tk.start_sample = 0;
    tk.length_sample = buffer;
    tk.discontinuity = k == 0;
    out.get().clear();
    static_cast<ossia::graph_node&>(*snd).run(tk, ossia::exec_state_facade{&e});
    REQUIRE(out.channels() == 1);
    int wrong = 0;
    for(int i = 0; i < buffer; i++)
    {
      const int64_t n = backwards ? date - 1 - i : date + i;
      wrong += std::lround(frame_of(out.channel(0)[i])) != begin + ((n % loop) + loop) % loop;
    }
    REQUIRE(wrong == 0);
    date += backwards ? -buffer : buffer;
  }
}
