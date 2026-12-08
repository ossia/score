// The Ableton Link endpoint against the process's real Link session.

#include <ossia/sync/endpoint.hpp>
#include <ossia/sync/link_endpoint.hpp>

#include <catch2/catch_all.hpp>

#include <chrono>
#include <cmath>
#include <thread>

using namespace ossia::sync;

namespace
{
tick_info tick_now()
{
  return {host_now_ns(), 512, 48000.};
}

void wait_ms(int ms)
{
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
}

TEST_CASE("the Link session's tempo and beats are a clock that wraps at the quantum", "[sync][link]")
{
  auto session = link_session::instance();
  REQUIRE(session);
  CHECK(link_session::instance() == session);
  session->set_tempo(97.);
  wait_ms(50);

  link_endpoint ep{session, {.receive = true, .quantum = 4.}};
  ossia::audio_tick_state st;
  ep.audio_in(st, tick_now());
  const auto a = ep.source();
  REQUIRE(a.valid);
  CHECK(a.running);
  CHECK(a.domain == time_domain::quarters);
  CHECK(a.tempo == Catch::Approx(97.));
  CHECK(a.wrap == 4.);

  // Half a second later, the beats moved on at that tempo
  wait_ms(500);
  ep.audio_in(st, tick_now());
  const auto b = ep.source();
  const double expected = a.position + double(b.host_ns - a.host_ns) * 1e-9 * 97. / 60.;
  CHECK(b.position == Catch::Approx(expected).margin(0.005));
  CHECK(session->phase(4.) >= 0.);
  CHECK(session->phase(4.) < 4.);
}

TEST_CASE("a timeline leading a new Link session sets its tempo and its beat", "[sync][link]")
{
  // Link resets a session just after making it: each time, from a new one
  for(int i = 0; i < 6; i++)
  {
    INFO("session " << i);
    auto session = link_session::instance();
    link_endpoint ep{session, {.send = true, .quantum = 4.}};
    lead_state lead;
    timeline_state tl;
    tl.running = true;
    tl.tempo = 133.;
    tl.quarters = 2.;
    for(int k = 0; k < 30; k++)
    {
      lead_tick(ep, lead, tl, tick_now(), 1.);
      wait_ms(10);
      tl.quarters += 0.01 * 133. / 60.;
    }
    lead_tick(ep, lead, tl, tick_now(), 1.);
    const double at = tl.quarters;
    wait_ms(50);
    CHECK(session->tempo() == Catch::Approx(133.));
    // Alone in the session, the beat is where the timeline put it
    if(session->peers() == 0)
    {
      const double beat = session->beat(4.);
      CHECK(beat == Catch::Approx(at + 0.05 * 133. / 60.).margin(0.05));
    }
  }
}

TEST_CASE("a timeline leading Link changes its tempo", "[sync][link]")
{
  auto session = link_session::instance();
  wait_ms(250);
  link_endpoint ep{session, {.send = true, .quantum = 4.}};
  lead_state lead;
  timeline_state tl;
  tl.running = true;
  tl.tempo = 133.;
  tl.quarters = 2.;
  lead_tick(ep, lead, tl, tick_now(), 1.);
  wait_ms(50);
  CHECK(session->tempo() == Catch::Approx(133.));

  // A tempo change while running reaches the session
  tl.tempo = 90.;
  tl.quarters += 0.1;
  wait_ms(60);
  lead_tick(ep, lead, tl, tick_now(), 1.);
  wait_ms(50);
  CHECK(session->tempo() == Catch::Approx(90.));
}

TEST_CASE("with start/stop sync, a Link start is a scheduled start", "[sync][link]")
{
  auto session = link_session::instance();
  session->set_start_stop_sync(true);
  session->set_playing(false);
  wait_ms(50);

  link_endpoint ep{session, {.receive = true, .quantum = 4.}};
  ossia::audio_tick_state st;
  ep.audio_in(st, tick_now());
  CHECK_FALSE(ep.source().running);
  CHECK(ep.take_scheduled_start() == 0);

  // A peer starts the session on the next bar, 300 ms from now
  const auto start = host_now_ns() + int64_t(300'000'000);
  session->set_playing(true, start);
  wait_ms(20);
  ep.audio_in(st, tick_now());
  const auto at = ep.take_scheduled_start();
  CHECK(std::abs(double(at - start)) * 1e-9 < 0.002);
  // Announced, not started yet
  CHECK_FALSE(ep.source().running);
  while(host_now_ns() < start + int64_t(20'000'000))
    wait_ms(5);
  ep.audio_in(st, tick_now());
  CHECK(ep.source().running);
  CHECK(ep.take_scheduled_start() == 0);

  session->set_playing(false);
  session->set_start_stop_sync(false);
}

TEST_CASE("a peer's tempo, start and stop reach the Link session", "[sync][link]")
{
  auto session = link_session::instance();
  wait_ms(250);
  link_endpoint ep{session, {.receive = true, .quantum = 4.}};
  ep.share_tempo(tick_now(), 137.);
  wait_ms(50);
  CHECK(session->tempo() == Catch::Approx(137.).epsilon(0).margin(0.001));

  // Starts and stops only with start/stop sync
  session->set_start_stop_sync(false);
  session->set_playing(false);
  wait_ms(50);
  ep.share_running(tick_now(), true);
  wait_ms(50);
  CHECK_FALSE(session->playing());

  session->set_start_stop_sync(true);
  ep.share_running(tick_now(), true);
  wait_ms(50);
  CHECK(session->playing());
  ep.share_running(tick_now(), false);
  wait_ms(50);
  CHECK_FALSE(session->playing());
  session->set_start_stop_sync(false);
}
