#include <Gfx/StreamRequests.hpp>

#include <catch2/catch_test_macros.hpp>

#include <optional>

TEST_CASE("A held stream outlives the execution, and stops with its last request", "[gfx][camera]")
{
  int starts = 0, stops = 0;
  std::optional<Gfx::StreamRequests> s{std::in_place, [&] { starts++; return true; }, [&] { stops++; }};

  auto a = s->hold();
  CHECK(starts == 1);
  auto b = s->hold();
  CHECK(starts == 1);

  s->startExecution();
  CHECK(starts == 1);
  s->stopExecution();
  CHECK(stops == 0);
  CHECK(s->running());

  a.reset();
  CHECK(stops == 0);
  b.reset();
  CHECK(stops == 1);
  CHECK_FALSE(s->running());

  s->startExecution();
  CHECK(starts == 2);
  auto c = s->hold();
  c.reset();
  CHECK(stops == 1);
  s->stopExecution();
  CHECK(stops == 2);

  auto d = s->hold();
  CHECK(starts == 3);
  s.reset();
  CHECK(d->expired());
  d.reset();
  CHECK(stops == 2);
}

TEST_CASE("Stopping the execution stops a stream nobody holds", "[gfx][camera]")
{
  int stops = 0;
  Gfx::StreamRequests s{[] { return true; }, [&] { stops++; }};
  s.stopExecution();
  CHECK(stops == 1);
}

TEST_CASE("A stream that did not start is tried again", "[gfx][camera]")
{
  bool free = false;
  int starts = 0, stops = 0;
  Gfx::StreamRequests s{[&] { starts++; return free; }, [&] { stops++; }};
  auto a = s.hold();
  CHECK_FALSE(s.running());
  s.startExecution();
  CHECK(starts == 2);
  CHECK_FALSE(s.running());
  free = true;
  auto b = s.hold();
  CHECK(starts == 3);
  CHECK(s.running());
  s.stopExecution();
  CHECK(stops == 0);
  a.reset();
  b.reset();
  CHECK(stops == 1);
}
