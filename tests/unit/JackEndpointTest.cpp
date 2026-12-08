// The JACK transport as a sync endpoint, against the running JACK server.

#include <ossia/sync/jack_endpoint.hpp>

#if defined(OSSIA_SYNC_JACK)
#include <ossia/audio/jack_protocol.hpp>
#endif

#include <catch2/catch_all.hpp>

#include <chrono>
#include <thread>

#if defined(OSSIA_SYNC_JACK)
using namespace ossia::sync;

namespace
{
void wait_ms(int ms)
{
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

struct active_client
{
  std::shared_ptr<ossia::jack_client> c;
  explicit active_client(const char* name)
      : c{std::make_shared<ossia::jack_client>(name)}
  {
    if(c->client)
    {
      jack_set_process_callback(c->client, [](jack_nframes_t, void*) { return 0; }, nullptr);
      jack_activate(c->client);
    }
  }
  ~active_client()
  {
    if(c->client)
    {
      jack_transport_stop(c->client);
      jack_deactivate(c->client);
    }
  }
  explicit operator bool() const { return c->client != nullptr; }
};

source_sample query(jack_endpoint& ep)
{
  ossia::audio_tick_state st;
  ep.audio_in(st, {host_now_ns(), 512, 48000.});
  return ep.source();
}
}

TEST_CASE("score follows the JACK transport", "[sync][jack]")
{
  active_client other{"score-test-transport"};
  if(!other)
    SKIP("no JACK server");
  active_client mine{"score-test-follower"};
  REQUIRE(mine);
  jack_endpoint ep{mine.c, true, false};
  CHECK(ep.uses_audio());

  const double rate = jack_get_sample_rate(other.c->client);
  jack_transport_stop(other.c->client);
  jack_transport_locate(other.c->client, jack_nframes_t(12. * rate));
  wait_ms(300);
  auto s = query(ep);
  REQUIRE(s.valid);
  CHECK_FALSE(s.running);
  CHECK(std::abs(s.position - 12.) < 0.05);

  jack_transport_start(other.c->client);
  wait_ms(500);
  s = query(ep);
  CHECK(s.running);
  CHECK(s.position > 12.2);
  CHECK(s.position < 13.);
}

TEST_CASE("a timeline leads the JACK transport", "[sync][jack]")
{
  active_client other{"score-test-observer"};
  if(!other)
    SKIP("no JACK server");
  active_client mine{"score-test-master"};
  REQUIRE(mine);
  jack_endpoint ep{mine.c, false, true};
  CHECK_FALSE(ep.uses_audio());

  timeline_state at;
  at.running = true;
  at.seconds = 30.;
  ep.transport({host_now_ns(), 512, 48000.}, transport_event::started, at);
  wait_ms(400);
  jack_position_t pos{};
  CHECK(jack_transport_query(other.c->client, &pos) == JackTransportRolling);
  CHECK(double(pos.frame) / pos.frame_rate > 30.);
  CHECK(double(pos.frame) / pos.frame_rate < 31.);

  at.seconds = 100.;
  ep.transport({host_now_ns(), 512, 48000.}, transport_event::located, at);
  wait_ms(300);
  jack_transport_query(other.c->client, &pos);
  CHECK(double(pos.frame) / pos.frame_rate >= 100.);
  CHECK(double(pos.frame) / pos.frame_rate < 101.);

  at.running = false;
  ep.transport({host_now_ns(), 512, 48000.}, transport_event::stopped, at);
  wait_ms(300);
  CHECK(jack_transport_query(other.c->client, &pos) == JackTransportStopped);
}
#else
TEST_CASE("score follows the JACK transport", "[sync][jack]")
{
  SKIP("built without JACK");
}
#endif
