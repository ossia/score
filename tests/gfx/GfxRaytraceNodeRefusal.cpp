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
//     author's file and line;
//   - a shader that declares a deeper recursion than the device traces, with
//     precompiled modules, which have the declared depth.
//
//   - an output that has no picture to copy to the sink (a volume, integers):
//     the others are drawn, and the message names it.
//
// And the other way round: a shader with no module next to it is compiled by
// the external glslang when there is one, and renders; one that declares a
// deeper recursion than the device is compiled for the device's, and the
// node says so.
#include "GfxRaytraceNode.hpp"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
#include <Gfx/Graph/rt/RtShaderCompiler.hpp>

#include <isf.hpp>
#endif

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
  // How deep the device behind the sink traces.
  uint32_t maxRecursionDepth{};
  std::vector<std::string> messages;
  // What the node told its owner (ISFNode::onRefusal).
  std::vector<std::string> told;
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
    p.isf(node)->onRefusal = [&out](const std::string& why) { out.told.push_back(why); };
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
    out.unavailable = rtUnavailable(p);
    if(auto st = p.sink(0)->renderState())
      out.maxRecursionDepth = st->caps.rayTracing.maxRayRecursionDepth;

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
  // Once, not at each of the frames.
  CHECK(out.told == std::vector<std::string>{out.stats.refusal});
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
  CHECK(out.told.empty());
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
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    checkRefused(out, "need the Vulkan backend");
    CHECK_THAT(out.stats.refusal, ContainsSubstring(out.backend));
#else
    // A build that has no ray tracing at all (macOS: no Vulkan headers) says
    // that, whatever the backend.
    checkRefused(out, "no ray tracing support");
#endif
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

namespace
{
// source -> `shader`, with each of the first `sinks` outputs in a sink of its
// own. `scenario` gets the running graph and its sinks.
template <typename F>
Out runOutputs(score::gfx::GraphicsApi be, const QString& shader, int sinks, F&& scenario)
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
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
    std::vector<int> ids;
    for(int i = 0; i < sinks; i++)
    {
      ids.push_back(p.addSink({W, H}));
      p.wire(p.imageOut(node, i), p.sinkInput(ids.back()));
    }
    if(!p.create(be))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(out.unavailable = rtUnavailable(p); !out.unavailable.empty())
      return;
    out.rendered = true;
    scenario(p, node, ids);
    out.stats = rtStats(*p.isf(node));
    out.hasRenderer = rtRenderer(*p.isf(node)) != nullptr;
  });
  out.messages = MessageCapture::nodeMessages();
  if(out.skipped)
    SKIP(out.skipReason);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  return out;
}
}

TEST_CASE(
    "ray tracing node: a volume cabled to a picture input is said to have nothing to show",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  ReadbackImage color;
  const Out out = runOutputs(
      be, fixture("rtn-shapes.rt"), 3,
      [&](GfxPipeline& p, int, const std::vector<int>& sinks) {
    p.render(3);
    color = p.readback(sinks[0]);
    // The passes are made again: nothing new to say.
    p.resizeSink(sinks[2], {96, 48});
    p.render(3);
      });
  INFO("messages:\n" << all(out.messages));
  CHECK(out.stats.refusal.empty());
  REQUIRE(color.valid());
  check(color, 0.5, 0.75, kMiss);
  // Every sink has a render list, and a renderer of the node, of its own:
  // only the one the volume goes to says it.
  REQUIRE(out.messages.size() == 1);
  CHECK_THAT(out.messages[0], ContainsSubstring("'volume'"));
  CHECK_THAT(out.messages[0], ContainsSubstring("3D image"));
}

#if !defined(_WIN32)
TEST_CASE(
    "ray tracing node: a refusal is logged again when its reason is another one",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  const TempShader shader{[](QString& text) {
    text += "\n// no module next to this file, and a compiler that comes later\n";
  }};
  // A compiler that takes no shader.
  const QString broken = shader.dir.filePath("glslang");
  {
    QFile f{broken};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n"
            "  echo \"Glslang Version: 11:0.0.broken\"\n  exit 0\nfi\n"
            "echo \"ERROR: not today\"\nexit 1\n");
    f.close();
    REQUIRE(f.setPermissions(
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadUser
        | QFile::ExeUser));
  }
  const CompilerEnvironment env{{}, false};
  std::size_t first = 0, same = 0;
  const Out out = runOutputs(
      be, shader.path, 1, [&](GfxPipeline& p, int, const std::vector<int>& sinks) {
    p.render(2);
    first = MessageCapture::nodeMessages().size();
    // Set up again, refused for the same reason.
    p.resizeSink(sinks[0], {96, 48});
    p.render(2);
    same = MessageCapture::nodeMessages().size();
    qputenv("SCORE_GLSLANG", broken.toUtf8());
    p.resizeSink(sinks[0], {48, 96});
    p.render(2);
    qunsetenv("SCORE_GLSLANG");
      });
  INFO("messages:\n" << all(out.messages));
  CHECK(first == 1);
  CHECK(same == 1);
  REQUIRE(out.messages.size() == 2);
  CHECK_THAT(out.messages[0], ContainsSubstring("no glslang executable"));
  CHECK_THAT(out.messages[1], ContainsSubstring("not today"));
}
#endif

// rtn-basic.rt asking for a pipeline 64 rays deep, which is more than
// devices trace (31 at most on those there are).
const char* const kDeepHeader = "\"MAX_RECURSION_DEPTH\": 64,\n  \"PAYLOADS\":";

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
TEST_CASE(
    "ray tracing node: precompiled stages of a shader deeper than the device are refused",
    "[gfx][rt][node][refusal][vulkan]")
{
  const auto be = vulkanOrSkip();
  const TempShader shader{[](QString& text) { text.replace("\"PAYLOADS\":", kDeepHeader); }};
  // Modules next to the file, as a shader is shipped: precompiled modules
  // have the depth the header declares, whatever the device (the modules of
  // rtn-basic.rt are the same stages, and serve).
  {
    QFile in{shader.path};
    REQUIRE(in.open(QIODevice::ReadOnly));
    isf::parser parser{
        in.readAll().toStdString(), isf::parser::ShaderType::RawRaytracePipeline};
    const auto rt = parser.data().raytrace;
    const auto glsl = parser.raytrace_stages();
    REQUIRE(rt.max_recursion_depth == 64);
    REQUIRE(glsl.size() == rt.stages.size());
    for(std::size_t i = 0; i < rt.stages.size(); i++)
    {
      score::gfx::RtStageRequest req;
      req.shaderFile = shader.path;
      req.kind = rt.stages[i].kind;
      req.name = rt.stages[i].name;
      req.glsl = glsl[i];
      QFile module{
          score::gfx::rtPrecompiledPath(fixture("rtn-basic.rt"), req.kind, req.name)};
      REQUIRE(module.open(QIODevice::ReadOnly));
      const QByteArray bytes = module.readAll();
      std::vector<uint32_t> words(std::size_t(bytes.size()) / 4);
      std::memcpy(words.data(), bytes.constData(), words.size() * 4);
      REQUIRE(score::gfx::rtWritePrecompiled(req, words));
    }
  }
  const CompilerEnvironment env{{}, false};
  const Out out = run(be, shader.path);
  require(out);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  if(out.maxRecursionDepth >= 64)
    SKIP("this device traces 64 rays deep: nothing is clamped");
  // The stages would trace as deep as the header says, in a pipeline made
  // for what the device allows.
  checkRefused(out, "MAX_RECURSION_DEPTH 64");
  CHECK_THAT(out.stats.refusal, ContainsSubstring("precompiled"));
  CHECK_THAT(out.stats.refusal, ContainsSubstring(std::to_string(out.maxRecursionDepth)));
}
#endif

#if defined(RT_TEST_GLSLANG)
TEST_CASE(
    "ray tracing node: an output is an image of the FORMAT it declares",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  struct Case
  {
    const char* format;
    QRhiTexture::Format texture;
    const char* vec;
  };
  std::vector<Case> cases{{"rgb10_a2", QRhiTexture::RGB10A2, "vec4"}};
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  cases.insert(
      cases.end(), {{"r8ui", QRhiTexture::R8UI, "uvec4"},
                    {"r32ui", QRhiTexture::R32UI, "uvec4"},
                    {"rg32ui", QRhiTexture::RG32UI, "uvec4"},
                    {"rgba32ui", QRhiTexture::RGBA32UI, "uvec4"},
                    {"r8i", QRhiTexture::R8SI, "ivec4"},
                    {"r32i", QRhiTexture::R32SI, "ivec4"},
                    {"rg32i", QRhiTexture::RG32SI, "ivec4"},
                    {"rgba32i", QRhiTexture::RGBA32SI, "ivec4"}});
#endif
  const Case c = GENERATE_COPY(from_range(cases));
  INFO("FORMAT " << c.format);
  const TempShader shader{[&](QString& text) {
    text = QStringLiteral(R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "OUTPUTS": [ { "NAME": "color", "FORMAT": "rgba8" }, { "NAME": "other", "FORMAT": "%1" } ],
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "float" } ],
  "MISS": [ "nothing" ]
}*/
#pragma stage raygen
void main()
{
  ivec2 px = ivec2(gl_LaunchIDEXT.xy);
  imageStore(color, px, vec4(1.0));
  imageStore(other, px, %2(1, 0, 1, 1));
}
#pragma stage miss nothing
void main() { prd = -1.0; }
)_")
               .arg(QLatin1String(c.format), QLatin1String(c.vec));
  }};
  const CompilerEnvironment env{RT_TEST_GLSLANG, false};
  int format = -1;
  ReadbackImage color, other;
  const Out out = runOutputs(
      be, shader.path, 2, [&](GfxPipeline& p, int node, const std::vector<int>& sinks) {
    p.render(3);
    color = p.readback(sinks[0]);
    other = p.readback(sinks[1]);
    if(auto* r = rtRenderer(*p.isf(node)))
      if(auto* tex = r->textureForOutput(*p.imageOut(node, 1)))
        format = int(tex->format());
      });
  INFO("refusal: " << out.stats.refusal);
  INFO("messages:\n" << all(out.messages));
  // A device without the format refuses the shader, by the output's name.
  if(!out.stats.refusal.empty())
  {
    CHECK_THAT(out.stats.refusal, ContainsSubstring("'other'"));
    CHECK_THAT(out.stats.refusal, ContainsSubstring("does not support"));
    return;
  }
  CHECK(format == int(c.texture));
  REQUIRE(color.valid());
  check(color, 0., 0., kWhite);
  if(c.texture == QRhiTexture::RGB10A2)
  {
    CHECK(out.messages.empty());
    REQUIRE(other.valid());
    check(other, 0., 0., RGBA{255, 0, 255, 255});
  }
  else
  {
    // Integers are not a picture: not drawn, and said.
    REQUIRE(out.messages.size() == 1);
    CHECK_THAT(out.messages[0], ContainsSubstring("'other'"));
    CHECK_THAT(out.messages[0], ContainsSubstring(c.format));
  }
}

TEST_CASE(
    "ray tracing node: a shader deeper than the device is compiled for the device's depth, "
    "and says so",
    "[gfx][rt][node][vulkan]")
{
  const auto be = vulkanOrSkip();
  const TempShader shader{[](QString& text) { text.replace("\"PAYLOADS\":", kDeepHeader); }};
  const CompilerEnvironment env{RT_TEST_GLSLANG, false};
  const Out out = run(be, shader.path);
  require(out);
  if(!out.unavailable.empty())
    SKIP(out.unavailable);
  if(out.maxRecursionDepth >= 64)
    SKIP("this device traces 64 rays deep: nothing is clamped");
  INFO("refusal: " << out.stats.refusal);
  INFO("messages:\n" << all(out.messages));
  // It renders: the stages were compiled with the device's depth as their
  // MAX_RECURSION_DEPTH.
  REQUIRE(out.stats.refusal.empty());
  CHECK(out.stats.precompiledStages == 0);
  CHECK(out.stats.compiledStages == 3);
  REQUIRE(out.img.valid());
  check(out.img, 0.5, -0.75, kWhite);
  check(out.img, 0.5, 0.75, kMiss);
  CHECK(out.stats.traces == 4);
  // And the author is told, once, what the pipeline was made with.
  REQUIRE(out.messages.size() == 1);
  CHECK_THAT(out.messages[0], ContainsSubstring("MAX_RECURSION_DEPTH 64"));
  CHECK_THAT(out.messages[0], ContainsSubstring(std::to_string(out.maxRecursionDepth)));
}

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
