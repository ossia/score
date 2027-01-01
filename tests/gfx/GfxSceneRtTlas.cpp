// The scene's acceleration structure: bottom levels kept in the registry, one
// per mesh; a top level built by the Scene Preprocessor, one instance per
// draw; the ray tracing node tracing it instead of making its own.
//
// scene -> preprocessor -> rtn-camera.rt -> sink. The hit colour is the
// instance's custom index (0 red, 1 green, 2 and up blue), a miss is dark
// blue: where a colour is checks the draw's transform, which colour its
// index. The counters say what each change of the scene cost.
//
// One run goes through the phases below in order; each case looks at one of
// them.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct World
{
  std::shared_ptr<ossia::material_component> materialA = makeMaterial(0x71A50A);
  std::shared_ptr<ossia::material_component> materialB = makeMaterial(0x71A50B);
  // A: a square of side 1. B: a square of side 0.5. C: a triangle.
  ossia::mesh_component_ptr a = makeMesh(quad(0.5f, 0.5f), 0x71A501, materialA);
  ossia::mesh_component_ptr b = makeMesh(quad(0.25f, 0.25f), 0x71A502, materialB);
  ossia::mesh_component_ptr c = makeMesh(triangle(0.4f), 0x71A503, materialB);
  // A again, as another mesh under the same id: other counts.
  ossia::mesh_component_ptr a2 = makeMesh(triangle(0.5f), 0x71A501, materialA);

  std::vector<ossia::material_component_ptr> materials() const
  {
    return {materialA, materialB};
  }
  std::shared_ptr<ossia::scene_state>
  scene(const std::vector<Placement>& placements, int64_t version) const
  {
    return makeScene(placements, materials(), version);
  }
};

struct Phase
{
  ReadbackImage img;
  NodeStats node;
  SceneStats scene;
  // The published top level, as the node's geometry carries it.
  bool published{};
  const void* publishedStruct{};
  uint64_t tlasBuilds{};
  uint32_t tlasInstances{};
  uint64_t tlasGeneration{};
  const void* meshList{};
  uint64_t nativeSections{};
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
  std::vector<std::string> warnings;
};

Out run()
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    GfxPipeline p;
    const World world;
    auto scene = std::make_unique<scene::StaticSceneNode>(
        world.scene({{world.a, {-1.f, 0.f, 0.f}}, {world.b, {1.2f, 0.8f, 0.f}}}, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rtn-camera.rt"));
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

    const auto grab = [&](const std::string& name) {
      Phase ph;
      ph.img = p.readback(sink);
      ph.node = rtStats(*p.isf(node));
      ph.scene = sceneStats(*p.isf(node));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
      if(const auto tlas = publishedTlas(*p.isf(node)))
      {
        ph.published = true;
        ph.publishedStruct = tlas.get();
        ph.tlasBuilds = tlas->builds;
        ph.tlasInstances = tlas->instanceCount;
        ph.tlasGeneration = tlas->generation;
      }
      ph.nativeSections = score::gfx::rtNativeSectionCount();
#endif
      if(auto* r = rtRenderer(*p.isf(node)))
        ph.meshList = r->geometry.meshes.get();
      out.phase[name] = std::move(ph);
    };

    p.render(5);
    grab("first");

    // B moves down: a transform, nothing else.
    sceneNode->state
        = world.scene({{world.a, {-1.f, 0.f, 0.f}}, {world.b, {1.2f, -0.8f, 0.f}}}, 2);
    p.render(3);
    grab("moved");

    // Frames in which nothing changes at all.
    p.render(4);
    grab("still");

    // A third draw, of mesh A again, half its size.
    sceneNode->state = world.scene(
        {{world.a, {-1.f, 0.f, 0.f}},
         {world.b, {1.2f, -0.8f, 0.f}},
         {world.a, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}}},
        3);
    p.render(3);
    grab("shared");

    // A fourth, of a mesh not seen before.
    sceneNode->state = world.scene(
        {{world.a, {-1.f, 0.f, 0.f}},
         {world.b, {1.2f, -0.8f, 0.f}},
         {world.a, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}},
         {world.c, {-1.f, -1.3f, 0.f}}},
        4);
    p.render(3);
    grab("added");

    // B's draw is removed: the draws after it move up.
    sceneNode->state = world.scene(
        {{world.a, {-1.f, 0.f, 0.f}},
         {world.a, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}},
         {world.c, {-1.f, -1.3f, 0.f}}},
        5);
    p.render(4);
    grab("removed");

    // Mesh A is replaced under its id by a mesh with other counts, and B
    // comes back as a fourth draw. (The preprocessor only looks at its meshes
    // again when the list of draws changes: a mesh replaced under its id
    // while the draws stay the same is not seen, by a rasterizer either.)
    sceneNode->state = world.scene(
        {{world.a2, {-1.f, 0.f, 0.f}},
         {world.a2, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}},
         {world.c, {-1.f, -1.3f, 0.f}},
         {world.b, {1.2f, 0.8f, 0.f}}},
        6);
    p.render(4);
    grab("replaced");

    // The ray tracing consumer is disconnected from the preprocessor while
    // the graph runs...
    p.removeEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    p.render(4);
    grab("disconnected");

    // ... and connected again.
    p.addEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    p.render(5);
    grab("reconnected");

    // The output is resized: the list rebuilds what follows its size.
    p.resizeSink(sink, {96, 96});
    p.render(5);
    grab("resized");

    // And a transform after that.
    sceneNode->state = world.scene(
        {{world.a2, {-1.f, 0.f, 0.f}},
         {world.a2, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}},
         {world.c, {1.f, -1.3f, 0.f}},
         {world.b, {1.2f, 0.8f, 0.f}}},
        7);
    p.render(3);
    grab("resized-moved");

    // The render list is released and initialised again, every renderer
    // with it: what a change the list cannot follow in place does.
    // Inside a frame, as the render loop does it.
    if(auto [rl, r] = rendererOf(*p.isf(node)); rl)
    {
      score::gfx::OffscreenFrame frame{*rl->state.rhi};
      rl->maybeRebuild(true);
    }
    p.render(5);
    grab("rebuilt");

    sceneNode->state = world.scene(
        {{world.a2, {-1.f, 0.f, 0.f}},
         {world.a2, {0.2f, 1.3f, 0.f}, {0.5f, 0.5f, 1.f}},
         {world.c, {-1.f, -1.3f, 0.f}},
         {world.b, {1.2f, 0.8f, 0.f}}},
        8);
    p.render(3);
    grab("rebuilt-moved");
  });
  out.validation = MessageCapture::validationMessages();
  return out;
}

const Out& scene()
{
  static const Out out = run();
  return out;
}

const Out& required()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const Out& out = scene();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  return out;
}

const Phase& phase(const Out& out, const char* name, int w = W, int h = H)
{
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  INFO("refusal: " << it->second.node.refusal);
  REQUIRE(it->second.node.refusal.empty());
  REQUIRE(it->second.img.valid());
  REQUIRE(it->second.img.width == w);
  REQUIRE(it->second.img.height == h);
  return it->second;
}

void expect(const ReadbackImage& img, double x, double y, const RGBA& colour)
{
  const RGBA got = at(img, x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(colour));
  CHECK(close(got, colour));
}

void expectAll(
    const ReadbackImage& img, std::initializer_list<std::pair<double, double>> points,
    const RGBA& colour)
{
  for(const auto& [x, y] : points)
    expect(img, x, y, colour);
}
}

TEST_CASE(
    "scene TLAS: the node traces the preprocessor's structure, one instance per draw",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& ph = phase(out, "first");

  // A, draw 0, at (-1, 0), a square of side 1.
  expectAll(ph.img, {{-1., 0.}, {-1.4, 0.4}, {-0.6, -0.4}, {-1.4, -0.4}}, kRed);
  // B, draw 1, at (1.2, 0.8), a square of side 0.5.
  expectAll(ph.img, {{1.2, 0.8}, {1.05, 0.65}, {1.35, 0.95}}, kGreen);
  // Not where their vertices are, nor anywhere else.
  expectAll(ph.img, {{0., 0.}, {1.2, -0.8}, {-1., 1.2}, {1., 0.}, {-1.8, 0.}, {1.2, 0.3}}, kMiss);

  // The structure is the preprocessor's, and the node made none.
  CHECK(ph.published);
  CHECK(ph.node.publishedStructures == 1);
  CHECK(ph.node.blasCount == 0);
  CHECK(ph.node.blasBuilds == 0);
  CHECK(ph.node.gpuCopies == 0);
  CHECK(ph.node.cpuUploads == 0);
  CHECK(ph.node.skippedTraces == 0);
  CHECK(ph.tlasInstances == 2);

  // Two meshes: two bottom levels, built once over five frames, from two
  // copied ranges each (positions, indices). One top level build.
  CHECK(ph.scene.exists);
  CHECK(ph.scene.blasCount == 2);
  CHECK(ph.scene.blasBuilds == 2);
  CHECK(ph.scene.blasRefits == 0);
  CHECK(ph.scene.copies == 4);
  CHECK(ph.scene.blasBytes > 0);
  CHECK(ph.tlasBuilds == 1);
}

TEST_CASE(
    "scene TLAS: a transform changes the picture and builds no bottom level",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& first = phase(out, "first");
  const Phase& moved = phase(out, "moved");

  // B at (1.2, -0.8).
  expectAll(moved.img, {{1.2, -0.8}, {1.05, -0.95}, {1.35, -0.65}}, kGreen);
  expect(moved.img, 1.2, 0.8, kMiss);
  expect(moved.img, -1., 0., kRed);

  // Zero bottom level builds, no copy, one more top level build, and the
  // geometry was not published again.
  CHECK(moved.scene.blasBuilds == first.scene.blasBuilds);
  CHECK(moved.scene.blasRefits == 0);
  CHECK(moved.scene.copies == first.scene.copies);
  CHECK(moved.scene.blasCount == 2);
  CHECK(moved.tlasBuilds == first.tlasBuilds + 1);
  CHECK(moved.meshList == first.meshList);
  CHECK(moved.publishedStruct == first.publishedStruct);
  CHECK(moved.node.skippedTraces == 0);
  CHECK(moved.node.traces == first.node.traces + 3);
}

TEST_CASE(
    "scene TLAS: frames in which the scene does not change record nothing for it",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& moved = phase(out, "moved");
  const Phase& still = phase(out, "still");

  CHECK(still.tlasBuilds == moved.tlasBuilds);
  CHECK(still.scene.blasBuilds == moved.scene.blasBuilds);
  CHECK(still.scene.copies == moved.scene.copies);
  // The node traced four more frames; each of them opened one native
  // section, the node's own: the preprocessor opened none.
  CHECK(still.node.traces == moved.node.traces + 4);
  CHECK(still.nativeSections == moved.nativeSections + 4);
  CHECK(still.node.skippedTraces == 0);
  expect(still.img, 1.2, -0.8, kGreen);
  expect(still.img, -1., 0., kRed);
}

TEST_CASE(
    "scene TLAS: two draws of one mesh share its bottom level",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& moved = phase(out, "moved");
  const Phase& shared = phase(out, "shared");

  // The third draw: A at (0.2, 1.3), half size: a square of side 0.5.
  expectAll(shared.img, {{0.2, 1.3}, {0.05, 1.15}, {0.35, 1.45}}, kBlue);
  expect(shared.img, -1., 0., kRed);
  expect(shared.img, 1.2, -0.8, kGreen);
  // A's size there is half: what its full size would cover is not hit.
  expect(shared.img, 0.6, 1.3, kMiss);
  expect(shared.img, -0.2, 1.3, kMiss);

  CHECK(shared.tlasInstances == 3);
  CHECK(shared.scene.blasCount == 2);
  CHECK(shared.scene.blasBuilds == moved.scene.blasBuilds);
  CHECK(shared.scene.copies == moved.scene.copies);
}

TEST_CASE(
    "scene TLAS: a new mesh costs one bottom level, a removed draw none",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& shared = phase(out, "shared");
  const Phase& added = phase(out, "added");

  // C, a triangle, at (-1, -1.3): draw 3.
  expect(added.img, -1., -1.4, kBlue);
  expect(added.img, 0.2, 1.3, kBlue);
  expect(added.img, -1., 0., kRed);
  expect(added.img, 1.2, -0.8, kGreen);
  CHECK(added.tlasInstances == 4);
  CHECK(added.scene.blasCount == 3);
  CHECK(added.scene.blasBuilds == shared.scene.blasBuilds + 1);
  CHECK(added.scene.copies == shared.scene.copies + 2);

  // B's draw removed: A's second draw is now draw 1, C draw 2.
  const Phase& removed = phase(out, "removed");
  expect(removed.img, -1., 0., kRed);
  expect(removed.img, 0.2, 1.3, kGreen);
  expect(removed.img, -1., -1.4, kBlue);
  expect(removed.img, 1.2, -0.8, kMiss);
  CHECK(removed.tlasInstances == 3);
  CHECK(removed.scene.blasBuilds == added.scene.blasBuilds);
  CHECK(removed.meshList != added.meshList);
  // B's slab had not been used by a draw for longer than the slabs' grace
  // period when this rebuild swept them: its bottom level went with it.
  CHECK(removed.scene.blasCount == 2);
  CHECK(removed.scene.blasEvictions == added.scene.blasEvictions + 1);
}

TEST_CASE(
    "scene TLAS: a mesh replaced under its id is built again",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& removed = phase(out, "removed");
  const Phase& replaced = phase(out, "replaced");

  // A is now a triangle (-0.5, -0.5), (0.5, -0.5), (0, 0.5) around (-1, 0):
  // the corners of the square it was are not hit any more.
  expect(replaced.img, -1., -0.2, kRed);
  expect(replaced.img, -1., 0.2, kRed);
  expect(replaced.img, -1.4, 0.4, kMiss);
  expect(replaced.img, -0.6, 0.4, kMiss);
  // Its second draw too, at half size around (0.2, 1.3).
  expect(replaced.img, 0.2, 1.2, kGreen);
  expect(replaced.img, 0.05, 1.5, kMiss);
  expect(replaced.img, -1., -1.4, kBlue);
  // B again, draw 3.
  expect(replaced.img, 1.2, 0.8, kBlue);

  // One build for the new A, whose old structure went with its slab, and
  // one for B, whose structure had gone with its slab earlier.
  CHECK(replaced.scene.blasBuilds == removed.scene.blasBuilds + 2);
  CHECK(replaced.scene.blasCount == 3);
  CHECK(replaced.scene.blasEvictions == removed.scene.blasEvictions + 1);
  CHECK(replaced.tlasInstances == 4);
}

TEST_CASE(
    "scene TLAS: the consumer disconnected and connected again while the graph runs",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& replaced = phase(out, "replaced");
  const Phase& off = phase(out, "disconnected");

  // Without a geometry the node traces an empty structure of its own.
  expectAll(off.img, {{-1., -0.2}, {0.2, 1.2}, {-1., -1.4}, {0., 0.}}, kMiss);
  CHECK_FALSE(off.published);
  CHECK(off.node.publishedStructures == 0);
  // Nothing asks any more: the registry holds no structure.
  CHECK_FALSE(off.scene.exists);
  CHECK(off.scene.blasCount == 0);

  const Phase& on = phase(out, "reconnected");
  expect(on.img, -1., -0.2, kRed);
  expect(on.img, 0.2, 1.2, kGreen);
  expect(on.img, -1., -1.4, kBlue);
  expect(on.img, -1.4, 0.4, kMiss);
  CHECK(on.published);
  CHECK(on.node.publishedStructures == 1);
  expect(on.img, 1.2, 0.8, kBlue);
  CHECK(on.tlasInstances == 4);
  // Built again from the arena, once: three meshes, in a new cache.
  CHECK(on.scene.exists);
  CHECK(on.scene.generation == replaced.scene.generation + 1);
  CHECK(on.scene.blasCount == 3);
  CHECK(on.scene.blasBuilds == 3);
  CHECK(on.scene.copies == 6);
  CHECK(on.tlasBuilds == 1);
}

TEST_CASE(
    "scene TLAS: a resized output keeps the structures",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& before = phase(out, "reconnected");
  const Phase& resized = phase(out, "resized", 96, 96);

  expect(resized.img, -1., -0.2, kRed);
  expect(resized.img, 0.2, 1.2, kGreen);
  expect(resized.img, -1., -1.4, kBlue);
  expect(resized.img, -1.4, 0.4, kMiss);
  expect(resized.img, 0., 0., kMiss);
  expect(resized.img, 1.2, 0.8, kBlue);

  // The list rebuilt what follows the output's size, the node among it; the
  // preprocessor and its top level are the ones from before, and nothing was
  // built for the resize.
  CHECK(resized.published);
  CHECK(resized.publishedStruct == before.publishedStruct);
  CHECK(resized.tlasBuilds == before.tlasBuilds);
  CHECK(resized.tlasInstances == 4);
  CHECK(resized.scene.exists);
  CHECK(resized.scene.generation == before.scene.generation);
  CHECK(resized.scene.blasCount == 3);
  CHECK(resized.scene.blasBuilds == before.scene.blasBuilds);
  CHECK(resized.scene.copies == before.scene.copies);
  CHECK(resized.scene.blasEvictions == before.scene.blasEvictions);

  // And it goes on working: C moves to (1, -1.3).
  const Phase& moved = phase(out, "resized-moved", 96, 96);
  expect(moved.img, 1., -1.4, kBlue);
  expect(moved.img, -1., -1.4, kMiss);
  expect(moved.img, -1., -0.2, kRed);
  CHECK(moved.scene.blasBuilds == before.scene.blasBuilds);
  CHECK(moved.tlasBuilds == before.tlasBuilds + 1);
}

TEST_CASE(
    "scene TLAS: a rebuilt render list keeps the bottom levels",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  const Phase& before = phase(out, "resized-moved", 96, 96);
  const Phase& rebuilt = phase(out, "rebuilt", 96, 96);

  expect(rebuilt.img, -1., -0.2, kRed);
  expect(rebuilt.img, 0.2, 1.2, kGreen);
  expect(rebuilt.img, 1., -1.4, kBlue);
  expect(rebuilt.img, 1.2, 0.8, kBlue);
  expect(rebuilt.img, -1.4, 0.4, kMiss);
  expect(rebuilt.img, -1., -1.4, kMiss);

  // Every renderer was released and initialised again: a new top level,
  // built once. The registry outlived that, and the cache of bottom levels
  // in it: the same cache, and not one build or copy more.
  CHECK(rebuilt.published);
  CHECK(rebuilt.tlasBuilds == 1);
  CHECK(rebuilt.tlasInstances == 4);
  CHECK(rebuilt.scene.exists);
  CHECK(rebuilt.scene.generation == before.scene.generation);
  CHECK(rebuilt.scene.blasCount == 3);
  CHECK(rebuilt.scene.blasBuilds == before.scene.blasBuilds);
  CHECK(rebuilt.scene.copies == before.scene.copies);
  CHECK(rebuilt.scene.blasEvictions == before.scene.blasEvictions);
  CHECK(rebuilt.node.skippedTraces == 0);

  // And it goes on working: C moves back to (-1, -1.3).
  const Phase& moved = phase(out, "rebuilt-moved", 96, 96);
  expect(moved.img, -1., -1.4, kBlue);
  expect(moved.img, 1., -1.4, kMiss);
  expect(moved.img, -1., -0.2, kRed);
  CHECK(moved.scene.blasBuilds == before.scene.blasBuilds);
  CHECK(moved.scene.generation == before.scene.generation);
  CHECK(moved.tlasBuilds == 2);
}

TEST_CASE(
    "scene TLAS: no validation message, nothing left in a retire queue",
    "[gfx][rt][scene][tlas][vulkan]")
{
  const Out& out = required();
  // What is left in a retire queue is checked below whatever listens.
  checkNoValidationMessage(out.validation);
  CHECK(leakedObjects().load() == 0);
  // No frame was skipped anywhere along the way.
  for(const auto& [name, ph] : out.phase)
  {
    INFO(name);
    CHECK(ph.node.skippedTraces == 0);
    CHECK(ph.node.refusal.empty());
  }
}

// -----------------------------------------------------------------------------
// A graph in which nothing traces rays.

namespace
{
struct Plain
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  std::string backend;
  ReadbackImage img;
  bool hasGeometry{};
  bool table{};
  std::size_t structures{};
  SceneStats scene;
  bool rayTracingCreated{};
  uint64_t sectionsBefore{}, sectionsAfter{};
  int requesters{};
};

Plain runPlain(score::gfx::GraphicsApi api)
{
  Plain out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const World world;
    auto scene = std::make_unique<scene::StaticSceneNode>(
        world.scene({{world.a, {-1.f, 0.f, 0.f}}, {world.b, {1.2f, 0.8f, 0.f}}}, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus("guide-rawraster-scene.vs"), corpus("guide-rawraster-scene.fs"));
    if(sceneIdx < 0 || flat < 0 || raster < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    out.requesters = score::gfx::sceneTlasRequesterCount();
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    out.sectionsBefore = score::gfx::rtNativeSectionCount();
#endif
    p.render(4);
    // A transform, a draw added: everything the preprocessor does for a
    // scene that changes.
    sceneNode->state
        = world.scene({{world.a, {-1.f, 0.f, 0.f}}, {world.b, {1.2f, -0.8f, 0.f}}}, 2);
    p.render(3);
    sceneNode->state = world.scene(
        {{world.a, {-1.f, 0.f, 0.f}}, {world.b, {1.2f, -0.8f, 0.f}}, {world.c, {0.f, 1.f, 0.f}}},
        3);
    p.render(3);
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    out.sectionsAfter = score::gfx::rtNativeSectionCount();
#endif
    out.img = p.readback(sink);
    if(const auto* g = receivedGeometry(*p.isf(raster)))
    {
      out.hasGeometry = true;
      out.table = g->find_auxiliary("scene_rt_draws") != nullptr;
      out.structures = g->auxiliary_acceleration_structures.size();
    }
    out.scene = sceneStats(*p.isf(raster));
    if(auto [rl, r] = rendererOf(*p.isf(raster)); rl)
      out.rayTracingCreated = rl->rayTracingIfCreated() != nullptr;
  });
  return out;
}
}

TEST_CASE(
    "a graph without a ray tracing consumer makes nothing for ray tracing",
    "[gfx][rt][scene][tlas]")
{
  REQUIRE_FALSE(platform_backends().empty());
  static const Plain out = runPlain(platform_backends().front());
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("backend: " << out.backend);

  // No node asks.
  CHECK(out.requesters == 0);
  // The geometry carries no structure and no per-draw table.
  REQUIRE(out.hasGeometry);
  CHECK(out.structures == 0);
  CHECK_FALSE(out.table);
  // The registry never made the cache of bottom levels, the render list
  // never made its native device and retire queue, and no native section
  // was opened in ten frames of a changing scene.
  CHECK_FALSE(out.scene.exists);
  CHECK(out.scene.blasCount == 0);
  CHECK(out.scene.blasBuilds == 0);
  CHECK_FALSE(out.rayTracingCreated);
  CHECK(out.sectionsAfter == out.sectionsBefore);
  REQUIRE(out.img.valid());
}

// -----------------------------------------------------------------------------
// Not a test: what a larger scene costs. Hidden; run with "[.measure]".
// 200 meshes of 8,192 triangles each, 2,000 draws (ten of each mesh).

TEST_CASE("scene TLAS: timings of a 2,000 draw scene", "[.measure][gfx][rt][scene]")
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("Vulkan only");

  constexpr int kMeshes = 200;
  constexpr int kGrid = 64;
  constexpr int kCopies = 10;
  std::string err;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    auto material = makeMaterial(0xB16001);
    std::vector<ossia::mesh_component_ptr> meshes;
    for(int m = 0; m < kMeshes; m++)
    {
      MeshData d;
      for(int y = 0; y <= kGrid; y++)
        for(int x = 0; x <= kGrid; x++)
        {
          d.positions.insert(
              d.positions.end(),
              {float(x) / kGrid * 0.1f - 0.05f, float(y) / kGrid * 0.1f - 0.05f,
               0.002f * float((x * 7 + y * 13 + m) % 5)});
          d.normals.insert(d.normals.end(), {0.f, 0.f, 1.f});
          d.uvs.insert(d.uvs.end(), {float(x) / kGrid, float(y) / kGrid});
        }
      for(int y = 0; y < kGrid; y++)
        for(int x = 0; x < kGrid; x++)
        {
          const uint32_t a = uint32_t(y * (kGrid + 1) + x);
          const uint32_t b = a + 1, c = a + kGrid + 1, e = c + 1;
          d.indices.insert(d.indices.end(), {a, b, e, a, e, c});
        }
      meshes.push_back(makeMesh(d, 0xB16100 + m, material));
    }
    const auto state = [&](int64_t version, float shift) {
      std::vector<Placement> pl;
      for(int k = 0; k < kCopies; k++)
        for(int m = 0; m < kMeshes; m++)
        {
          const int i = k * kMeshes + m;
          pl.push_back(
              {meshes[m],
               {float(i % 50) * 0.08f - 2.f + shift, float(i / 50) * 0.1f - 2.f, 0.f}});
        }
      return makeScene(pl, {material}, version);
    };

    GfxPipeline p;
    auto scene = std::make_unique<scene::StaticSceneNode>(state(1, 0.f));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rtn-camera.rt"));
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({512, 512});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.create(score::gfx::Vulkan) || !rtUnavailable(p).empty())
    {
      err = "no device that traces";
      return;
    }
    const auto ms = [&](int frames, auto&& before) {
      double best = 1e9, total = 0;
      for(int i = 0; i < frames; i++)
      {
        before(i);
        const auto t0 = std::chrono::steady_clock::now();
        p.render(1);
        const double t
            = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                  .count();
        best = std::min(best, t);
        total += t;
      }
      return std::pair{best, total / frames};
    };

    const auto first = ms(1, [](int) {});
    const auto second = ms(1, [](int) {});
    const auto still = ms(30, [](int) {});
    int64_t version = 1;
    const auto moving = ms(30, [&](int i) {
      sceneNode->state = state(++version, 0.001f * float(i + 1));
    });
    const auto stats = sceneStats(*p.isf(node));
    const auto nodeStats = rtStats(*p.isf(node));
    uint32_t instances = 0;
    uint64_t tlasBuilds = 0;
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(*p.isf(node)))
    {
      instances = tlas->instanceCount;
      tlasBuilds = tlas->builds;
    }
#endif
    WARN(
        "draws " << kMeshes * kCopies << ", meshes " << kMeshes << ", triangles per mesh "
                 << kGrid * kGrid * 2 << "\n"
                 << "bottom levels " << stats.blasCount << ", builds " << stats.blasBuilds
                 << ", copy regions " << stats.copies << ", storage "
                 << double(stats.blasBytes) / (1024. * 1024.) << " MiB, staging "
                 << double(stats.stagingBytes) / (1024. * 1024.) << " MiB\n"
                 << "instances " << instances << ", top level builds " << tlasBuilds
                 << ", traces " << nodeStats.traces << ", skipped "
                 << nodeStats.skippedTraces << "\n"
                 << "frame 1 (flatten, uploads, every bottom level, top level, trace): "
                 << first.first << " ms\n"
                 << "frame 2: " << second.first << " ms\n"
                 << "a frame in which nothing changes, best / mean of 30: " << still.first
                 << " / " << still.second << " ms\n"
                 << "a frame in which every transform changes (flatten, per-draw "
                    "upload, top level of "
                 << instances << " instances), best / mean of 30: " << moving.first << " / "
                 << moving.second << " ms");
  });
  INFO(err);
  CHECK(err.empty());
}
