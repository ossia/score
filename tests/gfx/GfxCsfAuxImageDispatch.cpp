// A 3D_IMAGE pass whose TARGET is a storage image carried as a geometry
// AUXILIARY is dispatched over that image.
//
// The dispatch sizing only looked the TARGET up among top-level images and
// input samplers, then fell back to the node's output texture; a node without
// one ran a single workgroup. voxelize_scene_aabb clears its voxel_grid this
// way, so it only cleared a 4x4x4 corner and every voxel written once stayed
// set: moving an asset left its old voxels behind.
//
// csf-aux-image-3d-dispatch.cs fills its 16^3 auxiliary in a 3D_IMAGE pass,
// then counts the written cells into an auxiliary buffer the sink reads back.
#include <score_test/Gfx.hpp>
#include <score_test/GfxBufferSink.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cstring>

using namespace score::test::gfx;

TEST_CASE(
    "a 3D_IMAGE pass is sized from the geometry auxiliary it targets",
    "[gfx][csf][auxiliary][dispatch]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  std::string skip;
  uint32_t written = 0xffffffffu, corner = 0xffffffffu;
  bool harvested = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    if(const char* why = compute_shader_skip_reason(api))
    {
      skip = std::string{backend_name(api)} + ": " + why;
      return;
    }
    GfxPipeline p;
    const int gen
        = p.addCsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/csf-aux-image-3d-dispatch.cs"));
    REQUIRE(gen >= 0);
    auto sink = attach_buffer_sink(p);
    REQUIRE(sink.node);
    p.wire(p.geometryOut(gen, 0), sink.node->sinkInput());
    sink.node->setSize({64, 64});
    REQUIRE(p.create(api));
    auto state = sink.node->renderState();
    REQUIRE(state);
    REQUIRE(state->rhi);
    if(!state->rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer))
    {
      skip = std::string{backend_name(api)} + ": no non-uniform buffer readback";
      return;
    }

    render_with_buffer_sink(p, *sink.node, 2);
    REQUIRE(p.error().empty());
    for(const auto& aux : sink.node->harvest->auxiliaries)
      if(aux.name == "result" && aux.rb.data.size() >= 8)
      {
        std::memcpy(&written, aux.rb.data.constData(), 4);
        std::memcpy(&corner, aux.rb.data.constData() + 4, 4);
        harvested = true;
      }
  });
  if(!skip.empty())
    SKIP(skip);

  REQUIRE(harvested);
  CHECK(written == 16u * 16u * 16u);
  CHECK(corner == 1u);
}
