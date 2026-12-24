// A raw raster's PERSISTENT read_write AUXILIARY buffer is a ping-pong pair the
// node owns: `<name>_prev` is last frame's buffer, `<name>` this frame's, and
// the two are exchanged once per rendered frame.
//
// rr-aux-persistent-counter*.fs write counter = counter_prev + 1 and show
// (count mod 16) * 16 as a grey level, so a correct exchange steps the grey by
// 16/255 per frame. The variants cover the places the exchange has to reach:
//
//   - one colour output: the single-target path;
//   - two colour outputs: the multi-target path;
//   - MANUAL with three invocations: invocations after the first draw through
//     their own resource bindings, which must follow the exchange as well;
//   - one node feeding two sinks: the exchange runs once per frame, not once
//     per outgoing edge.
//
// The same for a PERSISTENT storage buffer or storage image INPUT.
//
// A buffer pair that is never exchanged reads zero forever (grey stays at 16);
// one exchanged twice per frame steps by 32.
#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <string>

using namespace score::test::gfx;

namespace
{
QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

struct Variant
{
  const char* vs;
  const char* fs;
  int outlet = 0; //!< of the picture: a storage image has one too, before it
};

struct Out
{
  bool built{};
  bool skipped{};
  std::string err;
  // Grey of each sink after N frames, then after N + 1, N + 2.
  std::array<std::array<int, 3>, 2> grey{{{-1, -1, -1}, {-1, -1, -1}}};
};

Out run(score::gfx::GraphicsApi be, const Variant& v, int sinks)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int producer = p.addCsf(corpus("syn-geo-producer.cs"));
    const int consumer = p.addRaster(corpus(v.vs), corpus(v.fs));
    if(producer < 0 || consumer < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.geometryOut(producer, 0), p.geometryIn(consumer, 0));
    std::array<int, 2> sink{-1, -1};
    for(int s = 0; s < sinks; s++)
    {
      sink[s] = p.addSink({32, 32});
      p.wire(p.imageOut(consumer, v.outlet), p.sinkInput(sink[s]));
    }

    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.built = true;

    p.render(4);
    for(int step = 0; step < 3; step++)
    {
      if(step > 0)
        p.render(1);
      for(int s = 0; s < sinks; s++)
      {
        const auto img = p.readback(sink[s]);
        if(!img.valid())
        {
          out.err = "readback failed";
          return;
        }
        out.grey[s][step] = img.center()[0];
      }
    }
  });
  return out;
}

// The grey wraps every 16 frames; compare modulo 256 in steps of 16.
int steps_between(int a, int b)
{
  return (((b - a) + 256) % 256) / 16;
}

void check_advances_by_one(score::gfx::GraphicsApi be, const Out& out, int sinks)
{
  if(out.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);
  if(const char* why = storage_buffer_skip_reason(be))
    SKIP(why);

  INFO("backend=" << backend_name(be) << " error=" << out.err);
  REQUIRE(out.err.empty());
  REQUIRE(out.built);

  for(int s = 0; s < sinks; s++)
  {
    const auto& g = out.grey[s];
    INFO("sink " << s << ": grey " << g[0] << " -> " << g[1] << " -> " << g[2]);
    // A multiple of 16: the shader only ever writes those.
    CHECK(g[0] % 16 == 0);
    CHECK(g[1] % 16 == 0);
    CHECK(g[2] % 16 == 0);
    CHECK(steps_between(g[0], g[1]) == 1);
    CHECK(steps_between(g[1], g[2]) == 1);
  }
  if(sinks == 2)
  {
    // Both edges show the same frame of the same counter.
    CHECK(out.grey[0] == out.grey[1]);
  }
}
}

TEST_CASE(
    "a raw raster's persistent auxiliary advances once per frame",
    "[gfx][l3][auxiliary][persistent]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const auto v = GENERATE(
      Variant{"rr-aux-persistent-counter.vs", "rr-aux-persistent-counter.fs"},
      Variant{"rr-aux-persistent-counter-mrt.vs", "rr-aux-persistent-counter-mrt.fs"},
      Variant{
          "rr-aux-persistent-counter-manual.vs",
          "rr-aux-persistent-counter-manual.fs"});
  CAPTURE(backend_name(be));
  CAPTURE(v.fs);

  check_advances_by_one(be, run(be, v, 1), 1);
}

TEST_CASE(
    "a raw raster's persistent auxiliary feeding two edges advances once per frame",
    "[gfx][l3][auxiliary][persistent]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const auto v = GENERATE(
      Variant{"rr-aux-persistent-counter.vs", "rr-aux-persistent-counter.fs"},
      Variant{"rr-aux-persistent-counter-mrt.vs", "rr-aux-persistent-counter-mrt.fs"});
  CAPTURE(backend_name(be));
  CAPTURE(v.fs);

  check_advances_by_one(be, run(be, v, 2), 2);
}

TEST_CASE(
    "a raw raster's persistent storage input advances once per frame",
    "[gfx][l3][storage][persistent]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const auto v = GENERATE(
      Variant{"rr-aux-persistent-counter.vs", "rr-input-persistent-buffer.fs"},
      Variant{"rr-aux-persistent-counter-manual.vs", "rr-input-persistent-buffer-manual.fs"},
      Variant{"rr-aux-persistent-counter.vs", "rr-input-persistent-image.fs"},
      Variant{
          "rr-aux-persistent-counter-manual.vs", "rr-input-persistent-image-manual.fs", 1});
  const int sinks = GENERATE(1, 2);
  CAPTURE(backend_name(be), v.fs, sinks);

  check_advances_by_one(be, run(be, v, sinks), sinks);
}
