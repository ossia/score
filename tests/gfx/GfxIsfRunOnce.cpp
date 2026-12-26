// "RUN_ONCE": true in the header of a fragment shader of one pass: what it
// draws does not depend on the frame, so the render list stops drawing it
// into the input it feeds once the first frames are done, and leaves that
// input's render target as it is (RenderList, the kept input targets). It is
// drawn again when a control changes, and when the target stops holding its
// picture: the cable was removed, the input was cleared, the cable is back.
//
// syn-run-once.fs writes (frame index, level) as (red, green);
// syn-run-always.fs is the same shader without the key, whose red moves in
// every frame, which is what makes the first check mean something.
// syn-run-once-view.fs shows its input: the shader under test draws into the
// input target of that node, not into an output's own.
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

struct Read
{
  int r{-1}, g{-1};
};

Read read(GfxPipeline& p, int sink, std::string& err)
{
  const auto img = p.readback(sink);
  if(!img.valid())
  {
    err = "readback failed";
    return {};
  }
  return {img.center()[0], img.center()[1]};
}

struct Out
{
  bool skipped{};
  std::string err;
  Read a, b, c, d;
};

bool started(GfxPipeline& p, score::gfx::GraphicsApi be, Out& out)
{
  if(!p.error().empty())
  {
    out.err = p.error();
    return false;
  }
  if(!p.create(be))
  {
    out.skipped = p.skipped();
    out.err = out.skipped ? std::string{} : p.error();
    return false;
  }
  return true;
}

// writer -> view -> sink: (red, green) after the first frames, five frames
// later, and after `level` went from 0.25 to 0.75.
Out runChain(score::gfx::GraphicsApi be, const char* file)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addIsf(corpus(file));
    const int view = p.addIsf(corpus("syn-run-once-view.fs"));
    if(writer < 0 || view < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.imageOut(writer, 0), p.imageIn(view, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!started(p, be, out))
      return;
    const int level = nth_control_input(*p.isf(writer), 0);
    if(level < 0)
    {
      out.err = "no control inlet";
      return;
    }
    p.render(6);
    out.a = read(p, sink, out.err);
    p.render(5);
    out.b = read(p, sink, out.err);
    setControl(*p.isf(writer), level, ossia::value{0.75f});
    p.render(6);
    out.c = read(p, sink, out.err);
    p.render(5);
    out.d = read(p, sink, out.err);
  });
  return out;
}

void require(score::gfx::GraphicsApi be, const Out& out)
{
  if(out.skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend_name(be) << " error=" << out.err);
  REQUIRE(out.err.empty());
  INFO("red " << out.a.r << " -> " << out.b.r << " -> " << out.c.r << " -> " << out.d.r
              << ", green " << out.a.g << " -> " << out.b.g << " -> " << out.c.g << " -> "
              << out.d.g);
}
}

TEST_CASE("a RUN_ONCE fragment shader is drawn again only when a control changes", "[gfx][isf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = runChain(be, "syn-run-once.fs");
  require(be, out);
  // level 0.25, then 0.75.
  CHECK(std::abs(out.a.g - 64) <= 2);
  CHECK(std::abs(out.b.g - 64) <= 2);
  CHECK(std::abs(out.c.g - 191) <= 2);
  CHECK(std::abs(out.d.g - 191) <= 2);
  // It was drawn: the first frames have gone by.
  CHECK(out.a.r >= 0);
  // Nothing changed: not drawn in the five frames in between.
  CHECK(out.b.r == out.a.r);
  // The control changed: drawn, in a later frame; then not any more.
  CHECK(out.c.r > out.b.r);
  CHECK(out.d.r == out.c.r);
}

TEST_CASE("the same fragment shader without RUN_ONCE is drawn in every frame", "[gfx][isf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const Out out = runChain(be, "syn-run-always.fs");
  require(be, out);
  CHECK(std::abs(out.a.g - 64) <= 2);
  CHECK(std::abs(out.c.g - 191) <= 2);
  CHECK(out.b.r - out.a.r == 5);
  CHECK(out.c.r - out.b.r == 6);
  CHECK(out.d.r - out.c.r == 5);
}

TEST_CASE("a RUN_ONCE fragment shader is drawn again into an input that was cleared", "[gfx][isf][run_once]")
{
  // The writer feeds two viewers, so that its renderer stays when one cable
  // goes: it has drawn its frames and says its picture has not changed. The
  // input of the viewer whose cable was removed is cleared; with the cable
  // back, the target is the same object it was, and holds nothing.
  const auto be = GENERATE(from_range(platform_backends()));
  Out out;
  Read kept;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addIsf(corpus("syn-run-once.fs"));
    const int stays = p.addIsf(corpus("syn-run-once-view.fs"));
    const int view = p.addIsf(corpus("syn-run-once-view.fs"));
    if(writer < 0 || stays < 0 || view < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.imageOut(writer, 0), p.imageIn(stays, 0));
    p.wire(p.imageOut(writer, 0), p.imageIn(view, 0));
    const int staysSink = p.addSink({16, 16});
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(stays, 0), p.sinkInput(staysSink));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!started(p, be, out))
      return;

    p.render(6);
    out.a = read(p, sink, out.err);

    p.removeEdgeIncremental(p.imageOut(writer, 0), p.imageIn(view, 0));
    p.render(4);
    out.b = read(p, sink, out.err);

    p.addEdgeIncremental(p.imageOut(writer, 0), p.imageIn(view, 0));
    p.render(4);
    out.c = read(p, sink, out.err);
    p.render(5);
    out.d = read(p, sink, out.err);
    kept = read(p, staysSink, out.err);
  });
  require(be, out);

  // The picture; nothing once the cable is gone; the picture again, and for
  // good.
  CHECK(std::abs(out.a.g - 64) <= 2);
  CHECK(out.b.g == 0);
  CHECK(out.b.r == 0);
  CHECK(std::abs(out.c.g - 64) <= 2);
  CHECK(std::abs(out.d.g - 64) <= 2);
  // The viewer that kept its cable never lost it.
  CHECK(std::abs(kept.g - 64) <= 2);
}

TEST_CASE("a RUN_ONCE fragment shader wired straight to an output is shown in every frame", "[gfx][isf][run_once]")
{
  // An output's own target may be a swapchain's, or one of several buffers
  // shown in turn: a pass into it is never left out.
  const auto be = GENERATE(from_range(platform_backends()));
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int writer = p.addIsf(corpus("syn-run-once.fs"));
    if(writer < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(writer, 0), p.sinkInput(sink));
    if(!started(p, be, out))
      return;
    p.render(6);
    out.a = read(p, sink, out.err);
    p.render(5);
    out.b = read(p, sink, out.err);
    p.render(1);
    out.c = read(p, sink, out.err);
    out.d = out.c;
  });
  require(be, out);
  CHECK(std::abs(out.a.g - 64) <= 2);
  CHECK(std::abs(out.b.g - 64) <= 2);
  CHECK(std::abs(out.c.g - 64) <= 2);
}

// syn-storage-colour.cs writes green in a buffer. Connected once the shader is
// not drawn any more: what it drew with nothing on its input has to go.
TEST_CASE("a RUN_ONCE fragment shader is drawn again when a buffer is connected", "[gfx][isf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(be));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("run-once-buffer.fs");
  {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(R"(/*{
  "ISFVSN": "2.0",
  "RUN_ONCE": true,
  "INPUTS": [
    { "NAME": "buf", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "colour", "TYPE": "vec4" } ] }
  ]
}*/
void main()
{
  gl_FragColor = vec4(buf.colour.rgb, 1.0);
}
)");
  }

  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> without{}, with{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int producer = p.addCsf(corpus("syn-storage-colour.cs"));
    const int shader = p.addIsf(path);
    const int view = p.addIsf(corpus("syn-run-once-view.fs"));
    if(producer < 0 || shader < 0 || view < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.imageOut(shader, 0), p.imageIn(view, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto center = [&](std::array<uint8_t, 4>& px) {
      const auto img = p.readback(sink);
      if(!img.valid())
        err = "readback failed";
      else
        px = img.center();
    };
    p.render(6);
    center(without);
    p.addEdgeIncremental(p.bufferOut(producer, 0), p.bufferIn(shader, 0));
    p.render(6);
    center(with);
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(be))
    SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());

  CHECK(int(without[1]) < 40);
  CHECK(int(with[0]) < 40);
  CHECK(int(with[1]) > 215);
  CHECK(int(with[2]) < 40);
}
