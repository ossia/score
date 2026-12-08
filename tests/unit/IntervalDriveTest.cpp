// How an interval's time is driven: its speed, the Tempo process's Tempo,
// Speed and Position inlets, and a sync follower, through the same tick path
// as score's root interval.

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/sync/hub.hpp>

#include <catch2/catch_all.hpp>

#include <cmath>
#include <optional>

namespace
{
constexpr double fps = ossia::flicks_per_second<double>;
constexpr int frames = 512;
constexpr double rate = 48000.;
constexpr double dt = frames / rate;

struct rig
{
  ossia::execution_state st;
  std::shared_ptr<ossia::graph_interface> graph;
  std::shared_ptr<ossia::scenario> scen = std::make_shared<ossia::scenario>();
  std::shared_ptr<ossia::time_interval> itv;
  int64_t frame{};

  explicit rig(std::optional<double> tempo)
  {
    st.sampleRate = rate;
    st.bufferSize = frames;
    st.samplesToModelRatio = fps / rate;
    st.modelToSamplesRatio = rate / fps;
    graph = ossia::make_graph(ossia::graph_setup_options{});

    auto start_sync = scen->get_start_time_sync();
    auto start_ev = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *start_sync,
        ossia::expressions::make_expression_true());
    start_sync->insert(start_sync->get_time_events().end(), start_ev);
    auto end_sync = std::make_shared<ossia::time_sync>();
    scen->add_time_sync(end_sync);
    auto end_ev = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *end_sync,
        ossia::expressions::make_expression_true());
    end_sync->insert(end_sync->get_time_events().end(), end_ev);
    itv = ossia::time_interval::create(
        [](auto&&...) {}, *start_ev, *end_ev, ossia::time_value{int64_t(1000. * fps)},
        ossia::time_value{int64_t(1000. * fps)}, ossia::Infinite);
    scen->add_time_interval(itv);
    if(tempo)
    {
      ossia::tempo_curve curve;
      curve.set_x0(0);
      curve.set_y0(*tempo);
      curve.add_point(
          [](double, double a, double) { return a; }, int64_t(1e6 * fps), *tempo);
      itv->set_tempo_curve(std::move(curve));
    }
    scen->start();
  }

  ~rig() { graph->clear(); }

  ossia::nodes::interval& node()
  {
    return static_cast<ossia::nodes::interval&>(*itv->node);
  }
  double date() const { return double(itv->get_date().impl) / fps; }
  double host_seconds() const { return frame / rate; }
  int64_t host_ns() const { return int64_t(host_seconds() * 1e9); }

  template <typename F = void (*)()>
  void run(double seconds, F before = [] {})
  {
    ossia::buffer_tick tick{st, *graph, *scen, {}};
    const int n = int(std::lround(seconds / dt));
    for(int i = 0; i < n; i++)
    {
      before();
      tick(frames, host_seconds());
      frame += frames;
    }
  }
};

ossia::sync::source_sample seconds_at(double pos, int64_t host_ns)
{
  ossia::sync::source_sample s;
  s.valid = true;
  s.running = true;
  s.position = pos;
  s.host_ns = host_ns;
  return s;
}

struct clock_endpoint final : ossia::sync::endpoint
{
  void set(const ossia::sync::source_sample& s) { publish(s); }
};
}

TEST_CASE("an interval runs at its own speed", "[sync][drive]")
{
  rig r{std::nullopt};
  r.run(1.);
  CHECK(r.date() == Catch::Approx(1.).epsilon(0).margin(dt));
  r.itv->set_speed(0.5);
  r.run(1.);
  CHECK(r.date() == Catch::Approx(1.5).epsilon(0).margin(dt));
}

TEST_CASE("a tempo curve scales an interval's date to the root tempo", "[sync][drive]")
{
  const double tempo = GENERATE(120., 60., 180.);
  CAPTURE(tempo);
  rig r{tempo};
  r.run(2.);
  CHECK(r.date() == Catch::Approx(2. * tempo / 120.).epsilon(0).margin(2 * dt));
}

TEST_CASE("the Tempo inlet overrides the curve", "[sync][drive]")
{
  rig r{120.};
  r.node().tempo = 90.f;
  r.run(2.);
  CHECK(r.date() == Catch::Approx(1.5).epsilon(0).margin(2 * dt));
}

TEST_CASE("the Speed inlet multiplies the interval's own speed", "[sync][drive]")
{
  rig r{120.};
  r.node().speed_override = 2.f;
  r.run(1.);
  CHECK(r.date() == Catch::Approx(2.).epsilon(0).margin(2 * dt));
  r.itv->set_speed(0.5);
  r.run(1.);
  CHECK(r.date() == Catch::Approx(3.).epsilon(0).margin(3 * dt));
}

TEST_CASE("the Position inlet locates the interval", "[sync][drive]")
{
  rig r{120.};
  r.run(0.5);
  r.node().seek = int64_t(ossia::flicks_per_millisecond<double> * 5000.);
  r.run(dt);
  CHECK(r.date() == Catch::Approx(5.).epsilon(0).margin(2 * dt));
  r.run(1.);
  CHECK(r.date() == Catch::Approx(6.).epsilon(0).margin(3 * dt));
}

TEST_CASE("a follower makes an interval's date track a timecode", "[sync][drive]")
{
  rig r{std::nullopt};
  auto src = std::make_shared<clock_endpoint>();
  ossia::sync::hub h;
  auto b = std::make_shared<ossia::sync::binding>();
  b->interval = r.itv.get();
  b->ep = src;
  b->role = ossia::sync::binding_role::follow;
  h.add(b);
  r.run(10., [&] {
    src->set(seconds_at(30. + r.host_seconds(), r.host_ns()));
    h.start_tick({r.host_ns(), frames, rate});
  });
  CHECK(r.date() == Catch::Approx(40.).epsilon(0).margin(0.02));
  h.clear();
}

TEST_CASE(
    "a timecode is followed in physical time on an interval with a tempo curve",
    "[sync][drive]")
{
  rig r{60.};
  auto src = std::make_shared<clock_endpoint>();
  ossia::sync::hub h;
  auto b = std::make_shared<ossia::sync::binding>();
  b->interval = r.itv.get();
  b->ep = src;
  b->role = ossia::sync::binding_role::follow;
  h.add(b);
  r.run(10., [&] {
    src->set(seconds_at(30. + r.host_seconds(), r.host_ns()));
    h.start_tick({r.host_ns(), frames, rate});
  });
  // At 60 the date counts half a root second per second: 40 s in is 20
  CHECK(r.date() == Catch::Approx(20.).epsilon(0).margin(0.02));
  h.clear();
}

TEST_CASE(
    "a follower wins over a driven Speed inlet on the same interval",
    "[sync][drive]")
{
  rig r{120.};
  r.node().speed_override = 2.f;
  auto src = std::make_shared<clock_endpoint>();
  ossia::sync::hub h;
  auto b = std::make_shared<ossia::sync::binding>();
  b->interval = r.itv.get();
  b->ep = src;
  b->role = ossia::sync::binding_role::follow;
  h.add(b);
  int jumps = 0;
  double last = r.date();
  r.run(10., [&] {
    src->set(seconds_at(30. + r.host_seconds(), r.host_ns()));
    h.start_tick({r.host_ns(), frames, rate});
    if(std::abs(r.date() - last) > 3 * dt)
      jumps++;
    last = r.date();
  });
  CHECK(jumps <= 1);
  CHECK(r.date() == Catch::Approx(40.).epsilon(0).margin(0.02));
  h.clear();
}
