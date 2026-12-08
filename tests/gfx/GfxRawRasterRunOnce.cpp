// "RUN_ONCE": true in a RAW_RASTER_PIPELINE header: what it draws into its
// own targets does not depend on the frame, so the passes run when the shader
// is set up and after a control changes, and are skipped otherwise (an
// image-based-lighting bake: a GGX prefilter of a skybox nobody changes).
//
// syn-run-once-raster.fs draws (frame index, level) as (red, green) into its
// own 16x16 output. Its red must stop moving once the first frames are done,
// and move again, with the green, when `level` changes. syn-run-always-raster
// is the same shader without the key: its red moves in every frame, which is
// what makes the first check mean something.
#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <string>

using namespace score::test::gfx;

namespace
{
QString corpus(const QString& file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

struct Out
{
  bool skipped{};
  std::string err;
  // (red, green) after the first frames, some frames later, and after `level`
  // went from 0.25 to 0.75.
  int r0{-1}, g0{-1}, r1{-1}, g1{-1}, r2{-1}, g2{-1};
};

Out run(score::gfx::GraphicsApi be, const QString& name)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addRaster(corpus(name + ".vs"), corpus(name + ".fs"));
    if(writer < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    // The node's own pipeline-state controls (Mode, blending: ints) come
    // first: `level` is the one float.
    int level = -1;
    {
      const auto& in = p.isf(writer)->input;
      for(int i = 0; i < (int)in.size(); ++i)
        if(in[i]->type == score::gfx::Types::Float)
          level = i;
    }
    if(level < 0)
    {
      out.err = "no control inlet";
      return;
    }

    const auto read = [&](int& r, int& g) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        out.err = "readback failed";
        return;
      }
      r = img.center()[0];
      g = img.center()[1];
    };
    p.render(4);
    read(out.r0, out.g0);
    p.render(5);
    read(out.r1, out.g1);
    setControl(*p.isf(writer), level, ossia::value{0.75f});
    p.render(5);
    read(out.r2, out.g2);
  });
  return out;
}

void common(score::gfx::GraphicsApi be, const Out& out)
{
  if(out.skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend_name(be) << " error=" << out.err);
  REQUIRE(out.err.empty());
  INFO("red " << out.r0 << " -> " << out.r1 << " -> " << out.r2 << ", green " << out.g0
              << " -> " << out.g1 << " -> " << out.g2);
  // level 0.25 then 0.75.
  CHECK(std::abs(out.g0 - 64) <= 2);
  CHECK(std::abs(out.g1 - 64) <= 2);
  CHECK(std::abs(out.g2 - 191) <= 2);
}
}

TEST_CASE(
    "a RUN_ONCE raster pipeline draws again only when a control changes",
    "[gfx][raw_raster][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = run(be, QStringLiteral("syn-run-once-raster"));
  common(be, out);
  // Nothing changed: the passes did not run in the five frames in between.
  CHECK(out.r1 == out.r0);
  // The control changed: they ran, in a later frame.
  CHECK(out.r2 > out.r1);
}

TEST_CASE(
    "the same raster pipeline without RUN_ONCE draws in every frame",
    "[gfx][raw_raster][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = run(be, QStringLiteral("syn-run-always-raster"));
  common(be, out);
  CHECK(out.r1 - out.r0 == 5);
  CHECK(out.r2 - out.r1 == 5);
}
