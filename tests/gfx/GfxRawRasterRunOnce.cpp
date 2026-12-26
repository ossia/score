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

// The shaders of this test are not in the corpus, which the shader sweeps
// draw one by one: on their own they fill their target with one colour.
QString fixture(const QString& file)
{
  return QStringLiteral(GFX_TEST_RUN_ONCE_DIR) + QStringLiteral("/") + file;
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
    const int writer = p.addRaster(fixture(name + ".vs"), fixture(name + ".fs"));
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

// The consumer's target is rebuilt when its output is resized, and the
// pipeline's own target with it once its last consumer pass is gone: the new
// one has nothing in it until the passes run again.
TEST_CASE(
    "a RUN_ONCE raster pipeline draws again after its consumer was resized",
    "[gfx][raw_raster][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  bool skipped{};
  std::string err;
  int r0{-1}, g0{-1}, r1{-1}, g1{-1};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const QString name = QStringLiteral("syn-run-once-raster");
    const int writer = p.addRaster(fixture(name + ".vs"), fixture(name + ".fs"));
    if(writer < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto read = [&](int& r, int& g) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      r = img.center()[0];
      g = img.center()[1];
    };
    p.render(6);
    read(r0, g0);
    p.resizeSink(sink, {32, 32});
    p.render(6);
    read(r1, g1);
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend_name(be) << " error=" << err);
  REQUIRE(err.empty());
  INFO("red " << r0 << " -> " << r1 << ", green " << g0 << " -> " << g1);
  CHECK(std::abs(g0 - 64) <= 2);
  // Drawn again, in a later frame, into the new target.
  CHECK(std::abs(g1 - 64) <= 2);
  CHECK(r1 > r0);
}

// syn-run-once-raster-aux.fs draws (frame index, tint) where `tint` is an
// auxiliary buffer of its geometry, which syn-run-once-aux-producer.cs writes
// where it is with its own control: same buffer, other contents.
TEST_CASE(
    "a RUN_ONCE raster pipeline draws again when an auxiliary buffer it reads is "
    "written in place",
    "[gfx][raw_raster][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  bool skipped{};
  std::string err;
  int g0{-1}, g1{-1};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int producer = p.addCsf(fixture(QStringLiteral("syn-run-once-aux-producer.cs")));
    const int writer = p.addRaster(
        fixture(QStringLiteral("syn-run-once-raster-aux.vs")),
        fixture(QStringLiteral("syn-run-once-raster-aux.fs")));
    if(producer < 0 || writer < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.geometryOut(producer, 0), p.geometryIn(writer, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    int level = -1;
    {
      const auto& in = p.isf(producer)->input;
      for(int i = 0; i < (int)in.size(); ++i)
        if(in[i]->type == score::gfx::Types::Float)
          level = i;
    }
    if(level < 0)
    {
      err = "no control inlet";
      return;
    }
    const auto green = [&](int& g) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      g = img.center()[1];
    };
    p.render(6);
    green(g0);
    setControl(*p.isf(producer), level, ossia::value{0.75f});
    p.render(6);
    green(g1);
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);
  INFO("backend=" << backend_name(be) << " error=" << err);
  REQUIRE(err.empty());
  INFO("green " << g0 << " -> " << g1);
  CHECK(std::abs(g0 - 64) <= 2);
  CHECK(std::abs(g1 - 191) <= 2);
}

// The passes run in the first two frames: what the first frame uploads may
// not all be there for the first run. A consumer that reads the output on two
// of its inputs (isf-mix-two.fs, which averages them) asks for it twice in a
// frame: that is still one frame.
TEST_CASE(
    "a RUN_ONCE raster pipeline read twice in a frame runs in as many frames",
    "[gfx][raw_raster][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  bool skipped{};
  std::string err;
  // The frame index left in red by the last run.
  const auto lastRun = [&](bool twice) {
    int red = -1;
    score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
      GfxPipeline p;
      const QString name = QStringLiteral("syn-run-once-raster");
      const int writer = p.addRaster(fixture(name + ".vs"), fixture(name + ".fs"));
      const int mix = twice ? p.addIsf(corpus(QStringLiteral("isf-mix-two.fs"))) : 0;
      if(writer < 0 || mix < 0)
      {
        err = "node build failed: " + p.error();
        return;
      }
      const int sink = p.addSink({16, 16});
      if(twice)
      {
        p.wire(p.imageOut(writer, 0), p.imageIn(mix, 0));
        p.wire(p.imageOut(writer, 0), p.imageIn(mix, 1));
        p.wire(p.imageOut(mix, 0), p.sinkInput(sink));
      }
      else
      {
        p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
      }
      if(!p.create(be))
      {
        skipped = p.skipped();
        err = skipped ? std::string{} : p.error();
        return;
      }
      p.render(6);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      red = img.center()[0];
    });
    return red;
  };
  const int once = lastRun(false);
  const int twice = lastRun(true);
  if(skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend_name(be) << " error=" << err);
  REQUIRE(err.empty());
  CHECK(once >= 0);
  CHECK(twice == once);
}

// An image-based-lighting bake: a panorama made into a cube map, from which
// the irradiance is computed, all of them RUN_ONCE. The first one draws again
// in the texture it has: that is no other texture for the second, which kept
// what it had made from a black sky
// (tiers/t2-metal-rough-spheres.score, the picture deleted, played, undone).
TEST_CASE(
    "a RUN_ONCE shader runs again when the RUN_ONCE shader it reads did",
    "[gfx][raw_raster][isf][csf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const auto kind = GENERATE(0, 1, 2);
  CAPTURE(backend_name(be), kind);
  bool skipped{};
  std::string err;
  int g0{-1}, g1{-1}, r0{-1}, r1{-1};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const QString name = QStringLiteral("syn-run-once-raster");
    const QString copy = QStringLiteral("syn-run-once-copy");
    const int writer = p.addRaster(fixture(name + ".vs"), fixture(name + ".fs"));
    const int reader = kind == 0 ? p.addRaster(
                                       fixture(copy + "-raster.vs"),
                                       fixture(copy + "-raster.fs"))
                       : kind == 1 ? p.addIsf(fixture(copy + ".fs"))
                                   : p.addCsf(fixture(copy + ".cs"));
    // The target of the reader when it has none of its own.
    const int view = p.addIsf(corpus(QStringLiteral("syn-run-once-view.fs")));
    if(writer < 0 || reader < 0 || view < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.imageIn(reader, 0));
    p.wire(p.imageOut(reader, 0), p.imageIn(view, 0));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    int level = -1;
    {
      const auto& in = p.isf(writer)->input;
      for(int i = 0; i < (int)in.size(); ++i)
        if(in[i]->type == score::gfx::Types::Float)
          level = i;
    }
    const auto read = [&](int& r, int& g) {
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "readback failed";
        return;
      }
      r = img.center()[0];
      g = img.center()[1];
    };
    p.render(10);
    read(r0, g0);
    setControl(*p.isf(writer), level, ossia::value{0.75f});
    p.render(10);
    read(r1, g1);
  });
  if(skipped)
    SKIP("backend unavailable");
  if(kind == 2)
    if(const char* why = compute_shader_skip_reason(be))
      SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());
  INFO("green " << g0 << " -> " << g1 << ", red " << r0 << " -> " << r1);
  CHECK(std::abs(g0 - 64) <= 2);
  CHECK(std::abs(g1 - 191) <= 2);
  // The writer's last frames, not one per frame.
  CHECK(r0 <= 4);
}
