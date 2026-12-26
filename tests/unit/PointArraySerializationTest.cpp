#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <bit>
#include <cstdint>
#include <random>

#include <catch2/catch_test_macros.hpp>

namespace
{
using Samples = std::vector<std::pair<double, double>>;

// Increasing x, random y: about one in twelve of these doubles is one that a
// fast JSON number parse reads back one ULP off.
Samples make_samples(std::size_t n)
{
  std::mt19937_64 g{1234};
  std::uniform_real_distribution<double> u{0., 1.};
  Samples s;
  s.reserve(n);
  double x = 0.;
  for(std::size_t i = 0; i < n; i++)
  {
    x += 0.5 + u(g);
    s.emplace_back(x, u(g));
  }
  return s;
}

Curve::PointArraySegmentData data_of(const Samples& s)
{
  Curve::PointArraySegmentData d;
  d.min_x = s.front().first;
  d.max_x = s.back().first;
  d.min_y = 0.;
  d.max_y = 1.;
  d.points = std::make_shared<Curve::PointArraySamples>(
      boost::container::ordered_unique_range, s.begin(), s.end());
  return d;
}

void set_samples(Curve::Model& cm, const Samples& s)
{
  cm.clear();
  auto seg = new Curve::PointArraySegment{Id<Curve::SegmentModel>{1}, &cm};
  seg->setStart({0., s.front().second});
  seg->setEnd({1., s.back().second});
  seg->setData(data_of(s));
  cm.addSegment(seg);
}

const Curve::PointArraySegment* sampled(const Curve::Model& cm)
{
  for(const auto& seg : cm.segments())
    if(auto p = qobject_cast<const Curve::PointArraySegment*>(&seg))
      return p;
  return nullptr;
}

//! The number of samples that are not bit-identical to `s`, or -1 when the
//! count differs.
long long mismatches(const Curve::PointArraySamples& pts, const Samples& s)
{
  if(pts.size() != s.size())
    return -1;
  long long bad = 0;
  auto it = pts.begin();
  for(const auto& [x, y] : s)
  {
    if(std::bit_cast<std::uint64_t>(it->first) != std::bit_cast<std::uint64_t>(x)
       || std::bit_cast<std::uint64_t>(it->second) != std::bit_cast<std::uint64_t>(y))
      bad++;
    ++it;
  }
  return bad;
}

rapidjson::Value* find_member(rapidjson::Value& v, const char* key)
{
  if(v.IsObject())
  {
    if(auto it = v.FindMember(key); it != v.MemberEnd())
      return &it->value;
    for(auto& m : v.GetObject())
      if(auto r = find_member(m.value, key))
        return r;
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      if(auto r = find_member(e, key))
        return r;
  }
  return nullptr;
}

rapidjson::Document save(const Curve::Model& cm)
{
  JSONReader reader;
  reader.readFrom(cm);
  return readJson(reader.toByteArray());
}

std::unique_ptr<Curve::Model> load(const rapidjson::Value& v, QObject* parent)
{
  JSONObject::Deserializer des{v};
  return std::make_unique<Curve::Model>(des, parent);
}
}

TEST_CASE(
    "A few samples are saved as JSON numbers, many in base64",
    "[curve][sampled][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QObject parent;
    // 256, 300 and 5000 samples end in two, no and one padding characters
    for(std::size_t n : {2, 255, 256, 300, 5000})
    {
      INFO(n << " samples");
      const auto s = make_samples(n);
      Curve::Model cm{Id<Curve::Model>{1}, &parent};
      set_samples(cm, s);

      auto doc = save(cm);
      auto pts = find_member(doc, "Points");
      REQUIRE(pts);
      CHECK(pts->IsArray() == (n < 256));
      CHECK(pts->IsString() == (n >= 256));

      auto reloaded = load(doc, &parent);
      auto seg = sampled(*reloaded);
      REQUIRE(seg);
      CHECK(mismatches(seg->points(), s) == 0);
    }
  });
}

TEST_CASE(
    "Many samples saved as numbers, as in 3.9, still load",
    "[curve][sampled][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QObject parent;
    const auto s = make_samples(5000);
    Curve::Model cm{Id<Curve::Model>{1}, &parent};
    set_samples(cm, s);

    // 3.9 saved every sampled segment as [x0, y0, x1, y1, ...]
    auto doc = save(cm);
    auto pts = find_member(doc, "Points");
    REQUIRE(pts);
    pts->SetArray();
    for(const auto& [x, y] : s)
    {
      pts->PushBack(x, doc.GetAllocator());
      pts->PushBack(y, doc.GetAllocator());
    }
    // And read through text, as a file is
    const auto old_doc = readJson(jsonToByteArray(doc));
    REQUIRE(!old_doc.HasParseError());

    auto reloaded = load(old_doc, &parent);
    auto seg = sampled(*reloaded);
    REQUIRE(seg);
    CHECK(mismatches(seg->points(), s) == 0);
  });
}

TEST_CASE(
    "A malformed base64 sample array loads as no samples",
    "[curve][sampled][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QObject parent;
    Curve::Model cm{Id<Curve::Model>{1}, &parent};
    set_samples(cm, make_samples(1000));

    auto doc = save(cm);
    auto pts = find_member(doc, "Points");
    REQUIRE(pts);
    pts->SetString("not*base64!", doc.GetAllocator());

    auto reloaded = load(doc, &parent);
    auto seg = sampled(*reloaded);
    REQUIRE(seg);
    CHECK(seg->points().empty());
  });
}

TEST_CASE(
    "A sampled curve of 100k points reloads bit-exactly from a .score",
    "[curve][sampled][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto autom = qobject_cast<Automation::ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {}));
    REQUIRE(autom);

    const auto s = make_samples(100000);
    set_samples(autom->curve(), s);

    auto reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    const Automation::ProcessModel* r{};
    for(auto& proc : score::test::base_interval(*reloaded).processes)
      if(auto a = qobject_cast<Automation::ProcessModel*>(&proc))
        r = a;
    REQUIRE(r);
    auto seg = sampled(r->curve());
    REQUIRE(seg);
    CHECK(mismatches(seg->points(), s) == 0);
  });
}
