// $COUNT_<name> / $BYTESIZE_<name> in a raw raster's integer expressions
// resolve from the byte size of the auxiliary buffer the upstream geometry
// publishes under that name.
//
// The producer declares `items` as 24 vec4 elements; the consumer's MANUAL
// invocation count is $COUNT_items, and each invocation redraws the target
// with red = (PASSINDEX + 1) / 255, so the red left on screen is the count.
// A size that stays at the placeholder's, or at 0, evaluates to 1.
//
// Run twice, with two fragment outputs and with one, so that the single-target
// path also honours the MANUAL invocation loop.
#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>

using namespace score::test::gfx;

namespace
{
QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

// Not in the corpus, which the shader sweeps draw one by one: a shader that
// draws nothing by design.
QString manual_count(const char* file)
{
  return QStringLiteral(GFX_TEST_MANUAL_COUNT_DIR) + QStringLiteral("/") + file;
}
}

TEST_CASE(
    "a raw raster's $COUNT_ resolves from the upstream auxiliary's size",
    "[gfx][l3][auxiliary][expression]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const char* fs = GENERATE("rr-aux-count.fs", "rr-aux-count-single.fs");
  CAPTURE(backend_name(be));
  CAPTURE(fs);

  bool built = false;
  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> centre{};

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int producer = p.addCsf(corpus("syn-aux-count.cs"));
    const int consumer = p.addRaster(corpus("rr-aux-count.vs"), corpus(fs));
    if(producer < 0 || consumer < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.geometryOut(producer, 0), p.geometryIn(consumer, 0));
    const int sink = p.addSink({32, 32});
    p.wire(p.imageOut(consumer, 0), p.sinkInput(sink));

    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    built = true;
    p.render(5);
    const auto img = p.readback(sink);
    if(!img.valid())
    {
      err = "readback failed";
      return;
    }
    centre = img.at(img.width / 2, img.height / 2);
  });

  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);

  INFO("backend=" << backend_name(be) << " error=" << err);
  INFO(
      "centre=(" << int(centre[0]) << "," << int(centre[1]) << ","
                 << int(centre[2]) << ")");
  REQUIRE(err.empty());
  REQUIRE(built);

  CHECK(int(centre[0]) == 24);
}

// rr-manual-count-over.fs asks for 100000 invocations, each of which would paint
// the target green. Each invocation has a uniform buffer and a set of bindings
// of its own: a frame runs so many and no more, and a COUNT past that leaves
// the target clear.
TEST_CASE(
    "a raw raster's MANUAL COUNT past what a frame runs draws nothing",
    "[gfx][l3][expression]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(be));

  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> centre{};

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = p.addRaster(
        manual_count("rr-manual-count-over.vs"),
        manual_count("rr-manual-count-over.fs"));
    if(raster < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({32, 32});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    const auto img = p.readback(sink);
    if(!img.valid())
    {
      err = "readback failed";
      return;
    }
    centre = img.at(img.width / 2, img.height / 2);
  });

  if(skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend_name(be) << " error=" << err);
  INFO(
      "centre=(" << int(centre[0]) << "," << int(centre[1]) << ","
                 << int(centre[2]) << ")");
  REQUIRE(err.empty());
  CHECK(int(centre[0]) == 0);
  CHECK(int(centre[1]) == 0);
  CHECK(int(centre[2]) == 0);
}
