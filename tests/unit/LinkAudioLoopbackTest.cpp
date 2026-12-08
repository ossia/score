// Link Audio between two processes, two peers: a tone sent by one is received
// by the other through the bridge, at the frequency and level it was sent, and
// on the beat when asked to.
#include "LinkAudioPeer.hpp"

#include <ossia/audio/audio_bridge.hpp>
#include <ossia/sync/link_endpoint.hpp>

#include <catch2/catch_all.hpp>

#include <csignal>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

using namespace link_audio_peer;

namespace
{
//! Received on the beat, `delay_ms` after it: each sample comes out with the
//! phase the session had that long before. Returns the mean error in ms over
//! the last second, or a negative number if the peers did not meet.
double beat_locked(double delay_ms)
{
  const std::string name = "score-test-beat-" + std::to_string(::getpid());
  const pid_t child = ::fork();
  if(child == 0)
    std::_Exit(link_audio_peer::phase_sender(name.c_str(), 9, 0.03));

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


//! The peer named `name`'s channel id, waiting up to 8 s for it
std::string find_channel(const std::string& name)
{
  auto session = ossia::sync::link_session::instance();
  const auto deadline = clk::now() + std::chrono::seconds(8);
  while(clk::now() < deadline)
  {
    for(const auto& c : session->channels())
      if(c.name == name)
        return c.id;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return {};
}
}

TEST_CASE("a tone sent by a Link Audio peer arrives at its level and frequency", "[link][network][realtime]")
{
  const std::string name = "score-test-tone-" + std::to_string(::getpid());
  const pid_t child = ::fork();
  if(child == 0)
    std::_Exit(sender(name.c_str()));

  auto session = ossia::sync::link_session::instance();
  session->enable_audio(true);
  const auto id = find_channel(name);
  if(id.empty())
  {
    ::kill(child, SIGTERM);
    ::waitpid(child, nullptr, 0);
    SKIP("the peers did not find each other");
  }

  ossia::sync::link_audio_receiver rx{session, id, rate, 4096};
  REQUIRE(rx.bridge());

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

  float peak = 0.f;
  int crossings = 0;
  for(std::size_t i = left.size() - std::size_t(rate); i < left.size(); i++)
  {
    peak = std::max(peak, std::abs(left[i]));
    if(left[i - 1] < 0.f && left[i] >= 0.f)
      crossings++;
  }
  CAPTURE(peak, crossings, rx.lost());
  CHECK(peak > 0.45f);
  CHECK(peak < 0.55f);
  CHECK(std::abs(crossings - 1000) < 5);
}

TEST_CASE("Link Audio received on the beat is 60 ms after it", "[link][network][realtime]")
{
  const double err = beat_locked(60.);
  if(err < 0.)
    SKIP("the peers did not find each other");
  CAPTURE(err);
  CHECK(err < 3.);
}
