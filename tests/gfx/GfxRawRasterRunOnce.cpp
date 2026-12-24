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

#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <string>
#include <vector>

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

// What a RUN_ONCE shader of each kind reads changes where it is, with its size:
// a storage buffer another shader writes with its control `level`, whether its
// writes are known of or not (a Qt without write serials, a producer that says
// nothing), and the samples of an audio input.
namespace
{
constexpr auto kLevelBufferWriter = R"_(/*{
  "ISFVSN": "2.0", "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "buf", "TYPE": "storage", "ACCESS": "read_write",
      "LAYOUT": [ { "NAME": "level", "TYPE": "float" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "1D_BUFFER", "TARGET": "buf" } } ]
}*/
void main() { buf.level = level; }
)_";
constexpr auto kLevelBuffer = R"_({ "NAME": "buf", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "%1",
    "LAYOUT": [ { "NAME": "level", "TYPE": "float" } ] })_";
constexpr auto kLevelAudio = R"_({ "NAME": "wave", "TYPE": "audio", "MAX": 256 })_";

// Draws `level` of its input in green, in a shader of kind 0 (raster), 1
// (fragment) or 2 (compute).
QByteArray runOnceReader(int kind, bool audio)
{
  const QByteArray value = audio ? "textureLod(wave, vec2(0.5, 0.5), 0.0).r" : "buf.level";
  QByteArray input = audio ? kLevelAudio : kLevelBuffer;
  input.replace("%1", kind == 2 ? "compute" : "fragment");
  QByteArray src = R"_(/*{ "ISFVSN": "2.0", "RUN_ONCE": true, )_";
  if(kind == 0)
    src += R"_("MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [], "VERTEX_OUTPUTS": [], "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [ { "NAME": "color", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 } ],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
                      "VERTEX_COUNT": 3, "TOPOLOGY": "triangles" }, )_";
  if(kind == 2)
    src += R"_("MODE": "COMPUTE_SHADER",
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "color" } } ],
  "RESOURCES": [ )_" + input + R"_(,
    { "NAME": "color", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" } ] }*/
void main() { imageStore(color, ivec2(gl_GlobalInvocationID.xy), vec4(0.0, )_" + value
           + ", 0.0, 1.0)); }\n";
  else
    src += "\"INPUTS\": [ " + input + " ] }*/\nvoid main() { "
           + (kind == 0 ? "isf_FragColor" : "gl_FragColor") + " = vec4(0.0, " + value
           + ", 0.0, 1.0); }\n";
  return src;
}

struct BufferWritesKnown
{
  explicit BufferWritesKnown(bool known) { set(known); }
  ~BufferWritesKnown() { set(true); }
  static void set(bool known)
  {
    score::gfx::RenderList::setExplicitBufferReports(known);
    score::gfx::RenderList::setBufferWriteTracking(known);
  }
};
}

TEST_CASE(
    "a RUN_ONCE shader runs again when what it reads is written in place",
    "[gfx][raw_raster][isf][csf][run_once]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const int kind = GENERATE(0, 1, 2);
  enum
  {
    KnownBuffer,
    UnknownBuffer,
    Audio
  };
  const int source = GENERATE(KnownBuffer, UnknownBuffer, Audio);
  CAPTURE(backend_name(be), kind, source);
  const BufferWritesKnown known{source != UnknownBuffer};

  bool skipped{};
  std::string err;
  std::vector<int> greens;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    const auto write = [&](const char* name, const QByteArray& text) {
      const QString path = dir.filePath(name);
      QFile f{path};
      if(f.open(QIODevice::WriteOnly))
        f.write(text);
      return path;
    };
    GfxPipeline p;
    const QByteArray text = runOnceReader(kind, source == Audio);
    int reader = -1;
    if(kind == 0)
    {
      const QString vs = dir.filePath("reader.vs");
      QFile::copy(fixture(QStringLiteral("syn-run-once-raster.vs")), vs);
      reader = p.addRaster(vs, write("reader.fs", text));
    }
    else
    {
      reader = kind == 1 ? p.addIsf(write("reader.fs", text))
                         : p.addCsf(write("reader.cs", text));
    }
    const int writer
        = source == Audio ? 0 : p.addCsf(write("writer.cs", kLevelBufferWriter));
    const int view = p.addIsf(corpus(QStringLiteral("syn-run-once-view.fs")));
    if(writer < 0 || reader < 0 || view < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    if(source != Audio)
      p.wire(p.bufferOut(writer, 0), p.bufferIn(reader, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(reader, 0), p.imageIn(view, 0));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto& in = p.isf(source == Audio ? reader : writer)->input;
    int port = -1;
    for(int i = 0; i < (int)in.size(); ++i)
      if(in[i]->type == (source == Audio ? score::gfx::Types::Audio : score::gfx::Types::Float))
        port = i;
    if(port < 0)
    {
      err = "no inlet";
      return;
    }
    for(float level : {0.25f, 0.75f, 0.5f})
    {
      // A sample of s is stored as 0.5 + s / 2.
      if(source == Audio)
        setAudio(*p.isf(reader), port, const_audio(2. * level - 1., 128));
      else
        setControl(*p.isf(writer), port, ossia::value{level});
      p.render(8);
      const auto img = p.readback(sink);
      greens.push_back(img.valid() ? img.center()[1] : -1);
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  if(source != Audio || kind == 2)
    if(const char* why = compute_shader_skip_reason(be))
      SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());
  REQUIRE(greens.size() == 3);
  CAPTURE(greens[0], greens[1], greens[2]);
  CHECK(std::abs(greens[0] - 64) <= 2);
  CHECK(std::abs(greens[1] - 191) <= 2);
  CHECK(std::abs(greens[2] - 128) <= 2);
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

// A history a RUN_ONCE shader keeps, `counter = counter_prev + 1`: it counts the
// frames the shader was drawn in. In the others `counter_prev` stays the last
// result: with the two exchanged there as well, it was the one before after an
// odd number of them.
namespace
{
struct History
{
  const char* name;
  const char* header;
  const char* body;
  int outlet;     //!< of the picture: a storage image has one too, before it
  int runs;       //!< frames it is drawn in when it starts again
};

constexpr auto kRasterHeader = R"_(
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [], "VERTEX_OUTPUTS": [], "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [ { "NAME": "color", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 } ],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
                      "VERTEX_COUNT": 3, "TOPOLOGY": "triangles" },
)_";
constexpr auto kLevel = R"_({ "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 })_";
constexpr auto kBuffer = R"_({ "NAME": "counter", "TYPE": "storage", "ACCESS": "read_write", "PERSISTENT": true,
    "VISIBILITY": "fragment", "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] })_";
constexpr auto kImage = R"_({ "NAME": "counter", "TYPE": "image", "ACCESS": "read_write", "PERSISTENT": true, "FORMAT": "r32f" })_";
constexpr auto kManual = R"_("EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": "3" },)_";
constexpr auto kComputeHeader = R"_(
  "MODE": "COMPUTE_SHADER",
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "color" } } ],
)_";
constexpr auto kColor = R"_({ "NAME": "color", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" })_";

constexpr auto kDrawBuffer = R"_(
  float next = counter_prev.value + 1.0;
  counter.value = next;
  isf_FragColor = vec4(next / 255.0, level, 0.0, 1.0);
)_";
constexpr auto kDrawImage = R"_(
  ivec2 p = ivec2(gl_FragCoord.xy);
  float next = imageLoad(counter_prev, p).r + 1.0;
  imageStore(counter, p, vec4(next));
  isf_FragColor = vec4(next / 255.0, level, 0.0, 1.0);
)_";
constexpr auto kDispatchBuffer = R"_(
  float next = counter_prev.value + 1.0;
  counter.value = next;
  imageStore(color, ivec2(gl_GlobalInvocationID.xy), vec4(next / 255.0, level, 0.0, 1.0));
)_";

QString historyShader(const QTemporaryDir& dir, const History& h, const char* suffix)
{
  const QString path = dir.filePath(QString::fromLatin1(h.name) + suffix);
  QFile f{path};
  if(f.open(QIODevice::WriteOnly))
    f.write(QByteArray{"/*{ \"ISFVSN\": \"2.0\", \"RUN_ONCE\": true,"} + h.header
            + "}*/\nvoid main()\n{" + h.body + "}\n");
  return path;
}
}

TEST_CASE(
    "the history of a RUN_ONCE shader advances in the frames it is drawn in only",
    "[gfx][raw_raster][csf][isf][run_once][persistent]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const auto kind = GENERATE(0, 1, 2, 3, 4, 5);
  const int idle = GENERATE(1, 2, 3, 4);
  const int cables = GENERATE(1, 2);
  // A fragment shader of a single pass is drawn once for each cable, and its
  // history advances with each: this counts its frames.
  if(kind == 5 && cables == 2)
    return;

  const std::string inputs = std::string{"\"INPUTS\": [ "};
  const std::string buffer = kRasterHeader + inputs + kBuffer + ", " + kLevel + " ]";
  const std::string manual
      = std::string{kRasterHeader} + kManual + inputs + kBuffer + ", " + kLevel + " ]";
  const std::string image = kRasterHeader + inputs + kImage + ", " + kLevel + " ]";
  const std::string aux = std::string{kRasterHeader}
                          + R"_("AUXILIARY": [ { "NAME": "counter", "ACCESS": "read_write",
      "PERSISTENT": true, "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] } ],)_"
                          + inputs + kLevel + " ]";
  const std::string compute = std::string{kComputeHeader} + "\"RESOURCES\": [ " + kBuffer
                              + ", " + kLevel + ", " + kColor + " ]";
  const std::string fragment = inputs + kBuffer + ", " + kLevel + " ]";
  const History histories[]{
      {"raster-buffer", buffer.c_str(), kDrawBuffer, 0, 2},
      {"raster-buffer-manual", manual.c_str(), kDrawBuffer, 0, 2},
      {"raster-image", image.c_str(), kDrawImage, 1, 2},
      {"raster-auxiliary", aux.c_str(), kDrawBuffer, 0, 2},
      {"compute-buffer", compute.c_str(), kDispatchBuffer, 0, 2},
      {"fragment-buffer", fragment.c_str(), kDrawBuffer, 0, 3},
  };
  const History& h = histories[kind];
  CAPTURE(backend_name(be), h.name, idle, cables);

  bool skipped{};
  std::string err;
  std::vector<int> counts, drawn;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    GfxPipeline p;
    int writer = -1;
    if(kind <= 3)
    {
      const QString vs = dir.filePath("history.vs");
      QFile::copy(fixture(QStringLiteral("syn-run-once-raster.vs")), vs);
      writer = p.addRaster(vs, historyShader(dir, h, ".fs"));
    }
    else
    {
      writer = kind == 4 ? p.addCsf(historyShader(dir, h, ".cs"))
                         : p.addIsf(historyShader(dir, h, ".fs"));
    }
    if(writer < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    // Both cables into the same picture, the mean of the two.
    const int view = p.addIsf(
        corpus(cables == 2 ? QStringLiteral("isf-mix-two.fs")
                           : QStringLiteral("syn-run-once-view.fs")));
    const int sink = p.addSink({16, 16});
    for(int c = 0; c < cables; c++)
      p.wire(p.imageOut(writer, h.outlet), p.imageIn(view, c));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    int level = -1;
    const auto& in = p.isf(writer)->input;
    for(int i = 0; i < (int)in.size(); ++i)
      if(in[i]->type == score::gfx::Types::Float)
        level = i;
    if(level < 0)
    {
      err = "no control inlet";
      return;
    }
    const auto read = [&] {
      const auto img = p.readback(sink);
      counts.push_back(img.valid() ? img.center()[0] : -1);
      const auto& renderers = p.isf(writer)->renderedNodes;
      drawn.push_back(
          renderers.size() == 1 ? (int)renderers.begin()->second->pictureVersion() : -1);
    };
    p.render(6 + idle);
    read();
    // Started again twice, the last time with every frame looked at.
    setControl(*p.isf(writer), level, ossia::value{0.5f});
    p.render(h.runs + idle);
    read();
    setControl(*p.isf(writer), level, ossia::value{0.75f});
    for(int i = 0; i < h.runs + 2; i++)
    {
      p.render(1);
      read();
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  if(kind == 4)
    if(const char* why = compute_shader_skip_reason(be))
      SKIP(why);
  if(const char* why = storage_buffer_skip_reason(be))
    SKIP(why);
  INFO("error=" << err);
  REQUIRE(err.empty());

  // It stopped, and started again twice.
  const int first = drawn[0];
  CHECK(first >= h.runs);
  CHECK(first <= 6);
  std::vector<int> expected{first, first + h.runs};
  for(int i = 1; i <= h.runs + 2; i++)
    expected.push_back(first + h.runs + std::min(i, h.runs));
  CHECK(drawn == expected);
  CHECK(counts == drawn);
}
