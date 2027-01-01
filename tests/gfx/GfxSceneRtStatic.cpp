// What a scene whose meshes live in GPU buffers costs per frame, and what a
// write to such a buffer does.
//
// A primitive behind a PBR Mesh is such a mesh: the avnd bridge uploads the
// primitive's vertices into a buffer of its own and PBR Mesh publishes that
// buffer's handle. The Scene Preprocessor mirrors it into its mesh arena with
// a GPU copy, and the scene's acceleration structure is built from the arena.
// The handle is the same whether or not the buffer was written, so the
// writers say when they write (RenderList::noteBufferContent): the bridge when
// it uploads, a compute shader when it runs.
//
//   - a cube behind PBR Mesh, traced: over frames in which nothing is written,
//     no copy into the arena, no copy into the staging buffer, no refit, no
//     build of the top level, no native section but the tracer's own, and
//     ACCUMULATION_INDEX counts. The cube's vertices rewritten (same counts,
//     same buffer, nothing published): one frame of copies, one refit, one
//     top level build, ACCUMULATION_INDEX 0 in that frame, and the picture
//     follows;
//   - a square written by a compute shader every frame, behind PBR Mesh:
//     refitted every frame, ACCUMULATION_INDEX stays 0, the picture follows
//     the shader's control;
//   - the same cube rasterized, on every backend: the copies are made once,
//     and the pictures are those of a run that copies in every frame
//     (forceGpuMeshCopies).
#include "GfxHalpNodes.hpp"
#include "GfxSceneRt.hpp"

#include <score_test/Document.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <Threedim/PBRMesh.hpp>
#include <Threedim/Primitive.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <atomic>

using namespace score::test;
using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

// Where the cube is along x; the test moves it between frames.
std::atomic<float> g_cubeShift{0.f};

// The unit cube [0, 1]^3, moved along x by rewriting its vertices: the same
// vertex count in the same buffer, as an animated CPU mesh does.
struct ShiftedCube : Threedim::Cube
{
  halp_meta(name, "Shifted cube")
  halp_meta(c_name, "scene_rt_static_shifted_cube")
  halp_meta(uuid, "5f0c1c0e-9a53-4d35-8a57-0d6f6f6a7b01")

  void operator()()
  {
    const float want = g_cubeShift.load();
    if(want != m_applied)
    {
      const int vertices = outputs.geometry.mesh.vertices;
      for(int v = 0; v < vertices; v++)
        complete[std::size_t(v) * 3] += want - m_applied;
      m_applied = want;
      outputs.geometry.mesh.buffers.main_buffer.dirty = true;
      outputs.geometry.dirty_mesh = true;
    }
    apply_transform(inputs, outputs.geometry);
  }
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
  root->id = ossia::scene_node_id{0x57A71CCAull};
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

struct Phase
{
  ReadbackImage img;
  NodeStats node;
  SceneStats scene;
  uint64_t tlasBuilds{};
  uint64_t sceneSerial{};
  uint64_t meshCopies{};
  uint64_t nativeSections{};
  const void* meshList{};
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
};

uint64_t meshCopies(score::gfx::Node& n)
{
  auto [rl, r] = rendererOf(n);
  return rl ? rl->registry().meshGpuCopies() : 0;
}

// producer (a geometry) -> PBR Mesh -> Scene Preprocessor -> rtn-accumulation.rt
// (camera five units in front of the origin) -> sink.
template <typename MakeProducer, typename Scenario>
Out traced(MakeProducer&& makeProducer, Scenario&& scenario)
{
  Out out;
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
    const int producer = makeProducer(p, procs, ctx);
    const int mesh = p.addNode(procs.make<Threedim::PBRMesh>(ctx));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int camera = p.addNode(std::make_unique<scene::StaticSceneNode>(cameraScene()));
    const int node = p.addRaytrace(fixture("rtn-accumulation.rt"));
    if(producer < 0 || mesh < 0 || flat < 0 || camera < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    auto& isf = *p.isf(node);
    const int cameraPort = isf.cameraInput();
    if(cameraPort < 0)
    {
      out.err = "the shader has no camera input";
      return;
    }
    p.wire(producer >= 1000 ? p.geometryOut(producer - 1000, 0) : p.nodeGeometryOut(producer, 0),
           nth_geometry_input(*p.node(mesh), 0));
    p.wire(p.nodeSceneOut(mesh, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    p.wire(p.nodeSceneOut(camera, 0), isf.input[cameraPort]);
    const int sink = p.addSink({W, H});
    // The persistent image is a written input: its port comes first.
    p.wire(isf.output.back(), p.sinkInput(sink));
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
      ph.node = rtStats(isf);
      ph.scene = sceneStats(isf);
      ph.meshCopies = meshCopies(isf);
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
      ph.nativeSections = score::gfx::rtNativeSectionCount();
      if(const auto tlas = publishedTlas(isf))
      {
        ph.tlasBuilds = tlas->builds;
        ph.sceneSerial = tlas->sceneSerial;
      }
#endif
      if(auto* r = rtRenderer(isf))
        ph.meshList = r->geometry.meshes.get();
      out.phase[name] = std::move(ph);
    };
    scenario(p, producer, grab);
  });
  out.validation = MessageCapture::validationMessages();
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

// rtn-accumulation.rt: blue is 255 where the camera ray hits, 128 where it
// misses.
bool hit(const ReadbackImage& img, int x, int y)
{
  return pixel(img, x, y)[2] > 200;
}

// The pixel of the point (x, y) of the plane z = `z`, seen by the camera at
// (0, 0, 5) looking down -z with a 45 degree vertical field of view.
std::array<int, 2> pixelOf(double x, double y, double z)
{
  const double half = (5.0 - z) * 0.41421356;
  return {int(std::floor(W * 0.5 + W * 0.5 * x / half)),
          int(std::floor(H * 0.5 - H * 0.5 * y / half))};
}

const Out& cubeRun()
{
  static const Out out = [] {
    g_cubeShift = 0.f;
    return traced(
        [](GfxPipeline& p, HalpProcesses& procs, const auto& ctx) {
      return p.addNode(procs.template make<ShiftedCube>(ctx));
    },
        [](GfxPipeline& p, int, const auto& grab) {
      p.render(4);
      grab("first");
      p.render(6);
      grab("still");
      // The vertices are rewritten: the cube is 1.5 to the left.
      g_cubeShift = -1.5f;
      p.render(1);
      grab("moved");
      p.render(3);
      grab("moved+3");
      g_cubeShift = 0.f;
    });
  }();
  return out;
}

const Out& computeRun()
{
  static const Out out = traced(
      [](GfxPipeline& p, HalpProcesses&, const auto&) {
    const int csf = p.addCsf(fixture("rts-moving-quad.cs"));
    return csf < 0 ? -1 : 1000 + csf;
  },
      [](GfxPipeline& p, int producer, const auto& grab) {
    auto& csf = *p.isf(producer - 1000);
    setControl(csf, nth_control_input(csf, 0), -1.f);
    p.render(4);
    grab("first");
    p.render(5);
    grab("still");
    setControl(csf, nth_control_input(csf, 0), 1.f);
    p.render(2);
    grab("moved");
  });
  return out;
}
}

TEST_CASE(
    "scene TLAS: a primitive behind PBR Mesh costs nothing in a frame where nothing "
    "is written",
    "[gfx][rt][scene][static][vulkan]")
{
  const Out& out = cubeRun();
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  // The cube's front face is the square [0, 1]^2 of the plane z = 1.
  const auto inside = pixelOf(0.5, 0.5, 1.0);
  const auto outside = pixelOf(-1.0, 0.5, 1.0);
  CHECK(hit(first.img, inside[0], inside[1]));
  CHECK_FALSE(hit(first.img, outside[0], outside[1]));
  CHECK(hit(still.img, inside[0], inside[1]));
  CHECK_FALSE(hit(still.img, outside[0], outside[1]));

  // One mesh, in GPU buffers: built once, for updating.
  CHECK(first.scene.blasCount == 1);
  CHECK(first.scene.blasBuilds == 1);
  CHECK(first.meshCopies > 0);

  // Six frames in which nothing is written.
  CHECK(still.meshCopies == first.meshCopies);
  CHECK(still.scene.copies == first.scene.copies);
  CHECK(still.scene.blasBuilds == first.scene.blasBuilds);
  CHECK(still.scene.blasRefits == first.scene.blasRefits);
  CHECK(still.scene.blasEvictions == first.scene.blasEvictions);
  CHECK(still.tlasBuilds == first.tlasBuilds);
  CHECK(still.sceneSerial == first.sceneSerial);
  CHECK(still.meshList == first.meshList);
  // One native section a frame: the tracer's.
  CHECK(still.nativeSections == first.nativeSections + 6);
  // And the picture accumulates.
  CHECK(still.node.accumulationIndex == first.node.accumulationIndex + 6);
  CHECK(still.node.accumulationResets == first.node.accumulationResets);
  CHECK(pixel(still.img, 1, 1)[0] == int(still.node.accumulationIndex));
  CHECK(still.node.skippedTraces == 0);
}

TEST_CASE(
    "scene TLAS: a primitive behind PBR Mesh whose vertices are rewritten is refitted "
    "once, and restarts the accumulation",
    "[gfx][rt][scene][static][vulkan]")
{
  const Out& out = cubeRun();
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");
  const Phase& later = phase(out, "moved+3");

  // The picture follows: the front face is now [-1.5, -0.5] x [0, 1].
  const auto was = pixelOf(0.5, 0.5, 1.0);
  const auto is = pixelOf(-1.0, 0.5, 1.0);
  CHECK(hit(moved.img, is[0], is[1]));
  CHECK_FALSE(hit(moved.img, was[0], was[1]));

  // Nothing was published: the same geometry, the same structure, refitted.
  CHECK(moved.meshList == still.meshList);
  CHECK(moved.scene.blasCount == 1);
  CHECK(moved.scene.blasBuilds == still.scene.blasBuilds);
  CHECK(moved.scene.blasRefits == still.scene.blasRefits + 1);
  CHECK(moved.tlasBuilds == still.tlasBuilds + 1);
  // The streams the mesh has on the GPU are copied again, once.
  CHECK(moved.meshCopies == still.meshCopies + first.meshCopies);
  // A refit reads the positions and the indices from the staging buffer.
  CHECK(moved.scene.copies == still.scene.copies + 2);
  CHECK(moved.sceneSerial != still.sceneSerial);
  CHECK(moved.node.accumulationIndex == 0);
  CHECK(moved.node.accumulationResets == still.node.accumulationResets + 1);
  CHECK(pixel(moved.img, 1, 1)[0] == 0);

  // And then nothing again.
  CHECK(hit(later.img, is[0], is[1]));
  CHECK(later.meshCopies == moved.meshCopies);
  CHECK(later.scene.copies == moved.scene.copies);
  CHECK(later.scene.blasRefits == moved.scene.blasRefits);
  CHECK(later.tlasBuilds == moved.tlasBuilds);
  CHECK(later.sceneSerial == moved.sceneSerial);
  CHECK(later.node.accumulationIndex == 3);
  CHECK(later.nativeSections == moved.nativeSections + 3);
}

TEST_CASE(
    "scene TLAS: a mesh a compute shader writes every frame is refitted every frame "
    "and does not accumulate",
    "[gfx][rt][scene][static][vulkan]")
{
  const Out& out = computeRun();
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");

  // A square of half side 0.4 around (-1, 0), then around (1, 0), in z = 0.
  const auto left = pixelOf(-1.0, 0.0, 0.0);
  const auto right = pixelOf(1.0, 0.0, 0.0);
  CHECK(hit(first.img, left[0], left[1]));
  CHECK_FALSE(hit(first.img, right[0], right[1]));
  CHECK(hit(still.img, left[0], left[1]));
  CHECK(hit(moved.img, right[0], right[1]));
  CHECK_FALSE(hit(moved.img, left[0], left[1]));

  CHECK(first.scene.blasCount == 1);
  CHECK(first.scene.blasBuilds == 1);
  // The shader ran in each of the five frames: five copies of the positions
  // into the arena, five refits, five top level builds.
  CHECK(still.meshCopies == first.meshCopies + 5);
  CHECK(still.scene.blasBuilds == 1);
  CHECK(still.scene.blasRefits == first.scene.blasRefits + 5);
  CHECK(still.tlasBuilds == first.tlasBuilds + 5);
  CHECK(still.sceneSerial == first.sceneSerial + 5);
  CHECK(still.meshList == first.meshList);
  // What is traced changed in every frame: nothing to accumulate.
  CHECK(first.node.accumulationIndex == 0);
  CHECK(still.node.accumulationIndex == 0);
  CHECK(moved.node.accumulationIndex == 0);
  CHECK(pixel(still.img, 1, 1)[0] == 0);
  CHECK(still.node.accumulationResets == first.node.accumulationResets + 5);
  CHECK(moved.scene.blasBuilds == 1);
  CHECK(moved.scene.blasRefits == still.scene.blasRefits + 2);
}

TEST_CASE(
    "scene TLAS: static and animated GPU meshes, no validation message",
    "[gfx][rt][scene][static][vulkan]")
{
  for(const Out* out : {&cubeRun(), &computeRun()})
  {
    require(*out);
    requireValidationLayer();
    for(const auto& m : out->validation)
      UNSCOPED_INFO(m);
    CHECK(out->validation.empty());
  }
}

namespace
{
struct RasterRun
{
  bool skipped{};
  std::string err;
  ReadbackImage first, still, moved, later;
  uint64_t copiesFirst{}, copiesStill{}, copiesMoved{}, copiesLater{};
};

RasterRun rasterized(score::gfx::GraphicsApi api, bool copyEveryFrame)
{
  RasterRun out;
  g_cubeShift = 0.f;
  score::gfx::forceGpuMeshCopies(copyEveryFrame);
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      out.err = "no document";
      return;
    }
    const auto& ctx = doc->context();
    HalpProcesses procs;
    GfxPipeline p;
    const int cube = p.addNode(procs.make<ShiftedCube>(ctx));
    const int mesh = p.addNode(procs.make<Threedim::PBRMesh>(ctx));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster
        = p.addRaster(corpus("rr-sinkdepth-greater.vs"), corpus("rr-sinkdepth-greater.fs"));
    if(cube < 0 || mesh < 0 || flat < 0 || raster < 0)
    {
      out.err = "build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(cube, 0), nth_geometry_input(*p.node(mesh), 0));
    p.wire(p.nodeSceneOut(mesh, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    auto& node = *p.isf(raster);
    p.render(4);
    out.first = p.readback(sink);
    out.copiesFirst = meshCopies(node);
    p.render(6);
    out.still = p.readback(sink);
    out.copiesStill = meshCopies(node);
    g_cubeShift = -0.5f;
    p.render(1);
    out.moved = p.readback(sink);
    out.copiesMoved = meshCopies(node);
    p.render(3);
    out.later = p.readback(sink);
    out.copiesLater = meshCopies(node);
  });
  score::gfx::forceGpuMeshCopies(false);
  g_cubeShift = 0.f;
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
    "scene preprocessor: a GPU mesh whose producer says when it writes is copied "
    "into the arena only then, with the pictures of a copy in every frame",
    "[gfx][scene][static]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const RasterRun once = rasterized(api, false);
  if(once.skipped)
    SKIP("backend unavailable");
  const RasterRun always = rasterized(api, true);
  INFO("error: " << once.err << " / " << always.err);
  REQUIRE(once.err.empty());
  REQUIRE(always.err.empty());
  REQUIRE(once.first.valid());
  REQUIRE(always.first.valid());

  // The cube is drawn.
  CHECK(lit(once.first) > 20);

  // Copied when it appeared, and when it was rewritten.
  CHECK(once.copiesFirst > 0);
  CHECK(once.copiesStill == once.copiesFirst);
  CHECK(once.copiesMoved == 2 * once.copiesFirst);
  CHECK(once.copiesLater == once.copiesMoved);
  // The other run copies in each of its fourteen frames.
  CHECK(always.copiesFirst == 4 * once.copiesFirst);
  CHECK(always.copiesLater == 14 * once.copiesFirst);

  // The same pictures, pixel for pixel.
  CHECK(differing(once.first, always.first) == 0);
  CHECK(differing(once.still, always.still) == 0);
  CHECK(differing(once.moved, always.moved) == 0);
  CHECK(differing(once.later, always.later) == 0);
  // And the rewritten cube is where it was written.
  CHECK(differing(once.still, once.first) == 0);
  CHECK(differing(once.moved, once.still) > 0);
  CHECK(differing(once.later, once.moved) == 0);
}
