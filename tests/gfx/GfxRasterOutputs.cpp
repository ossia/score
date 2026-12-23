// The OUTPUTS of a raw raster pipeline (and of a fragment shader), which it draws
// into textures of its own:
//
// - an INPUT the shader writes (a storage buffer, a storage image) has an
//   outlet, created before those of OUTPUTS: each outlet still gives its own
//   picture, and a pipeline drawing into its consumer's target keeps drawing
//   once its passes were rebuilt.
#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

using namespace score::test::gfx;

namespace
{
QString shader(const char* file)
{
  return QStringLiteral(GFX_TEST_RASTER_OUTPUTS_DIR) + QStringLiteral("/") + file;
}

int addRaster(GfxPipeline& p, const char* file)
{
  return p.addRaster(shader("fullscreen.vs"), shader(file));
}

using Rgb = std::array<int, 3>;
Rgb pixel(const ReadbackImage& img, int x, int y)
{
  if(!img.valid())
    return {-1, -1, -1};
  const auto px = img.at(x, y);
  return {px[0], px[1], px[2]};
}

bool near(const Rgb& a, const Rgb& b, int tol = 1)
{
  for(int i = 0; i < 3; i++)
    if(std::abs(a[i] - b[i]) > tol)
      return false;
  return true;
}

struct Outcome
{
  bool skipped{};
  std::string error;
};

bool create(GfxPipeline& p, score::gfx::GraphicsApi api, Outcome& out)
{
  if(p.create(api))
    return true;
  out.skipped = p.skipped();
  out.error = out.skipped ? std::string{} : p.error();
  return false;
}

void require(const Outcome& out, score::gfx::GraphicsApi api)
{
  if(out.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << out.error);
  REQUIRE(out.error.empty());
}
}

TEST_CASE(
    "the OUTPUTS of a shader that writes a storage INPUT keep their outlets",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The storage image's outlet is an image outlet, the storage buffer's is not.
  const auto [file, first]
      = GENERATE(
          std::pair{"storage-outputs.fs", 0}, std::pair{"image-outputs.fs", 1},
          std::pair{"isf-image-outputs.fs", 1});
  CAPTURE(backend_name(api), file);

  Outcome out;
  std::array<Rgb, 3> got{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = std::string_view{file}.starts_with("isf-")
                           ? p.addIsf(shader(file))
                           : addRaster(p, file);
    if(raster < 0)
    {
      out.error = p.error();
      return;
    }
    std::array<int, 3> sinks{};
    for(int i = 0; i < 3; i++)
    {
      sinks[i] = p.addSink({16, 16});
      p.wire(p.imageOut(raster, first + i), p.sinkInput(sinks[i]));
    }
    if(!create(p, api, out))
      return;
    p.render(3);
    for(int i = 0; i < 3; i++)
      got[i] = pixel(p.readback(sinks[i]), 8, 8);
  });
  require(out, api);

  CAPTURE(got[0], got[1], got[2]);
  CHECK(near(got[0], {255, 0, 0}));
  CHECK(got[1][0] > 20);
  CHECK(got[1][0] < 235);
  CHECK(near(got[2], {0, 255, 0}));
}

TEST_CASE(
    "a raw raster that writes a storage INPUT still draws once its passes are rebuilt",
    "[gfx][raw_raster][outputs]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  Outcome out;
  Rgb before{}, after{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = addRaster(p, "storage-single.fs");
    if(raster < 0)
    {
      out.error = p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!create(p, api, out))
      return;
    p.render(3);
    before = pixel(p.readback(sink), 8, 8);

    // The first control is Mode: any other value makes the passes again, back
    // to triangles for the picture.
    int mode = -1;
    const auto& in = p.isf(raster)->input;
    for(int i = 0; i < (int)in.size() && mode < 0; i++)
      if(in[i]->type == score::gfx::Types::Int)
        mode = i;
    if(mode < 0)
    {
      out.error = "no Mode control";
      return;
    }
    setControl(*p.isf(raster), mode, ossia::value{1});
    p.render(2);
    setControl(*p.isf(raster), mode, ossia::value{0});
    p.render(2);
    after = pixel(p.readback(sink), 8, 8);
  });
  require(out, api);

  CAPTURE(before, after);
  CHECK(near(before, {0, 255, 0}));
  CHECK(near(after, {0, 255, 0}));
}
