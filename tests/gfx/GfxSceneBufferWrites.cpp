// What the producers of GPU buffers cost a scene per frame, and what a write
// by one of them does: the Scene Preprocessor mirrors their buffers into its
// arena, and the scene's acceleration structure is built from the arena. It
// redoes that work only when the content version of a source moved
// (RenderList::bufferContentVersion), which is either what the producers
// report (RenderList::noteBufferContent) or, with a Qt whose QRhi tracks
// buffer writes (BufferWriteSerial.hpp), QRhiBuffer::writeSerial().
//
// Three scenes, each rasterized on every backend and traced on Vulkan:
//   - instancer: a cube behind PBR Mesh is the prototype of an Instancer whose
//     transforms are a CPU buffer of an avnd node (uploaded by the bridge).
//     The Instancer bakes them with a compute pass, the preprocessor copies
//     the baked buffers into its per-instance array;
//   - merge: a mesh in QRhi buffers behind Merge Geometries with a transform
//     (baked by a compute pass into a buffer of its own) behind PBR Mesh;
//   - raw: the same mesh straight into PBR Mesh. Its producer writes through
//     QRhi and reports nothing: only QRhi's own tracking can tell.
//
// Each runs with the producers' reports, and with every report switched off
// (RenderList::setExplicitBufferReports(false)): what is left then is QRhi's
// tracking. Where nothing tells (no report, no tracking), the old behaviour is
// pinned: copied, refitted and restarted in every frame.
//
// The hidden case "[.measure]" prints the per-frame counts and the frame time
// of larger versions of the same scenes.
#include "GfxHalpNodes.hpp"
#include "GfxSceneRt.hpp"

#include <score_test/Document.hpp>

#include <Gfx/Graph/MergeGeometriesNode.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Threedim/Instancer.hpp>
#include <Threedim/PBRMesh.hpp>
#include <Threedim/Primitive.hpp>

#include <halp/buffer.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#if __has_include(<Gfx/Graph/BufferWriteSerial.hpp>)
#include <Gfx/Graph/BufferWriteSerial.hpp>
#define SCORE_TEST_HAS_WRITE_TRACKING_API 1
#else
#define SCORE_TEST_HAS_WRITE_TRACKING_API 0
#endif

using namespace score::test;
using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

// Whether QRhi itself tracks buffer writes in this build.
#if SCORE_TEST_HAS_WRITE_TRACKING_API
constexpr bool qrhiTracks = score::gfx::qrhiHasBufferWriteSerial<>;
#else
constexpr bool qrhiTracks = false;
#endif

void setReports(bool on)
{
#if SCORE_TEST_HAS_WRITE_TRACKING_API
  score::gfx::RenderList::setExplicitBufferReports(on);
#else
  (void)on;
#endif
}

// The instances: how many, and where along y.
std::atomic<int> g_instances{4};
std::atomic<float> g_instanceShift{0.f};

// One column-major matrix per instance, in a CPU buffer the avnd bridge
// uploads when it is marked changed.
struct InstanceMatrices
{
  halp_meta(name, "Instance matrices")
  halp_meta(c_name, "scene_buffer_writes_instance_matrices")
  halp_meta(uuid, "0a0c7a52-3c0b-4a0f-9d0e-1f5a2e6b7c11")

  struct
  {
  } inputs;
  struct
  {
    halp::cpu_buffer_output<"Matrices"> buf;
  } outputs;

  void operator()()
  {
    const float want = g_instanceShift.load();
    const int count = g_instances.load();
    if(m_count == count && m_applied == want)
      return;
    auto m = outputs.buf.create<float>(int64_t(count) * 16);
    for(int i = 0; i < count; i++)
    {
      float* o = m.data() + std::size_t(i) * 16;
      std::fill_n(o, 16, 0.f);
      o[0] = o[5] = o[10] = o[15] = 1.f;
      // A row of small steps to the right, from the left edge.
      o[12] = -0.9f + 1.5f * float(i % 64) / 64.f;
      o[13] = -0.5f + want + 0.01f * float(i / 64);
    }
    outputs.buf.upload();
    m_count = count;
    m_applied = want;
  }
  int m_count{-1};
  float m_applied{0.f};
};

ossia::scene_node_ptr cameraNode(float x, float y, float z)
{
  ossia::scene_transform tr;
  tr.translation[0] = x;
  tr.translation[1] = y;
  tr.translation[2] = z;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(
      ossia::camera_component_ptr(std::make_shared<ossia::camera_component>()));
  auto root = std::make_shared<ossia::scene_node>();
  root->id = ossia::scene_node_id{0x57A71CCBull};
  root->name = "camera";
  root->children = std::move(children);
  return root;
}

std::shared_ptr<ossia::scene_state> cameraScene()
{
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(cameraNode(0.f, 0.f, 5.f));
  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = (*roots)[0]->id;
  st->roots = std::move(roots);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

// A square grid of n x n cells around (cx, cy), indexed.
TriMesh grid(int n, float cx, float cy, float half)
{
  TriMesh m;
  m.positions.reserve(std::size_t(n + 1) * (n + 1) * 3);
  for(int j = 0; j <= n; j++)
    for(int i = 0; i <= n; i++)
    {
      m.positions.push_back(cx - half + 2.f * half * float(i) / float(n));
      m.positions.push_back(cy - half + 2.f * half * float(j) / float(n));
      m.positions.push_back(0.f);
    }
  m.indices.reserve(std::size_t(n) * n * 6);
  for(int j = 0; j < n; j++)
    for(int i = 0; i < n; i++)
    {
      const uint32_t a = uint32_t(j * (n + 1) + i);
      const uint32_t b = a + 1;
      const uint32_t c = a + uint32_t(n + 1);
      const uint32_t d = c + 1;
      m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
    }
  return m;
}

enum class Scene
{
  Instancer,
  Merge,
  Raw
};

const char* name(Scene s)
{
  switch(s)
  {
    case Scene::Instancer:
      return "instancer";
    case Scene::Merge:
      return "merge";
    case Scene::Raw:
      return "raw";
  }
  return "";
}

// Whether something tells when the scene's GPU sources are written: QRhi, or
// the producers' reports. The raw producer reports nothing.
bool known(Scene s, bool reports)
{
  return qrhiTracks || (reports && s != Scene::Raw);
}

template <typename N>
void setVouches(N& n, bool v)
{
  if constexpr(requires { n.vouches; })
    n.vouches = v;
}

struct Built
{
  int out{-1}; // the node whose scene goes to the preprocessor
  GeometrySourceNode* source{};
  int merge{-1};
  int instancer{-1};
  int cells{1};
};

// Up by one: Merge Geometries has something to bake.
ossia::transform3d mergeTransform()
{
  ossia::transform3d t;
  t.matrix[13] = 1.f;
  return t;
}

Built build(
    Scene s, GfxPipeline& p, HalpProcesses& procs, const score::DocumentContext& ctx,
    int cells)
{
  Built b;
  b.cells = cells;
  const int mesh = p.addNode(procs.make<Threedim::PBRMesh>(ctx));
  if(mesh < 0)
    return b;
  switch(s)
  {
    case Scene::Instancer: {
      const int cube = p.addNode(procs.make<Threedim::Cube>(ctx));
      const int mats = p.addNode(procs.make<InstanceMatrices>(ctx));
      const int inst = p.addNode(procs.make<Threedim::Instancer>(ctx));
      if(cube < 0 || mats < 0 || inst < 0)
        return b;
      p.wire(p.nodeGeometryOut(cube, 0), nth_geometry_input(*p.node(mesh), 0));
      p.wire(p.nodeSceneOut(mesh, 0), p.nodeSceneIn(inst, 0));
      p.wire(p.nodeBufferOut(mats, 0), nth_buffer_input(*p.node(inst), 0));
      b.instancer = inst;
      b.out = inst;
      break;
    }
    case Scene::Merge:
    case Scene::Raw: {
      auto source = std::make_unique<GeometrySourceNode>(
          std::vector<TriMesh>{grid(cells, -1.f, 0.f, 0.4f)}, /*on_gpu=*/true);
      source->inPlace = true;
      // The producer behind Merge Geometries says when it writes; the raw one
      // never does.
      setVouches(*source, s == Scene::Merge);
      b.source = source.get();
      const int src = p.addNode(std::move(source));
      if(src < 0)
        return b;
      if(s == Scene::Merge)
      {
        b.merge = p.addNode(std::make_unique<score::gfx::MergeGeometriesNode>());
        if(b.merge < 0)
          return b;
        p.wire(p.nodeGeometryOut(src, 0), p.nodeGeometryIn(b.merge, 0));
        p.wire(p.nodeGeometryOut(b.merge, 0), nth_geometry_input(*p.node(mesh), 0));
      }
      else
      {
        p.wire(p.nodeGeometryOut(src, 0), nth_geometry_input(*p.node(mesh), 0));
      }
      b.out = mesh;
      break;
    }
  }
  return b;
}

// After create(): the controls and transforms the scene needs.
void configure(Scene s, GfxPipeline& p, const Built& b)
{
  // The values go by inlet: the scene, three buffers, the points, the format,
  // then the count.
  if(s == Scene::Instancer)
    setInputs(
        *p.node(b.instancer),
        {ossia::value{}, ossia::value{}, ossia::value{}, ossia::value{}, ossia::value{},
         ossia::value{}, ossia::value{g_instances.load()}});
  if(s == Scene::Merge)
    for(auto& [rl, r] : p.node(b.merge)->renderedNodes)
      r->process(0, mergeTransform());
}

// The producer writes: the instances go up, the mesh goes to the right.
void change(Scene s, const Built& b)
{
  if(s == Scene::Instancer)
  {
    g_instanceShift = 0.5f;
  }
  else
  {
    b.source->meshes = {grid(b.cells, 1.f, 0.f, 0.4f)};
    b.source->changed();
  }
}

template <typename Registry>
uint64_t instanceCopiesOf(Registry& reg)
{
  if constexpr(requires { reg.instanceGpuCopies(); })
    return reg.instanceGpuCopies();
  else
    return 0;
}

struct Counters
{
  uint64_t meshCopies{};
  uint64_t instanceCopies{};
  SceneStats scene{};
  NodeStats node{};
  uint64_t tlasBuilds{};
  uint64_t sceneSerial{};
  uint64_t nativeSections{};
};

Counters counters(score::gfx::Node& consumer, bool traced)
{
  Counters c;
  auto [rl, r] = rendererOf(consumer);
  if(rl)
  {
    c.meshCopies = rl->registry().meshGpuCopies();
    c.instanceCopies = instanceCopiesOf(rl->registry());
  }
  if(traced)
  {
    c.node = rtStats(consumer);
    c.scene = sceneStats(consumer);
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    c.nativeSections = score::gfx::rtNativeSectionCount();
    if(const auto tlas = publishedTlas(consumer))
    {
      c.tlasBuilds = tlas->builds;
      c.sceneSerial = tlas->sceneSerial;
    }
#endif
  }
  return c;
}

struct Phase
{
  ReadbackImage img;
  Counters c;
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
  double msPerFrame{};
};

// The scene -> Scene Preprocessor -> a consumer -> sink; `scenario` renders
// and grabs.
template <typename Scenario>
Out run(
    Scene s, score::gfx::GraphicsApi api, bool traced, bool reports, int cells,
    Scenario&& scenario)
{
  Out out;
  g_instanceShift = 0.f;
  setReports(reports);
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    const Capturing<MessageCapture> capture;
    auto* doc = new_document(app);
    if(!doc)
    {
      out.err = "no document";
      return;
    }
    const auto& ctx = doc->context();
    HalpProcesses procs;
    GfxPipeline p;
    const Built b = build(s, p, procs, ctx, cells);
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    if(b.out < 0 || flat < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(b.out, 0), p.nodeSceneIn(flat, 0));
    int consumer = -1;
    const int sink = p.addSink({W, H});
    if(traced)
    {
      const int camera = p.addNode(std::make_unique<scene::StaticSceneNode>(cameraScene()));
      consumer = p.addRaytrace(fixture("rtn-accumulation.rt"));
      if(camera < 0 || consumer < 0)
      {
        out.err = "node build failed: " + p.error();
        return;
      }
      auto& isf = *p.isf(consumer);
      const int cameraPort = isf.cameraInput();
      if(cameraPort < 0)
      {
        out.err = "the shader has no camera input";
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(consumer, 0));
      p.wire(p.nodeSceneOut(camera, 0), isf.input[cameraPort]);
      // The persistent image is a written input: its port comes first.
      p.wire(isf.output.back(), p.sinkInput(sink));
    }
    else
    {
      consumer = s == Scene::Instancer
                     ? p.addRaster(
                           corpus("syn-instance-index-color.vs"),
                           corpus("syn-instance-index-color.fs"))
                     : p.addRaster(
                           corpus("rr-sinkdepth-greater.vs"),
                           corpus("rr-sinkdepth-greater.fs"));
      if(consumer < 0)
      {
        out.err = "node build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(consumer, 0));
      p.wire(p.imageOut(consumer, 0), p.sinkInput(sink));
    }
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(traced)
      if(const auto why = rtUnavailable(p); !why.empty())
      {
        out.skipped = true;
        out.skipReason = why;
        return;
      }
    configure(s, p, b);
    auto& node = *p.isf(consumer);
    const auto grab = [&](const std::string& name) {
      Phase ph;
      ph.img = p.readback(sink);
      ph.c = counters(node, traced);
      out.phase[name] = std::move(ph);
    };
    scenario(p, b, grab, out);
  });
  out.validation = MessageCapture::validationMessages();
  setReports(true);
  g_instanceShift = 0.f;
  return out;
}

// Four frames, six still frames, the producer writes, one frame, three more.
Out phases(Scene s, score::gfx::GraphicsApi api, bool traced, bool reports)
{
  g_instances = 4;
  return run(
      s, api, traced, reports, 1,
      [s](GfxPipeline& p, const Built& b, const auto& grab, Out&) {
    p.render(4);
    grab("first");
    p.render(6);
    grab("still");
    change(s, b);
    p.render(1);
    grab("moved");
    p.render(3);
    grab("later");
  });
}

const Phase& phase(const Out& out, const char* name)
{
  INFO("phase: " << name);
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  INFO("refusal: " << it->second.c.node.refusal);
  REQUIRE(it->second.c.node.refusal.empty());
  REQUIRE(it->second.img.valid());
  return it->second;
}

bool vulkanRun()
{
  const auto backends = platform_backends();
  return std::find(backends.begin(), backends.end(), score::gfx::Vulkan)
         != backends.end();
}

// rtn-accumulation.rt: blue is 255 where the camera ray hits, 128 where it
// misses.
bool hit(const ReadbackImage& img, int x, int y)
{
  return pixel(img, x, y)[2] > 200;
}

// The pixel of the point (x, y) of the plane z = 0, seen by the camera at
// (0, 0, 5) looking down -z with a 45 degree vertical field of view.
std::array<int, 2> pixelOf(double x, double y)
{
  const double half = 5.0 * 0.41421356;
  return {int(std::floor(W * 0.5 + W * 0.5 * x / half)),
          int(std::floor(H * 0.5 - H * 0.5 * y / half))};
}

// Left out: the layer's remark on the compute pipelines QRhi creates for the
// Instancer's and Merge Geometries' bake shaders (their SPIR-V has the
// LocalSizeId execution mode, which wants VK_KHR_maintenance4). It is not an
// error and is not counted, except for its tenth occurrence in a process,
// whose notice says "VUID".
std::vector<std::string> relevant(const std::vector<std::string>& all)
{
  std::vector<std::string> out;
  for(const auto& m : all)
    if(m.find("LocalSizeId") == std::string::npos)
      out.push_back(m);
  return out;
}

int differing(const ReadbackImage& a, const ReadbackImage& b)
{
  if(!a.valid() || !b.valid() || a.width != b.width || a.height != b.height)
    return -1;
  int n = 0;
  for(int y = 0; y < a.height; y++)
    for(int x = 0; x < a.width; x++)
      n += a.at(x, y) != b.at(x, y);
  return n;
}

int lit(const ReadbackImage& img)
{
  int n = 0;
  for(int y = 0; y < img.height; y++)
    for(int x = 0; x < img.width; x++)
    {
      const auto px = img.at(x, y);
      n += (int(px[0]) + int(px[1]) + int(px[2])) > 128 ? 1 : 0;
    }
  return n;
}
}

TEST_CASE(
    "buffer writes: a mesh in GPU buffers is refitted when its producer writes, and "
    "only then",
    "[gfx][rt][scene][buffer-writes][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend");
  const Scene s = GENERATE(Scene::Merge, Scene::Raw);
  const bool reports = GENERATE(true, false);
  CAPTURE(name(s), reports, qrhiTracks);

  const Out out = phases(s, score::gfx::Vulkan, /*traced=*/true, reports);
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");
  const Phase& later = phase(out, "later");

  // Merge Geometries moves the square up by one.
  const double y = s == Scene::Merge ? 1.0 : 0.0;
  const auto left = pixelOf(-1.0, y);
  const auto right = pixelOf(1.0, y);
  CHECK(hit(first.img, left[0], left[1]));
  CHECK_FALSE(hit(first.img, right[0], right[1]));
  CHECK(hit(still.img, left[0], left[1]));
  // The picture follows the write, in its frame.
  CHECK(hit(moved.img, right[0], right[1]));
  CHECK_FALSE(hit(moved.img, left[0], left[1]));
  CHECK(hit(later.img, right[0], right[1]));

  CHECK(first.c.scene.blasCount == 1);
  CHECK(first.c.meshCopies > 0);
  // The mesh has its indices in a GPU buffer too: its bottom level is built
  // again, not refitted, when it is written.
  const auto work = [](const Phase& p) {
    return p.c.scene.blasBuilds + p.c.scene.blasRefits;
  };

  if(known(s, reports))
  {
    CHECK(work(first) == 1);
    // Six frames in which nothing is written: nothing is done.
    CHECK(still.c.meshCopies == first.c.meshCopies);
    CHECK(still.c.scene.copies == first.c.scene.copies);
    CHECK(work(still) == work(first));
    CHECK(still.c.tlasBuilds == first.c.tlasBuilds);
    CHECK(still.c.sceneSerial == first.c.sceneSerial);
    // One native section a frame: the tracer's.
    CHECK(still.c.nativeSections == first.c.nativeSections + 6);
    CHECK(still.c.node.accumulationIndex == first.c.node.accumulationIndex + 6);
    CHECK(still.c.node.accumulationResets == first.c.node.accumulationResets);
    CHECK(pixel(still.img, 1, 1)[0] == int(still.c.node.accumulationIndex));

    // The write: copied once, one bottom level build, one top level build, a
    // restart.
    CHECK(moved.c.meshCopies > still.c.meshCopies);
    CHECK(moved.c.meshCopies - still.c.meshCopies <= first.c.meshCopies);
    CHECK(work(moved) == work(still) + 1);
    CHECK(moved.c.tlasBuilds == still.c.tlasBuilds + 1);
    CHECK(moved.c.sceneSerial != still.c.sceneSerial);
    CHECK(moved.c.node.accumulationIndex == 0);
    CHECK(moved.c.node.accumulationResets == still.c.node.accumulationResets + 1);

    // And then nothing again.
    CHECK(later.c.meshCopies == moved.c.meshCopies);
    CHECK(later.c.scene.copies == moved.c.scene.copies);
    CHECK(work(later) == work(moved));
    CHECK(later.c.tlasBuilds == moved.c.tlasBuilds);
    CHECK(later.c.sceneSerial == moved.c.sceneSerial);
    CHECK(later.c.node.accumulationIndex == 3);
  }
  else
  {
    // Nothing tells when the buffers are written: every frame is taken to
    // have written them.
    CHECK(still.c.meshCopies > first.c.meshCopies);
    CHECK(work(still) == work(first) + 6);
    CHECK(still.c.tlasBuilds == first.c.tlasBuilds + 6);
    CHECK(still.c.sceneSerial == first.c.sceneSerial + 6);
    CHECK(still.c.node.accumulationIndex == 0);
    CHECK(work(later) == work(still) + 4);
    CHECK(later.c.node.accumulationIndex == 0);
  }

  checkNoValidationMessage(relevant(out.validation));
}

TEST_CASE(
    "buffer writes: an Instancer's instances cost a traced scene nothing per frame",
    "[gfx][rt][scene][buffer-writes][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend");
  const bool reports = GENERATE(true, false);
  CAPTURE(reports, qrhiTracks);

  const Out out = phases(Scene::Instancer, score::gfx::Vulkan, /*traced=*/true, reports);
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");
  const Phase& later = phase(out, "later");

  CHECK(first.c.meshCopies > 0);
  CHECK(first.c.instanceCopies > 0);
  if(known(Scene::Instancer, reports))
  {
    // The instances of a group are in the top level structure, on the one
    // bottom level of their prototype: while they are not written, nothing is
    // built and the accumulation goes on.
    CHECK(still.c.scene.blasRefits == first.c.scene.blasRefits);
    CHECK(still.c.tlasBuilds == first.c.tlasBuilds);
    CHECK(still.c.sceneSerial == first.c.sceneSerial);
    CHECK(still.c.node.accumulationIndex == first.c.node.accumulationIndex + 6);
    // Moved, the top level is built once, the prototype's bottom level is left
    // alone, and the accumulation restarts in that frame.
    CHECK(later.c.scene.blasRefits == first.c.scene.blasRefits);
    CHECK(later.c.tlasBuilds == first.c.tlasBuilds + 1);
    CHECK(later.c.node.accumulationIndex == 3);

    // The prototype's streams (the avnd bridge's upload) are copied once.
    CHECK(later.c.meshCopies == first.c.meshCopies);
    // The per-instance array is filled when the Instancer bakes, and it bakes
    // when its sources are written.
    CHECK(still.c.instanceCopies == first.c.instanceCopies);
    CHECK(moved.c.instanceCopies > still.c.instanceCopies);
    CHECK(later.c.instanceCopies == moved.c.instanceCopies);
  }
  else
  {
    // Nothing tells when the buffers are written: every frame is taken to
    // have written them.
    CHECK(still.c.scene.blasRefits == first.c.scene.blasRefits + 6);
    CHECK(still.c.tlasBuilds == first.c.tlasBuilds + 6);
    CHECK(still.c.sceneSerial == first.c.sceneSerial + 6);
    CHECK(still.c.node.accumulationIndex == 0);
    CHECK(later.c.node.accumulationIndex == 0);
    CHECK(still.c.instanceCopies > first.c.instanceCopies);
    CHECK(later.c.instanceCopies - moved.c.instanceCopies
          == 3 * (moved.c.instanceCopies - still.c.instanceCopies));
  }

  checkNoValidationMessage(relevant(out.validation));
}

TEST_CASE(
    "buffer writes: rasterized, the arena is copied into when a producer writes, with "
    "the pictures of a copy in every frame",
    "[gfx][scene][buffer-writes]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const Scene s = GENERATE(Scene::Instancer, Scene::Merge, Scene::Raw);
  const bool reports = GENERATE(true, false);
  CAPTURE(backend_name(api), name(s), reports, qrhiTracks);

  const Out once = phases(s, api, /*traced=*/false, reports);
  if(once.skipped)
    SKIP("backend unavailable");
  score::gfx::forceGpuMeshCopies(true);
  const Out always = phases(s, api, /*traced=*/false, reports);
  score::gfx::forceGpuMeshCopies(false);
  INFO("error: " << once.err << " / " << always.err);
  REQUIRE(once.err.empty());
  REQUIRE(always.err.empty());

  const Phase& first = phase(once, "first");
  const Phase& still = phase(once, "still");
  const Phase& moved = phase(once, "moved");
  const Phase& later = phase(once, "later");
  const Phase& aFirst = phase(always, "first");
  const Phase& aStill = phase(always, "still");
  const Phase& aMoved = phase(always, "moved");
  const Phase& aLater = phase(always, "later");

  // Something is drawn, and it moves when the producer writes.
  CHECK(lit(first.img) > 8);
  CHECK(differing(still.img, first.img) == 0);
  CHECK(differing(moved.img, still.img) > 0);
  CHECK(differing(later.img, moved.img) == 0);

  // The same pictures as a run that copies in every frame, pixel for pixel.
  CHECK(differing(first.img, aFirst.img) == 0);
  CHECK(differing(still.img, aStill.img) == 0);
  CHECK(differing(moved.img, aMoved.img) == 0);
  CHECK(differing(later.img, aLater.img) == 0);

  const auto total = [](const Phase& p) { return p.c.meshCopies + p.c.instanceCopies; };
  // What a frame copies when it copies everything.
  const uint64_t perFrame = (total(aLater) - total(aMoved)) / 3;
  CHECK(perFrame > 0);
  CHECK(total(aStill) - total(aFirst) == 6 * perFrame);
  if(known(s, reports))
  {
    CHECK(total(still) == total(first));
    CHECK(total(moved) > total(still));
    CHECK(total(moved) <= total(still) + perFrame);
    CHECK(total(later) == total(moved));
  }
  else
  {
    // Nothing tells: as before, everything in every frame.
    CHECK(total(still) - total(first) == 6 * perFrame);
    CHECK(total(later) - total(moved) == 3 * perFrame);
  }
}

// Not a test: what the scenes cost per frame.
//   SCORE_MEASURE_FRAMES (300), SCORE_MEASURE_INSTANCES (100000),
//   SCORE_MEASURE_CELLS (400: a grid of 400 x 400 cells),
//   SCORE_MEASURE_REPORTS (1; 0 switches the producers' reports off).
TEST_CASE("buffer writes: measurements", "[.measure]")
{
  const auto env = [](const char* n, int def) {
    const char* v = std::getenv(n);
    return v && *v ? std::atoi(v) : def;
  };
  const int frames = env("SCORE_MEASURE_FRAMES", 300);
  const int instances = env("SCORE_MEASURE_INSTANCES", 100000);
  const int cells = env("SCORE_MEASURE_CELLS", 400);
  const bool reports = env("SCORE_MEASURE_REPORTS", 1) != 0;

  for(const auto api : platform_backends())
    for(const Scene s : {Scene::Instancer, Scene::Merge, Scene::Raw})
      for(const bool traced : {false, true})
      {
        if(traced && api != score::gfx::Vulkan)
          continue;
        g_instances = instances;
        const Out out = run(
            s, api, traced, reports, cells,
            [frames](GfxPipeline& p, const Built&, const auto& grab, Out& o) {
          p.render(20);
          grab("a");
          const auto t0 = std::chrono::steady_clock::now();
          p.render(frames);
          const auto t1 = std::chrono::steady_clock::now();
          grab("b");
          o.msPerFrame
              = std::chrono::duration<double, std::milli>(t1 - t0).count() / frames;
        });
        g_instances = 4;
        if(out.skipped || !out.err.empty() || !out.phase.count("b"))
        {
          std::printf(
              "MEASURE scene=%s api=%s consumer=%s: not run (%s%s)\n", name(s),
              backend_name(api), traced ? "raytrace" : "raster", out.skipReason.c_str(),
              out.err.c_str());
          continue;
        }
        const Counters& a = out.phase.at("a").c;
        const Counters& b = out.phase.at("b").c;
        const double f = frames;
        std::printf(
            "MEASURE scene=%s api=%s consumer=%s reports=%d qrhi_tracks=%d frames=%d "
            "ms_per_frame=%.3f mesh_copies_per_frame=%.3f instance_copies_per_frame=%.3f "
            "blas_builds_per_frame=%.3f blas_refits_per_frame=%.3f "
            "tlas_builds_per_frame=%.3f scene_serial_per_frame=%.3f "
            "staging_copies_per_frame=%.3f accumulation_index=%u refusal='%s'\n",
            name(s), backend_name(api), traced ? "raytrace" : "raster", int(reports),
            int(qrhiTracks), frames, out.msPerFrame, (b.meshCopies - a.meshCopies) / f,
            (b.instanceCopies - a.instanceCopies) / f,
            (b.scene.blasBuilds - a.scene.blasBuilds) / f,
            (b.scene.blasRefits - a.scene.blasRefits) / f,
            (b.tlasBuilds - a.tlasBuilds) / f, (b.sceneSerial - a.sceneSerial) / f,
            (b.scene.copies - a.scene.copies) / f,
            unsigned(b.node.accumulationIndex), b.node.refusal.c_str());
        std::fflush(stdout);
      }
}
