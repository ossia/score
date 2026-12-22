// Where the SPIR-V of ray tracing stages comes from: the names of the
// precompiled modules next to a shader, the key that tells a stale one, the
// cache key, how the compiler is found, and compile errors mapped back to the
// author's file and line.
//
// The cases that run glslang need one: RT_TEST_GLSLANG, found when the build
// was configured (as for test_unit_isf_raytrace_glslang). Without it they
// report themselves as skipped. Nothing here touches a GPU.
#include <Gfx/Graph/rt/RtShaderCompiler.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#if defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <thread>

#if defined(__linux__)
#include <sys/resource.h>
#endif

#if defined(RT_TEST_GLSLANG)
#define RT_REQUIRE_GLSLANG() (void)0
#else
#define RT_TEST_GLSLANG ""
#define RT_REQUIRE_GLSLANG() \
  SKIP("no glslang >= 16.1 was found when the build was configured " \
       "(SCORE_TEST_GLSLANG): nothing is compiled")
#endif

using namespace score::gfx;
using Catch::Matchers::ContainsSubstring;
using K = isf::raytrace_stage_kind;

namespace
{
std::string slurp(const std::filesystem::path& p)
{
  std::ifstream f{p, std::ios::binary};
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void writeFile(const QString& path, const QByteArray& data, bool executable = false)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(data);
  f.close();
  if(executable)
    REQUIRE(f.setPermissions(
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadUser
        | QFile::ExeUser));
}

QProcessEnvironment env(std::initializer_list<std::pair<const char*, QString>> vars)
{
  QProcessEnvironment e;
  for(const auto& [k, v] : vars)
    e.insert(QString::fromLatin1(k), v);
  return e;
}

// A smallest module: header only.
std::vector<uint32_t> fakeSpirv(uint32_t marker)
{
  return {0x07230203u, 0x00010600u, 0, marker, 0};
}

const char* minimalShader = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky" ]
}*/
#pragma stage raygen
void main()
{
  prd = vec3(0.0);
}
#pragma stage miss sky
void main() {
  prd = vec3(1.0);
}
)_";

struct Parsed
{
  isf::raytrace_pipeline rt;
  std::vector<std::string> glsl;
};
Parsed parse(const std::string& source)
{
  isf::parser p{source, isf::parser::ShaderType::RawRaytracePipeline};
  return {p.data().raytrace, p.raytrace_stages()};
}

RtStageRequest request(const Parsed& p, std::size_t i, const QString& file)
{
  RtStageRequest r;
  r.shaderFile = file;
  r.kind = p.rt.stages[i].kind;
  r.name = p.rt.stages[i].name;
  r.glsl = p.glsl[i];
  return r;
}
}

TEST_CASE("RT shaders: names of the precompiled modules", "[rt][shaders]")
{
  CHECK(rtStageKeyword(K::raygen) == "raygen");
  CHECK(rtStageKeyword(K::miss) == "miss");
  CHECK(rtStageKeyword(K::closest_hit) == "closest_hit");
  CHECK(rtStageKeyword(K::any_hit) == "any_hit");
  CHECK(rtStageKeyword(K::intersection) == "intersection");
  CHECK(rtStageKeyword(K::callable) == "callable");

  CHECK(rtGlslangStage(K::raygen) == "rgen");
  CHECK(rtGlslangStage(K::miss) == "rmiss");
  CHECK(rtGlslangStage(K::closest_hit) == "rchit");
  CHECK(rtGlslangStage(K::any_hit) == "rahit");
  CHECK(rtGlslangStage(K::intersection) == "rint");
  CHECK(rtGlslangStage(K::callable) == "rcall");

  CHECK(rtStageFileTag(K::raygen, "") == "raygen");
  // There is one raygen stage; whatever it is called, its file is the same.
  CHECK(rtStageFileTag(K::raygen, "raygen") == "raygen");
  CHECK(rtStageFileTag(K::miss, "sky") == "miss.sky");
  CHECK(rtStageFileTag(K::closest_hit, "shade") == "closest_hit.shade");

  const QString file = QStringLiteral("/lib/shaders/path tracer.rt");
  CHECK(
      rtPrecompiledPath(file, K::raygen, "").toStdString()
      == "/lib/shaders/path tracer.rt.raygen.spv");
  CHECK(
      rtPrecompiledPath(file, K::miss, "sky").toStdString()
      == "/lib/shaders/path tracer.rt.miss.sky.spv");
  CHECK(
      rtPrecompiledPath(file, K::closest_hit, "shade").toStdString()
      == "/lib/shaders/path tracer.rt.closest_hit.shade.spv");
  CHECK(
      rtPrecompiledPath(file, K::any_hit, "cutout").toStdString()
      == "/lib/shaders/path tracer.rt.any_hit.cutout.spv");
  CHECK(
      rtPrecompiledPath(file, K::intersection, "sphere").toStdString()
      == "/lib/shaders/path tracer.rt.intersection.sphere.spv");
  CHECK(
      rtPrecompiledPath(file, K::callable, "lambert").toStdString()
      == "/lib/shaders/path tracer.rt.callable.lambert.spv");
  CHECK(
      rtPrecompiledKeysPath(file).toStdString() == "/lib/shaders/path tracer.rt.spvkeys");
}

TEST_CASE("RT shaders: the key of a generated stage", "[rt][shaders]")
{
  const std::string a = "#version 460\nvoid main() {}\n";
  const auto key = rtStageKey(a);
  CHECK(key.size() == 32);
  CHECK(key.find_first_not_of("0123456789abcdef") == std::string::npos);
  CHECK(rtStageKey(a) == key);

  // Any change of the code changes it.
  CHECK(rtStageKey("#version 460\nvoid main() { }\n") != key);
  CHECK(rtStageKey("#version 450\nvoid main() {}\n") != key);
  // Moving a line break does too.
  CHECK(rtStageKey("#version 460\nvoid main()\n{}\n") != key);

  // Line endings do not.
  CHECK(rtStageKey("#version 460\r\nvoid main() {}\r\n") == key);

  // The file names of #line directives do not: they are absolute paths of
  // the machine the stage was generated on. Their numbers do.
  const std::string here = "#version 460\n#line 12 \"/home/me/lib/common.glsl\"\nint x;\n";
  const std::string there = "#version 460\n#line 12 \"C:/Users/you/lib/common.glsl\"\nint x;\n";
  const std::string bare = "#version 460\n#line 12\nint x;\n";
  const std::string moved = "#version 460\n#line 13 \"/home/me/lib/common.glsl\"\nint x;\n";
  CHECK(rtStageKey(here) == rtStageKey(there));
  CHECK(rtStageKey(here) == rtStageKey(bare));
  CHECK(rtStageKey(here) != rtStageKey(moved));
  // Only directives: a string in the code is code.
  CHECK(rtStageKey("int line = 1; // \"a\"\n") != rtStageKey("int line = 1; // \"b\"\n"));

  // Two stages of one shader have different keys.
  const auto p = parse(minimalShader);
  REQUIRE(p.glsl.size() == 2);
  CHECK(rtStageKey(p.glsl[0]) != rtStageKey(p.glsl[1]));
}

TEST_CASE("RT shaders: the Vulkan version to compile for", "[rt][shaders]")
{
  const auto version = [](uint32_t major, uint32_t minor, uint32_t patch = 0) {
    return (major << 22) | (minor << 12) | patch;
  };
  RayTracingCaps caps;
  CHECK(rtTargetEnv(caps).empty());

  // The same on newer devices: SPIR-V 1.6 either way, and a glslang older
  // than 15.1 does not know vulkan1.4.
  caps.instanceApiVersion = version(1, 3, 275);
  caps.deviceApiVersion = version(1, 4, 329);
  CHECK(rtTargetEnv(caps) == "vulkan1.3");
  std::swap(caps.instanceApiVersion, caps.deviceApiVersion);
  CHECK(rtTargetEnv(caps) == "vulkan1.3");

  caps.instanceApiVersion = caps.deviceApiVersion = version(1, 4, 0);
  CHECK(rtTargetEnv(caps) == "vulkan1.3");
  caps.instanceApiVersion = caps.deviceApiVersion = version(1, 5, 0);
  CHECK(rtTargetEnv(caps) == "vulkan1.3");

  // SPIR-V 1.6 needs Vulkan 1.3.
  caps.instanceApiVersion = version(1, 2, 200);
  CHECK(rtTargetEnv(caps).empty());
  caps.instanceApiVersion = 0;
  CHECK(rtTargetEnv(caps).empty());

  CHECK(rtPrecompiledTargetEnv == "vulkan1.3");
}

TEST_CASE("RT shaders: capability defines as compiler arguments", "[rt][shaders]")
{
  const auto all = rtPreambleDefines(isf::raytrace_capability_defines(
      {.invocation_reorder = true, .opacity_micromap = true, .max_recursion_depth = 31}));
  const auto value = [&](const char* name) -> std::string {
    for(const auto& [n, v] : all)
      if(n == name)
        return v;
    return "<absent>";
  };
  CHECK(value("ISF_RT_INVOCATION_REORDER") == "1");
  CHECK(value("ISF_RT_OPACITY_MICROMAP") == "1");
  CHECK(value("ISF_RT_MAX_RECURSION_DEPTH") == "31");

  const auto plain = rtPreambleDefines(isf::raytrace_capability_defines({}));
  for(const auto& [n, v] : plain)
  {
    CHECK(n != "ISF_RT_INVOCATION_REORDER");
    CHECK(n != "ISF_RT_OPACITY_MICROMAP");
  }

  const auto parsed
      = rtPreambleDefines("#define A 1\r\n  # define B\n// #define C 3\n#define D x y\nint e;\n");
  REQUIRE(parsed.size() == 3);
  CHECK(parsed[0] == std::pair<std::string, std::string>{"A", "1"});
  CHECK(parsed[1] == std::pair<std::string, std::string>{"B", ""});
  CHECK(parsed[2] == std::pair<std::string, std::string>{"D", "x y"});
  CHECK(rtPreambleDefines("").empty());
}

TEST_CASE("RT shaders: the author's file name is put on the #line directives", "[rt][shaders]")
{
  const std::string glsl = "#version 460\n"
                           "int generated;\n"
                           "#line 12\n"
                           "int common;\n"
                           "#line 3 \"lib/inc.glsl\"\n"
                           "int included;\n"
                           "  #  line 40\n"
                           "void main() {}\n";
  const auto out = rtSourceForCompiler(glsl, "/home/me/my shader.rt");
  CHECK(
      out
      == "#version 460\n"
         "int generated;\n"
         "#line 12 \"/home/me/my shader.rt\"\n"
         "int common;\n"
         "#line 3 \"lib/inc.glsl\"\n"
         "int included;\n"
         "  #  line 40 \"/home/me/my shader.rt\"\n"
         "void main() {}\n");

  // No author file: nothing to say.
  CHECK(rtSourceForCompiler(glsl, "") == glsl);
  // What a #line string cannot hold is replaced.
  CHECK_THAT(
      rtSourceForCompiler("#line 1\n", "C:\\shaders\\a\"b.rt"),
      ContainsSubstring("#line 1 \"C:/shaders/a'b.rt\""));
  // Not directives.
  CHECK(rtSourceForCompiler("int line = 4;\n#linear 3\n", "f.rt") == "int line = 4;\n#linear 3\n");
  // The parser's stages have such directives: the generated code before the
  // first one is all that is left without a name.
  const auto p = parse(minimalShader);
  const auto src = rtSourceForCompiler(p.glsl[1], "sky.rt");
  CHECK_THAT(src, ContainsSubstring("\"sky.rt\""));
  CHECK(src != p.glsl[1]);
}

TEST_CASE("RT shaders: compiler messages are located in the author's file", "[rt][shaders]")
{
  const std::string tmp = "/home/me/.cache/rt-spirv/abc.123.glsl";
  const std::string log
      = "ERROR: /home/a b/rt-slice.rt:38: 'oops' : undeclared identifier \n"
        "ERROR: /home/a b/rt-slice.rt:38: 'assign' :  cannot convert from ' temp float' to "
        "'layout( location=0) rayPayloadNV highp 4-component vector of float'\n"
        "ERROR: /home/a b/rt-slice.rt:38: '' : compilation terminated \n"
        "WARNING: C:/lib/inc.glsl:7: 'x' : unused\n"
        "ERROR: " + tmp + ":104: 'prd' : redefinition \n"
        "ERROR: 0:12: 'y' : syntax error\n"
        "ERROR: Linking ray-generation stage: Missing entry point: Each stage requires one entry point\n"
        "ERROR: 3 compilation errors.  No code generated.\n"
        "\n"
        "SPIR-V is not generated for failed compile or link\n";
  const auto m = rtParseCompilerLog(log, tmp);
  REQUIRE(m.size() == 6);

  CHECK(m[0].error);
  CHECK(m[0].file == "/home/a b/rt-slice.rt");
  CHECK(m[0].line == 38);
  CHECK_FALSE(m[0].generated);
  CHECK(m[0].text == "'oops' : undeclared identifier");
  CHECK(m[1].line == 38);
  CHECK_THAT(m[1].text, ContainsSubstring("cannot convert"));

  // A drive letter is part of the file, and a warning is not an error.
  CHECK_FALSE(m[2].error);
  CHECK(m[2].file == "C:/lib/inc.glsl");
  CHECK(m[2].line == 7);

  // In the file given to the compiler, or numbered: generated code.
  CHECK(m[3].generated);
  CHECK(m[3].file.empty());
  CHECK(m[3].line == 104);
  CHECK(m[4].generated);
  CHECK(m[4].line == 12);

  // No location.
  CHECK(m[5].file.empty());
  CHECK_FALSE(m[5].generated);
  CHECK_THAT(m[5].text, ContainsSubstring("Missing entry point"));

  const auto text = rtFormatCompilerMessages(m, "miss.sky");
  CHECK_THAT(
      text, ContainsSubstring("/home/a b/rt-slice.rt:38: error: 'oops' : undeclared identifier\n"));
  CHECK_THAT(text, ContainsSubstring("C:/lib/inc.glsl:7: warning: 'x' : unused\n"));
  CHECK_THAT(
      text, ContainsSubstring("miss.sky: error in generated code (line 104): 'prd' : redefinition\n"));
  CHECK_THAT(text, ContainsSubstring("miss.sky: error: Linking ray-generation stage"));
  // The temporary file is never shown.
  CHECK(text.find(tmp) == std::string::npos);

  CHECK(rtParseCompilerLog("", tmp).empty());
  CHECK(rtParseCompilerLog("some.rgen\n", tmp).empty());
}

TEST_CASE("RT shaders: the cache key covers everything that is compiled", "[rt][shaders]")
{
  using Defines = std::vector<std::pair<std::string, std::string>>;
  const Defines none;
  const Defines ser{{"ISF_RT_INVOCATION_REORDER", "1"}};
  const std::string src = "#version 460\nvoid main() {}\n";
  const auto key = rtCacheKey("11:16.6.0", "vulkan1.3", K::raygen, none, src);
  CHECK(key.size() == 40);
  CHECK(key.find_first_not_of("0123456789abcdef") == std::string::npos);
  CHECK(rtCacheKey("11:16.6.0", "vulkan1.3", K::raygen, none, src) == key);

  CHECK(rtCacheKey("11:16.3.0", "vulkan1.3", K::raygen, none, src) != key);
  CHECK(rtCacheKey("11:16.6.0", "vulkan1.4", K::raygen, none, src) != key);
  CHECK(rtCacheKey("11:16.6.0", "vulkan1.3", K::miss, none, src) != key);
  CHECK(rtCacheKey("11:16.6.0", "vulkan1.3", K::raygen, ser, src) != key);
  CHECK(rtCacheKey("11:16.6.0", "vulkan1.3", K::raygen, none, src + " ") != key);

  // A define's value is not confused with the next define's name, nor the
  // last define with the source.
  const Defines ab{{"A", "B"}};
  const Defines a_b{{"A", ""}, {"B", ""}};
  CHECK(
      rtCacheKey("v", "vulkan1.3", K::raygen, ab, src)
      != rtCacheKey("v", "vulkan1.3", K::raygen, a_b, src));
  CHECK(
      rtCacheKey("v", "vulkan1.3", K::raygen, Defines{{"X", "1"}}, "Y")
      != rtCacheKey("v", "vulkan1.3", K::raygen, none, "X1Y"));
}

TEST_CASE("RT shaders: SPIR-V modules are recognised", "[rt][shaders]")
{
  CHECK(rtIsSpirv(fakeSpirv(1)));
  CHECK(rtSpirvVersion(fakeSpirv(1)) == 0x00010600u);
  CHECK_FALSE(rtIsSpirv({}));
  const std::vector<uint32_t> shortOne{0x07230203u, 0x00010600u};
  CHECK_FALSE(rtIsSpirv(shortOne));
  auto swapped = fakeSpirv(1);
  swapped[0] = 0x03022307u;
  CHECK_FALSE(rtIsSpirv(swapped));
  CHECK(rtSpirvVersion(swapped) == 0);
}

TEST_CASE("RT shaders: the structure of a module is checked before it is used", "[rt][shaders]")
{
  // A header and whole instructions.
  auto ok = fakeSpirv(8);
  CHECK(rtSpirvProblem(ok) == nullptr);
  ok.push_back((3u << 16) | 14u); // OpMemoryModel, three words
  ok.push_back(0);
  ok.push_back(1);
  ok.push_back((1u << 16) | 253u); // one word
  CHECK(rtSpirvProblem(ok) == nullptr);

  const auto problem = [](std::vector<uint32_t> words) {
    const char* p = rtSpirvProblem(words);
    return std::string{p ? p : ""};
  };
  CHECK_THAT(problem({}), ContainsSubstring("header"));
  CHECK_THAT(problem({0x07230203u, 0x00010600u, 0, 1}), ContainsSubstring("header"));
  auto bad = ok;
  bad[0] = 0x03022307u;
  CHECK_THAT(problem(bad), ContainsSubstring("magic"));
  // Versions: 1.0 to 1.6, nothing in the bytes that must be zero.
  bad = ok;
  bad[1] = 0x00010000u;
  CHECK(problem(bad).empty());
  bad[1] = 0x00010700u;
  CHECK_THAT(problem(bad), ContainsSubstring("version"));
  bad[1] = 0x00020000u;
  CHECK_THAT(problem(bad), ContainsSubstring("version"));
  bad[1] = 0x01010600u;
  CHECK_THAT(problem(bad), ContainsSubstring("version"));
  // The id bound: at least one id, at most what the format allows.
  bad = ok;
  bad[3] = 0;
  CHECK_THAT(problem(bad), ContainsSubstring("id bound"));
  bad[3] = 0x400000u;
  CHECK_THAT(problem(bad), ContainsSubstring("id bound"));
  bad[3] = 0x3FFFFFu;
  CHECK(problem(bad).empty());
  bad = ok;
  bad[4] = 7;
  CHECK_THAT(problem(bad), ContainsSubstring("reserved"));
  // Instructions: each has a length, and the last one ends with the module.
  bad = ok;
  bad[5] = 14u;
  CHECK_THAT(problem(bad), ContainsSubstring("length zero"));
  bad = ok;
  bad[5] = (5u << 16) | 14u;
  CHECK_THAT(problem(bad), ContainsSubstring("runs past its end"));
  bad = ok;
  bad.back() = (2u << 16) | 253u;
  CHECK_THAT(problem(bad), ContainsSubstring("runs past its end"));

  // Nothing malformed is written next to a shader either.
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  RtStageRequest r;
  r.shaderFile = QDir{tmp.path()}.filePath("s.rt");
  r.kind = K::raygen;
  r.glsl = "void main() {}";
  QString error;
  bad = ok;
  bad[5] = 14u;
  CHECK_FALSE(rtWritePrecompiled(r, bad, &error));
  CHECK_FALSE(QFileInfo::exists(r.shaderFile + ".raygen.spv"));
  CHECK(rtWritePrecompiled(r, ok, &error));
}

TEST_CASE("RT shaders: where glslang is looked for", "[rt][shaders]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir root{tmp.path()};
  REQUIRE(root.mkpath("sdk/bin"));
  REQUIRE(root.mkpath("path1"));
  REQUIRE(root.mkpath("path2"));
  REQUIRE(root.mkpath("empty"));
  const QByteArray script = "#!/bin/sh\nexit 0\n";

  const QString custom = root.filePath("my-glslang");
  const QString sdkGlslang = root.filePath("sdk/bin/glslang");
  const QString pathValidator = root.filePath("path2/glslangValidator");
  const QString path = root.filePath("path1") + QDir::listSeparator() + root.filePath("path2");

  // Nothing anywhere.
  CHECK(rtFindGlslang(env({{"PATH", root.filePath("empty")}})).isEmpty());
  CHECK(rtFindGlslang(env({})).isEmpty());

  // On the PATH, under either name.
  writeFile(pathValidator, script, true);
  CHECK(rtFindGlslang(env({{"PATH", path}})) == pathValidator);

  // The SDK comes before the PATH.
  writeFile(sdkGlslang, script, true);
  CHECK(
      rtFindGlslang(env({{"PATH", path}, {"VULKAN_SDK", root.filePath("sdk")}})) == sdkGlslang);
  // An SDK without one: the PATH.
  CHECK(
      rtFindGlslang(env({{"PATH", path}, {"VULKAN_SDK", root.filePath("empty")}}))
      == pathValidator);

  // The one a package installs next to score comes before the SDK: it is the
  // version that package was tested with.
  REQUIRE(root.mkpath("app"));
#if defined(_WIN32)
  const QString bundled = root.filePath("app/ossia-score-glslang.exe");
#else
  const QString bundled = root.filePath("app/ossia-score-glslang");
#endif
  const auto sdkAndPath = env({{"PATH", path}, {"VULKAN_SDK", root.filePath("sdk")}});
  CHECK(rtFindGlslang(sdkAndPath, root.filePath("app")) == sdkGlslang);
  writeFile(bundled, script, true);
  CHECK(rtFindGlslang(sdkAndPath, root.filePath("app")) == bundled);
  CHECK(rtFindGlslang(env({}), root.filePath("app")) == bundled);

  // SCORE_GLSLANG comes first.
  writeFile(custom, script, true);
  CHECK(
      rtFindGlslang(env(
          {{"PATH", path}, {"VULKAN_SDK", root.filePath("sdk")}, {"SCORE_GLSLANG", custom}}),
          root.filePath("app"))
      == custom);
  // Unless it does not name an executable file.
  CHECK(
      rtFindGlslang(env(
          {{"PATH", path},
           {"VULKAN_SDK", root.filePath("sdk")},
           {"SCORE_GLSLANG", root.filePath("nothing-here")}}))
      == sdkGlslang);
  writeFile(root.filePath("not-executable"), script, false);
  CHECK(
      rtFindGlslang(env(
          {{"PATH", path}, {"SCORE_GLSLANG", root.filePath("not-executable")}}))
      == pathValidator);

  // A file that is there and does not answer like glslang is not a compiler.
  const auto notGlslang
      = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", custom}}), root.filePath("cache"));
  CHECK_FALSE(bool(notGlslang));
  CHECK(notGlslang.cacheDir == root.filePath("cache"));
  const auto res = notGlslang.compile(RtStageRequest{});
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("no glslang executable"));
}

#if !defined(_WIN32)
TEST_CASE(
    "RT shaders: a compiler that writes no module, and one asked its version once",
    "[rt][shaders]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir root{tmp.path()};
  // Answers --version like glslang, noting each time it is asked; compiles
  // nothing and says all went well.
  const QString exe = root.filePath("glslang");
  const QString asked = root.filePath("asked");
  const QByteArray script = "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n  echo x >> \""
                            + asked.toUtf8()
                            + "\"\n  echo \"Glslang Version: 11:0.0.none\"\nfi\nexit 0\n";
  writeFile(exe, script, true);
  const auto lines = [&] {
    QFile f{asked};
    return f.open(QIODevice::ReadOnly) ? f.readAll().count('\n') : qsizetype(0);
  };

  const QString cache = root.filePath("cache");
  const auto compiler = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", exe}}), cache);
  REQUIRE(bool(compiler));
  CHECK(compiler.version == QStringLiteral("11:0.0.none"));
  CHECK(lines() == 1);

  // Located again, for the next shader: the same answer, and the executable
  // was not run for it.
  const auto again = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", exe}}), cache);
  REQUIRE(bool(again));
  CHECK(again.version == compiler.version);
  CHECK(again.executable == compiler.executable);
  CHECK(lines() == 1);

  // The process ran, exited with 0 and left no module: an error that says
  // so, and no temporary file left in the cache.
  const auto p = parse(minimalShader);
  auto stage = request(p, 0, QString{});
  const auto res = compiler.compile(stage);
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("glslang produced no SPIR-V module"));
  CHECK(QDir{cache}.entryList(QDir::Files).isEmpty());

  // Another file at that path is asked again.
  writeFile(exe, script + "# another build\n", true);
  const auto replaced = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", exe}}), cache);
  REQUIRE(bool(replaced));
  CHECK(lines() == 2);
}

TEST_CASE("RT shaders: a compilation that is cancelled does not wait for the compiler", "[rt][shaders]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir root{tmp.path()};
  // A compiler that hangs.
  const QString exe = root.filePath("glslang");
  writeFile(
      exe,
      "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n"
      "  echo \"Glslang Version: 11:0.0.hangs\"\n  exit 0\nfi\nexec sleep 20\n",
      true);
  const auto glslang = env({{"SCORE_GLSLANG", exe}, {"PATH", qEnvironmentVariable("PATH")}});
  const QString cache = root.filePath("cache");

  const auto p = parse(minimalShader);
  const std::vector<RtStageRequest> stages{request(p, 0, {}), request(p, 1, {})};
  std::atomic_bool cancel{false};
  std::thread canceller{[&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    cancel = true;
  }};
  const auto start = std::chrono::steady_clock::now();
  // One at a time: the second one is not started at all.
  const auto results = rtAcquireSpirvAll(stages, 1, glslang, cache, &cancel);
  const auto took = std::chrono::steady_clock::now() - start;
  canceller.join();

  CHECK(took < std::chrono::seconds(10));
  REQUIRE(results.size() == 2);
  for(const auto& res : results)
  {
    CHECK_FALSE(bool(res));
    CHECK_THAT(res.error, ContainsSubstring("cancelled"));
  }
  CHECK(QDir{cache}.entryList(QDir::Files).isEmpty());
}
#endif

TEST_CASE("RT shaders: the cache keeps the modules used last", "[rt][shaders]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir dir{tmp.path()};
  const auto add = [&](const QString& name, int daysAgo) {
    writeFile(dir.filePath(name), QByteArray(1000, 'x'));
    QFile f{dir.filePath(name)};
    REQUIRE(f.open(QIODevice::ReadWrite | QIODevice::ExistingOnly));
    REQUIRE(f.setFileTime(
        QDateTime::currentDateTime().addDays(-daysAgo), QFileDevice::FileModificationTime));
  };
  const auto entry = [](char c) { return QString(40, QLatin1Char(c)) + ".spv"; };
  add(entry('a'), 3);
  add(entry('b'), 9);
  add(entry('c'), 1);
  add(entry('d'), 5);
  // Older than all of them, and not modules of the cache.
  const QStringList others{
      "notes.txt", "shader.rt.raygen.spv", QString(40, 'e') + ".123.0.tmp.spv",
      QString(40, 'g') + ".spv", QString(39, 'a') + ".spv", QString(40, 'A') + ".spv"};
  for(const auto& name : others)
    add(name, 100);
  REQUIRE(dir.mkdir(QString(40, 'f') + ".spv"));

  // They fit: nothing is deleted.
  CHECK(rtPruneSpirvCache(tmp.path(), 4000) == 0);
  CHECK(dir.entryList(QDir::Files).size() == 4 + others.size());

  CHECK(rtPruneSpirvCache(tmp.path(), 2500) == 2);
  CHECK(QFile::exists(dir.filePath(entry('a'))));
  CHECK_FALSE(QFile::exists(dir.filePath(entry('b'))));
  CHECK(QFile::exists(dir.filePath(entry('c'))));
  CHECK_FALSE(QFile::exists(dir.filePath(entry('d'))));

  CHECK(rtPruneSpirvCache(tmp.path(), 0) == 2);
  for(const auto& name : others)
  {
    INFO(name.toStdString());
    CHECK(QFile::exists(dir.filePath(name)));
  }
  CHECK(QFileInfo{dir.filePath(QString(40, 'f') + ".spv")}.isDir());

  CHECK(rtPruneSpirvCache(dir.filePath("not there"), 0) == 0);
  CHECK(rtPruneSpirvCache({}, 0) == 0);
}

TEST_CASE("RT shaders: precompiled modules, current and stale", "[rt][shaders]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString file = QDir{tmp.path()}.filePath("my shader.rt");
  const auto p = parse(minimalShader);
  REQUIRE(p.glsl.size() == 2);
  const auto rgen = request(p, 0, file);
  const auto miss = request(p, 1, file);
  CHECK(rgen.targetEnv == "vulkan1.3");
  const RtShaderCompiler noCompiler;

  // Nothing there.
  auto res = rtLoadPrecompiled(rgen);
  CHECK_FALSE(bool(res));
  CHECK_FALSE(res.stale);
  CHECK_THAT(res.error, ContainsSubstring("my shader.rt.raygen.spv"));
  res = rtAcquireSpirv(noCompiler, rgen);
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("no precompiled SPIR-V"));
  CHECK_THAT(res.error, ContainsSubstring("no glslang executable"));

  // Written, then found.
  QString error;
  REQUIRE(rtWritePrecompiled(rgen, fakeSpirv(11), &error));
  REQUIRE(rtWritePrecompiled(miss, fakeSpirv(22), &error));
  CHECK(QFileInfo::exists(file + ".raygen.spv"));
  CHECK(QFileInfo::exists(file + ".miss.sky.spv"));
  const std::string keys = slurp(QString{file + ".spvkeys"}.toStdString());
  CHECK(keys == "raygen " + rtStageKey(rgen.glsl) + "\nmiss.sky " + rtStageKey(miss.glsl) + "\n");

  res = rtLoadPrecompiled(rgen);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Precompiled);
  CHECK(res.spirv == fakeSpirv(11));
  res = rtAcquireSpirv(noCompiler, miss);
  REQUIRE(bool(res));
  CHECK(res.spirv == fakeSpirv(22));

  // The author edits the miss stage: its module is stale, the other is not.
  std::string edited = minimalShader;
  edited.replace(edited.find("vec3(1.0)"), 9, "vec3(0.5)");
  const auto p2 = parse(edited);
  res = rtLoadPrecompiled(request(p2, 1, file));
  CHECK_FALSE(bool(res));
  CHECK(res.stale);
  CHECK(res.spirv.empty());
  CHECK_THAT(res.error, ContainsSubstring("stale"));
  CHECK(bool(rtLoadPrecompiled(request(p2, 0, file))));
  res = rtAcquireSpirv(noCompiler, request(p2, 1, file));
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("stale"));

  // Written again for the edited stage: one line replaced, none added.
  REQUIRE(rtWritePrecompiled(request(p2, 1, file), fakeSpirv(33), &error));
  CHECK(
      slurp(QString{file + ".spvkeys"}.toStdString())
      == "raygen " + rtStageKey(rgen.glsl) + "\nmiss.sky " + rtStageKey(p2.glsl[1]) + "\n");
  CHECK(rtLoadPrecompiled(request(p2, 1, file)).spirv == fakeSpirv(33));
  CHECK(rtLoadPrecompiled(miss).stale);

  // Something that is not SPIR-V, with a current key.
  REQUIRE(rtWritePrecompiled(rgen, fakeSpirv(11), &error));
  writeFile(file + ".raygen.spv", "not a module!");
  res = rtLoadPrecompiled(rgen);
  CHECK_FALSE(bool(res));
  CHECK_FALSE(res.stale);
  CHECK_THAT(res.error, ContainsSubstring("not a SPIR-V module"));
  CHECK_THAT(res.error, ContainsSubstring("whole number of words"));
  // A module cut short in the middle of an instruction.
  {
    auto cut = fakeSpirv(11);
    cut.push_back((4u << 16) | 14u); // four words announced
    cut.push_back(0);                // two present
    writeFile(
        file + ".raygen.spv",
        QByteArray{reinterpret_cast<const char*>(cut.data()), qsizetype(cut.size() * 4)});
  }
  res = rtLoadPrecompiled(rgen);
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("not a SPIR-V module"));
  CHECK_THAT(res.error, ContainsSubstring("runs past its end"));
  REQUIRE(rtWritePrecompiled(rgen, fakeSpirv(11), &error));
  CHECK(bool(rtLoadPrecompiled(rgen)));

  // A module without a key (no .spvkeys line, or no file) is not used:
  // nothing says it was compiled from the shader as it is now.
  REQUIRE(rtWritePrecompiled(miss, fakeSpirv(22), &error));
  REQUIRE(bool(rtLoadPrecompiled(miss)));
  writeFile(
      file + ".spvkeys",
      QByteArray{"# only a comment\nraygen "} + rtStageKey(rgen.glsl).c_str() + QByteArray{"\n"});
  res = rtLoadPrecompiled(miss);
  CHECK_FALSE(bool(res));
  CHECK(res.stale);
  CHECK(res.spirv.empty());
  CHECK_THAT(res.error, ContainsSubstring("has no key"));
  CHECK_THAT(res.error, ContainsSubstring("my shader.rt.spvkeys"));
  CHECK(bool(rtLoadPrecompiled(rgen)));
  REQUIRE(QFile::remove(file + ".spvkeys"));
  res = rtLoadPrecompiled(miss);
  CHECK_FALSE(bool(res));
  CHECK(res.stale);
  res = rtLoadPrecompiled(rgen);
  CHECK_FALSE(bool(res));
  CHECK(res.stale);
  // And without a compiler there is nothing to trace with.
  res = rtAcquireSpirv(noCompiler, miss);
  CHECK_FALSE(bool(res));
  CHECK_THAT(res.error, ContainsSubstring("has no key"));
  REQUIRE(rtWritePrecompiled(rgen, fakeSpirv(11), &error));

  // Nothing to write next to.
  auto nowhere = rgen;
  nowhere.shaderFile.clear();
  CHECK_FALSE(rtWritePrecompiled(nowhere, fakeSpirv(1), &error));
  CHECK_FALSE(rtWritePrecompiled(rgen, {}, &error));
  CHECK_FALSE(bool(rtLoadPrecompiled(nowhere)));
}

TEST_CASE("RT shaders: glslang compiles a stage, then the cache answers", "[rt][shaders][glslang]")
{
  RT_REQUIRE_GLSLANG();
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString cache = QDir{tmp.path()}.filePath("cache dir");
  const auto compiler
      = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", QString{RT_TEST_GLSLANG}}}), cache);
  REQUIRE(bool(compiler));
  CHECK(compiler.executable == QFileInfo{QString{RT_TEST_GLSLANG}}.absoluteFilePath());
  // "11:16.6.0"
  CHECK_THAT(compiler.version.toStdString(), ContainsSubstring("."));
  CHECK(compiler.cacheDir == cache);

  const QString file = QDir{tmp.path()}.filePath("my shader.rt");
  const auto p = parse(minimalShader);
  auto rgen = request(p, 0, file);

  auto res = compiler.compile(rgen);
  INFO(res.error);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);
  CHECK(rtSpirvVersion(res.spirv) == 0x00010600u);
  const auto first = res.spirv;

  // Only the module is left in the cache.
  const auto entries = QDir{cache}.entryList(QDir::Files);
  REQUIRE(entries.size() == 1);
  CHECK(entries[0].endsWith(".spv"));
  CHECK(entries[0].size() == 40 + 4);

  // An answer from the cache marks the module as used now.
  {
    QFile f{QDir{cache}.filePath(entries[0])};
    REQUIRE(f.open(QIODevice::ReadWrite | QIODevice::ExistingOnly));
    REQUIRE(f.setFileTime(
        QDateTime::currentDateTime().addDays(-30), QFileDevice::FileModificationTime));
  }
  res = compiler.compile(rgen);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Cache);
  CHECK(res.spirv == first);
  CHECK(
      QFileInfo{QDir{cache}.filePath(entries[0])}.lastModified()
      > QDateTime::currentDateTime().addDays(-1));

  // Another target, other defines, another stage: other compilations.
  auto v14 = rgen;
  v14.targetEnv = "vulkan1.4";
  res = compiler.compile(v14);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);
  CHECK(rtSpirvVersion(res.spirv) == 0x00010600u);

  auto withCaps = rgen;
  withCaps.preamble = isf::raytrace_capability_defines(
      {.invocation_reorder = true, .opacity_micromap = true, .max_recursion_depth = 31});
  res = compiler.compile(withCaps);
  INFO(res.error);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);

  res = compiler.compile(request(p, 1, file));
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);
  CHECK(res.spirv != first);
  CHECK(QDir{cache}.entryList(QDir::Files).size() == 4);

  // A cache entry that is not a module is compiled again.
  writeFile(QDir{cache}.filePath(entries[0]), "garbage");
  res = compiler.compile(rgen);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);
  CHECK(res.spirv == first);

  // No precompiled module: rtAcquireSpirv compiles. With one: it is used.
  res = rtAcquireSpirv(compiler, rgen);
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Cache);
  REQUIRE(rtWritePrecompiled(rgen, fakeSpirv(77)));
  res = rtAcquireSpirv(compiler, rgen);
  CHECK(res.origin == RtSpirvResult::Precompiled);
  CHECK(res.spirv == fakeSpirv(77));
  // A stale one is not: the stage is compiled, and the result says why.
  std::string edited = minimalShader;
  edited.replace(edited.find("vec3(0.0)"), 9, "vec3(0.25)");
  const auto p2 = parse(edited);
  res = rtAcquireSpirv(compiler, request(p2, 0, file));
  REQUIRE(bool(res));
  CHECK(res.origin == RtSpirvResult::Compiled);
  CHECK(res.stale);
}

TEST_CASE("RT shaders: the stages of a shader are compiled at the same time", "[rt][shaders][glslang]")
{
  RT_REQUIRE_GLSLANG();
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const auto glslang = env({{"SCORE_GLSLANG", QString{RT_TEST_GLSLANG}}});
  const QString file = QDir{tmp.path()}.filePath("many.rt");

  // Eight stages, two of them the same text: what one glslang process each,
  // all at once, must not mix up.
  const std::string src = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "m0", "m1", "m2" ],
  "HIT_GROUPS": [ { "NAME": "a", "CLOSEST_HIT": "c0" }, { "NAME": "b", "CLOSEST_HIT": "c1" },
                  { "NAME": "c", "CLOSEST_HIT": "c2" }, { "NAME": "d", "CLOSEST_HIT": "c3" } ]
}*/
#pragma stage raygen
void main() { prd = vec3(0.0); }
#pragma stage miss m0
void main() { prd = vec3(0.1); }
#pragma stage miss m1
void main() { prd = vec3(0.2); }
#pragma stage miss m2
void main() { prd = vec3(0.2); }
#pragma stage closest_hit c0
void main() { prd = vec3(0.3); }
#pragma stage closest_hit c1
void main() { prd = vec3(0.4); }
#pragma stage closest_hit c2
void main() { prd = vec3(0.5); }
#pragma stage closest_hit c3
void main() { prd = vec3(0.6); }
)_";
  const auto p = parse(src);
  REQUIRE(p.glsl.size() == 8);
  std::vector<RtStageRequest> stages;
  for(std::size_t i = 0; i < p.glsl.size(); i++)
    stages.push_back(request(p, i, file));

  // One at a time, in a cache of its own: the reference.
  const QString cacheA = QDir{tmp.path()}.filePath("one-by-one");
  const auto oneByOne = rtAcquireSpirvAll(stages, 1, glslang, cacheA);
  REQUIRE(oneByOne.size() == 8);
  for(const auto& res : oneByOne)
  {
    INFO(res.error);
    REQUIRE(bool(res));
    CHECK(res.origin == RtSpirvResult::Compiled);
  }

  // All at once, in another cache: the same modules, in the order of the
  // stages.
  const QString cacheB = QDir{tmp.path()}.filePath("at-once");
  const auto atOnce = rtAcquireSpirvAll(stages, 8, glslang, cacheB);
  REQUIRE(atOnce.size() == 8);
  for(std::size_t i = 0; i < 8; i++)
  {
    INFO("stage " << i << ": " << atOnce[i].error);
    REQUIRE(bool(atOnce[i]));
    CHECK(atOnce[i].origin == RtSpirvResult::Compiled);
    CHECK(atOnce[i].spirv == oneByOne[i].spirv);
  }
  // Two different stages are two different modules (the control: an answer
  // that gave every stage the same module would pass the comparison above
  // only if the reference were wrong too).
  CHECK(atOnce[4].spirv != atOnce[5].spirv);
  // Nothing of the compilations is left but the modules.
  for(const QString& cache : {cacheA, cacheB})
  {
    // (Seven when the two stages with the same text are one cache entry.)
    const auto left = QDir{cache}.entryList(QDir::Files);
    CHECK(left.size() >= 7);
    CHECK(left.size() <= 8);
    for(const auto& name : left)
      CHECK(name.endsWith(".spv"));
    for(const auto& name : left)
      CHECK_FALSE(name.contains(".tmp."));
  }

  // Again: the cache answers, nothing is compiled.
  const auto again = rtAcquireSpirvAll(stages, 8, glslang, cacheB);
  for(std::size_t i = 0; i < 8; i++)
  {
    CHECK(again[i].origin == RtSpirvResult::Cache);
    CHECK(again[i].spirv == atOnce[i].spirv);
  }

#if defined(__linux__)
  // No thread to be had (the user's limit of processes is reached): the
  // calling thread does the work, and nothing is thrown at the caller.
  {
    rlimit before{};
    REQUIRE(getrlimit(RLIMIT_NPROC, &before) == 0);
    rlimit none = before;
    none.rlim_cur = 1;
    REQUIRE(setrlimit(RLIMIT_NPROC, &none) == 0);
    bool starved = false;
    try
    {
      std::thread probe{[] {}};
      probe.join();
    }
    catch(const std::system_error&)
    {
      starved = true;
    }
    std::vector<RtSpirvResult> alone;
    bool threw = false;
    if(starved)
    {
      try
      {
        alone = rtAcquireSpirvAll(stages, 8, glslang, cacheB);
      }
      catch(const std::exception&)
      {
        threw = true;
      }
    }
    REQUIRE(setrlimit(RLIMIT_NPROC, &before) == 0);
    if(!starved)
    {
      // A privileged user is not bound by the limit.
      WARN("threads that cannot be created: not checked, this user always gets one");
    }
    else
    {
      CHECK_FALSE(threw);
      REQUIRE(alone.size() == 8);
      for(std::size_t i = 0; i < 8; i++)
      {
        INFO("stage " << i << ": " << alone[i].error);
        CHECK(alone[i].origin == RtSpirvResult::Cache);
        CHECK(alone[i].spirv == atOnce[i].spirv);
      }
    }
  }
#endif

  // A stage with a precompiled module is not compiled; one that does not
  // compile says so, and the others are not affected.
  REQUIRE(rtWritePrecompiled(stages[0], fakeSpirv(11)));
  auto broken = stages;
  broken[3].glsl += "\nthis is not GLSL\n";
  const auto mixed
      = rtAcquireSpirvAll(broken, 8, glslang, QDir{tmp.path()}.filePath("mixed"));
  REQUIRE(mixed.size() == 8);
  CHECK(mixed[0].origin == RtSpirvResult::Precompiled);
  CHECK(mixed[0].spirv == fakeSpirv(11));
  CHECK_FALSE(bool(mixed[3]));
  CHECK_FALSE(mixed[3].error.empty());
  for(std::size_t i : {1u, 2u, 4u, 5u, 6u, 7u})
  {
    REQUIRE(bool(mixed[i]));
    CHECK(mixed[i].spirv == oneByOne[i].spirv);
  }

  // Without a compiler: the precompiled stage, and an error for the others.
  const auto none = rtAcquireSpirvAll(
      stages, 8, env({{"SCORE_GLSLANG", QString{}}, {"VULKAN_SDK", QString{}}, {"PATH", QString{}}}),
      QDir{tmp.path()}.filePath("none"));
  REQUIRE(none.size() == 8);
  CHECK(none[0].origin == RtSpirvResult::Precompiled);
  CHECK_FALSE(bool(none[1]));
  CHECK_THAT(none[1].error, ContainsSubstring("no glslang executable"));
  CHECK_FALSE(none[0].noCompiler);
  CHECK(none[1].noCompiler);
  CHECK_FALSE(mixed[3].noCompiler);
}

TEST_CASE("RT shaders: compile errors name the author's file and line", "[rt][shaders][glslang]")
{
  RT_REQUIRE_GLSLANG();
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString cache = QDir{tmp.path()}.filePath("cache");
  const auto compiler
      = RtShaderCompiler::locate(env({{"SCORE_GLSLANG", QString{RT_TEST_GLSLANG}}}), cache);
  REQUIRE(bool(compiler));
  const QString file = QDir{tmp.path()}.filePath("dir with space/broken shader.rt");

  // The errors are on line 10 (raygen) and line 14 (miss) of this source,
  // and in an included file.
  const std::string src = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky", "inc" ]
}*/
vec3 shared_code() { return vec3(1.0); }
#pragma stage raygen
void main()
{
  prd = undeclared_in_raygen;
}
#pragma stage miss sky
void main() {
  prd = undeclared_in_miss;
}
#pragma stage miss inc
#line 1 "lib/included part.glsl"
void main() {
  prd = undeclared_in_include;
}
)_";
  const auto p = parse(src);
  REQUIRE(p.glsl.size() == 3);

  auto res = compiler.compile(request(p, 0, file));
  CHECK_FALSE(bool(res));
  INFO(res.error);
  CHECK_THAT(
      res.error,
      ContainsSubstring(
          file.toStdString() + ":10: error: 'undeclared_in_raygen' : undeclared identifier"));
  REQUIRE_FALSE(res.messages.empty());
  CHECK(res.messages[0].file == file.toStdString());
  CHECK(res.messages[0].line == 10);
  CHECK_FALSE(res.messages[0].generated);

  res = compiler.compile(request(p, 1, file));
  CHECK_FALSE(bool(res));
  INFO(res.error);
  CHECK_THAT(
      res.error, ContainsSubstring(file.toStdString() + ":14: error: 'undeclared_in_miss'"));

  res = compiler.compile(request(p, 2, file));
  CHECK_FALSE(bool(res));
  INFO(res.error);
  CHECK_THAT(
      res.error,
      ContainsSubstring("lib/included part.glsl:2: error: 'undeclared_in_include'"));

  // Nothing of the failed compilations stays in the cache, and the file
  // handed to the compiler is not named.
  CHECK(QDir{cache}.entryList(QDir::Files).isEmpty());
  CHECK(res.error.find(cache.toStdString()) == std::string::npos);

  // An error in the generated part: a payload whose TYPE does not exist is
  // declared on the stage's #pragma line, which is the author's.
  const std::string badType = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "Missing" } ],
  "MISS": [ "sky" ]
}*/
#pragma stage raygen
void main() {}
#pragma stage miss sky
void main() {}
)_";
  const auto p2 = parse(badType);
  res = compiler.compile(request(p2, 0, file));
  CHECK_FALSE(bool(res));
  INFO(res.error);
  CHECK_THAT(res.error, ContainsSubstring(file.toStdString() + ":6: error: "));

  // Without an author file, the author's lines are told from generated code
  // all the same.
  auto anonymous = request(p, 0, QString{});
  res = compiler.compile(anonymous);
  CHECK_FALSE(bool(res));
  INFO(res.error);
  CHECK_THAT(res.error, ContainsSubstring("shader:10: error: 'undeclared_in_raygen'"));
  CHECK_THAT(res.error, !ContainsSubstring("generated code"));
}

TEST_CASE("RT shaders: the fixtures' precompiled modules are current", "[rt][shaders]")
{
  // Every .rt file of tests/gfx/raytrace/ is traced by a GPU test
  // (rt-slice.rt by test_gfx_ray_trace_slice, the rtn-*.rt ones by the
  // test_gfx_raytrace_node_* tests) from the modules committed next to it.
  // After a change of a fixture, or of the code libisf generates, they are
  // stale; run this test once with SCORE_RT_WRITE_PRECOMPILED=1 (and a
  // glslang) to write them again.
  std::vector<std::filesystem::path> files;
  for(const auto& e : std::filesystem::directory_iterator{GFX_TEST_RAYTRACE_DIR})
    if(e.is_regular_file() && e.path().extension() == ".rt")
      files.push_back(e.path());
  std::sort(files.begin(), files.end());
  REQUIRE(files.size() >= 6);

  for(const auto& file : files)
  {
    INFO(file.filename().string());
    const auto p = parse(slurp(file));
    REQUIRE(p.glsl.size() == p.rt.stages.size());
    REQUIRE(!p.rt.stages.empty());
    if(file.filename() == "rt-slice.rt")
      REQUIRE(p.rt.stages.size() == 11);

    if(qEnvironmentVariableIntValue("SCORE_RT_WRITE_PRECOMPILED") > 0)
    {
      RT_REQUIRE_GLSLANG();
      QTemporaryDir tmp;
      REQUIRE(tmp.isValid());
      const auto compiler = RtShaderCompiler::locate(
          env({{"SCORE_GLSLANG", QString{RT_TEST_GLSLANG}}}), tmp.path());
      REQUIRE(bool(compiler));
      for(std::size_t i = 0; i < p.glsl.size(); i++)
      {
        // No capability define, Vulkan 1.3: what a precompiled module is.
        const auto req = request(p, i, QString::fromStdString(file.string()));
        // A module whose key is current is left as it is: a rewrite would
        // only change the bytes a newer compiler produces.
        if(const auto current = rtLoadPrecompiled(req); current && !current.stale)
          continue;
        const auto res = compiler.compile(req);
        INFO(res.error);
        REQUIRE(bool(res));
        QString error;
        REQUIRE(rtWritePrecompiled(req, res.spirv, &error));
      }
    }

    for(std::size_t i = 0; i < p.glsl.size(); i++)
    {
      const auto req = request(p, i, QString::fromStdString(file.string()));
      INFO(rtStageFileTag(req.kind, req.name));
      const auto res = rtLoadPrecompiled(req);
      INFO(res.error);
      CHECK_FALSE(res.stale);
      REQUIRE(bool(res));
      CHECK(rtSpirvVersion(res.spirv) == 0x00010600u);
    }
  }
}

#else

TEST_CASE("RT shaders: not built", "[rt]")
{
  SKIP("built without SCORE_HAS_VULKAN_RAYTRACING (Vulkan headers older than 1.4.304)");
}

#endif
