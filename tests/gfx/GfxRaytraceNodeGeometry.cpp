// RenderedRawRaytracePipelineNode: the geometry it receives becomes
// acceleration structures, and the picture follows.
//
// Every case wires a geometry producer to the node's Geometry input, the
// node to an offscreen sink, renders, and looks at read-back pixels whose
// colour follows from where the triangles are: rtn-basic.rt traces
// orthographic rays along +z over [-2, 2]^2, white where they hit (the
// default tint and gain), dark blue where they miss.
//
//   - triangles in CPU buffers, indexed and not;
//   - triangles in QRhi buffers, which have no device address and are copied
//     on the GPU;
//   - a geometry produced by a compute shader (syn-geo-producer.cs);
//   - two meshes told apart by gl_InstanceCustomIndexEXT;
//   - a mesh that moves, in new buffers and in the same ones, on the CPU and
//     on the GPU; a mesh whose vertex count changes; a mesh list that grows
//     and shrinks;
//   - the geometry cable removed (every ray misses) and put back;
//   - the node's model transform moving the instances;
//   - how many builds each of those cost (Stats);
//   - a mesh that reaches the node through Merge Geometries or a compute
//     filter: its buffers are marked in the frames they are written and in
//     no other, with and without a rasterizer reading the same geometry.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"

#include <Gfx/Graph/BufferWriteSerial.hpp>
#include <Gfx/Graph/MergeGeometriesNode.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, ReadbackImage> img;
  ossia::flat_map<std::string, Stats> stats;
};

// A source feeding rtn-basic.rt feeding one sink.
struct Graph
{
  GfxPipeline p;
  GeometrySourceNode* source{};
  int sourceIdx{-1};
  int node{-1};
  int sink{-1};

  bool build(std::vector<TriMesh> meshes, bool gpu, score::gfx::GraphicsApi be, Out& out)
  {
    auto src = std::make_unique<GeometrySourceNode>(std::move(meshes), gpu);
    source = src.get();
    sourceIdx = p.addNode(std::move(src));
    node = p.addRaytrace(fixture("rtn-basic.rt"));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
    sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    return start(be, out);
  }

  bool start(score::gfx::GraphicsApi be, Out& out)
  {
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return false;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return false;
    }
    return true;
  }

  void grab(Out& out, const std::string& name)
  {
    out.img[name] = p.readback(sink);
    out.stats[name] = rtStats(*p.isf(node));
  }
};

template <typename F>
Out run(F&& scenario)
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app(
      [&](const score::GUIApplicationContext&) { scenario(out); });
  return out;
}

score::gfx::GraphicsApi vulkanOrSkip()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  return score::gfx::Vulkan;
}

void require(const Out& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
}

const ReadbackImage& image(const Out& out, const char* name)
{
  const auto it = out.img.find(name);
  REQUIRE(it != out.img.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  const auto st = out.stats.find(name);
  REQUIRE(st != out.stats.end());
  INFO("refusal: " << st->second.refusal);
  REQUIRE(st->second.refusal.empty());
  return it->second;
}

// The rectangle every single-mesh case starts with: x in [-0.5, 1.5],
// y in [-1.25, -0.25]. Nowhere symmetric, so a mirrored or transposed
// picture fails.
TriMesh home(bool indexed = true)
{
  return indexed ? rect(0.5f, -0.75f, 1.f, 0.5f) : rectSoup(0.5f, -0.75f, 1.f, 0.5f);
}

// A rectangle centred on (cx, cy), half extents (1, 0.5), and nothing else.
void checkRect(const ReadbackImage& img, double cx, double cy, const RGBA& colour = kWhite)
{
  for(const auto& [dx, dy] : std::initializer_list<std::pair<double, double>>{
          {0., 0.}, {-0.9, -0.4}, {0.9, -0.4}, {0.9, 0.4}, {-0.9, 0.4}})
    check(img, cx + dx, cy + dy, colour);
  for(const auto& [dx, dy] : std::initializer_list<std::pair<double, double>>{
          {-1.1, 0.}, {1.1, 0.}, {0., -0.6}, {0., 0.6}, {1.1, 0.6}, {-1.1, -0.6}})
  {
    const double x = cx + dx, y = cy + dy;
    if(x > -2. && x < 2. && y > -2. && y < 2.)
      check(img, x, y, kMiss);
  }
}

void checkAllMiss(const ReadbackImage& img)
{
  for(int y = 2; y < H; y += 6)
    for(int x = 2; x < W; x += 6)
    {
      const RGBA got = pixel(img, x, y);
      INFO("pixel (" << x << ", " << y << "): got " << str(got));
      CHECK(close(got, kMiss));
    }
}
}

TEST_CASE("ray tracing node: a mesh in CPU buffers", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool indexed = GENERATE(true, false);
  CAPTURE(indexed);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home(indexed)}, false, be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame");
  });
  require(out);

  const auto& img = image(out, "frame");
  checkRect(img, 0.5, -0.75);
  // And the other half of the view, where the mirror image would be.
  check(img, 0.5, 0.75, kMiss);
  check(img, -0.5, 0.75, kMiss);
  check(img, -1.5, -0.75, kMiss);

  // The stages came from the modules next to the fixture; the buffers were
  // copied once, the structures built once, and four frames traced.
  const Stats& st = out.stats.at("frame");
  CHECK(st.precompiledStages == 3);
  CHECK(st.compiledStages == 0);
  CHECK(st.cpuUploads == 1);
  CHECK(st.gpuCopies == 0);
  CHECK(st.blasBuilds == 1);
  CHECK(st.tlasBuilds == 1);
  CHECK(st.traces == 4);
  CHECK(st.blasCount == 1);
  CHECK(st.instanceCount == 1);
}

TEST_CASE("ray tracing node: GPU time of the trace and of the builds", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  // With the timer off (the negative control) nothing is measured.
  const bool timed = GENERATE(true, false);
  CAPTURE(timed);
  if(timed)
    qunsetenv("SCORE_RT_NO_GPU_TIMING");
  else
    qputenv("SCORE_RT_NO_GPU_TIMING", "1");
  const Out out = run([&](Out& out) {
    Graph g;
    // QRhi buffers: the structures are built again in every frame.
    if(!g.build({home(true)}, true, be, out))
      return;
    // The timestamps of a frame are read when its slot comes round again.
    g.p.render(12);
    g.grab(out, "frame");
  });
  qunsetenv("SCORE_RT_NO_GPU_TIMING");
  require(out);
  checkRect(image(out, "frame"), 0.5, -0.75);

  const Stats& st = out.stats.at("frame");
  CHECK(st.traces == 12);
  if(timed)
  {
    CHECK(st.gpuTimedFrames >= 6);
    CHECK(st.traceGpuMs > 0.);
    CHECK(st.accelGpuMs > 0.);
    // A 64 x 64 picture of one rectangle: milliseconds at the very most.
    CHECK(st.traceGpuMs < 50.);
    CHECK(st.accelGpuMs < 50.);
  }
  else
  {
    CHECK(st.gpuTimedFrames == 0);
    CHECK(st.traceGpuMs == 0.);
    CHECK(st.accelGpuMs == 0.);
  }
}

TEST_CASE("ray tracing node: a mesh in QRhi buffers", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool indexed = GENERATE(true, false);
  CAPTURE(indexed);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home(indexed)}, true, be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame");
  });
  require(out);

  checkRect(image(out, "frame"), 0.5, -0.75);
  check(image(out, "frame"), 0.5, 0.75, kMiss);

  const Stats& st = out.stats.at("frame");
  CHECK(st.cpuUploads == 0);
  if(score::gfx::qrhiHasBufferWriteSerial<>)
  {
    // QRhi tracks the writes of every buffer in this build: uploaded once,
    // copied and built once.
    CHECK(st.gpuCopies == (indexed ? 2u : 1u));
    CHECK(st.blasBuilds == 1);
    CHECK(st.tlasBuilds == 1);
  }
  else
  {
    // Nothing says whether a GPU buffer was rewritten: copied and built again
    // every frame.
    CHECK(st.gpuCopies == (indexed ? 8u : 4u));
    CHECK(st.blasBuilds == 4);
    CHECK(st.tlasBuilds == 4);
  }
  CHECK(st.traces == 4);
}

TEST_CASE("ray tracing node: a geometry produced by a compute shader", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    const int producer = g.p.addCsf(corpus("syn-geo-producer.cs"));
    g.node = g.p.addRaytrace(fixture("rtn-basic.rt"));
    if(producer < 0 || g.node < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.p.wire(g.p.geometryOut(producer, 0), g.p.geometryIn(g.node, 0));
    g.sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(g.sink));
    if(!g.start(be, out))
      return;
    g.p.render(4);
    g.grab(out, "frame");
  });
  require(out);

  // The producer's triangle: (-1, -1), (3, -1), (-1, 3), vec4 positions
  // without indices. In the view it is x > -1, y > -1, x + y < 2.
  const auto& img = image(out, "frame");
  for(const auto& [x, y] : std::initializer_list<std::pair<double, double>>{
          {0., 0.}, {-0.9, -0.9}, {1.5, -0.5}, {-0.5, 1.5}, {0.9, 0.9}, {1.9, -0.9},
          {-0.9, 1.9}})
    check(img, x, y, kWhite);
  for(const auto& [x, y] : std::initializer_list<std::pair<double, double>>{
          {1.1, 1.1}, {1.5, 1.5}, {-1.5, 0.}, {0., -1.5}, {-1.5, -1.5}, {1.9, 0.3},
          {-1.1, 1.9}})
    check(img, x, y, kMiss);

  const Stats& st = out.stats.at("frame");
  CHECK(st.gpuCopies >= 1);
  CHECK(st.blasCount == 1);
}

TEST_CASE("ray tracing node: two meshes, two custom indices", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out out = run([&](Out& out) {
    Graph g;
    // Mesh 0 on the left, mesh 1 on the right and lower.
    if(!g.build(
           {rect(-1.f, 0.f, 0.5f, 1.f), rect(1.f, 0.5f, 0.5f, 1.f)}, gpu, be, out))
      return;
    // mode 3: the colour is the instance's custom index.
    setControl(*g.p.isf(g.node), nth_control_input(*g.p.isf(g.node), 2), 3);
    g.p.render(4);
    g.grab(out, "frame");
  });
  require(out);

  const auto& img = image(out, "frame");
  // Mesh 0: x in [-1.5, -0.5], y in [-1, 1]. Red.
  check(img, -1., 0., kRed);
  check(img, -1.4, -0.9, kRed);
  check(img, -0.6, 0.9, kRed);
  // Mesh 1: x in [0.5, 1.5], y in [-0.5, 1.5]. Green.
  check(img, 1., 0.5, kGreen);
  check(img, 0.6, -0.4, kGreen);
  check(img, 1.4, 1.4, kGreen);
  // Around them.
  check(img, 0., 0., kMiss);
  check(img, -1., 1.2, kMiss);
  check(img, 1., -0.7, kMiss);
  check(img, 1., 1.7, kMiss);
  check(img, -1.8, 0., kMiss);

  CHECK(out.stats.at("frame").blasCount == 2);
  CHECK(out.stats.at("frame").instanceCount == 2);
}

TEST_CASE(
    "ray tracing node: the points and lines of a batch are not traced",
    "[gfx][rt][node][topology][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({rect(0.f, 0.f, 1.5f, 1.5f)}, gpu, be, out))
      return;
    // The half of the rectangle below its diagonal is a triangle, the
    // indices of the other are three points.
    g.source->commandTopologies = {ossia::geometry::triangles, ossia::geometry::points};
    g.source->changed();
    g.p.render(4);
    g.grab(out, "frame");
  });
  require(out);

  const auto& img = image(out, "frame");
  check(img, 1., -1., kWhite);
  check(img, -1., 1., kMiss);
  CHECK(out.stats.at("frame").blasCount == 1);
}

TEST_CASE("ray tracing node: a mesh that moves", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  // New buffers each time, or the same ones rewritten.
  const bool gpu = GENERATE(false, true);
  const bool inPlace = GENERATE(false, true);
  CAPTURE(gpu, inPlace);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home()}, gpu, be, out))
      return;
    g.source->inPlace = inPlace;
    g.p.render(3);
    g.grab(out, "home");

    // To the left and up... in the world: y grows downwards in the picture.
    g.source->meshes = {rect(-0.75f, 1.f, 1.f, 0.5f)};
    g.source->changed();
    g.p.render(1);
    g.grab(out, "moved");
    // Nothing changes: nothing is built for a CPU mesh.
    g.p.render(3);
    g.grab(out, "still");

    g.source->meshes = {home()};
    g.source->changed();
    g.p.render(1);
    g.grab(out, "back");
  });
  require(out);

  checkRect(image(out, "home"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  check(image(out, "moved"), 0.5, -0.75, kMiss);
  checkRect(image(out, "still"), -0.75, 1.);
  checkRect(image(out, "back"), 0.5, -0.75);
  check(image(out, "back"), -0.75, 1., kMiss);

  if(!gpu)
  {
    // One copy and one build per change, none in between.
    CHECK(out.stats.at("home").blasBuilds == 1);
    CHECK(out.stats.at("moved").blasBuilds == 2);
    CHECK(out.stats.at("still").blasBuilds == 2);
    CHECK(out.stats.at("back").blasBuilds == 3);
    CHECK(out.stats.at("still").tlasBuilds == 2);
    CHECK(out.stats.at("back").cpuUploads == 3);
  }
  else if(score::gfx::qrhiHasBufferWriteSerial<>)
  {
    // QRhi tracks the writes of every buffer in this build: as the CPU mesh,
    // one build per change.
    CHECK(out.stats.at("home").blasBuilds == 1);
    CHECK(out.stats.at("moved").blasBuilds == 2);
    CHECK(out.stats.at("still").blasBuilds == 2);
    CHECK(out.stats.at("back").blasBuilds == 3);
    CHECK(out.stats.at("still").tlasBuilds == 2);
  }
  else
  {
    CHECK(out.stats.at("back").blasBuilds == 8);
    CHECK(out.stats.at("back").tlasBuilds == 8);
  }
}

TEST_CASE(
    "ray tracing node: a mesh list rewritten in place is left as its producer made it",
    "[gfx][rt][node][vulkan]")
{
  // The mesh list is shared with every other consumer of the geometry: a
  // rasterizer takes a moved change counter for another geometry and builds
  // its pipelines again, and reads the marks of the buffers to upload them.
  // The node follows the rewrites without touching either.
  const auto be = vulkanOrSkip();
  int64_t indexBefore{-1}, indexAfter{-2};
  bool sameList{}, marked{};
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home()}, false, be, out))
      return;
    g.source->inPlace = true;
    g.p.render(3);
    g.grab(out, "home");

    const GeometrySourceRenderer* producer{};
    for(auto& [rl, r] : g.source->renderedNodes)
      if(auto* p = dynamic_cast<GeometrySourceRenderer*>(r))
        producer = p;
    if(!producer || !producer->m_spec.meshes)
    {
      out.err = "the producer has no renderer";
      return;
    }
    const auto* list = producer->m_spec.meshes.get();
    indexBefore = list->dirty_index;

    g.source->meshes = {rect(-0.75f, 1.f, 1.f, 0.5f)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "moved");
    sameList = producer->m_spec.meshes.get() == list;
    indexAfter = producer->m_spec.meshes->dirty_index;
    for(const auto& m : producer->m_spec.meshes->meshes)
      for(const auto& b : m.buffers)
        marked |= b.dirty;

    // Rewritten again while the marks of the first time are still there.
    g.source->meshes = {home()};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "back");
    g.p.render(3);
    g.grab(out, "still");
  });
  require(out);

  checkRect(image(out, "home"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  checkRect(image(out, "back"), 0.5, -0.75);
  check(image(out, "back"), -0.75, 1., kMiss);

  REQUIRE(sameList);
  CHECK(indexAfter == indexBefore);
  CHECK(marked);
  // One build per rewrite, none in the frames where the marks merely stay.
  CHECK(out.stats.at("moved").blasBuilds == 2);
  CHECK(out.stats.at("back").blasBuilds == 3);
  CHECK(out.stats.at("still").blasBuilds == 3);
}

TEST_CASE("ray tracing node: a mesh whose vertex count changes", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home()}, gpu, be, out))
      return;
    g.p.render(3);
    g.grab(out, "one");

    // The same mesh with a second rectangle: eight vertices, twelve indices.
    TriMesh two = home();
    const TriMesh more = rect(-1.f, 1.f, 0.5f, 0.5f);
    two.positions.insert(two.positions.end(), more.positions.begin(), more.positions.end());
    for(uint32_t i : more.indices)
      two.indices.push_back(i + 4);
    g.source->meshes = {two};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "two");

    // Then a second mesh, and back to one.
    g.source->meshes = {home(), rect(-1.f, 1.f, 0.5f, 0.5f)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "two-meshes");

    g.source->meshes = {home()};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "one-again");
  });
  require(out);

  checkRect(image(out, "one"), 0.5, -0.75);
  check(image(out, "one"), -1., 1., kMiss);

  for(const char* name : {"two", "two-meshes"})
  {
    INFO(name);
    const auto& img = image(out, name);
    check(img, 0.5, -0.75, kWhite);
    check(img, 1.4, -0.3, kWhite);
    // The second rectangle: x in [-1.5, -0.5], y in [0.5, 1.5].
    check(img, -1., 1., kWhite);
    check(img, -1.4, 0.6, kWhite);
    check(img, -0.6, 1.4, kWhite);
    check(img, -1., 0.3, kMiss);
    check(img, -0.3, 1., kMiss);
    check(img, 0.5, 1., kMiss);
  }
  CHECK(out.stats.at("two").blasCount == 1);
  CHECK(out.stats.at("two-meshes").blasCount == 2);
  CHECK(out.stats.at("two-meshes").instanceCount == 2);

  checkRect(image(out, "one-again"), 0.5, -0.75);
  check(image(out, "one-again"), -1., 1., kMiss);
  CHECK(out.stats.at("one-again").blasCount == 1);
  CHECK(out.stats.at("one-again").instanceCount == 1);
}

TEST_CASE("ray tracing node: the geometry removed and put back", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home()}, gpu, be, out))
      return;
    g.p.render(3);
    g.grab(out, "with");

    g.p.removeEdgeIncremental(
        g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
    g.p.render(3);
    g.grab(out, "without");

    g.p.addEdgeIncremental(
        g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
    g.p.render(3);
    g.grab(out, "again");
  });
  require(out);

  checkRect(image(out, "with"), 0.5, -0.75);
  // No geometry: an empty top level, and the miss stage everywhere.
  checkAllMiss(image(out, "without"));
  CHECK(out.stats.at("without").blasCount == 0);
  CHECK(out.stats.at("without").instanceCount == 0);
  checkRect(image(out, "again"), 0.5, -0.75);
  CHECK(out.stats.at("again").blasCount == 1);
}

TEST_CASE("ray tracing node: no geometry at all", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    g.node = g.p.addRaytrace(fixture("rtn-basic.rt"));
    if(g.node < 0)
    {
      out.err = "node build failed: " + g.p.error();
      return;
    }
    g.sink = g.p.addSink({W, H});
    g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(g.sink));
    if(!g.start(be, out))
      return;
    g.p.render(3);
    g.grab(out, "frame");
  });
  require(out);
  checkAllMiss(image(out, "frame"));
  CHECK(out.stats.at("frame").traces == 3);
  CHECK(out.stats.at("frame").tlasBuilds == 1);
}

TEST_CASE("ray tracing node: the model transform moves the instances", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home()}, false, be, out))
      return;
    g.p.render(3);
    g.grab(out, "identity");

    // Column-major: a translation by (-1.25, 1.75, 0).
    ossia::transform3d t;
    t.matrix[12] = -1.25f;
    t.matrix[13] = 1.75f;
    if(auto* r = rtRenderer(*g.p.isf(g.node)))
      r->process(0, t);
    g.p.render(2);
    g.grab(out, "moved");
  });
  require(out);

  checkRect(image(out, "identity"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  check(image(out, "moved"), 0.5, -0.75, kMiss);
  // The triangles did not change: the top level alone was built again.
  CHECK(out.stats.at("moved").blasBuilds == 1);
  CHECK(out.stats.at("moved").cpuUploads == 1);
  CHECK(out.stats.at("moved").tlasBuilds == 2);
}

TEST_CASE("ray tracing node: a mesh that cannot be traced is left out", "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const auto defect = GENERATE(
      TriMesh::Strip, TriMesh::NoPosition, TriMesh::Vec2Positions, TriMesh::OddStride,
      TriMesh::ShortIndexBuffer, TriMesh::IndicesOnGpu, TriMesh::NegativePositionOffset,
      TriMesh::NegativeIndexOffset);
  CAPTURE(int(defect));
  std::vector<std::string> messages;
  const Out out = run([&](Out& out) {
    MessageCapture::start();
    {
      Graph g;
      // The sound rectangle, and one the node cannot make triangles of.
      TriMesh bad = rect(-0.75f, 1.f, 1.f, 0.5f);
      bad.defect = defect;
      if(g.build({home(), bad}, false, be, out))
      {
        g.p.render(3);
        g.grab(out, "first");
        g.p.render(3);
        g.grab(out, "later");
      }
    }
    MessageCapture::stop();
    messages = MessageCapture::nodeMessages();
  });
  require(out);

  // The sound mesh is traced; the other is nowhere, and costs nothing.
  for(const char* step : {"first", "later"})
  {
    checkRect(image(out, step), 0.5, -0.75);
    check(image(out, step), -0.75, 1., kMiss);
    CHECK(out.stats.at(step).blasCount == 1);
    CHECK(out.stats.at(step).instanceCount == 1);
    CHECK(out.stats.at(step).blasBuilds == 1);
  }

  // Said once, with the reason, and not again in the frames that follow.
  const char* reason = "";
  switch(defect)
  {
    case TriMesh::Strip:
      reason = "its topology is a triangle strip or fan";
      break;
    case TriMesh::NoPosition:
      reason = "it has no position attribute";
      break;
    case TriMesh::Vec2Positions:
      reason = "its positions are not vec3 or vec4";
      break;
    case TriMesh::OddStride:
      reason = "its position stride or offset is not a multiple of four bytes";
      break;
    case TriMesh::ShortIndexBuffer:
      reason = "its index buffer is missing or smaller than its index count";
      break;
    case TriMesh::IndicesOnGpu:
      reason = "its positions and indices are not both on the CPU or both on the GPU";
      break;
    case TriMesh::NegativePositionOffset:
      reason = "its position offset is negative";
      break;
    case TriMesh::NegativeIndexOffset:
      reason = "its index offset is negative";
      break;
    default:
      break;
  }
  std::size_t said = 0;
  for(const auto& m : messages)
  {
    INFO("message: " << m);
    if(m.find("is not traced") == std::string::npos)
      continue;
    said++;
    CHECK(m.find("mesh 1") != std::string::npos);
    CHECK(m.find(reason) != std::string::npos);
  }
  CHECK(said == 1);
}

TEST_CASE(
    "ray tracing node: a surface deformed in its QRhi buffer is updated in place",
    "[gfx][rt][node][vulkan]")
{
  // An indexed mesh whose positions are written and whose indices are known
  // not to have been: the same surface, deformed. Its bottom level is updated
  // where it is. That needs a QRhi that says when a buffer is written: without
  // it nothing tells the indices were left alone, and the mesh is built.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home(true)}, true, be, out))
      return;
    g.source->inPlace = true;
    g.source->rewriteIndices = false;
    g.p.render(3);
    g.grab(out, "home");

    g.source->meshes = {rect(-0.75f, 1.f, 1.f, 0.5f)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "moved");

    g.p.render(80);
    g.grab(out, "later");

    g.source->meshes = {home(true)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "back");
  });
  require(out);

  checkRect(image(out, "home"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  check(image(out, "moved"), 0.5, -0.75, kMiss);
  checkRect(image(out, "later"), -0.75, 1.);
  checkRect(image(out, "back"), 0.5, -0.75);
  check(image(out, "back"), -0.75, 1., kMiss);

  const Stats& home = out.stats.at("home");
  const Stats& moved = out.stats.at("moved");
  const Stats& later = out.stats.at("later");
  const Stats& back = out.stats.at("back");
  if(score::gfx::qrhiHasBufferWriteSerial<>)
  {
    // One update per change, nothing in the frames between.
    CHECK(home.blasBuilds == 1);
    CHECK(home.blasRefits == 0);
    CHECK(moved.blasBuilds == 2);
    CHECK(moved.blasRefits == 1);
    CHECK(later.blasBuilds == 2);
    CHECK(back.blasBuilds == 3);
    CHECK(back.blasRefits == 2);
  }
  else
  {
    CHECK(later.blasRefits == 0);
  }
}

TEST_CASE(
    "ray tracing node: triangles without indices rewritten in their QRhi buffer are built",
    "[gfx][rt][node][vulkan]")
{
  // No indices: independent triangles (a soup, particles), which go anywhere.
  // A structure updated over such a motion keeps the layout of where they
  // were and is many times slower to trace: it is built, as boxes are.
  const auto be = vulkanOrSkip();
  const Out out = run([&](Out& out) {
    Graph g;
    if(!g.build({home(false)}, true, be, out))
      return;
    g.source->inPlace = true;
    g.p.render(3);
    g.grab(out, "home");

    g.source->meshes = {rectSoup(-0.75f, 1.f, 1.f, 0.5f)};
    g.source->changed();
    g.p.render(2);
    g.grab(out, "moved");
  });
  require(out);

  checkRect(image(out, "home"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  check(image(out, "moved"), 0.5, -0.75, kMiss);
  CHECK(out.stats.at("home").blasRefits == 0);
  CHECK(out.stats.at("moved").blasRefits == 0);
  CHECK(out.stats.at("moved").blasBuilds > out.stats.at("home").blasBuilds);
}

TEST_CASE(
    "ray tracing node: the geometry leaves with the texture it published",
    "[gfx][rt][node][vulkan]")
{
  // rtn-aux-texture.rt shows on a hit a texture the geometry publishes by
  // name. Its producer owns it: when the cable goes, the producer's renderer
  // is released and the texture with it, and the node, which goes on tracing
  // without geometry, must not hold it any more.
  const auto be = vulkanOrSkip();
  std::vector<std::string> validation;
  const Out out = run([&](Out& out) {
    MessageCapture::start();
    {
      Graph g;
      auto src = std::make_unique<GeometrySourceNode>(std::vector<TriMesh>{home()}, false);
      src->textureName = "decal";
      src->textureColor = {0, 255, 0, 255};
      g.source = src.get();
      g.sourceIdx = g.p.addNode(std::move(src));
      g.node = g.p.addRaytrace(fixture("rtn-aux-texture.rt"));
      if(g.sourceIdx < 0 || g.node < 0)
      {
        out.err = "node build failed: " + g.p.error();
      }
      else
      {
        g.p.wire(g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
        g.sink = g.p.addSink({W, H});
        g.p.wire(g.p.imageOut(g.node, 0), g.p.sinkInput(g.sink));
        if(g.start(be, out))
        {
          g.p.render(3);
          g.grab(out, "with");

          g.p.removeEdgeIncremental(
              g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
          g.p.render(4);
          g.grab(out, "without");

          g.p.addEdgeIncremental(
              g.p.nodeGeometryOut(g.sourceIdx, 0), g.p.geometryIn(g.node, 0));
          g.p.render(3);
          g.grab(out, "again");
        }
      }
    }
    MessageCapture::stop();
    validation = MessageCapture::validationMessages();
  });
  require(out);

  // The texture's colour where the rectangle is.
  checkRect(image(out, "with"), 0.5, -0.75, kGreen);
  // No geometry: nothing to hit, and nothing bound that is gone.
  checkAllMiss(image(out, "without"));
  CHECK(out.stats.at("without").blasCount == 0);
  CHECK(out.stats.at("without").traces >= 4);
  // The texture of the producer's new renderer.
  checkRect(image(out, "again"), 0.5, -0.75, kGreen);
  for(const auto& m : validation)
    INFO("validation: " << m);
  CHECK(validation.empty());
}

namespace
{
// What the mesh goes through between its producer and the node.
enum class Via
{
  Nothing,
  // Merge Geometries, the input passed as it is, in its own buffers.
  MergeShared,
  // Merge Geometries with a transform: the positions are copied and moved.
  MergeBaked,
  // A compute shader the geometry goes through: positions and indices are
  // the producer's own buffers (rtn-passthrough.cs).
  Filter
};

const char* name(Via v)
{
  switch(v)
  {
    case Via::Nothing: return "nothing";
    case Via::MergeShared: return "Merge Geometries, as it is";
    case Via::MergeBaked: return "Merge Geometries, transformed";
    case Via::Filter: return "a compute filter";
  }
  return "";
}

// A producer that rewrites its CPU buffers where they are and marks them for
// one frame, what stands between it and the node, the node, one sink. With
// `raster`, a raw raster draws the same geometry, mirrored in x and green,
// into the node's image input, which the node shows where its rays miss
// (mode 1 of rtn-basic.rt): both read the one mesh list, in one render list.
struct Chain : Graph
{
  int merge{-1};
  int filter{-1};
  int raster{-1};

  // rasterOnProducer: the raster reads the producer's own geometry, not what
  // comes out of `via`. It uploads the mesh and takes the marks, in a frame
  // in which what stands between the producer and the node reads them too.
  bool build(
      Via via, bool withRaster, score::gfx::GraphicsApi be, Out& out,
      bool rasterOnProducer = false)
  {
    auto src = std::make_unique<GeometrySourceNode>(std::vector<TriMesh>{home()}, false);
    src->inPlace = true;
    src->marksOneFrame = true;
    src->countsWrites = rasterOnProducer;
    source = src.get();
    sourceIdx = p.addNode(std::move(src));
    node = p.addRaytrace(fixture("rtn-basic.rt"));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    auto* from = p.nodeGeometryOut(sourceIdx, 0);
    if(via == Via::MergeShared || via == Via::MergeBaked)
    {
      merge = p.addNode(std::make_unique<score::gfx::MergeGeometriesNode>());
      p.wire(from, p.nodeGeometryIn(merge, 0));
      from = p.nodeGeometryOut(merge, 0);
    }
    else if(via == Via::Filter)
    {
      filter = p.addCsf(fixture("rtn-passthrough.cs"));
      if(filter < 0)
      {
        out.err = "node build failed: " + p.error();
        return false;
      }
      p.wire(from, p.geometryIn(filter, 0));
      from = p.geometryOut(filter, 0);
    }
    p.wire(from, p.geometryIn(node, 0));
    if(withRaster)
    {
      raster = p.addRaster(fixture("rtn-flat.vs"), fixture("rtn-flat.fs"));
      if(raster < 0)
      {
        out.err = "node build failed: " + p.error();
        return false;
      }
      p.wire(
          rasterOnProducer ? p.nodeGeometryOut(sourceIdx, 0) : from,
          p.geometryIn(raster, 0));
      p.wire(p.imageOut(raster, 0), p.imageIn(node, 0));
    }
    sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!start(be, out))
      return false;

    if(via == Via::MergeBaked)
    {
      // Away from the rays' origin, along them: the same picture.
      ossia::transform3d t;
      t.matrix[14] = 0.5f;
      for(auto& [rl, r] : p.node(merge)->renderedNodes)
        r->process(0, t);
    }
    if(withRaster)
      setControl(*p.isf(node), nth_control_input(*p.isf(node), 2), 1);
    return true;
  }

  // Whether a buffer of the geometry the node was last handed is marked.
  bool marked()
  {
    auto* r = rtRenderer(*p.isf(node));
    const auto* spec = r ? r->findGeometryByPort(0) : nullptr;
    if(!spec || !spec->meshes)
      return false;
    for(const auto& m : spec->meshes->meshes)
      for(const auto& b : m.buffers)
        if(b.dirty)
          return true;
    return false;
  }
};

struct ChainRun
{
  Out out;
  ossia::flat_map<std::string, bool> marked;
};

// home, a rewrite, the frames after it, a second rewrite.
ChainRun runChain(
    Via via, bool withRaster, score::gfx::GraphicsApi be, bool rasterOnProducer = false)
{
  ChainRun run;
  run.out = ::run([&](Out& out) {
    Chain g;
    if(!g.build(via, withRaster, be, out, rasterOnProducer))
      return;
    const auto grab = [&](const char* name) {
      g.grab(out, name);
      run.marked[name] = g.marked();
    };
    g.p.render(3);
    grab("settled");
    g.p.render(3);
    grab("home");

    g.source->meshes = {rect(-0.75f, 1.f, 1.f, 0.5f)};
    g.source->changed();
    g.p.render(1);
    grab("moved");
    g.p.render(1);
    grab("after");
    g.p.render(6);
    grab("still");

    g.source->meshes = {home()};
    g.source->changed();
    g.p.render(1);
    grab("back");
    g.p.render(4);
    grab("end");
  });
  return run;
}
}

TEST_CASE(
    "ray tracing node: a mesh behind another node is hashed in the frames it is written",
    "[gfx][rt][node][vulkan]")
{
  // The node hashes the bytes of a CPU mesh in every frame in which one of
  // its buffers is marked, to tell whether its acceleration structure is to
  // be built again: every byte of the positions and of the indices. A node
  // that passes a mesh on, or copies it, and leaves a mark where the producer
  // took its own back, has it done in every frame.
  const auto be = vulkanOrSkip();
  const Via via = GENERATE(Via::Nothing, Via::MergeShared, Via::MergeBaked, Via::Filter);
  CAPTURE(name(via));
  const ChainRun r = runChain(via, false, be);
  const Out& out = r.out;
  require(out);

  checkRect(image(out, "home"), 0.5, -0.75);
  checkRect(image(out, "moved"), -0.75, 1.);
  check(image(out, "moved"), 0.5, -0.75, kMiss);
  checkRect(image(out, "still"), -0.75, 1.);
  checkRect(image(out, "back"), 0.5, -0.75);
  check(image(out, "back"), -0.75, 1., kMiss);
  checkRect(image(out, "end"), 0.5, -0.75);

  // Marked in the frame of a rewrite, and in that one only.
  CHECK_FALSE(r.marked.at("settled"));
  CHECK_FALSE(r.marked.at("home"));
  CHECK(r.marked.at("moved"));
  CHECK_FALSE(r.marked.at("after"));
  CHECK_FALSE(r.marked.at("still"));
  CHECK(r.marked.at("back"));
  CHECK_FALSE(r.marked.at("end"));

  // One build and one hash per rewrite, none in between.
  CHECK(out.stats.at("home").blasBuilds == out.stats.at("settled").blasBuilds);
  CHECK(out.stats.at("moved").blasBuilds == out.stats.at("home").blasBuilds + 1);
  CHECK(out.stats.at("still").blasBuilds == out.stats.at("moved").blasBuilds);
  CHECK(out.stats.at("back").blasBuilds == out.stats.at("still").blasBuilds + 1);
  CHECK(out.stats.at("end").blasBuilds == out.stats.at("back").blasBuilds);

  CHECK(out.stats.at("home").contentHashes == out.stats.at("settled").contentHashes);
  CHECK(out.stats.at("moved").contentHashes == out.stats.at("home").contentHashes + 1);
  CHECK(out.stats.at("still").contentHashes == out.stats.at("moved").contentHashes);
  CHECK(out.stats.at("back").contentHashes == out.stats.at("still").contentHashes + 1);
  CHECK(out.stats.at("end").contentHashes == out.stats.at("back").contentHashes);
}

TEST_CASE(
    "ray tracing node: a rasterizer on the same geometry draws every rewrite",
    "[gfx][rt][node][vulkan]")
{
  // The marks tell a rasterizer to upload the buffers again, and it clears
  // them when it has. Taken back a frame after the write by whoever set
  // them, they must still have been there for it, and for the node, in the
  // frame of the write, whichever of the two read the geometry first.
  const auto be = vulkanOrSkip();
  const Via via = GENERATE(Via::Nothing, Via::MergeShared, Via::MergeBaked, Via::Filter);
  CAPTURE(name(via));
  const ChainRun r = runChain(via, true, be);
  const Out& out = r.out;
  require(out);

  // White where the rays hit the rectangle; green where the raster drew it,
  // mirrored in x, and the rays miss; the cleared target elsewhere.
  const RGBA kCleared{0, 0, 0, 255};
  const auto atHome = [&](const char* name) {
    const auto& img = image(out, name);
    INFO(name);
    check(img, 1., -0.75, kWhite);
    check(img, -1., -0.75, kGreen);
    check(img, 1., 1., kCleared);
    check(img, -1., 1., kCleared);
  };
  const auto atMoved = [&](const char* name) {
    const auto& img = image(out, name);
    INFO(name);
    check(img, -1., 1., kWhite);
    check(img, 1., 1., kGreen);
    check(img, 1., -0.75, kCleared);
    check(img, -1., -0.75, kCleared);
  };
  atHome("home");
  atMoved("moved");
  atMoved("after");
  atMoved("still");
  atHome("back");
  atHome("end");

  CHECK(out.stats.at("home").blasBuilds == out.stats.at("settled").blasBuilds);
  CHECK(out.stats.at("moved").blasBuilds == out.stats.at("home").blasBuilds + 1);
  CHECK(out.stats.at("still").blasBuilds == out.stats.at("moved").blasBuilds);
  CHECK(out.stats.at("back").blasBuilds == out.stats.at("still").blasBuilds + 1);
  CHECK(out.stats.at("end").blasBuilds == out.stats.at("back").blasBuilds);
  CHECK(out.stats.at("still").contentHashes <= out.stats.at("moved").contentHashes + 1);
  CHECK_FALSE(r.marked.at("still"));
  CHECK_FALSE(r.marked.at("end"));
}

TEST_CASE(
    "ray tracing node: a rasterizer on the producer does not hide a rewrite",
    "[gfx][rt][node][vulkan]")
{
  // The raster is wired to the producer, the node to what the producer's
  // geometry goes through. The raster clears the marks of the buffers once
  // it has uploaded them, which can be before the node in between has read
  // them in that frame: what tells that node of the write is the mesh
  // list's change counter, which the producer moves and nobody takes back.
  const auto be = vulkanOrSkip();
  const Via via = GENERATE(Via::Nothing, Via::MergeShared, Via::MergeBaked, Via::Filter);
  CAPTURE(name(via));
  const ChainRun r = runChain(via, true, be, true);
  const Out& out = r.out;
  require(out);

  const RGBA kCleared{0, 0, 0, 255};
  const auto atHome = [&](const char* name) {
    const auto& img = image(out, name);
    INFO(name);
    check(img, 1., -0.75, kWhite);
    check(img, -1., -0.75, kGreen);
    check(img, 1., 1., kCleared);
    check(img, -1., 1., kCleared);
  };
  const auto atMoved = [&](const char* name) {
    const auto& img = image(out, name);
    INFO(name);
    check(img, -1., 1., kWhite);
    check(img, 1., 1., kGreen);
    check(img, 1., -0.75, kCleared);
    check(img, -1., -0.75, kCleared);
  };
  atHome("home");
  atMoved("moved");
  atMoved("after");
  atMoved("still");
  atHome("back");
  atHome("end");

  CHECK(out.stats.at("home").blasBuilds == out.stats.at("settled").blasBuilds);
  CHECK(out.stats.at("moved").blasBuilds == out.stats.at("home").blasBuilds + 1);
  CHECK(out.stats.at("still").blasBuilds == out.stats.at("moved").blasBuilds);
  CHECK(out.stats.at("back").blasBuilds == out.stats.at("still").blasBuilds + 1);
  CHECK(out.stats.at("end").blasBuilds == out.stats.at("back").blasBuilds);
}

TEST_CASE("ray tracing node: nothing is left in a retire queue", "[gfx][rt][node][vulkan]")
{
  // Every case above released its render lists; none may have dropped a
  // queue with objects in it. Runs last in this file.
  vulkanOrSkip();
  CHECK(leakedObjects().load() == 0);
}
