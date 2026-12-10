// The stepped clock's gate keeps the audio thread inside run() for a 50 ms
// linger after a step, waiting for the next one. audio_engine::set_tick()
// waits for the audio thread to return from its tick: pausing, stopping or
// leaving stepped mode must wake the gate instead of waiting for the linger.

#include <Execution/Clock/ManualClock.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <future>

using Execution::ManualClock::StepGate;
using clk = std::chrono::steady_clock;

namespace
{
double ms(clk::duration d)
{
  return std::chrono::duration<double, std::milli>(d).count();
}
}

TEST_CASE("a released step gate leaves run() before its linger ends", "[execution][step]")
{
  StepGate gate{[](const ossia::audio_tick_state&) {}, 512, 48000., 0, 0};
  ossia::audio_tick_state st{nullptr, nullptr, 0, 0, 512, 0.};

  std::promise<void> entered;
  auto audio = std::async(std::launch::async, [&] {
    entered.set_value();
    const auto t0 = clk::now();
    gate.run(st);
    return clk::now() - t0;
  });
  entered.get_future().wait();
  // Let run() reach its wait.
  std::this_thread::sleep_for(std::chrono::milliseconds(5));

  const auto t0 = clk::now();
  gate.release();
  REQUIRE(audio.wait_for(std::chrono::milliseconds(25)) == std::future_status::ready);
  INFO("run() returned " << ms(clk::now() - t0) << " ms after release()");
  CHECK(ms(audio.get()) < 40.);

  SECTION("and stays out of the linger until armed again")
  {
    const auto t1 = clk::now();
    gate.run(st);
    CHECK(ms(clk::now() - t1) < 25.);

    gate.arm();
    const auto t2 = clk::now();
    gate.run(st);
    CHECK(ms(clk::now() - t2) >= 45.);
  }
}

TEST_CASE("a released step gate still runs the samples requested", "[execution][step]")
{
  int64_t frames{};
  StepGate gate{
      [&](const ossia::audio_tick_state& t) { frames += t.frames; }, 512, 48000., 0, 0};
  ossia::audio_tick_state st{nullptr, nullptr, 0, 0, 512, 0.};

  gate.requested.store(1000);
  gate.release();
  gate.run(st);
  CHECK(frames == 1000);
  CHECK(gate.done.load() == 1000);
}
