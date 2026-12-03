// What Asset Sequence parses, keeps and shows as playback goes: the schedule
// alone, with frames that are numbers and parses that take a set number of
// ticks.

#include <Threedim/AssetSequencePolicy.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <vector>

using Threedim::sequence_schedule;
using Threedim::sequence_settings;

namespace
{
// Playback with a worker: a frame asked at a tick is parsed `parse_ticks`
// ticks later, and its result is applied before the tick that follows, as the
// host does. The value of frame k is 10 * k.
struct Player
{
  sequence_schedule<int> schedule;
  sequence_settings s;
  int parse_ticks{1};
  uint64_t weight{1};
  std::set<int> missing;

  struct Job
  {
    int frame;
    int done_at;
  };
  std::vector<Job> jobs;
  int now{};

  // Every frame asked, with how far after playback it was when asked.
  struct Asked
  {
    int tick;
    int frame;
    int distance;
  };
  std::vector<Asked> asked;
  std::size_t most_jobs{};
  uint64_t most_bytes{};

  void tick(double position)
  {
    for(auto it = jobs.begin(); it != jobs.end();)
    {
      if(it->done_at <= now)
      {
        const bool ok = !missing.contains(it->frame);
        schedule.finished(it->frame, it->frame * 10, weight, ok);
        it = jobs.erase(it);
      }
      else
      {
        ++it;
      }
    }
    const int frame = sequence_schedule<int>::frame_at(position, s);
    for(int k : schedule.tick(position, s))
    {
      jobs.push_back({k, now + parse_ticks});
      int d = (k - frame) * schedule.direction();
      if(s.loop)
        d = ((d % s.count) + s.count) % s.count;
      asked.push_back({now, k, d});
    }
    most_jobs = std::max(most_jobs, jobs.size());
    most_bytes = std::max(most_bytes, schedule.bytes());
    now++;
  }
};

sequence_settings settings(int count, bool loop, int ahead, int parallel)
{
  sequence_settings s;
  s.count = count;
  s.loop = loop;
  s.ahead = ahead;
  s.parallel = parallel;
  return s;
}
}

TEST_CASE("the frame of a position loops or stops at the ends", "[threedim][sequence]")
{
  using schedule = sequence_schedule<int>;
  const sequence_settings loop = settings(100, true, 4, 2);
  CHECK(schedule::frame_at(0.0, loop) == 0);
  CHECK(schedule::frame_at(7.9, loop) == 7);
  CHECK(schedule::frame_at(100.5, loop) == 0);
  CHECK(schedule::frame_at(-0.5, loop) == 99);
  CHECK(schedule::frame_at(-100.0, loop) == 0);
  CHECK(schedule::frame_at(1.0e12, loop) >= 0);
  CHECK(schedule::frame_at(1.0e12, loop) < 100);

  const sequence_settings once = settings(100, false, 4, 2);
  CHECK(schedule::frame_at(-3.0, once) == 0);
  CHECK(schedule::frame_at(42.2, once) == 42);
  CHECK(schedule::frame_at(1000.0, once) == 99);
  CHECK(schedule::frame_at(1.0e300, once) == 99);

  // No time at all is the first frame.
  CHECK(schedule::frame_at(std::numeric_limits<double>::infinity(), loop) == 0);
  CHECK(schedule::frame_at(std::numeric_limits<double>::quiet_NaN(), once) == 0);

  CHECK(schedule::frame_at(3.0, settings(0, true, 4, 2)) == -1);
  CHECK(schedule::frame_at(3.0, settings(1, true, 4, 2)) == 0);
}

TEST_CASE("standing still, the frame under playback is parsed first and shown", "[threedim][sequence]")
{
  sequence_schedule<int> schedule;
  const sequence_settings s = settings(100, true, 4, 2);

  auto asked = schedule.tick(10.0, s);
  REQUIRE(asked.size() == 2);
  CHECK(asked[0] == 10);
  CHECK(asked[1] == 11);
  CHECK(schedule.shown() == -1);
  // Asked once.
  CHECK(schedule.tick(10.0, s).empty());

  schedule.finished(10, 100, 1, true);
  asked = schedule.tick(10.0, s);
  CHECK(schedule.shown() == 10);
  REQUIRE(schedule.value(10));
  CHECK(*schedule.value(10) == 100);
  REQUIRE(asked.size() == 1);
  CHECK(asked[0] == 12);

  // Nothing is asked without a sequence.
  sequence_schedule<int> none;
  CHECK(none.tick(3.0, settings(0, true, 4, 2)).empty());
  CHECK(none.shown() == -1);
}

TEST_CASE("files parsed in time are each shown on their time", "[threedim][sequence]")
{
  // 24 frames per second at 60 ticks per second, a parse of one tick.
  for(bool loop : {true, false})
  {
    Player p;
    p.s = settings(50, loop, 4, 2);
    for(int i = 0; i < 400; i++)
    {
      const double position = 0.4 * i;
      p.tick(position);
      if(i >= 1)
      {
        CAPTURE(loop, i);
        REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
      }
    }
    CHECK(p.most_jobs <= 2);
    // Nothing but the frame on screen and the window is kept.
    CHECK(p.schedule.kept() <= 6);
  }
}

TEST_CASE("files slower than the window still show: the latest one that is ready", "[threedim][sequence]")
{
  // A parse of 18 ticks is 7.2 frames; the window is 5 frames. No frame can
  // be ready on its time, and one must be on screen all the same.
  Player p;
  p.s = settings(1000, true, 4, 2);
  p.parse_ticks = 18;

  std::set<int> shown;
  int last = -1;
  for(int i = 0; i < 600; i++)
  {
    const double position = 0.4 * i;
    p.tick(position);
    const int frame = sequence_schedule<int>::frame_at(position, p.s);
    const int on_screen = p.schedule.shown();
    if(i >= 20)
    {
      CAPTURE(i, frame, on_screen);
      REQUIRE(on_screen >= 0);
      // Behind playback, and not by much once the first parses are done;
      // never going back.
      REQUIRE(on_screen <= frame);
      REQUIRE(frame - on_screen <= (i < 40 ? 14 : 10));
      REQUIRE(on_screen >= last);
      REQUIRE(p.schedule.value(on_screen));
      REQUIRE(*p.schedule.value(on_screen) == on_screen * 10);
    }
    last = on_screen;
    if(on_screen >= 0)
      shown.insert(on_screen);
  }
  // Two parses at once, 18 ticks each: about 66 frames could be parsed, and
  // most of what is parsed is shown.
  CHECK(shown.size() >= 40);
  CHECK(p.most_jobs <= 2);
  CHECK(p.asked.size() <= 70);
}

TEST_CASE("a frame that playback will have passed is not asked", "[threedim][sequence]")
{
  // A parse of 5 ticks: playback moves 1.6 frames meanwhile. Three at once
  // is enough to parse every frame, when each is asked early enough.
  Player p;
  p.s = settings(500, true, 6, 3);
  p.parse_ticks = 5;
  for(int i = 0; i < 400; i++)
  {
    const double position = 0.4 * i;
    p.tick(position);
    if(i >= 30)
    {
      CAPTURE(i);
      REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
    }
  }
  for(const auto& a : p.asked)
  {
    CAPTURE(a.tick, a.frame, a.distance);
    // The first tick stands still; from then on playback moves.
    if(a.tick > 0)
      CHECK(a.distance >= 2);
    CHECK(a.distance <= 6);
  }
  CHECK(p.most_jobs <= 3);
}

TEST_CASE("playback backwards reads ahead backwards", "[threedim][sequence]")
{
  Player p;
  p.s = settings(200, false, 4, 2);
  // Forward to frame 100, then back.
  for(int i = 0; i <= 250; i++)
    p.tick(0.4 * i);
  REQUIRE(p.schedule.direction() == 1);
  REQUIRE(p.schedule.shown() == 100);

  p.asked.clear();
  for(int i = 1; i <= 200; i++)
  {
    const double position = 100.0 - 0.4 * i;
    p.tick(position);
    if(i >= 10)
    {
      CAPTURE(i);
      REQUIRE(p.schedule.direction() == -1);
      REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
    }
  }
  // Once the direction is known, what is asked is before the frame shown.
  for(const auto& a : p.asked)
    if(a.tick > 253)
    {
      CAPTURE(a.tick, a.frame);
      CHECK(a.frame <= 100);
      CHECK(a.distance >= 0);
      CHECK(a.distance <= 4);
    }
}

TEST_CASE("a seek shows the new place and drops the old one", "[threedim][sequence]")
{
  Player p;
  p.s = settings(1000, false, 4, 2);
  for(int i = 0; i < 100; i++)
    p.tick(0.4 * i);
  REQUIRE(p.schedule.shown() == 39);

  // Back to frame 500 and on from there: one tick the other way is not a
  // change of direction.
  for(int i = 0; i < 100; i++)
  {
    const double position = 500.0 + 0.4 * i;
    p.tick(position);
    CAPTURE(i);
    REQUIRE(p.schedule.direction() == 1);
    if(i >= 6)
      REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
  }
  // Seeking back while playing forward: the same.
  for(int i = 0; i < 100; i++)
  {
    const double position = 200.0 + 0.4 * i;
    p.tick(position);
    CAPTURE(i);
    REQUIRE(p.schedule.direction() == 1);
    if(i >= 6)
      REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
  }
  CHECK_FALSE(p.schedule.kept(39));
  CHECK_FALSE(p.schedule.kept(539));
  CHECK(p.schedule.kept() <= 6);
}

TEST_CASE("a file that cannot be read leaves the previous frame, and is asked once", "[threedim][sequence]")
{
  Player p;
  p.s = settings(100, false, 4, 2);
  p.missing = {5, 6};
  for(int i = 0; i < 60; i++)
  {
    const double position = 0.4 * i;
    p.tick(position);
    const int frame = sequence_schedule<int>::frame_at(position, p.s);
    if(i >= 1)
    {
      CAPTURE(i, frame);
      // Frames 5 and 6 show frame 4.
      REQUIRE(p.schedule.shown() == ((frame == 5 || frame == 6) ? 4 : frame));
    }
  }
  CHECK(std::count_if(p.asked.begin(), p.asked.end(), [](const auto& a) { return a.frame == 5; }) == 1);
  CHECK(std::count_if(p.asked.begin(), p.asked.end(), [](const auto& a) { return a.frame == 6; }) == 1);
  CHECK(p.schedule.value(5) == nullptr);

  // A sequence whose first frame is missing shows nothing until one is read.
  Player q;
  q.s = settings(100, false, 4, 2);
  q.missing = {0};
  q.tick(0.0);
  q.tick(0.0);
  q.tick(0.0);
  CHECK(q.schedule.shown() == -1);
  for(int i = 1; i < 10; i++)
    q.tick(0.4 * i);
  CHECK(q.schedule.shown() == 3);
}

TEST_CASE("the frames kept stay within the budget, and playback goes on", "[threedim][sequence]")
{
  // Frames of 60 bytes and a budget of 200: three frames, where the window
  // would keep six.
  {
    Player p;
    p.s = settings(300, true, 5, 4);
    p.s.budget = 200;
    p.weight = 60;
    for(int i = 0; i < 500; i++)
    {
      const double position = 0.4 * i;
      p.tick(position);
      if(i >= 10)
      {
        CAPTURE(i);
        REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
        REQUIRE(p.schedule.bytes() <= 200);
      }
    }
    CHECK(p.most_bytes <= 200);
  }
  // Frames heavier than the whole budget: the one on screen and the next
  // one are kept all the same, and one is parsed at a time.
  {
    Player p;
    p.s = settings(300, true, 5, 4);
    p.s.budget = 100;
    p.weight = 500;
    for(int i = 0; i < 500; i++)
    {
      const double position = 0.4 * i;
      p.tick(position);
      if(i >= 12)
      {
        CAPTURE(i);
        REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
        REQUIRE(p.schedule.kept() <= 2);
        REQUIRE(p.schedule.awaited() <= 1);
      }
    }
  }
  // Without a budget the window is what bounds the frames kept.
  {
    Player p;
    p.s = settings(300, true, 5, 4);
    p.weight = 500;
    for(int i = 0; i < 200; i++)
      p.tick(0.4 * i);
    CHECK(p.schedule.kept() <= 7);
    CHECK(p.schedule.kept() >= 5);
  }
}

TEST_CASE("one frame is parsed until its weight is known", "[threedim][sequence]")
{
  // Four frames of 20 at once would be 80 bytes, where 16 are allowed.
  sequence_schedule<int> schedule;
  sequence_settings s = settings(100, true, 4, 4);
  s.budget = 16;
  CHECK(schedule.tick(0., s) == sequence_schedule<int>::requests{0});
  CHECK(schedule.tick(0., s).empty());

  // A file that cannot be read says nothing of the weight of the next one.
  schedule.finished(0, 0, 0, false);
  CHECK(schedule.tick(0., s) == sequence_schedule<int>::requests{1});

  // Once it is known, as many as there is room for.
  schedule.finished(1, 10, 4, true);
  CHECK(schedule.tick(0., s).size() == 3);
}

TEST_CASE("a step back while standing still shows its frame", "[threedim][sequence]")
{
  // Two frames fill the budget; then frames that are each over it.
  for(uint64_t weight : {8, 50})
    for(bool loop : {true, false})
      for(int parallel : {1, 4})
      {
        CAPTURE(weight, loop, parallel);
        Player p;
        p.s = settings(100, loop, 4, parallel);
        p.s.budget = 16;
        p.weight = weight;
        for(int i = 0; i < 10; i++)
          p.tick(10.);
        REQUIRE(p.schedule.shown() == 10);
        REQUIRE(p.schedule.kept(11));

        for(int i = 0; i < 10; i++)
        {
          p.tick(9.);
          // What was on screen stays until then.
          REQUIRE(p.schedule.shown() >= 9);
        }
        CHECK(p.schedule.shown() == 9);
        if(weight == 8)
          CHECK(p.most_bytes <= 16);
      }
}

TEST_CASE("another sequence starts from nothing", "[threedim][sequence]")
{
  Player p;
  p.s = settings(100, true, 4, 2);
  for(int i = 0; i < 50; i++)
    p.tick(0.4 * i);
  REQUIRE(p.schedule.shown() >= 0);

  p.schedule.reset();
  CHECK(p.schedule.shown() == -1);
  CHECK(p.schedule.kept() == 0);
  CHECK(p.schedule.awaited() == 0);
  CHECK(p.schedule.bytes() == 0);
  CHECK(p.schedule.direction() == 1);
}

TEST_CASE("a missing number is the time of the frame before it", "[threedim][sequence]")
{
  // 1003 and 1006 to 1008 have no file.
  static constexpr int64_t numbers[]{1001, 1002, 1004, 1005, 1009, 1010};
  static constexpr int held[]{0, 1, 1, 2, 3, 3, 3, 3, 4, 5};
  for(bool loop : {true, false})
  {
    sequence_settings s = settings(6, loop, 2, 2);
    s.numbers = numbers;
    using schedule = sequence_schedule<int>;
    for(int t = 0; t < 10; t++)
    {
      CAPTURE(loop, t);
      CHECK(schedule::frame_at(t + 0.5, s) == held[t]);
      CHECK(schedule::frame_at(t + 10.5, s) == (loop ? held[t] : 5));
      CHECK(schedule::frame_at(t - 9.5, s) == (loop ? held[t] : 0));
    }

    // Played either way, each file is on screen on its time, and is asked
    // before it: the frames after a gap too.
    for(int way : {1, -1})
    {
      Player p;
      p.s = s;
      for(int i = 0; i < 200; i++)
      {
        const double position = way > 0 ? 0.4 * i : 79.9 - 0.4 * i;
        p.tick(position);
        // A few ticks to know the way it goes.
        if(i >= 5)
        {
          CAPTURE(loop, way, i, position);
          REQUIRE(p.schedule.shown() == schedule::frame_at(position, s));
        }
      }
    }
  }

  // Every tenth frame of a simulation, each parsed in the time of fifteen:
  // the file under playback is not asked again when it would come too late.
  std::vector<int64_t> tenth;
  for(int i = 0; i < 100; i++)
    tenth.push_back(1000 + 10 * i);
  Player p;
  p.s = settings(100, true, 4, 2);
  p.s.numbers = tenth;
  p.parse_ticks = 38;
  for(int i = 0; i < 2000; i++)
  {
    const double position = 0.4 * i;
    p.tick(position);
    if(i >= 200)
    {
      CAPTURE(i, position);
      REQUIRE(p.schedule.shown() == sequence_schedule<int>::frame_at(position, p.s));
    }
  }
}
