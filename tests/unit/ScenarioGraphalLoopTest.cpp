// Loops and jumps made of graphal intervals in a running ossia::scenario.
//
// score creates graphal intervals with a min of 0 and an infinite max: their
// end sync fires as soon as they start, unless it waits on a trigger. What
// they start must pick up at that point of the tick, like after an interval
// that reaches its max, and must not wait for the next tick.
//
// Ticks are 300 flicks long throughout.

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

#include <vector>

using namespace ossia;

namespace
{
struct probe final : time_process
{
  std::vector<token_request> tokens;
  void state(const token_request& tk) override { tokens.push_back(tk); }
  void offset_impl(time_value) override { }
  void transport_impl(time_value) override { }
};

constexpr int64_t buffer = 300;

struct loop_fixture
{
  std::shared_ptr<time_sync> root_start = std::make_shared<time_sync>();
  std::shared_ptr<time_sync> root_end = std::make_shared<time_sync>();
  std::shared_ptr<time_interval> root;
  std::shared_ptr<scenario> sc = std::make_shared<scenario>();

  loop_fixture()
  {
    auto rse = add_event(*root_start);
    auto ree = add_event(*root_end);
    root = time_interval::create(
        {}, *rse, *ree, time_value{1000000}, time_value{1000000},
        time_value{1000000});
    root->add_time_process(sc);
  }

  static std::shared_ptr<time_event> add_event(time_sync& sync)
  {
    auto e = std::make_shared<time_event>(
        time_event::exec_callback{}, sync, expressions::make_expression_true());
    sync.insert(sync.get_time_events().end(), e);
    return e;
  }

  time_event& start_event()
  {
    auto& s = *sc->get_start_time_sync();
    if(s.get_time_events().empty())
      add_event(s);
    return *s.get_time_events().front();
  }

  std::shared_ptr<time_sync> sync(bool trigger = false)
  {
    auto s = std::make_shared<time_sync>();
    if(trigger)
      s->set_expression(expressions::make_expression_false());
    sc->add_time_sync(s);
    add_event(*s);
    return s;
  }

  static time_event& ev(time_sync& s) { return *s.get_time_events().front(); }

  std::shared_ptr<time_interval>
  rigid(time_event& from, time_event& to, int64_t d, std::shared_ptr<probe> p = {})
  {
    auto itv = time_interval::create(
        {}, from, to, time_value{d}, time_value{d}, time_value{d});
    if(p)
      itv->add_time_process(p);
    sc->add_time_interval(itv);
    return itv;
  }

  //! As score makes them.
  std::shared_ptr<time_interval> graphal(time_event& from, time_event& to)
  {
    auto itv = time_interval::create({}, from, to, 0_tv, 0_tv, Infinite);
    itv->graphal = true;
    sc->add_time_interval(itv);
    return itv;
  }

  void tick_to(int64_t date)
  {
    while(root->get_date().impl < date)
      root->tick(time_value{buffer}, token_request{});
  }
};
}

TEST_CASE(
    "An interval looped by a graphal interval restarts where it ended, inside the "
    "tick",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto p = std::make_shared<probe>();
  auto end = f.sync();
  auto a = f.rigid(f.start_event(), f.ev(*end), 1000, p);
  f.graphal(f.ev(*end), f.start_event());

  f.root->start();
  f.tick_to(1200); // A ends at 1000, in the tick [900; 1200[

  REQUIRE(a->running());
  CHECK(a->get_date().impl == 200);
  // The restart: 100 flicks into the tick, 200 long.
  CHECK(p->tokens.back().offset.impl == 100);
  CHECK(p->tokens.back().prev_date.impl == 0);
  CHECK(p->tokens.back().date.impl == 200);

  f.tick_to(2400); // and again at 2000
  CHECK(a->get_date().impl == 400);
}

TEST_CASE(
    "A loop through a rigid graphal interval keeps its length", "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto end = f.sync();
  auto a = f.rigid(f.start_event(), f.ev(*end), 1000);
  auto g = time_interval::create(
      {}, f.ev(*end), f.start_event(), time_value{100}, time_value{100},
      time_value{100});
  g->graphal = true;
  f.sc->add_time_interval(g);

  f.root->start();
  f.tick_to(1200); // A ends at 1000, the loop takes 100, A restarts at 1100

  REQUIRE(a->running());
  CHECK(a->get_date().impl == 100);
}

TEST_CASE(
    "A graphal interval into a sync with a trigger waits for the trigger",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto gate = f.sync(true);
  auto end = f.sync();
  f.rigid(f.start_event(), f.ev(*gate), 100);
  auto a = f.rigid(f.ev(*gate), f.ev(*end), 1000);
  f.graphal(f.ev(*end), f.ev(*gate));

  f.root->start();
  gate->start_trigger_request();
  f.tick_to(600);
  REQUIRE(a->running());

  f.tick_to(3000); // A ended around 1100 and the gate holds it
  CHECK_FALSE(a->running());

  gate->start_trigger_request();
  f.tick_to(3300);
  CHECK(a->running());
}

TEST_CASE(
    "A loop shorter than a tick plays on without stalling the tick",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto end = f.sync();
  auto p = std::make_shared<probe>();
  // Not a divisor of the tick: no loop ends where a tick does.
  auto a = f.rigid(f.start_event(), f.ev(*end), 70, p);
  f.graphal(f.ev(*end), f.start_event());

  f.root->start();
  f.tick_to(3000);
  CHECK(a->running());
  // Every loop of every tick was played.
  int64_t played = 0;
  for(const auto& tk : p->tokens)
    played += (tk.date - tk.prev_date).impl;
  CHECK(played == f.root->get_date().impl);
}

TEST_CASE(
    "A rigid graphal loop on a sync reached when an interval ends plays on",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto loop_start = f.sync();
  auto loop_end = f.sync();
  auto p = std::make_shared<probe>();
  f.rigid(f.start_event(), f.ev(*loop_start), 800);
  f.rigid(f.ev(*loop_start), f.ev(*loop_end), 100, p);
  auto g = time_interval::create(
      {}, f.ev(*loop_end), f.ev(*loop_start), time_value{50}, time_value{50},
      time_value{50});
  g->graphal = true;
  f.sc->add_time_interval(g);

  f.root->start();
  // The loop plays at 800, 950 and 1100 until 1200, twice in the last tick.
  f.tick_to(1200);

  int starts = 0;
  for(const auto& tk : p->tokens)
    starts += tk.prev_date.impl == 0;
  CHECK(starts == 3);
}

TEST_CASE("A loop that takes no time does not stall the tick", "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto end = f.sync();
  f.rigid(f.start_event(), f.ev(*end), 0);
  auto g = time_interval::create({}, f.ev(*end), f.start_event(), 0_tv, 0_tv, 0_tv);
  g->graphal = true;
  f.sc->add_time_interval(g);

  f.root->start();
  f.tick_to(900);
  CHECK(f.root->get_date().impl >= 900);
}

TEST_CASE(
    "A fading stop goes on through the loops of its interval, then stops it",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto p = std::make_shared<probe>();
  auto end = f.sync();
  auto a = f.rigid(f.start_event(), f.ev(*end), 1000, p);
  f.graphal(f.ev(*end), f.start_event());
  auto& node = static_cast<ossia::nodes::interval&>(*a->node);

  // The gains the graph gives the buffers of a, tick after tick.
  std::vector<double> gains;
  const auto tick_to = [&](int64_t date) {
    while(f.root->get_date().impl < date)
    {
      f.root->tick(time_value{buffer}, token_request{});
      for(const auto& tk : node.requested_tokens)
      {
        const auto [g0, g1] = node.fade_span(tk);
        gains.push_back(g0);
        gains.push_back(g1);
      }
      node.requested_tokens.clear();
    }
  };

  f.root->start();
  tick_to(600);
  // Fades from 600 to 3000, through the loops at 1000 and 2000.
  f.sc->request_stop_interval_at(*a, time_value{600});
  f.sc->set_request_fade(*a, time_value{2400});
  gains.clear();
  tick_to(2700);
  REQUIRE(a->running());
  CHECK(node.fading());
  CHECK(f.sc->stop_pending(*a));
  REQUIRE_FALSE(gains.empty());
  double last = 1.;
  for(double g : gains)
  {
    CHECK(g <= last + 1e-9);
    last = g;
  }
  CHECK(gains.back() == Catch::Approx(1. - 2100. / 2400.));

  tick_to(3300);
  CHECK_FALSE(a->running());
  CHECK(gains.back() == Catch::Approx(0.).margin(1e-9));
  // Stopped for good: the loop does not bring it back.
  tick_to(4500);
  CHECK_FALSE(a->running());
}

TEST_CASE(
    "A stop landing where an interval loops stops it for good",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto p = std::make_shared<probe>();
  auto end = f.sync();
  auto a = f.rigid(f.start_event(), f.ev(*end), 1000, p);
  f.graphal(f.ev(*end), f.start_event());
  f.root->start();
  f.tick_to(600);

  SECTION("on a tick boundary")
  {
    f.sc->request_stop_interval_at(*a, time_value{3000});
    f.tick_to(3600);
    CHECK_FALSE(a->running());
    CHECK(p->tokens.back().date.impl == 1000);
  }
  SECTION("inside a tick")
  {
    f.sc->request_stop_interval_at(*a, time_value{2000});
    f.tick_to(2700);
    CHECK_FALSE(a->running());
    CHECK(p->tokens.back().date.impl == 1000);
  }
  SECTION("a stop asked before a loop is carried out after it")
  {
    f.sc->request_stop_interval_at(*a, time_value{2500});
    f.tick_to(3300);
    CHECK_FALSE(a->running());
    CHECK(p->tokens.back().date.impl == 500);
  }
}

TEST_CASE(
    "A loop much shorter than a tick plays the whole of every tick",
    "[unit][scenario][graphal]")
{
  loop_fixture f;
  auto p = std::make_shared<probe>();
  auto end = f.sync();
  // 42 loops in each tick, and never one ending where a tick does.
  auto a = f.rigid(f.start_event(), f.ev(*end), 7, p);
  f.graphal(f.ev(*end), f.start_event());

  f.root->start();
  f.tick_to(3000);
  CHECK(a->running());
  int64_t played = 0;
  for(const auto& tk : p->tokens)
    played += (tk.date - tk.prev_date).impl;
  CHECK(played == 3000);
}
