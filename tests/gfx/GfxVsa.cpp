// =============================================================================
// L3 — VSA (vertex-shader-art) node construction + render, GREEN coverage.
//
// A VSA node is a score::gfx::ISFNode built with a VSA descriptor
// (SimpleRenderedVSANode) from a single .vs that emits POINT_COUNT procedural
// vertices from `vertexId`. This target proves the VSA path works end to end:
// a grid of colored POINTS renders offscreen, reads back non-degenerate, and
// AGREES across every backend. Points are not affected by the triangle cull
// path, so this stays green regardless of the cull-mode divergence tracked
// separately in test_gfx_vsa_cull (GfxVsaCull.cpp).
// =============================================================================

#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <cstdio>
#include <vector>

using namespace score::test::gfx;

namespace
{
QString corpus(const char* file)
{
  return QString{GFX_TEST_CORPUS_DIR "/"} + file;
}

int drawn_pixels(const ReadbackImage& img, int thresh = 12)
{
  int n = 0;
  for(int y = 0; y < img.height; ++y)
    for(int x = 0; x < img.width; ++x)
    {
      const auto p = img.at(x, y);
      if(int(p[0]) + int(p[1]) + int(p[2]) > thresh)
        ++n;
    }
  return n;
}

int max_channel_diff(const ReadbackImage& a, const ReadbackImage& b)
{
  if(a.width != b.width || a.height != b.height)
    return 256;
  int worst = 0;
  for(int y = 2; y < a.height - 2; y += 3)
    for(int x = 2; x < a.width - 2; x += 3)
    {
      const auto pa = a.at(x, y);
      const auto pb = b.at(x, y);
      for(int c = 0; c < 4; ++c)
        worst = std::max(worst, std::abs(int(pa[c]) - int(pb[c])));
    }
  return worst;
}

IsfResult run_vsa(score::gfx::GraphicsApi be, const char* vs)
{
  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    r = render_vsa(be, corpus(vs));
  });
  return r;
}
}

TEST_CASE("VSA points grid: renders non-degenerate", "[gfx][l3][vsa]")
{
  const auto be = GENERATE(from_range(platform_backends()));

  const IsfResult r = run_vsa(be, "vsa-points.vs");
  if(qEnvironmentVariableIsSet("GFX_DUMP") && !r.outputs.empty())
  {
    const auto& o = r.outputs[0];
    std::fprintf(
        stderr, "[vsa-points] backend=%s skipped=%d err='%s' drawn=%d\n",
        r.backend.c_str(), int(r.skipped), r.error.c_str(), drawn_pixels(o));
    std::fflush(stderr);
  }

  if(r.skipped)
    SKIP(r.backend << ": " << r.skip_reason);
  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  REQUIRE(r.outputs[0].valid());

  // A grid of colored points must cover a good chunk of the frame.
  CHECK(drawn_pixels(r.outputs[0]) > (r.outputs[0].width * r.outputs[0].height) / 8);
}

TEST_CASE("VSA points grid: OpenGL and Vulkan agree", "[gfx][l3][vsa]")
{
  std::vector<IsfResult> shots;
  for(auto be : platform_backends())
    shots.push_back(run_vsa(be, "vsa-points.vs"));

  int compared = 0;
  const ReadbackImage* ref = nullptr;
  std::string refBackend;
  for(const auto& r : shots)
  {
    if(r.skipped)
      continue;
    INFO("backend=" << r.backend << " error=" << r.error);
    REQUIRE(r.error.empty());
    REQUIRE(r.outputs.size() == 1);
    REQUIRE(r.outputs[0].valid());
    if(!ref)
    {
      ref = &r.outputs[0];
      refBackend = r.backend;
      continue;
    }
    const int d = max_channel_diff(*ref, r.outputs[0]);
    INFO(refBackend << " vs " << r.backend << " max channel diff = " << d);
    CHECK(d <= 8);
    ++compared;
  }
  if(compared == 0)
    SKIP("fewer than two backends available to compare");
}

// LINE_LOOP closes the loop: the last vertex joins the first. QRhi has no line
// loop topology; drawn as Lines, the four corners of a square gave two of its
// sides, (0, 1) and (2, 3). Every side must have lit pixels at its midpoint
// column / row.
TEST_CASE("VSA: LINE_LOOP draws every side, the closing one included", "[gfx][vsa][V05]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    r = render_vsa(be, QString{GFX_TEST_CORPUS_DIR "/vsa-line-loop.vs"});
  });
  if(r.skipped)
    SKIP(r.backend << ": " << r.skip_reason);
  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  const auto& img = r.outputs[0];
  REQUIRE(img.valid());

  // A side is drawn when a lit pixel sits within 2 px of where it crosses the
  // middle row / column; 0.8 in NDC is 10 % of the frame from the border.
  auto lit = [&](int x, int y) {
    const auto p = img.at(x, y);
    return int(p[0]) + int(p[1]) + int(p[2]) > 150;
  };
  auto lit_near_column = [&](int x0, int y) {
    for(int x = std::max(0, x0 - 2); x <= std::min(img.width - 1, x0 + 2); x++)
      if(lit(x, y))
        return true;
    return false;
  };
  auto lit_near_row = [&](int x, int y0) {
    for(int y = std::max(0, y0 - 2); y <= std::min(img.height - 1, y0 + 2); y++)
      if(lit(x, y))
        return true;
    return false;
  };
  const int left = img.width / 10, right = img.width - 1 - img.width / 10;
  const int bottom = img.height / 10, top = img.height - 1 - img.height / 10;
  CHECK(lit_near_row(img.width / 2, bottom));
  CHECK(lit_near_row(img.width / 2, top));
  CHECK(lit_near_column(right, img.height / 2));
  CHECK(lit_near_column(left, img.height / 2));
}

// An EVENT input is true for the one frame it fires on. The VSA renderer never
// reset its event ports after the frame, so a single impulse stayed on for
// good (U16).
TEST_CASE("VSA: an event input fires for one frame", "[gfx][vsa][event][U16]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  struct
  {
    bool skipped{};
    std::string error;
    std::vector<ReadbackImage> shots;
  } r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int vsa = p.addVsa(QString{GFX_TEST_CORPUS_DIR "/vsa-event-flash.vs"});
    if(vsa < 0)
    {
      r.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(vsa, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      r.skipped = p.skipped();
      r.error = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(2);
    r.shots.push_back(p.readback(sink));
    p.isf(vsa)->process(nth_control_input(*p.isf(vsa), 0), ossia::value{ossia::impulse{}});
    p.render(1);
    r.shots.push_back(p.readback(sink));
    p.render(2);
    r.shots.push_back(p.readback(sink));
  });
  if(r.skipped)
    SKIP(backend_name(be) << ": no usable backend");
  INFO(r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.shots.size() == 3);
  for(auto& s : r.shots)
    REQUIRE(s.valid());
  const auto red = [](const ReadbackImage& img) { return img.at(8, 8)[0] > 200; };
  CHECK_FALSE(red(r.shots[0]));
  CHECK(red(r.shots[1]));
  CHECK_FALSE(red(r.shots[2]));
}

// The generated stage left v_color uninitialised: such points drew white, red or
// nothing, by the driver and the frame.
TEST_CASE("VSA: a shader that never writes v_color draws nothing", "[gfx][vsa]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const IsfResult r = run_vsa(be, "vsa-no-color.vs");
  if(r.skipped)
    SKIP(r.backend << ": " << r.skip_reason);
  INFO("backend=" << r.backend << " error=" << r.error);
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  CHECK(drawn_pixels(r.outputs[0], 0) == 0);
}
