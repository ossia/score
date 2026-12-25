// Cube faces rendered by a raw raster land in the order of the GL cube-map face
// table (4.6, Table 8.19) on every backend.
//
// Two captures write, into every texel of a CUBEMAP output, the encoding of the
// world direction that texel stands for (rgb = dir * 0.5 + 0.5):
//   - camera-driven: a Threedim::CameraArray through the Scene Preprocessor,
//     each face drawn through its own camera's viewProjection
//     (cube-dir-camera.*), the way classic_pbr_multiview / cubemap_pbr
//     capture a scene;
//   - NDC-derived: the direction computed from the pre-clipSpaceCorrMatrix NDC
//     position with face row 0 at NDC y = -1 (cube-dir-ndc.*), the way the
//     csf-examples IBL presets fill a cube.
// Each is rendered once with MULTIVIEW:6 and once with EXECUTION_MODEL
// PER_CUBE_FACE, on every backend (MULTIVIEW renders on OpenGL since
// 54c793fd61; a backend without multiview draws one pass per view).
// cube-dir-probe.fs samples 24
// off-centre directions (four per face) and a correct cube returns each
// direction's own encoding.
//
// Vulkan's clipSpaceCorrMatrix alone puts face row 0 at NDC y = +1, the reverse
// of OpenGL (and of D3D / Metal, whose raw-raster epilogue negates y), so the
// captures must correct for it or come out mirrored along t on Vulkan.
//
// The NDC captures run again with back faces culled: the negated y reverses
// window-space winding, so the pipeline front face is swapped with it, as on
// D3D and Metal; without the swap the counter-clockwise
// fullscreen triangle is culled and the cube stays black.
//
// The camera captures run again into a 16:9 sink: Camera Array faces are
// square whatever the render size, so every probe still decodes to its own
// direction (packCameraUBO must not give them the window aspect).
#include "GfxHalpNodes.hpp"
#include "IsfTestCommon.hpp"

#include <score_test/Document.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>
#include <Threedim/CameraArray.hpp>
#include <Threedim/Primitive.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
constexpr int kColumns = 24;
constexpr int kCellW = 8;
constexpr int kTol = 8;

std::array<float, 3> probeDirection(int c)
{
  const int face = c / 4;
  const int q = c % 4;
  const float s1 = (q & 1) ? 1.f : -1.f;
  const float s2 = (q & 2) ? 1.f : -1.f;
  const float sg = (face % 2) == 0 ? 1.f : -1.f;
  if(face < 2)
    return {sg, 0.55f * s1, 0.3f * s2};
  if(face < 4)
    return {0.55f * s1, sg, 0.3f * s2};
  return {0.55f * s1, 0.3f * s2, sg};
}

std::array<uint8_t, 4> expected(int c)
{
  const auto d = probeDirection(c);
  const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  std::array<uint8_t, 4> out{0, 0, 0, 255};
  for(int k = 0; k < 3; ++k)
    out[k] = uint8_t(std::lround((d[k] / n * 0.5f + 0.5f) * 255.f));
  return out;
}


struct Capture
{
  const char* name;
  const char* vs;
  const char* fs;
  bool camera;
  bool multiview;
  std::vector<const char*> filters = {};
};

//! A shader of the corpus with some of its text replaced.
QString derived(const char* shader, const std::vector<std::pair<QString, QString>>& changes)
{
  static QTemporaryDir dir;
  static int count = 0;
  QFile in{corpus(shader)};
  REQUIRE(in.open(QIODevice::ReadOnly));
  QString text = QString::fromUtf8(in.readAll());
  for(const auto& [from, to] : changes)
  {
    REQUIRE(text.contains(from));
    text.replace(from, to);
  }
  const QString path = dir.filePath(QStringLiteral("%1.fs").arg(count++));
  QFile out{path};
  REQUIRE(out.open(QIODevice::WriteOnly));
  out.write(text.toUtf8());
  return path;
}

const QString kPerCubeFace
    = QStringLiteral(R"("EXECUTION_MODEL": { "TYPE": "PER_CUBE_FACE", "TARGET": "cube" })");

const Capture kCaptures[] = {
    {"camera multiview", "cube-dir-camera.vs", "cube-dir-camera.fs", true, true},
    {"camera per-cube-face", "cube-dir-camera-perface.vs",
     "cube-dir-camera-perface.fs", true, false},
    {"ndc multiview", "cube-dir-ndc.vs", "cube-dir-ndc.fs", false, true},
    {"ndc per-cube-face", "cube-dir-ndc-perface.vs", "cube-dir-ndc-perface.fs",
     false, false},
    {"ndc multiview, back faces culled", "cube-dir-ndc.vs", "cube-dir-ndc-cull.fs",
     false, true},
    {"ndc per-cube-face, back faces culled", "cube-dir-ndc-perface.vs",
     "cube-dir-ndc-perface-cull.fs", false, false},
};

std::atomic_int g_failedExpressions{};
QtMessageHandler g_previousHandler{};

struct CountFailedExpressions
{
  CountFailedExpressions()
  {
    g_failedExpressions = 0;
    g_previousHandler = qInstallMessageHandler(
        [](QtMsgType t, const QMessageLogContext& ctx, const QString& msg) {
      if(msg.contains(QLatin1String("expression failed")))
        g_failedExpressions++;
      g_previousHandler(t, ctx, msg);
    });
  }
  ~CountFailedExpressions() { qInstallMessageHandler(g_previousHandler); }
};

struct Outcome
{
  bool skipped = false;
  std::string skip_reason;
  std::string error;
  std::string backend;
  bool gpuIndirect = false;
  ReadbackImage view;
};

Outcome run(
    score::gfx::GraphicsApi api, const Capture& cap,
    QSize sinkSize = {kColumns * kCellW, kColumns * kCellW},
    const std::vector<ossia::value>* thenInputs = nullptr, const QString& fragment = {})
{
  Outcome out;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    // Installed last: the application has a handler of its own
    const CountFailedExpressions counter;
    auto* document = score::test::new_document(app);
    if(!document)
    {
      out.error = "could not create a document";
      return;
    }
    const score::DocumentContext& ctx = document->context();
    HalpProcesses procs;
    GfxPipeline p;
    const int prod = p.addRaster(
        corpus(cap.vs), fragment.isEmpty() ? corpus(cap.fs) : fragment);
    const int probe = p.addIsf(corpus("cube-dir-probe.fs"));
    if(prod < 0 || probe < 0)
    {
      out.error = "chain build failed: " + p.error();
      return;
    }
    if(cap.camera)
    {
      const int cube = p.addNode(procs.make<Threedim::Cube>(ctx));
      const int cams = p.addNode(procs.make<Threedim::CameraArray>(ctx));
      const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
      auto* cubeOut = p.nodeSceneOut(cube, 0);
      auto* camsOut = p.nodeSceneOut(cams, 0);
      auto* flatIn = p.nodeSceneIn(flat, 0);
      auto* flatOut = p.nodeGeometryOut(flat, 0);
      if(!cubeOut || !camsOut || !flatIn || !flatOut)
      {
        out.error = "scene ports missing on the chain";
        return;
      }
      p.wire(cubeOut, flatIn);
      p.wire(camsOut, flatIn);
      auto* geometry = flatOut;
      for(const char* shader : cap.filters)
      {
        const int filter = p.addCsf(corpus(shader));
        if(filter < 0 || !p.geometryIn(filter, 0) || !p.geometryOut(filter, 0))
        {
          out.error = "filter build failed: " + p.error();
          return;
        }
        p.wire(geometry, p.geometryIn(filter, 0));
        geometry = p.geometryOut(filter, 0);
      }
      p.wire(geometry, p.geometryIn(prod, 0));
      setInputs(
          *p.node(cams), {ossia::value{ossia::vec3f{0.f, 0.f, 0.f}},
                          ossia::value{0.1f}, ossia::value{100.f}});
    }
    const int sink = p.addSink(sinkSize);
    p.wire(p.imageOut(prod, 0), p.imageIn(probe, 0));
    p.wire(p.imageOut(probe, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.backend = p.backend();
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
    p.render(4);
    if(thenInputs)
    {
      auto& node = *p.isf(prod);
      score::gfx::Message m;
      m.node_id = node.nodeId;
      m.input.resize(node.input.size());
      std::vector<std::size_t> ints;
      for(std::size_t port = 0; port < node.input.size(); port++)
        if(node.input[port]->type == score::gfx::Types::Int)
          ints.push_back(port);
      if(ints.size() < thenInputs->size())
      {
        out.error = "the raster has fewer int inputs than the mask needs";
        return;
      }
      const std::size_t first = ints.size() - thenInputs->size();
      for(std::size_t k = 0; k < thenInputs->size(); k++)
        m.input[ints[first + k]] = (*thenInputs)[k];
      node.process(std::move(m));
      p.render(4);
    }
    out.view = p.readback(sink);
    for(auto& [renderList, renderer] : p.isf(prod)->renderedNodes)
      if(renderList)
        out.gpuIndirect = renderList->state.caps.drawIndirect;
    if(!out.view.valid())
      out.error = "empty readback";
  });
  return out;
}
}

TEST_CASE(
    "raw-raster cube captures land in GL cube-map face order",
    "[gfx][rawraster][cubemap][orientation]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto ci = GENERATE(range(0, int(std::size(kCaptures))));
  const Capture& cap = kCaptures[ci];
  CAPTURE(backend_name(api), cap.name);

  const Outcome out = run(api, cap);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());

  int wrong = 0;
  std::ostringstream log;
  for(int c = 0; c < kColumns; ++c)
  {
    const auto got = out.view.at(c * kCellW + kCellW / 2, out.view.height / 2);
    const auto want = expected(c);
    if(!near(got, want, kTol))
    {
      ++wrong;
      log << " [" << c << "] got (" << int(got[0]) << "," << int(got[1]) << ","
          << int(got[2]) << ") want (" << int(want[0]) << "," << int(want[1]) << ","
          << int(want[2]) << ")";
    }
  }
  INFO(out.backend << ":" << log.str());
  CHECK(wrong == 0);
}

TEST_CASE(
    "Camera Array cube faces stay square in a non-square render",
    "[gfx][rawraster][cubemap][camera][aspect]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto ci = GENERATE(0, 1);
  const Capture& cap = kCaptures[ci];
  CAPTURE(backend_name(api), cap.name);

  const QSize sinkSize{kColumns * 16, kColumns * 9};
  const Outcome out = run(api, cap, sinkSize);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());
  REQUIRE(out.view.width == sinkSize.width());

  std::array<float, 6> faceError{};
  const int cellW = out.view.width / kColumns;
  for(int c = 0; c < kColumns; ++c)
  {
    const auto got = out.view.at(c * cellW + cellW / 2, out.view.height / 2);
    const auto d = probeDirection(c);
    const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float g[3];
    for(int k = 0; k < 3; ++k)
      g[k] = got[k] / 255.f * 2.f - 1.f;
    const float gn = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    float err = 0.f;
    for(int k = 0; k < 3; ++k)
    {
      const float e = gn > 0.f ? g[k] / gn - d[k] / n : 1.f;
      err += e * e;
    }
    float& fe = faceError[std::size_t(c / 4)];
    fe = std::max(fe, std::sqrt(err));
  }
  std::ostringstream log;
  for(int f = 0; f < 6; ++f)
    log << " face" << f << "=" << faceError[std::size_t(f)];
  INFO(out.backend << ": direction error" << log.str());
  for(int f = 0; f < 6; ++f)
    CHECK(faceError[std::size_t(f)] < 0.02f);
}

TEST_CASE(
    "a PER_CUBE_FACE FACES mask draws only the selected faces",
    "[gfx][rawraster][cubemap][faces]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Capture cap{
      "ndc per-cube-face, +X +Y +Z only", "cube-dir-ndc-perface-mask.vs",
      "cube-dir-ndc-perface-mask.fs", false, false};
  const Outcome out = run(api, cap);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());

  int wrong = 0;
  std::ostringstream log;
  for(int c = 0; c < kColumns; ++c)
  {
    const int face = c / 4;
    const auto got = out.view.at(c * kCellW + kCellW / 2, out.view.height / 2);
    const bool drawn = face % 2 == 0;
    const bool ok = drawn ? near(got, expected(c), kTol)
                          : (got[0] <= kTol && got[1] <= kTol && got[2] <= kTol);
    if(!ok)
    {
      ++wrong;
      log << " [" << c << " face " << face << "] got (" << int(got[0]) << ","
          << int(got[1]) << "," << int(got[2]) << ")";
    }
  }
  INFO(out.backend << ":" << log.str());
  CHECK(wrong == 0);
}

TEST_CASE(
    "a FACES mask that changes clears the faces it drops and draws the ones it adds",
    "[gfx][rawraster][cubemap][faces]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Capture cap{
      "ndc per-cube-face, mask flipped", "cube-dir-ndc-perface-mask.vs",
      "cube-dir-ndc-perface-mask.fs", false, false};
  const std::vector<ossia::value> flipped{false, true, false, true, false, true};
  const Outcome out = run(api, cap, {kColumns * kCellW, kColumns * kCellW}, &flipped);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());

  int wrong = 0;
  std::ostringstream log;
  for(int c = 0; c < kColumns; ++c)
  {
    const int face = c / 4;
    const auto got = out.view.at(c * kCellW + kCellW / 2, out.view.height / 2);
    const bool drawn = face % 2 == 1;
    const bool ok = drawn ? near(got, expected(c), kTol)
                          : (got[0] <= kTol && got[1] <= kTol && got[2] <= kTol);
    if(!ok)
    {
      ++wrong;
      log << " [" << c << " face " << face << "] got (" << int(got[0]) << ","
          << int(got[1]) << "," << int(got[2]) << ")";
    }
  }
  INFO(out.backend << ":" << log.str());
  CHECK(wrong == 0);
}

namespace
{
//! Whether every probe of the faces in `mask` decodes to its own direction and
//! every probe of the others is black.
void checkFaces(const Outcome& out, int mask)
{
  int wrong = 0;
  std::ostringstream log;
  for(int c = 0; c < kColumns; ++c)
  {
    const int face = c / 4;
    const auto got = out.view.at(c * kCellW + kCellW / 2, out.view.height / 2);
    const bool ok = (mask & (1 << face))
                        ? near(got, expected(c), kTol)
                        : (got[0] <= kTol && got[1] <= kTol && got[2] <= kTol);
    if(!ok)
    {
      ++wrong;
      log << " [" << c << " face " << face << "] got (" << int(got[0]) << ","
          << int(got[1]) << "," << int(got[2]) << ")";
    }
  }
  INFO(out.backend << ":" << log.str());
  CHECK(wrong == 0);
}
}

TEST_CASE(
    "each cube face draws its own copy of the per-view indirect commands",
    "[gfx][rawraster][cubemap][indirect]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Capture cap{
      "camera per-cube-face, culled per view", "cube-dir-camera-perface.vs",
      "cube-dir-camera-perface.fs", true, false, {"csf-per-view-even.cs"}};
  const Outcome out = run(api, cap);
  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(out.error.empty());
  // The CPU rung draws the shared list
  checkFaces(out, out.gpuIndirect ? 0b010101 : 0x3f);
}

TEST_CASE(
    "a filter that rewrites the draws replaces the per-view lists made before it",
    "[gfx][rawraster][cubemap][indirect]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Capture cap{
      "camera per-cube-face, culled then filtered", "cube-dir-camera-perface.vs",
      "cube-dir-camera-perface.fs", true, false,
      {"csf-per-view-even.cs", "csf-scene-filter-zero.cs"}};
  const Outcome out = run(api, cap);
  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(out.error.empty());
  checkFaces(out, 0);
}

TEST_CASE(
    "the layers of a PER_LAYER raster draw the whole scene",
    "[gfx][rawraster][cubemap][indirect]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Capture cap{
      "camera per-layer, culled per view", "cube-dir-camera-perface.vs",
      "cube-dir-camera-perface.fs", true, false, {"csf-per-view-even.cs"}};
  const QString perLayer = derived(
      cap.fs, {{kPerCubeFace,
                QStringLiteral(
                    R"("EXECUTION_MODEL": { "TYPE": "PER_LAYER", "TARGET": "cube" })")}});
  const Outcome out
      = run(api, cap, {kColumns * kCellW, kColumns * kCellW}, nullptr, perLayer);
  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(out.error.empty());
  checkFaces(out, 0x3f);
}

TEST_CASE("FACES is a mask of which -1 is every face", "[gfx][rawraster][cubemap][faces]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  struct Case
  {
    const char* faces;
    int mask;
    int warnings;
  };
  const auto c = GENERATE(
      Case{"-1", 0x3f, 0}, Case{"5", 5, 0}, Case{R"("-1")", 0x3f, 0},
      Case{R"("1 + 1")", 2, 0}, Case{R"("$nothing + 1")", 0x3f, 1});
  CAPTURE(backend_name(api), c.faces);
  const Capture cap{
      "ndc per-cube-face", "cube-dir-ndc-perface.vs", "cube-dir-ndc-perface.fs", false,
      false};
  const QString masked = derived(
      cap.fs, {{kPerCubeFace,
                QStringLiteral(
                    R"("EXECUTION_MODEL": { "TYPE": "PER_CUBE_FACE", "TARGET": "cube", "FACES": %1 })")
                    .arg(QLatin1String(c.faces))}});
  const Outcome out
      = run(api, cap, {kColumns * kCellW, kColumns * kCellW}, nullptr, masked);
  if(out.skipped)
    SKIP(out.skip_reason);
  REQUIRE(out.error.empty());
  checkFaces(out, c.mask);
  CHECK(g_failedExpressions == c.warnings);
}

TEST_CASE(
    "an output shared by the cube faces keeps what the drawn faces wrote",
    "[gfx][rawraster][cubemap][faces]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString fs = derived(
      "cube-dir-ndc-perface-mask.fs",
      {{QStringLiteral(R"("NAME": "isf_FragColor" })"),
        QStringLiteral(R"("NAME": "isf_FragColor" }, { "TYPE": "vec4", "NAME": "flatColor" })")},
       {QStringLiteral(R"("CUBEMAP": true, "WIDTH": 64, "HEIGHT": 64 })"),
        QStringLiteral(
            R"("CUBEMAP": true, "WIDTH": 64, "HEIGHT": 64 },
    { "NAME": "flatImage", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 64, "HEIGHT": 64 })")},
       {QStringLiteral("    isf_FragColor ="),
        QStringLiteral("    flatColor = vec4(1.0);\n    isf_FragColor =")}});

  bool skipped{};
  std::string error;
  ReadbackImage img;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int prod = p.addRaster(corpus("cube-dir-ndc-perface-mask.vs"), fs);
    if(prod < 0)
    {
      error = p.error();
      return;
    }
    const int sink = p.addSink({64, 64});
    p.wire(p.imageOut(prod, 1), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      error = skipped ? std::string{} : p.error();
      return;
    }
    // The dropped faces are only cleared in the first frame
    p.render(1);
    img = p.readback(sink);
  });
  if(skipped)
    SKIP("backend unavailable");
  REQUIRE(error.empty());
  REQUIRE(img.valid());
  CHECK(int(img.at(32, 32)[0]) == 255);
}
