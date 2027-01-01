// Ray queries in a compute shader: a shader that declares an acceleration
// structure runs its passes on a native compute pipeline made from the same
// SPIR-V, with the pass's QRhi bindings and the structure the geometry input
// carries (RenderedCSFNode::dispatchRayQueryPass).
//
// scene -> Scene Preprocessor -> raytrace/syn-ray-query.cs -> sink. The shader casts
// one orthographic ray per texel along -z over [-2, 2]^2 and writes white
// where it meets something, dark blue where it does not. The scenes are
// symmetric about y = 0, so the picture reads the same either way up.
//
//   - the picture is the scene's silhouette;
//   - a draw moved: the silhouette follows, in the frame after;
//   - the geometry cable removed: the passes stop, say why once, and nothing
//     else happens; put back: the picture again.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using namespace score::test::gfx::srt;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

// What the compute node says, between start() and stop().
struct CsfMessages
{
  static inline std::mutex mutex;
  static inline std::vector<std::string> messages;
  static inline QtMessageHandler previous{};

  static void handler(QtMsgType t, const QMessageLogContext& c, const QString& m)
  {
    if(m.contains(QLatin1String("a pass with ray queries does not run")))
    {
      std::lock_guard lock{mutex};
      messages.push_back(m.toStdString());
    }
    if(previous)
      previous(t, c, m);
  }
  static void start()
  {
    {
      std::lock_guard lock{mutex};
      messages.clear();
    }
    previous = qInstallMessageHandler(&CsfMessages::handler);
  }
  static void stop() { qInstallMessageHandler(previous); }
  static std::vector<std::string> all()
  {
    std::lock_guard lock{mutex};
    return messages;
  }
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, ReadbackImage> img;
  std::vector<std::string> refusals;
  std::vector<std::string> validation;
};

struct World
{
  std::shared_ptr<ossia::material_component> material = makeMaterial(0xC5F0A);
  // A: a square of side 1. B: a square of side 0.5.
  ossia::mesh_component_ptr a = makeMesh(quad(0.5f, 0.5f), 0xC5F01, material);
  ossia::mesh_component_ptr b = makeMesh(quad(0.25f, 0.25f), 0xC5F02, material);

  std::shared_ptr<ossia::scene_state> scene(float bx, int64_t version) const
  {
    return makeScene({{a, {-1.f, 0.f, 0.f}}, {b, {bx, 0.f, 0.f}}}, {material}, version);
  }
};

const RGBA kHit{255, 255, 255, 255};

// A hit where the squares are, at B's place `bx`, and a miss around them.
void checkSilhouette(const ReadbackImage& img, double bx)
{
  REQUIRE(img.valid());
  REQUIRE(img.width == W);
  REQUIRE(img.height == H);
  for(const double y : {-0.3, 0., 0.3})
  {
    check(img, -1., y, kHit);
    check(img, -1.35, y, kHit);
    check(img, -0.65, y, kHit);
  }
  for(const double y : {-0.15, 0., 0.15})
    check(img, bx, y, kHit);
  for(const auto& [x, y] : std::initializer_list<std::pair<double, double>>{
          {-1., 0.8}, {-1., -0.8}, {-1.8, 0.}, {0., 0.}, {bx, 0.5}, {bx, -0.5},
          {0., 1.5}, {0., -1.5}})
    check(img, x, y, kMiss);
}
}

TEST_CASE(
    "compute ray queries: the silhouette of the scene's structure, which follows the scene",
    "[gfx][csf][rt][vulkan]")
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray queries are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");

  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    const Capturing<CsfMessages> csfCapture;
    {
      GfxPipeline p;
      const World world;
      auto scene = std::make_unique<scene::StaticSceneNode>(world.scene(1.2f, 1));
      auto* sceneNode = scene.get();
      const int sceneIdx = p.addNode(std::move(scene));
      const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
      const int node = p.addCsf(fixture("syn-ray-query.cs"));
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

      p.render(4);
      out.img["first"] = p.readback(sink);
      p.render(4);
      out.img["still"] = p.readback(sink);

      // B moves: another scene state, the same meshes.
      sceneNode->state = world.scene(0.6f, 2);
      p.render(4);
      out.img["moved"] = p.readback(sink);

      // The structure goes with the cable. The image keeps what was last
      // written to it.
      p.removeEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
      p.render(4);
      out.img["without"] = p.readback(sink);
      out.refusals = CsfMessages::all();

      p.addEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
      sceneNode->state = world.scene(1.4f, 3);
      p.render(4);
      out.img["again"] = p.readback(sink);
    }
    out.validation = MessageCapture::validationMessages();
  });
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());

  checkSilhouette(out.img.at("first"), 1.2);
  checkSilhouette(out.img.at("still"), 1.2);
  checkSilhouette(out.img.at("moved"), 0.6);
  // Where B was is a miss again.
  check(out.img.at("moved"), 1.2, 0., kMiss);

  // Without the geometry the passes do not run: said once, naming the
  // structure, however many frames go by.
  REQUIRE(out.img.at("without").valid());
  for(const auto& m : out.refusals)
    INFO("refusal: " << m);
  REQUIRE(out.refusals.size() == 1);
  CHECK(out.refusals[0].find("scene_tlas") != std::string::npos);

  checkSilhouette(out.img.at("again"), 1.4);
  check(out.img.at("again"), 0.6, 0., kMiss);

  checkNoValidationMessage(out.validation);
  CHECK(leakedObjects().load() == 0);
}

// SCENE_GEOMETRY on the geometry input: at a hit, the shader reads the
// material and the vertices of the mesh it met, and whether it emits.
TEST_CASE(
    "compute ray queries: SCENE_GEOMETRY gives the material and the vertices of a hit",
    "[gfx][csf][rt][scene][vulkan]")
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray queries are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");

  const auto coloured = [](uint64_t id, float r, float g) {
    auto m = makeMaterial(id);
    m->base_color_factor[0] = r;
    m->base_color_factor[1] = g;
    m->base_color_factor[2] = 0.f;
    return m;
  };
  const auto red = coloured(0xC5F3A, 1.f, 0.f);
  const auto green = coloured(0xC5F3B, 0.f, 1.f);
  for(float& v : green->emissive_factor)
    v = 1.f;
  green->emissive_strength = 1.f;

  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    {
      GfxPipeline p;
      auto scene = std::make_unique<scene::StaticSceneNode>(makeScene(
          {{makeMesh(quad(0.5f, 0.5f), 0xC5F31, red), {-1.f, 0.f, 0.f}},
           {makeMesh(quad(0.25f, 0.25f), 0xC5F32, green), {1.2f, 0.f, 0.f}}},
          {red, green}, 1));
      const int sceneIdx = p.addNode(std::move(scene));
      const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
      const int node = p.addCsf(fixture("syn-ray-query-scene.cs"));
      if(sceneIdx < 0 || flat < 0 || node < 0)
      {
        out.err = "node build failed: " + p.error();
        return;
      }
      p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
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
      p.render(6);
      out.img["scene"] = p.readback(sink);
    }
    out.validation = MessageCapture::validationMessages();
  });
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());

  const auto& img = out.img.at("scene");
  REQUIRE(img.valid());
  check(img, -1., 0., RGBA{255, 0, 0, 255});
  check(img, -1.3, 0.3, RGBA{255, 0, 0, 255});
  check(img, 1.2, 0., RGBA{0, 255, 255, 255});
  check(img, 0., 0., kMiss);
  checkNoValidationMessage(out.validation);
  CHECK(leakedObjects().load() == 0);
}

// The same rays under "RUN_ONCE" (a light map, a baked occlusion). The bottom
// levels are built one per frame here, as those of a large scene are: the
// passes run again until the structure is whole, then stop. An instance that
// moves starts them again; a camera, which no ray of theirs depends on, does
// not.
//
// With and without a rasterizer on the same Scene Preprocessor, which marks the
// buffers it publishes for as long as no rasterizer reads them.
TEST_CASE(
    "compute ray queries: a RUN_ONCE shader runs until the structure is whole, and stops",
    "[gfx][csf][rt][run_once][vulkan]")
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray queries are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const bool rasterizer = GENERATE(true, false);
  CAPTURE(rasterizer);

  constexpr int kMeshes = 8;
  const auto material = makeMaterial(0xC5F1A);
  std::vector<ossia::mesh_component_ptr> meshes;
  for(int i = 0; i < kMeshes; i++)
    meshes.push_back(makeMesh(quad(0.15f, 0.15f), 0xC5F20 + i, material));
  const auto place = [](int i) { return -1.75f + 0.5f * float(i); };
  const auto world = [&](float last, int64_t version) {
    std::vector<Placement> placements;
    for(int i = 0; i < kMeshes; i++)
      placements.push_back({meshes[i], {i == kMeshes - 1 ? last : place(i), 0.f, 0.f}});
    return makeScene(placements, {material}, version);
  };

  Out out;
  const auto defaults = score::gfx::rtSceneBudget();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto scene = std::make_unique<scene::StaticSceneNode>(world(place(7), 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addCsf(fixture("syn-ray-query-once.cs"));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(rasterizer)
    {
      const QString corpus = QStringLiteral(GFX_TEST_CORPUS_DIR "/rr-sinkdepth-greater");
      const int raster
          = p.addRaster(corpus + QStringLiteral(".vs"), corpus + QStringLiteral(".fs"));
      if(raster < 0)
      {
        out.err = "raster build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
      const int other = p.addSink({W, H});
      p.wire(p.imageOut(raster, 0), p.sinkInput(other));
    }
    auto budget = defaults;
    budget.buildTrianglesPerFrame = 1;
    score::gfx::setRtSceneBudget(budget);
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

    p.render(kMeshes + 8);
    out.img["whole"] = p.readback(sink);
    p.render(5);
    out.img["still"] = p.readback(sink);

    // Another camera, everything else as it was.
    {
      auto state = std::make_shared<ossia::scene_state>(*sceneNode->state);
      auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(*state->roots);
      roots->back() = placed(
          0x1FF, {0.5f, 0.f, 5.f}, std::make_shared<const ossia::camera_component>());
      state->roots = std::move(roots);
      state->version = state->dirty_index = 2;
      sceneNode->state = std::move(state);
    }
    p.render(5);
    out.img["camera"] = p.readback(sink);

    sceneNode->state = world(place(7) - 0.15f, 3);
    p.render(5);
    out.img["moved"] = p.readback(sink);
    p.render(5);
    out.img["moved, still"] = p.readback(sink);
  });
  score::gfx::setRtSceneBudget(defaults);
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  for(const auto& [name, img] : out.img)
  {
    INFO(name);
    REQUIRE(img.valid());
  }

  const auto red
      = [&](const char* name, double x) { return int(rtn::world(out.img.at(name), x, 0.)[0]); };
  const auto frame
      = [&](const char* name) { return int(rtn::world(out.img.at(name), 0., 0.)[1]); };
  // Every mesh is met, those whose bottom level came last too.
  for(int i = 0; i < kMeshes; i++)
  {
    CAPTURE(i);
    CHECK(red("whole", place(i)) == 255);
    if(i > 0)
      CHECK(red("whole", place(i) - 0.25) == 0);
  }
  // Then nothing is left to do.
  CHECK(frame("still") == frame("whole"));
  CHECK(frame("camera") == frame("whole"));
  // The instance that moved is where it went, and the passes stopped again.
  CHECK(frame("moved") > frame("camera"));
  CHECK(red("moved", place(7) - 0.27) == 255);
  CHECK(red("moved", place(7) + 0.1) == 0);
  CHECK(frame("moved, still") == frame("moved"));
}
