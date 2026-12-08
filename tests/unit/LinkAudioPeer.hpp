#pragma once
// A Link Audio peer that sends a 1 kHz tone, or the phase of the session's
// beat, for the Link Audio tests.
#include <ossia/sync/link_endpoint.hpp>

#include <chrono>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

namespace link_audio_peer
{
using clk = std::chrono::steady_clock;
constexpr double rate = 48000.;
constexpr int block = 512;

inline int sender(const char* name, int seconds = 12)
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

//! Sends the phase of the session's beat: a sawtooth that climbs from 0 to
//! 0.9 over each beat, as heard `latency` seconds after it is sent
inline int phase_sender(const char* name, int seconds, double latency)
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
}
