// The node where a geometry lane of an effect sequencer meets what came to it:
// what it hands over is the same shared object, and nothing is made again when
// the lane opens and closes.

#include "GfxEffectLaneRig.hpp"

#include <Gfx/Graph/EffectLaneNode.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/Gfx.hpp>

#include <map>

using namespace score::test;
using namespace score::test::gfx;
using score::gfx::EffectLaneNode;

namespace
{
constexpr int W = 64, H = 64;
int column(float x)
{
  return int((x * 0.25f + 0.5f) * W);
}

struct Rig
{
  GfxPipeline p;
  ProducerNode* base{};
  ProducerNode* wet{};
  RecorderNode* out{};
  int lane{}, sink{};

  bool create(score::gfx::GraphicsApi api)
  {
    const auto add = [&]<typename T>(T*& ptr) {
      auto n = std::make_unique<T>();
      ptr = n.get();
      return p.addNode(std::move(n));
    };
    const int b = add(base), w = add(wet);
    lane = p.addNode(std::make_unique<EffectLaneNode>());
    const int o = add(out);
    const QString dir = QStringLiteral(GFX_TEST_CORPUS_DIR "/../two-consumers/");
    const int raster = p.addRaster(dir + "flat.vs", dir + "flat.fs");
    sink = p.addSink({W, H});
    p.wire(p.nodeGeometryOut(b), p.nodeGeometryIn(lane, 0));
    p.wire(p.nodeGeometryOut(w), p.nodeGeometryIn(lane, 1));
    p.wire(p.nodeGeometryOut(lane), p.nodeGeometryIn(o));
    p.wire(p.nodeGeometryOut(o), p.geometryIn(raster));
    p.wire(p.imageOut(raster), p.sinkInput(sink));
    return p.create(api);
  }
  void select(int s)
  {
    static_cast<EffectLaneNode*>(p.node(lane))->process(2, ossia::value{s});
  }
  //! Whether something is drawn around x.
  bool drawn(float x)
  {
    const auto img = p.readback(sink);
    return img.valid() && img.at(column(x), H / 2)[1] == 255;
  }
};

//! The checks are made once the application is gone: they are noted meanwhile.
struct Checks
{
  std::vector<std::pair<std::string, bool>> all;
  void operator()(std::string what, bool ok) { all.emplace_back(std::move(what), ok); }
};

template <typename F>
void run(F&& f)
{
  const auto api = GENERATE(from_range(platform_backends()));
  Checks checks;
  std::string skip, error;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    Rig r;
    if(!r.create(api))
    {
      (r.p.skipped() ? skip : error) = r.p.skipped() ? r.p.skipReason() : r.p.error();
      return;
    }
    f(r, checks);
  });
  if(!skip.empty())
    SKIP(backend_name(api) << ": " << skip);
  INFO("backend " << backend_name(api));
  REQUIRE(error.empty());
  REQUIRE(!checks.all.empty());
  for(auto& [what, ok] : checks.all)
  {
    INFO(what);
    CHECK(ok);
  }
}

ossia::scene_spec sceneOf(const ossia::geometry_spec& g)
{
  return ossia::wrap_geometry_as_scene(g);
}
}

TEST_CASE("Effect lane: a geometry is handed over as it is", "[gfx][effects][geometry]")
{
  run([](Rig& r, Checks& check) {
    const auto a = square(-1.f), b = square(1.f);
    r.base->geometry = a;
    r.wet->geometry = b;
    r.p.render(3);
    const int made = r.out->seen->renderers;
    check("off: the input itself", r.out->seen->geometry == a);
    check("off: drawn", r.drawn(-1.f) && !r.drawn(1.f));

    r.select(EffectLaneNode::Lane);
    r.p.render(1);
    check("on: the lane itself, in the next frame", r.out->seen->geometry == b);
    check("on: drawn", !r.drawn(-1.f) && r.drawn(1.f));

    r.select(EffectLaneNode::Both);
    r.p.render(1);
    const auto both = r.out->seen->geometry;
    check("both: two meshes", both.meshes && both.meshes->meshes.size() == 2);
    r.p.render(3);
    check("both: one list for as long as nothing changes", r.out->seen->geometry == both);

    r.select(EffectLaneNode::Base);
    r.p.render(1);
    check("off again: the input itself", r.out->seen->geometry == a);
    check("off again: drawn", r.drawn(-1.f) && !r.drawn(1.f));
    check("no renderer was made again", r.out->seen->renderers == made);
  });
}

TEST_CASE("Effect lane: producers that do not name themselves", "[gfx][effects][geometry]")
{
  run([](Rig& r, Checks& check) {
    const auto a = square(-1.f), b = square(1.f);
    r.base->geometry = a;
    r.wet->geometry = b;
    r.wet->anonymous = true;
    r.p.render(3);
    r.select(EffectLaneNode::Lane);
    r.p.render(1);
    check("on: the lane itself", r.out->seen->geometry == b);
    r.select(EffectLaneNode::Base);
    r.p.render(1);
    check("off: the input itself", r.out->seen->geometry == a);
  });
}

TEST_CASE("Effect lane: nothing is nothing", "[gfx][effects][geometry]")
{
  run([](Rig& r, Checks& check) {
    r.wet->geometry = square(1.f);
    r.p.render(2);
    check("off: nothing", !r.drawn(1.f));
    r.select(EffectLaneNode::Lane);
    r.p.render(2);
    check("on", r.drawn(1.f));
    r.select(EffectLaneNode::Base);
    r.p.render(1);
    check("off again: nothing", !r.drawn(1.f));
  });
}

TEST_CASE("Effect lane: scenes, and geometries among them", "[gfx][effects][scene]")
{
  run([](Rig& r, Checks& check) {
    const auto a = sceneOf(square(-1.f));
    const auto g = square(1.f);
    const auto b = sceneOf(g);
    r.base->scene = a;
    r.wet->scene = b;
    r.p.render(3);
    auto& seen = *r.out->seen;
    check("off: the same scene", seen.scene.state == a.state);
    r.select(EffectLaneNode::Lane);
    r.p.render(1);
    check("on: the same scene", seen.scene.state == b.state);

    r.select(EffectLaneNode::Both);
    r.p.render(1);
    const auto both = seen.scene.state;
    check("both: the roots of the two", both && both->roots && both->roots->size() == 2);
    r.p.render(3);
    check("both: one scene for as long as nothing changes", seen.scene.state == both);

    r.wet->scene = {};
    r.wet->geometry = g;
    r.p.render(1);
    check(
        "a geometry with a scene",
        seen.scene.state && seen.scene.state != both && seen.scene.state->roots->size() == 2);
    r.select(EffectLaneNode::Lane);
    r.p.render(1);
    check("the geometry alone, as a geometry", seen.geometry == g && !seen.scene.state);
  });
}

TEST_CASE("Effect lane: the transform goes with its geometry", "[gfx][effects][geometry]")
{
  run([](Rig& r, Checks& check) {
    r.base->geometry = square(-1.f);
    r.wet->geometry = square(1.f);
    ossia::transform3d t;
    t.matrix[13] = 2.f;
    r.wet->transform = t;
    r.p.render(2);
    auto& seen = *r.out->seen;
    check("off: none", !seen.transform);
    r.select(EffectLaneNode::Lane);
    r.p.render(1);
    check("on", seen.transform && seen.transform->matrix[13] == 2.f);
    r.select(EffectLaneNode::Base);
    r.p.render(1);
    check("off: undone", seen.transform && seen.transform->matrix[13] == 0.f);
  });
}
