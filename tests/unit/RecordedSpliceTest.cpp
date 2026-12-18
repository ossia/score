// Values recorded into an automation (Recording::spliceCurve): a run of more
// values than can be edited one by one becomes one sampled segment, as a long
// take placed in a new automation does, between the parts of the curve it
// leaves as they were.

#include <Recording/Takes/RecordedCurves.hpp>

#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/CurveConversion.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/Linear/LinearSegment.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <QApplication>

#include <ossia/math/safe_math.hpp>
#include <QElapsedTimer>

#include <cmath>
#include <memory>
#include <random>
#include <tuple>

#include <ossia/detail/flicks.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

using Catch::Approx;

namespace
{
bool sampled(const Curve::SegmentData& s)
{
  return s.type == Metadata<ConcreteKey_k, Curve::PointArraySegment>::get();
}

//! The value of the spliced curve at x, in the automation's units
double valueAt(const Recording::RecordedCurve& c, double x)
{
  for(const auto& s : c.segments)
    if(x >= s.start.x() && x <= s.end.x())
    {
      double y{};
      if(sampled(s))
      {
        Curve::PointArraySegment seg{s, nullptr};
        y = seg.valueAt(x);
      }
      else if(s.end.x() == s.start.x())
        y = s.end.y();
      else
        y = s.start.y()
            + (x - s.start.x()) / (s.end.x() - s.start.x()) * (s.end.y() - s.start.y());
      return c.min + y * (c.max - c.min);
    }
  return std::numeric_limits<double>::quiet_NaN();
}
}

namespace
{
//! An automation of a new document, with this curve, from min to max
struct Autom
{
  score::Document* doc{};
  Automation::ProcessModel* autom{};
  Autom(const score::GUIApplicationContext& ctx, std::vector<Curve::SegmentData> segs,
        double min = 0., double max = 1.)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    autom = &m.createProcessInNewSlot<Automation::ProcessModel>(box, QString{});
    m.commit();
    autom->setMin(min);
    autom->setMax(max);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Curve::UpdateCurve{autom->curve(), std::move(segs)});
    QApplication::processEvents();
  }
  int64_t dur() const { return autom->duration().impl; }
  //! The automation's own value at x, from its curve
  double at(double x) const
  {
    for(auto* seg : autom->curve().sortedSegments())
      if(x >= seg->start().x() && x <= seg->end().x())
        return autom->min() + seg->valueAt(x) * (autom->max() - autom->min());
    return std::numeric_limits<double>::quiet_NaN();
  }
};

Curve::SegmentData linearSeg(int id, QPointF a, QPointF b)
{
  Curve::SegmentData d;
  d.id = Id<Curve::SegmentModel>{id};
  d.start = a;
  d.end = b;
  d.type = Metadata<ConcreteKey_k, Curve::LinearSegment>::get();
  d.specificSegmentData = QVariant::fromValue(Curve::LinearSegmentData{});
  return d;
}

//! Chained in order, ids and links set
std::vector<Curve::SegmentData> chain(std::vector<Curve::SegmentData> segs)
{
  for(std::size_t i = 0; i < segs.size(); i++)
  {
    segs[i].id = Id<Curve::SegmentModel>{int(100 + i)};
    segs[i].previous = i > 0 ? OptionalId<Curve::SegmentModel>{Id<Curve::SegmentModel>{int(99 + i)}}
                             : OptionalId<Curve::SegmentModel>{};
    segs[i].following = i + 1 < segs.size()
                            ? OptionalId<Curve::SegmentModel>{Id<Curve::SegmentModel>{int(101 + i)}}
                            : OptionalId<Curve::SegmentModel>{};
  }
  return segs;
}

//! A sampled segment over [x0, x1] through f, n samples
Curve::SegmentData sampledSeg(double x0, double x1, int n, auto f)
{
  std::vector<QPointF> pts;
  for(int i = 0; i < n; i++)
  {
    const double x = x0 + (x1 - x0) * i / double(n - 1);
    pts.emplace_back(x, f(x));
  }
  auto segs = Curve::curveFromPoints(pts, 10);
  REQUIRE(segs.size() == 1);
  return segs.front();
}

//! The segments follow each other, from 0 to 1, each from where the one
//! before ends
void checkChain(const Recording::RecordedCurve& c)
{
  REQUIRE(!c.segments.empty());
  CHECK(c.segments.front().start.x() == Catch::Approx(0.));
  CHECK(c.segments.back().end.x() == Catch::Approx(1.));
  for(std::size_t i = 0; i < c.segments.size(); i++)
  {
    INFO("segment " << i);
    const auto& s = c.segments[i];
    CHECK(s.start.x() >= 0.);
    CHECK(s.end.x() <= 1.);
    CHECK(s.end.x() >= s.start.x());
    if(i + 1 < c.segments.size())
    {
      CHECK(s.end.x() == c.segments[i + 1].start.x());
      CHECK(s.end.y() == Catch::Approx(c.segments[i + 1].start.y()).margin(1e-9));
    }
  }
}
}

TEST_CASE("A long run recorded into an automation is one sampled segment", "[recording][curves][sampled]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    Automation::ProcessModel* autom{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      autom = &m.createProcessInNewSlot<Automation::ProcessModel>(box, QString{});
      m.commit();
    }
    // A ramp from 0 to 1 over the box
    autom->setMin(0.);
    autom->setMax(1.);
    {
      Curve::SegmentData d;
      d.id = Id<Curve::SegmentModel>{1};
      d.start = {0., 0.};
      d.end = {1., 1.};
      d.type = Metadata<ConcreteKey_k, Curve::LinearSegment>::get();
      d.specificSegmentData = QVariant::fromValue(Curve::LinearSegmentData{});
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Curve::UpdateCurve{autom->curve(), {d}});
    }
    QApplication::processEvents();

    const int64_t dur = autom->duration().impl;
    REQUIRE(dur > 0);
    // 25000 values from 20% to 60% of the box, a square wave of 0.25 and 0.75
    std::vector<Recording::ValueTake::Event> ev;
    const int n = 25000;
    for(int i = 0; i < n; i++)
    {
      const int64_t date = int64_t(dur * (0.2 + 0.4 * i / double(n)));
      ev.push_back({date, ossia::value{(i / 50) % 2 ? 0.75f : 0.25f}});
    }
    Recording::CurveOptions opt;
    opt.simplify = false;
    opt.stepped = true;
    const auto c = Recording::spliceCurve(
        *autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.6), opt);
    REQUIRE(c);
    int samplesSegments = 0;
    for(const auto& s : c->segments)
      samplesSegments += sampled(s);
    CHECK(samplesSegments == 1);
    // A handful of segments, not one per value
    CHECK(c->segments.size() < 20);

    // The ramp before and after, the values in between
    CHECK(valueAt(*c, 0.1) == Approx(0.1).margin(1e-6));
    CHECK(valueAt(*c, 0.8) == Approx(0.8).margin(1e-6));
    for(int i : {0, 49, 50, 12345, 24999})
    {
      INFO("value " << i);
      const double x = 0.2 + 0.4 * i / double(n);
      CHECK(valueAt(*c, x + 1e-9) == Approx((i / 50) % 2 ? 0.75 : 0.25).margin(1e-6));
    }

    // A short run stays segments that can be edited
    ev.resize(100);
    const auto s = Recording::spliceCurve(
        *autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.6), opt);
    REQUIRE(s);
    for(const auto& seg : s->segments)
      CHECK(!sampled(seg));
  });
}

TEST_CASE("Recording into a sampled curve keeps its samples outside of what was recorded", "[recording][curves][sampled]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // A detailed sampled curve: 20000 samples of a fast wave
    const auto f = [](double x) { return 0.5 + 0.4 * std::sin(x * 300.); };
    Autom a{ctx, chain({sampledSeg(0., 1., 20000, f)})};
    const int64_t dur = a.dur();
    std::vector<Recording::ValueTake::Event> ev;
    for(int i = 0; i < 100; i++)
      ev.push_back({int64_t(dur * (0.45 + 0.1 * i / 100.)), ossia::value{0.5f}});
    Recording::CurveOptions opt;
    opt.simplify = false;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.45), int64_t(dur * 0.55), opt);
    REQUIRE(c);
    checkChain(*c);
    // Where nothing was recorded: the wave, sample for sample
    for(int i = 0; i < 400; i++)
    {
      double x = i / 400.;
      if(x > 0.449 && x < 0.551)
        continue;
      x += 0.0013;
      INFO("x " << x);
      CHECK(valueAt(*c, x) == Catch::Approx(a.at(x)).margin(1e-4));
    }
    // What was recorded, there
    CHECK(valueAt(*c, 0.5) == Catch::Approx(0.5).margin(1e-6));
  });
}

TEST_CASE("A sampled segment that recording does not reach keeps its values when the range grows", "[recording][curves][sampled]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto f = [](double x) { return 0.25 + 0.1 * std::sin(x * 40.); };
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {0.2, f(0.2)}),
                         sampledSeg(0.2, 0.5, 4000, f),
                         linearSeg(2, {0.5, f(0.5)}, {1., 0.5})})};
    const int64_t dur = a.dur();
    // A value of 2, out of the automation's range of 0 to 1, from 70% to 80%
    std::vector<Recording::ValueTake::Event> ev;
    for(int i = 0; i < 20; i++)
      ev.push_back({int64_t(dur * (0.7 + 0.1 * i / 20.)), ossia::value{2.f}});
    Recording::CurveOptions opt;
    opt.simplify = false;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.7), int64_t(dur * 0.8), opt);
    REQUIRE(c);
    CHECK(c->min == 0.);
    CHECK(c->max == 2.);
    checkChain(*c);
    // The sampled part plays what it played
    for(double x : {0.21, 0.25, 0.3, 0.37, 0.42, 0.49})
    {
      INFO("x " << x);
      CHECK(valueAt(*c, x) == Catch::Approx(f(x)).margin(1e-4));
    }
    CHECK(valueAt(*c, 0.75) == Catch::Approx(2.));
  });
}

TEST_CASE("A long run recorded from the first moment of its span follows the curve before it", "[recording][curves][sampled]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {1., 1.})})};
    const int64_t dur = a.dur();
    // 5000 values, the first one exactly where the span starts, the last one
    // where it ends
    std::vector<Recording::ValueTake::Event> ev;
    const int n = 5000;
    for(int i = 0; i < n; i++)
      ev.push_back({int64_t(dur * (0.2 + 0.4 * i / double(n - 1))),
                    ossia::value{float(0.9 - 0.5 * i / double(n))}});
    for(bool stepped : {true, false})
    {
      INFO("stepped " << stepped);
      Recording::CurveOptions opt;
      opt.simplify = false;
      opt.stepped = stepped;
      const auto c = Recording::spliceCurve(
          *a.autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.6), opt);
      REQUIRE(c);
      checkChain(*c);
      int sampled = 0;
      for(auto& s : c->segments)
        sampled += s.type == Metadata<ConcreteKey_k, Curve::PointArraySegment>::get();
      CHECK(sampled == 1);
      // The ramp up to the span, the values from it
      CHECK(valueAt(*c, 0.1) == Catch::Approx(0.1).margin(1e-6));
      CHECK(valueAt(*c, std::nextafter(0.2, 1.)) == Catch::Approx(0.9).margin(1e-3));
      CHECK(valueAt(*c, 0.8) == Catch::Approx(0.8).margin(1e-6));

      // It is a curve the automation takes
      auto& model = a.autom->curve();
      CommandDispatcher<>{a.doc->context().commandStack}.submit(
          new Curve::UpdateCurve{const_cast<Curve::Model&>(model), c->segments});
      QApplication::processEvents();
      CHECK(model.segments().size() == c->segments.size());
      a.doc->commandStack().undo();
      QApplication::processEvents();
    }
  });
}

TEST_CASE("Values of one tick dated out of order are recorded in the order of their dates", "[recording][curves]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {1., 0.})})};
    const int64_t dur = a.dur();
    std::vector<Recording::ValueTake::Event> ev{
        {int64_t(dur * 0.30), ossia::value{0.3f}},
        {int64_t(dur * 0.22), ossia::value{0.2f}},
        {int64_t(dur * 0.40), ossia::value{0.4f}}};
    Recording::CurveOptions opt;
    opt.simplify = false;
    opt.stepped = true;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.5), opt);
    REQUIRE(c);
    checkChain(*c);
    CHECK(valueAt(*c, 0.25) == Catch::Approx(0.2));
    CHECK(valueAt(*c, 0.35) == Catch::Approx(0.3));
    CHECK(valueAt(*c, 0.45) == Catch::Approx(0.4));

    // The spans touched, whatever the order
    const auto spans = Recording::touchedSpans(ev, 0, dur, dur / 100);
    REQUIRE(spans.size() == 3);
    CHECK(spans[0].first == int64_t(dur * 0.22));
    CHECK(spans[2].first == int64_t(dur * 0.40));
  });
}

TEST_CASE("Values that are not finite are no points of the curve recorded into", "[recording][curves]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {1., 1.})})};
    const int64_t dur = a.dur();
    std::vector<Recording::ValueTake::Event> ev{
        {int64_t(dur * 0.20), ossia::value{std::numeric_limits<float>::infinity()}},
        {int64_t(dur * 0.25), ossia::value{0.5f}},
        {int64_t(dur * 0.30), ossia::value{std::numeric_limits<float>::quiet_NaN()}},
        {int64_t(dur * 0.35), ossia::value{ossia::vec2f{0.6f, std::numeric_limits<float>::quiet_NaN()}}}};
    Recording::CurveOptions opt;
    opt.simplify = false;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.4), opt);
    REQUIRE(c);
    CHECK(ossia::safe_isfinite(c->min));
    CHECK(ossia::safe_isfinite(c->max));
    CHECK(c->min == 0.);
    CHECK(c->max == 1.);
    CHECK(valueAt(*c, 0.27) == Catch::Approx(0.5));
    CHECK(valueAt(*c, 0.37) == Catch::Approx(0.6));
    for(auto& s : c->segments)
    {
      CHECK(ossia::safe_isfinite(s.start.y()));
      CHECK(ossia::safe_isfinite(s.end.y()));
    }
  });
}

TEST_CASE("A long run recorded into an automation is spliced in time proportional to it", "[recording][curves][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {1., 1.})})};
    const int64_t dur = a.dur();
    // A run longer than anything is turned to a sampled segment: segments
    // that can be edited, each made once
    std::vector<Recording::ValueTake::Event> ev;
    const int n = 100000;
    ev.reserve(n);
    for(int i = 0; i < n; i++)
      ev.push_back({int64_t(dur * (0.1 + 0.8 * i / double(n))), ossia::value{float(i % 7) / 7.f}});
    Recording::CurveOptions opt;
    opt.simplify = false;
    opt.stepped = false;
    opt.editableMax = 10'000'000;
    QElapsedTimer t;
    t.start();
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.1), int64_t(dur * 0.9), opt);
    const auto ms = t.elapsed();
    REQUIRE(c);
    WARN("spliced in " << ms << " ms");
    CHECK(c->segments.size() > std::size_t(n));
    // A pass over the run for each of its values took seconds
    CHECK(ms < 1000);
  });
}

TEST_CASE("Values recorded into an automation play back as they are drawn, back to the curve where they end", "[recording][curves][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {1., 1.})})};
    const int64_t dur = a.dur();
    std::vector<Recording::ValueTake::Event> ev;
    for(int i = 0; i < 40; i++)
      ev.push_back({int64_t(dur * (0.2 + 0.4 * i / 40.)), ossia::value{0.75f}});
    Recording::CurveOptions opt;
    opt.simplify = false;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.2), int64_t(dur * 0.6), opt);
    REQUIRE(c);
    a.autom->setMin(c->min);
    a.autom->setMax(c->max);
    CommandDispatcher<>{a.doc->context().commandStack}.submit(
        new Curve::UpdateCurve{a.autom->curve(), c->segments});
    QApplication::processEvents();

    // What the automation plays: as its executor is made
    const double lo = a.autom->min(), hi = a.autom->max();
    auto played = Engine::score_to_ossia::curve<double, float>(
        [](double x) { return x; }, [=](double y) -> float { return lo + y * (hi - lo); },
        a.autom->curve().sortedSegments(), {});
    CHECK(played->value_at(0.1) == Catch::Approx(0.1f).margin(1e-5));
    CHECK(played->value_at(0.4) == Catch::Approx(0.75f).margin(1e-5));
    // Back to the ramp where the recording ends, not from 0.75 towards it
    CHECK(played->value_at(0.605) == Catch::Approx(0.605f).margin(2e-3));
    CHECK(played->value_at(0.61) == Catch::Approx(0.61f).margin(2e-3));
    CHECK(played->value_at(0.8) == Catch::Approx(0.8f).margin(1e-5));
  });
}

namespace
{
//! What an automation with the curve of `c` plays, as its executor is made
auto playedCurve(const score::GUIApplicationContext& ctx, const Recording::RecordedCurve& c)
{
  auto a = std::make_unique<Autom>(ctx, c.segments, c.min, c.max);
  const double lo = a->autom->min(), hi = a->autom->max();
  auto played = Engine::score_to_ossia::curve<double, float>(
      [](double x) { return x; }, [=](double y) -> float { return lo + y * (hi - lo); },
      a->autom->curve().sortedSegments(), {});
  return std::make_pair(std::move(a), std::move(played));
}
}

// A new automation of recorded values (Recording::curveOf), editable or
// sampled: each value from its date on, the one before up to the sample
// before, whatever order they came in.
TEST_CASE("A recorded automation plays each value from its date, in the order of the dates", "[recording][curves][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // 10 s at 48 kHz: a sample
    const int64_t end = 10 * ossia::flicks_per_second<int64_t>;
    const double sample = 1. / (10. * 48000.);
    for(std::size_t editable : {std::size_t(Curve::editableSegmentsMax), std::size_t(2)})
    {
      INFO("editable segments up to " << editable);
      Recording::CurveOptions opt;
      opt.simplify = false;
      opt.stepped = true;
      opt.editableMax = editable;

      // Dated out of order: 8 at 8 s came before 2 at 2 s, then 5 at 5 s
      std::vector<Recording::ValueTake::Event> ev{
          {8 * end / 10, ossia::value{8.f}},
          {2 * end / 10, ossia::value{2.f}},
          {5 * end / 10, ossia::value{5.f}}};
      const auto c = Recording::curveOf(ev, 0, 0, end, opt);
      REQUIRE(c);
      REQUIRE(!c->segments.empty());
      CHECK((editable == 2) == sampled(c->segments.front()));
      auto [a, played] = playedCurve(ctx, *c);
      // The first value from the start, the last to the end
      CHECK(played->value_at(0.) == Approx(2.f));
      CHECK(played->value_at(0.35) == Approx(2.f));
      CHECK(played->value_at(0.65) == Approx(5.f));
      CHECK(played->value_at(0.95) == Approx(8.f));
      CHECK(played->value_at(1.) == Approx(8.f));
      // At the sample before a value, on it and after it
      for(auto [x, before, v] : {std::tuple{0.5, 2.f, 5.f}, std::tuple{0.8, 5.f, 8.f}})
      {
        INFO("at " << x);
        CHECK(played->value_at(x - sample) == Approx(before));
        CHECK(played->value_at(x) == Approx(v));
        CHECK(played->value_at(x + sample) == Approx(v));
      }
    }
  });
}

TEST_CASE("A flat sampled segment keeps its value when recording grows the range", "[recording][curves][sampled]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // An automation of a single value, 0.5: its samples are anything in 0 to 1
    const auto f = [](double x) { return 0.5 + 0.4 * std::sin(x * 40.); };
    Autom a{ctx, chain({linearSeg(0, {0., 0.}, {0.2, f(0.2)}),
                         sampledSeg(0.2, 0.5, 4000, f),
                         linearSeg(2, {0.5, f(0.5)}, {1., 0.5})})};
    a.autom->setMin(0.5);
    a.autom->setMax(0.5);
    const int64_t dur = a.dur();
    std::vector<Recording::ValueTake::Event> ev;
    for(int i = 0; i < 20; i++)
      ev.push_back({int64_t(dur * (0.7 + 0.1 * i / 20.)), ossia::value{2.f}});
    Recording::CurveOptions opt;
    opt.simplify = false;
    const auto c = Recording::spliceCurve(
        *a.autom, ev, 0, int64_t(dur * 0.7), int64_t(dur * 0.8), opt);
    REQUIRE(c);
    checkChain(*c);
    REQUIRE(c->max == 2.);
    for(double x : {0.1, 0.21, 0.25, 0.3, 0.37, 0.42, 0.49, 0.6})
    {
      INFO("x " << x);
      CHECK(valueAt(*c, x) == Catch::Approx(0.5).margin(1e-4));
    }
    CHECK(valueAt(*c, 0.75) == Catch::Approx(2.));
  });
}
