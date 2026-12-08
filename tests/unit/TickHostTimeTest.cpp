// Every audio tick score runs carries one host time: the backend's when it
// gives one, a filtered one otherwise.

#include <Audio/AudioTick.hpp>

#include <catch2/catch_all.hpp>

#include <chrono>
#include <cmath>
#include <thread>

namespace
{
int64_t now_ns()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}

TEST_CASE("a tick keeps the host time its backend gives", "[audio][host_time]")
{
  ossia::audio_tick_state t{};
  t.frames = 256;
  t.host_time_ns = 123'456'789;
  CHECK(Audio::withHostTime(t).host_time_ns == 123'456'789);
}

TEST_CASE("a tick without one gets the time of its buffer, on a straight line", "[audio][host_time][.realtime]")
{
  ossia::audio_tick_state t{};
  t.frames = 480;
  const double period_ns = 480. / 48000. * 1e9;
  int64_t first{}, last{};
  double worst = 0.;
  const int n = 100;
  for(int i = 0; i < n; i++)
  {
    std::this_thread::sleep_until(
        std::chrono::steady_clock::time_point{} + std::chrono::nanoseconds{now_ns()}
        + std::chrono::nanoseconds{int64_t(period_ns)});
    const auto stamped = Audio::withHostTime(t).host_time_ns;
    const auto real = now_ns();
    REQUIRE(stamped > 0);
    if(i == 0)
      first = stamped;
    else
      REQUIRE(stamped > last);
    last = stamped;
    if(i > 10)
      worst = std::max(worst, std::abs(double(real - stamped)));
  }
  CHECK(worst < 20e6);
  CHECK(double(last - first) / (n - 1) == Catch::Approx(period_ns).epsilon(0.2));
}
