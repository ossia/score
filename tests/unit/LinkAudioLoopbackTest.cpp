// Link Audio between two processes, two peers: a tone sent by one is received
// by the other through the bridge, at the frequency and level it was sent.
//
// Exits 77 (ctest SKIP_RETURN_CODE) when the peers do not find each other.
#include <ossia/audio/audio_bridge.hpp>
#include <ossia/sync/link_endpoint.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <numbers>
#include <thread>
#include <vector>

#include <csignal>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
using clk = std::chrono::steady_clock;
constexpr double rate = 48000.;
constexpr int block = 512;
int failures = 0;
void check(bool ok, const char* what, double v)
{
  std::printf("  [%s] %s (%g)\n", ok ? "PASS" : "FAIL", what, v);
  if(!ok)
    ++failures;
}

int sender(const char* name, int seconds = 12)
{
  auto session = ossia::sync::link_session::instance();
  session->enable_audio(true);
  ossia::sync::link_audio_sender tx{session, name, 2, block};
  std::vector<float> l(block), r(block);
  float* chans[2]{l.data(), r.data()};
  int64_t n = 0;
  auto next = clk::now();
  const auto end = next + std::chrono::seconds(seconds);
  while(clk::now() < end)
  {
    for(int i = 0; i < block; i++, n++)
      l[i] = r[i] = 0.5f * float(std::sin(2. * std::numbers::pi * 1000. * n / rate));
    tx.send(chans, block, rate, 4.);
    next += std::chrono::nanoseconds(int64_t(block / rate * 1e9));
    std::this_thread::sleep_until(next);
  }
  return 0;
}
}

//! Sends the phase of the session's beat: a sawtooth that climbs from 0 to
//! 0.9 over each beat, as heard `latency` seconds after it is sent
int phase_sender(const char* name, int seconds, double latency)
{
  auto session = ossia::sync::link_session::instance();
  session->enable_audio(true);
  ossia::sync::link_audio_sender tx{session, name, 2, block};
  std::vector<float> l(block), r(block);
  float* chans[2]{l.data(), r.data()};
  auto next = clk::now();
  const auto end = next + std::chrono::seconds(seconds);
  while(clk::now() < end)
  {
    const double per_sample = session->tempo() / 60. / rate;
    const double b0 = session->beat(1.) + latency * rate * per_sample;
    for(int i = 0; i < block; i++)
    {
      const double b = b0 + i * per_sample;
      l[i] = r[i] = 0.9f * float(b - std::floor(b));
    }
    tx.send(chans, block, rate, 1., latency);
    next += std::chrono::nanoseconds(int64_t(block / rate * 1e9));
    std::this_thread::sleep_until(next);
  }
  return 0;
}

//! Received on the beat, `delay_ms` after it: each sample comes out with the
//! phase the session had that long before. Returns the mean error in ms over
//! the last second, or a negative number if the peers did not meet.
double beat_locked(double delay_ms)
{
  const std::string name = "score-test-beat-" + std::to_string(::getpid());
  const pid_t child = ::fork();
  if(child == 0)
    std::_Exit(phase_sender(name.c_str(), 9, 0.03));

  auto session = ossia::sync::link_session::instance();
  session->enable_audio(true);
  std::string id;
  const auto deadline = clk::now() + std::chrono::seconds(8);
  while(id.empty() && clk::now() < deadline)
  {
    for(const auto& c : session->channels())
      if(c.name == name)
        id = c.id;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if(id.empty())
  {
    ::kill(child, SIGTERM);
    ::waitpid(child, nullptr, 0);
    return -1.;
  }

  ossia::sync::link_audio_receiver rx{session, id, rate, 256, delay_ms, 1.};
  constexpr int n = 256;
  std::vector<float> l(n), r(n);
  float* ptrs[2]{l.data(), r.data()};
  double sum = 0.;
  int count = 0;
  auto next = clk::now();
  const auto start = next;
  while(clk::now() < start + std::chrono::seconds(4))
  {
    const double beat = session->beat(1.);
    const double per_sample = session->tempo() / 60. / rate;
    rx.bridge()->read(std::span<float* const>(ptrs, 2), n);
    if(clk::now() > start + std::chrono::seconds(3))
    {
      for(int j = 0; j < n; j++)
      {
        const double expected = beat + j * per_sample - delay_ms / 1000. * session->tempo() / 60.;
        double d = l[j] / 0.9 - (expected - std::floor(expected));
        d -= std::round(d);
        if(l[j] > 0.05f && l[j] < 0.85f)
        {
          sum += std::abs(d) * 60. / session->tempo() * 1000.;
          count++;
        }
      }
    }
    next += std::chrono::nanoseconds(int64_t(n / rate * 1e9));
    std::this_thread::sleep_until(next);
  }
  ::kill(child, SIGTERM);
  ::waitpid(child, nullptr, 0);
  return count ? sum / count : 1e9;
}

int main(int argc, char** argv)
{
  // Beat-locked reception: the mean error, against what it should be
  if(argc == 2 && std::string_view{argv[1]} == "--beat")
  {
    const double err = beat_locked(60.);
    if(err < 0.)
    {
      std::printf("  skip: the peers did not find each other\n");
      return 77;
    }
    check(err < 3., "on the beat, 60 ms after it (mean error in ms)", err);
    return failures ? 1 : 0;
  }

  // As the other peer of a test elsewhere
  if(argc == 4 && std::string_view{argv[1]} == "--send")
    return sender(argv[2], std::atoi(argv[3]));

  const std::string name = "score-test-tone-" + std::to_string(::getpid());
  const pid_t child = ::fork();
  if(child == 0)
    return sender(name.c_str());

  auto session = ossia::sync::link_session::instance();
  session->enable_audio(true);

  std::string id;
  const auto deadline = clk::now() + std::chrono::seconds(8);
  while(id.empty() && clk::now() < deadline)
  {
    for(const auto& c : session->channels())
      if(c.name == name)
        id = c.id;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if(id.empty())
  {
    std::printf("  skip: the peers did not find each other\n");
    ::kill(child, SIGTERM);
    ::waitpid(child, nullptr, 0);
    return 77;
  }

  ossia::sync::link_audio_receiver rx{session, id, rate, 4096};
  check(bool(rx.bridge()), "the channel has a bridge", 0);
  if(!rx.bridge())
    return 1;

  std::vector<float> left;
  std::vector<float> l(256), r(256);
  float* ptrs[2]{l.data(), r.data()};
  auto next = clk::now();
  const auto end = next + std::chrono::seconds(3);
  while(clk::now() < end)
  {
    rx.bridge()->read(std::span<float* const>(ptrs, 2), 256);
    left.insert(left.end(), l.begin(), l.end());
    next += std::chrono::nanoseconds(int64_t(256 / rate * 1e9));
    std::this_thread::sleep_until(next);
  }
  ::waitpid(child, nullptr, 0);

  // The last second
  float peak = 0.f;
  int crossings = 0;
  const std::size_t from = left.size() - std::size_t(rate);
  for(std::size_t i = from; i < left.size(); i++)
  {
    peak = std::max(peak, std::abs(left[i]));
    if(left[i - 1] < 0.f && left[i] >= 0.f)
      crossings++;
  }
  check(peak > 0.45f && peak < 0.55f, "the tone comes at its level", peak);
  check(std::abs(crossings - 1000) < 5, "at 1 kHz", crossings);
  std::printf("  lost buffers: %llu\n", (unsigned long long)rx.lost());
  return failures ? 1 : 0;
}
