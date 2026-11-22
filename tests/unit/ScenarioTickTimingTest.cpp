// Where launches, triggers and syncs take effect inside a tick of a running
// ossia::scenario: intervals launched or stopped by hand
// (scenario::request_start_interval / request_stop_interval, as the interval
// header's play / stop buttons do), quantized triggers and exclusive
// scenarios act on the point of the buffer they fall on. A latched trigger
// fires when its sync is reached; what follows starts at the next buffer.
//
// The root interval carries a 4/4 map with a quarter of 1000 flicks, so a bar
// is 4000 flicks, and is ticked in buffers of 300 flicks: the bar at 4000
// falls 100 flicks into the buffer [3900; 4200[.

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

TEST_CASE(
    "Launching an interval by hand in an exclusive scenario plays it and stops the "
    "others",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();

  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  f.sc->request_start_interval(*b.itv, 0.);
  f.tick_to(1800);

  CHECK_FALSE(a.itv->running());
  CHECK(b.itv->running());
  CHECK(b.itv->get_date().impl > 0);
  CHECK_FALSE(b.p->tokens.empty());
}

TEST_CASE(
    "Launching an interval by hand in a parallel scenario keeps the others playing",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();

  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  f.sc->request_start_interval(*b.itv, 0.);
  f.tick_to(1800);

  CHECK(a.itv->running());
  CHECK(b.itv->running());
}

TEST_CASE(
    "A launch quantized to the bar starts at the bar, inside the buffer",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(900);

  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200); // the buffer [3900; 4200[ holds the bar at 4000

  REQUIRE_FALSE(b.p->tokens.empty());
  const auto& first = b.p->tokens.front();
  // The interval exists from 4000 on: 100 flicks into the buffer, 200 long.
  CHECK(first.offset.impl == 100);
  CHECK(first.prev_date.impl == 0);
  CHECK(first.date.impl == 200);
  CHECK(b.itv->get_date().impl == 200);
}

TEST_CASE(
    "A stop quantized to the bar plays until the bar, inside the buffer",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*b.itv, 0.);
  f.tick_to(900); // b runs from 0

  f.sc->request_stop_interval(*b.itv, one_bar);
  f.tick_to(4500);

  REQUIRE_FALSE(b.itv->running());
  REQUIRE_FALSE(b.p->tokens.empty());
  // b started with the root, so its date is the root's: it must have played
  // up to the bar at 4000, through 100 flicks of the buffer [3900; 4200[.
  CHECK(b.p->tokens.back().date.impl == 4000);
}

TEST_CASE(
    "A launch quantized to the bar in an exclusive scenario stops the others at the "
    "bar",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);
  REQUIRE(a.itv->running());

  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200);

  CHECK_FALSE(a.itv->running());
  CHECK(a.p->tokens.back().date.impl == 4000);
  REQUIRE(b.itv->running());
  CHECK(b.p->tokens.front().offset.impl == 100);
  CHECK(b.itv->get_date().impl == 200);
}

TEST_CASE(
    "Launching a playing interval at the bar plays it up to the bar and restarts it "
    "there",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto a = f.add_clip(100000);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);

  f.sc->request_start_interval(*a.itv, one_bar);
  f.tick_to(4200);

  REQUIRE(a.itv->running());
  CHECK(a.itv->get_date().impl == 200);
  REQUIRE(a.p->tokens.size() >= 2);
  const auto& before = a.p->tokens[a.p->tokens.size() - 2];
  CHECK(before.date.impl == 4000);
  CHECK(a.p->tokens.back().offset.impl == 100);
}

TEST_CASE(
    "An interval launched at the bar starts on the bar in musical time",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(900);

  f.sc->request_start_interval(*b.itv, one_bar);
  f.tick_to(4200);

  REQUIRE_FALSE(b.p->tokens.empty());
  const auto& first = b.p->tokens.front();
  // 4000 flicks with a quarter of 1000 flicks: quarter 4, the second bar.
  CHECK(first.musical_start_position == Catch::Approx(4.).margin(1e-6));
  CHECK(first.musical_end_position == Catch::Approx(4.2).margin(1e-6));
  // What the interval holds sees the bar at its very first sample.
  auto bar = first.get_quantification_date(one_bar);
  REQUIRE(bar);
  CHECK(bar->impl == first.prev_date.impl);
}

TEST_CASE(
    "An interval that follows another inside a tick starts on the bar in musical time",
    "[unit][scenario][launch]")
{
  launch_fixture f;
  auto first_end = std::make_shared<time_sync>();
  f.sc->add_time_sync(first_end);
  auto second_end = std::make_shared<time_sync>();
  f.sc->add_time_sync(second_end);
  auto& start = *f.sc->get_start_time_sync();
  auto e0 = launch_fixture::add_event(start);
  auto e1 = launch_fixture::add_event(*first_end);
  auto e2 = launch_fixture::add_event(*second_end);
  auto first = time_interval::create(
      {}, *e0, *e1, time_value{4000}, time_value{4000}, time_value{4000});
  auto second = time_interval::create(
      {}, *e1, *e2, time_value{4000}, time_value{4000}, time_value{4000});
  auto p = std::make_shared<probe>();
  second->add_time_process(p);
  f.sc->add_time_interval(first);
  f.sc->add_time_interval(second);

  f.start();
  f.tick_to(4200); // first ends at 4000, 100 flicks into [3900; 4200[

  REQUIRE_FALSE(p->tokens.empty());
  CHECK(p->tokens.front().offset.impl == 100);
  CHECK(p->tokens.front().musical_start_position == Catch::Approx(4.).margin(1e-6));
}

namespace
{
//! start -> a (flexible, at `speed`) -> sync with a trigger quantized to the
//! bar -> b (holds a probe).
struct quantized_trigger
{
  launch_fixture f;
  std::shared_ptr<time_sync> gate = std::make_shared<time_sync>();
  std::shared_ptr<time_interval> a, b;
  std::shared_ptr<probe> p = std::make_shared<probe>();

  explicit quantized_trigger(double speed)
  {
    gate->set_expression(expressions::make_expression_false());
    gate->set_sync_rate(one_bar);
    f.sc->add_time_sync(gate);
    auto end = std::make_shared<time_sync>();
    f.sc->add_time_sync(end);
    auto e0 = launch_fixture::add_event(*f.sc->get_start_time_sync());
    auto e1 = launch_fixture::add_event(*gate);
    auto e2 = launch_fixture::add_event(*end);
    a = time_interval::create({}, *e0, *e1, time_value{2000}, 0_tv, Infinite);
    a->set_speed(speed);
    b = time_interval::create(
        {}, *e1, *e2, time_value{100000}, time_value{100000}, time_value{100000});
    b->add_time_process(p);
    f.sc->add_time_interval(a);
    f.sc->add_time_interval(b);
  }
};
}

TEST_CASE(
    "A trigger quantized to the bar fires on the bar whatever the speed of the "
    "interval before it",
    "[unit][scenario][launch]")
{
  for(double speed : {1., 2., 0.5})
  {
    INFO("speed " << speed);
    quantized_trigger q{speed};
    q.f.start();
    q.f.tick_to(900);
    q.gate->start_trigger_request();
    q.f.tick_to(4200); // the bar at 4000, in [3900; 4200[

    REQUIRE(q.b->running());
    REQUIRE_FALSE(q.p->tokens.empty());
    CHECK(q.p->tokens.front().offset.impl == 100);
    CHECK(q.b->get_date().impl == 200);
  }
}

namespace
{
//! The sync a clip of launch_fixture starts from.
time_sync& start_of(const launch_fixture::clip& c)
{
  return c.itv->get_start_event().get_time_sync();
}

//! The tokens of a probe from the last start of its interval on.
std::vector<token_request> last_run(const probe& p)
{
  std::vector<token_request> res;
  for(const auto& tk : p.tokens)
  {
    if(tk.prev_date.impl == 0)
      res.clear();
    res.push_back(tk);
  }
  return res;
}
}

TEST_CASE(
    "A trigger quantized to the bar starts its clip at the bar, inside the buffer",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  start_of(b).set_sync_rate(one_bar);
  f.start();
  f.tick_to(900);

  start_of(b).start_trigger_request();
  f.tick_to(4200); // the buffer [3900; 4200[ holds the bar at 4000

  REQUIRE(b.itv->running());
  REQUIRE_FALSE(b.p->tokens.empty());
  const auto& first = b.p->tokens.front();
  CHECK(first.offset.impl == 100);
  CHECK(first.prev_date.impl == 0);
  CHECK(first.date.impl == 200);
}

TEST_CASE(
    "In an exclusive scenario, a quantized trigger stops the other clips at the bar",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  f.sc->set_exclusive(true);
  auto a = f.add_clip(100000);
  auto b = f.add_clip(100000);
  start_of(b).set_sync_rate(one_bar);
  f.start();
  f.sc->request_start_interval(*a.itv, 0.);
  f.tick_to(900);

  start_of(b).start_trigger_request();
  f.tick_to(4200);

  CHECK_FALSE(a.itv->running());
  REQUIRE_FALSE(a.p->tokens.empty());
  // a started with the root: it plays up to the bar, no further.
  CHECK(a.p->tokens.back().date.impl == 4000);
  REQUIRE(b.itv->running());
  CHECK(b.p->tokens.front().offset.impl == 100);
}

TEST_CASE(
    "A trigger on a playing clip stops it at its grid point, the next one starts it",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  start_of(b).set_sync_rate(one_bar);
  f.start();
  f.tick_to(900);

  start_of(b).start_trigger_request();
  f.tick_to(5100);
  REQUIRE(b.itv->running());

  // Stops at the bar at 8000, which is 4000 into the clip.
  start_of(b).start_trigger_request();
  f.tick_to(7800);
  CHECK(b.itv->running());
  f.tick_to(8400);
  CHECK_FALSE(b.itv->running());
  CHECK(b.p->tokens.back().date.impl == 4000);

  // Stopped: the first trigger starts it, at the next bar.
  const auto before = b.p->tokens.size();
  start_of(b).start_trigger_request();
  f.tick_to(12300);
  CHECK(b.itv->running());
  REQUIRE(b.p->tokens.size() > before);
  CHECK(b.p->tokens[before].prev_date.impl == 0);
}

TEST_CASE(
    "With auto-trigger, a trigger on a playing clip restarts it at its grid point",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  start_of(b).set_sync_rate(one_bar);
  start_of(b).set_autotrigger(true);
  f.start();
  f.tick_to(900);

  start_of(b).start_trigger_request();
  f.tick_to(5100);
  start_of(b).start_trigger_request();
  f.tick_to(8100); // the buffer [7800; 8100[ holds the bar at 8000

  REQUIRE(b.itv->running());
  const auto run = last_run(*b.p);
  REQUIRE_FALSE(run.empty());
  CHECK(run.front().offset.impl == 200);
  CHECK(run.front().date.impl == 100);
  // The old run went up to the bar, in the same buffer.
  bool reached_bar = false;
  for(const auto& tk : b.p->tokens)
    reached_bar |= (tk.date.impl == 4000);
  CHECK(reached_bar);
}

TEST_CASE(
    "A trigger on a clip stopped by hand starts it at once",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto b = f.add_clip(100000);
  f.start();
  f.tick_to(900);

  start_of(b).start_trigger_request();
  f.tick_to(1500);
  REQUIRE(b.itv->running());

  f.sc->request_stop_interval(*b.itv, 0.);
  f.tick_to(2100);
  REQUIRE_FALSE(b.itv->running());

  start_of(b).start_trigger_request();
  f.tick_to(2400);
  CHECK(b.itv->running());
}

TEST_CASE(
    "A latched trigger received early fires when the sync is reached, and what "
    "follows starts at the next buffer",
    "[unit][scenario][launch][trigger]")
{
  launch_fixture f;
  auto& start = *f.sc->get_start_time_sync();
  auto mid = std::make_shared<time_sync>();
  auto end = std::make_shared<time_sync>();
  f.sc->add_time_sync(mid);
  f.sc->add_time_sync(end);
  mid->set_expression(expressions::make_expression_false());
  mid->set_trigger_latched(true);

  auto wait = time_interval::create(
      {}, *launch_fixture::add_event(start), *launch_fixture::add_event(*mid),
      time_value{1000}, time_value{1000}, Infinite);
  auto next = time_interval::create(
      {}, *launch_fixture::add_event(*mid), *launch_fixture::add_event(*end),
      time_value{100000}, time_value{100000}, time_value{100000});
  auto p = std::make_shared<probe>();
  next->add_time_process(p);
  f.sc->add_time_interval(wait);
  f.sc->add_time_interval(next);
  f.start();

  f.tick_to(300);
  mid->start_trigger_request(); // before the sync is reached at 1000
  f.tick_to(1200);              // the buffer [900; 1200[ holds 1000
  REQUIRE(next->running());
  CHECK(p->tokens.empty());

  // A trigger comes from outside, on buffer boundaries, even one kept from
  // before: what follows plays from the start of the next buffer.
  f.tick_to(1500);
  REQUIRE_FALSE(p->tokens.empty());
  CHECK(p->tokens.front().offset.impl == 0);
  CHECK(p->tokens.front().date.impl == 300);
}
