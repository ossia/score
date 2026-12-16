// The automation curve that recorded values draw (Recording::curveOf), what
// "Record automations from here" places:
//  - it spans the box: the first value holds from the start, the last up to
//    the end;
//  - stepped, a value holds until the next one; else it goes from one to the
//    next;
//  - its range is the values', the segments from 0 to 1 in it;
//  - a vector's axes are separate curves; a value without that axis, or no
//    value at all, gives none.

#include <Recording/Takes/RecordedCurves.hpp>
#include <Recording/Takes/RecordedValues.hpp>

#include <ossia/math/safe_math.hpp>

#include <Curve/Segment/PointArray/PointArraySegment.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <chrono>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <new>
#include <catch2/catch_test_macros.hpp>

using namespace Recording;

// What the conversions below allocate: operator new counts the bytes it is
// asked for on the thread that measures, while it measures.
namespace
{
thread_local bool g_counting = false;
thread_local std::size_t g_bytes = 0;

struct AllocatedBytes
{
  AllocatedBytes()
  {
    g_bytes = 0;
    g_counting = true;
  }
  std::size_t stop()
  {
    g_counting = false;
    return g_bytes;
  }
  ~AllocatedBytes() { g_counting = false; }
};
}

void* operator new(std::size_t n)
{
  if(g_counting)
    g_bytes += n;
  if(void* p = std::malloc(n ? n : 1))
    return p;
  throw std::bad_alloc{};
}
void* operator new[](std::size_t n)
{
  return ::operator new(n);
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept
{
  if(g_counting)
    g_bytes += n;
  return std::malloc(n ? n : 1);
}
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept
{
  return ::operator new(n, t);
}
void operator delete(void* p) noexcept
{
  std::free(p);
}
void operator delete[](void* p) noexcept
{
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
  std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
  std::free(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept
{
  std::free(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept
{
  std::free(p);
}
using Catch::Approx;

namespace
{
constexpr int64_t ms = 705600;

bool sampled(const Curve::SegmentData& s)
{
  return s.type == Metadata<ConcreteKey_k, Curve::PointArraySegment>::get();
}

//! y of the curve at x, from its segments (power segments of gamma 1: lines,
//! a sampled segment through its samples)
double at(const RecordedCurve& c, double x)
{
  for(const auto& s : c.segments)
    if(x >= s.start.x() && x <= s.end.x())
    {
      if(sampled(s))
      {
        Curve::PointArraySegment seg{s, nullptr};
        return seg.valueAt(x);
      }
      if(s.end.x() == s.start.x())
        return s.end.y();
      const double t = (x - s.start.x()) / (s.end.x() - s.start.x());
      return s.start.y() + t * (s.end.y() - s.start.y());
    }
  return -1.;
}

double value(const RecordedCurve& c, double x)
{
  return c.min + at(c, x) * (c.max - c.min);
}
}

TEST_CASE("A recorded curve spans the box and holds each value", "[recording][curves]")
{
  std::vector<ValueTake::Event> ev{
      {100 * ms, ossia::value{1.f}},
      {500 * ms, ossia::value{3.f}},
      {800 * ms, ossia::value{2.f}}};
  CurveOptions opt;
  opt.simplify = false;
  const auto c = curveOf(ev, 0, 0, 1000 * ms, opt);
  REQUIRE(c);
  CHECK(c->min == 1.);
  CHECK(c->max == 3.);
  REQUIRE(!c->segments.empty());
  CHECK(c->segments.front().start.x() == Approx(0.));
  CHECK(c->segments.back().end.x() == Approx(1.));
  // The first value from the start
  CHECK(value(*c, 0.) == Approx(1.));
  CHECK(value(*c, 0.05) == Approx(1.));
  // Held up to the next
  CHECK(value(*c, 0.45) == Approx(1.));
  CHECK(value(*c, 0.5) == Approx(3.));
  CHECK(value(*c, 0.75) == Approx(3.));
  // The last up to the end
  CHECK(value(*c, 0.9) == Approx(2.));
  CHECK(value(*c, 1.) == Approx(2.));
}

TEST_CASE("A recorded curve of messages goes from one value to the next", "[recording][curves]")
{
  std::vector<ValueTake::Event> ev{{0, ossia::value{0.f}}, {1000 * ms, ossia::value{10.f}}};
  CurveOptions opt;
  opt.simplify = false;
  opt.stepped = false;
  const auto c = curveOf(ev, 0, 0, 1000 * ms, opt);
  REQUIRE(c);
  CHECK(value(*c, 0.5) == Approx(5.));
}

TEST_CASE("Simplifying keeps the shape of a recorded curve", "[recording][curves]")
{
  std::vector<ValueTake::Event> ev;
  for(int i = 0; i <= 1000; i++)
    ev.push_back({i * ms, ossia::value{float(i)}});
  CurveOptions opt;
  opt.stepped = false;
  opt.simplify = true;
  opt.simplificationRatio = 100.;
  const auto c = curveOf(ev, 0, 0, 1000 * ms, opt);
  REQUIRE(c);
  CHECK(c->segments.size() < 50);
  CHECK(value(*c, 0.5) == Approx(500.).margin(10.));
}

TEST_CASE("A vector's axes are recorded curves of their own", "[recording][curves]")
{
  std::vector<ValueTake::Event> ev{
      {0, ossia::value{ossia::vec2f{1.f, 10.f}}},
      {500 * ms, ossia::value{ossia::vec2f{2.f, 20.f}}}};
  CurveOptions opt;
  opt.simplify = false;
  const auto x = curveOf(ev, 0, 0, 1000 * ms, opt);
  const auto y = curveOf(ev, 1, 0, 1000 * ms, opt);
  REQUIRE(x);
  REQUIRE(y);
  CHECK(x->max == 2.);
  CHECK(y->min == 10.);
  CHECK(y->max == 20.);
  CHECK(!curveOf(ev, 2, 0, 1000 * ms, opt));
  CHECK(!curveOf({}, 0, 0, 1000 * ms, opt));
  // A string is no number
  CHECK(!curveOf({{0, ossia::value{std::string{"a"}}}}, 0, 0, 1000 * ms, opt));
}

TEST_CASE("A recorded curve's dates are the box's: values before its start hold from it",
          "[recording][curves]")
{
  std::vector<ValueTake::Event> ev{{200 * ms, ossia::value{4.f}}, {600 * ms, ossia::value{8.f}}};
  CurveOptions opt;
  opt.simplify = false;
  // A box from 400 ms to 800 ms
  const auto c = curveOf(ev, 0, 400 * ms, 800 * ms, opt);
  REQUIRE(c);
  CHECK(value(*c, 0.) == Approx(4.));
  CHECK(value(*c, 0.25) == Approx(4.));
  CHECK(value(*c, 0.75) == Approx(8.));
}

TEST_CASE("Touch: the spans where values came, each until the release after its last", "[recording][curves][touch]")
{
  std::vector<ValueTake::Event> ev{
      {100 * ms, ossia::value{1.f}}, {150 * ms, ossia::value{2.f}},
      // 400 ms later: another touch
      {600 * ms, ossia::value{3.f}}, {700 * ms, ossia::value{4.f}}};
  const auto spans = touchedSpans(ev, 0, 1000 * ms, 200 * ms);
  REQUIRE(spans.size() == 2);
  CHECK(spans[0] == std::pair<int64_t, int64_t>{100 * ms, 350 * ms});
  CHECK(spans[1] == std::pair<int64_t, int64_t>{600 * ms, 900 * ms});
  // Closer than the release: one
  CHECK(touchedSpans(ev, 0, 1000 * ms, 500 * ms).size() == 1);
  // Never past the end of the take
  CHECK(touchedSpans(ev, 0, 800 * ms, 500 * ms).back().second == 800 * ms);
  CHECK(touchedSpans({}, 0, 1000 * ms, 200 * ms).empty());
}

TEST_CASE("A long recording is one sampled segment, as a large imported file is", "[recording][curves][sampled]")
{
  // Uneven dates: values do not come on a grid
  std::vector<ValueTake::Event> ev;
  int64_t date = 0;
  for(int i = 0; i < 30000; i++)
  {
    date += (i % 3 + 1) * ms / 4;
    ev.push_back({date, ossia::value{float(i % 100)}});
  }
  const int64_t end = date + 10 * ms;
  CurveOptions opt;
  opt.simplify = false;
  opt.stepped = true;
  const auto c = curveOf(ev, 0, 0, end, opt);
  REQUIRE(c);
  REQUIRE(c->segments.size() == 1);
  CHECK(sampled(c->segments.front()));
  CHECK(c->min == 0.);
  CHECK(c->max == 99.);
  CHECK(c->segments.front().start.x() == Approx(0.));
  CHECK(c->segments.front().end.x() == Approx(1.));
  // Each value at its date, held until the next
  for(int i : {0, 1, 2, 777, 15000, 29998})
  {
    INFO("value " << i);
    const double x = double(ev[i].date) / double(end);
    const double next = double(ev[i + 1].date) / double(end);
    CHECK(value(*c, x) == Approx(double(i % 100)).margin(1e-6));
    CHECK(value(*c, (x + next) / 2.) == Approx(double(i % 100)).margin(1e-6));
  }
  CHECK(value(*c, 1.) == Approx(double(29999 % 100)));

  // A few stay segments that can be edited one by one
  opt.editableMax = 100000;
  const auto e = curveOf(ev, 0, 0, end, opt);
  REQUIRE(e);
  CHECK(e->segments.size() > 30000);
  CHECK(!sampled(e->segments.front()));
  CHECK(e->segments.front().type == Metadata<ConcreteKey_k, Curve::PowerSegment>::get());
}

TEST_CASE("Values that are not finite are no points of a recorded curve", "[recording][curves]")
{
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float inf = std::numeric_limits<float>::infinity();
  // First, in the middle and last; one number of a vector
  std::vector<ValueTake::Event> ev{
      {0, ossia::value{nan}},
      {100 * ms, ossia::value{2.f}},
      {300 * ms, ossia::value{inf}},
      {500 * ms, ossia::value{4.f}},
      {700 * ms, ossia::value{-inf}},
      {900 * ms, ossia::value{nan}}};
  CurveOptions opt;
  opt.simplify = false;
  const auto c = curveOf(ev, 0, 0, 1000 * ms, opt);
  REQUIRE(c);
  CHECK(c->min == 2.);
  CHECK(c->max == 4.);
  CHECK(value(*c, 0.) == Approx(2.));
  CHECK(value(*c, 0.4) == Approx(2.));
  CHECK(value(*c, 0.6) == Approx(4.));
  CHECK(value(*c, 1.) == Approx(4.));

  // Nothing finite: no curve
  CHECK(!curveOf({{0, ossia::value{nan}}, {10 * ms, ossia::value{inf}}}, 0, 0, 1000 * ms, opt));

  // The finite number of a vector whose other one is not
  std::vector<ValueTake::Event> v{
      {0, ossia::value{ossia::vec2f{1.f, nan}}}, {500 * ms, ossia::value{ossia::vec2f{3.f, 5.f}}}};
  const auto x = curveOf(v, 0, 0, 1000 * ms, opt);
  const auto y = curveOf(v, 1, 0, 1000 * ms, opt);
  REQUIRE(x);
  REQUIRE(y);
  CHECK(x->min == 1.);
  CHECK(x->max == 3.);
  CHECK(y->min == 5.);
  CHECK(y->max == 5.);
}

TEST_CASE("A recorded curve can be edited by its points up to the limit, past it it is sampled", "[recording][curves][sampled]")
{
  const auto curve = [](int n) {
    std::vector<ValueTake::Event> ev;
    for(int i = 0; i < n; i++)
      ev.push_back({i * ms, ossia::value{float(i % 2)}});
    CurveOptions opt;
    opt.simplify = false;
    opt.stepped = false;
    // The points of the curve: the values, and one at the end
    return curveOf(ev, 0, 0, (n - 1) * ms, opt);
  };
  const auto at = curve(int(Curve::editableSegmentsMax));
  REQUIRE(at);
  CHECK(at->segments.size() == Curve::editableSegmentsMax - 1);
  const auto past = curve(int(Curve::editableSegmentsMax) + 1);
  REQUIRE(past);
  REQUIRE(past->segments.size() == 1);
  CHECK(sampled(past->segments.front()));
  // The limit of the curve views: what can be edited by points has views
  CHECK(Curve::editableSegmentsMax == 3000);
}

TEST_CASE("The numbers of a value are the same, all at once or one by one", "[recording][curves][values]")
{
  using namespace Recording;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const std::vector<ossia::value> values{
      ossia::value{3}, ossia::value{2.5f}, ossia::value{true},
      ossia::value{ossia::vec2f{1.f, 2.f}}, ossia::value{ossia::vec3f{1.f, -2.f, 3.f}},
      ossia::value{ossia::vec4f{1.f, 2.f, 3.f, 4.f}},
      ossia::value{std::vector<ossia::value>{1, 2.5f, false}},
      ossia::value{std::vector<ossia::value>{}},
      ossia::value{std::vector<ossia::value>{1, std::string{"a"}}},
      ossia::value{std::string{"a"}}, ossia::value{ossia::impulse{}}, ossia::value{},
      ossia::value{float(nan)}, ossia::value{ossia::vec2f{float(nan), 1.f}}};
  for(std::size_t k = 0; k < values.size(); k++)
  {
    INFO("value " << k);
    const auto& v = values[k];
    const auto all = numbersOf(v);
    const auto n = numberCount(v);
    REQUIRE(bool(all) == bool(n));
    CHECK(!numberOf(v, -1));
    if(!n)
    {
      CHECK(!numberOf(v, 0));
      continue;
    }
    REQUIRE(all->size() == *n);
    for(std::size_t c = 0; c < *n; c++)
    {
      const auto one = numberOf(v, int(c));
      // One by one, only the finite ones
      if(ossia::safe_isfinite((*all)[c]))
        CHECK(one == (*all)[c]);
      else
        CHECK(!one);
    }
    CHECK(!numberOf(v, int(*n)));
  }
  CHECK(numberCount(ossia::value{ossia::vec3f{}}) == 3u);
  CHECK(numbersOf(ossia::value{ossia::vec3f{1.f, -2.f, 3.f}})
        == std::vector<double>{1., -2., 3.});
}

TEST_CASE("A long recorded curve is made without copies of its points", "[recording][curves][sampled][memory]")
{
  // Past what can be edited one by one: one sampled segment, whose samples
  // are those the recording is simplified into, not copies of them
  constexpr int n = 200000;
  std::vector<ValueTake::Event> events;
  events.reserve(n);
  for(int i = 0; i < n; i++)
    events.push_back({int64_t(i) * ms, ossia::value{float(std::sin(i * 0.001))}});
  CurveOptions o;
  o.simplify = false;
  o.stepped = false;

  AllocatedBytes bytes;
  const auto c = curveOf(events, 0, 0, int64_t(n) * ms, o);
  const std::size_t allocated = bytes.stop();

  REQUIRE(c);
  REQUIRE(c->segments.size() == 1);
  REQUIRE(sampled(c->segments.front()));
  const auto data = c->segments.front().specificSegmentData.value<Curve::PointArraySegmentData>();
  REQUIRE(data.points);
  const std::size_t samples = data.points->size();
  CHECK(samples >= std::size_t(n));
  // The values as points, and the samples they become: once each. A copy of
  // the samples would be as much again.
  const std::size_t once = samples * sizeof(std::pair<double, double>);
  INFO("allocated " << allocated << " bytes for " << samples << " samples");
  CHECK(allocated < once * 4);
  // And still the curve of the values
  CHECK(value(*c, 0.25) == Approx(std::sin(n * 0.25 * 0.001)).margin(1e-3));
}

TEST_CASE("A curve from many values or points is one buffer of samples", "[curve][sampled][memory]")
{
  constexpr std::size_t n = 200000;
  std::vector<float> values(n);
  std::vector<QPointF> points(n);
  for(std::size_t i = 0; i < n; i++)
  {
    values[i] = float(i % 100) / 100.f;
    points[i] = {double(i) / double(n - 1), values[i]};
  }
  // Some that are no number: skipped, not filtered into a copy first
  values[10] = std::numeric_limits<float>::quiet_NaN();
  points[10].setY(std::numeric_limits<double>::infinity());
  const std::size_t once = n * sizeof(std::pair<double, double>);

  {
    AllocatedBytes bytes;
    const auto segs = Curve::curveFromSamples(values);
    const std::size_t allocated = bytes.stop();
    REQUIRE(segs.size() == 1);
    const auto d = segs.front().specificSegmentData.value<Curve::PointArraySegmentData>();
    REQUIRE(d.points);
    CHECK(d.points->size() == n - 1);
    INFO("from values: allocated " << allocated);
    CHECK(allocated < once + once / 2);
  }
  {
    AllocatedBytes bytes;
    const auto segs = Curve::curveFromPoints(points);
    const std::size_t allocated = bytes.stop();
    REQUIRE(segs.size() == 1);
    const auto d = segs.front().specificSegmentData.value<Curve::PointArraySegmentData>();
    REQUIRE(d.points);
    CHECK(d.points->size() == n - 1);
    INFO("from points: allocated " << allocated);
    CHECK(allocated < once + once / 2);
  }
}

// The curves of the numbers of wide lists, as their placement makes them:
// each value read once for its count of numbers, the same curves as when it
// is read again for each number.
TEST_CASE("The curves of a wide list's numbers read each value once", "[recording][curves][perf]")
{
  constexpr int width = 1024;
  constexpr int count = 60;
  std::vector<ValueTake::Event> ev;
  for(int i = 0; i < count; i++)
  {
    std::vector<ossia::value> l(width);
    for(int c = 0; c < width; c++)
      l[c] = float((i * 7 + c) % 13);
    ev.push_back({i * 10 * ms, ossia::value{std::move(l)}});
  }
  // Values that are not all numbers, and a number that is not finite
  ev.push_back({count * 10 * ms, ossia::value{std::vector<ossia::value>{1.f, std::string{"a"}}}});
  ev.push_back({(count + 1) * 10 * ms, ossia::value{std::vector<ossia::value>(width, std::numeric_limits<float>::quiet_NaN())}});
  const int64_t end = (count + 2) * 10 * ms;
  CurveOptions opt;
  opt.simplify = false;

  const auto counts = numberCounts(ev);
  REQUIRE(counts.size() == ev.size());
  CHECK(counts.front() == std::size_t(width));
  CHECK(counts[count] == 0u);

  using clock = std::chrono::steady_clock;
  const auto t0 = clock::now();
  std::vector<std::optional<RecordedCurve>> once;
  for(int c = 0; c < width; c++)
    once.push_back(curveOf(ev, counts, c, 0, end, opt));
  const auto t1 = clock::now();
  std::vector<std::optional<RecordedCurve>> each;
  for(int c = 0; c < width; c++)
    each.push_back(curveOf(ev, c, 0, end, opt));
  const auto t2 = clock::now();

  for(int c : {0, 1, 511, width - 1})
  {
    INFO("number " << c);
    REQUIRE(once[c]);
    REQUIRE(each[c]);
    CHECK(once[c]->min == each[c]->min);
    CHECK(once[c]->max == each[c]->max);
    REQUIRE(once[c]->segments.size() == each[c]->segments.size());
    for(std::size_t k = 0; k < once[c]->segments.size(); k++)
    {
      CHECK(once[c]->segments[k].start == each[c]->segments[k].start);
      CHECK(once[c]->segments[k].end == each[c]->segments[k].end);
    }
    // Between the values 30 and 31: the value 30
    CHECK(value(*once[c], double(305 * ms) / double(end)) == Approx(double((30 * 7 + c) % 13)).margin(1e-6));
  }
  using std::chrono::duration_cast;
  using std::chrono::milliseconds;
  const auto once_ms = duration_cast<milliseconds>(t1 - t0).count();
  const auto each_ms = duration_cast<milliseconds>(t2 - t1).count();
  INFO("read once: " << once_ms << " ms, read for each number: " << each_ms << " ms");
  CHECK(once_ms * 2 < each_ms);
}
