// The Ray Reconstruction node without a denoiser: built without the NGX SDK,
// on a device that cannot run it, or (in a build that has it) while the
// guides are not cabled. Its output is then its colour input, on every path
// the render list sets a renderer up by:
//   - the render list built at once (init), the inputs only known from the
//     first frame on;
//   - a resize of the output (releaseState, initState, addOutputPass), after
//     which the source has another texture;
//   - the output cable added, removed and added again while rendering;
//   - the colour cable added after the first frames, and moved to another
//     source.
// The reason is logged once, not in every frame.
//
// Also the node's own ports and controls: the cables, then "projection" and
// "reset", in the order the process has them.
//
// The sources are compute shaders: they own the image they write, which is
// what an input that takes its source's texture as it is needs (the tracer's
// outputs are such images).
#include "GfxIncrementalCommon.hpp"
#include "GfxLogCapture.hpp"

#include <ossia/network/value/value.hpp>

#include <Threedim/RayReconstruction/RayReconstructionNode.hpp>
#include <Threedim/RayReconstruction/RayReconstructionSetup.hpp>

#include <cstdlib>

using namespace score::test::gfx;
using score::test::gfx::incremental::solid;
using score::test::gfx::isf::corpus;
using RR = score::gfx::RayReconstructionNode;

namespace
{
// csf-image-37x23-rgba32f.cs stores (2, 0.5, 0.25, 1) in a 37 x 23 image.
constexpr std::array<uint8_t, 4> constantColour{255, 128, 64, 255};

struct Shot
{
  bool skipped{};
  std::string skip, error, log;
  ReadbackImage a, b, c, d;
  int said{};
};

// Builds the graph with `build`, brings the render lists up on `api`, then
// lets `drive` render and edit. Assertions are made by the caller, once the
// application is gone.
template <typename Build, typename Drive>
Shot run(score::gfx::GraphicsApi api, Build build, Drive drive)
{
  Shot s;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    LogCapture log;
    GfxPipeline p;
    if(!build(p))
    {
      s.error = p.error().empty() ? "graph build failed" : p.error();
      return;
    }
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.skip = p.skipReason();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    drive(p, s);
    if(s.error.empty())
      s.error = p.error();
    s.said = log.count({u"[ray-reconstruction]"});
    s.log = log.dump();
  });
  return s;
}

score::gfx::Port* input(GfxPipeline& p, int node, RR::Input which)
{
  return p.node(node)->input[which];
}

// The picture of csf-image-rendersize-paint.cs: its own size in R and G, in
// pixels out of 255.
void checkPaintedSize(const ReadbackImage& img, int w, int h)
{
  REQUIRE(img.valid());
  const auto c = img.center();
  INFO("painted " << int(c[0]) << " x " << int(c[1]));
  CHECK(std::abs(int(c[0]) - w) <= 1);
  CHECK(std::abs(int(c[1]) - h) <= 1);
  CHECK(c[3] == 255);
}
}

TEST_CASE(
    "the Ray Reconstruction node has its cables, then its controls",
    "[gfx][ray_reconstruction][node]")
{
  RR node;
  REQUIRE(node.input.size() == std::size_t(RR::InputCount));
  for(int i = 0; i < RR::TextureCount; i++)
  {
    INFO(i);
    CHECK(node.input[i]->type == score::gfx::Types::Image);
  }
  CHECK(node.input[RR::Camera]->type == score::gfx::Types::Buffer);
  CHECK(node.input[RR::ProjectionControl]->type == score::gfx::Types::Int);
  CHECK(node.input[RR::ResetControl]->type == score::gfx::Types::Int);
  REQUIRE(node.output.size() == 1);
  CHECK(node.output[0]->type == score::gfx::Types::Image);

  using score::gfx::rr::Projection;
  // A perspective picture unless told otherwise.
  CHECK(score::gfx::rr::reconstructible(node.projection));
  node.process(RR::ProjectionControl, ossia::value{int(Projection::DomeMaster)});
  CHECK(node.projection == int(Projection::DomeMaster));
  CHECK_FALSE(score::gfx::rr::reconstructible(node.projection));
  node.process(RR::ProjectionControl, ossia::value{int(Projection::Perspective)});
  CHECK(score::gfx::rr::reconstructible(node.projection));

  // A bang, or a value that is not zero, asks for a reset; nothing else does.
  CHECK(node.resetRequests == 0);
  node.process(RR::ResetControl, ossia::value{ossia::impulse{}});
  CHECK(node.resetRequests == 1);
  node.process(RR::ResetControl, ossia::value{true});
  CHECK(node.resetRequests == 2);
  node.process(RR::ResetControl, ossia::value{false});
  node.process(RR::ResetControl, ossia::value{});
  node.process(RR::ProjectionControl, ossia::value{});
  node.process(RR::Color, ossia::value{1});
  CHECK(node.resetRequests == 2);
  CHECK(node.projection == int(Projection::Perspective));
}

TEST_CASE(
    "Ray Reconstruction without a denoiser shows its colour input from the first frames",
    "[gfx][ray_reconstruction][passthrough]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto s = run(
      api,
      [](GfxPipeline& p) {
        const int colour = p.addCsf(corpus("csf-image-37x23-rgba32f.cs"));
        const int guide = p.addCsf(corpus("csf-image-rendersize-paint.cs"));
        const int rr = p.addNode(std::make_unique<RR>());
        const int sink = p.addSink({64, 64});
        if(colour < 0 || guide < 0 || rr < 0)
          return false;
        p.wire(p.imageOut(colour, 0), input(p, rr, RR::Color));
        // Another input is not what comes out.
        p.wire(p.imageOut(guide, 0), input(p, rr, RR::DiffuseAlbedo));
        p.wire(p.nodeImageOut(rr), p.sinkInput(sink));
        return true;
      },
      [](GfxPipeline& p, Shot& s) {
        p.render(1);
        s.a = p.readback(0);
        p.render(5);
        s.b = p.readback(0);
      });
  if(s.skipped)
    SKIP(s.skip);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  INFO(s.log);
  REQUIRE(s.error.empty());

  // The colour input is a third of the output's size: the copy enlarges it.
  REQUIRE(s.a.valid());
  CHECK(solid(s.a, constantColour, 2));
  CHECK(solid(s.b, constantColour, 2));
  // Why nothing is denoised is said once, not in each of the six frames.
  CHECK(s.said == 1);
}

TEST_CASE(
    "Ray Reconstruction without a denoiser follows its colour input through a resize",
    "[gfx][ray_reconstruction][passthrough][resize]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto s = run(
      api,
      [](GfxPipeline& p) {
        const int colour = p.addCsf(corpus("csf-image-rendersize-paint.cs"));
        const int rr = p.addNode(std::make_unique<RR>());
        const int sink = p.addSink({64, 64});
        if(colour < 0 || rr < 0)
          return false;
        p.wire(p.imageOut(colour, 0), input(p, rr, RR::Color));
        p.wire(p.nodeImageOut(rr), p.sinkInput(sink));
        return true;
      },
      [](GfxPipeline& p, Shot& s) {
        p.render(3);
        s.a = p.readback(0);
        // The source's image is allocated at the render size: it is another
        // one after each resize.
        p.resizeSink(0, {96, 80});
        p.render(3);
        s.b = p.readback(0);
        p.resizeSink(0, {48, 40});
        p.render(3);
        s.c = p.readback(0);
      });
  if(s.skipped)
    SKIP(s.skip);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  INFO(s.log);
  REQUIRE(s.error.empty());

  checkPaintedSize(s.a, 64, 64);
  REQUIRE(s.b.valid());
  CHECK(s.b.width == 96);
  CHECK(s.b.height == 80);
  checkPaintedSize(s.b, 96, 80);
  REQUIRE(s.c.valid());
  CHECK(s.c.width == 48);
  CHECK(s.c.height == 40);
  checkPaintedSize(s.c, 48, 40);
}

TEST_CASE(
    "Ray Reconstruction without a denoiser: the output cable is added, removed, added",
    "[gfx][ray_reconstruction][passthrough][incremental]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto s = run(
      api,
      [](GfxPipeline& p) {
        const int colour = p.addCsf(corpus("csf-image-37x23-rgba32f.cs"));
        const int rr = p.addNode(std::make_unique<RR>());
        // Two outputs: the first keeps the node rendering while the cable to
        // the second comes and goes.
        const int kept = p.addSink({64, 64});
        p.addSink({64, 64});
        if(colour < 0 || rr < 0)
          return false;
        p.wire(p.imageOut(colour, 0), input(p, rr, RR::Color));
        p.wire(p.nodeImageOut(rr), p.sinkInput(kept));
        return true;
      },
      [](GfxPipeline& p, Shot& s) {
        p.render(3);
        s.a = p.readback(1);

        p.addEdgeIncremental(p.nodeImageOut(0), p.sinkInput(1));
        p.render(3);
        s.b = p.readback(1);

        p.removeEdgeIncremental(p.nodeImageOut(0), p.sinkInput(1));
        p.render(3);
        p.addEdgeIncremental(p.nodeImageOut(0), p.sinkInput(1));
        p.render(3);
        s.c = p.readback(1);
        s.d = p.readback(0);
      });
  if(s.skipped)
    SKIP(s.skip);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  INFO(s.log);
  REQUIRE(s.error.empty());

  // Nothing is cabled to the second output at first.
  CHECK_FALSE(solid(s.a, constantColour, 8));
  REQUIRE(s.b.valid());
  CHECK(solid(s.b, constantColour, 2));
  REQUIRE(s.c.valid());
  CHECK(solid(s.c, constantColour, 2));
  // The output that kept its cable never stopped showing the colour.
  CHECK(solid(s.d, constantColour, 2));
}

TEST_CASE(
    "Ray Reconstruction without a denoiser: the colour cable is added, then moved",
    "[gfx][ray_reconstruction][passthrough][incremental]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto s = run(
      api,
      [](GfxPipeline& p) {
        const int constant = p.addCsf(corpus("csf-image-37x23-rgba32f.cs"));
        const int painted = p.addCsf(corpus("csf-image-rendersize-paint.cs"));
        const int rr = p.addNode(std::make_unique<RR>());
        const int sink = p.addSink({64, 64});
        if(constant < 0 || painted < 0 || rr < 0)
          return false;
        // The output is cabled, the colour input is not yet.
        p.wire(p.nodeImageOut(rr), p.sinkInput(sink));
        return true;
      },
      [](GfxPipeline& p, Shot& s) {
        p.render(3);
        s.a = p.readback(0);

        p.addEdgeIncremental(p.imageOut(0, 0), input(p, 0, RR::Color));
        p.render(3);
        s.b = p.readback(0);

        // Another source, with another texture: the copy must sample that
        // one, not the texture it was built for.
        p.removeEdgeIncremental(p.imageOut(0, 0), input(p, 0, RR::Color));
        p.addEdgeIncremental(p.imageOut(1, 0), input(p, 0, RR::Color));
        p.render(3);
        s.c = p.readback(0);
      });
  if(s.skipped)
    SKIP(s.skip);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  INFO(s.log);
  REQUIRE(s.error.empty());

  CHECK_FALSE(solid(s.a, constantColour, 8));
  REQUIRE(s.b.valid());
  CHECK(solid(s.b, constantColour, 2));
  checkPaintedSize(s.c, 64, 64);
}
