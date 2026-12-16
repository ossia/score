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

#include <catch2/catch_test_macros.hpp>

#include <map>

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
  std::map<std::string, ReadbackImage> img;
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
