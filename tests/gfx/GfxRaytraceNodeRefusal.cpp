// RenderedRawRaytracePipelineNode where it cannot render: it says why once,
// produces nothing, and nothing crashes.
//
//   - a backend that is not Vulkan (run this test with SCORE_TEST_API=opengl),
//     or a Vulkan device without the ray tracing extensions
//     (SCORE_GFX_NO_RAYTRACING=1): no SKIP there, the refusal is what is
//     asserted. On a device that can trace, the same graph renders.
//   - an EXECUTION_MODEL that iterates a render target;
//   - a shader with no SPIR-V to be had: no module next to it and no
//     compiler;
//   - a shader whose stage does not compile: the compiler's message, with the
//     author's file and line.
//
// And the other way round: a shader with no module next to it is compiled by
// the external glslang when there is one, and renders.
#include "GfxRaytraceNode.hpp"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <map>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using Catch::Matchers::ContainsSubstring;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  // Whether the device behind the sink can trace rays, and why not.
  std::string unavailable;
  std::string backend;
  bool rendered{};
  ReadbackImage img;
  Stats stats;
  bool hasOutputTexture{};
  bool hasRenderer{};
  std::vector<std::string> messages;
};

// source -> `shader` -> sink, four frames.
Out run(score::gfx::GraphicsApi be, const QString& shader)
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    // Inside the application: it installs a message handler of its own.
    MessageCapture::start();
    struct Stop
    {
      ~Stop() { MessageCapture::stop(); }
    } stop;
    GfxPipeline p;
    const int source = p.addNode(std::make_unique<GeometrySourceNode>(
        std::vector<TriMesh>{rect(0.5f, -0.75f, 1.f, 0.5f)}, false));
    const int node = p.addRaytrace(shader);
    if(source < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(source, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
    out.unavailable = rtUnavailable(p);

    p.render(4);
    out.rendered = true;
    out.img = p.readback(sink);
    out.stats = rtStats(*p.isf(node));
    if(auto* r = rtRenderer(*p.isf(node)))
    {
      out.hasRenderer = true;
      out.hasOutputTexture = r->textureForOutput(*p.imageOut(node, 0)) != nullptr;
    }
  });
  out.messages = MessageCapture::nodeMessages();
  return out;
}

void require(const Out& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  REQUIRE(out.rendered);
  REQUIRE(out.hasRenderer);
}

std::string all(const std::vector<std::string>& messages)
{
  std::string s;
  for(const auto& m : messages)
    s += m + "\n";
  return s;
}

// The node said why exactly once, traced nothing, hands out no texture, and
// the sink shows neither a hit nor a miss of the shader.
void checkRefused(const Out& out, const char* because)
{
  INFO("refusal: " << out.stats.refusal);
  INFO("messages:\n" << all(out.messages));
  CHECK_THAT(out.stats.refusal, ContainsSubstring(because));
  REQUIRE(out.messages.size() == 1);
  CHECK_THAT(out.messages[0], ContainsSubstring("ray tracing pipeline"));
  CHECK_THAT(out.messages[0], ContainsSubstring(because));
  CHECK_THAT(out.messages[0], ContainsSubstring("renders nothing"));
  CHECK(out.stats.traces == 0);
  CHECK_FALSE(out.hasOutputTexture);
  if(out.img.valid())
  {
    int shaded = 0;
    for(int y = 0; y < out.img.height; y++)
      for(int x = 0; x < out.img.width; x++)
      {
        const RGBA c = pixel(out.img, x, y);
        shaded += (close(c, kWhite) || close(c, kMiss)) ? 1 : 0;
      }
    CHECK(shaded == 0);
  }
}

void checkRendered(const Out& out)
{
  INFO("refusal: " << out.stats.refusal);
  INFO("messages:\n" << all(out.messages));
  REQUIRE(out.stats.refusal.empty());
  CHECK(out.messages.empty());
  REQUIRE(out.img.valid());
  check(out.img, 0.5, -0.75, kWhite);
  check(out.img, 1.4, -0.3, kWhite);
  check(out.img, 0.5, 0.75, kMiss);
  check(out.img, -1.5, -0.75, kMiss);
  CHECK(out.stats.traces == 4);
  CHECK(out.hasOutputTexture);
}

// rtn-basic.rt copied where no module is precompiled next to it, after
// `edit` changed its text.
struct TempShader
{
  QTemporaryDir dir;
  QString path;

  template <typename F>
  explicit TempShader(F&& edit)
  {
    REQUIRE(dir.isValid());
    QFile in{fixture("rtn-basic.rt")};
    REQUIRE(in.open(QIODevice::ReadOnly));
    QString text = QString::fromUtf8(in.readAll());
    edit(text);
    path = dir.filePath("shader.rt");
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.toUtf8());
  }
};

// The variables rtFindGlslang reads, set for one scope.
struct CompilerEnvironment
{
  QByteArray glslang, sdk, path;
  bool hadGlslang, hadSdk;

  CompilerEnvironment(const QByteArray& newGlslang, bool searchPath)
      : glslang{qgetenv("SCORE_GLSLANG")}
      , sdk{qgetenv("VULKAN_SDK")}
      , path{qgetenv("PATH")}
      , hadGlslang{qEnvironmentVariableIsSet("SCORE_GLSLANG")}
      , hadSdk{qEnvironmentVariableIsSet("VULKAN_SDK")}
  {
    if(newGlslang.isEmpty())
      qunsetenv("SCORE_GLSLANG");
    else
      qputenv("SCORE_GLSLANG", newGlslang);
    qunsetenv("VULKAN_SDK");
    if(!searchPath)
      qputenv("PATH", "/nonexistent");
  }
  ~CompilerEnvironment()
  {
    qputenv("PATH", path);
    if(hadGlslang)
      qputenv("SCORE_GLSLANG", glslang);
    else
      qunsetenv("SCORE_GLSLANG");
    if(hadSdk)
      qputenv("VULKAN_SDK", sdk);
  }
};

score::gfx::GraphicsApi vulkanOrSkip()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("this case needs a device that can trace: it is about what the node refuses "
         "there. The run is for another backend (SCORE_TEST_API).");
  return score::gfx::Vulkan;
}
}

TEST_CASE(
    "ray tracing node: a backend or a device that cannot trace is refused",
    "[gfx][rt][node][refusal]")
{
  const auto be = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(be));
  const Out out = run(be, fixture("rtn-basic.rt"));
  require(out);
  INFO("QRhi backend: " << out.backend);
  INFO("ray tracing unavailable because: " << out.unavailable);

  if(out.unavailable.empty())
  {
    // A Vulkan device with ray tracing: the same graph renders.
    checkRendered(out);
  }
  else if(be != score::gfx::Vulkan)
  {
    checkRefused(out, "need the Vulkan backend");
    CHECK_THAT(out.stats.refusal, ContainsSubstring(out.backend));
  }
  else
  {
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    checkRefused(out, "was not created with the ray tracing extensions");
#else
    checkRefused(out, "has no ray tracing support");
#endif
  }
  CHECK(leakedObjects().load() == 0);
}

TEST_CASE(
    "ray tracing node: an execution model over a render target is refused",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  const TempShader shader{[](QString& text) {
    text.replace(
        "\"PAYLOADS\":",
        "\"OUTPUTS\": [ { \"NAME\": \"outputImage\", \"FORMAT\": \"rgba8\" } ],\n"
        "  \"EXECUTION_MODEL\": { \"TYPE\": \"PER_MIP\", \"TARGET\": \"outputImage\" },\n"
        "  \"PAYLOADS\":");
  }};
  // The parser refuses the header: no node is made of it, and the message
  // says what to write instead.
  const Out out = run(be, shader.path);
  if(out.skipped)
    SKIP("backend unavailable");
  INFO(out.err);
  CHECK(out.err.find("EXECUTION_MODEL PER_MIP") != std::string::npos);
  CHECK(out.err.find("render target") != std::string::npos);
  CHECK(out.err.find("MANUAL") != std::string::npos);
}

TEST_CASE(
    "ray tracing node: a shader with no SPIR-V to be had is refused",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  // A comment makes the stages differ from any cached compilation.
  const TempShader shader{[](QString& text) {
    text += "\n// no module next to this file, and no compiler\n";
  }};
  // No SCORE_GLSLANG, no VULKAN_SDK, nothing on the PATH.
  const CompilerEnvironment env{{}, false};
  const Out out = run(be, shader.path);
  require(out);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  checkRefused(out, "no SPIR-V for stage 'raygen'");
  // What was tried: the file next to the shader, and a compiler.
  CHECK_THAT(out.stats.refusal, ContainsSubstring("shader.rt.raygen.spv"));
  CHECK_THAT(out.stats.refusal, ContainsSubstring("glslang"));
}

#if defined(RT_TEST_GLSLANG)
TEST_CASE(
    "ray tracing node: a shader without precompiled modules is compiled and renders",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const TempShader shader{[](QString&) {}};
  const CompilerEnvironment env{RT_TEST_GLSLANG, false};
  const Out out = run(be, shader.path);
  require(out);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  checkRendered(out);
  // The three stages came from glslang (or from its cache), with the
  // device's capability defines; none from a module next to the file.
  CHECK(out.stats.precompiledStages == 0);
  CHECK(out.stats.compiledStages == 3);
}

TEST_CASE(
    "ray tracing node: a stage that does not compile is refused with the compiler's message",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  // An undeclared identifier in the miss stage.
  const TempShader shader{[](QString& text) {
    text.replace(
        "prd = vec4(0.0, 0.0, 0.5, 1.0);", "prd = vec4(0.0, 0.0, undeclared_thing, 1.0);");
  }};
  const CompilerEnvironment env{RT_TEST_GLSLANG, false};
  const Out out = run(be, shader.path);
  require(out);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  checkRefused(out, "no SPIR-V for stage 'miss.background'");
  CHECK_THAT(out.stats.refusal, ContainsSubstring("undeclared_thing"));
}
#else
TEST_CASE("ray tracing node: run-time compilation", "[gfx][rt][node][vulkan]")
{
  SKIP("no glslang >= 16.1 was found when the build was configured "
       "(SCORE_TEST_GLSLANG): nothing is compiled at run time");
}
#endif
