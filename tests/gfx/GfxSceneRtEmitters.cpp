// The scene's emissive geometry as tables a shader samples light from
// (`scene_emitters`, `scene_emitter_alias`, `scene_emitter_tri_cdf`), and the
// helpers libisf generates over them for "SCENE_EMITTERS": true.
//
// rts-emitters.rt estimates what the origin, facing +z, receives from the
// emitters of the scene, over pi: the sum of radiance times form factor. It
// does so three ways, one per third of the picture, every pixel an
// independent estimate of 256 samples:
//   - points of the emitters picked through the tables, and a shadow ray;
//   - cosine-distributed rays that find the emitters or not;
//   - one of each, weighted against each other with the density the tables
//     give for a hit.
// The value is known: the emitters are rectangles parallel to the receiving
// plane, and the form factor of each is integrated numerically here.
//
// The scene: a rectangle of three triangles of unequal areas under a
// non-uniform scale (radiance 1), a small square (radiance 4), both facing
// the origin, and a dark square that hides part of the rectangle. Then the
// small square is moved (transforms only: the tables are left as they are),
// stops emitting (it keeps its row, without weight: the tables keep their
// size and nothing is published again), emits again, and at last another
// draw starts emitting (the tables are made anew).
//
// With an instance group in the scene (an Instancer), one draw that moves
// costs what it costs without: no rebuild of the draw commands, no material
// resolved again, no triangle of an emitter looked at, no bottom level built.
//
// An emitter the memory budget leaves out of the acceleration structure is
// not sampled either, and the Scene Preprocessor says so once.
//
// The tables are published only to a consumer that asks.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;
using Work = score::gfx::GpuResourceRegistry::SceneWorkStats;
using Catch::Approx;

namespace
{
constexpr int W = 128;
constexpr int H = 96;
constexpr int kBand = H / 3;

// The share of the cosine-weighted hemisphere above the origin (facing +z)
// that the rectangle [x1, x2] x [y1, y2] of the plane z = c covers: the
// integral of c^2 / (pi (x^2 + y^2 + c^2)^2) over it.
double formFactor(double x1, double x2, double y1, double y2, double c)
{
  constexpr int n = 1500;
  const double dx = (x2 - x1) / n;
  const double dy = (y2 - y1) / n;
  double sum = 0.;
  for(int i = 0; i < n; i++)
  {
    const double x = x1 + (i + 0.5) * dx;
    for(int j = 0; j < n; j++)
    {
      const double y = y1 + (j + 0.5) * dy;
      const double d2 = x * x + y * y + c * c;
      sum += c * c / (M_PI * d2 * d2);
    }
  }
  return sum * dx * dy;
}

// [-1, 1] x [-0.5, 0.5] in three triangles of areas 0.25, 1 and 0.75, facing
// +z.
MeshData unevenRectangle()
{
  MeshData m;
  m.positions = {-1, -0.5f, 0, 1, -0.5f, 0, 1, 0.5f, 0, -1, 0.5f, 0, -0.5f, -0.5f, 0};
  m.indices = {0, 4, 3, 4, 2, 3, 4, 1, 2};
  return m;
}

struct World
{
  std::shared_ptr<ossia::material_component> bright = makeMaterial(0xE317001);
  std::shared_ptr<ossia::material_component> brighter = makeMaterial(0xE317002);
  std::shared_ptr<ossia::material_component> dark = makeMaterial(0xE317003);
  // Of a square behind the receiving plane, which it does not light.
  std::shared_ptr<ossia::material_component> late = makeMaterial(0xE317004);
  ossia::mesh_component_ptr rectangle, square, blocker, behind, tile;

  World()
  {
    for(auto* m : {bright.get(), brighter.get()})
      for(float& f : m->emissive_factor)
        f = 1.f;
    bright->emissive_strength = 1.f;
    brighter->emissive_strength = 4.f;
    rectangle = makeMesh(unevenRectangle(), 0xE317011, bright);
    square = makeMesh(quad(0.25f, 0.25f), 0xE317012, brighter);
    blocker = makeMesh(quad(0.2f, 0.2f), 0xE317013, dark);
    behind = makeMesh(quad(0.1f, 0.1f), 0xE317014, late);
    tile = makeMesh(quad(0.1f, 0.1f), 0xE317015, dark);
  }

  struct Options
  {
    float squareX{-1.f};
    // The emitting square as the last draw instead of the second.
    bool squareLast{false};
    // The square behind the receiving plane.
    bool withBehind{false};
    // An instance group of `groupCount` dark tiles behind the receiving
    // plane, at z = groupZ.
    uint32_t groupCount{0};
    float groupZ{-2.f};
  };
  // The rectangle, x in [-1.2, 1.8], y in [-0.3, 0.7], z = 1.5; the square
  // around (squareX, -0.8), z = 1; the blocker, [0.3, 0.7] x [0, 0.4] at
  // z = 0.75, facing away. The emitters are turned to face the origin.
  std::shared_ptr<ossia::scene_state> scene(const Options& o, int64_t version) const
  {
    const Placement rect{rectangle, {0.3f, 0.2f, 1.5f}, {1.5f, 1.f, 1.f}, kTurnedAway};
    const Placement sq{square, {o.squareX, -0.8f, 1.f}, {1.f, 1.f, 1.f}, kTurnedAway};
    const Placement block{blocker, {0.5f, 0.2f, 0.75f}};
    std::vector<Placement> placements;
    if(o.squareLast)
      placements = {rect, block, sq};
    else
      placements = {rect, sq, block};
    if(o.withBehind)
      placements.push_back({behind, {0.f, 0.f, -3.f}});
    if(o.groupCount > 0)
    {
      Placement group;
      group.at = {0.f, 0.f, o.groupZ};
      group.instances = instanceGroup(tile, o.groupCount);
      placements.push_back(group);
    }
    return makeScene(placements, {bright, brighter, dark, late}, version);
  }

  // What the rectangle sends: its form factor less the part behind the
  // blocker, whose shadow on z = 1.5 is [0.6, 1.4] x [0, 0.8].
  static double rectangleShare()
  {
    return formFactor(-1.2, 1.8, -0.3, 0.7, 1.5) - formFactor(0.6, 1.4, 0., 0.7, 1.5);
  }
  static double squareShare(double x)
  {
    return formFactor(x - 0.25, x + 0.25, -1.05, -0.55, 1.);
  }
};

struct Band
{
  double mean{};
  double variance{}; // of the pixels
  int count{};
  double standardError() const { return std::sqrt(variance / std::max(1, count)); }
};

struct Phase
{
  ReadbackImage img;
  NodeStats node;
  bool emitters{}, alias{}, cdf{};
  int64_t emitterBytes{}, aliasBytes{}, cdfBytes{};
  const void* meshList{};
  SceneStats scene;
  Work work;
  uint64_t tlasBuilds{};
  uint32_t overBudget{};
  uint64_t instanceCopies{};

  Band band(int which) const
  {
    Band b;
    double sum = 0., sum2 = 0.;
    for(int y = which * kBand; y < (which + 1) * kBand; y++)
      for(int x = 0; x < W; x++)
      {
        const RGBA p = pixel(img, x, y);
        const double v
            = double(p[0] | (p[1] << 8) | (p[2] << 16)) / 16777216. * 8.;
        sum += v;
        sum2 += v * v;
        b.count++;
      }
    b.mean = sum / b.count;
    b.variance = (sum2 - sum * sum / b.count) / (b.count - 1);
    return b;
  }
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
  std::vector<std::string> said;
};

// scene -> Scene Preprocessor -> `shader` -> sink.
// `scenario(world, sceneNode, grab)`; grab(frames, name) renders and keeps
// what there is to look at.
template <typename Scenario>
Out run(const char* shader, const World::Options& first, Scenario&& scenario)
{
  Out out;
  const score::gfx::RtSceneBudget defaults{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    const Capturing<PreprocessorMessages> listening;
    World world;
    GfxPipeline p;
    auto source = std::make_unique<scene::StaticSceneNode>(world.scene(first, 1));
    auto* sceneNode = source.get();
    const int sceneIdx = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture(shader));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    const auto grab = [&](int frames, const std::string& name) {
      p.render(frames);
      Phase ph;
      ph.img = p.readback(sink);
      ph.node = rtStats(*p.isf(node));
      ph.scene = sceneStats(*p.isf(node));
      if(auto [rl, r] = rendererOf(*p.isf(node)); rl)
      {
        ph.work = rl->registry().sceneWork();
        ph.instanceCopies = rl->registry().instanceGpuCopies();
      }
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
      if(const auto tlas = publishedTlas(*p.isf(node)))
      {
        ph.tlasBuilds = tlas->builds;
        ph.overBudget = tlas->overBudget;
      }
#endif
      if(const auto* g = receivedGeometry(*p.isf(node)))
      {
        const auto size = [&](const char* aux, bool& has, int64_t& bytes) {
          if(const auto* a = g->find_auxiliary(aux))
          {
            has = true;
            bytes = a->byte_size;
          }
        };
        size("scene_emitters", ph.emitters, ph.emitterBytes);
        size("scene_emitter_alias", ph.alias, ph.aliasBytes);
        size("scene_emitter_tri_cdf", ph.cdf, ph.cdfBytes);
      }
      if(auto* r = rtRenderer(*p.isf(node)))
        ph.meshList = r->geometry.meshes.get();
      out.phase[name] = std::move(ph);
    };

    scenario(world, *sceneNode, grab);
    out.said = PreprocessorMessages::all();
  });
  score::gfx::setRtSceneBudget(defaults);
  out.validation = MessageCapture::validationMessages();
  return out;
}

const Out& sampled()
{
  static const Out out = run(
      "rts-emitters.rt", World::Options{},
      [](World& world, scene::StaticSceneNode& scene, const auto& grab) {
    grab(3, "two");

    // The square moves: transforms only.
    World::Options o;
    o.squareX = -0.4f;
    scene.state = world.scene(o, 2);
    grab(2, "moved");

    // The square no longer emits.
    world.brighter->emissive_strength = 0.f;
    scene.state = world.scene(o, 3);
    grab(2, "one");

    // And emits again.
    world.brighter->emissive_strength = 4.f;
    scene.state = world.scene(o, 4);
    grab(2, "again");

    // A draw that did not emit starts to (the square stops): other rows.
    world.brighter->emissive_strength = 0.f;
    world.late->emissive_strength = 1.f;
    for(float& f : world.late->emissive_factor)
      f = 1.f;
    o.withBehind = true;
    scene.state = world.scene(o, 5);
    grab(2, "late");
  });
  return out;
}

// The same scene with an instance group in it.
const Out& grouped()
{
  static const Out out = [] {
    World::Options first;
    first.groupCount = 3;
    return run(
        "rts-emitters.rt", first,
        [](World& world, scene::StaticSceneNode& scene, const auto& grab) {
      grab(4, "first");
      grab(4, "still");

      // One draw moves.
      World::Options o;
      o.groupCount = 3;
      o.squareX = -0.4f;
      scene.state = world.scene(o, 2);
      grab(2, "moved");

      // The group itself moves.
      o.groupZ = -3.f;
      scene.state = world.scene(o, 3);
      grab(2, "group moved");

      // The group has another instance.
      o.groupCount = 4;
      scene.state = world.scene(o, 4);
      grab(2, "more");
    });
  }();
  return out;
}

// The scene with the emitting square as its last draw, and room in the
// memory budget of the bottom levels for all three draws, then for all of
// them but one byte.
const Out& budgeted()
{
  static const Out out = [] {
    World::Options first;
    first.squareLast = true;
    // What the three bottom levels take, uncompacted.
    uint64_t all = 0;
    {
      const Out reference = run(
          "rts-emitters.rt", first,
          [](World&, scene::StaticSceneNode&, const auto& grab) {
        score::gfx::RtSceneBudget budget;
        budget.compactionMinBytes = ~uint64_t(0);
        score::gfx::setRtSceneBudget(budget);
        grab(3, "all");
      });
      if(reference.skipped || !reference.err.empty())
        return reference;
      const auto it = reference.phase.find("all");
      if(it == reference.phase.end() || it->second.scene.blasCount != 3)
      {
        Out failed = reference;
        failed.err = "the reference run did not build three bottom levels";
        return failed;
      }
      all = it->second.scene.blasBytes;
    }
    return run(
        "rts-emitters.rt", first,
        [all](World& world, scene::StaticSceneNode& scene, const auto& grab) {
      // The first two draws fit; the square, last, does not.
      score::gfx::RtSceneBudget budget;
      budget.memoryBytes = all - 1;
      budget.compactionMinBytes = ~uint64_t(0);
      score::gfx::setRtSceneBudget(budget);
      grab(3, "tight");

      // Room for it, and it moves: built, and sampled again.
      budget.memoryBytes = all * 4;
      score::gfx::setRtSceneBudget(budget);
      World::Options o;
      o.squareLast = true;
      o.squareX = -0.4f;
      scene.state = world.scene(o, 2);
      grab(3, "roomy");
    });
  }();
  return out;
}

void require(const Out& out)
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
}

const Phase& phase(const Out& out, const char* name)
{
  INFO("phase: " << name);
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  INFO("refusal: " << it->second.node.refusal);
  REQUIRE(it->second.node.refusal.empty());
  REQUIRE(it->second.img.valid());
  return it->second;
}

// The three estimates of a phase against the value they estimate.
void checkEstimates(const Phase& ph, double expected)
{
  const Band light = ph.band(0);
  const Band surface = ph.band(1);
  const Band both = ph.band(2);
  INFO("expected " << expected);
  INFO("emitter points: mean " << light.mean << ", variance " << light.variance);
  INFO("cosine rays:    mean " << surface.mean << ", variance " << surface.variance);
  INFO("both, weighted: mean " << both.mean << ", variance " << both.variance);
  REQUIRE(expected > 0.05);

  // Each within four standard errors of the value (and a thousandth of it,
  // for the picture's 24 bits and the quadrature).
  CHECK(std::abs(light.mean - expected) < 4. * light.standardError() + 1e-3 * expected);
  CHECK(std::abs(surface.mean - expected) < 4. * surface.standardError() + 1e-3 * expected);
  CHECK(std::abs(both.mean - expected) < 4. * both.standardError() + 1e-3 * expected);
  // Sampling the emitters is the precise one: within three thousandths.
  CHECK(light.mean == Approx(expected).epsilon(0.003));
  CHECK(both.mean == Approx(expected).epsilon(0.003));
  CHECK(surface.mean == Approx(expected).epsilon(0.01));
  // The same value with less noise than rays that have to find the emitters.
  CHECK(light.variance < surface.variance / 4.);
  CHECK(both.variance < surface.variance);
  CHECK(surface.variance > 0.);
  CHECK(light.variance > 0.);
}
}

TEST_CASE(
    "scene emitters: light sampled through the tables is the analytic form factor",
    "[gfx][rt][scene][emitters][vulkan]")
{
  const Out& out = sampled();
  require(out);
  const Phase& two = phase(out, "two");

  // A header and two emitters; two rows of the alias table; the rectangle's
  // three triangles (the square's two are equal, but have a table too).
  CHECK(two.emitters);
  CHECK(two.alias);
  CHECK(two.cdf);
  CHECK(two.emitterBytes == 24 + 2 * 24);
  CHECK(two.aliasBytes == 2 * 8);
  CHECK(two.cdfBytes == (3 + 2) * 4);

  checkEstimates(two, World::rectangleShare() + 4. * World::squareShare(-1.));
  CHECK(two.node.skippedTraces == 0);
}

TEST_CASE(
    "scene emitters: the tables follow a moved emitter without a new geometry",
    "[gfx][rt][scene][emitters][vulkan]")
{
  const Out& out = sampled();
  require(out);
  const Phase& two = phase(out, "two");
  const Phase& moved = phase(out, "moved");

  // Closer to the axis: the square sends more.
  REQUIRE(World::squareShare(-0.4) > 1.2 * World::squareShare(-1.));
  checkEstimates(moved, World::rectangleShare() + 4. * World::squareShare(-0.4));
  CHECK(moved.meshList == two.meshList);
  CHECK(moved.emitterBytes == two.emitterBytes);
}

TEST_CASE(
    "scene emitters: a draw that stops emitting keeps its row, without weight",
    "[gfx][rt][scene][emitters][vulkan]")
{
  const Out& out = sampled();
  require(out);
  const Phase& moved = phase(out, "moved");
  const Phase& one = phase(out, "one");
  const Phase& again = phase(out, "again");

  // Nothing is published again, and the tables are the size they were.
  CHECK(one.meshList == moved.meshList);
  CHECK(one.work.rebuilds == moved.work.rebuilds);
  CHECK(one.work.emitterRebuilds == moved.work.emitterRebuilds);
  CHECK(one.emitterBytes == moved.emitterBytes);
  CHECK(one.aliasBytes == moved.aliasBytes);
  CHECK(one.cdfBytes == moved.cdfBytes);
  // The weights were written again, once; no triangle was looked at.
  CHECK(one.work.emitterRefreshes == moved.work.emitterRefreshes + 1);
  CHECK(one.work.emitterTriangles == moved.work.emitterTriangles);
  CHECK(one.work.emitterCdfFloats == moved.work.emitterCdfFloats);
  // The square is still there, and dark: only the rectangle is received.
  checkEstimates(one, World::rectangleShare());

  // And lit again, the same way.
  CHECK(again.meshList == moved.meshList);
  CHECK(again.work.rebuilds == moved.work.rebuilds);
  CHECK(again.work.emitterRefreshes == one.work.emitterRefreshes + 1);
  checkEstimates(again, World::rectangleShare() + 4. * World::squareShare(-0.4));
}

TEST_CASE(
    "scene emitters: a draw that starts emitting gets tables made anew",
    "[gfx][rt][scene][emitters][vulkan]")
{
  const Out& out = sampled();
  require(out);
  const Phase& again = phase(out, "again");
  const Phase& late = phase(out, "late");

  CHECK(late.meshList != again.meshList);
  CHECK(late.work.rebuilds > again.work.rebuilds);
  CHECK(late.work.emitterRebuilds > again.work.emitterRebuilds);
  // The rectangle and the square behind; the one that no longer emits has
  // no row in tables made from scratch.
  CHECK(late.emitterBytes == 24 + 2 * 24);
  CHECK(late.aliasBytes == 2 * 8);
  CHECK(late.cdfBytes == (3 + 2) * 4);
}

TEST_CASE(
    "scene emitters: a transform that only moves an emitter touches no table",
    "[gfx][rt][scene][emitters][vulkan]")
{
  const Out& out = sampled();
  require(out);
  const Phase& two = phase(out, "two");
  const Phase& moved = phase(out, "moved");

  CHECK(moved.work.rebuilds == two.work.rebuilds);
  CHECK(moved.work.fastUpdates == two.work.fastUpdates + 1);
  CHECK(moved.work.emitterRebuilds == two.work.emitterRebuilds);
  CHECK(moved.work.emitterRefreshes == two.work.emitterRefreshes);
  CHECK(moved.work.emitterTriangles == two.work.emitterTriangles);
  CHECK(moved.work.emitterCdfFloats == two.work.emitterCdfFloats);
}

TEST_CASE(
    "scene with an instance group: one draw that moves rebuilds nothing else",
    "[gfx][rt][scene][emitters][instances][vulkan]")
{
  const Out& out = grouped();
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");
  const Phase& groupMoved = phase(out, "group moved");
  const Phase& more = phase(out, "more");

  // The three meshes and the group's prototype; the group is behind the
  // receiving plane and changes nothing of what is received.
  CHECK(first.scene.blasCount == 4);
  CHECK(first.work.rebuilds >= 1);
  checkEstimates(first, World::rectangleShare() + 4. * World::squareShare(-1.));

  // A scene that does not change: nothing at all, not even the walk for
  // its cameras.
  CHECK(still.work.rebuilds == first.work.rebuilds);
  CHECK(still.work.fastUpdates == first.work.fastUpdates);
  CHECK(still.work.cameraFlattens == first.work.cameraFlattens);
  CHECK(still.tlasBuilds == first.tlasBuilds);

  // One draw moved. The draw commands are those of before...
  CHECK(moved.work.rebuilds == still.work.rebuilds);
  CHECK(moved.work.fastUpdates == still.work.fastUpdates + 1);
  CHECK(moved.meshList == still.meshList);
  // ... no material was resolved again, no row of scene_rt_draws written
  // (a row does not hold the transform)...
  CHECK(moved.work.materialsResolved == still.work.materialsResolved);
  CHECK(moved.work.drawRowsUploaded == still.work.drawRowsUploaded);
  // ... the emitter tables were not touched...
  CHECK(moved.work.emitterRebuilds == still.work.emitterRebuilds);
  CHECK(moved.work.emitterRefreshes == still.work.emitterRefreshes);
  CHECK(moved.work.emitterTriangles == still.work.emitterTriangles);
  CHECK(moved.work.emitterCdfFloats == still.work.emitterCdfFloats);
  // ... no bottom level was built, refitted or dropped, no mesh copied, no
  // instance attribute copied again...
  CHECK(moved.scene.blasBuilds == still.scene.blasBuilds);
  CHECK(moved.scene.blasRefits == still.scene.blasRefits);
  CHECK(moved.scene.blasEvictions == still.scene.blasEvictions);
  CHECK(moved.scene.copies == still.scene.copies);
  CHECK(moved.instanceCopies == still.instanceCopies);
  // ... the cameras were looked for once, and the top level built once.
  CHECK(moved.work.cameraFlattens == still.work.cameraFlattens + 1);
  CHECK(moved.tlasBuilds == still.tlasBuilds + 1);
  // And the picture follows.
  checkEstimates(moved, World::rectangleShare() + 4. * World::squareShare(-0.4));

  // The group moved as a whole: the same.
  CHECK(groupMoved.work.rebuilds == moved.work.rebuilds);
  CHECK(groupMoved.work.fastUpdates == moved.work.fastUpdates + 1);
  CHECK(groupMoved.meshList == moved.meshList);
  CHECK(groupMoved.work.materialsResolved == moved.work.materialsResolved);
  CHECK(groupMoved.scene.blasBuilds == moved.scene.blasBuilds);
  CHECK(groupMoved.work.emitterRefreshes == moved.work.emitterRefreshes);
  checkEstimates(groupMoved, World::rectangleShare() + 4. * World::squareShare(-0.4));

  // Another instance count is another set of commands.
  CHECK(more.work.rebuilds > groupMoved.work.rebuilds);
  CHECK(more.meshList != groupMoved.meshList);
  CHECK(more.scene.blasBuilds == groupMoved.scene.blasBuilds);
  checkEstimates(more, World::rectangleShare() + 4. * World::squareShare(-0.4));
}

TEST_CASE(
    "scene emitters: an emitter the memory budget leaves out is not sampled",
    "[gfx][rt][scene][emitters][memory][vulkan]")
{
  const Out& out = budgeted();
  require(out);
  const Phase& tight = phase(out, "tight");
  const Phase& roomy = phase(out, "roomy");

  // The rectangle and the blocker have a bottom level; the square has none.
  CHECK(tight.scene.blasCount == 2);
  CHECK(tight.overBudget == 1);
  // It keeps its row...
  CHECK(tight.emitterBytes == 24 + 2 * 24);
  // ... and no weight: no ray meets it, and no light is taken from it. The
  // three estimates agree on the rectangle alone.
  checkEstimates(tight, World::rectangleShare());

  // Said once, with what it means for the light.
  int said = 0;
  for(const auto& m : out.said)
    said += m.find("memory budget") != std::string::npos
            && m.find("emitter tables") != std::string::npos;
  CHECK(said == 1);

  // With room it is built, and lights the scene from where it is now.
  CHECK(roomy.scene.blasCount == 3);
  CHECK(roomy.overBudget == 0);
  CHECK(roomy.meshList == tight.meshList);
  checkEstimates(roomy, World::rectangleShare() + 4. * World::squareShare(-0.4));
}

TEST_CASE(
    "scene emitters: published only to a consumer that asks",
    "[gfx][rt][scene][emitters][vulkan]")
{
  static const Out out = run(
      "rtn-camera.rt", World::Options{},
      [](World&, scene::StaticSceneNode&, const auto& grab) { grab(3, "two"); });
  require(out);
  const Phase& two = phase(out, "two");
  CHECK_FALSE(two.emitters);
  CHECK_FALSE(two.alias);
  CHECK_FALSE(two.cdf);
}

TEST_CASE("scene emitters: no validation message", "[gfx][rt][scene][emitters][vulkan]")
{
  for(const Out* out : {&sampled(), &grouped(), &budgeted()})
  {
    require(*out);
    // Asked once a run has made the instance.
    requireValidationLayer();
    for(const auto& m : out->validation)
      UNSCOPED_INFO(m);
    CHECK(out->validation.empty());
  }
}
