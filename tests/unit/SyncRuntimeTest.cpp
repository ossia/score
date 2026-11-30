// ossia::sync at run time: followers on simulated clocks, the hub on
// real intervals, the MIDI and Art-Net endpoints talking to each other and the
// MIDI protocol's system message hook.

#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/network/context.hpp>
#include <ossia/protocols/midi/midi_device.hpp>
#include <ossia/protocols/midi/midi_protocol.hpp>
#include <ossia/sync/artnet_endpoint.hpp>
#include <ossia/sync/artnet_sync.hpp>
#include <ossia/protocols/artnet/artnet_protocol.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/sync/follower.hpp>
#include <ossia/sync/hub.hpp>
#include <ossia/sync/midi_endpoint.hpp>
#include <ossia/sync/nodes.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <libremidi/configurations.hpp>
#include <libremidi/defaults.hpp>

#include <catch2/catch_all.hpp>

#include <cmath>
#include <random>
#include <vector>
#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include "AllocCounter.hpp"
#include <ossia/editor/curve/curve.hpp>
#include <ossia/editor/curve/curve_segment/linear.hpp>
#include <chrono>

using namespace ossia::sync;

namespace
{
constexpr int64_t s_to_ns = 1'000'000'000;

source_sample seconds_source(double pos, int64_t host_ns, bool running = true)
{
  source_sample s;
  s.valid = true;
  s.running = running;
  s.position = pos;
  s.host_ns = host_ns;
  return s;
}

struct test_interval
{
  std::shared_ptr<ossia::time_sync> s0 = std::make_shared<ossia::time_sync>();
  std::shared_ptr<ossia::time_sync> s1 = std::make_shared<ossia::time_sync>();
  std::shared_ptr<ossia::time_event> e0;
  std::shared_ptr<ossia::time_event> e1;
  std::shared_ptr<ossia::time_interval> itv;

  explicit test_interval(ossia::time_value nominal = ossia::Infinite)
  {
    e0 = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *s0,
        ossia::expressions::make_expression_true());
    s0->insert(s0->get_time_events().end(), e0);
    e1 = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *s1,
        ossia::expressions::make_expression_true());
    s1->insert(s1->get_time_events().end(), e1);
    itv = ossia::time_interval::create(
        [](auto&&...) {}, *e0, *e1, nominal, ossia::Zero, ossia::Infinite);
    itv->start();
  }

  double seconds() const
  {
    return double(itv->get_date().impl) / ossia::flicks_per_second<double>;
  }
  void tick(double dt)
  {
    itv->tick(
        ossia::time_value{int64_t(dt * ossia::flicks_per_second<double>)}, {});
  }
};

//! An endpoint whose source the test sets, and which records what it sends.
struct fake_endpoint final : endpoint
{
  void set(const source_sample& s) { publish(s); }
  struct sent
  {
    double from, to;
  };
  std::vector<sent> sends;
  std::vector<std::pair<transport_event, double>> events;

  void send(const tick_info&, const timeline_state& b, const timeline_state& a) noexcept
      override
  {
    sends.push_back({b.seconds, a.seconds});
  }
  void transport(const tick_info&, transport_event ev, const timeline_state& at) noexcept
      override
  {
    events.emplace_back(ev, at.seconds);
  }
  std::vector<double> tempos;
  std::vector<bool> runs;
  void share_tempo(const tick_info&, double bpm) noexcept override { tempos.push_back(bpm); }
  void share_running(const tick_info&, bool r) noexcept override { runs.push_back(r); }
};
}

namespace
{
//! An interval following a source through the hub, ticked like a root.
struct follow_rig
{
  test_interval t;
  std::shared_ptr<fake_endpoint> src = std::make_shared<fake_endpoint>();
  hub h;
  std::shared_ptr<binding> b = std::make_shared<binding>();
  double now{};

  explicit follow_rig(follow_options o = {})
  {
    b->interval = t.itv.get();
    b->ep = src;
    b->role = binding_role::follow;
    b->options = o;
    h.add(b);
  }
  ~follow_rig() { h.clear(); }

  void step(const source_sample& s, double dt)
  {
    src->set(s);
    const auto ns = int64_t(now * s_to_ns);
    h.start_tick({ns, int(std::lround(dt * 48000.)), 48000.});
    t.tick(dt);
    now += dt;
  }
  chase_state state() const { return b->status->state.load(); }
  double rate() const { return b->status->speed.load(); }
};

follow_options jump_at(double seconds)
{
  follow_options o;
  o.sync.jump_threshold = seconds;
  return o;
}
}

TEST_CASE("a follower locks onto a source running faster than us", "[sync][follow]")
{
  const double drift = GENERATE(0., 300e-6, -500e-6);
  CAPTURE(drift);
  follow_rig r{jump_at(0.25)};
  const double dt = 256. / 48000.;
  double sum_rate = 0.;
  int n = 0;
  double worst = 0.;
  uint64_t relocations_after_lock = 0;
  for(int k = 0; k < 48000 / 256 * 60; k++)
  {
    const double t = k * dt;
    // A source that publishes every 40 ms, its clock off by drift
    const double sample_t = std::floor(t / 0.04) * 0.04;
    r.step(seconds_source(100. + sample_t * (1. + drift), int64_t(sample_t * s_to_ns)), dt);
    if(k == 10)
      relocations_after_lock = r.t.itv->relocations();
    if(t > 30.)
    {
      sum_rate += r.rate();
      n++;
      worst = std::max(worst, std::abs(100. + (t + dt) * (1. + drift) - r.t.seconds()));
    }
  }
  CHECK(r.t.itv->relocations() == relocations_after_lock);
  CHECK(std::abs(sum_rate / n - (1. + drift)) < 50e-6);
  CHECK(worst < 0.002);
}

TEST_CASE("without correction the same source drifts away", "[sync][follow]")
{
  follow_options o = jump_at(0.25);
  o.sync.max_speed_correction = 0.;
  follow_rig r{o};
  const double dt = 256. / 48000.;
  for(int k = 0; k < 48000 / 256 * 600; k++)
  {
    const double t = k * dt;
    r.step(seconds_source(100. + t * (1. + 500e-6), int64_t(t * s_to_ns)), dt);
  }
  CHECK(r.t.itv->relocations() > 1);
}

TEST_CASE("a follower jumps, freewheels and stops", "[sync][follow]")
{
  follow_options o = jump_at(0.25);
  o.sync.dead_reckoning_timeout = 0.5;
  follow_rig r{o};
  const double dt = 0.01;
  auto run = [&](double from_t, double to_t, auto source_at) {
    for(double t = from_t; t < to_t - dt / 2; t += dt)
      r.step(source_at(t), dt);
  };
  run(0., 2., [](double t) { return seconds_source(t, int64_t(t * s_to_ns)); });
  CHECK(r.state() == chase_state::locked);
  CHECK(std::abs(r.t.seconds() - 2.) < 0.02);

  // Ten seconds forward: a locate, not a speed change
  const auto before = r.t.itv->relocations();
  run(2., 2.1, [](double t) { return seconds_source(t + 10., int64_t(t * s_to_ns)); });
  CHECK(r.t.itv->relocations() == before + 1);
  CHECK(std::abs(r.t.seconds() - 12.1) < 0.02);
  CHECK(r.rate() == Catch::Approx(1.).margin(0.05));

  // The source falls silent: keep running for the freewheel time, then stop
  const auto silent = seconds_source(12.1, int64_t(2.1 * s_to_ns));
  run(2.1, 2.5, [&](double) { return silent; });
  CHECK(r.state() == chase_state::freewheel);
  CHECK(r.rate() == Catch::Approx(1.).margin(0.05));
  run(2.5, 5.0, [&](double) { return silent; });
  CHECK(r.state() == chase_state::stopped);
  CHECK(std::abs(r.rate()) < 1e-3);

  // A parked source is followed while stopped, within the jump threshold too
  run(5.0, 5.1, [](double t) { return seconds_source(42., int64_t(t * s_to_ns), false); });
  CHECK(r.t.seconds() == Catch::Approx(42.).epsilon(0).margin(0.001));
  run(5.1, 5.2, [](double t) { return seconds_source(42.1, int64_t(t * s_to_ns), false); });
  CHECK(r.t.seconds() == Catch::Approx(42.1).epsilon(0).margin(0.001));
  CHECK(std::abs(r.rate()) < 1e-3);
}

TEST_CASE("a follower moved by someone else comes back to its source", "[sync][follow]")
{
  follow_rig r{jump_at(0.25)};
  const double dt = 512. / 48000.;
  auto run = [&](double seconds) {
    for(int k = 0, n = int(seconds / dt); k < n; k++)
      r.step(seconds_source(100. + r.now, int64_t(r.now * s_to_ns)), dt);
  };
  run(2.);
  CHECK(std::abs(r.t.seconds() - (100. + r.now)) < 0.01);
  r.t.itv->transport(ossia::time_value{int64_t(10. * ossia::flicks_per_second<double>)});
  run(0.1);
  CHECK(std::abs(r.t.seconds() - (100. + r.now)) < 0.01);
}

TEST_CASE("a follower follows a musical source's tempo", "[sync][follow]")
{
  follow_rig r;
  const double dt = 0.005;
  for(double t = 0.; t < 20.; t += dt)
  {
    source_sample s;
    s.valid = true;
    s.running = true;
    s.domain = time_domain::quarters;
    s.tempo = 140.;
    s.position = t * 140. / 60.;
    s.host_ns = int64_t(t * s_to_ns);
    r.step(s, dt);
  }
  CHECK(r.rate() == Catch::Approx(140. / 120.).margin(0.002));
  CHECK(std::abs(r.t.itv->quarters() - 20. * 140. / 60.) < 0.05);
}

TEST_CASE("the hub drives a following interval and feeds a leading one", "[sync][hub]")
{
  test_interval follower;
  test_interval leader;
  auto src = std::make_shared<fake_endpoint>();
  auto out = std::make_shared<fake_endpoint>();

  hub h;
  auto f = std::make_shared<binding>();
  f->interval = follower.itv.get();
  f->ep = src;
  f->role = binding_role::follow;
  h.add(f);
  auto l = std::make_shared<binding>();
  l->interval = leader.itv.get();
  l->ep = out;
  l->role = binding_role::lead;
  h.add(l);

  const double dt = 512. / 48000.;
  for(int k = 0; k < 2000; k++)
  {
    const double t = k * dt;
    const auto now = int64_t(t * s_to_ns);
    src->set(seconds_source(30. + t, now));
    tick_info tick{now, 512, 48000.};
    h.start_tick(tick);
    follower.tick(dt);
    leader.tick(dt);
    h.end_tick(tick);
  }
  const double t_end = 2000 * dt;
  CHECK(std::abs(follower.seconds() - (30. + t_end)) < 0.02);
  CHECK(f->status->state.load() == chase_state::locked);

  REQUIRE_FALSE(out->events.empty());
  CHECK(out->events.front().first == transport_event::started);
  CHECK(out->sends.size() >= 1990);
  for(std::size_t i = 1; i < out->sends.size(); i++)
    REQUIRE(out->sends[i].from == Catch::Approx(out->sends[i - 1].to));

  // A leader that jumps says so, instead of sending what it skipped
  leader.itv->transport(ossia::time_value{int64_t(100. * ossia::flicks_per_second<double>)});
  h.end_tick({0, 512, 48000.});
  CHECK(out->events.back().first == transport_event::located);
  CHECK(out->events.back().second == Catch::Approx(100.));

  // Removing the follower gives its interval its own speed back
  h.remove(f.get());
  CHECK(follower.itv->get_internal_speed() == 1.);
  h.clear();
  CHECK(out->events.back().first == transport_event::stopped);
}

TEST_CASE("a peer follows, and shares its own tempo, start and stop", "[sync][hub]")
{
  test_interval itv;
  {
    // 120 until 5 s, then 150
    ossia::tempo_curve curve;
    curve.set_x0(0);
    curve.set_y0(120.);
    curve.add_point(
        [](double, double a, double) { return a; },
        int64_t(5. * ossia::flicks_per_second<double>), 120.);
    curve.add_point(
        [](double, double, double b) { return b; },
        int64_t(1e6 * ossia::flicks_per_second<double>), 150.);
    itv.itv->set_tempo_curve(std::move(curve));
  }
  auto link = std::make_shared<fake_endpoint>();
  hub h;
  auto p = std::make_shared<binding>();
  p->interval = itv.itv.get();
  p->ep = link;
  p->role = binding_role::peer;
  h.add(p);

  const double dt = 512. / 48000.;
  int k = 0;
  double beats = 0.;
  auto run = [&](double seconds, double session_tempo) {
    for(const int end = k + int(seconds / dt); k < end; k++)
    {
      const auto now = int64_t(k * dt * s_to_ns);
      source_sample s;
      s.valid = true;
      s.running = true;
      s.domain = time_domain::quarters;
      s.tempo = session_tempo;
      s.position = beats;
      s.host_ns = now;
      link->set(s);
      tick_info tick{now, 512, 48000.};
      h.start_tick(tick);
      itv.tick(dt);
      h.end_tick(tick);
      beats += dt * session_tempo / 60.;
    }
  };

  // Joining: it follows, and says it started once
  run(3., 120.);
  REQUIRE(link->runs.size() == 1);
  CHECK(link->runs[0]);
  CHECK(link->tempos.empty());
  CHECK(p->status->speed.load() == Catch::Approx(1.f).margin(0.01));

  // Its own tempo map goes to 150 at 5 s: shared once
  run(4., 120.);
  REQUIRE(link->tempos.size() == 1);
  CHECK(link->tempos[0] == Catch::Approx(150.).epsilon(0).margin(0.01));

  // The session moving to 165 is followed, not sent back
  run(4., 165.);
  CHECK(link->tempos.size() == 1);
  CHECK(p->status->speed.load() == Catch::Approx(1.1f).margin(0.01));

  // Stopping it says so
  h.clear();
  REQUIRE(link->runs.size() == 2);
  CHECK_FALSE(link->runs[1]);
  CHECK(itv.itv->get_internal_speed() == 1.);
}

TEST_CASE("a MIDI endpoint's MTC and clock are followed by another", "[sync][midi]")
{
  midi_endpoint_options in_opts;
  in_opts.mtc_in = true;
  midi_endpoint receiver{[](auto) {}, in_opts};

  midi_endpoint_options out_opts;
  out_opts.mtc_out = true;
  out_opts.mtc_rate = frame_rate::fps_25;
  out_opts.mtc_offset = 3600.;
  int64_t now = 0;
  midi_endpoint sender{
      [&](std::span<const uint8_t> b) { receiver.receive(b, now); }, out_opts};

  timeline_state st;
  st.running = true;
  const double dt = 256. / 48000.;
  for(int k = 0; k < 400; k++)
  {
    timeline_state next = st;
    next.seconds = st.seconds + dt;
    now = int64_t(next.seconds * s_to_ns);
    sender.send({now, 256, 48000.}, st, next);
    st = next;
  }
  const auto s = receiver.source();
  REQUIRE(s.valid);
  CHECK(s.running);
  CHECK(s.rate == frame_rate::fps_25);
  CHECK(std::abs(s.position_at(now) - (3600. + st.seconds)) < 3. / 25.);

  // Stopping sends a full frame: the receiver is parked at that position
  st.running = false;
  sender.transport({now, 256, 48000.}, transport_event::stopped, st);
  CHECK_FALSE(receiver.source().running);
  CHECK(receiver.source().position == Catch::Approx(3600. + st.seconds).epsilon(0).margin(0.04));
  addressed_message m;
  REQUIRE(receiver.pop_command(m));
  CHECK(std::holds_alternative<msg::locate>(m.msg));
}

TEST_CASE("MIDI clock out is a tempo another endpoint follows", "[sync][midi]")
{
  midi_endpoint_options in_opts;
  in_opts.clock_in = true;
  midi_endpoint receiver{[](auto) {}, in_opts};
  midi_endpoint_options out_opts;
  out_opts.clock_out = true;
  int64_t now = 0;
  midi_endpoint sender{
      [&](std::span<const uint8_t> b) { receiver.receive(b, now); }, out_opts};

  timeline_state st;
  st.running = true;
  st.quarters = 0.;
  sender.transport({0, 256, 48000.}, transport_event::started, st);
  const double dt = 0.001;
  const double qps = 96. / 60.;
  for(int k = 0; k < 8000; k++)
  {
    timeline_state next = st;
    next.quarters = st.quarters + dt * qps;
    now = int64_t((k + 1) * dt * s_to_ns);
    sender.send({now, 48, 48000.}, st, next);
    st = next;
  }
  const auto s = receiver.source();
  CHECK(s.running);
  CHECK(s.domain == time_domain::quarters);
  CHECK(s.tempo == Catch::Approx(96.).margin(0.5));
  CHECK(std::abs(s.position_at(now) - st.quarters) < 2. / 24.);

  std::vector<message> cmds;
  addressed_message m;
  while(receiver.pop_command(m))
    cmds.push_back(m.msg);
  REQUIRE(cmds.size() == 2);
  CHECK(std::holds_alternative<msg::locate_quarters>(cmds[0]));
  CHECK(std::holds_alternative<msg::play>(cmds[1]));
}

TEST_CASE("MMC and MSC commands go from one endpoint to another", "[sync][midi]")
{
  midi_endpoint_options in_opts;
  in_opts.mmc_in = true;
  in_opts.msc_in = true;
  in_opts.device_id = 0x05;
  midi_endpoint receiver{[](auto) {}, in_opts};

  midi_endpoint_options out_opts;
  out_opts.msc_out = true;
  midi_endpoint msc_sender{[&](auto b) { receiver.receive(b, 0); }, out_opts};
  REQUIRE(msc_sender.send_command(
      {0x05, msg::cue{msg::cue_action::go, cue_id{"17.5"}, cue_id{"2"}, {}, 0.}}));
  // Another device's command is not ours
  REQUIRE(msc_sender.send_command({0x06, msg::cue{}}));

  midi_endpoint_options mmc_opts;
  mmc_opts.mmc_out = true;
  mmc_opts.device_id = 0x7F;
  midi_endpoint mmc_sender{[&](auto b) { receiver.receive(b, 0); }, mmc_opts};
  mmc_sender.transport({}, transport_event::stopped, timeline_state{});

  addressed_message m;
  REQUIRE(receiver.pop_command(m));
  auto& cue = std::get<msg::cue>(m.msg);
  CHECK(cue.number.view() == "17.5");
  CHECK(cue.list.view() == "2");
  REQUIRE(receiver.pop_command(m));
  CHECK(std::holds_alternative<msg::stop>(m.msg));
  CHECK_FALSE(receiver.pop_command(m));
}

TEST_CASE("a MIDI device's system messages reach its endpoint", "[sync][midi]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  libremidi::input_configuration conf;
  ossia::net::midi::midi_device dev{
      "midi", std::make_unique<ossia::net::midi::midi_protocol>(
                  ctx, ossia::net::midi::midi_protocol_configuration{"midi"}, conf,
                  libremidi::midi_in_configuration_for(libremidi::API::KEYBOARD))};
  auto& proto = static_cast<ossia::net::midi::midi_protocol&>(dev.get_protocol());

  midi_endpoint_options opts;
  opts.mtc_in = true;
  opts.mmc_in = true;
  {
    midi_endpoint ep{proto, opts};
    auto send = [&](std::vector<uint8_t> bytes) {
      libremidi::message m;
      m.bytes.assign(bytes.begin(), bytes.end());
      conf.on_message(std::move(m));
    };
    send({0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x21, 0x02, 0x03, 0x04, 0xF7});
    send({0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7});
    const auto s = ep.source();
    REQUIRE(s.valid);
    CHECK(s.position == Catch::Approx(3600. + 120. + 3. + 4. / 25.).epsilon(0).margin(1e-9));
    addressed_message m;
    REQUIRE(ep.pop_command(m));
    CHECK(std::holds_alternative<msg::locate>(m.msg));
    REQUIRE(ep.pop_command(m));
    CHECK(std::holds_alternative<msg::play>(m.msg));
  }
  CHECK(proto.system_listeners.empty());
}

TEST_CASE("MTC played faster or backwards is read at its speed and followed", "[sync][midi]")
{
  const double speed = GENERATE(1.5, 0.5, -1.0);
  CAPTURE(speed);
  midi_endpoint_options opts;
  opts.mtc_in = true;
  midi_endpoint rx{[](auto) {}, opts};

  follow_rig r;
  // Timecode from 1 h, its quarter frames every 10 ms of timecode at 25 fps,
  // arriving `speed` times as fast
  const double start = 3600.;
  const double qf = 1. / 100.;
  int64_t q = 0;
  double worst = 0.;
  const double dt = 512. / 48000.;
  double next_qf_wall = 0.;
  auto send_until = [&](double wall) {
    while(next_qf_wall <= wall)
    {
      const int64_t cycle = q / 8;
      const int piece = speed > 0 ? int(q % 8) : 7 - int(q % 8);
      const double direction = speed > 0 ? 1. : -1.;
      const auto t
          = from_seconds(start + direction * double(cycle * 8) * qf, frame_rate::fps_25);
      const uint8_t data = mtc_quarter_frame(t, piece);
      const uint8_t b[2]{0xF1, data};
      rx.receive(b, int64_t(next_qf_wall * s_to_ns));
      q++;
      next_qf_wall += qf / std::abs(speed);
    }
  };
  for(int k = 0; k < 600; k++)
  {
    send_until(r.now);
    r.step(rx.source(), dt);
    if(k > 400)
    {
      const double expected = start + speed * r.now;
      worst = std::max(worst, std::abs(r.t.seconds() - expected));
    }
  }
  const auto s = rx.source();
  CHECK(s.running);
  CHECK(s.speed == Catch::Approx(speed).epsilon(0).margin(0.02 * std::abs(speed)));
  CHECK(r.rate() == Catch::Approx(speed).epsilon(0).margin(0.02 * std::abs(speed)));
  CAPTURE(worst);
  CHECK(worst < 0.1);
}

TEST_CASE("MTC that jumps while running is followed without slowing down", "[sync][midi]")
{
  midi_endpoint_options opts;
  opts.mtc_in = true;
  midi_endpoint rx{[](auto) {}, opts};
  follow_rig r;
  const double qf = 1. / 100.;
  const double speed = GENERATE(1.0, 1.5);
  CAPTURE(speed);
  double origin = 3600.;
  int64_t q = 0;
  double next_qf_wall = 0.;
  auto timecode_at = [&](double wall) { return origin + speed * wall; };
  auto send_until = [&](double wall) {
    while(next_qf_wall <= wall)
    {
      const int64_t cycle = q / 8;
      const int piece = int(q % 8);
      const auto t = from_seconds(origin + double(cycle * 8) * qf, frame_rate::fps_25);
      const uint8_t b[2]{0xF1, mtc_quarter_frame(t, piece)};
      rx.receive(b, int64_t(next_qf_wall * s_to_ns));
      q++;
      next_qf_wall += qf / speed;
    }
  };
  const double dt = 512. / 48000.;
  int k = 0;
  for(; k < 300; k++)
  {
    send_until(r.now);
    r.step(rx.source(), dt);
  }
  // A jump of a minute: a full frame, then the code goes on from there
  const double wall_jump = next_qf_wall;
  const double new_origin = std::floor((timecode_at(wall_jump) + 60.) * 25.) / 25.;
  origin = new_origin - speed * wall_jump;
  q = 0;
  const double base = new_origin;
  auto send_from_jump = [&](double wall) {
    while(next_qf_wall <= wall)
    {
      const int64_t cycle = q / 8;
      const int piece = int(q % 8);
      const auto t = from_seconds(base + double(cycle * 8) * qf, frame_rate::fps_25);
      const uint8_t b[2]{0xF1, mtc_quarter_frame(t, piece)};
      rx.receive(b, int64_t(next_qf_wall * s_to_ns));
      q++;
      next_qf_wall += qf / speed;
    }
  };
  const auto ff = mtc_full_frame(from_seconds(base, frame_rate::fps_25), 0x7F);
  rx.receive(ff, int64_t(wall_jump * s_to_ns));
  double worst = 0.;
  for(; k < 700; k++)
  {
    send_from_jump(r.now);
    r.step(rx.source(), dt);
    if(r.now > wall_jump + 0.3)
      worst = std::max(worst, std::abs(r.t.seconds() - (base + speed * (r.now - wall_jump))));
  }
  CAPTURE(worst);
  CHECK(worst < 0.03);
  CHECK(rx.source().running);
}

TEST_CASE("a MIDI clock with jitter is read at its tempo", "[sync][midi]")
{
  midi_endpoint_options opts;
  opts.clock_in = true;
  midi_endpoint rx{[](auto) {}, opts};
  std::mt19937 rng{3};
  std::uniform_real_distribution<double> jitter{-0.002, 0.002};
  const double tempo = GENERATE(120., 90.);
  CAPTURE(tempo);
  const double period = 60. / (tempo * 24.);
  const uint8_t start[1]{0xFA};
  rx.receive(start, 0);
  double worst = 0.;
  for(int k = 1; k < 24 * 16; k++)
  {
    const uint8_t tick[1]{0xF8};
    rx.receive(tick, int64_t((k * period + jitter(rng)) * s_to_ns));
    if(k > 24 * 4)
      worst = std::max(worst, std::abs(rx.source().tempo - tempo));
  }
  CAPTURE(worst);
  CHECK(worst < 0.5);
}

TEST_CASE("a MIDI device carries its sync as nodes of its own", "[sync][midi][nodes]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  libremidi::input_configuration conf;
  ossia::net::midi::midi_device dev{
      "midi", std::make_unique<ossia::net::midi::midi_protocol>(
                  ctx, ossia::net::midi::midi_protocol_configuration{"midi"}, conf,
                  libremidi::midi_in_configuration_for(libremidi::API::KEYBOARD))};
  auto& proto = static_cast<ossia::net::midi::midi_protocol&>(dev.get_protocol());

  midi_endpoint_options opts;
  opts.mtc_in = true;
  opts.mmc_in = true;
  auto ep = std::make_shared<midi_endpoint>(proto, opts);
  {
    endpoint_nodes mtc{dev.get_root_node(), ep, {.name = "mtc", .clock = true, .receive = true}};
    endpoint_nodes mmc{
        dev.get_root_node(), ep,
        {.name = "mmc", .commands = {.transport = true}, .receive = true}};
    REQUIRE(mtc.node());
    auto& root = dev.get_root_node();
    REQUIRE(ossia::net::find_node(root, "/mtc/running"));
    REQUIRE(ossia::net::find_node(root, "/mmc/play"));

    // The MIDI protocol leaves them alone
    auto running = ossia::net::find_node(root, "/mtc/running")->get_parameter();
    ossia::net::protocol_base& base = proto;
    CHECK_FALSE(base.observe(*running, true));
    CHECK_FALSE(base.pull(*running));

    // Channels are still the MIDI ones
    auto& chan = ossia::net::find_or_create_node(root, "1");
    CHECK(chan.get_name() == "1");

    // What comes in shows on them
    libremidi::message m;
    const uint8_t full[] = {0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x21, 0x02, 0x03, 0x04, 0xF7};
    m.bytes.assign(std::begin(full), std::end(full));
    conf.on_message(std::move(m));
    mtc.poll();
    CHECK(ossia::convert<std::string>(ossia::net::find_node(root, "/mtc")->get_parameter()->value())
          == "01:02:03:04");
  }
  CHECK_FALSE(ossia::net::find_node(dev.get_root_node(), "/mtc"));
  ep.reset();
  CHECK(proto.system_listeners.empty());
}

TEST_CASE("a clock that only sends positions is measured at its speed", "[sync]")
{
  const double speed = GENERATE(1.0, 2.0, 0.5, -1.0);
  CAPTURE(speed);
  speed_estimator est;
  std::mt19937 rng{5};
  std::uniform_real_distribution<double> jitter{-0.002, 0.002};
  double got = 0.;
  for(int k = 0; k < 90; k++)
  {
    const double t = k / 30.;
    got = est.update(100. + speed * t, int64_t((t + jitter(rng)) * s_to_ns));
  }
  CHECK(got == Catch::Approx(speed).epsilon(0).margin(0.05 * std::abs(speed)));

  // A jump keeps the speed; a stop and a new start measure again
  got = est.update(500., int64_t(3.1 * s_to_ns));
  CHECK(got == Catch::Approx(speed).epsilon(0).margin(0.05 * std::abs(speed)));
  est.reset();
  CHECK(est.update(0., int64_t(4. * s_to_ns), 1.) == 1.);
}

TEST_CASE("Art-Net timecode at another speed is followed at it", "[sync][artnet]")
{
  const double speed = GENERATE(1.5, 0.5);
  CAPTURE(speed);
  artnet_endpoint_options in_opts;
  in_opts.timecode_in = true;
  artnet_endpoint rx{[](auto) {}, in_opts};
  follow_rig r;
  const double frame = 1. / 25.;
  double next = 0.;
  int64_t f = 0;
  const double dt = 512. / 48000.;
  double worst = 0.;
  for(int k = 0; k < 800; k++)
  {
    while(next <= r.now)
    {
      const auto t = from_frame_count(25 * 3600 + f, frame_rate::fps_25);
      const auto p = encode_artnet_timecode(t);
      rx.receive(p, int64_t(next * s_to_ns));
      f++;
      next += frame / speed;
    }
    r.step(rx.source(), dt);
    if(k > 500)
      worst = std::max(worst, std::abs(r.t.seconds() - (3600. + speed * r.now)));
  }
  CHECK(rx.source().speed == Catch::Approx(speed).epsilon(0).margin(0.03 * speed));
  CHECK(r.rate() == Catch::Approx(speed).epsilon(0).margin(0.03 * speed));
  CAPTURE(worst);
  CHECK(worst < 0.08);
}

TEST_CASE("an Art-Net input gets its packets whatever its interface, and shares its port", "[sync][artnet]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  const uint16_t port = 26454;
  // An interface this machine does not have, and another input on the port
  auto make = [&](const char* bind) {
    auto dev = std::make_unique<ossia::net::generic_device>(
        std::make_unique<ossia::net::artnet_input_protocol>(
            ctx, ossia::net::dmx_config{},
            ossia::net::inbound_socket_configuration{.bind = bind, .port = port}),
        "artnet");
    return dev;
  };
  artnet_endpoint_options o;
  o.timecode_in = true;
  boost::asio::ip::udp::socket tx{ctx->context};
  tx.open(boost::asio::ip::udp::v4());
  const auto p = encode_artnet_timecode(from_seconds(3723.16, frame_rate::fps_25));
  auto send = [&] {
    for(int i = 0; i < 5; i++)
    {
      tx.send_to(boost::asio::buffer(p.data(), p.size()),
                 {boost::asio::ip::make_address("127.0.0.1"), port});
      ctx->context.restart();
      ctx->context.run_for(std::chrono::milliseconds(20));
    }
  };

  std::unique_ptr<ossia::net::generic_device> a, b;
  REQUIRE_NOTHROW(a = make("192.0.2.1"));
  artnet_endpoint ea{dynamic_cast<ossia::net::artnet_input_protocol*>(&a->get_protocol()), nullptr, o};
  send();
  CHECK(ea.source().valid);
  CHECK(ea.source().position == Catch::Approx(3723.16).epsilon(0).margin(1e-6));

  REQUIRE_NOTHROW(b = make("0.0.0.0"));
  artnet_endpoint eb{dynamic_cast<ossia::net::artnet_input_protocol*>(&b->get_protocol()), nullptr, o};
  send();
  CHECK(eb.source().valid);
}

TEST_CASE("Art-Net timecode and triggers go from one endpoint to another", "[sync][artnet]")
{
  artnet_endpoint_options in_opts;
  in_opts.timecode_in = true;
  in_opts.trigger_in = true;
  artnet_endpoint receiver{[](auto) {}, in_opts};

  artnet_endpoint_options out_opts;
  out_opts.timecode_out = true;
  out_opts.trigger_out = true;
  out_opts.rate = frame_rate::fps_30;
  int64_t now = 0;
  int packets = 0;
  artnet_endpoint sender{
      [&](std::span<const uint8_t> p) {
    receiver.receive(p, now);
    packets++;
  },
      out_opts};

  timeline_state st;
  st.running = true;
  st.seconds = 10.;
  const double dt = 0.01;
  for(int k = 0; k < 100; k++)
  {
    timeline_state next = st;
    next.seconds += dt;
    now = int64_t(next.seconds * s_to_ns);
    sender.send({now, 480, 48000.}, st, next);
    st = next;
  }
  CHECK(packets == 30);
  const auto s = receiver.source();
  CHECK(s.running);
  CHECK(std::abs(s.position - 11.) < 2. / 30.);

  REQUIRE(sender.send_command({0x7F, msg::macro{7}}));
  addressed_message m;
  REQUIRE(receiver.pop_command(m));
  CHECK(std::get<msg::macro>(m.msg).number == 7);
}

TEST_CASE("a process knows the interval it is in", "[sync][hub]")
{
  test_interval t;
  auto p = std::make_shared<ossia::node_process>(
      std::make_shared<ossia::nodes::forward_node>());
  CHECK(p->parent_interval == nullptr);
  t.itv->add_time_process(p);
  CHECK(p->parent_interval == t.itv.get());
  t.itv->remove_time_process(p.get());
  CHECK(p->parent_interval == nullptr);
}

TEST_CASE("an interval located past its end runs on up to its max", "[sync][hub]")
{
  using ossia::time_value;
  const auto at = [](double s) { return time_value{int64_t(s * ossia::flicks_per_second<double>)}; };
  auto start_at = [](test_interval& t, time_value where) {
    t.itv->stop();
    t.itv->offset(where);
    t.itv->start();
  };

  // Infinite max: past the nominal end is still inside it
  test_interval open{at(16.)};
  start_at(open, at(20.));
  CHECK(open.itv->running());
  CHECK(open.seconds() == Catch::Approx(20.));

  // A max, or rigid: past it, it ends
  test_interval bounded{at(16.)};
  bounded.itv->set_max_duration(at(30.));
  start_at(bounded, at(20.));
  CHECK(bounded.itv->running());
  start_at(bounded, at(30.));
  CHECK_FALSE(bounded.itv->running());

  test_interval rigid{at(16.)};
  rigid.itv->set_max_duration(at(16.));
  rigid.itv->set_min_duration(at(16.));
  start_at(rigid, at(20.));
  CHECK_FALSE(rigid.itv->running());

  // A follower of a source past the nominal end follows it there
  test_interval follower{at(16.)};
  auto src = std::make_shared<fake_endpoint>();
  hub h;
  auto f = std::make_shared<binding>();
  f->interval = follower.itv.get();
  f->ep = src;
  h.add(f);
  const double dt = 512. / 48000.;
  for(int k = 0; k < 200; k++)
  {
    const double t = 20. + k * dt;
    const auto now = int64_t(t * s_to_ns);
    src->set(seconds_source(t, now));
    h.start_tick({now, 512, 48000.});
    follower.tick(dt);
    h.end_tick({now, 512, 48000.});
  }
  CHECK(f->status->state.load() == chase_state::locked);
  CHECK(std::abs(follower.seconds() - (20. + 200 * dt)) < 0.02);
}

TEST_CASE("a source that wraps is followed in phase, not in position", "[sync][follow]")
{
  // A Link session: beat 12345.25 and on, in bars of 4
  follow_rig r;
  const double tempo = 120.;
  const double dt = 512. / 48000.;
  double worst_jump = 0.;
  for(int k = 0; k < 2000; k++)
  {
    source_sample s;
    s.valid = true;
    s.running = true;
    s.domain = time_domain::quarters;
    s.tempo = tempo;
    s.position = 12345.25 + k * dt * tempo / 60.;
    s.host_ns = int64_t(r.now * s_to_ns);
    s.wrap = 4.;
    const double before = r.t.itv->quarters();
    r.step(s, dt);
    const double after = r.t.itv->quarters();
    worst_jump = std::max(worst_jump, std::abs(after - before));
  }
  const double local = r.t.itv->quarters();
  const double phase = std::remainder(local - (12345.25 + 2000 * dt * tempo / 60.), 4.);
  CHECK(std::abs(phase) < 0.05);
  CHECK(local < 100.);
  CHECK(worst_jump <= 2.);

  // The session stops: so does the interval, on that block, and it stays there
  source_sample stopped;
  stopped.valid = true;
  stopped.running = false;
  stopped.domain = time_domain::quarters;
  stopped.tempo = tempo;
  stopped.wrap = 4.;
  stopped.position = 12345.25 + 2000 * dt * tempo / 60.;
  stopped.host_ns = int64_t(r.now * s_to_ns);
  r.step(stopped, dt);
  const double held = r.t.itv->quarters();
  CHECK(std::abs(held - local) < 2. * dt * tempo / 60.);
  for(int k = 0; k < 100; k++)
  {
    stopped.position += dt * tempo / 60.;
    stopped.host_ns = int64_t(r.now * s_to_ns);
    r.step(stopped, dt);
  }
  CHECK(r.t.itv->quarters() == held);
  CHECK(r.state() == chase_state::stopped);
}

TEST_CASE("an interval joins a wrapping source on its next bar line", "[sync][follow]")
{
  // A Link session past the middle of its bar: the start waits for the next one
  const double start = GENERATE(0.0, 0.7, 1.9, 2.1, 2.635, 3.9);
  CAPTURE(start);
  follow_rig r;
  const double tempo = 120.;
  const double dt = 512. / 48000.;
  auto beat_at = [&](int k) { return 1000. + start + k * dt * tempo / 60.; };
  auto sample = [&](int k) {
    source_sample s;
    s.valid = true;
    s.running = true;
    s.domain = time_domain::quarters;
    s.tempo = tempo;
    s.position = beat_at(k);
    s.host_ns = int64_t(r.now * s_to_ns);
    s.wrap = 4.;
    return s;
  };
  double worst = 0.;
  for(int k = 0; k < 1000; k++)
  {
    r.step(sample(k), dt);
    const double local = r.t.itv->quarters();
    if(beat_at(k) < 1004. - 1e-9 && start > 2.)
      CHECK(local == 0.);
    if(k > 400)
      worst = std::max(worst, std::abs(std::remainder(local - beat_at(k + 1), 4.)));
  }
  CHECK(worst < 0.01);
  CHECK(r.state() == chase_state::locked);
}

TEST_CASE("an exact tempo change of a wrapping source keeps the phase", "[sync][follow]")
{
  // A Link session jumping between tempos while it plays
  const double to = GENERATE(140., 20., 999.);
  CAPTURE(to);
  follow_rig r;
  const double dt = 512. / 48000.;
  double beat = 1000.;
  double tempo = 120.;
  double worst = 0.;
  for(int k = 0; k < 1200; k++)
  {
    if(k == 400)
      tempo = to;
    if(k == 800)
      tempo = 120.;
    source_sample s;
    s.valid = true;
    s.running = true;
    s.domain = time_domain::quarters;
    s.tempo = tempo;
    s.position = beat;
    s.host_ns = int64_t(r.now * s_to_ns);
    s.wrap = 4.;
    s.exact_speed = true;
    r.step(s, dt);
    beat += dt * tempo / 60.;
    if(k > 200)
      worst = std::max(
          worst, std::abs(std::remainder(r.t.itv->quarters() - beat, 4.)) * 60. / tempo);
  }
  CAPTURE(worst);
  CHECK(worst < 0.003);
}

TEST_CASE("a clock that goes quiet is followed for the dead reckoning time, then not at all", "[sync][follow]")
{
  follow_rig r;
  const double dt = 512. / 48000.;
  int k = 0;
  for(; k < 200; k++)
    r.step(seconds_source(10. + r.now, int64_t(r.now * s_to_ns)), dt);
  REQUIRE(r.rate() == Catch::Approx(1.).margin(0.01));
  const auto last = seconds_source(10. + r.now, int64_t(r.now * s_to_ns));
  const double quiet_at = r.now;
  double first_still = -1.;
  for(; k < 600; k++)
  {
    r.step(last, dt);
    const double since = r.now - quiet_at;
    if(since < 2.2)
      CHECK(r.rate() > 0.9);
    if(first_still < 0. && r.rate() == 0.)
      first_still = since;
  }
  CAPTURE(first_still);
  // Stale after a quarter of a second, then two seconds of dead reckoning
  CHECK(first_still > 2.2);
  CHECK(first_still < 2.3);
}

TEST_CASE("a clock that says it stopped, then goes quiet, is stopped at once", "[sync][follow]")
{
  for(int held : {1, 3, 25})
  {
    CAPTURE(held);
    follow_rig r;
    const double dt = 512. / 48000.;
    for(int k = 0; k < 200; k++)
      r.step(seconds_source(10. + r.now, int64_t(r.now * s_to_ns)), dt);
    REQUIRE(r.rate() == Catch::Approx(1.).margin(0.01));
    const double at = 10. + r.now;
    const double stop_at = r.now;
    for(int k = 0; k < 400; k++)
    {
      const double since = r.now - stop_at;
      auto s = seconds_source(at, int64_t(std::min(since, (held - 1) * 0.04) * s_to_ns + stop_at * s_to_ns));
      s.running = false;
      r.step(s, dt);
      if(since > 0.05)
      {
        INFO("after " << since << " s");
        REQUIRE(r.rate() == 0.);
      }
    }
  }
}

TEST_CASE("two followers on one interval: the first one drives it", "[sync][follow]")
{
  follow_rig r{jump_at(0.25)};
  auto other_src = std::make_shared<fake_endpoint>();
  auto other = std::make_shared<binding>();
  other->interval = r.t.itv.get();
  other->ep = other_src;
  other->role = binding_role::follow;
  r.h.add(other);

  const double dt = 0.01;
  for(int k = 0; k < 200; k++)
  {
    const double t = k * dt;
    other_src->set(seconds_source(500. + t, int64_t(t * s_to_ns)));
    r.step(seconds_source(100. + t, int64_t(t * s_to_ns)), dt);
  }
  CHECK(r.state() == chase_state::locked);
  CHECK(other->status->state.load() == chase_state::conflict);
  CHECK(r.t.seconds() == Catch::Approx(102.).epsilon(0).margin(0.05));
  const auto conflicts = r.t.itv->drive_conflicts();
  CHECK(conflicts > 0);

  // The first goes away: the other one takes over
  r.h.remove(r.b.get());
  for(int k = 200; k < 400; k++)
  {
    const double t = k * dt;
    other_src->set(seconds_source(500. + t, int64_t(t * s_to_ns)));
    r.step(seconds_source(100. + t, int64_t(t * s_to_ns)), dt);
  }
  CHECK(other->status->state.load() == chase_state::locked);
  CHECK(r.t.seconds() == Catch::Approx(504.).epsilon(0).margin(0.05));
  CHECK(r.t.itv->drive_conflicts() == conflicts);
}

TEST_CASE("MIDI clock out: after a locate, Song Position and the first clock agree", "[sync][midi]")
{
  std::vector<std::vector<uint8_t>> out;
  midi_endpoint_options o;
  o.clock_out = true;
  midi_endpoint tx{[&](std::span<const uint8_t> b) { out.emplace_back(b.begin(), b.end()); }, o};

  // Located while playing at 1.1 quarters: the receiver goes on from the next
  // sixteenth, 1.25 quarters, on the next clock
  timeline_state at;
  at.running = true;
  at.quarters = 1.1;
  tx.transport(tick_info{0, 512, 48000.}, transport_event::located, at);
  REQUIRE(out.size() == 3);
  CHECK(out[0] == std::vector<uint8_t>{0xFC});
  CHECK(out[1] == std::vector<uint8_t>{0xF2, 5, 0});
  CHECK(out[2] == std::vector<uint8_t>{0xFB});
  out.clear();

  auto run = [&](double from, double to) {
    timeline_state a = at, b = at;
    a.quarters = from;
    b.quarters = to;
    tx.send(tick_info{0, 512, 48000.}, a, b);
  };
  // Nothing before 1.25
  run(1.1, 1.24);
  CHECK(out.empty());
  // The clock of 1.25, then one every 1/24
  run(1.24, 1.25 + 2.5 / 24.);
  CHECK(out.size() == 3);
  for(auto& m : out)
    CHECK(m == std::vector<uint8_t>{0xF8});
}

TEST_CASE("a source on the engine's clock is located, never chased", "[sync][follow][jack]")
{
  follow_rig r;
  const double dt = 512. / 48000.;
  auto locked = [&](double pos, bool running = true) {
    auto s = seconds_source(pos, int64_t(r.now * s_to_ns), running);
    s.engine_locked = true;
    return s;
  };

  // Where the source is at the start of each tick, to the sample
  for(int k = 0; k < 100; k++)
    r.step(locked(20. + k * dt), dt);
  CHECK(r.state() == chase_state::locked);
  CHECK(r.rate() == 1.f);
  CHECK(r.t.itv->relocations() == 1);
  CHECK(r.t.seconds() == Catch::Approx(20. + 100 * dt).epsilon(0).margin(1e-9));

  // It jumps: the interval with it, at once
  for(int k = 0; k < 10; k++)
    r.step(locked(300. + k * dt), dt);
  CHECK(r.t.itv->relocations() == 2);
  CHECK(r.t.seconds() == Catch::Approx(300. + 10 * dt).epsilon(0).margin(1e-9));

  // Stopped: it holds still where the source is
  for(int k = 0; k < 10; k++)
    r.step(locked(300. + 10 * dt, false), dt);
  CHECK(r.state() == chase_state::stopped);
  CHECK(r.t.seconds() == Catch::Approx(300. + 10 * dt).epsilon(0).margin(1e-9));
}

TEST_CASE("a command an endpoint sent does not come back to it", "[sync][echo]")
{
  auto ep = std::make_shared<fake_endpoint>();
  lead_state st;
  timeline_state at;
  at.running = true;
  const int64_t t0 = 1'000'000'000;
  auto tick = [&](int64_t ns) { return tick_info{ns, 512, 48000.}; };

  // It sent Play: score's start is not sent back
  ep->expect_echo(transport_event::started, t0);
  lead_tick(*ep, st, at, tick(t0 + 10'000'000), 1.);
  CHECK(ep->events.empty());

  // A locate from elsewhere still goes to it
  at.seconds = 10.;
  lead_tick(*ep, st, at, tick(t0 + 20'000'000), 1.);
  REQUIRE(ep->events.size() == 1);
  CHECK(ep->events.back().first == transport_event::located);

  // Expected but late: it is not an echo any more
  ep->expect_echo(transport_event::stopped, t0);
  at.running = false;
  lead_tick(*ep, st, at, tick(t0 + 2'000'000'000), 1.);
  REQUIRE(ep->events.size() == 2);
  CHECK(ep->events.back().first == transport_event::stopped);
}

TEST_CASE("an interval counts its bars through its signature changes", "[sync][transport]")
{
  // 120 BPM: a quarter is half a second
  auto bar_at = [](ossia::time_signature_map map, double seconds) {
    test_interval t;
    t.itv->set_time_signature_map(std::move(map));
    for(double s = 0.; s < seconds - 1e-9; s += 0.01)
      t.tick(0.01);
    t.tick(0.);
    return t.itv->current_transport_info().musical_start_bar_index;
  };
  const auto q = [](double quarters) {
    return ossia::time_value{int64_t(quarters * ossia::quarter_duration<double>)};
  };

  // Two bars of 4/4, then 3/4: at 10 quarters, in the third bar
  CHECK(bar_at({{q(0), {4, 4}}, {q(8), {3, 4}}}, 5.) == 2);
  // 10.5 quarters: still the third; 11.5 quarters: the fourth
  CHECK(bar_at({{q(0), {4, 4}}, {q(8), {3, 4}}}, 5.25) == 2);
  CHECK(bar_at({{q(0), {4, 4}}, {q(8), {3, 4}}}, 5.75) == 3);
  // A 4/4 bar cut short at 6 quarters by a 3/4 still counts
  CHECK(bar_at({{q(0), {4, 4}}, {q(6), {3, 4}}}, 3.75) == 2);
  // One signature: bars from the start
  CHECK(bar_at({{q(0), {3, 4}}}, 5.) == 3);
}

TEST_CASE("following, leading and MIDI out do not allocate on the audio thread", "[sync][realtime]")
{
  midi_endpoint_options out_opts;
  out_opts.mtc_out = true;
  out_opts.clock_out = true;
  out_opts.mtc_rate = frame_rate::fps_25;
  std::vector<uint8_t> wire;
  wire.reserve(1 << 16);
  auto sender = std::make_shared<midi_endpoint>(
      [&](std::span<const uint8_t> b) { wire.insert(wire.end(), b.begin(), b.end()); },
      out_opts);

  follow_rig r;
  test_interval led;
  auto lead = std::make_shared<binding>();
  lead->interval = led.itv.get();
  lead->ep = sender;
  lead->role = binding_role::lead;

  alloc_counter::scope count;
  r.h.add(lead);
  double now = 0.;
  for(int i = 0; i < 500; i++)
  {
    r.step(seconds_source(10. + now, int64_t(now * s_to_ns)), 256. / 48000.);
    led.tick(256. / 48000.);
    r.h.end_tick({int64_t(now * s_to_ns), 256, 48000.});
    now += 256. / 48000.;
  }
  r.h.remove(lead.get());
  CHECK(count.allocations() == 0);
  CHECK(r.state() == chase_state::locked);
  CHECK_FALSE(wire.empty());
}

TEST_CASE("the hub refuses a binding past its capacity instead of growing", "[sync][hub][realtime]")
{
  hub h;
  test_interval t;
  std::vector<std::shared_ptr<binding>> bs;
  for(std::size_t i = 0; i <= hub::max_bindings; i++)
  {
    auto b = std::make_shared<binding>();
    b->interval = t.itv.get();
    b->ep = std::make_shared<fake_endpoint>();
    bs.push_back(b);
  }
  alloc_counter::scope count;
  for(auto& b : bs)
    h.add(b);
  CHECK(count.allocations() == 0);
  CHECK(h.bindings().size() == hub::max_bindings);
  CHECK(bs.back()->status->state.load() == chase_state::refused);
  h.clear();
}

TEST_CASE("a tempo curve's physical time costs the same an hour in", "[sync][tempo]")
{
  test_interval t;
  ossia::tempo_curve c;
  c.set_x0(0);
  c.set_y0(60.);
  c.add_point(ossia::curve_segment_linear<double>{}, int64_t(3600. * ossia::flicks_per_second<double>), 120.);
  t.itv->set_tempo_curve(c);

  // 60 → 120 bpm over an hour: ∫ 120/(60 + 60 s/3600) ds
  auto expected = [](double s) { return 120. * 3600. / 60. * std::log(1. + s / 3600.); };
  for(double s : {0.5, 10.25, 1800., 3599.9, 3600., 4000.})
  {
    const auto date = ossia::time_value{int64_t(s * ossia::flicks_per_second<double>)};
    const double phys = t.itv->physical_seconds(date);
    const double want = s <= 3600. ? expected(s) : expected(3600.) + (s - 3600.);
    CAPTURE(s);
    CHECK(phys == Catch::Approx(want).epsilon(0).margin(1e-3));
    CHECK(
        double(t.itv->date_at_physical(phys).impl) / ossia::flicks_per_second<double>
        == Catch::Approx(s).epsilon(0).margin(1e-3));
  }

  alloc_counter::scope count;
  const auto t0 = std::chrono::steady_clock::now();
  for(int i = 0; i < 1000; i++)
    (void)t.itv->physical_seconds(ossia::time_value{int64_t((3500. + i) * ossia::flicks_per_second<double>)});
  const auto took = std::chrono::steady_clock::now() - t0;
  CHECK(count.allocations() == 0);
  CHECK(took < std::chrono::milliseconds(1000));
}
