#include <Gfx/CameraControls.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdlib>
#include <future>
#include <thread>

using Gfx::CameraControlBackend;
using Gfx::CameraControls;
using Catch::Approx;

namespace
{
//! Read at run time: -ffast-math takes a constant NaN or infinity away.
[[gnu::noinline]] double parsed(const char* text)
{
  return std::strtod(text, nullptr);
}

//! Outlives the backend, which belongs to a thread that may be left behind.
struct Log
{
  std::atomic_int closes{};
  std::atomic<std::thread::id> closer{};
  std::atomic<std::thread::id> setter{};

  void close()
  {
    closer = std::this_thread::get_id();
    closes++;
  }
};

struct FakeBackend final : CameraControlBackend
{
  std::vector<Control> controls{
      {"exposure", "auto_exposure", 488.28125, 250000., true},
      {"gain", "", 0., 255., false},
  };
  std::vector<State> state{{31250., true}, {128., false}};
  struct Set
  {
    std::size_t control;
    double value;
    bool automatic;
  };
  std::vector<Set> sets;
  int gets = 0;
  bool reachable = true;
  bool plugged = true;
  bool closed = false;

  int opens = 0;
  int staleReads = 0;
  State stale;
  std::shared_ptr<Log> log = std::make_shared<Log>();

  std::vector<Control> open() override
  {
    opens++;
    return plugged ? controls : std::vector<Control>{};
  }
  std::optional<State> get(std::size_t i) override
  {
    gets++;
    if(!reachable)
      return std::nullopt;
    if(staleReads > 0)
    {
      staleReads--;
      return stale;
    }
    return state[i];
  }
  bool set(std::size_t i, double value, bool automatic) override
  {
    log->setter = std::this_thread::get_id();
    sets.push_back({i, value, automatic});
    if(!reachable)
      return false;
    state[i] = {std::clamp(value, controls[i].min, controls[i].max), automatic};
    return true;
  }
  double rounded(std::size_t i, double value) const override
  {
    return std::clamp(value, controls[i].min, controls[i].max);
  }
  void close() override
  {
    closed = true;
    log->close();
  }
};

struct Rig
{
  ossia::net::generic_device dev{
      std::make_unique<ossia::net::multiplex_protocol>(), "camera"};
  FakeBackend* backend{};
  std::unique_ptr<CameraControls> controls;

  explicit Rig(bool plugged = true)
  {
    auto b = std::make_unique<FakeBackend>();
    backend = b.get();
    backend->plugged = plugged;
    controls = std::make_unique<CameraControls>(std::move(b), false);
    controls->setup(dev.get_root_node());
  }

  ossia::net::parameter_base* param(const char* name)
  {
    auto* n = ossia::net::find_node(
        dev.get_root_node(), std::string("/controls/color/") + name);
    return n ? n->get_parameter() : nullptr;
  }
};

const auto t0 = CameraControls::clock::now();
}

TEST_CASE("exposure goes to the nearest DirectShow stop, within the device range",
          "[gfx][camera]")
{
  using Gfx::dshow::exposureMicroseconds;
  using Gfx::dshow::exposureStop;
  REQUIRE(exposureStop(100000., -11, -2, 1));
  CHECK(exposureMicroseconds(*exposureStop(100000., -11, -2, 1)) == Approx(125000.));
  CHECK(exposureMicroseconds(*exposureStop(5e6, -11, -2, 1)) == Approx(250000.));
  CHECK(*exposureStop(1., -11, -2, 1) == -11);
  CHECK(*exposureStop(62500., -11, -2, 1) == -4);
  // A driver with every other stop
  CHECK(*exposureStop(62500., -11, -3, 2) == -3);
  CHECK(*exposureStop(31250., -11, -3, 2) == -5);
  CHECK_FALSE(exposureStop(0., -11, -2, 1));
  CHECK_FALSE(exposureStop(-1., -11, -2, 1));
  CHECK_FALSE(exposureStop(parsed("inf"), -11, -2, 1));
  CHECK_FALSE(exposureStop(parsed("nan"), -11, -2, 1));
}

TEST_CASE("a control is set again only when the device moved away from what was written",
          "[gfx][camera]")
{
  using W = CameraControls::Wanted;
  CHECK_FALSE(CameraControls::needsReapply(W{}, {5., true}, true));
  const W manual{true, 62500., false};
  CHECK_FALSE(CameraControls::needsReapply(W{true, 100., false, 96.}, {96., false}, false));
  CHECK(CameraControls::needsReapply(W{true, 100., false, 96.}, {0., false}, false));
  CHECK_FALSE(CameraControls::needsReapply(manual, {62500., false}, true));
  CHECK(CameraControls::needsReapply(manual, {31250., false}, true));
  CHECK(CameraControls::needsReapply(manual, {62500., true}, true));
  CHECK_FALSE(CameraControls::needsReapply(W{true, 0., false}, {0., true}, false));
  CHECK(CameraControls::needsReapply(W{true, 0., false}, {255., false}, false));
  const W automatic{true, 31250., true};
  CHECK_FALSE(CameraControls::needsReapply(automatic, {7000., true}, true));
  CHECK(CameraControls::needsReapply(automatic, {7000., false}, true));
}

TEST_CASE("camera controls are published under /controls/color with the device's ranges",
          "[gfx][camera]")
{
  Rig r;
  auto* exposure = r.param("exposure");
  auto* autoExposure = r.param("auto_exposure");
  auto* gain = r.param("gain");
  REQUIRE(exposure);
  REQUIRE(autoExposure);
  REQUIRE(gain);
  CHECK_FALSE(r.param("auto_gain"));
  CHECK_FALSE(r.param("focus"));

  CHECK(exposure->get_value_type() == ossia::val_type::FLOAT);
  CHECK(gain->get_value_type() == ossia::val_type::INT);
  CHECK(autoExposure->get_value_type() == ossia::val_type::BOOL);
  CHECK(ossia::convert<float>(exposure->value()) == Approx(31250.f));
  CHECK(ossia::convert<int>(gain->value()) == 128);
  CHECK(ossia::convert<bool>(autoExposure->value()));
  CHECK(ossia::convert<float>(ossia::get_min(exposure->get_domain())) == Approx(488.28125f));
  CHECK(ossia::convert<int>(ossia::get_max(gain->get_domain())) == 255);
}

TEST_CASE("writes are merged: the camera gets the latest value once", "[gfx][camera]")
{
  Rig r;
  for(int i = 0; i < 100; i++)
    CHECK(r.controls->push(*r.param("gain"), i));
  r.controls->step(t0);
  REQUIRE(r.backend->sets.size() == 1);
  CHECK(r.backend->sets[0].control == 1);
  CHECK(r.backend->sets[0].value == 99.);
  CHECK(ossia::convert<int>(r.param("gain")->value()) == 99);
}

TEST_CASE("a value write sets manual mode, a mode write keeps the value", "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("exposure"), 62500.f);
  r.controls->step(t0);
  REQUIRE(r.backend->sets.size() == 1);
  CHECK_FALSE(r.backend->sets[0].automatic);
  CHECK_FALSE(ossia::convert<bool>(r.param("auto_exposure")->value()));

  r.controls->push(*r.param("auto_exposure"), true);
  r.controls->step(t0);
  r.controls->push(*r.param("auto_exposure"), false);
  r.controls->step(t0);
  REQUIRE(r.backend->sets.size() == 3);
  CHECK(r.backend->sets[1].automatic);
  CHECK_FALSE(r.backend->sets[2].automatic);
  CHECK(r.backend->sets[2].value == Approx(62500.));
}

TEST_CASE("non-finite writes are refused", "[gfx][camera]")
{
  Rig r;
  CHECK_FALSE(r.controls->push(*r.param("exposure"), float(parsed("inf"))));
  CHECK_FALSE(r.controls->push(*r.param("exposure"), float(parsed("nan"))));
  r.controls->step(t0);
  CHECK(r.backend->sets.empty());

  // The parameter took it before the camera could refuse it
  r.controls->push(*r.param("exposure"), 62500.f);
  r.controls->step(t0);
  r.param("exposure")->set_value_quiet(float(parsed("inf")));
  r.controls->push(*r.param("exposure"), r.param("exposure")->value());
  r.controls->step(t0);
  CHECK(ossia::convert<float>(r.param("exposure")->value()) == Approx(62500.f));
  CHECK(r.backend->sets.size() == 1);
}

TEST_CASE("after the capture starts, a control the camera reset is set again, for a while",
          "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("exposure"), 62500.f);
  r.controls->push(*r.param("gain"), 0);
  r.controls->step(t0);
  REQUIRE(r.backend->sets.size() == 2);

  r.controls->streamStarted();
  r.backend->state[0] = {31250., true};
  r.backend->state[1] = {255., false};
  const auto now = CameraControls::clock::now();
  r.controls->step(now);
  REQUIRE(r.backend->sets.size() == 4);
  CHECK(r.backend->state[0].value == 62500.);
  CHECK_FALSE(r.backend->state[0].automatic);
  CHECK(r.backend->state[1].value == 0.);

  r.controls->step(now + CameraControls::enforce_interval);
  CHECK(r.backend->sets.size() == 4);

  r.backend->state[1] = {255., false};
  r.controls->step(now + CameraControls::enforce_duration + CameraControls::poll_interval);
  r.controls->step(
      now + CameraControls::enforce_duration + 2 * CameraControls::poll_interval);
  CHECK(r.backend->sets.size() == 4);
}

TEST_CASE("a reset seen before the capture is known to start is still undone",
          "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("gain"), 200);
  auto now = CameraControls::clock::now();
  r.controls->step(now);
  const auto reset = [&] { r.backend->state[1] = {64., false}; };
  SECTION("a poll, then the start")
  {
    reset();
    r.controls->step(now + CameraControls::enforce_interval);
    CHECK(ossia::convert<int>(r.param("gain")->value()) == 64);
    r.controls->streamStarted();
  }
  SECTION("the start, then a poll")
  {
    r.controls->streamStarted();
    r.controls->step(now + CameraControls::enforce_interval);
    reset();
  }
  now = CameraControls::clock::now() + 2 * CameraControls::enforce_interval;
  for(int i = 0; i < 3; i++)
    r.controls->step(now + i * CameraControls::enforce_interval);
  CHECK(r.backend->state[1].value == 200.);
  CHECK(ossia::convert<int>(r.param("gain")->value()) == 200);
}

TEST_CASE("a control without auto mode is not set again for its flags", "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("gain"), 10);
  r.controls->step(t0);
  r.controls->streamStarted();
  r.backend->state[1] = {10., true};
  auto now = CameraControls::clock::now();
  for(int i = 0; i < 10; i++)
    r.controls->step(now + i * CameraControls::enforce_interval);
  CHECK(r.backend->sets.size() == 1);
}

TEST_CASE("controls on auto are polled, the others are not", "[gfx][camera]")
{
  Rig r;
  r.backend->state[0] = {1000., true};
  r.controls->step(t0);
  CHECK(ossia::convert<float>(r.param("exposure")->value()) == Approx(1000.f));

  r.backend->gets = 0;
  r.controls->step(t0 + CameraControls::poll_interval);
  CHECK(r.backend->gets == 1);
}

TEST_CASE("a camera that stops answering is no longer polled", "[gfx][camera]")
{
  Rig r;
  r.backend->reachable = false;
  for(int i = 0; i < 10; i++)
    r.controls->step(t0 + i * CameraControls::poll_interval);
  // Two to open, then every poll until lost_after has passed
  CHECK(r.backend->gets == 2 + 4);
}

TEST_CASE("a camera plugged in again gets its controls back when it is played",
          "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("exposure"), 62500.f);
  r.controls->step(t0);

  r.backend->reachable = false;
  r.backend->plugged = false;
  r.controls->push(*r.param("exposure"), 1000.f);
  r.controls->step(t0 + CameraControls::poll_interval);
  // The parameter does not keep a value the camera never received
  CHECK(ossia::convert<float>(r.param("exposure")->value()) == Approx(62500.f));

  r.backend->reachable = true;
  r.backend->plugged = true;
  r.backend->state[0] = {31250., true};
  // Another order, as another driver version could give
  std::swap(r.backend->controls[0], r.backend->controls[1]);
  std::swap(r.backend->state[0], r.backend->state[1]);
  r.controls->streamStarted();
  const auto now = CameraControls::clock::now();
  r.controls->step(now);
  CHECK(r.backend->state[1].value == 62500.);
  CHECK_FALSE(r.backend->state[1].automatic);
  CHECK(ossia::convert<float>(r.param("exposure")->value()) == Approx(62500.f));

  r.controls->push(*r.param("exposure"), 1000.f);
  r.controls->step(now + CameraControls::enforce_interval);
  CHECK(r.backend->state[1].value == 1000.);
}

TEST_CASE("a camera plugged in again takes a write with the score stopped",
          "[gfx][camera]")
{
  Rig r;
  r.backend->reachable = false;
  auto now = t0;
  for(int i = 0; i < 10; i++)
    r.controls->step(now += CameraControls::poll_interval);
  r.backend->reachable = true;
  r.controls->push(*r.param("gain"), 7);
  r.controls->step(now += CameraControls::poll_interval);
  CHECK(r.backend->state[1].value == 7.);
  CHECK(ossia::convert<int>(r.param("gain")->value()) == 7);
}

TEST_CASE("writes to a missing camera do not look for it every time", "[gfx][camera]")
{
  Rig r;
  r.backend->reachable = false;
  for(int i = 0; i < 100; i++)
  {
    r.controls->push(*r.param("gain"), i);
    r.controls->step(t0 + i * std::chrono::milliseconds(10));
  }
  CHECK(r.backend->opens <= 1 + 2);
}

TEST_CASE("a camera absent at first gets its controls once it is played", "[gfx][camera]")
{
  Rig r{false};
  CHECK_FALSE(r.param("exposure"));
  r.backend->plugged = true;
  r.controls->step(CameraControls::clock::now());
  CHECK(r.backend->opens == 1);

  r.controls->streamStarted();
  r.controls->step(CameraControls::clock::now());
  CHECK(r.controls->setup(r.dev.get_root_node()));
  REQUIRE(r.param("exposure"));
  CHECK_FALSE(r.controls->setup(r.dev.get_root_node()));
  CHECK(r.controls->push(*r.param("gain"), 9));
  r.controls->step(CameraControls::clock::now());
  CHECK(r.backend->state[1].value == 9.);
}

TEST_CASE("reads that fail while the capture starts do not end the reapply",
          "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("exposure"), 62500.f);
  r.controls->step(t0);
  r.controls->streamStarted();
  const auto now = CameraControls::clock::now();
  r.backend->reachable = false;
  for(int i = 0; i < 5; i++)
    r.controls->step(now + i * CameraControls::enforce_interval);
  r.backend->reachable = true;
  r.backend->state[0] = {31250., true};
  r.controls->step(now + 5 * CameraControls::enforce_interval);
  CHECK(r.backend->state[0].value == 62500.);
  CHECK_FALSE(r.backend->state[0].automatic);
}

TEST_CASE("a value reported late is not set again, and is published", "[gfx][camera]")
{
  Rig r;
  bool capturing{};
  SECTION("stopped") { }
  SECTION("while the capture starts")
  {
    capturing = true;
    r.controls->streamStarted();
  }
  auto now = capturing ? CameraControls::clock::now() : t0;
  r.controls->step(now);
  r.backend->staleReads = 1;
  r.backend->stale = {128., false};
  r.controls->push(*r.param("gain"), 200);
  r.controls->step(now);
  for(int i = 1; i <= 40; i++)
    r.controls->step(now + i * CameraControls::enforce_interval);
  CHECK(r.backend->sets.size() == 1);
  CHECK(ossia::convert<int>(r.param("gain")->value()) == 200);
}

TEST_CASE("a value the camera does not take is set again a few times only",
          "[gfx][camera]")
{
  Rig r;
  r.controls->streamStarted();
  const auto now = CameraControls::clock::now();
  r.backend->staleReads = 1;
  r.backend->stale = {128., false};
  // Clamped to 255, but first reported as 128
  r.controls->push(*r.param("gain"), 1000);
  for(int i = 0; i < 45; i++)
    r.controls->step(now + i * CameraControls::enforce_interval);
  CHECK(r.backend->sets.size() <= 1 + CameraControls::max_reapply);
  CHECK(ossia::convert<int>(r.param("gain")->value()) == 255);
}

TEST_CASE("asking for auto wins over a value sent in the same turn", "[gfx][camera]")
{
  Rig r;
  SECTION("auto first")
  {
    r.controls->push(*r.param("auto_exposure"), true);
    r.controls->push(*r.param("exposure"), 1000.f);
  }
  SECTION("auto last")
  {
    r.controls->push(*r.param("exposure"), 1000.f);
    r.controls->push(*r.param("auto_exposure"), true);
  }
  r.controls->step(t0);
  CHECK(r.backend->state[0].automatic);

  r.controls->push(*r.param("auto_exposure"), false);
  r.controls->push(*r.param("exposure"), 1000.f);
  r.controls->step(t0);
  CHECK_FALSE(r.backend->state[0].automatic);
  CHECK(r.backend->state[0].value == 1000.);
}

TEST_CASE("an exposure out of the camera's range reads back as what was applied",
          "[gfx][camera]")
{
  Rig r;
  r.controls->push(*r.param("exposure"), 500000.f);
  r.controls->step(t0);
  CHECK(ossia::convert<float>(r.param("exposure")->value()) == Approx(250000.f));
}

TEST_CASE("DirectShow urls and steps are read as ffmpeg and the driver do",
          "[gfx][camera]")
{
  using namespace Gfx::dshow;
  CHECK(videoDeviceName("video=Cam") == "Cam");
  CHECK(videoDeviceName("video=Cam:audio=Mic") == "Cam");
  CHECK(videoDeviceName("audio=Mic:video=Cam") == "Cam");
  CHECK(videoDeviceName("video=@device_pnp_a\\b") == "@device_pnp_a\\b");
  CHECK(videoDeviceName("audio=Mic").empty());
  CHECK(videoDeviceName("").empty());

  CHECK(isInput("dshow"));
  CHECK(isInput("dshow (DirectShow capture)"));
  CHECK_FALSE(isInput("dshow2"));
  CHECK_FALSE(isInput("vfwcap"));
  CHECK_FALSE(isInput(""));

  CHECK(steppedValue(12., 0, 250, 5) == 10);
  CHECK(steppedValue(13., 0, 250, 5) == 15);
  CHECK(steppedValue(1000., 0, 251, 5) == 250);
  CHECK(steppedValue(-4., 2, 250, 5) == 2);
  CHECK(steppedValue(99.4, 0, 255, 1) == 99);
  CHECK(steppedValue(99.4, 0, 255, 0) == 99);
}

namespace
{
struct SlowBackend final : CameraControlBackend
{
  std::shared_future<void> gate;
  std::shared_ptr<Log> log = std::make_shared<Log>();
  explicit SlowBackend(std::shared_future<void> g)
      : gate{std::move(g)}
  {
  }
  std::vector<Control> open() override
  {
    gate.wait();
    return {{"gain", "", 0., 255., false}};
  }
  std::optional<State> get(std::size_t) override { return State{1., false}; }
  bool set(std::size_t, double, bool) override { return true; }
  double rounded(std::size_t, double value) const override { return value; }
  void close() override { log->close(); }
};
}

TEST_CASE("a camera that hangs when opened does not hold its owner", "[gfx][camera]")
{
  using namespace std::chrono_literals;
  std::promise<void> gate;
  std::atomic_int notified{};
  const auto start = CameraControls::clock::now();
  CameraControls controls{
      std::make_unique<SlowBackend>(gate.get_future().share()), true,
      [&] { notified++; }};
  CHECK_FALSE(controls.waitOpened(20ms));

  SECTION("its controls come when it answers")
  {
    gate.set_value();
    CHECK(controls.waitOpened(5s));
    for(int i = 0; i < 200 && notified == 0; i++)
      std::this_thread::sleep_for(5ms);
    CHECK(notified == 1);
  }
  SECTION("it can be left behind")
  {
    controls.stop();
    CHECK(CameraControls::clock::now() - start < 5s);
    gate.set_value();
    std::this_thread::sleep_for(50ms);
    CHECK(notified == 0);
  }
}

TEST_CASE("a camera left behind is closed once, by its own thread", "[gfx][camera]")
{
  using namespace std::chrono_literals;
  std::promise<void> gate;
  auto backend = std::make_unique<SlowBackend>(gate.get_future().share());
  const auto log = backend->log;
  {
    CameraControls controls{std::move(backend)};
    controls.stop();
  }
  CHECK(log->closes == 0);
  gate.set_value();
  for(int i = 0; i < 1000 && log->closes == 0; i++)
    std::this_thread::sleep_for(5ms);
  std::this_thread::sleep_for(20ms);
  CHECK(log->closes == 1);
  CHECK(log->closer.load() != std::this_thread::get_id());
}

TEST_CASE("a stopped camera takes no write and closes its backend", "[gfx][camera]")
{
  Rig r;
  r.controls->stop();
  CHECK(r.backend->closed);
  CHECK_FALSE(r.controls->push(*r.param("gain"), 3));
}

TEST_CASE("a threaded camera control applies writes on its own thread", "[gfx][camera]")
{
  ossia::net::generic_device dev{
      std::make_unique<ossia::net::multiplex_protocol>(), "camera"};
  auto b = std::make_unique<FakeBackend>();
  const auto log = b->log;
  CameraControls controls{std::move(b)};
  REQUIRE(controls.waitOpened(std::chrono::seconds(5)));
  controls.setup(dev.get_root_node());
  auto* gain
      = ossia::net::find_node(dev.get_root_node(), "/controls/color/gain")->get_parameter();
  controls.push(*gain, 42);
  for(int i = 0; i < 200 && ossia::convert<int>(gain->value()) != 42; i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  controls.stop();
  CHECK(ossia::convert<int>(gain->value()) == 42);
  for(int i = 0; i < 1000 && log->closes == 0; i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  CHECK(log->closes == 1);
  const auto here = std::this_thread::get_id();
  CHECK(log->setter.load() != std::thread::id{});
  CHECK(log->setter.load() != here);
  CHECK(log->closer.load() == log->setter.load());
}
