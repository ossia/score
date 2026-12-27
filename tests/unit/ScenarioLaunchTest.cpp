// Launching and stopping intervals by hand in a running ossia::scenario:
// exclusive groups, launches and stops at a date, stop modes, cancelled
// requests, legato and `after` launches, fades, recorded events and run
// counts, and how they hold through seeks, loops and removals.
//
// The root interval carries a 4/4 map with a quarter of 1000 flicks, so a bar
// is 4000 flicks, and is ticked in buffers of 300 flicks: the bar at 4000
// falls 100 flicks into the buffer [3900; 4200[.

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/editor/scenario/time_sync.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ossia;

namespace
{
//! Records every token its interval hands it.
struct probe final : time_process
{
  std::vector<token_request> tokens;
  void state(const token_request& tk) override { tokens.push_back(tk); }
  void offset_impl(time_value) override { }
  void transport_impl(time_value) override { }
};

constexpr int64_t buffer = 300;
constexpr double quarter = 1000.;
constexpr double one_bar = 1.;

struct launch_fixture
{
  std::shared_ptr<time_sync> root_start = std::make_shared<time_sync>();
  std::shared_ptr<time_sync> root_end = std::make_shared<time_sync>();
  std::shared_ptr<time_interval> root;
  std::shared_ptr<scenario> sc = std::make_shared<scenario>();

  launch_fixture()
  {
    auto rse = add_event(*root_start);
    auto ree = add_event(*root_end);
    root = time_interval::create(
        {}, *rse, *ree, time_value{1000000}, time_value{1000000},
        time_value{1000000});
    root->set_time_signature_map(
        time_signature_map{{time_value{}, time_signature{4, 4}}});
    root->set_quarter_duration(quarter);
    root->add_time_process(sc);
  }

  static std::shared_ptr<time_event> add_event(time_sync& sync)
  {
    auto e = std::make_shared<time_event>(
        time_event::exec_callback{}, sync, expressions::make_expression_true());
    sync.insert(sync.get_time_events().end(), e);
    return e;
  }

  //! A start point waiting on a trigger nobody fires, then an interval
  //! holding a probe: it only plays when launched by hand.
  struct clip
  {
    std::shared_ptr<time_interval> itv;
    std::shared_ptr<probe> p;
  };
  clip add_clip(int64_t duration)
  {
    auto start = std::make_shared<time_sync>();
    start->set_start(true);
    start->set_expression(expressions::make_expression_false());
    sc->add_time_sync(start);
    auto end = std::make_shared<time_sync>();
    sc->add_time_sync(end);

    clip c;
    c.itv = time_interval::create(
        {}, *add_event(*start), *add_event(*end), time_value{duration},
        time_value{duration}, time_value{duration});
    c.p = std::make_shared<probe>();
    c.itv->add_time_process(c.p);
    sc->add_time_interval(c.itv);
    return c;
  }

  void start() { root->start(); }

  void tick_to(int64_t date)
  {
    while(root->get_date().impl < date)
      root->tick(time_value{buffer}, token_request{});
  }
};
}

namespace
{
//! The sync a clip of launch_fixture starts from.
time_sync& start_of(const launch_fixture::clip& c)
{
  return c.itv->get_start_event().get_time_sync();
}
}

TEST_CASE(
    "In exclusive groups, a launch stops only the running intervals of its group",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto a1 = f.add_clip(100000);
  auto a2 = f.add_clip(100000);
  auto b1 = f.add_clip(100000);
  a1.itv->exclusive_group = 1;
  a2.itv->exclusive_group = 1;
  b1.itv->exclusive_group = 2;
  f.start();
  f.sc->request_start_interval(*a1.itv, 0.);
  f.sc->request_start_interval(*b1.itv, 0.);
  f.tick_to(900);
  REQUIRE(a1.itv->running());
  REQUIRE(b1.itv->running());

  f.sc->request_start_interval(*a2.itv, one_bar);
  f.tick_to(4200);
  CHECK_FALSE(a1.itv->running());
  CHECK(a1.p->tokens.back().date.impl == 4000);
  CHECK(a2.itv->running());
  CHECK(b1.itv->running());

  // Through a trigger as well.
  auto& start = a1.itv->get_start_event().get_time_sync();
  start.set_sync_rate(one_bar);
  start.start_trigger_request();
  f.tick_to(8100);
  CHECK(a1.itv->running());
  CHECK_FALSE(a2.itv->running());
  CHECK(b1.itv->running());
}

TEST_CASE(
    "The last request about an interval wins, and requests can be cancelled",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(900);

  f.sc->request_start_interval(*b.itv, one_bar);
  CHECK(f.sc->start_pending(*b.itv));
  f.sc->cancel_interval_requests(*b.itv);
  CHECK_FALSE(f.sc->start_pending(*b.itv));
  f.tick_to(4200);
  CHECK_FALSE(b.itv->running());

  f.sc->request_start_interval(*b.itv, 0.);
  f.sc->request_stop_interval(*b.itv, 0.);
  CHECK_FALSE(f.sc->start_pending(*b.itv));
  CHECK(f.sc->stop_pending(*b.itv));
  f.tick_to(4500);
  CHECK_FALSE(b.itv->running());
}

TEST_CASE("A launch at a date starts there, inside the buffer", "[unit][scenario][launch]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval_at(*b.itv, time_value{2050});
  f.tick_to(2100); // [1800; 2100[ holds 2050
  REQUIRE(b.itv->running());
  CHECK(b.p->tokens.front().offset.impl == 250);
  CHECK(b.itv->get_date().impl == 50);
}

namespace
{
//! A clip of launch_fixture followed by another interval from its end.
struct chain
{
  launch_fixture::clip first;
  std::shared_ptr<time_interval> next;
  std::shared_ptr<probe> p;
};
chain add_chain(launch_fixture& f, int64_t duration)
{
  chain c;
  c.first = f.add_clip(duration);
  auto end = std::make_shared<time_sync>();
  f.sc->add_time_sync(end);
  auto& mid = c.first.itv->get_end_event();
  c.next = time_interval::create(
      {}, mid, *launch_fixture::add_event(*end), time_value{100000},
      time_value{100000}, time_value{100000});
  c.p = std::make_shared<probe>();
  c.next->add_time_process(c.p);
  f.sc->add_time_interval(c.next);
  return c;
}
}

TEST_CASE(
    "Finishing an interval at the bar ends it there and plays what follows",
    "[unit][scenario][launch][stop]")
{
  launch_fixture f;
  auto c = add_chain(f, 100000);
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(900);

  f.sc->request_stop_interval(*c.first.itv, one_bar, interval_stop_mode::finish);
  f.tick_to(4200);
  CHECK_FALSE(c.first.itv->running());
  CHECK(c.first.p->tokens.back().date.impl == 4000);
  REQUIRE(c.next->running());
  CHECK(c.p->tokens.front().offset.impl == 100);
}

TEST_CASE(
    "Finishing at the loop end waits for the end of the current loop",
    "[unit][scenario][launch][stop]")
{
  launch_fixture f;
  auto c = add_chain(f, 100000);
  c.first.p->set_loops(true);
  c.first.p->set_loop_duration(time_value{1000});
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(1500);

  f.sc->request_stop_interval(*c.first.itv, 0., interval_stop_mode::loop_end);
  f.tick_to(1800);
  CHECK(c.first.itv->running());
  f.tick_to(2100); // [1800; 2100[ holds the loop end at 2000
  CHECK_FALSE(c.first.itv->running());
  REQUIRE(c.next->running());
  CHECK(c.p->tokens.front().offset.impl == 200);
}

TEST_CASE(
    "A loop that ends with a buffer is the last one when asked to finish",
    "[unit][scenario][launch][stop]")
{
  launch_fixture f;
  auto c = add_chain(f, 100000);
  c.first.p->set_loops(true);
  c.first.p->set_loop_duration(time_value{900});
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(1200);

  f.sc->request_stop_interval(*c.first.itv, 0., interval_stop_mode::loop_end);
  f.tick_to(1500);
  CHECK(c.first.itv->running());
  f.tick_to(2100); // [1500; 1800[ ends where the loop does
  CHECK_FALSE(c.first.itv->running());
  CHECK(c.first.p->tokens.back().date.impl == 1800);
  REQUIRE(c.next->running());
  CHECK(c.next->get_date().impl == 300);
}

TEST_CASE(
    "A scenario records what happens to its intervals and counts their runs",
    "[unit][scenario][launch][events]")
{
  launch_fixture f;
  auto c = add_chain(f, 1000);
  f.sc->set_record_events(true);
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(1200);

  const auto& ev = f.sc->execution_events();
  auto find = [&](time_interval* itv, scenario_execution_event::kind_t k) {
    return std::find_if(ev.begin(), ev.end(), [&](const auto& e) {
      return e.interval == itv && e.kind == k;
    });
  };
  auto started = find(c.first.itv.get(), scenario_execution_event::started);
  REQUIRE(started != ev.end());
  CHECK(started->runs == 1);
  auto ended = find(c.first.itv.get(), scenario_execution_event::ended);
  REQUIRE(ended != ev.end());
  CHECK(ended->into.impl == 100); // 1000 falls 100 into [900; 1200[
  CHECK(find(c.next.get(), scenario_execution_event::started) != ev.end());

  f.sc->clear_execution_events();
  f.sc->request_stop_interval(*c.next, 0.);
  f.tick_to(1500);
  CHECK(find(c.next.get(), scenario_execution_event::stopped) != ev.end());

  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(1800);
  CHECK(c.first.itv->runs() == 2);
}

TEST_CASE(
    "Events are kept for as many ticks as asked", "[unit][scenario][launch][events]")
{
  launch_fixture f;
  auto c = add_chain(f, 1000);
  f.sc->set_record_events(true, 2);
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(buffer);
  const auto& ev = f.sc->execution_events();
  REQUIRE(!ev.empty());
  const auto first = ev.front();
  CHECK(first.kind == scenario_execution_event::started);
  CHECK(first.tick == f.sc->event_tick());

  // The next tick still holds them, the one after has let them go.
  f.tick_to(2 * buffer);
  CHECK(std::any_of(ev.begin(), ev.end(), [&](auto& e) { return e.seq == first.seq; }));
  f.tick_to(3 * buffer);
  CHECK(std::none_of(ev.begin(), ev.end(), [&](auto& e) { return e.seq == first.seq; }));

  // Numbers keep increasing.
  f.tick_to(1500);
  for(auto& e : ev)
    CHECK(e.seq > first.seq);
}

TEST_CASE(
    "A removed interval leaves no request, finish or event behind",
    "[unit][scenario][launch][remove]")
{
  launch_fixture f;
  f.sc->set_record_events(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(8000);
  f.start();
  REQUIRE(f.sc->request_start_interval(*a.itv, 0.));
  REQUIRE(f.sc->request_start_interval(*b.itv, 0.));
  f.tick_to(900);
  REQUIRE(a.itv->running());
  REQUIRE(b.itv->running());

  // A finish asked for the next bar, removed before it. Removed while it
  // finishes: see the test of a waiting finish below.
  f.sc->request_stop_interval(*b.itv, one_bar, interval_stop_mode::finish);
  f.tick_to(1200);
  f.sc->remove_time_interval(b.itv);
  CHECK(b.itv->get_min_duration().impl == 8000);
  CHECK(b.itv->get_max_duration().impl == 8000);
  CHECK(std::none_of(
      f.sc->execution_events().begin(), f.sc->execution_events().end(),
      [&](const scenario_execution_event& e) { return e.interval == b.itv.get(); }));

  // Requests about it are refused once it left: nothing is kept that would
  // point at it after it is freed.
  CHECK_FALSE(f.sc->owns(*b.itv));
  CHECK_FALSE(f.sc->request_start_interval(*b.itv, one_bar));
  CHECK_FALSE(f.sc->request_stop_interval(*b.itv, one_bar));
  CHECK_FALSE(f.sc->request_start_interval_at(*b.itv, time_value{5000}));
  CHECK_FALSE(f.sc->start_pending(*b.itv));
  CHECK_FALSE(f.sc->stop_pending(*b.itv));
  b.itv.reset();

  f.tick_to(9000);
  CHECK(a.itv->running());
  f.sc->stop();
}

namespace
{
//! An interval of `duration` from `start`, holding a probe, in `group`.
launch_fixture::clip
add_from(launch_fixture& f, time_sync& start, int64_t duration, int group)
{
  auto end = std::make_shared<time_sync>();
  f.sc->add_time_sync(end);
  launch_fixture::clip c;
  c.itv = time_interval::create(
      {}, *launch_fixture::add_event(start), *launch_fixture::add_event(*end),
      time_value{duration}, time_value{duration}, time_value{duration});
  c.p = std::make_shared<probe>();
  c.itv->add_time_process(c.p);
  c.itv->exclusive_group = group;
  f.sc->add_time_interval(c.itv);
  return c;
}
}

TEST_CASE(
    "In exclusive groups, members exclude each other wherever they start, and "
    "other intervals keep playing",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  f.sc->set_record_events(true);

  // a (group 1) and c (group 2) share a start sync; b (group 1) has its own.
  auto a = f.add_clip(100000);
  a.itv->exclusive_group = 1;
  auto& shared = a.itv->get_start_event().get_time_sync();
  auto c = add_from(f, shared, 100000, 2);
  auto b = f.add_clip(100000);
  b.itv->exclusive_group = 1;
  // d shares a's sync and a's group.
  auto d = add_from(f, shared, 100000, 1);
  f.start();

  f.sc->request_start_interval(*a.itv, 0.);
  f.sc->request_start_interval(*c.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());
  REQUIRE(c.itv->running());
  CHECK_FALSE(a.itv->node->end_discontinuous());

  // b stops a, at the bar, with a fade out; c, in another group, plays on.
  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200);
  CHECK_FALSE(a.itv->running());
  CHECK(a.itv->node->end_discontinuous());
  CHECK(a.p->tokens.back().date.impl == 4000);
  CHECK(b.itv->running());
  CHECK(c.itv->running());
  const auto& ev = f.sc->execution_events();
  auto stop_a = std::find_if(ev.begin(), ev.end(), [&](const scenario_execution_event& e) {
    return e.interval == a.itv.get() && e.kind == scenario_execution_event::stopped;
  });
  REQUIRE(stop_a != ev.end());
  CHECK(stop_a->into.impl == 100);

  // d, in the same component as c and in b's group, stops b; c plays on.
  f.sc->request_start_interval(*d.itv, 0.);
  f.tick_to(4800);
  CHECK(d.itv->running());
  CHECK_FALSE(b.itv->running());
  CHECK(c.itv->running());

  // a, sharing d's start sync, stops d alone.
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(5400);
  CHECK(a.itv->running());
  CHECK_FALSE(d.itv->running());
  CHECK(c.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "In exclusive groups, a member started by the scenario's own flow stops the "
    "others",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto a = f.add_clip(100000);
  a.itv->exclusive_group = 1;
  // x, in no group, plays 2000 then y, in group 1, follows it.
  auto x = f.add_clip(2000);
  auto y = add_from(f, x.itv->get_end_event().get_time_sync(), 100000, 1);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.sc->request_start_interval(*x.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());
  REQUIRE(x.itv->running());

  f.tick_to(2400);
  CHECK(y.itv->running());
  CHECK_FALSE(a.itv->running());
  CHECK(a.itv->node->end_discontinuous());
  f.sc->stop();
}

TEST_CASE(
    "In exclusive groups, what a member that starts by itself replaces ends there",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto a = f.add_clip(100000);
  a.itv->exclusive_group = 1;
  auto x = f.add_clip(2000);
  auto& end = x.itv->get_end_event().get_time_sync();
  const auto last = [](const launch_fixture::clip& c) {
    return c.p->tokens.empty() ? -1 : c.p->tokens.back().date.impl;
  };
  const auto play = [&](int64_t to) {
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    f.sc->request_start_interval(*x.itv, 0.);
    f.tick_to(to);
  };

  SECTION("Whatever the speed of what comes before it")
  {
    const double speed = GENERATE(1., 0.7, 1.3, 3.);
    x.itv->set_speed(speed);
    auto y = add_from(f, end, 100000, 1);
    play(2400 / std::min(speed, 1.) + 300);
    const auto at = 2000. / speed;
    CHECK(y.itv->running());
    CHECK_FALSE(a.itv->running());
    CHECK(std::abs(last(a) - at) <= 1.);
    CHECK(std::abs(last(a) + last(y) - f.root->get_date().impl) <= 2.);
  }
  SECTION("Through an interval that is in no group")
  {
    auto z = add_from(f, end, 100, -1);
    auto y = add_from(f, z.itv->get_end_event().get_time_sync(), 100000, 1);
    play(2400);
    CHECK(y.itv->running());
    CHECK(last(a) == 2100);
    CHECK(last(y) == 300);
  }
  SECTION("After an interval that starts in the same tick")
  {
    auto w = f.add_clip(100);
    auto v = add_from(f, w.itv->get_end_event().get_time_sync(), 100000, 1);
    play(600);
    f.sc->request_start_interval(*w.itv, 0.);
    f.tick_to(900);
    CHECK(v.itv->running());
    CHECK(last(a) == 700);
    CHECK(last(v) == 200);
  }
  SECTION("Several that start at once: one plays")
  {
    auto y = add_from(f, end, 100000, 1);
    auto z = add_from(f, end, 100000, 1);
    play(2400);
    CHECK(last(a) == 2000);
    CHECK(y.itv->running() != z.itv->running());
    CHECK(std::max(last(y), last(z)) == 400);
    CHECK(std::min(last(y), last(z)) == -1);
  }
  SECTION("One that waits for the grid")
  {
    x.itv->set_min_duration(time_value{500});
    x.itv->set_max_duration(time_value{100000});
    end.set_expression(expressions::make_expression_false());
    end.set_sync_rate(one_bar);
    auto y = add_from(f, end, 100000, 1);
    play(3900);
    end.start_trigger_request();
    f.tick_to(4200);
    CHECK(y.itv->running());
    CHECK(last(a) == 4000);
    CHECK(last(x) == 4000);
    CHECK(last(y) == 200);
  }
  SECTION("What is in another group plays on")
  {
    auto c = f.add_clip(100000);
    c.itv->exclusive_group = 2;
    auto y = add_from(f, end, 100000, 1);
    f.sc->request_start_interval(*c.itv, 0.);
    play(2400);
    CHECK(last(a) == 2000);
    CHECK(last(c) == 2400);
    int64_t at = 0;
    for(const auto& tk : c.p->tokens)
    {
      CHECK(tk.prev_date.impl == at);
      at = tk.date.impl;
    }
  }
  f.sc->stop();
}

TEST_CASE(
    "In exclusive groups, members that start with the scenario do not play together",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto& root = *f.sc->get_start_time_sync();
  auto a = add_from(f, root, 100000, 1);
  auto b = add_from(f, root, 100000, 1);
  auto x = add_from(f, root, 100, -1);
  auto y = add_from(f, x.itv->get_end_event().get_time_sync(), 100000, 1);
  f.start();
  f.tick_to(300);
  int64_t before = 0;
  for(auto* c : {&a, &b})
    for(auto& tk : c->p->tokens)
      before += (tk.date - tk.prev_date).impl;
  CHECK(before == 100);
  CHECK(y.itv->running());
  CHECK(y.p->tokens.back().date.impl == 200);
  f.sc->stop();
}

TEST_CASE(
    "A seek while a finish is pending keeps the interval's own durations",
    "[unit][scenario][launch][finish]")
{
  launch_fixture f;
  auto a = f.add_clip(8000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());
  f.sc->request_stop_interval(*a.itv, one_bar, interval_stop_mode::finish);
  f.tick_to(1200);

  f.sc->transport(time_value{600});
  f.sc->stop();
  CHECK(a.itv->get_min_duration().impl == 8000);
  CHECK(a.itv->get_max_duration().impl == 8000);
}

TEST_CASE(
    "A looping scenario keeps its pending launches, run counts and events across "
    "a wrap",
    "[unit][scenario][launch][loop]")
{
  launch_fixture f;
  f.sc->set_record_events(true);
  f.sc->set_loops(true);
  f.sc->set_loop_duration(time_value{3000});
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());
  REQUIRE(a.itv->runs() == 1);
  const auto events_before = f.sc->execution_events().size();
  REQUIRE(events_before > 0);

  // At the bar, after the loop wrapped at 3000.
  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200);
  CHECK(b.itv->running());
  CHECK(b.itv->runs() == 1);
  CHECK(a.itv->runs() == 1);
  CHECK(f.sc->execution_events().size() > events_before);
  f.sc->stop();
}

TEST_CASE(
    "A legato launch starts where its source is when the launch happens",
    "[unit][scenario][launch][legato]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  auto b = f.add_clip(2000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  // Requested with a at 900, it happens at the bar, 4000, with a at 4000.
  f.sc->request_start_interval(*b.itv, one_bar, {}, a.itv.get());
  f.tick_to(4200);
  REQUIRE(b.itv->running());
  // 4000 modulo b's 2000 is 0, then it plays the 200 left in the buffer;
  // taken at the request, it would have started at 900.
  CHECK(b.itv->get_date().impl == 200);
  f.sc->stop();
}

TEST_CASE(
    "A launch after an interval starts where that interval ends, and not when it "
    "is stopped",
    "[unit][scenario][launch][follow]")
{
  launch_fixture f;
  auto a = f.add_clip(2000);
  auto b = f.add_clip(100000);
  auto c = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  REQUIRE(f.sc->request_start_interval_after(*b.itv, *a.itv));
  CHECK(f.sc->start_pending(*b.itv));
  f.tick_to(1800);
  CHECK_FALSE(b.itv->running());

  // a ends at 2000, 200 into the buffer [1800; 2100[: b plays the last 100.
  f.tick_to(2100);
  CHECK_FALSE(a.itv->running());
  REQUIRE(b.itv->running());
  CHECK(b.itv->get_date().impl == 100);
  REQUIRE_FALSE(b.p->tokens.empty());
  CHECK(b.p->tokens.front().offset.impl == 200);

  // Stopped by hand, b is not followed: the launch after it is dropped, and
  // does not come when b ends later.
  REQUIRE(f.sc->request_start_interval_after(*c.itv, *b.itv));
  f.sc->request_stop_interval(*b.itv, 0.);
  f.tick_to(3000);
  CHECK_FALSE(b.itv->running());
  CHECK_FALSE(c.itv->running());
  CHECK_FALSE(f.sc->start_pending(*c.itv));
  f.sc->stop();
}

TEST_CASE(
    "A stop with a fade out fades the interval, then stops it",
    "[unit][scenario][launch][fade]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());
  auto node = static_cast<ossia::nodes::interval*>(a.itv->node.get());
  CHECK_FALSE(node->fading());

  // At the bar, over 1000.
  f.sc->request_stop_interval(*a.itv, one_bar);
  f.sc->set_request_fade(*a.itv, time_value{1000});
  f.tick_to(4200);
  CHECK(a.itv->running());
  CHECK(node->fading());
  f.tick_to(4800);
  CHECK(a.itv->running());
  f.tick_to(5100);
  CHECK_FALSE(a.itv->running());
  CHECK(a.p->tokens.back().date.impl == 5000);

  // Launched again, it plays at its full level.
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(5400);
  CHECK(a.itv->running());
  CHECK_FALSE(node->fading());
  f.sc->stop();
}

TEST_CASE(
    "Two launches in one buffer happen in the order they fall in, not the order "
    "they were asked",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(3900);
  // b falls later in the buffer [3900; 4200[ but is asked first.
  f.sc->request_start_interval_at(*b.itv, time_value{4150});
  f.sc->request_start_interval_at(*a.itv, time_value{4050});
  f.tick_to(4200);
  CHECK_FALSE(a.itv->running());
  CHECK(b.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "A fade belongs to one run: a restart by its trigger plays at full level",
    "[unit][scenario][launch][fade]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  f.sc->request_stop_interval(*a.itv, one_bar);
  f.sc->set_request_fade(*a.itv, time_value{1000});
  f.tick_to(5100);
  REQUIRE_FALSE(a.itv->running());
  auto node = static_cast<ossia::nodes::interval*>(a.itv->node.get());

  // Not launched: its start sync is triggered.
  a.itv->get_start_event().get_time_sync().start_trigger_request();
  f.tick_to(5700);
  CHECK(a.itv->running());
  CHECK_FALSE(node->fading());
  f.sc->stop();
}

TEST_CASE(
    "A fade out cancelled before its end leaves the interval playing at full level",
    "[unit][scenario][launch][fade]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  f.sc->request_stop_interval(*a.itv, one_bar);
  f.sc->set_request_fade(*a.itv, time_value{1000});
  f.tick_to(4200);
  auto node = static_cast<ossia::nodes::interval*>(a.itv->node.get());
  REQUIRE(node->fading());

  f.sc->cancel_interval_requests(*a.itv);
  f.tick_to(6000);
  CHECK(a.itv->running());
  CHECK_FALSE(node->fading());
  f.sc->stop();
}

TEST_CASE(
    "A fade out cancelled between two ticks is left to the scenario's next tick",
    "[unit][scenario][launch][fade]")
{
  // A script cancels from its own node, while the node of the interval may
  // be running on another thread of the parallel executor: the scenario does
  // not write to it there.
  launch_fixture f;
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.sc->request_start_interval(*b.itv, 0.);
  f.tick_to(900);
  auto fade_out = [&](auto& c) {
    f.sc->request_stop_interval(*c.itv, one_bar);
    f.sc->set_request_fade(*c.itv, time_value{1000});
  };
  fade_out(a);
  fade_out(b);
  f.tick_to(4200);
  auto node_a = static_cast<ossia::nodes::interval*>(a.itv->node.get());
  auto node_b = static_cast<ossia::nodes::interval*>(b.itv->node.get());
  REQUIRE(node_a->fading());
  REQUIRE(node_b->fading());
  const auto fade_a = node_a->fade();
  const auto fade_b = node_b->fade();
  const auto same = [](const auto& x, const auto& y) {
    return x.active == y.active && x.begun == y.begun && x.pos == y.pos
           && x.from == y.from && x.length == y.length;
  };

  // One by its own requests, the other with all those of the scenario.
  f.sc->cancel_interval_requests(*a.itv);
  CHECK(same(node_a->fade(), fade_a));
  f.sc->cancel_requests();
  CHECK(same(node_b->fade(), fade_b));

  f.tick_to(4300);
  CHECK_FALSE(node_a->fading());
  CHECK_FALSE(node_b->fading());
  CHECK(a.itv->running());
  CHECK(b.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "A clip launched then stopped starts again from its trigger, and a trigger "
    "stops it while it plays",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  auto& sync = a.itv->get_start_event().get_time_sync();
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  // Playing: its trigger stops it, as for a clip its trigger started.
  sync.start_trigger_request();
  f.tick_to(1200);
  CHECK_FALSE(a.itv->running());

  // Stopped: its trigger starts it.
  sync.start_trigger_request();
  f.tick_to(1500);
  CHECK(a.itv->running());

  // Launched again, stopped by a request, then triggered.
  f.sc->request_stop_interval(*a.itv, 0.);
  f.tick_to(1800);
  REQUIRE_FALSE(a.itv->running());
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(2100);
  REQUIRE(a.itv->running());
  f.sc->request_stop_interval(*a.itv, 0.);
  f.tick_to(2400);
  REQUIRE_FALSE(a.itv->running());
  sync.start_trigger_request();
  f.tick_to(2700);
  CHECK(a.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "A launch after an interval's end stops the members of its group without "
    "playing them twice in that buffer",
    "[unit][scenario][launch][follow][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto a = f.add_clip(2000);
  auto b = f.add_clip(100000);
  b.itv->exclusive_group = 1;
  auto c = f.add_clip(100000);
  c.itv->exclusive_group = 1;
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.sc->request_start_interval(*c.itv, 0.);
  REQUIRE(f.sc->request_start_interval_after(*b.itv, *a.itv));
  f.tick_to(1800);
  REQUIRE(c.itv->running());
  const auto before = c.p->tokens.size();

  // a ends at 2000, in the buffer [1800; 2100[: b starts there and stops c.
  f.tick_to(2100);
  REQUIRE(b.itv->running());
  CHECK_FALSE(c.itv->running());
  CHECK(c.p->tokens.size() - before == 1);
  f.sc->stop();
}

namespace
{
//! b, of 8000, finishing at the bar while its end sync waits for d: b stays
//! at its forced end, its durations changed, for several ticks.
struct waiting_finish
{
  launch_fixture f;
  launch_fixture::clip b = f.add_clip(8000);
  std::shared_ptr<time_interval> d;

  waiting_finish()
  {
    auto start = std::make_shared<time_sync>();
    start->set_start(true);
    start->set_expression(expressions::make_expression_false());
    f.sc->add_time_sync(start);
    d = time_interval::create(
        {}, *launch_fixture::add_event(*start),
        *launch_fixture::add_event(b.itv->get_end_event().get_time_sync()),
        time_value{100000}, time_value{100000}, time_value{100000});
    f.sc->add_time_interval(d);
    f.start();
    f.sc->request_start_interval(*b.itv, 0.);
    f.sc->request_start_interval(*d, 0.);
    f.tick_to(900);
    f.sc->request_stop_interval(*b.itv, one_bar, interval_stop_mode::finish);
    f.tick_to(4500);
  }
};
}

TEST_CASE(
    "An interval removed while it finishes gets its durations back",
    "[unit][scenario][launch][remove]")
{
  waiting_finish w;
  REQUIRE(w.b.itv->get_max_duration().impl == 4000);
  w.f.sc->remove_time_interval(w.b.itv);
  CHECK(w.b.itv->get_min_duration().impl == 8000);
  CHECK(w.b.itv->get_max_duration().impl == 8000);
  w.f.sc->stop();
}

TEST_CASE(
    "A seek while an interval finishes gives it its durations back",
    "[unit][scenario][launch][offset]")
{
  waiting_finish w;
  REQUIRE(w.b.itv->get_max_duration().impl == 4000);
  // At once: launched again after the seek, it would end where the finish
  // was.
  w.f.sc->transport(time_value{600});
  CHECK(w.b.itv->get_min_duration().impl == 8000);
  CHECK(w.b.itv->get_max_duration().impl == 8000);
  w.f.sc->stop();
}

namespace
{
//! What the graph does with an interval's node once a tick is over: the first
//! buffer takes the discontinuities, and the buffers are consumed.
struct ran_graph
{
  bool end{};
};
ran_graph run_graph(time_interval& itv)
{
  ran_graph res;
  auto& n = *itv.node;
  if(!n.requested_tokens.empty())
  {
    res.end = n.end_discontinuous();
    n.set_start_discontinuous(false);
    n.set_end_discontinuous(false);
  }
  n.requested_tokens.clear();
  return res;
}

//! One buffer of the root, then the graph.
ran_graph tick_once(launch_fixture& f, time_interval& itv)
{
  f.root->tick(time_value{buffer}, token_request{});
  return run_graph(itv);
}
}

TEST_CASE(
    "A stop inside a buffer cuts that buffer, and no buffer of a later run",
    "[unit][scenario][launch][discontinuity]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  tick_once(f, *a.itv);
  REQUIRE(a.itv->running());

  // In [300; 600[: the buffer is cut at 450.
  f.sc->request_stop_interval_at(*a.itv, time_value{450});
  auto cut = tick_once(f, *a.itv);
  REQUIRE_FALSE(a.itv->running());
  CHECK(cut.end);

  f.sc->request_start_interval(*a.itv, 0.);
  auto again = tick_once(f, *a.itv);
  REQUIRE(a.itv->running());
  CHECK_FALSE(again.end);
  f.sc->stop();
}

TEST_CASE(
    "A stop between two buffers leaves the first buffer of the next run whole",
    "[unit][scenario][launch][discontinuity]")
{
  SECTION("a requested stop")
  {
    launch_fixture f;
    auto a = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    tick_once(f, *a.itv);
    tick_once(f, *a.itv);
    REQUIRE(a.itv->running());

    // Lands at the start of the buffer: a plays nothing of it.
    f.sc->request_stop_interval(*a.itv, 0.);
    tick_once(f, *a.itv);
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(a.itv->node->end_discontinuous());

    f.sc->request_start_interval(*a.itv, 0.);
    auto again = tick_once(f, *a.itv);
    REQUIRE(a.itv->running());
      CHECK_FALSE(again.end);
    f.sc->stop();
  }
  SECTION("the scenario stops")
  {
    launch_fixture f;
    auto a = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    tick_once(f, *a.itv);
    REQUIRE(a.itv->running());
    f.sc->stop();
    CHECK_FALSE(a.itv->node->end_discontinuous());
  }
  SECTION("a seek")
  {
    launch_fixture f;
    auto a = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    tick_once(f, *a.itv);
    tick_once(f, *a.itv);
    REQUIRE(a.itv->running());
    // Launched by hand: the seek does not find it playing there.
    f.sc->transport(time_value{300});
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(a.itv->node->end_discontinuous());
    f.sc->stop();
  }
  SECTION("the trigger of a playing clip")
  {
    launch_fixture f;
    auto a = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    tick_once(f, *a.itv);
    tick_once(f, *a.itv);
    start_of(a).start_trigger_request();
    tick_once(f, *a.itv);
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(a.itv->node->end_discontinuous());
    f.sc->stop();
  }
}

TEST_CASE(
    "A scenario stopped inside a buffer cuts what its intervals play in it",
    "[unit][scenario][launch][discontinuity]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.root->tick(time_value{buffer}, token_request{});
  REQUIRE(a.itv->running());
  // Before the graph ran: the buffer a just played is the one that is cut.
  f.sc->stop();
  CHECK(a.itv->node->end_discontinuous());
}

TEST_CASE(
    "In an exclusive scenario, what a launch stops is stopped where it lands",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  f.sc->set_record_events(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  // b at the bar, 4000: 100 into the buffer [3900; 4200[.
  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200);
  REQUIRE(b.itv->running());
  REQUIRE_FALSE(a.itv->running());
  const auto& evs = f.sc->execution_events();
  auto stopped = std::find_if(evs.begin(), evs.end(), [&](const scenario_execution_event& e) {
    return e.interval == a.itv.get() && e.kind == scenario_execution_event::stopped;
  });
  REQUIRE(stopped != evs.end());
  CHECK(stopped->into.impl == 100);
  f.sc->stop();
}

TEST_CASE(
    "What a later launch in the same buffer stops plays up to that launch",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(3900);
  f.sc->request_start_interval_at(*a.itv, time_value{4050});
  f.sc->request_start_interval_at(*b.itv, time_value{4150});
  f.tick_to(4200);
  CHECK_FALSE(a.itv->running());
  CHECK(b.itv->running());
  // a played from 150 to 250 into the buffer [3900; 4200[.
  REQUIRE(a.p->tokens.size() == 1);
  CHECK(a.p->tokens[0].offset.impl == 150);
  CHECK((a.p->tokens[0].date - a.p->tokens[0].prev_date).impl == 100);
  f.sc->stop();
}

TEST_CASE(
    "On the first tick of a scenario started mid-way, a dated launch plays to the end of "
    "the tick",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.sc->start();
  f.sc->request_start_interval_at(*a.itv, time_value{4050});
  token_request tk{};
  tk.prev_date = time_value{3900};
  tk.date = time_value{4200};
  tk.start_sample = 0;
  tk.length_sample = 300;
  f.sc->state(tk);
  REQUIRE(a.p->tokens.size() == 1);
  CHECK((a.p->tokens[0].date - a.p->tokens[0].prev_date).impl == 150);
  // In the second half of the buffer, where 4050 falls.
  CHECK(a.p->tokens[0].offset.impl == 150);
  CHECK(a.p->tokens[0].start_sample == 150);
  CHECK(a.p->tokens[0].length_sample == 150);
  f.sc->stop();
}

namespace
{
//! In the scenario of a launch_fixture, from its start: a (0 - 2000), b (2000 -
//! 5000) and c (5000 - 8000), rigid, each holding a probe.
struct sequence
{
  launch_fixture f;
  launch_fixture::clip a, b, c;

  sequence()
  {
    a = add_from(f, *f.sc->get_start_time_sync(), 2000, -1);
    b = add_from(f, a.itv->get_end_event().get_time_sync(), 3000, -1);
    c = add_from(f, b.itv->get_end_event().get_time_sync(), 3000, -1);
    f.sc->set_record_events(true);
  }

  int count(const time_interval& itv, scenario_execution_event::kind_t k) const
  {
    int n = 0;
    for(const auto& e : f.sc->execution_events())
      n += (e.interval == &itv && e.kind == k);
    return n;
  }
};
}

TEST_CASE(
    "An interval a seek lands in runs, counts its run and reports its end",
    "[unit][scenario][launch][seek]")
{
  SECTION("seeking while it plays")
  {
    sequence s;
    s.f.start();
    s.f.tick_to(600);
    s.f.root->transport(time_value{3500});

    CHECK_FALSE(s.a.itv->running());
    CHECK(s.b.itv->running());
    CHECK(s.b.itv->runs() == 1);
    CHECK(s.count(*s.a.itv, scenario_execution_event::stopped) == 1);
    CHECK(s.count(*s.b.itv, scenario_execution_event::started) == 1);

    s.f.tick_to(5300); // b ends at 5000
    CHECK_FALSE(s.b.itv->running());
    CHECK(s.count(*s.b.itv, scenario_execution_event::ended) == 1);
    CHECK(s.c.itv->running());
    CHECK(s.count(*s.c.itv, scenario_execution_event::started) == 1);
  }
  SECTION("starting from a date")
  {
    sequence s;
    s.f.start();
    s.f.root->offset(time_value{3500});

    CHECK(s.b.itv->running());
    CHECK(s.b.itv->runs() == 1);
    CHECK(s.count(*s.b.itv, scenario_execution_event::started) == 1);

    s.f.tick_to(5300);
    CHECK_FALSE(s.b.itv->running());
    CHECK(s.count(*s.b.itv, scenario_execution_event::ended) == 1);
    CHECK(s.c.itv->running());
  }
}

TEST_CASE(
    "A seek back to the beginning keeps the events of what it stopped",
    "[unit][scenario][launch][seek]")
{
  sequence s;
  s.f.start();
  s.f.tick_to(2400);
  REQUIRE(s.b.itv->running());

  s.f.sc->transport(time_value{0});
  CHECK(s.count(*s.b.itv, scenario_execution_event::stopped) == 1);
  CHECK(s.count(*s.a.itv, scenario_execution_event::ended) == 1);
  CHECK(s.a.itv->runs() == 1);
}

TEST_CASE(
    "A launch after an interval a seek landed in starts when that interval ends",
    "[unit][scenario][launch][seek][follow]")
{
  sequence s;
  auto x = s.f.add_clip(100000);
  s.f.start();
  s.f.tick_to(600);
  s.f.root->transport(time_value{3500});
  REQUIRE(s.f.sc->request_start_interval_after(*x.itv, *s.b.itv));

  s.f.tick_to(4700);
  CHECK_FALSE(x.itv->running());
  s.f.tick_to(5300); // b ends at 5000, 200 into the buffer [4800; 5100[ or after
  CHECK(x.itv->running());
}

TEST_CASE(
    "A legato launch follows an interval a seek landed in",
    "[unit][scenario][launch][seek][legato]")
{
  sequence s;
  auto x = s.f.add_clip(100000);
  s.f.start();
  s.f.tick_to(600);
  s.f.root->transport(time_value{3500}); // b is at 1500
  s.f.sc->request_start_interval(*x.itv, 0., {}, s.b.itv.get());
  s.f.tick_to(3800);
  REQUIRE(x.itv->running());
  CHECK(x.itv->get_date().impl == 1800);
}

TEST_CASE(
    "In an exclusive scenario, a launch after a seek stops what the seek left "
    "playing, once",
    "[unit][scenario][launch][seek]")
{
  sequence s;
  s.f.sc->set_exclusive(true);
  auto x = s.f.add_clip(100000);
  s.f.start();
  s.f.tick_to(600);
  s.f.root->transport(time_value{3500});
  s.f.tick_to(3800);
  REQUIRE(s.b.itv->get_date().impl == 1800);
  const auto played = s.b.p->tokens.size();

  s.f.sc->request_start_interval(*x.itv, 0.);
  s.f.tick_to(4100);
  CHECK(x.itv->running());
  CHECK_FALSE(s.b.itv->running());
  CHECK(s.count(*s.b.itv, scenario_execution_event::stopped) == 1);
  // Stopped at the start of the buffer: it plays nothing of it.
  CHECK(s.b.p->tokens.size() == played);

  s.f.tick_to(5300);
  CHECK_FALSE(s.c.itv->running());
  CHECK(s.count(*s.b.itv, scenario_execution_event::ended) == 0);
  s.f.sc->stop();
}

TEST_CASE(
    "Finishing a flexible interval leaves its nominal duration alone",
    "[unit][scenario][launch][finish]")
{
  launch_fixture f;
  auto start = std::make_shared<time_sync>();
  start->set_start(true);
  start->set_expression(expressions::make_expression_false());
  f.sc->add_time_sync(start);
  auto end = std::make_shared<time_sync>();
  end->set_expression(expressions::make_expression_false());
  f.sc->add_time_sync(end);
  auto itv = time_interval::create(
      {}, *launch_fixture::add_event(*start), *launch_fixture::add_event(*end),
      time_value{8000}, time_value{2000}, time_value{20000});
  auto p = std::make_shared<probe>();
  itv->add_time_process(p);
  f.sc->add_time_interval(itv);
  f.start();
  f.sc->request_start_interval(*itv, 0.);
  f.tick_to(900);
  REQUIRE(itv->running());

  SECTION("before its nominal duration")
  {
    f.sc->request_stop_interval(*itv, one_bar, interval_stop_mode::finish);
    f.tick_to(4200);
    REQUIRE_FALSE(itv->running());
    // What it holds was told the real duration up to the end.
    CHECK(p->tokens.back().date.impl == 4000);
    CHECK(p->tokens.back().parent_duration.impl == 8000);
  }
  SECTION("after its nominal duration")
  {
    f.tick_to(9000);
    REQUIRE(itv->running());
    f.sc->request_stop_interval_at(*itv, time_value{9100}, interval_stop_mode::finish);
    f.tick_to(9300);
    REQUIRE_FALSE(itv->running());
    CHECK(p->tokens.back().date.impl == 9100);
  }
  CHECK(itv->get_nominal_duration().impl == 8000);
  CHECK(itv->get_min_duration().impl == 2000);
  CHECK(itv->get_max_duration().impl == 20000);
  f.sc->stop();
}

namespace
{
//! What the graph does with the buffers an interval asked for in a tick: the
//! gains its fade gives them, first and last.
std::vector<double> play_fade(time_interval& itv)
{
  std::vector<double> gains;
  auto& n = static_cast<ossia::nodes::interval&>(*itv.node);
  for(const auto& tk : n.requested_tokens)
  {
    const auto [g0, g1] = n.fade_span(tk);
    gains.push_back(g0);
    gains.push_back(g1);
  }
  n.requested_tokens.clear();
  return gains;
}

//! Ticks until `date`, collecting the gains of every buffer of `itv`.
std::vector<double> fade_to(launch_fixture& f, time_interval& itv, int64_t date)
{
  std::vector<double> gains;
  while(f.root->get_date().impl < date)
  {
    f.root->tick(time_value{buffer}, token_request{});
    for(double g : play_fade(itv))
      gains.push_back(g);
  }
  return gains;
}
}

TEST_CASE(
    "A stop asked of a run that is cut does not reach the next run",
    "[unit][scenario][launch][stop]")
{
  SECTION("a stop at a date, the clip stopped then started by its trigger")
  {
    launch_fixture f;
    auto a = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    f.tick_to(900);
    f.sc->request_stop_interval_at(*a.itv, time_value{5000});
    start_of(a).start_trigger_request();
    f.tick_to(1200);
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(f.sc->stop_pending(*a.itv));

    start_of(a).start_trigger_request();
    f.tick_to(1500);
    REQUIRE(a.itv->running());
    f.tick_to(5400);
    CHECK(a.itv->running());
    f.sc->stop();
  }
  SECTION("a fading stop, the clip stopped by its group then started by its trigger")
  {
    launch_fixture f;
    f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
    auto a = f.add_clip(100000);
    auto b = f.add_clip(100000);
    a.itv->exclusive_group = 1;
    b.itv->exclusive_group = 1;
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    fade_to(f, *a.itv, 900);
    // Fades from 1200 to 6200.
    f.sc->request_stop_interval_at(*a.itv, time_value{1200});
    f.sc->set_request_fade(*a.itv, time_value{5000});
    fade_to(f, *a.itv, 1800);
    REQUIRE(a.itv->running());

    f.sc->request_start_interval(*b.itv, 0.);
    fade_to(f, *a.itv, 2100);
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(f.sc->stop_pending(*a.itv));

    start_of(a).start_trigger_request();
    const auto gains = fade_to(f, *a.itv, 6600);
    CHECK(a.itv->running());
    REQUIRE_FALSE(gains.empty());
    for(double g : gains)
      CHECK(g == 1.);
    f.sc->stop();
  }
  SECTION("a stop at a date, the clip stopped by an exclusive launch then launched")
  {
    launch_fixture f;
    f.sc->set_exclusive(true);
    auto a = f.add_clip(100000);
    auto b = f.add_clip(100000);
    f.start();
    f.sc->request_start_interval(*a.itv, 0.);
    f.tick_to(900);
    f.sc->request_stop_interval_at(*a.itv, time_value{5000});
    f.sc->request_start_interval(*b.itv, 0.);
    f.tick_to(1200);
    REQUIRE_FALSE(a.itv->running());
    CHECK_FALSE(f.sc->stop_pending(*a.itv));
    f.sc->stop();
  }
}

TEST_CASE(
    "A fading stop asked again goes on from where the fade is",
    "[unit][scenario][launch][fade]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  fade_to(f, *a.itv, 900);
  // Fades from 1200 to 5200.
  f.sc->request_stop_interval_at(*a.itv, time_value{1200});
  f.sc->set_request_fade(*a.itv, time_value{4000});
  const auto first = fade_to(f, *a.itv, 3300);
  REQUIRE(a.itv->running());
  REQUIRE_FALSE(first.empty());
  const double reached = first.back();
  CHECK(reached == Catch::Approx(1. - 2100. / 4000.));

  // Asked again, over 1000 from 3600.
  f.sc->request_stop_interval_at(*a.itv, time_value{3600});
  f.sc->set_request_fade(*a.itv, time_value{1000});
  const auto second = fade_to(f, *a.itv, 4800);
  CHECK_FALSE(a.itv->running());
  REQUIRE_FALSE(second.empty());
  double last = reached;
  for(double g : second)
  {
    CHECK(g <= last + 1e-9);
    last = g;
  }
  CHECK(second.back() == Catch::Approx(0.).margin(1e-9));
  CHECK(a.p->tokens.back().date.impl == 4600);
  f.sc->stop();
}

TEST_CASE(
    "A scenario restarted in place keeps the triggers asked of it",
    "[unit][scenario][launch][loop]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  // What a host does for a script that stops the scenario and asks for a
  // trigger and a launch in the same tick.
  start_of(b).start_trigger_request();
  f.sc->loop_impl(time_value{});
  f.tick_to(1200);
  CHECK_FALSE(a.itv->running());
  CHECK(b.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "A looping scenario keeps a quantized trigger across its wrap, and drops the "
    "dates it never reaches",
    "[unit][scenario][launch][loop]")
{
  launch_fixture f;
  f.sc->set_loops(true);
  f.sc->set_loop_duration(time_value{3000});
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  start_of(a).set_sync_rate(one_bar);
  f.start();
  f.tick_to(900);

  // The bar at 4000 comes after the wrap at 3000.
  start_of(a).start_trigger_request();
  // Never reached: the scenario's dates stay below 3000.
  f.sc->request_start_interval_at(*b.itv, time_value{3500});
  REQUIRE(f.sc->start_pending(*b.itv));
  f.tick_to(3300);
  CHECK_FALSE(a.itv->running());
  CHECK_FALSE(f.sc->start_pending(*b.itv));
  f.tick_to(4200);
  CHECK(a.itv->running());
  CHECK_FALSE(b.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "A trigger on a playing clip whose expression holds starts it again at once",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  // An expression that holds, as one a device made true.
  start_of(a).set_expression(expressions::make_expression_atom(
      ossia::value{1}, expressions::comparator::EQUAL, ossia::value{1}));
  f.start();
  f.tick_to(900);
  REQUIRE(a.itv->running());
  REQUIRE(a.itv->get_date().impl == 900);

  // What the expression asks when it becomes true again.
  start_of(a).start_trigger_request();
  f.tick_to(1200);
  CHECK(a.itv->running());
  CHECK(a.itv->get_date().impl == 300);
  CHECK(a.itv->runs() == 2);
  f.sc->stop();
}

TEST_CASE(
    "An interval launched in the middle of a chain lets the one before it end",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_record_events(true);
  auto c = add_chain(f, 2000);
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(900);
  f.sc->request_start_interval(*c.next, 0.);
  f.tick_to(1200);
  REQUIRE(c.first.itv->running());
  REQUIRE(c.next->running());

  // The first one ends at 2000; what follows it, launched by hand and
  // playing, goes on with its own run.
  f.tick_to(2400);
  CHECK_FALSE(c.first.itv->running());
  const auto& ev = f.sc->execution_events();
  CHECK(std::any_of(ev.begin(), ev.end(), [&](const scenario_execution_event& e) {
    return e.interval == c.first.itv.get() && e.kind == scenario_execution_event::ended;
  }));
  REQUIRE(c.next->running());
  CHECK(c.next->get_date().impl == 1600);
  f.sc->stop();
}

TEST_CASE(
    "In exclusive groups, of two members started in one buffer the later one plays",
    "[unit][scenario][launch][groups]")
{
  SECTION("both started by the scenario's flow")
  {
    launch_fixture f;
    f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
    auto x1 = f.add_clip(2000);
    auto y1 = add_from(f, x1.itv->get_end_event().get_time_sync(), 100000, 1);
    auto x2 = f.add_clip(2050);
    auto y2 = add_from(f, x2.itv->get_end_event().get_time_sync(), 100000, 1);
    f.start();
    f.sc->request_start_interval(*x1.itv, 0.);
    f.sc->request_start_interval(*x2.itv, 0.);
    // In [1800; 2100[: y1 starts at 2000, y2 at 2050.
    f.tick_to(2100);
    CHECK_FALSE(y1.itv->running());
    CHECK(y2.itv->running());
    f.sc->stop();
  }
  SECTION("the same, declared in the other order")
  {
    launch_fixture f;
    f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
    auto x2 = f.add_clip(2050);
    auto y2 = add_from(f, x2.itv->get_end_event().get_time_sync(), 100000, 1);
    auto x1 = f.add_clip(2000);
    auto y1 = add_from(f, x1.itv->get_end_event().get_time_sync(), 100000, 1);
    f.start();
    f.sc->request_start_interval(*x1.itv, 0.);
    f.sc->request_start_interval(*x2.itv, 0.);
    f.tick_to(2100);
    CHECK_FALSE(y1.itv->running());
    CHECK(y2.itv->running());
    f.sc->stop();
  }
  SECTION("one by the flow, then one launched")
  {
    launch_fixture f;
    f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
    auto x1 = f.add_clip(2000);
    auto y1 = add_from(f, x1.itv->get_end_event().get_time_sync(), 100000, 1);
    auto z = f.add_clip(100000);
    z.itv->exclusive_group = 1;
    f.start();
    f.sc->request_start_interval(*x1.itv, 0.);
    f.tick_to(1800);
    // y1 starts at 2000, z is launched at 2050.
    f.sc->request_start_interval_at(*z.itv, time_value{2050});
    f.tick_to(2100);
    CHECK_FALSE(y1.itv->running());
    CHECK(z.itv->running());
    f.sc->stop();
  }
}

TEST_CASE(
    "In exclusive groups, a member stopped by a launch leaves alone what was "
    "launched from its sync earlier in the buffer",
    "[unit][scenario][launch][groups]")
{
  launch_fixture f;
  f.sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
  auto a = f.add_clip(100000);
  a.itv->exclusive_group = 1;
  auto c = add_from(f, a.itv->get_start_event().get_time_sync(), 100000, -1);
  auto b = f.add_clip(100000);
  b.itv->exclusive_group = 1;
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(3900);
  REQUIRE(a.itv->running());

  // In [3900; 4200[: c at 3950, then b at 4050 stops a.
  f.sc->request_start_interval_at(*c.itv, time_value{3950});
  f.sc->request_start_interval_at(*b.itv, time_value{4050});
  f.tick_to(4200);
  CHECK_FALSE(a.itv->running());
  CHECK(b.itv->running());
  CHECK(c.itv->running());
  f.sc->stop();
}

TEST_CASE(
    "An interval a seek lands in after a fade out stopped it plays at full level",
    "[unit][scenario][launch][seek][fade]")
{
  sequence s;
  s.f.start();
  s.f.tick_to(2400);
  REQUIRE(s.b.itv->running());
  s.f.sc->request_stop_interval_at(*s.b.itv, time_value{2400});
  s.f.sc->set_request_fade(*s.b.itv, time_value{300});
  s.f.tick_to(3000);
  REQUIRE_FALSE(s.b.itv->running());

  s.f.root->transport(time_value{3500});
  REQUIRE(s.b.itv->running());
  CHECK_FALSE(static_cast<ossia::nodes::interval&>(*s.b.itv->node).fading());
  s.f.sc->stop();
}

TEST_CASE(
    "An interval that ends in a buffer before the stop asked of it ends, and what "
    "follows plays",
    "[unit][scenario][launch][stop]")
{
  launch_fixture f;
  f.sc->set_record_events(true);
  auto c = add_chain(f, 2000);
  f.start();
  f.sc->request_start_interval(*c.first.itv, 0.);
  f.tick_to(1800);
  // In [1800; 2100[: it ends at 2000, the stop falls at 2050.
  f.sc->request_stop_interval_at(*c.first.itv, time_value{2050});
  f.tick_to(2100);

  CHECK_FALSE(c.first.itv->running());
  const auto& ev = f.sc->execution_events();
  const auto has = [&](scenario_execution_event::kind_t k) {
    return std::any_of(ev.begin(), ev.end(), [&](const scenario_execution_event& e) {
      return e.interval == c.first.itv.get() && e.kind == k;
    });
  };
  CHECK(has(scenario_execution_event::ended));
  CHECK_FALSE(has(scenario_execution_event::stopped));
  CHECK(c.first.p->tokens.back().date.impl == 2000);
  REQUIRE(c.next->running());
  REQUIRE_FALSE(c.p->tokens.empty());
  CHECK(c.p->tokens.front().offset.impl == 200);
  CHECK(c.next->get_date().impl == 100);
  f.sc->stop();
}
