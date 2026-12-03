// "RUN_ONCE": true in a compute shader's header: what its passes write does
// not depend on the frame, so they run when the shader is set up and after a
// control changes, and are skipped otherwise.
//
// syn-run-once.cs writes (frame index, level) as (red, green). Its red must
// stop moving once the first frames are done, and move again, with the green,
// when `level` changes. syn-run-always.cs is the same shader without the key:
// its red moves in every frame, which is what makes the first check mean
// something.
//
// A RUN_ONCE shader that reads the geometry of another one runs again for as
// long as the other writes it, and no longer.
#include <score_test/Gfx.hpp>

#include <QFile>
#include <QTemporaryDir>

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

struct Out
{
  bool skipped{};
  std::string err;
  // (red, green) after the first frames, some frames later, and after `level`
  // went from 0.25 to 0.75.
  int r0{-1}, g0{-1}, r1{-1}, g1{-1}, r2{-1}, g2{-1};
};

Out run(score::gfx::GraphicsApi be, const char* file, const char* staticSource = nullptr)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addCsf(corpus(file));
    if(writer < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    if(staticSource)
    {
      // The first image input of the writer is STATIC: it takes this node's
      // texture as it is.
      const int source = p.addCsf(corpus(staticSource));
      if(source < 0)
      {
        out.err = "source build failed: " + p.error();
        return;
      }
      p.wire(p.imageOut(source, 0), p.imageIn(writer, 0));
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    const int level = nth_control_input(*p.isf(writer), 0);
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
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);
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

TEST_CASE("a RUN_ONCE compute shader runs again only when a control changes", "[gfx][csf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = run(be, "syn-run-once.cs");
  common(be, out);
  // Nothing changed: the passes did not run in the five frames in between.
  CHECK(out.r1 == out.r0);
  // The control changed: they ran, in a later frame.
  CHECK(out.r2 > out.r1);
}

TEST_CASE("a RUN_ONCE compute shader with a STATIC image input still runs once", "[gfx][csf][run_once]")
{
  // An input that takes its source's texture as it is is pointed at that
  // texture by the render list in every frame. It is the same texture: that
  // is not a change of the input, and the passes do not run again for it.
  // (The source writes it in every frame; pixels changing in place are not
  // what RUN_ONCE follows.)
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = run(be, "syn-run-once-static-input.cs", "syn-run-always.cs");
  common(be, out);
  CHECK(out.r1 == out.r0);
  CHECK(out.r2 > out.r1);
}

TEST_CASE("the same compute shader without RUN_ONCE runs in every frame", "[gfx][csf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = run(be, "syn-run-always.cs");
  common(be, out);
  CHECK(out.r1 - out.r0 == 5);
  CHECK(out.r2 - out.r1 == 5);
}

namespace
{
// Writes its frame index in `foo`, in the same buffer in every frame.
constexpr const char* kGeometryWriter = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  %1
  "RESOURCES": [
    { "NAME": "geoOut", "TYPE": "geometry", "VERTEX_COUNT": "64",
      "ATTRIBUTES": [ { "NAME": "foo", "SEMANTIC": "foo", "TYPE": "float", "ACCESS": "write_only" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX", "TARGET": "geoOut" } } ]
}*/
void main()
{
  uint i = gl_GlobalInvocationID.x;
  if(i < 64u)
    ISF_WRITE(geoOut, foo)[i] = float(FRAMEINDEX % 200) / 255.0;
}
)";

// Red: its own frame index. Green: `foo`.
constexpr const char* kGeometryReader = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RUN_ONCE": true,
  "RESOURCES": [
    { "NAME": "tex", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "geoIn", "TYPE": "geometry",
      "ATTRIBUTES": [ { "NAME": "foo", "SEMANTIC": "foo", "TYPE": "float", "ACCESS": "read_only" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "tex" } } ]
}*/
void main()
{
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if(any(greaterThanEqual(p, imageSize(tex))))
    return;
  IMG_STORE(tex, p, vec4(float(FRAMEINDEX % 200) / 255.0, ISF_READ(geoIn, foo)[0], 0.0, 1.0));
}
)";
}

TEST_CASE("a RUN_ONCE compute shader follows the geometry it reads", "[gfx][csf][run_once][geometry]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const bool writes = GENERATE(true, false);
  CAPTURE(backend_name(be), writes);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const char* name, const QString& text) {
    QFile f(dir.filePath(name));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.toUtf8());
    return dir.filePath(name);
  };
  const QString writer = write(
      "writer.cs", QString::fromUtf8(kGeometryWriter)
                       .replace(
                           QStringLiteral("%1"),
                           writes ? QString{} : QStringLiteral("\"RUN_ONCE\": true,")));
  const QString reader = write("reader.cs", QString::fromUtf8(kGeometryReader));

  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> before{}, after{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addCsf(writer);
    const int b = p.addCsf(reader);
    if(a < 0 || b < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.geometryOut(a, 0), p.geometryIn(b, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(b, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto read = [&](std::array<uint8_t, 4>& px) {
      const auto img = p.readback(sink);
      if(!img.valid())
        err = "readback failed";
      else
        px = img.center();
    };
    p.render(8);
    read(before);
    p.render(5);
    read(after);
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());
  CAPTURE(int(before[0]), int(before[1]), int(after[0]), int(after[1]));

  if(writes)
  {
    // The writer wrote five more times, and what it wrote last was read.
    CHECK(int(after[1]) - int(before[1]) == 5);
    CHECK(int(after[0]) - int(before[0]) == 5);
  }
  else
  {
    // Neither has anything left to do.
    CHECK(after == before);
  }
}
