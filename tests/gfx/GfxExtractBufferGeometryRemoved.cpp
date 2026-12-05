// Extract buffer stops publishing a geometry's buffer once the geometry is gone.
//
// A position attribute that fills its buffer is published as is: the outlet
// is the producer's own buffer, which the producer frees when the cable into
// Extract buffer is removed. guide-csf-geometry.cs feeds Extract buffer, whose
// outlet is read by a raw raster painting its first element: (0, 0, 0.5) while
// connected. With the cable removed the outlet must be empty, and the raster,
// reading zeros instead, paints black.
#include "GfxHalpNodes.hpp"
#include "IsfTestCommon.hpp"

#include <score_test/Document.hpp>

#include <Threedim/ExtractBuffer2.hpp>
#include <Threedim/GeometryToBuffer.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>

using namespace score::test;
using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
struct Shot
{
  bool skipped{};
  std::string error;
  std::array<uint8_t, 4> connected{};
  std::array<uint8_t, 4> removed{};
  bool published_connected{};
  bool published_removed{};
  bool published_reconnected{};
  std::array<uint8_t, 4> reconnected{};
};

bool publishes(score::gfx::Node& node, score::gfx::Port& out)
{
  for(auto& [list, renderer] : node.renderedNodes)
    if(renderer && renderer->bufferForOutput(out).handle)
      return true;
  return false;
}

template <typename Extract>
Shot render(score::gfx::GraphicsApi api)
{
  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      s.error = "no document";
      return;
    }
    HalpProcesses procs;
    GfxPipeline p;
    const int producer = p.addCsf(corpus("guide-csf-geometry.cs"));
    auto extractNode = procs.make<Extract>(doc->context());
    auto* extract = extractNode.get();
    const int ex = p.addNode(std::move(extractNode));
    const int consumer
        = p.addRaster(corpus("rr-storage-input.vs"), corpus("rr-storage-input.fs"));
    if(producer < 0 || ex < 0 || consumer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    auto* geoOut = p.geometryOut(producer, 0);
    auto* bufOut = p.nodeBufferOut(ex, 0);
    auto* bufIn = p.bufferIn(consumer, 0);
    if(!geoOut || !bufOut || !bufIn || extract->input.empty())
    {
      s.error = "ports missing";
      return;
    }
    p.wire(geoOut, extract->input[0]);
    p.wire(bufOut, bufIn);
    const int sink = p.addSink({32, 32});
    p.wire(p.imageOut(consumer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }

    const auto shoot = [&](std::array<uint8_t, 4>& centre) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        s.error = "empty readback";
        return false;
      }
      centre = img.at(img.width / 2, img.height / 2);
      return true;
    };

    p.render(6);
    s.published_connected = publishes(*extract, *bufOut);
    if(!shoot(s.connected))
      return;

    p.removeEdgeIncremental(geoOut, extract->input[0]);
    p.render(6);
    s.published_removed = publishes(*extract, *bufOut);
    if(!shoot(s.removed))
      return;

    p.addEdgeIncremental(geoOut, extract->input[0]);
    p.render(6);
    s.published_reconnected = publishes(*extract, *bufOut);
    shoot(s.reconnected);
  });
  return s;
}
}

TEMPLATE_TEST_CASE(
    "Extract buffer publishes nothing of a geometry whose cable was removed",
    "[gfx][threedim][extractbuffer]", Threedim::ExtractBuffer, Threedim::ExtractBuffer2)
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto s = render<TestType>(api);
  if(s.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << s.error);
  REQUIRE(s.error.empty());

  const auto blue = [](const std::array<uint8_t, 4>& c) {
    return c[0] < 20 && c[1] < 20 && c[2] > 100 && c[2] < 160;
  };
  const auto black = [](const std::array<uint8_t, 4>& c) {
    return c[0] < 20 && c[1] < 20 && c[2] < 20;
  };
  INFO(
      "connected=(" << int(s.connected[0]) << "," << int(s.connected[1]) << ","
                    << int(s.connected[2]) << ") removed=(" << int(s.removed[0]) << ","
                    << int(s.removed[1]) << "," << int(s.removed[2])
                    << ") reconnected=(" << int(s.reconnected[0]) << ","
                    << int(s.reconnected[1]) << "," << int(s.reconnected[2]) << ")");

  CHECK(s.published_connected);
  CHECK(blue(s.connected));

  CHECK_FALSE(s.published_removed);
  CHECK(black(s.removed));

  CHECK(s.published_reconnected);
  CHECK(blue(s.reconnected));
}
