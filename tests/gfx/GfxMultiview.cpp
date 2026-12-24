// =============================================================================
//   DISPLAY=:0 SCORE_TEST_API=opengl ctest -R gfx_multiview
//   DISPLAY=:0 SCORE_TEST_API=vulkan ctest -R gfx_multiview
// =============================================================================

#include "GfxLogCapture.hpp"

#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace score::test::gfx;

namespace
{
QString corpus(const char* file)
{
  return QString{GFX_TEST_CORPUS_DIR "/"} + file;
}
}

TEST_CASE(
    "MULTIVIEW:2 + graphics uniform_input renders without an SRB collision",
    "[gfx][l3][multiview][binding]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(be));

  IsfResult r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    r = render_raster(
        be, {}, corpus("mv-uniform-collision.vs"), corpus("mv-uniform-collision.fs"),
        {64, 64}, 3);
  });

  if(qEnvironmentVariableIsSet("GFX_DUMP") && !r.outputs.empty())
  {
    const auto& o = r.outputs[0];
    const auto c = o.center();
    std::fprintf(
        stderr, "[multiview] be=%s skipped=%d err='%s' %dx%d center=(%d,%d,%d,%d)\n",
        r.backend.c_str(), int(r.skipped), r.error.c_str(), o.width, o.height, c[0],
        c[1], c[2], c[3]);
    std::fflush(stderr);
  }

  if(r.skipped)
    SKIP(r.backend << ": " << r.skip_reason);
  INFO("backend=" << r.backend << " error=" << r.error);

  // No crash / no pipeline-creation failure: an SRB collision makes
  // vkCreateGraphicsPipelines fail (missing descriptor) or SIGSEGV on Vulkan.
  // This "builds + renders crash-free" guard holds on every backend.
  REQUIRE(r.error.empty());
  REQUIRE(r.outputs.size() == 1);
  const auto& img = r.outputs[0];
  REQUIRE(img.valid());

  const auto c = img.center();
  INFO("center=(" << (int)c[0] << "," << (int)c[1] << "," << (int)c[2] << ")");

  CHECK(c[0] > 150);            // red present (geometry drawn, descriptor OK)
  CHECK(c[0] > int(c[1]) + 40); // red dominates green (VIEW_INDEX 0 colour)
}

namespace
{
// Procedural MULTIVIEW raster: view i writes R = (i + 1) * 32 from the
// fragment's VIEW_INDEX and G = (i + 1) * 32 from the vertex stage's, B = 1.
// Both stages read the view index as an int, as the presets do. The vertex
// stage spells it @VI@: the engine's VIEW_INDEX, or a raw gl_ViewIndex stored
// into an int (test_cube_colors.vert, classic_pbr_multiview.vert). On OpenGL
// SPIRV-Cross turns the latter into GL_OVR_multiview's uint gl_ViewID_OVR,
// which needs an explicit int() (qtshadertools patch
// "SPIRV-Cross: GLSL: cast gl_ViewID_OVR to int when loading ViewIndex"):
// without it NVIDIA refuses the stage with C7011.
constexpr const char* kViewColoursVert = R"(void main()
{
  isf_vertShaderInit();
  int view = @VI@;
  v_view = float(view);
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kViewColoursFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [ { "TYPE": "float", "NAME": "v_view" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "float", "NAME": "v_view" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [
    { "NAME": "views", "TYPE": "color", "FORMAT": "rgba8", "LAYERS": @N@, "WIDTH": 32, "HEIGHT": 32 }
  ],
  "MULTIVIEW": @N@,
  "PIPELINE_STATE": {
    "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles"
  }
}*/
void main()
{
  isf_FragColor = vec4(float(VIEW_INDEX + 1) * 32.0 / 255.0,
                       (v_view + 1.0) * 32.0 / 255.0, 1.0, 1.0);
}
)";

// Layer i of the array in the i-th of N vertical strips.
constexpr const char* kStripsFrag = R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "layers", "TYPE": "image", "IS_ARRAY": true } ]
}*/
void main()
{
  vec2 uv = isf_FragNormCoord;
  float n = @N@.0;
  float layer = min(floor(uv.x * n), n - 1.0);
  gl_FragColor = texture(layers, vec3(fract(uv.x * n), uv.y, layer));
}
)";

QString writeWithViews(
    const QTemporaryDir& dir, const char* name, const char* text, int n,
    const char* viewIndex = "VIEW_INDEX")
{
  QByteArray src{text};
  src.replace("@N@", QByteArray::number(n));
  src.replace("@VI@", viewIndex);
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return {};
  f.write(src);
  return path;
}
}

TEST_CASE(
    "MULTIVIEW renders each view with its own view index", "[gfx][multiview]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  const int views = GENERATE(2, 6);
  const char* viewIndex = GENERATE("VIEW_INDEX", "gl_ViewIndex");
  CAPTURE(backend_name(be), views, viewIndex);

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeWithViews(dir, "mv.vs", kViewColoursVert, views, viewIndex);
  const QString fs = writeWithViews(dir, "mv.fs", kViewColoursFrag, views);
  const QString strips = writeWithViews(dir, "strips.fs", kStripsFrag, views);

  bool skipped = false;
  std::string backend, err;
  ReadbackImage img;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int prod = p.addRaster(vs, fs);
    const int view = p.addIsf(strips);
    if(prod < 0 || view < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({32 * views, 32});
    p.wire(p.imageOut(prod, 0), p.imageIn(view, 0));
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      skipped = p.skipped();
      backend = p.backend();
      err = skipped ? std::string{} : p.error();
      return;
    }
    backend = p.backend();
    p.render(3);
    if(!p.error().empty())
      err = p.error();
    img = p.readback(sink);
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("backend=" << backend << " error=" << err);
  REQUIRE(err.empty());
  REQUIRE(img.valid());
  for(int i = 0; i < views; ++i)
  {
    const auto c = img.at(32 * i + 16, 16);
    INFO(
        "view " << i << " = (" << int(c[0]) << "," << int(c[1]) << "," << int(c[2])
                << ")");
    CHECK(std::abs(int(c[0]) - 32 * (i + 1)) <= 2);
    CHECK(std::abs(int(c[1]) - 32 * (i + 1)) <= 2);
    CHECK(int(c[2]) > 250);
  }
}

// Mesa reports a shader as compiled without looking at it when a program of an
// earlier run in its cache was linked from it, also when the extension it
// requires is masked since: score then took the view index of OpenGL for
// usable, and the driver crashed in the link of the first MULTIVIEW pipeline.
TEST_CASE(
    "MULTIVIEW renders without the OpenGL extension, after a run that had it",
    "[gfx][multiview][environment]")
{
  const auto backends = platform_backends();
  if(std::ranges::find(backends, score::gfx::GraphicsApi::OpenGL) == backends.end())
    SKIP("OpenGL is not one of the backends of this run");
  const QString self
      = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget();
  if(self.isEmpty())
    SKIP("cannot start this test binary again: /proc/self/exe is unavailable");

  QTemporaryDir cache;
  REQUIRE(cache.isValid());
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("SCORE_TEST_API"), QStringLiteral("opengl"));
  env.insert(QStringLiteral("MESA_SHADER_CACHE_DIR"), cache.path());
  env.remove(QStringLiteral("MESA_SHADER_CACHE_DISABLE"));
  env.remove(QStringLiteral("MESA_EXTENSION_OVERRIDE"));

  // Other drivers ignore the variable, and render both times with it.
  for(const char* masked : {"", "-GL_OVR_multiview -GL_OVR_multiview2"})
  {
    if(*masked)
      env.insert(QStringLiteral("MESA_EXTENSION_OVERRIDE"), QString::fromUtf8(masked));
    QProcess child;
    child.setProcessEnvironment(env);
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(
        self, {QStringLiteral("MULTIVIEW renders each view with its own view index")});
    REQUIRE(child.waitForStarted(30000));
    const bool finished = child.waitForFinished(300000);
    if(!finished)
      child.kill();
    const auto log = QString::fromUtf8(child.readAll()).toStdString();
    CAPTURE(masked);
    INFO(log);
    REQUIRE(finished);
    REQUIRE(child.exitStatus() == QProcess::NormalExit);
    CHECK(child.exitCode() == 0);
  }
}

namespace
{
constexpr const char* kMipColoursFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [ { "TYPE": "float", "NAME": "v_view" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "float", "NAME": "v_view" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "OUTPUTS": [
    { "NAME": "views", "TYPE": "color", "FORMAT": "rgba8", "LAYERS": @N@, "WIDTH": 32, "HEIGHT": 32 }
  ],
  "MULTIVIEW": @N@,
  "EXECUTION_MODEL": { "TYPE": "PER_MIP", "TARGET": "views" },
  "PIPELINE_STATE": {
    "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none",
    "VERTEX_COUNT": 3, "TOPOLOGY": "triangles"
  }
}*/
void main()
{
  isf_FragColor = vec4(float(VIEW_INDEX + 1) * 32.0 / 255.0,
                       float(PASSINDEX + 1) * 32.0 / 255.0, 1.0, 1.0);
}
)";
}

TEST_CASE(
    "MULTIVIEW into the mip levels of its target draws them, or says once that the "
    "driver cannot",
    "[gfx][multiview][mip]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  constexpr int views = 2;
  CAPTURE(backend_name(be));

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeWithViews(dir, "mv.vs", kViewColoursVert, views);
  const QString fs = writeWithViews(dir, "mip.fs", kMipColoursFrag, views);
  const QString strips = writeWithViews(dir, "strips.fs", kStripsFrag, views);

  bool skipped = false;
  std::string err;
  int said = 0;
  // Two of these shaders in the graph: one message all the same.
  std::vector<std::array<uint8_t, 4>> seen;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    LogCapture log;
    GfxPipeline p;
    const int sink = p.addSink({32 * views, 32});
    const int sink2 = p.addSink({32 * views, 32});
    int prods[2]{};
    for(int k = 0; k < 2; k++)
    {
      prods[k] = p.addRaster(vs, fs);
      const int view = p.addIsf(strips);
      if(prods[k] < 0 || view < 0)
      {
        err = "node build failed: " + p.error();
        return;
      }
      p.wire(p.imageOut(prods[k], 0), p.imageIn(view, 0));
      p.wire(p.imageOut(view, 0), p.sinkInput(k ? sink2 : sink));
    }
    if(!p.create(be))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    err = p.error();
    for(int prod : prods)
    {
      auto* node = p.isf(prod);
      if(node->renderedNodes.empty())
      {
        err = "no renderer";
        return;
      }
      auto [list, renderer] = *node->renderedNodes.begin();
      auto* tex = renderer->textureForOutput(*p.imageOut(prod, 0));
      if(!tex || !tex->flags().testFlag(QRhiTexture::MipMapped))
      {
        err = "no texture with mip levels";
        return;
      }
      auto& rhi = *list->state.rhi;
      for(int layer = 0; layer < views; layer++)
      {
        QRhiCommandBuffer* cb{};
        if(rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        {
          err = "readback frame failed";
          return;
        }
        QRhiReadbackResult rb;
        QRhiReadbackDescription desc(tex);
        desc.setLayer(layer);
        desc.setLevel(1);
        auto* updates = rhi.nextResourceUpdateBatch();
        updates->readBackTexture(desc, &rb);
        cb->resourceUpdate(updates);
        rhi.endOffscreenFrame();
        rhi.finish();
        if(rb.pixelSize != QSize(16, 16) || rb.data.size() < 16 * 16 * 4)
        {
          err = "level 1 is not 16 x 16";
          return;
        }
        auto& c = seen.emplace_back();
        std::copy_n(
            reinterpret_cast<const uint8_t*>(rb.data.constData()) + (8 * 16 + 8) * 4, 4,
            c.begin());
      }
    }
    said = log.count(QtWarningMsg, {u"cannot draw several views into mip level"});
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());

  REQUIRE(seen.size() == 2 * views);
  for(std::size_t i = 0; i < seen.size(); i++)
  {
    const auto c = seen[i];
    CAPTURE(i, int(c[0]), int(c[1]), int(c[2]), said);
    if(said == 0)
    {
      CHECK(std::abs(int(c[0]) - 32 * int(i % views + 1)) <= 2);
      CHECK(std::abs(int(c[1]) - 64) <= 2);
      CHECK(int(c[2]) > 250);
    }
    else
    {
      CHECK(int(c[2]) < 5);
    }
  }
  CHECK(said <= (be == score::gfx::GraphicsApi::OpenGL ? 1 : 0));
}
