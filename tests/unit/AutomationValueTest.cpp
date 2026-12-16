#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <State/Address.hpp>

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/TimeValue.hpp>

#include <Curve/CurveConversion.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/Linear/LinearSegment.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <catch2/catch_approx.hpp>

#include <cmath>
#include <memory>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;

namespace
{
// Mirror of Automation::RecreateOnPlay::Component::on_curveChanged_impl<float>.
std::shared_ptr<ossia::curve<double, float>>
make_execution_curve(const Automation::ProcessModel& proc)
{
  const double min = proc.min();
  const double max = proc.max();

  auto scale_x = [](double val) -> double { return val; };
  auto scale_y = [=](double val) -> float { return val * (max - min) + min; };

  auto segt_data = proc.curve().sortedSegments();
  REQUIRE(!segt_data.empty());
  return Engine::score_to_ossia::curve<double, float>(scale_x, scale_y, segt_data, {});
}
}

TEST_CASE("Automation default curve scales into [min,max]", "[automation][values]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    Automation::ProcessModel proc{
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};

    // Fresh automation: a single default (power, linear-gamma) segment 0 -> 1.
    REQUIRE(proc.curve().segments().size() == 1);
    CHECK(proc.min() == 0.);
    CHECK(proc.max() == 1.);

    proc.setMin(2.);
    proc.setMax(6.);
    CHECK(proc.min() == 2.);
    CHECK(proc.max() == 6.);

    auto curve = make_execution_curve(proc);
    // out(t) = t * (6 - 2) + 2
    CHECK(curve->value_at(0.) == Approx(2.f).margin(1e-6));
    CHECK(curve->value_at(0.25) == Approx(3.f).margin(1e-6));
    CHECK(curve->value_at(0.5) == Approx(4.f).margin(1e-6));
    CHECK(curve->value_at(0.75) == Approx(5.f).margin(1e-6));
    CHECK(curve->value_at(1.) == Approx(6.f).margin(1e-6));

    // Inverted domain: min > max still follows the same affine formula.
    proc.setMin(10.);
    proc.setMax(0.);
    auto inv = make_execution_curve(proc);
    CHECK(inv->value_at(0.25) == Approx(7.5f).margin(1e-6));
  });
}

TEST_CASE("Automation multi-segment curve evaluates piecewise and clamps", "[automation][values]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    Automation::ProcessModel proc{
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setMin(0.);
    proc.setMax(10.);

    // Triangle: 0 -> 1 on [0, 0.5], 1 -> 0 on [0.5, 1].
    auto& cm = proc.curve();
    cm.clear();
    auto up = new Curve::LinearSegment{Id<Curve::SegmentModel>{1}, &cm};
    up->setStart({0., 0.});
    up->setEnd({0.5, 1.});
    auto down = new Curve::LinearSegment{Id<Curve::SegmentModel>{2}, &cm};
    down->setStart({0.5, 1.});
    down->setEnd({1., 0.});
    cm.addSegment(up);
    cm.addSegment(down);

    auto curve = make_execution_curve(proc);
    CHECK(curve->value_at(0.) == Approx(0.f).margin(1e-6));
    CHECK(curve->value_at(0.25) == Approx(5.f).margin(1e-6));
    CHECK(curve->value_at(0.5) == Approx(10.f).margin(1e-6));
    CHECK(curve->value_at(0.75) == Approx(5.f).margin(1e-6));
    CHECK(curve->value_at(1.) == Approx(0.f).margin(1e-6));

    // Out-of-domain t clamps to the curve boundary values.
    CHECK(curve->value_at(-0.5) == Approx(0.f).margin(1e-6));  // y0
    CHECK(curve->value_at(1.5) == Approx(0.f).margin(1e-6));   // last point
    CHECK(curve->value_at(0.5000001) == Approx(10.f).margin(1e-4));

    // Power curve: gamma 2 on [0,1] with domain [0, 8] => out(t) = 8 t^2.
    cm.clear();
    auto pw = new Curve::PowerSegment{Id<Curve::SegmentModel>{3}, &cm};
    pw->setStart({0., 0.});
    pw->setEnd({1., 1.});
    pw->gamma = 2.;
    cm.addSegment(pw);
    proc.setMax(8.);

    auto pcurve = make_execution_curve(proc);
    CHECK(pcurve->value_at(0.5) == Approx(2.f).margin(1e-6));
    CHECK(pcurve->value_at(0.25) == Approx(0.5f).margin(1e-6));
    CHECK(pcurve->value_at(1.) == Approx(8.f).margin(1e-6));

    // Empty curve: execution has no behavior to build (guarded upstream).
    cm.clear();
    CHECK(proc.curve().sortedSegments().empty());
  });
}

TEST_CASE("Automation serialization round-trips values, domain and address", "[automation][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    Automation::ProcessModel proc{
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setMin(-1.);
    proc.setMax(1.);
    proc.setTween(true);

    auto addr = State::Address::fromString("dev:/out");
    REQUIRE(addr);
    proc.setAddress(State::AddressAccessor{*addr});

    auto& cm = proc.curve();
    cm.clear();
    auto pw = new Curve::PowerSegment{Id<Curve::SegmentModel>{1}, &cm};
    pw->setStart({0., 0.});
    pw->setEnd({1., 1.});
    pw->gamma = 2.;
    cm.addSegment(pw);

    auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
    const Process::ProcessModel& as_base = proc;

    const auto check_clone = [&](Process::ProcessModel* clone) {
      REQUIRE(clone);
      auto autom = dynamic_cast<Automation::ProcessModel*>(clone);
      REQUIRE(autom);

      CHECK(autom->min() == Approx(-1.).margin(1e-9));
      CHECK(autom->max() == Approx(1.).margin(1e-9));
      CHECK(autom->tween() == true);
      CHECK(autom->address() == State::AddressAccessor{*addr});

      // out(t) = 2 t^2 - 1 must survive the round-trip.
      auto curve = make_execution_curve(*autom);
      CHECK(curve->value_at(0.) == Approx(-1.f).margin(1e-6));
      CHECK(curve->value_at(0.5) == Approx(-0.5f).margin(1e-6));
      CHECK(curve->value_at(1.) == Approx(1.f).margin(1e-6));
    };

    // DataStream
    {
      const QByteArray bytes = score::marshall<DataStream>(as_base);
      auto clone = deserialize_interface(
          pl, DataStream::Deserializer{bytes}, doc->context(), owner);
      check_clone(clone);
      const Process::ProcessModel& clone_base = *clone;
      CHECK(score::marshall<DataStream>(clone_base) == bytes);
      delete clone;
    }

    // JSON
    {
      JSONReader reader;
      reader.readFrom(as_base);
      const rapidjson::Document jdoc = toValue(reader);
      JSONWriter writer{jdoc};
      auto clone = deserialize_interface(pl, writer, doc->context(), owner);
      check_clone(clone);

      JSONReader reader2;
      reader2.readFrom(static_cast<const Process::ProcessModel&>(*clone));
      CHECK(reader2.toByteArray() == reader.toByteArray());
      delete clone;
    }
  });
}

// A curve whose first segment does not start at t = 0. CurveConversion only
// carried the first segment's start point over to the ossia curve when it sat
// exactly at 0, so anything before that segment fell back to y0 = 0 and the
// segment itself was stretched back to the origin: the first segment was, in
// effect, thrown away.
TEST_CASE("Automation curve starting after zero holds its first value", "[automation][values]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    Automation::ProcessModel proc{
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setMin(0.);
    proc.setMax(1.);

    // Nothing until t = 0.25, then 0.5 -> 1 over [0.25, 0.75].
    auto& cm = proc.curve();
    cm.clear();
    auto seg = new Curve::LinearSegment{Id<Curve::SegmentModel>{1}, &cm};
    seg->setStart({0.25, 0.5});
    seg->setEnd({0.75, 1.});
    cm.addSegment(seg);

    auto curve = make_execution_curve(proc);

    // Before the segment: its start value, held.
    CHECK(curve->value_at(0.) == Approx(0.5f).margin(1e-6));
    CHECK(curve->value_at(0.2) == Approx(0.5f).margin(1e-6));

    // Inside it: interpolated across its own span, not stretched to the origin.
    CHECK(curve->value_at(0.25) == Approx(0.5f).margin(1e-6));
    CHECK(curve->value_at(0.5) == Approx(0.75f).margin(1e-6));
    CHECK(curve->value_at(0.75) == Approx(1.f).margin(1e-6));

    // After it: the last value, held.
    CHECK(curve->value_at(1.) == Approx(1.f).margin(1e-6));
  });
}

// The same for a curve with several segments, where only the first is offset.
TEST_CASE("Automation curve offset from zero keeps every later segment", "[automation][values]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    Automation::ProcessModel proc{
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setMin(0.);
    proc.setMax(1.);

    auto& cm = proc.curve();
    cm.clear();
    auto a = new Curve::LinearSegment{Id<Curve::SegmentModel>{1}, &cm};
    a->setStart({0.2, 1.});
    a->setEnd({0.6, 0.});
    auto b = new Curve::LinearSegment{Id<Curve::SegmentModel>{2}, &cm};
    b->setStart({0.6, 0.});
    b->setEnd({1., 1.});
    cm.addSegment(a);
    cm.addSegment(b);

    auto curve = make_execution_curve(proc);
    CHECK(curve->value_at(0.) == Approx(1.f).margin(1e-6));
    CHECK(curve->value_at(0.4) == Approx(0.5f).margin(1e-6));
    CHECK(curve->value_at(0.6) == Approx(0.f).margin(1e-6));
    CHECK(curve->value_at(0.8) == Approx(0.5f).margin(1e-6));
    CHECK(curve->value_at(1.) == Approx(1.f).margin(1e-6));
  });
}

namespace
{
//! An automation of [0, 1] with the curve given, as the segments' ends
struct JumpCurve
{
  std::unique_ptr<Automation::ProcessModel> proc;
  explicit JumpCurve(score::Document& doc, std::vector<std::pair<QPointF, QPointF>> segs)
  {
    QObject* owner = new QObject{&doc.model()};
    proc = std::make_unique<Automation::ProcessModel>(
        TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner);
    proc->setMin(0.);
    proc->setMax(1.);
    auto& cm = proc->curve();
    cm.clear();
    int id = 1;
    for(auto& [a, b] : segs)
    {
      auto seg = new Curve::LinearSegment{Id<Curve::SegmentModel>{id++}, &cm};
      seg->setStart(a);
      seg->setEnd(b);
      cm.addSegment(seg);
    }
  }
};

double after(double x)
{
  return std::nextafter(x, 2.);
}
}

TEST_CASE("A vertical segment is a jump in playback, just after where it is", "[automation][values][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // Up to 0.2 at 0.5, up to 0.8 there, then to 1
    JumpCurve c{*doc, {{{0., 0.}, {0.5, 0.2}}, {{0.5, 0.2}, {0.5, 0.8}}, {{0.5, 0.8}, {1., 1.}}}};
    auto curve = make_execution_curve(*c.proc);
    CHECK(curve->value_at(0.25) == Approx(0.1f).margin(1e-6));
    // At it, the value before; one step after, the value after
    CHECK(curve->value_at(0.5) == Approx(0.2f).margin(1e-6));
    CHECK(curve->value_at(after(0.5)) == Approx(0.8f).margin(1e-5));
    // And on from there, as drawn
    CHECK(curve->value_at(0.6) == Approx(0.84f).margin(1e-5));
    CHECK(curve->value_at(0.75) == Approx(0.9f).margin(1e-5));
    CHECK(curve->value_at(1.) == Approx(1.f).margin(1e-6));
  });
}

TEST_CASE("Jumps one after the other at the same place are each a step later", "[automation][values][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    JumpCurve c{*doc, {{{0., 0.}, {0.5, 0.2}},
                       {{0.5, 0.2}, {0.5, 0.8}},
                       {{0.5, 0.8}, {0.5, 0.4}},
                       {{0.5, 0.4}, {1., 0.4}}}};
    auto curve = make_execution_curve(*c.proc);
    CHECK(curve->value_at(0.5) == Approx(0.2f).margin(1e-6));
    CHECK(curve->value_at(after(0.5)) == Approx(0.8f).margin(1e-5));
    CHECK(curve->value_at(after(after(0.5))) == Approx(0.4f).margin(1e-5));
    CHECK(curve->value_at(0.6) == Approx(0.4f).margin(1e-6));
    CHECK(curve->value_at(0.9) == Approx(0.4f).margin(1e-6));
  });
}

TEST_CASE("A curve that starts with a jump starts from the value it jumps from", "[automation][values][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    JumpCurve c{*doc, {{{0.2, 0.1}, {0.2, 0.9}}, {{0.2, 0.9}, {1., 0.5}}}};
    auto curve = make_execution_curve(*c.proc);
    CHECK(curve->value_at(0.) == Approx(0.1f).margin(1e-6));
    CHECK(curve->value_at(0.2) == Approx(0.1f).margin(1e-6));
    CHECK(curve->value_at(after(0.2)) == Approx(0.9f).margin(1e-5));
    CHECK(curve->value_at(0.6) == Approx(0.7f).margin(1e-5));
  });
}

TEST_CASE("In a hole of a curve, playback holds the last value", "[automation][values][hole]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // Up to 0.3 at 0.3, nothing until 0.7, from 0.9 there to 1
    JumpCurve c{*doc, {{{0., 0.}, {0.3, 0.3}}, {{0.7, 0.9}, {1., 1.}}}};
    auto curve = make_execution_curve(*c.proc);
    CHECK(curve->value_at(0.15) == Approx(0.15f).margin(1e-6));
    CHECK(curve->value_at(0.3) == Approx(0.3f).margin(1e-6));
    CHECK(curve->value_at(0.5) == Approx(0.3f).margin(1e-6));
    CHECK(curve->value_at(0.7) == Approx(0.3f).margin(1e-6));
    CHECK(curve->value_at(after(0.7)) == Approx(0.9f).margin(1e-5));
    CHECK(curve->value_at(0.85) == Approx(0.95f).margin(1e-5));
    CHECK(curve->value_at(1.) == Approx(1.f).margin(1e-6));
  });
}

TEST_CASE("On an integer time, a jump is one unit later", "[automation][values][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    JumpCurve c{*doc, {{{0., 0.}, {0.5, 0.2}}, {{0.5, 0.2}, {0.5, 0.8}}, {{0.5, 0.8}, {1., 0.8}}}};
    // As a tempo curve is: dates in flicks, values as they are
    auto curve = Engine::score_to_ossia::curve<int64_t, double>(
        [](double x) { return int64_t(x * 1000000.); }, [](double y) { return y; },
        c.proc->curve().sortedSegments(), {});
    CHECK(curve->value_at(500000) == Approx(0.2).margin(1e-9));
    CHECK(curve->value_at(500001) == Approx(0.8).margin(1e-9));
    CHECK(curve->value_at(700000) == Approx(0.8).margin(1e-9));
  });
}

TEST_CASE("A continuous curve has no jump where its scaled values differ by rounding", "[automation][values][jump]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    JumpCurve c{*doc, {{{0., 0.}, {0.3, 0.7}}, {{0.3, 0.7}, {0.6, 0.2}}, {{0.6, 0.2}, {1., 0.9}}}};
    // The same model value (y, or x) scaled in two places of the conversion, a step
    // apart: as -ffast-math may round two inlined evaluations differently
    int calls = 0, xcalls = 0;
    auto scale_x = [&](double x) { return xcalls++ % 2 ? std::nextafter(x, 2.) : x; };
    auto scale_y = [&](double y) -> float {
      const float v = float(y * 10.);
      return calls++ % 2 ? std::nextafter(v, 100.f) : v;
    };
    auto curve = Engine::score_to_ossia::curve<double, float>(
        scale_x, scale_y, c.proc->curve().sortedSegments(), {});
    // A point at the end of each segment, none for a jump or a hole
    CHECK(curve->get_points().size() == 3);
    CHECK(curve->value_at(0.15) == Approx(3.5f).margin(1e-4));
    CHECK(curve->value_at(0.45) == Approx(4.5f).margin(1e-4));
    CHECK(curve->value_at(0.8) == Approx(5.5f).margin(1e-4));
  });
}
