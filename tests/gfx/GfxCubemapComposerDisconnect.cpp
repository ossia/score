// Cubemap Composer with its last face disconnected: it has nothing to make a
// cube of. The cube made of the faces it had is not shown any more: what
// reads it sees black, and the scene has no skybox.
#include <score_test/Gfx.hpp>
#include <score_test/Document.hpp>

#include <Threedim/CubemapComposer.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <memory>
#include <string>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
constexpr int kView = 32;

// What the composer publishes after each frame.
struct ObservedComposer : Threedim::CubemapComposer
{
  static inline void* s_skybox{};
  static inline int s_frames{};

  void runInitialPasses(
      score::gfx::RenderList& r, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& res,
      score::gfx::Edge& e)
  {
    Threedim::CubemapComposer::runInitialPasses(r, cb, res, e);
    const auto& scene = outputs.scene_out.scene.state;
    s_skybox = scene ? scene->environment.skybox_texture.native_handle : nullptr;
    s_frames++;
  }
};

struct Phase
{
  bool skybox{};
  ReadbackImage view;
};

struct Outcome
{
  bool skipped = false;
  std::string skip_reason;
  std::string error;
  std::vector<Phase> phases;
};

Outcome run(score::gfx::GraphicsApi api)
{
  Outcome out;
  std::vector<std::unique_ptr<Process::ProcessModel>> models;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      out.error = "no document";
      return;
    }
    const auto& ctx = doc->context();
    auto model = std::make_unique<oscr::ProcessModel<ObservedComposer>>(
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{1}, ctx, nullptr);
    auto* raw = model.get();
    models.push_back(std::move(model));

    GfxPipeline p;
    const int face = p.addIsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-solid-color.fs"));
    const int composer = p.addNode(std::unique_ptr<score::gfx::Node>{
        new oscr::GfxNode<ObservedComposer>{*raw, {}, Gfx::exec_controls{}, 1, ctx}});
    const int view
        = p.addIsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/cubemap-equirect-view.fs"));
    if(face < 0 || composer < 0 || view < 0)
    {
      out.error = "node build failed: " + p.error();
      return;
    }

    // The solid colour into +X, the first face.
    auto* faceOut = p.imageOut(face, 0);
    auto* faceIn = nth_image_input(*p.node(composer), 0);
    if(!faceOut || !faceIn)
    {
      out.error = "face ports missing";
      return;
    }
    p.wire(faceOut, faceIn);
    p.wire(p.nodeImageOut(composer, 0), p.imageIn(view, 0));
    const int sink = p.addSink({kView, kView});
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = out.skipped ? std::string{} : p.error();
      return;
    }

    const auto record = [&] {
      ObservedComposer::s_frames = 0;
      p.render(4);
      if(ObservedComposer::s_frames == 0)
        out.error = "the composer did not run";
      out.phases.push_back(
          {ObservedComposer::s_skybox != nullptr, p.readback(sink)});
    };

    record();
    p.removeEdgeIncremental(faceOut, faceIn);
    record();
  });
  return out;
}
}

TEST_CASE(
    "Cubemap Composer without any face shows nothing of the faces it had",
    "[gfx][threedim][cubemap]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Outcome out = run(api);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());
  REQUIRE(out.phases.size() == 2);

  // +X is a quarter turn to the right of the centre of the view.
  const auto towardsX = [](const ReadbackImage& img) {
    REQUIRE(img.valid());
    return img.at(img.width * 3 / 4, img.height / 2);
  };

  // One face connected: a cube, as the texture and as the skybox of the
  // scene, with the colour of the face.
  {
    const Phase& connected = out.phases[0];
    CHECK(connected.skybox);
    const auto px = towardsX(connected.view);
    CAPTURE(int(px[0]), int(px[1]), int(px[2]));
    CHECK(px[0] > 247);
    CHECK(px[1] < 8);
    CHECK(px[2] > 247);
  }
  // None: no skybox, and the view is black.
  {
    const Phase& disconnected = out.phases[1];
    CHECK_FALSE(disconnected.skybox);
    const auto px = towardsX(disconnected.view);
    CAPTURE(int(px[0]), int(px[1]), int(px[2]));
    CHECK(px[0] < 8);
    CHECK(px[1] < 8);
    CHECK(px[2] < 8);
  }
}
