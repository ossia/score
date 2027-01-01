// RenderedRawRaytracePipelineNode over 200 frames of a mesh that moves
// every frame: the picture follows, nothing accumulates in the retire queue,
// nothing is left in it at teardown, and the validation layer has nothing to
// say.
//
// Twice: the mesh in CPU buffers replaced every frame (new copies, new bottom
// levels, the old ones retired), and in QRhi buffers rewritten in place
// (copied on the GPU and rebuilt in place every frame).
//
// Meant to be run under the SDK validation layer at level 2:
//
//   VK_LAYER_PATH=<sdk>/share/vulkan/explicit_layer.d
//   LD_LIBRARY_PATH=<sdk>/lib SCORE_GPU_VALIDATION=2
//
// The layer's messages are captured from the creation of the device to its
// destruction. Without a layer the validation case still runs and says so.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"

#include <Gfx/Graph/rt/RtRenderList.hpp>

#include <score/gfx/Vulkan.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;
constexpr int kFrames = 200;

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  // The frames looked at: frame number -> picture.
  ossia::flat_map<int, ReadbackImage> img;
  Stats stats;
  std::size_t maxPending{};
  std::size_t pendingAtEnd{};
  bool validationLayer{};
  std::vector<std::string> validation;
  std::size_t allocationRemarks{};
  std::vector<std::string> otherLayerMessages;
};

// Where the rectangle is at frame f: it goes right and comes back, and up
// and down more slowly. Half extents (0.5, 0.25).
std::pair<float, float> centre(int f)
{
  const int a = f % 40;
  const int b = f % 100;
  const float x = -1.25f + 2.5f * (a < 20 ? a : 40 - a) / 20.f;
  const float y = -1.5f + 3.f * (b < 50 ? b : 100 - b) / 50.f;
  return {x, y};
}

// Layer messages that are not validation errors: QVulkanInstance logs them
// as "vkDebug: ...".
std::mutex g_otherMutex;
std::vector<std::string> g_other;
QtMessageHandler g_previous{};
void captureOther(QtMsgType t, const QMessageLogContext& c, const QString& m)
{
  if(m.contains(QLatin1String("vkDebug"))
     && !m.contains(QLatin1String("VUID"))
     && !m.contains(QLatin1String("SYNC-HAZARD"))
     && !m.contains(QLatin1String("Validation")))
  {
    std::lock_guard lock{g_otherMutex};
    if(g_other.size() < 256)
      g_other.push_back(m.toStdString());
  }
  if(g_previous)
    g_previous(t, c, m);
}

Out run(bool gpu)
{
  Out out;
  watchRetireQueues();
  {
    std::lock_guard lock{g_otherMutex};
    g_other.clear();
  }
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    // Inside the application, which installs a message handler of its own;
    // from before the device is created until after the pipeline, declared
    // after this, has destroyed it.
    MessageCapture::start();
    g_previous = qInstallMessageHandler(captureOther);
    struct Stop
    {
      ~Stop()
      {
        qInstallMessageHandler(g_previous);
        MessageCapture::stop();
      }
    } stop;
    GfxPipeline p;
    const auto [x0, y0] = centre(0);
    auto src = std::make_unique<GeometrySourceNode>(
        std::vector<TriMesh>{rect(x0, y0, 0.5f, 0.25f)}, gpu);
    auto* source = src.get();
    source->inPlace = gpu;
    const int sourceIdx = p.addNode(std::move(src));
    const int node = p.addRaytrace(fixture("rtn-basic.rt"));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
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
#if QT_HAS_VULKAN
    if(auto* inst = score::gfx::staticVulkanInstance())
      out.validationLayer = inst->layers().contains("VK_LAYER_KHRONOS_validation");
#endif

    const auto pending = [&]() -> std::size_t {
      std::size_t n = 0;
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
      for(auto& [rl, r] : p.isf(node)->renderedNodes)
        if(auto* rt = rl->rayTracing())
          n += rt->retire.pending();
#endif
      return n;
    };

    for(int f = 0; f < kFrames; f++)
    {
      const auto [x, y] = centre(f);
      source->meshes = {rect(x, y, 0.5f, 0.25f)};
      source->changed();
      p.render(1);
      out.maxPending = std::max(out.maxPending, pending());
      if(f % 7 == 0 || f == kFrames - 1)
        out.img[f] = p.readback(sink);
    }
    out.pendingAtEnd = pending();
    out.stats = rtStats(*p.isf(node));
  });
  out.validation = MessageCapture::validationMessages();
  out.allocationRemarks = MessageCapture::allocationRemarkCount();
  {
    std::lock_guard lock{g_otherMutex};
    out.otherLayerMessages = g_other;
  }
  return out;
}

const Out& soak(bool gpu)
{
  static const Out cpu = run(false);
  static const Out onGpu = run(true);
  return gpu ? onGpu : cpu;
}

const Out& required(bool gpu)
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const Out& out = soak(gpu);
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.stats.refusal);
  REQUIRE(out.stats.refusal.empty());
  return out;
}
}

TEST_CASE("ray tracing node soak: the picture follows a moving mesh", "[gfx][rt][node][soak][vulkan]")
{
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out& out = required(gpu);

  REQUIRE(out.img.size() >= 29);
  for(const auto& [f, img] : out.img)
  {
    INFO("frame " << f);
    REQUIRE(img.valid());
    const auto [x, y] = centre(f);
    // Inside, and just outside each side.
    check(img, x, y, kWhite);
    check(img, x - 0.4, y - 0.18, kWhite);
    check(img, x + 0.4, y + 0.18, kWhite);
    for(const auto& [dx, dy] : std::initializer_list<std::pair<double, double>>{
            {-0.62, 0.}, {0.62, 0.}, {0., -0.37}, {0., 0.37}})
      if(std::abs(x + dx) < 1.95 && std::abs(y + dy) < 1.95)
        check(img, x + dx, y + dy, kMiss);
  }

  CHECK(out.stats.traces == kFrames);
  CHECK(out.stats.blasBuilds == kFrames);
  CHECK(out.stats.tlasBuilds == kFrames);
  if(gpu)
  {
    CHECK(out.stats.cpuUploads == 0);
    CHECK(out.stats.gpuCopies == 2 * kFrames);
  }
  else
  {
    CHECK(out.stats.cpuUploads == kFrames);
    CHECK(out.stats.gpuCopies == 0);
  }
}

TEST_CASE("ray tracing node soak: the retire queue does not grow", "[gfx][rt][node][soak][vulkan]")
{
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out& out = required(gpu);

  INFO("largest number of retired objects waiting: " << out.maxPending);
  if(gpu)
  {
    // Rebuilt in place: nothing is replaced, so nothing is retired after the
    // first frames (the scratch buffer may grow once).
    CHECK(out.maxPending <= 4);
    CHECK(out.pendingAtEnd == 0);
  }
  else
  {
    // A new bottom level and two new buffers a frame, each waiting for both
    // frame slots to come round: a few frames' worth, not 200.
    CHECK(out.maxPending >= 3);
    CHECK(out.maxPending <= 16);
    CHECK(out.pendingAtEnd <= 16);
  }
  // And every queue was drained before it went away.
  CHECK(leakedObjects().load() == 0);
}

TEST_CASE("ray tracing node soak: no validation message", "[gfx][rt][node][soak][validation][vulkan]")
{
  const bool gpu = GENERATE(false, true);
  CAPTURE(gpu);
  const Out& out = required(gpu);

  std::string all;
  for(const auto& m : out.validation)
    all += m + "\n";
  INFO("validation layer enabled: " << out.validationLayer);
  INFO("messages:\n" << all);
  CHECK(out.validation.empty());

  // What else the layer says, at level 2: its remark on device-address
  // buffers having an allocation each (RtBuffer; a sub-allocator is the
  // known next step), and nothing else.
  std::string others;
  const std::size_t allocationRemarks = out.allocationRemarks;
  for(const auto& m : out.otherLayerMessages)
  {
    const bool known = m.find("sub-allocated") != std::string::npos
                       || m.find("duplicate_message_limit") != std::string::npos
                       || m.find("validation is adjusting settings") != std::string::npos
                       || m.find("VK_IMAGE_LAYOUT_PREINITIALIZED") != std::string::npos;
    if(!known)
      others += m + "\n";
  }
  INFO("other layer messages:\n" << others);
  CHECK(others.empty());

  if(!out.validationLayer)
    WARN("the validation layer was not enabled for this run: the case asserts nothing "
         "about validation (set VK_LAYER_PATH, LD_LIBRARY_PATH and SCORE_GPU_VALIDATION=2)");
  else if(allocationRemarks > 0)
    WARN("the layer remarked " << allocationRemarks
                                << " times that a small buffer has an allocation of its own");
}
