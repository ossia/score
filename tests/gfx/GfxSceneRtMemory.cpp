// The memory and the work of the scene's bottom-level structures.
//
//   - 2,000 meshes: their structures are ranges of a few large buffers
//     (RtAsPool), not 2,000 device allocations;
//   - meshes large enough to be worth it are compacted a few frames after
//     they were built: less memory, the same picture, and then nothing more
//     is recorded. A driver whose compacted size is the built size (lavapipe)
//     has nothing to give: there nothing is copied, and each mesh keeps its
//     one structure. Which of the two it is, the test asks the device itself;
//   - a scene replaced by a small one gives the memory back;
//   - a build budget of one mesh a frame: the scene appears mesh by mesh
//     (RtPublishedTlas::pending says how many are missing, sceneSerial moves
//     in each of those frames) and ends as the picture of the scene built at
//     once; two preprocessors that share the budget both get there;
//   - a memory budget with room for two meshes of six: the others are left
//     out, said once, and are built when there is room, whether the budget
//     grew or compactions freed it;
//   - two outputs, each with its device: one budget for both, and the one that
//     goes gives its share back to the other.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr int W = 128;
constexpr int H = 128;

// A square of half side `half` in n x n cells: 2 n^2 triangles.
MeshData gridMesh(float half, int n)
{
  MeshData m;
  for(int j = 0; j <= n; j++)
    for(int i = 0; i <= n; i++)
    {
      m.positions.insert(
          m.positions.end(),
          {-half + 2.f * half * i / n, -half + 2.f * half * j / n, 0.f});
      m.normals.insert(m.normals.end(), {0.f, 0.f, 1.f});
    }
  for(int j = 0; j < n; j++)
    for(int i = 0; i < n; i++)
    {
      const uint32_t a = uint32_t(j * (n + 1) + i), b = a + 1, c = a + uint32_t(n + 1),
                     d = c + 1;
      m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
    }
  return m;
}

struct Phase
{
  ReadbackImage img;
  NodeStats node;
  SceneStats scene;
  uint64_t tlasBuilds{};
  uint64_t sceneSerial{};
  uint32_t pending{};
  uint32_t overBudget{};
  uint32_t instances{};
  uint64_t nativeSections{};
};

// What the device answers for one mesh, asked without the scene's cache.
struct CompactedSize
{
  uint64_t built{};
  uint64_t compacted{};
  std::string error;
  bool smaller() const { return compacted < built; }
};

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
CompactedSize
askCompactedSize(QRhi& rhi, const score::gfx::RayTracingCaps& caps, const MeshData& mesh)
{
  using namespace score::gfx;
  CompactedSize out;
  const RtDevice dev = RtDevice::fromRhi(rhi, caps);
  RtRetireQueue retire{rhi.resourceLimit(QRhi::FramesInFlight)};
  RtAccelerationStructureBuilder builder;
  const auto input = [&](const auto& data) {
    const std::size_t bytes = data.size() * sizeof(data[0]);
    RtBuffer b = RtBuffer::create(
        dev, bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 16);
    if(b && b.mapped)
      std::memcpy(b.mapped, data.data(), bytes);
    return b;
  };
  RtBuffer positions = input(mesh.positions), indices = input(mesh.indices);
  RtBlasGeometry geometry;
  geometry.triangles = {RtTriangles{
      .vertices = positions.address,
      .vertexCount = uint32_t(mesh.positions.size() / 3),
      .indices = indices.address,
      .indexType = VK_INDEX_TYPE_UINT32,
      .triangleCount = uint32_t(mesh.indices.size() / 3)}};
  RtAccelerationStructure blas
      = RtAccelerationStructure::createBlas(dev, geometry, {}, &out.error);
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
  info.queryCount = 1;
  VkQueryPool pool = VK_NULL_HANDLE;
  dev.vk.CreateQueryPool(dev.dev, &info, nullptr, &pool);

  QRhiCommandBuffer* cb{};
  if(!blas || !pool || rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
  {
    out.error += " (no structure, query pool or frame to ask with)";
  }
  else
  {
    const RtFrameCommands cmd = rtBeginNative(rhi, *cb);
    if(cmd && builder.addBlas(blas, geometry, false, &out.error)
       && builder.record(
           dev, cmd, retire, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
           &out.error))
    {
      VkMemoryBarrier built{};
      built.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      built.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
      built.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
      dev.vk.CmdPipelineBarrier(
          cmd.cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &built, 0, nullptr,
          0, nullptr);
      dev.vk.CmdResetQueryPool(cmd.cb, pool, 0, 1);
      dev.vk.CmdWriteAccelerationStructuresPropertiesKHR(
          cmd.cb, 1, &blas.handle, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
          pool, 0);
    }
    rtEndNative(*cb);
    // QRhi may return before the commands have run: the answer is there, and the
    // structure can go, once they have.
    rhi.endOffscreenFrame();
    rhi.finish();
    VkDeviceSize size{};
    if(out.error.empty()
       && dev.vk.GetQueryPoolResults(
              dev.dev, pool, 0, 1, sizeof size, &size, sizeof size, VK_QUERY_RESULT_64_BIT)
              == VK_SUCCESS)
    {
      out.built = blas.size;
      out.compacted = size;
    }
  }
  if(pool)
    dev.vk.DestroyQueryPool(dev.dev, pool, nullptr);
  builder.release(retire);
  retire.drain(dev);
  blas.destroy(dev);
  positions.destroy(dev);
  indices.destroy(dev);
  return out;
}
#endif

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  CompactedSize device;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
  std::vector<std::string> said;
};

// scene -> Scene Preprocessor -> rtn-camera.rt (a colour per draw where the
// camera ray hits) -> sink. `scenario(sceneNode, render-and-grab)`.
// With `askAbout`, the device is asked afterwards what it compacts that mesh
// to.
template <typename Scenario>
Out run(
    std::shared_ptr<ossia::scene_state> first, Scenario&& scenario,
    const MeshData* askAbout = nullptr)
{
  Out out;
  const score::gfx::RtSceneBudget defaults{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    const Capturing<PreprocessorMessages> listening;
    GfxPipeline p;
    auto source = std::make_unique<scene::StaticSceneNode>(std::move(first));
    auto* sceneNode = source.get();
    const int sceneIdx = p.addNode(std::move(source));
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
    const auto grab = [&](int frames, const std::string& name) {
      p.render(frames);
      Phase ph;
      ph.img = p.readback(sink);
      ph.node = rtStats(*p.isf(node));
      ph.scene = sceneStats(*p.isf(node));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
      ph.nativeSections = score::gfx::rtNativeSectionCount();
      if(const auto tlas = publishedTlas(*p.isf(node)))
      {
        ph.tlasBuilds = tlas->builds;
        ph.sceneSerial = tlas->sceneSerial;
        ph.pending = tlas->pending;
        ph.overBudget = tlas->overBudget;
        ph.instances = tlas->instanceCount;
      }
#endif
      out.phase[name] = std::move(ph);
    };
    scenario(*sceneNode, grab);
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(askAbout)
    {
      const auto st = p.sink(0)->renderState();
      out.device = askCompactedSize(*st->rhi, st->caps.rayTracing, *askAbout);
    }
#endif
    out.said = PreprocessorMessages::all();
  });
  score::gfx::setRtSceneBudget(defaults);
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

const Phase& phase(const Out& out, const std::string& name)
{
  INFO("phase: " << name);
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  INFO("refusal: " << it->second.node.refusal);
  REQUIRE(it->second.node.refusal.empty());
  REQUIRE(it->second.img.valid());
  return it->second;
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

// rtn-camera.rt colours a hit by its draw; a miss is dark blue.
bool hitAt(const ReadbackImage& img, double x, double y)
{
  const RGBA c = at(img, x, y);
  return c[3] == 255 && !close(c, kMiss);
}

// Six squares of 8,192 triangles each, in two rows of three: large enough
// to be compacted.
constexpr int kBig = 6;
std::array<float, 3> bigPlace(int k)
{
  return {-1.3f + 1.3f * float(k % 3), k < 3 ? 0.7f : -0.7f, 0.f};
}
const MeshData& bigMesh()
{
  static const MeshData data = gridMesh(0.45f, 64);
  return data;
}
std::shared_ptr<ossia::scene_state> bigScene(int64_t version, uint64_t ids = 0xB16000, float dx = 0.f)
{
  const MeshData& data = bigMesh();
  std::vector<Placement> placements;
  for(int k = 0; k < kBig; k++)
  {
    auto at = bigPlace(k);
    at[0] += dx;
    placements.push_back({makeMesh(data, ids + uint64_t(k), nullptr), at});
  }
  return makeScene(placements, {}, version);
}

const Out& compactionRun()
{
  static const Out out = run(bigScene(1), [](scene::StaticSceneNode& scene, const auto& grab) {
    grab(1, "first");
    grab(8, "settled");
    grab(4, "still");

    // Replaced by one small square: other meshes, the six are let go of.
    scene.state = makeScene(
        {{makeMesh(quad(0.3f, 0.3f), 0x5A11001, nullptr), {0.f, 0.f, 0.f}}}, {}, 2);
    grab(1, "swapped");
    grab(10, "emptied");
  }, &bigMesh());
  return out;
}

// Whether the device compacts one of the squares to less than it was built
// in; says so when it does not.
bool deviceCompacts(const Out& out)
{
  INFO("asking the device for the compacted size: " << out.device.error);
  REQUIRE(out.device.built > 0);
  REQUIRE(out.device.compacted > 0);
  if(!out.device.smaller())
    WARN(
        "this driver compacts nothing: it answers " << out.device.compacted
                                                    << " bytes for a structure of "
                                                    << out.device.built
                                                    << ". Expecting no copy, and one "
                                                       "structure for each mesh");
  return out.device.smaller();
}
}

TEST_CASE(
    "scene memory: 2,000 bottom levels are ranges of a few buffers",
    "[gfx][rt][scene][memory][vulkan]")
{
  // 50 x 40 squares of half side 0.02, 0.08 apart, one mesh each.
  const auto place = [](int k) {
    return std::array<float, 3>{-1.96f + 0.08f * float(k % 50), -1.56f + 0.08f * float(k / 50), 0.f};
  };
  std::vector<Placement> placements;
  const MeshData data = quad(0.02f, 0.02f);
  for(int k = 0; k < 2000; k++)
    placements.push_back({makeMesh(data, 0x2000000 + uint64_t(k), nullptr), place(k)});

  static const Out out
      = run(makeScene(placements, {}, 1), [](scene::StaticSceneNode&, const auto& grab) {
    grab(3, "first");
    grab(3, "still");
  });
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  CHECK(first.scene.blasCount == 2000);
  CHECK(first.scene.blasBuilds == 2000);
  CHECK(first.instances == 2000);
  CHECK(first.pending == 0);
  CHECK(first.overBudget == 0);
  // One device allocation each would be 2,000 of the 4,096 a device may
  // take. They are in a handful of buffers.
  CHECK(first.scene.poolBlocks >= 1);
  CHECK(first.scene.poolBlocks <= 4);
  CHECK(first.scene.poolBlocksOpened <= 4);
  CHECK(first.scene.poolReserved >= first.scene.blasBytes);
  CHECK(first.scene.poolReserved <= 32u * 1024u * 1024u);
  // Too small to be worth compacting.
  CHECK(still.scene.compactions == 0);

  // The squares are where they were put: the centre of every 37th one, and
  // nothing outside the grid.
  int missing = 0;
  for(int k = 0; k < 2000; k += 37)
  {
    const auto c = place(k);
    missing += !hitAt(first.img, c[0], c[1]);
  }
  CHECK(missing == 0);
  CHECK(close(at(first.img, 0., 1.9), kMiss));
  CHECK(close(at(first.img, 0., -1.9), kMiss));

  // And a still scene records nothing more.
  CHECK(still.scene.blasBuilds == 2000);
  CHECK(still.tlasBuilds == first.tlasBuilds);
  CHECK(still.nativeSections == first.nativeSections + 3);
  CHECK(differing(first.img, still.img) == 0);
  checkNoValidationMessage(out.validation);
}

TEST_CASE(
    "scene memory: large static bottom levels are compacted, with the same picture",
    "[gfx][rt][scene][memory][vulkan]")
{
  const Out& out = compactionRun();
  require(out);
  const Phase& first = phase(out, "first");
  const Phase& settled = phase(out, "settled");
  const Phase& still = phase(out, "still");

  // The frame they were built in: nothing compacted yet.
  CHECK(first.scene.blasCount == kBig);
  CHECK(first.scene.blasBuilds == kBig);
  CHECK(first.scene.compactions == 0);
  REQUIRE(first.scene.blasBytes > 0);
  for(int k = 0; k < kBig; k++)
  {
    const auto c = bigPlace(k);
    INFO("square " << k);
    CHECK(hitAt(first.img, c[0], c[1]));
    CHECK(hitAt(first.img, c[0] + 0.4, c[1] - 0.4));
  }
  CHECK(close(at(first.img, -0.65, 0.), kMiss));

  const bool compacts = deviceCompacts(out);
  const uint64_t copies = compacts ? kBig : 0;
  CHECK(settled.scene.compactions == copies);
  CHECK(settled.scene.blasCount == kBig);
  CHECK(settled.scene.blasBuilds == kBig);
  if(compacts)
  {
    // A few frames later each has been replaced by its compacted copy.
    CHECK(settled.scene.compactedFrom == first.scene.blasBytes);
    CHECK(settled.scene.compactedTo < settled.scene.compactedFrom);
    CHECK(settled.scene.blasBytes == settled.scene.compactedTo);
    // By a good deal: a structure built to be traced fast is compacted to
    // well under what it was built in.
    CHECK(settled.scene.compactedTo * 10 < settled.scene.compactedFrom * 9);
    // The top level was built again over the copies, once or twice (the
    // answers may come in two frames).
    CHECK(settled.tlasBuilds > first.tlasBuilds);
    CHECK(settled.tlasBuilds <= first.tlasBuilds + 2);
  }
  else
  {
    // Nothing to gain: no copy, no second structure, no other top level.
    CHECK(settled.scene.compactedFrom == 0);
    CHECK(settled.scene.compactedTo == 0);
    CHECK(settled.scene.blasBytes == first.scene.blasBytes);
    CHECK(settled.scene.poolReserved == first.scene.poolReserved);
    CHECK(settled.scene.poolBlocksOpened == first.scene.poolBlocksOpened);
    CHECK(settled.tlasBuilds == first.tlasBuilds);
  }
  // The originals were let go of.
  CHECK(settled.scene.blasEvictions == first.scene.blasEvictions);
  // The same picture, pixel for pixel.
  CHECK(differing(first.img, settled.img) == 0);
  // And nothing was skipped.
  CHECK(settled.sceneSerial == first.sceneSerial);
  CHECK(settled.node.skippedTraces == 0);

  // And then nothing: four frames, four native sections (the tracer's).
  CHECK(still.scene.compactions == copies);
  CHECK(still.tlasBuilds == settled.tlasBuilds);
  CHECK(still.nativeSections == settled.nativeSections + 4);
  CHECK(differing(first.img, still.img) == 0);
}

TEST_CASE(
    "scene memory: a scene that is replaced gives its memory back",
    "[gfx][rt][scene][memory][vulkan]")
{
  const Out& out = compactionRun();
  require(out);
  const Phase& still = phase(out, "still");
  const Phase& emptied = phase(out, "emptied");

  CHECK(hitAt(emptied.img, 0., 0.));
  CHECK(close(at(emptied.img, -1.3, 0.7), kMiss));
  // One small structure is left of seven.
  CHECK(emptied.scene.blasCount == 1);
  CHECK(emptied.scene.blasEvictions == still.scene.blasEvictions + kBig);
  CHECK(emptied.scene.blasBytes < still.scene.blasBytes / 100);
  // The buffers the six were in are gone, or all but the one the small
  // structure is in.
  CHECK(emptied.scene.poolBlocks == 1);
  CHECK(emptied.scene.poolBlocksClosed >= 1);
  CHECK(emptied.scene.poolReserved <= 4u * 1024u * 1024u);
  CHECK(emptied.scene.poolReserved < still.scene.poolReserved);
  CHECK(emptied.node.skippedTraces == 0);

  checkNoValidationMessage(out.validation);
}

// The Scene Preprocessor moves the vertices of what is left of a large scene to
// smaller buffers: the structures built from them stay as they are.
TEST_CASE(
    "scene memory: meshes that move to smaller vertex buffers are not built again",
    "[gfx][rt][scene][memory][vulkan]")
{
  constexpr const char* kStart = "SCORE_GFX_MESH_ARENA_VERTICES";
  qputenv(kStart, "8192");
  static const Out out = [] {
    const MeshData data = gridMesh(0.45f, 64);
    std::vector<Placement> all;
    for(int k = 0; k < kBig; k++)
      all.push_back({makeMesh(data, 0xB18000 + uint64_t(k), nullptr), bigPlace(k)});
    const std::vector<Placement> last(all.end() - 2, all.end());
    return run(
        makeScene(all, {}, 1), [&](scene::StaticSceneNode& scene, const auto& grab) {
      grab(8, "settled");
      // A build of both would take two frames.
      score::gfx::RtSceneBudget budget;
      budget.buildTrianglesPerFrame = 8192;
      score::gfx::setRtSceneBudget(budget);
      scene.state = makeScene(last, {}, 2);
      for(int f = 1; f <= 310; f++)
        grab(1, "frame" + std::to_string(f));
    });
  }();
  qunsetenv(kStart);
  require(out);
  for(int f = 1; f <= 310; f++)
  {
    INFO("frame " << f);
    const Phase& ph = phase(out, "frame" + std::to_string(f));
    CHECK(ph.scene.blasBuilds == uint64_t(kBig));
    CHECK(ph.pending == 0);
    for(int k = 0; k < kBig; k++)
    {
      const auto c = bigPlace(k);
      INFO("square " << k);
      CHECK(hitAt(ph.img, c[0], c[1]) == (k >= kBig - 2));
    }
  }
  checkNoValidationMessage(out.validation);
}

TEST_CASE(
    "scene memory: a build budget spreads the bottom levels over frames",
    "[gfx][rt][scene][memory][vulkan]")
{
  static const Out out = run(bigScene(1, 0xB17000), [](scene::StaticSceneNode&, const auto& grab) {
    // One square's worth of triangles a frame.
    score::gfx::RtSceneBudget budget;
    budget.buildTrianglesPerFrame = 8192;
    score::gfx::setRtSceneBudget(budget);
    for(int f = 1; f <= 8; f++)
      grab(1, "frame" + std::to_string(f));
  });
  require(out);

  // Frame k has built the first k squares; the others are not there yet.
  for(int f = 1; f <= kBig; f++)
  {
    const Phase& ph = phase(out, "frame" + std::to_string(f));
    INFO("frame " << f);
    CHECK(ph.scene.blasBuilds == uint64_t(f));
    CHECK(ph.scene.blasCount == uint32_t(f));
    CHECK(ph.pending == uint32_t(kBig - f));
    // Every draw has its instance from the first frame on: an instance
    // whose bottom level is missing is inactive.
    CHECK(ph.instances == uint32_t(kBig));
    CHECK(ph.node.skippedTraces == 0);
    for(int k = 0; k < kBig; k++)
    {
      const auto c = bigPlace(k);
      INFO("square " << k);
      CHECK(hitAt(ph.img, c[0], c[1]) == (k < f));
    }
    // What is traced changed: an accumulation would start over.
    if(f > 1)
      CHECK(ph.sceneSerial
            == phase(out, "frame" + std::to_string(f - 1)).sceneSerial + 1);
  }
  CHECK(phase(out, "frame6").scene.deferredBuilds == 5 + 4 + 3 + 2 + 1);

  // Whole: the picture of the scene built in one frame, and nothing moves.
  const Phase& whole = phase(out, "frame8");
  CHECK(whole.pending == 0);
  CHECK(whole.scene.blasBuilds == uint64_t(kBig));
  CHECK(whole.sceneSerial == phase(out, "frame6").sceneSerial);
  const Out& atOnce = compactionRun();
  require(atOnce);
  CHECK(differing(whole.img, phase(atOnce, "first").img) == 0);

  checkNoValidationMessage(out.validation);
}

TEST_CASE(
    "scene memory: a memory budget leaves out what does not fit, and says so once",
    "[gfx][rt][scene][memory][vulkan]")
{
  // What one of the squares takes, uncompacted.
  const Out& reference = compactionRun();
  require(reference);
  const uint64_t one = phase(reference, "first").scene.blasBytes / kBig;
  REQUIRE(one > 0);

  static const Out out
      = run(bigScene(1, 0xB18000), [one](scene::StaticSceneNode& scene, const auto& grab) {
    // Room for two and a half; nothing is compacted, so that the room does
    // not grow by itself.
    score::gfx::RtSceneBudget budget;
    budget.memoryBytes = one * 5 / 2;
    budget.compactionMinBytes = ~uint64_t(0);
    score::gfx::setRtSceneBudget(budget);
    grab(3, "tight");
    grab(3, "still");

    // More room, and the scene moves: the others are built.
    budget.memoryBytes = one * 8;
    score::gfx::setRtSceneBudget(budget);
    scene.state = bigScene(2, 0xB18000, 0.05f);
    grab(3, "roomy");
  });
  require(out);
  const Phase& tight = phase(out, "tight");
  const Phase& still = phase(out, "still");
  const Phase& roomy = phase(out, "roomy");

  CHECK(tight.scene.blasCount == 2);
  CHECK(tight.scene.blasBuilds == 2);
  CHECK(tight.scene.blasBytes <= one * 5 / 2);
  CHECK(tight.overBudget == uint32_t(kBig - 2));
  CHECK(tight.pending == 0);
  CHECK(tight.instances == uint32_t(kBig));
  CHECK(tight.scene.refusedForMemory == uint64_t(kBig - 2));
  for(int k = 0; k < kBig; k++)
  {
    const auto c = bigPlace(k);
    INFO("square " << k);
    CHECK(hitAt(tight.img, c[0], c[1]) == (k < 2));
  }
  // Refused once each, not once a frame; and a still scene records nothing.
  CHECK(still.scene.refusedForMemory == tight.scene.refusedForMemory);
  CHECK(still.nativeSections == tight.nativeSections + 3);
  int said = 0;
  for(const auto& m : out.said)
    said += m.find("memory budget") != std::string::npos;
  CHECK(said == 1);

  CHECK(roomy.scene.blasCount == uint32_t(kBig));
  CHECK(roomy.overBudget == 0);
  for(int k = 0; k < kBig; k++)
  {
    const auto c = bigPlace(k);
    INFO("square " << k);
    CHECK(hitAt(roomy.img, c[0] + 0.05, c[1]));
  }
  checkNoValidationMessage(out.validation);
}

TEST_CASE(
    "scene memory: the room a compaction frees goes to the meshes left out",
    "[gfx][rt][scene][memory][vulkan]")
{
  // What one of the squares takes, before and after its compaction.
  const Out& reference = compactionRun();
  require(reference);
  const uint64_t one = phase(reference, "first").scene.blasBytes / kBig;
  const uint64_t settled = phase(reference, "settled").scene.blasBytes / kBig;
  REQUIRE(one > 0);
  const bool compacts = deviceCompacts(reference);
  // Two compacted squares leave room for a third in a budget of two and a
  // half.
  if(compacts)
    REQUIRE(2 * settled + one <= one * 5 / 2);

  static const Out out
      = run(bigScene(1, 0xB19000), [one](scene::StaticSceneNode&, const auto& grab) {
    score::gfx::RtSceneBudget budget;
    budget.memoryBytes = one * 5 / 2;
    score::gfx::setRtSceneBudget(budget);
    grab(1, "tight");
    // The scene does not change: only the compactions make room.
    grab(16, "compacted");
  });
  require(out);
  const Phase& tight = phase(out, "tight");
  const Phase& compacted = phase(out, "compacted");

  CHECK(tight.scene.blasCount == 2);
  CHECK(tight.overBudget == uint32_t(kBig - 2));
  CHECK(compacted.scene.blasBytes <= one * 5 / 2);
  const auto third = bigPlace(2);
  if(compacts)
  {
    CHECK(compacted.scene.compactions >= 2);
    CHECK(compacted.scene.blasCount >= 3);
    CHECK(compacted.overBudget <= uint32_t(kBig - 3));
    CHECK(hitAt(compacted.img, third[0], third[1]));
  }
  else
  {
    // No room was freed: the two stay as they are, the others stay out.
    CHECK(compacted.scene.compactions == 0);
    CHECK(compacted.scene.blasCount == 2);
    CHECK(compacted.scene.blasBytes == tight.scene.blasBytes);
    CHECK(compacted.overBudget == uint32_t(kBig - 2));
    CHECK(!hitAt(compacted.img, third[0], third[1]));
    CHECK(differing(tight.img, compacted.img) == 0);
  }
  checkNoValidationMessage(out.validation);
}

namespace
{
struct Two
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ReadbackImage img;
  NodeStats outer, inner;
  SceneStats scene;
  uint32_t pendingOuter{~0u}, pendingInner{~0u};
  uint32_t instancesOuter{}, instancesInner{};
};

// What a scenario of two preprocessors is given.
struct TwoRun
{
  GfxPipeline& p;
  scene::StaticSceneNode& outerScene;
  scene::StaticSceneNode& innerScene;
  score::gfx::Node& outer;
};

// Two scenes, each behind its own Scene Preprocessor and its own tracer, in
// one render list. The picture of the inner tracer is an input of the outer
// one (rts-profile-a.rt: its own scene in the left half of the picture, hits
// in red), so the inner preprocessor is the first of a frame.
template <typename Scenario>
Two runTwoPreprocessors(
    std::shared_ptr<ossia::scene_state> outerState,
    std::shared_ptr<ossia::scene_state> innerState, Scenario&& scenario)
{
  Two out;
  const score::gfx::RtSceneBudget defaults{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto outerSource = std::make_unique<scene::StaticSceneNode>(std::move(outerState));
    auto innerSource = std::make_unique<scene::StaticSceneNode>(std::move(innerState));
    auto* outerNode = outerSource.get();
    auto* innerNode = innerSource.get();
    const int sceneOuter = p.addNode(std::move(outerSource));
    const int sceneInner = p.addNode(std::move(innerSource));
    const int flatOuter = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int flatInner = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int outer = p.addRaytrace(fixture("rts-profile-a.rt"));
    const int inner = p.addRaytrace(fixture("rtn-camera.rt"));
    if(sceneOuter < 0 || sceneInner < 0 || flatOuter < 0 || flatInner < 0 || outer < 0
       || inner < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneOuter, 0), p.nodeSceneIn(flatOuter, 0));
    p.wire(p.nodeSceneOut(sceneInner, 0), p.nodeSceneIn(flatInner, 0));
    p.wire(p.nodeGeometryOut(flatOuter, 0), p.geometryIn(outer, 0));
    p.wire(p.nodeGeometryOut(flatInner, 0), p.geometryIn(inner, 0));
    p.wire(p.imageOut(inner, 0), p.imageIn(outer, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(outer, 0), p.sinkInput(sink));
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
    scenario(TwoRun{p, *outerNode, *innerNode, *p.isf(outer)});
    out.img = p.readback(sink);
    out.outer = rtStats(*p.isf(outer));
    out.inner = rtStats(*p.isf(inner));
    out.scene = sceneStats(*p.isf(outer));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(*p.isf(outer)))
    {
      out.pendingOuter = tlas->pending;
      out.instancesOuter = tlas->instanceCount;
    }
    if(const auto tlas = publishedTlas(*p.isf(inner)))
    {
      out.pendingInner = tlas->pending;
      out.instancesInner = tlas->instanceCount;
    }
#endif
  });
  score::gfx::setRtSceneBudget(defaults);
  return out;
}

void require(const Two& out)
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

std::shared_ptr<ossia::scene_state> smallScene(uint64_t id, int count, int64_t version)
{
  static const MeshData data = quad(0.3f, 0.3f);
  std::vector<Placement> placements;
  for(int k = 0; k < count; k++)
    placements.push_back({makeMesh(data, id, nullptr), {1.2f * float(k), 0.f, 0.f}});
  return makeScene(placements, {}, version);
}
}

TEST_CASE(
    "scene memory: two preprocessors under one build budget both finish their scene",
    "[gfx][rt][scene][memory][vulkan]")
{
  static const Two out = runTwoPreprocessors(
      bigScene(1, 0xB1B000), smallScene(0xB1B100, 1, 1), [](const TwoRun& run) {
    // One large square's worth of triangles a frame, for both scenes
    // together; seven bottom levels at one a frame at most, and frames to
    // spare.
    score::gfx::RtSceneBudget budget;
    budget.buildTrianglesPerFrame = 8192;
    budget.compactionMinBytes = ~uint64_t(0);
    score::gfx::setRtSceneBudget(budget);
    run.p.render(20);
  });
  require(out);
  INFO("refusal: " << out.outer.refusal << " / " << out.inner.refusal);
  REQUIRE(out.outer.refusal.empty());
  REQUIRE(out.inner.refusal.empty());

  CHECK(out.instancesOuter == uint32_t(kBig));
  CHECK(out.instancesInner == 1);
  // What one preprocessor's builds were put off by is not forgotten when the
  // other one asks for its own.
  CHECK(out.scene.blasCount == uint32_t(kBig + 1));
  CHECK(out.scene.blasBuilds == uint64_t(kBig + 1));
  CHECK(out.pendingOuter == 0);
  CHECK(out.pendingInner == 0);
}

TEST_CASE(
    "scene memory: a bottom level whose build another preprocessor gave up is built",
    "[gfx][rt][scene][memory][vulkan]")
{
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  static const Two out = runTwoPreprocessors(
      smallScene(0xB1C000, 1, 1), smallScene(0xB1C001, 1, 1), [](const TwoRun& run) {
    run.p.render(2);
    // From here on a top level takes one instance: the inner preprocessor,
    // with two, queues the build of the mesh both scenes now share, cannot
    // build its top level, and records nothing of what it queued.
    auto [rl, r] = rendererOf(run.outer);
    if(!rl || !rl->rayTracing())
      return;
    rl->rayTracing()->dev.caps.maxInstanceCount = 1;
    run.innerScene.state = smallScene(0xB1C002, 2, 2);
    run.outerScene.state = smallScene(0xB1C002, 1, 2);
    run.p.render(4);
  });
  require(out);
  INFO("refusal: " << out.outer.refusal);
  REQUIRE(out.outer.refusal.empty());
  REQUIRE(out.img.valid());

  // The outer scene's square, in the left half of the picture.
  CHECK(out.instancesOuter == 1);
  const auto px = scenePixel(W / 2, H, 0., 0.);
  const RGBA got = pixel(out.img, px[0], px[1]);
  INFO("got " << str(got));
  CHECK(close(got, kRed));
  CHECK(out.outer.skippedTraces == 0);
#else
  SKIP("built without SCORE_HAS_VULKAN_RAYTRACING");
#endif
}

namespace
{
struct TwoOutputs
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  uint64_t before{};
  // The output that stays: with the other one there, and without it.
  SceneStats first, together, alone;
  uint32_t overTogether{}, overAlone{};
  uint64_t totalTogether{}, totalAlone{}, totalAfter{};
  ReadbackImage img;
  std::vector<std::string> said;
  // What the device says of its memory: is there VK_EXT_memory_budget.
  bool saysHeapUse{};
  score::gfx::RtHeapUse heap;
};

// bigScene -> Scene Preprocessor -> rtn-camera.rt -> sink: an output with a
// QRhi, a registry and bottom levels of its own.
struct OneOutput
{
  GfxPipeline p;
  int node{-1};
  int sink{-1};

  bool create(uint64_t ids, TwoOutputs& out)
  {
    const int scene
        = p.addNode(std::make_unique<scene::StaticSceneNode>(bigScene(1, ids)));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    node = p.addRaytrace(fixture("rtn-camera.rt"));
    if(scene < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return false;
    }
    p.wire(p.nodeSceneOut(scene, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.create(score::gfx::Vulkan))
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
  uint32_t overBudget()
  {
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(*p.isf(node)))
      return tlas->overBudget;
#endif
    return ~0u;
  }
};
}

TEST_CASE(
    "scene memory: two outputs share one memory budget, and one that goes gives its share back",
    "[gfx][rt][scene][memory][vulkan]")
{
  const Out& reference = compactionRun();
  require(reference);
  const uint64_t one = phase(reference, "first").scene.blasBytes / kBig;
  REQUIRE(one > 0);

  static const TwoOutputs out = [one] {
    TwoOutputs out;
    score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
      const Capturing<PreprocessorMessages> listening;
      out.before = score::gfx::RtSceneMemoryShare::total();
      // Room for eight squares and a half: the six of one output, and two of
      // the six of the other.
      score::gfx::RtSceneBudget budget;
      budget.memoryBytes = one * 17 / 2;
      budget.compactionMinBytes = ~uint64_t(0);
      score::gfx::setRtSceneBudget(budget);
      OneOutput stays;
      {
        OneOutput goes;
        if(!goes.create(0xB1D000, out))
          return;
        goes.p.render(3);
        out.first = sceneStats(*goes.p.isf(goes.node));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
        const auto st = goes.p.sink(0)->renderState();
        const auto dev = score::gfx::RtDevice::fromRhi(*st->rhi, st->caps.rayTracing);
        out.saysHeapUse = dev.memoryProperties2 != nullptr;
        out.heap = dev.deviceLocalHeapUse();
#endif
        if(!stays.create(0xB1D100, out))
          return;
        stays.p.render(3);
        out.together = sceneStats(*stays.p.isf(stays.node));
        out.overTogether = stays.overBudget();
        out.totalTogether = score::gfx::RtSceneMemoryShare::total();
      }
      // Its scene does not change: only the room does.
      stays.p.render(4);
      out.alone = sceneStats(*stays.p.isf(stays.node));
      out.overAlone = stays.overBudget();
      out.totalAlone = score::gfx::RtSceneMemoryShare::total();
      out.img = stays.p.readback(stays.sink);
      out.said = PreprocessorMessages::all();
    });
    score::gfx::setRtSceneBudget({});
    out.totalAfter = score::gfx::RtSceneMemoryShare::total();
    return out;
  }();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());

  CHECK((out.heap.budget > 0) == out.saysHeapUse);
  UNSCOPED_INFO("heap budget " << out.heap.budget << " usage " << out.heap.usage);
  CHECK(out.before == 0);
  CHECK(out.first.blasCount == uint32_t(kBig));
  CHECK(out.together.blasCount == 2);
  CHECK(out.overTogether == uint32_t(kBig - 2));
  CHECK(out.totalTogether == one * 8);

  CHECK(out.alone.blasCount == uint32_t(kBig));
  CHECK(out.overAlone == 0);
  CHECK(out.totalAlone == one * kBig);
  REQUIRE(out.img.valid());
  for(int k = 0; k < kBig; k++)
  {
    const auto c = bigPlace(k);
    INFO("square " << k);
    CHECK(hitAt(out.img, c[0], c[1]));
  }
  CHECK(out.totalAfter == 0);

  // Said once, by the output that lacks something, with the figures.
  std::vector<std::string> said;
  for(const auto& m : out.said)
    if(m.find("memory budget") != std::string::npos)
      said.push_back(m);
  REQUIRE(said.size() == 1);
  const auto mib = [](uint64_t bytes) { return std::to_string(bytes >> 20) + " MiB"; };
  INFO(said[0]);
  CHECK(said[0].find(mib(one * 17 / 2)) != std::string::npos);
  CHECK(said[0].find(mib(one * 8)) != std::string::npos);
  CHECK(said[0].find(mib(one * 2)) != std::string::npos);
}

TEST_CASE("scene memory: no validation message", "[gfx][rt][scene][memory][vulkan]")
{
  const Out& out = compactionRun();
  require(out);
  // The cases above check their own runs when the layer listens; this one
  // says, by being skipped, when it does not.
  requireValidationLayer();
  for(const auto& m : out.validation)
    UNSCOPED_INFO(m);
  CHECK(out.validation.empty());
}
