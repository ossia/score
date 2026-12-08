// ossia::audio_ring and ossia::audio_bridge: audio between two clocks.

#include "AllocCounter.hpp"

#include <ossia/audio/audio_bridge.hpp>
#include <ossia/audio/audio_ring.hpp>
#include <ossia/audio/bridged_audio_parameter.hpp>
#include <ossia/dataflow/audio_port.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>

#include <catch2/catch_all.hpp>

#include <atomic>
#include <cmath>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

namespace
{
struct planar
{
  std::vector<std::vector<float>> data;
  std::vector<float*> ptrs;
  planar(int ch, int n)
      : data(ch, std::vector<float>(n))
  {
    for(auto& d : data)
      ptrs.push_back(d.data());
  }
  std::span<float* const> out() { return {ptrs.data(), ptrs.size()}; }
  std::span<const float* const> in()
  {
    return {const_cast<const float* const*>(ptrs.data()), ptrs.size()};
  }
};
}

TEST_CASE("audio_ring keeps the frame sequence across any block sizes", "[audio_bridge]")
{
  ossia::audio_ring ring;
  ring.allocate(2, 64, 64);

  std::mt19937 rng{42};
  std::uniform_int_distribution<int> wblock{1, 200};
  std::uniform_int_distribution<int> rblock{1, 300};

  float next_write = 0.f;
  float next_read = 0.f;
  for(int iter = 0; iter < 2000; iter++)
  {
    const int w = wblock(rng);
    if(ring.available() + w + 64 < ring.capacity_frames())
    {
      planar p{2, w};
      for(int i = 0; i < w; i++)
      {
        p.data[0][i] = next_write + i;
        p.data[1][i] = -(next_write + i);
      }
      REQUIRE(ring.write(p.in(), w) == w);
      next_write += w;
    }

    const int r = rblock(rng);
    planar o{2, r};
    const int got = ring.read(o.out(), r);
    for(int i = 0; i < got; i++)
    {
      REQUIRE(o.data[0][i] == next_read + i);
      REQUIRE(o.data[1][i] == -(next_read + i));
    }
    next_read += got;
    REQUIRE(ring.available() == int64_t(next_write - next_read));
  }
  REQUIRE(ring.dropped_frames() == 0);
  REQUIRE_FALSE(ring.take_discontinuity());
}

TEST_CASE("audio_ring drops and flags what does not fit", "[audio_bridge]")
{
  ossia::audio_ring ring;
  ring.allocate(1, 16, 4);
  planar p{1, 100};
  for(int i = 0; i < 100; i++)
    p.data[0][i] = i;

  REQUIRE(ring.write(p.in(), 100) == 64);
  REQUIRE(ring.dropped_frames() == 36);
  REQUIRE(ring.available() == 64);

  planar o{1, 64};
  REQUIRE(ring.read(o.out(), 64) == 64);
  REQUIRE(o.data[0][63] == 63.f);
  REQUIRE_FALSE(ring.take_discontinuity());

  REQUIRE(ring.write(p.in(), 10) == 10);
  REQUIRE(ring.read(o.out(), 10) == 10);
  REQUIRE(ring.take_discontinuity());
  REQUIRE_FALSE(ring.take_discontinuity());
}

TEST_CASE("audio_ring skip and clear return every chunk to the writer", "[audio_bridge]")
{
  ossia::audio_ring ring;
  ring.allocate(1, 16, 4);
  planar p{1, 64};
  for(int k = 0; k < 10; k++)
  {
    REQUIRE(ring.write(p.in(), 64) == 64);
    REQUIRE(ring.skip(10) == 10);
    ring.clear();
    REQUIRE(ring.available() == 0);
  }
  REQUIRE(ring.dropped_frames() == 0);
}

TEST_CASE("audio_ring between two threads loses nothing", "[audio_bridge]")
{
  ossia::audio_ring ring;
  ring.allocate(1, 128, 32);
  constexpr int total = 2'000'000;
  std::atomic_bool failed{};

  std::thread writer{[&] {
    std::mt19937 rng{1};
    std::uniform_int_distribution<int> block{1, 300};
    int n = 0;
    std::vector<float> buf(300);
    while(n < total)
    {
      const int w = std::min(block(rng), total - n);
      if(ring.writable_frames() < w)
      {
        std::this_thread::yield();
        continue;
      }
      for(int i = 0; i < w; i++)
        buf[i] = float(n + i);
      const float* p = buf.data();
      if(ring.write(std::span<const float* const>(&p, 1), w) != w)
        failed = true;
      n += w;
    }
  }};

  std::mt19937 rng{2};
  std::uniform_int_distribution<int> block{1, 400};
  std::vector<float> buf(400);
  int n = 0;
  while(n < total && !failed)
  {
    float* p = buf.data();
    const int got = ring.read(std::span<float* const>(&p, 1), block(rng));
    for(int i = 0; i < got; i++)
      if(buf[i] != float(n + i))
        failed = true;
    n += got;
  }
  writer.join();
  REQUIRE_FALSE(failed);
  REQUIRE(n == total);
  REQUIRE(ring.dropped_frames() == 0);
}

namespace
{
//! Runs a writer and a reader on simulated clocks.
struct clock_sim
{
  ossia::audio_bridge& bridge;
  double writer_rate;
  double reader_rate;
  double drift;
  int writer_block;
  int reader_block;
  double jitter{};
  double freq{440.};

  clock_sim(
      ossia::audio_bridge& b, double wr, double rr, double d, int wb, int rb, double j)
      : bridge{b}
      , writer_rate{wr}
      , reader_rate{rr}
      , drift{d}
      , writer_block{wb}
      , reader_block{rb}
      , jitter{j}
  {
  }

  double t_w{}, t_r{};
  int64_t written{};
  int64_t w_blocks{}, r_blocks{};
  std::vector<float> wbuf;
  std::vector<float> rbuf;
  std::vector<float> history;
  std::mt19937 rng{7};
  double stall_at{-1.}, stall_for{};
  bool record{};

  void run_until(double t_end)
  {
    wbuf.resize(writer_block);
    rbuf.resize(reader_block);
    std::uniform_real_distribution<double> jit{0., 1.};
    const double w_period = writer_block / (writer_rate * (1. + drift));
    const double r_period = reader_block / reader_rate;
    auto w_time = [&](int64_t k) {
      return (k + 1) * w_period + jitter * w_period * jit(rng);
    };
    double next_w = std::max(t_w, w_time(w_blocks));
    double next_r = (r_blocks + 1) * r_period;
    while(std::min(next_w, next_r) < t_end)
    {
      if(next_w <= next_r)
      {
        t_w = next_w;
        if(!(stall_at >= 0. && t_w >= stall_at && t_w < stall_at + stall_for))
        {
          for(int i = 0; i < writer_block; i++)
            wbuf[i] = float(std::sin(
                2. * std::numbers::pi * freq * double(written + i) / writer_rate));
          const float* p = wbuf.data();
          bridge.write(std::span<const float* const>(&p, 1), writer_block);
          written += writer_block;
        }
        w_blocks++;
        next_w = std::max(t_w, w_time(w_blocks));
      }
      else
      {
        t_r = next_r;
        float* p = rbuf.data();
        bridge.read(std::span<float* const>(&p, 1), reader_block);
        if(record)
          history.insert(history.end(), rbuf.begin(), rbuf.end());
        r_blocks++;
        next_r = (r_blocks + 1) * r_period;
      }
    }
  }
};
}

TEST_CASE("audio_bridge cancels the drift between two clocks", "[audio_bridge]")
{
  const double drift = GENERATE(-400e-6, 0., 150e-6, 900e-6);
  const auto mode
      = GENERATE(ossia::audio_bridge_mode::automatic, ossia::audio_bridge_mode::fixed);
  CAPTURE(drift, (int)mode);

  ossia::audio_bridge b;
  b.prepare(1, 44100., 48000., 441, 256, {.mode = mode, .latency_ms = 30.});
  clock_sim sim{b, 44100., 48000., drift, 441, 256, 0.3};

  sim.run_until(120.);
  const auto underruns = b.stats().underruns.load();
  const auto resyncs = b.stats().resyncs.load();
  double sum_u = 0., worst_latency_error = 0.;
  int n = 0;
  for(double t = 120.5; t <= 400.; t += 0.5, n++)
  {
    sim.run_until(t);
    sum_u += b.correction();
    worst_latency_error = std::max(
        worst_latency_error, std::abs(b.filtered_latency() - b.target_seconds()));
  }

  // While automatic mode lowers its target the reader consumes a little faster
  CHECK(
      std::abs(sum_u / n - drift)
      < (mode == ossia::audio_bridge_mode::fixed ? 3e-6 : 25e-6));
  CHECK(worst_latency_error < 0.003);
  CHECK(b.stats().underruns.load() == underruns);
  CHECK(b.stats().resyncs.load() == resyncs);
  CHECK(b.stats().overruns.load() == 0);
}

TEST_CASE("audio_bridge without correction does not hold a drifting stream", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(
      1, 48000., 48000., 480, 256,
      {.mode = ossia::audio_bridge_mode::locked, .latency_ms = 20.});
  clock_sim sim{b, 48000., 48000., 900e-6, 480, 256, 0.3};
  sim.run_until(400.);
  CHECK(b.stats().resyncs.load() + b.stats().underruns.load() > 0);
}

TEST_CASE("audio_bridge output is continuous once locked", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(1, 44100., 48000., 512, 128, {.mode = ossia::audio_bridge_mode::automatic});
  clock_sim sim{b, 44100., 48000., 300e-6, 512, 128, 0.2};
  sim.freq = 1000.;
  sim.run_until(60.);
  REQUIRE(b.stats().running.load());
  const auto underruns = b.stats().underruns.load();
  sim.record = true;
  sim.run_until(80.);
  REQUIRE(b.stats().underruns.load() == underruns);

  const auto& h = sim.history;
  const double max_step = 2. * std::numbers::pi * 1000. / 48000.;
  double worst = 0.;
  int crossings = 0;
  for(std::size_t i = 1; i < h.size(); i++)
  {
    worst = std::max(worst, double(std::abs(h[i] - h[i - 1])));
    if(h[i - 1] < 0.f && h[i] >= 0.f)
      crossings++;
  }
  CHECK(worst < max_step * 1.05);
  const double seconds = h.size() / 48000.;
  const double measured = crossings / seconds;
  CHECK(std::abs(measured - 1000. * (1. + 300e-6)) < 1.);
}

TEST_CASE("audio_bridge in automatic mode grows its latency after a stall", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(1, 48000., 48000., 256, 256, {.mode = ossia::audio_bridge_mode::automatic});
  clock_sim sim{b, 48000., 48000., 0., 256, 256, 0.};
  sim.run_until(10.);
  const double before = b.target_seconds();
  sim.stall_at = 10.5;
  sim.stall_for = 0.03;
  sim.run_until(20.);
  CHECK(b.stats().underruns.load() >= 1);
  CHECK(b.target_seconds() > before);
  const auto underruns = b.stats().underruns.load();
  sim.stall_at = 25.;
  sim.stall_for = 0.003;
  sim.run_until(40.);
  CHECK(b.stats().underruns.load() == underruns);
}

TEST_CASE("audio_bridge sizes its latency on the blocks it gets and not on their maximum", "[audio_bridge]")
{
  // Prepared for the engine's largest tick; run with the blocks it really has
  const auto mode = GENERATE(ossia::audio_bridge_mode::automatic, ossia::audio_bridge_mode::fixed);
  CAPTURE(int(mode));
  ossia::audio_bridge b;
  b.prepare(1, 48000., 48000., 8192, 8192, {.mode = mode, .latency_ms = 5.});
  clock_sim sim{b, 48000., 48000., 0., 256, 256, 0.};
  sim.run_until(5.);
  CAPTURE(b.target_seconds(), b.buffered_seconds());
  CHECK(b.target_seconds() < 0.03);
  CHECK(b.buffered_seconds() < 0.04);
  CHECK(b.stats().underruns.load() == 0);

  // Larger blocks later: the latency grows to hold them
  clock_sim big{b, 48000., 48000., 0., 2048, 256, 0.};
  big.t_w = big.t_r = 0.;
  big.run_until(5.);
  CHECK(b.target_seconds() >= 2048. / 48000.);
}

TEST_CASE("audio_bridge drops what came in while nothing read it", "[audio_bridge]")
{
  // A transport stopped for a while: the stream kept coming, nobody read it
  const bool read_before = GENERATE(false, true);
  CAPTURE(read_before);
  ossia::audio_bridge b;
  b.prepare(1, 48000., 48000., 256, 256, {.mode = ossia::audio_bridge_mode::automatic});
  std::vector<float> w(256, 0.5f), r(256);
  const float* wp = w.data();
  float* rp = r.data();
  auto write = [&] { b.write(std::span<const float* const>(&wp, 1), 256); };
  auto read = [&] { b.read(std::span<float* const>(&rp, 1), 256); };
  if(read_before)
    for(int i = 0; i < 2000; i++)
    {
      write();
      read();
    }
  for(int i = 0; i < 2000; i++)
    write();
  for(int i = 0; i < 600; i++)
  {
    write();
    read();
  }
  CAPTURE(b.buffered_seconds(), b.target_seconds());
  CHECK(b.buffered_seconds() < 0.06);
  CHECK(b.target_seconds() < 0.06);
}

TEST_CASE("audio_bridge with back-pressure at equal rates is bit-exact", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(
      2, 48000., 48000., 1000, 64, {.mode = ossia::audio_bridge_mode::back_pressure});
  int64_t w = 0, r = 0;
  planar in{2, 1000};
  planar out{2, 64};
  for(int iter = 0; iter < 5000; iter++)
  {
    int n = std::min(b.writable_frames(), 1000);
    for(int i = 0; i < n; i++)
    {
      in.data[0][i] = float(w + i);
      in.data[1][i] = float(-(w + i));
    }
    REQUIRE(b.write(in.in(), n) == n);
    w += n;
    if(w - r < 64)
      continue;
    b.read(out.out(), 64);
    for(int i = 0; i < 64; i++)
    {
      REQUIRE(out.data[0][i] == float(r + i));
      REQUIRE(out.data[1][i] == float(-(r + i)));
    }
    r += 64;
  }
  REQUIRE(b.stats().underruns.load() == 0);
  REQUIRE(b.stats().overruns.load() == 0);
}

TEST_CASE("audio_bridge reads and writes without allocating", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(2, 44100., 48000., 512, 256, {.mode = ossia::audio_bridge_mode::automatic});
  planar in{2, 512};
  planar out{2, 1024};
  std::vector<int16_t> s16(1024);
  {
    alloc_counter::scope s;
    for(int i = 0; i < 400; i++)
    {
      b.write(in.in(), 512);
      b.write_interleaved(s16.data(), 512, 2);
      b.read(out.out(), 256);
      b.read(out.out(), 1024);
    }
    CHECK(s.allocations() == 0);
  }
}

TEST_CASE("bridged audio parameters move the graph's audio", "[audio_bridge]")
{
  ossia::net::generic_device dev;
  auto& in_node = ossia::net::create_node(dev.get_root_node(), "in");
  auto& out_node = ossia::net::create_node(dev.get_root_node(), "out");

  auto in_bridge = std::make_shared<ossia::audio_bridge>();
  in_bridge->prepare(
      2, 48000., 48000., 64, 128, {.mode = ossia::audio_bridge_mode::back_pressure});
  auto out_bridge = std::make_shared<ossia::audio_bridge>();
  out_bridge->prepare(
      2, 48000., 48000., 128, 64, {.mode = ossia::audio_bridge_mode::back_pressure});

  auto in_param = std::make_unique<ossia::bridged_audio_input_parameter>(in_node, in_bridge, 128);
  auto out_param
      = std::make_unique<ossia::bridged_audio_output_parameter>(out_node, out_bridge, 128);

  planar src{2, 64};
  for(int i = 0; i < 64; i++)
  {
    src.data[0][i] = 0.5f;
    src.data[1][i] = -0.25f;
  }
  in_bridge->write(src.in(), 64);
  in_bridge->write(src.in(), 64);

  ossia::audio_port port;
  ossia::audio_vector res;
  {
    alloc_counter::scope s;
    in_param->pre_tick(100);
    CHECK(s.allocations() == 0);
  }
  REQUIRE(in_param->audio.size() == 2);
  REQUIRE(in_param->audio[0].size() == 100);
  CHECK(in_param->audio[0][99] == 0.5f);
  CHECK(in_param->audio[1][0] == -0.25f);

  ossia::audio_buffer_pool::set_channels(port.get(), 2);
  port.channel(0).assign(128, 1.0);
  port.channel(1).assign(128, 2.0);
  out_param->set_value(0.5f);
  {
    alloc_counter::scope s;
    out_param->push_value(port);
    out_param->post_tick(128);
    out_param->post_tick(128);
    CHECK(s.allocations() == 0);
  }

  planar got{2, 256};
  out_bridge->read(got.out(), 256);
  CHECK(got.data[0][0] == 0.5f);
  CHECK(got.data[1][127] == 1.0f);
  CHECK(got.data[0][128] == 0.f);
  CHECK(got.data[1][255] == 0.f);
}

namespace
{
struct counting_protocol final : ossia::net::protocol_base
{
  int pre{}, post{};
  std::size_t last_post{};
  counting_protocol()
      : protocol_base{flags{}}
  {
  }
  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override
  {
    return false;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }
  void pre_tick(std::size_t) override { pre++; }
  void post_tick(std::size_t n) override
  {
    post++;
    last_post = n;
  }
};
}

TEST_CASE("execution_state calls post_tick on every device after commit", "[audio_bridge]")
{
  auto proto = std::make_unique<counting_protocol>();
  auto& p = *proto;
  ossia::net::generic_device dev{std::move(proto), "counting"};

  ossia::execution_state st;
  st.register_device(&dev);
  st.bufferSize = 77;
  for(int i = 0; i < 3; i++)
  {
    st.begin_tick();
    st.commit();
  }
  CHECK(p.pre == 3);
  CHECK(p.post == 3);
  CHECK(p.last_post == 77);
}

TEST_CASE("a bridged input keeps its spans on its reserved storage", "[audio_bridge]")
{
  ossia::net::generic_device dev;
  auto& node = ossia::net::create_node(dev.get_root_node(), "in");
  auto bridge = std::make_shared<ossia::audio_bridge>();
  bridge->prepare(
      2, 48000., 48000., 64, 512, {.mode = ossia::audio_bridge_mode::back_pressure});
  ossia::bridged_audio_input_parameter p{node, bridge, 512};

  p.pre_tick(64);
  const float* first = p.audio[0].data();
  for(int frames : {512, 32, 1 << 20, 128, 0})
  {
    INFO(frames);
    p.pre_tick(frames);
    REQUIRE(p.audio.size() == 2);
    CHECK(p.audio[0].data() == first);
    CHECK(p.audio[0].size() == std::size_t(std::clamp(frames, 0, 512)));
    CHECK(p.audio[1].size() == p.audio[0].size());
  }
}

TEST_CASE("a bridged input reads in order and gives silence once drained", "[audio_bridge]")
{
  ossia::net::generic_device dev;
  auto& node = ossia::net::create_node(dev.get_root_node(), "in");
  auto bridge = std::make_shared<ossia::audio_bridge>();
  bridge->prepare(
      2, 48000., 48000., 64, 64, {.mode = ossia::audio_bridge_mode::back_pressure});
  ossia::bridged_audio_input_parameter p{node, bridge, 64};

  std::vector<float> interleaved(4 * 64);
  for(int s = 0; s < 64; s++)
    for(int c = 0; c < 4; c++)
      interleaved[s * 4 + c] = 1.f + float(s) + float(c) * 0.5f;
  bridge->write_interleaved(interleaved.data(), 64, 4);

  p.pre_tick(64);
  for(int s = 0; s < 64; s++)
  {
    CHECK(p.audio[0][s] == 1.f + float(s));
    CHECK(p.audio[1][s] == 1.5f + float(s));
  }
  p.pre_tick(64);
  for(int s = 0; s < 64; s++)
    CHECK(p.audio[0][s] == 0.f);
}

TEST_CASE("audio_bridge follows a writer that changes rate", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(1, 48000., 48000., 480, 256, {.mode = ossia::audio_bridge_mode::automatic});
  clock_sim sim{b, 48000., 48000., 0., 480, 256, 0.2};
  sim.freq = 1000.;
  sim.run_until(30.);

  b.set_writer_rate(44100.);
  sim.writer_rate = 44100.;
  sim.writer_block = 441;
  sim.w_blocks = int64_t(sim.t_w * 44100. / 441.);
  sim.written = 0;
  sim.run_until(90.);
  CHECK(b.writer_rate() == 44100.);

  sim.record = true;
  const auto underruns = b.stats().underruns.load();
  sim.run_until(100.);
  CHECK(b.stats().underruns.load() == underruns);

  int crossings = 0;
  for(std::size_t i = 1; i < sim.history.size(); i++)
    if(sim.history[i - 1] < 0.f && sim.history[i] >= 0.f)
      crossings++;
  CHECK(std::abs(crossings / (sim.history.size() / 48000.) - 1000.) < 1.);
}

TEST_CASE("audio_bridge follows a reader that changes rate", "[audio_bridge]")
{
  ossia::audio_bridge b;
  b.prepare(1, 48000., 48000., 480, 256, {.mode = ossia::audio_bridge_mode::automatic});
  clock_sim sim{b, 48000., 48000., 0., 480, 256, 0.2};
  sim.freq = 1000.;
  sim.run_until(30.);

  b.set_reader_rate(96000.);
  sim.reader_rate = 96000.;
  sim.r_blocks = int64_t(sim.t_r * 96000. / 256.);
  sim.run_until(90.);

  sim.record = true;
  const auto underruns = b.stats().underruns.load();
  sim.run_until(100.);
  CHECK(b.stats().underruns.load() == underruns);

  int crossings = 0;
  for(std::size_t i = 1; i < sim.history.size(); i++)
    if(sim.history[i - 1] < 0.f && sim.history[i] >= 0.f)
      crossings++;
  CHECK(std::abs(crossings / (sim.history.size() / 96000.) - 1000.) < 1.);
}

#include <ossia/audio/bridged_audio_protocol.hpp>

TEST_CASE("a second sound card's tree carries audio both ways", "[audio_bridge]")
{
  auto proto_ptr = std::make_unique<ossia::bridged_audio_protocol>();
  auto& proto = *proto_ptr;
  ossia::net::generic_device dev{std::move(proto_ptr), "card2"};
  proto.setup_tree(2, 2);
  proto.prepare(
      2, 2, 48000., 128, 48000., 512,
      {.mode = ossia::audio_bridge_mode::locked, .latency_ms = 5.});

  auto& root = dev.get_root_node();
  auto& map_node = ossia::net::create_node(root, "pair");
  auto mapped = std::make_unique<ossia::mapped_audio_parameter>(
      false, ossia::audio_mapping{1, 0}, map_node);
  auto* mapped_ptr = mapped.get();
  map_node.set_parameter(std::move(mapped));

  std::vector<float> in0(128), in1(128), out0(128), out1(128);
  float* ins[2]{in0.data(), in1.data()};
  float* outs[2]{out0.data(), out1.data()};

  float last_out0 = 0.f;
  for(int k = 0; k < 400; k++)
  {
    std::fill(in0.begin(), in0.end(), 0.25f);
    std::fill(in1.begin(), in1.end(), -0.5f);
    ossia::audio_tick_state st{ins, outs, 2, 2, 128, 0.};
    proto.device_tick(st);
    last_out0 = out0[127];

    {
      alloc_counter::scope s;
      proto.pre_tick(128);
      for(auto& span : proto.main_audio_out->audio)
        for(auto& v : span)
          v += 0.75f;
      proto.post_tick(128);
      CHECK(s.allocations() == 0);
    }
  }

  REQUIRE(proto.main_audio_in->audio.size() == 2);
  REQUIRE(proto.main_audio_in->audio[0].size() == 128);
  CHECK(proto.main_audio_in->audio[0][64] == 0.25f);
  CHECK(proto.main_audio_in->audio[1][64] == -0.5f);
  CHECK(proto.audio_ins[1]->audio[0][10] == -0.5f);
  REQUIRE(mapped_ptr->audio.size() == 2);
  CHECK(mapped_ptr->audio[0][3] == -0.5f);
  CHECK(mapped_ptr->audio[1][3] == 0.25f);
  CHECK(last_out0 == 0.75f);
  CHECK(proto.input_bridge()->stats().underruns.load() == 0);
  CHECK(proto.output_bridge()->stats().underruns.load() <= 1);
}

namespace
{
struct recording_tap final : ossia::audio_tap
{
  recording_tap() { heard.reserve(4096); }
  std::vector<float> heard;
  double latency{-1.};
  int inputs{}, outputs{};
  float add{};
  int channel{};
  void input(std::span<const float* const> ch, int frames, double l) noexcept override
  {
    inputs++;
    latency = l;
    if(channel < int(ch.size()))
      heard.assign(ch[channel], ch[channel] + frames);
  }
  void output(std::span<float* const> ch, int frames) noexcept override
  {
    outputs++;
    if(channel < int(ch.size()))
      for(int i = 0; i < frames; i++)
        ch[channel][i] += add;
  }
};
}

TEST_CASE("a bridged output sends what a tick wrote as one block", "[audio_bridge]")
{
  ossia::net::generic_device dev{"out"};
  auto& node = ossia::net::create_node(dev.get_root_node(), "a");
  auto bridge = std::make_shared<ossia::audio_bridge>();
  bridge->prepare(
      1, 48000., 48000., 128, 128, {.mode = ossia::audio_bridge_mode::back_pressure});
  ossia::bridged_audio_output_parameter out{node, bridge, 128};

  ossia::audio_port a, b;
  ossia::audio_buffer_pool::set_channels(a.get(), 1);
  ossia::audio_buffer_pool::set_channels(b.get(), 1);
  a.channel(0).assign(128, 0.25);
  b.channel(0).assign(128, 0.5);
  out.push_value(a);
  out.push_value(b);
  out.post_tick(128);

  CHECK(bridge->readable_frames() == 128);
  planar got{1, 128};
  bridge->read(got.out(), 128);
  CHECK(got.data[0][0] == 0.75f);
  CHECK(got.data[0][127] == 0.75f);

  // The next tick, with nothing written, is silent
  out.post_tick(128);
  bridge->read(got.out(), 128);
  CHECK(got.data[0][5] == 0.f);
}

TEST_CASE("a bridge's tap reads what the engine reads and adds to what it writes", "[audio_bridge]")
{
  ossia::net::generic_device dev{"io"};
  auto& in_node = ossia::net::create_node(dev.get_root_node(), "in");
  auto& out_node = ossia::net::create_node(dev.get_root_node(), "out");
  auto in_bridge = std::make_shared<ossia::audio_bridge>();
  in_bridge->prepare(
      2, 48000., 48000., 128, 128, {.mode = ossia::audio_bridge_mode::back_pressure});
  auto out_bridge = std::make_shared<ossia::audio_bridge>();
  out_bridge->prepare(
      2, 48000., 48000., 128, 128, {.mode = ossia::audio_bridge_mode::back_pressure});
  ossia::bridged_audio_input_parameter in{in_node, in_bridge, 128};
  ossia::bridged_audio_output_parameter out{out_node, out_bridge, 128};

  recording_tap tap;
  tap.channel = 1;
  tap.add = 0.125f;
  in_bridge->set_tap(&tap);
  out_bridge->set_tap(&tap);

  planar src{2, 128};
  for(int i = 0; i < 128; i++)
    src.data[1][i] = float(i) / 128.f;
  in_bridge->write(src.in(), 128);
  in_bridge->write(src.in(), 128);
  {
    alloc_counter::scope s;
    in.pre_tick(128);
    out.post_tick(128);
    CHECK(s.allocations() == 0);
  }
  CHECK(tap.inputs == 1);
  REQUIRE(tap.heard.size() == 128);
  CHECK(tap.heard[64] == 0.5f);
  // The block read, and the one still buffered behind it
  CHECK(tap.latency == Catch::Approx(256. / 48000.));

  CHECK(tap.outputs == 1);
  planar got{2, 128};
  out_bridge->read(got.out(), 128);
  CHECK(got.data[1][10] == 0.125f);
  CHECK(got.data[0][10] == 0.f);

  // Once cleared, nothing calls it
  in_bridge->set_tap(nullptr);
  out_bridge->set_tap(nullptr);
  in.pre_tick(128);
  out.post_tick(128);
  CHECK(tap.inputs == 1);
  CHECK(tap.outputs == 1);
}

TEST_CASE("a second sound card's bridges carry a tap", "[audio_bridge]")
{
  auto proto_ptr = std::make_unique<ossia::bridged_audio_protocol>();
  auto& proto = *proto_ptr;
  ossia::net::generic_device dev{std::move(proto_ptr), "card2"};
  proto.setup_tree(2, 2);
  proto.prepare(
      2, 2, 48000., 128, 48000., 128,
      {.mode = ossia::audio_bridge_mode::back_pressure});

  recording_tap tap;
  tap.channel = 0;
  tap.add = 0.5f;
  proto.input_bridge()->set_tap(&tap);
  proto.output_bridge()->set_tap(&tap);

  std::vector<float> in0(128, 0.25f), in1(128), out0(128), out1(128);
  float* ins[2]{in0.data(), in1.data()};
  float* outs[2]{out0.data(), out1.data()};
  for(int k = 0; k < 4; k++)
  {
    ossia::audio_tick_state st{ins, outs, 2, 2, 128, 0.};
    proto.device_tick(st);
    proto.pre_tick(128);
    proto.post_tick(128);
  }
  CHECK(tap.inputs == 4);
  REQUIRE(tap.heard.size() == 128);
  CHECK(tap.heard[3] == 0.25f);
  CHECK(tap.outputs == 4);
  ossia::audio_tick_state st{ins, outs, 2, 2, 128, 0.};
  proto.device_tick(st);
  CHECK(out0[64] == 0.5f);
  CHECK(out1[64] == 0.f);
}

TEST_CASE("a second sound card on its own thread loops audio back", "[audio_bridge][threads][.realtime]")
{
  using clk = std::chrono::steady_clock;
  auto proto_ptr = std::make_unique<ossia::bridged_audio_protocol>();
  auto& proto = *proto_ptr;
  ossia::net::generic_device dev{std::move(proto_ptr), "card2"};
  proto.setup_tree(1, 1);
  proto.prepare(1, 1, 44100., 4096, 48000., 4096, {});

  std::atomic_bool quit{};
  std::atomic<int64_t> card_frames{};
  std::vector<float> captured;
  captured.reserve(44100 * 4);

  // The card: 44.1 kHz in blocks of 147 (3.33 ms), 0.05 % fast
  std::thread card{[&] {
    std::vector<float> in(147), out(147);
    float* ins[1]{in.data()};
    float* outs[1]{out.data()};
    int64_t n = 0;
    const auto period = std::chrono::nanoseconds(int64_t(147 / (44100. * 1.0005) * 1e9));
    auto next = clk::now();
    while(!quit)
    {
      for(int i = 0; i < 147; i++)
        in[i] = float(std::sin(2. * std::numbers::pi * 441. * double(n + i) / 44100.));
      n += 147;
      ossia::audio_tick_state st{ins, outs, 1, 1, 147, 0.};
      proto.device_tick(st);
      if(captured.size() + 147 <= captured.capacity())
        captured.insert(captured.end(), out.begin(), out.end());
      card_frames += 147;
      next += period;
      std::this_thread::sleep_until(next);
    }
  }};

  // The engine: 48 kHz in blocks of 256 (5.33 ms), copying its input to its output
  std::thread engine{[&] {
    const auto period = std::chrono::nanoseconds(int64_t(256 / 48000. * 1e9));
    auto next = clk::now();
    while(!quit)
    {
      proto.pre_tick(256);
      auto& in = proto.main_audio_in->audio[0];
      auto& out = proto.main_audio_out->audio[0];
      for(std::size_t i = 0; i < std::min(in.size(), out.size()); i++)
        out[i] += in[i];
      proto.post_tick(256);
      next += period;
      std::this_thread::sleep_until(next);
    }
  }};

  std::this_thread::sleep_for(std::chrono::seconds(4));
  quit = true;
  card.join();
  engine.join();

  // The last second, once both bridges settled
  REQUIRE(captured.size() > 44100 * 2);
  const std::size_t start = captured.size() - 44100;
  int crossings = 0;
  float peak = 0.f;
  for(std::size_t i = start; i < captured.size(); i++)
  {
    peak = std::max(peak, std::abs(captured[i]));
    if(captured[i - 1] < 0.f && captured[i] >= 0.f)
      crossings++;
  }
  CHECK(peak > 0.9f);
  CHECK(crossings >= 438);
  CHECK(crossings <= 444);
}

#include <ossia/audio/host_time_filter.hpp>

TEST_CASE("host_time_filter recovers the card's clock from jittered readings", "[audio_bridge]")
{
  const double true_rate = 48000. * (1. + 200e-6);
  const int64_t t0 = 5'000'000'000'000;
  std::mt19937 rng{3};
  std::uniform_real_distribution<double> jitter{0., 2e6};

  ossia::host_time_filter f;
  double worst_raw = 0., worst_filtered = 0.;
  for(int64_t k = 0; k < 20000; k++)
  {
    const int64_t pos = k * 256;
    const double truth = t0 + pos / true_rate * 1e9;
    const auto reading = int64_t(truth + jitter(rng));
    const auto est = f.sample(pos, reading);
    if(k > 2000)
    {
      worst_raw = std::max(worst_raw, std::abs(reading - truth));
      worst_filtered = std::max(worst_filtered, std::abs(est - truth - 1e6));
    }
  }
  CHECK(worst_raw > 1.5e6);
  CHECK(worst_filtered < 0.25e6);

  // A sample position that goes back means a restart: the filter follows it
  const auto est = f.sample(0, t0 + int64_t(1e12));
  CHECK(est == t0 + int64_t(1e12));
}

TEST_CASE("host_time_filter follows a card that lost time in a stall", "[audio_bridge]")
{
  const double rate = 48000.;
  const int frames = 512;
  const double period = frames / rate * 1e9;
  std::mt19937 rng{7};
  std::uniform_real_distribution<double> jitter{0., 1e6};

  ossia::host_time_filter f;
  int64_t pos = 0;
  double t = 1e12;
  double worst_after = 0.;
  for(int k = 0; k < 1500; k++)
  {
    if(k == 300)
      t += 0.3e9;
    const double reading = t + jitter(rng);
    const auto est = f.sample(pos, int64_t(reading));
    if(k > 305)
      worst_after = std::max(worst_after, std::abs(double(est) - t));
    pos += frames;
    t += period;
  }
  CHECK(worst_after < 5e6);
}

TEST_CASE("a second sound card follows the engine's rate when it changes", "[audio_bridge]")
{
  auto proto_ptr = std::make_unique<ossia::bridged_audio_protocol>();
  auto& proto = *proto_ptr;
  ossia::net::generic_device dev{std::move(proto_ptr), "card2"};
  proto.setup_tree(2, 2);
  proto.prepare(
      2, 2, 48000., 128, 48000., 512,
      {.mode = ossia::audio_bridge_mode::locked, .latency_ms = 5.});
  std::atomic<int> engine_rate{48000};
  proto.follow_engine_rate(&engine_rate);
  proto.pre_tick(256);
  proto.post_tick(256);
  CHECK(proto.input_bridge()->reader_rate() == 48000.);
  CHECK(proto.output_bridge()->writer_rate() == 48000.);

  engine_rate = 96000;
  proto.pre_tick(256);
  proto.post_tick(256);
  CHECK(proto.input_bridge()->reader_rate() == 96000.);
  CHECK(proto.output_bridge()->writer_rate() == 96000.);
}
