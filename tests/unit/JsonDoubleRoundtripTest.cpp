#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/json.hpp>

#include <bit>
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

namespace
{
// Doubles whose shortest text rapidjson's default (fast) number parsing reads
// back one ULP off.
constexpr double tricky[] = {
    0.90326896642837828,  0.094068311762837128, 0.37288769945618483,
    0.046803017420987636, 0.14931846620549621,  0.10004696366823411,
    0.12251809126846773,  0.43451778898937027,
};

double reparse_default(double v)
{
  rapidjson::StringBuffer buf;
  ossia::json_writer w{buf};
  w.Double(v);
  rapidjson::Document doc;
  doc.Parse(buf.GetString(), buf.GetSize());
  return doc.GetDouble();
}

std::uint64_t bits(double v)
{
  return std::bit_cast<std::uint64_t>(v);
}

Automation::ProcessModel* first_automation(score::Document& doc)
{
  for(auto& proc : score::test::base_interval(doc).processes)
    if(auto a = qobject_cast<Automation::ProcessModel*>(&proc))
      return a;
  return nullptr;
}
}

TEST_CASE(
    "Doubles in a .score document reload bit-exactly", "[serialization][json]")
{
  // The values must be ones the default parse gets wrong, otherwise the test
  // proves nothing.
  for(double v : tricky)
    REQUIRE(bits(reparse_default(v)) != bits(v));

  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto proc = score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    auto autom = qobject_cast<Automation::ProcessModel*>(proc);
    REQUIRE(autom);

    autom->setMin(tricky[0]);
    autom->setMax(tricky[1]);

    auto& cm = autom->curve();
    cm.clear();
    auto a = new Curve::PowerSegment{Id<Curve::SegmentModel>{1}, &cm};
    a->setStart({0., tricky[2]});
    a->setEnd({tricky[3], tricky[4]});
    a->gamma = tricky[5];
    auto b = new Curve::PowerSegment{Id<Curve::SegmentModel>{2}, &cm};
    b->setStart({tricky[3], tricky[4]});
    b->setEnd({1., tricky[6]});
    b->gamma = tricky[7];
    cm.addSegment(a);
    cm.addSegment(b);

    const auto before = Curve::orderedSegments(cm);
    REQUIRE(before.size() == 2);

    auto reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    auto r = first_automation(*reloaded);
    REQUIRE(r);

    CHECK(bits(r->min()) == bits(autom->min()));
    CHECK(bits(r->max()) == bits(autom->max()));

    const auto after = Curve::orderedSegments(r->curve());
    REQUIRE(after.size() == before.size());
    for(std::size_t i = 0; i < before.size(); i++)
    {
      CHECK(bits(after[i].start.x()) == bits(before[i].start.x()));
      CHECK(bits(after[i].start.y()) == bits(before[i].start.y()));
      CHECK(bits(after[i].end.x()) == bits(before[i].end.x()));
      CHECK(bits(after[i].end.y()) == bits(before[i].end.y()));
      CHECK(
          bits(after[i].specificSegmentData.value<Curve::PowerSegmentData>().gamma)
          == bits(before[i].specificSegmentData.value<Curve::PowerSegmentData>().gamma));
    }
  });
}
