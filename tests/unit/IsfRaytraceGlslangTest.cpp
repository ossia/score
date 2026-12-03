// RAW_RAYTRACE_PIPELINE: the stages libisf generates, through glslang. The
// fixtures in raytrace/ are compiled for Vulkan 1.4 and checked to be SPIR-V
// 1.6, and compile errors are checked to be reported on the line, and in the
// file, the author wrote them in.
//
// The build looks for a glslang that knows the ray tracing stages (>= 16.1:
// the Vulkan SDK's, or one on the PATH) and passes it as RT_TEST_GLSLANG.
// Without one, every case here reports itself as skipped, and ctest reports
// the test as skipped: the cases do not silently disappear.
//
// The last cases are about what the script editor is told when a shader is
// applied (Gfx::compileRaytraceStages): the compiler's errors with the
// author's lines, or why nothing was compiled.
//
// Nothing here touches a GPU.
#include <isf.hpp>

#include <Gfx/ShaderProgram.hpp>

#include <QByteArray>
#include <QDir>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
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
       "(SCORE_TEST_GLSLANG): the generated ray tracing stages are not compiled")
#endif

namespace
{
using Catch::Matchers::ContainsSubstring;
using isf::raytrace_stage_kind;

std::string slurp(const std::filesystem::path& p)
{
  std::ifstream f{p, std::ios::binary};
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::string fixture(const char* name)
{
  return slurp(std::filesystem::path{RT_TEST_FIXTURE_DIR} / name);
}

isf::parser parse(const std::string& source)
{
  return isf::parser{source, isf::parser::ShaderType::RawRaytracePipeline};
}

const char* suffix(raytrace_stage_kind k)
{
  switch(k)
  {
    case raytrace_stage_kind::raygen:
      return "rgen";
    case raytrace_stage_kind::miss:
      return "rmiss";
    case raytrace_stage_kind::closest_hit:
      return "rchit";
    case raytrace_stage_kind::any_hit:
      return "rahit";
    case raytrace_stage_kind::intersection:
      return "rint";
    case raytrace_stage_kind::callable:
      return "rcall";
  }
  return "";
}

struct Compiled
{
  int exitCode{-1};
  std::string log;
  uint32_t spirvVersion{0};
};

// glslang reads the stage from the file suffix.
Compiled compile(
    const std::filesystem::path& dir, const std::string& name, raytrace_stage_kind kind,
    const std::string& glsl, const std::string& preamble)
{
  const auto src = dir / (name + "." + suffix(kind));
  const auto spv = dir / (name + ".spv");
  const auto log = dir / (name + ".log");
  std::ofstream{src, std::ios::binary} << glsl;

  std::string defines;
  static const std::regex re{R"(#define (\w+) (\w+))"};
  for(std::sregex_iterator it{preamble.begin(), preamble.end(), re}, end; it != end; ++it)
    defines += " -D" + (*it)[1].str() + "=" + (*it)[2].str();

  const std::string cmd = std::string{"\""} + RT_TEST_GLSLANG + "\" --target-env vulkan1.4"
                          + defines + " -o \"" + spv.string() + "\" \"" + src.string()
                          + "\" > \"" + log.string() + "\" 2>&1";
  Compiled res;
  res.exitCode = std::system(cmd.c_str());
  res.log = slurp(log);
  if(std::ifstream f{spv, std::ios::binary}; f.good())
  {
    uint32_t words[2]{};
    f.read(reinterpret_cast<char*>(words), sizeof words);
    if(f.gcount() == sizeof words && words[0] == 0x07230203u)
      res.spirvVersion = words[1];
  }
  return res;
}

struct TempDir
{
  std::filesystem::path path;
  TempDir()
  {
    path = std::filesystem::temp_directory_path()
           / ("score-isf-raytrace-" + std::to_string(std::rand()) + "-"
              + std::to_string((uintptr_t)this));
    std::filesystem::create_directories(path);
  }
  ~TempDir()
  {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};
}

TEST_CASE("RT parser: the fixtures compile to SPIR-V 1.6 for Vulkan 1.4", "[isf][rt][glslang]")
{
  RT_REQUIRE_GLSLANG();
  TempDir tmp;
  int compiled = 0;
  for(const char* file :
      {"rt-minimal.rt", "rt-shadow.rt", "rt-procedural.rt", "rt-query-reorder.rt",
       "rt-glsl-types.rt", "rt-scene-geometry.rt", "rt-scene-emitters.rt"})
  {
    auto p = parse(fixture(file));
    const auto rt = p.data().raytrace;
    CHECK(p.data().warnings.empty());

    // Without the optional capabilities, and with all of them.
    const isf::raytrace_capabilities plain{};
    const isf::raytrace_capabilities full{
        .invocation_reorder = true, .opacity_micromap = true, .max_recursion_depth = 31};
    int variant = 0;
    for(const auto& caps : {plain, full})
    {
      for(std::size_t i = 0; i < rt.stages.size(); i++)
      {
        const std::string name = std::string{file} + "." + std::to_string(variant) + "."
                                 + std::to_string(i) + "." + rt.stages[i].name;
        const auto res = compile(
            tmp.path, name, rt.stages[i].kind, p.raytrace_stages()[i],
            isf::raytrace_capability_defines(caps));
        INFO(name << "\n" << res.log);
        CHECK(res.exitCode == 0);
        CHECK(res.spirvVersion == 0x00010600u);
        compiled++;
      }
      variant++;
    }
  }
  // 3 + 6 + 7 + 3 + 5 + 6 + 4 stages, twice. The last two fixtures call
  // every helper "SCENE_GEOMETRY": true and "SCENE_EMITTERS": true generate,
  // in every kind of stage.
  CHECK(compiled == 68);
}

TEST_CASE("RT parser: compile errors are reported on the author's line", "[isf][rt][glslang]")
{
  RT_REQUIRE_GLSLANG();
  TempDir tmp;
  // The error is on line 9 of this source, in the common code, and on line 13,
  // in the miss stage.
  const std::string src = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky" ]
}*/
#pragma stage raygen
void main()
{
  prd = undeclared_in_raygen;
}
#pragma stage miss sky
void main() {
  prd = undeclared_in_miss;
}
)_";
  auto p = parse(src);
  const auto rt = p.data().raytrace;
  REQUIRE(rt.stages.size() == 2);

  const auto rgen = compile(tmp.path, "rgen", rt.stages[0].kind, p.raytrace_stages()[0], {});
  INFO(rgen.log);
  CHECK(rgen.exitCode != 0);
  CHECK_THAT(rgen.log, ContainsSubstring(":9: 'undeclared_in_raygen' : undeclared identifier"));

  const auto miss = compile(tmp.path, "miss", rt.stages[1].kind, p.raytrace_stages()[1], {});
  INFO(miss.log);
  CHECK(miss.exitCode != 0);
  CHECK_THAT(miss.log, ContainsSubstring(":13: 'undeclared_in_miss' : undeclared identifier"));
}

TEST_CASE("RT parser: an unknown payload TYPE is reported on the stage's #pragma line", "[isf][rt][glslang]")
{
  RT_REQUIRE_GLSLANG();
  TempDir tmp;
  const std::string src = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "Missing" } ],
  "MISS": [ "sky" ]
}*/
struct Other { vec3 c; };
#pragma stage raygen
void main() {}
#pragma stage miss sky
void main() {}
)_";
  auto p = parse(src);
  const auto rt = p.data().raytrace;
  REQUIRE(rt.stages.size() == 2);
  const auto rgen = compile(tmp.path, "rgen", rt.stages[0].kind, p.raytrace_stages()[0], {});
  INFO(rgen.log);
  CHECK(rgen.exitCode != 0);
  CHECK_THAT(rgen.log, ContainsSubstring("rgen.rgen:7: "));
  const auto miss = compile(tmp.path, "miss", rt.stages[1].kind, p.raytrace_stages()[1], {});
  INFO(miss.log);
  CHECK(miss.exitCode != 0);
  CHECK_THAT(miss.log, ContainsSubstring("miss.rmiss:9: "));
}

TEST_CASE("RT parser: a stage after an #include from a path with a space compiles", "[isf][rt][glslang]")
{
  RT_REQUIRE_GLSLANG();
  TempDir tmp;
  const std::string src = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky", "broken" ]
}*/
#line 1 "my shaders/common part.glsl"
vec3 included() { return vec3(1.0); }
#line 7 "main file.rt"
#pragma stage raygen
void main() { prd = included(); }
#pragma stage miss sky
void main() { prd = included(); }
#pragma stage miss broken
void main() {
  prd = undeclared_after_include;
}
)_";
  auto p = parse(src);
  const auto rt = p.data().raytrace;
  REQUIRE(rt.stages.size() == 3);
  for(int i = 0; i < 2; i++)
  {
    const auto res = compile(
        tmp.path, "ok" + std::to_string(i), rt.stages[i].kind, p.raytrace_stages()[i], {});
    INFO(res.log);
    CHECK(res.exitCode == 0);
  }
  // The error is on line 13 of "main file.rt".
  const auto res = compile(tmp.path, "broken", rt.stages[2].kind, p.raytrace_stages()[2], {});
  INFO(res.log);
  CHECK(res.exitCode != 0);
  CHECK_THAT(res.log, ContainsSubstring("main file.rt:13: 'undeclared_after_include'"));
}

namespace
{
// What ProgramCache::get returns for a ray tracing shader that has no
// include: its source as written, and the descriptor.
Gfx::ProcessedProgram processed(const std::string& source, const QString& file = {})
{
  const auto type = Gfx::ShaderSource::ProgramType::RawRaytracePipeline;
  return Gfx::ProcessedProgram{
      Gfx::ShaderSource{type, QString{}, QString::fromStdString(source)},
      parse(source).data(), file};
}

// The environment variables the compiler is looked for in, put back when the
// case ends.
struct ScopedEnv
{
  const char* name;
  QByteArray before;
  bool was_set;
  ScopedEnv(const char* n, const QByteArray& value)
      : name{n}
      , before{qgetenv(n)}
      , was_set{qEnvironmentVariableIsSet(n)}
  {
    qputenv(name, value);
  }
  ~ScopedEnv()
  {
    if(was_set)
      qputenv(name, before);
    else
      qunsetenv(name);
  }
};

const std::string editedShader = R"_(/*{
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky" ],
  "HIT_GROUPS": [ { "NAME": "surface", "CLOSEST_HIT": "shade" } ]
}*/
#pragma stage raygen
void main() { prd = vec3(0.0); }
#pragma stage miss sky
void main() { prd = vec3(1.0); }
#pragma stage closest_hit shade
void main()
{
  @BODY@
}
)_";

std::string edited(const std::string& body)
{
  std::string s = editedShader;
  s.replace(s.find("@BODY@"), 6, body);
  return s;
}
}

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
TEST_CASE("RT editor: a shader that parses and does not compile is reported with its lines", "[isf][rt][glslang][editor]")
{
  RT_REQUIRE_GLSLANG();
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString cache = QDir{tmp.path()}.filePath("cache");
  ScopedEnv glslang{"SCORE_GLSLANG", QByteArray{RT_TEST_GLSLANG}};

  // Valid GLSL: nothing to say.
  {
    const auto report = Gfx::compileRaytraceStages(processed(edited("prd = BARYCENTRIC;")), cache);
    INFO(report.errors.toStdString());
    INFO(report.note.toStdString());
    CHECK(report.errors.isEmpty());
    CHECK(report.note.isEmpty());
  }
  // The parser accepts this, the compiler does not: the error names the line
  // of the source, line 14, not a line of the generated stage.
  {
    const std::string source = edited("vec3 x = ;");
    REQUIRE_NOTHROW(parse(source));
    const auto report = Gfx::compileRaytraceStages(processed(source), cache);
    INFO(report.errors.toStdString());
    CHECK(report.note.isEmpty());
    REQUIRE_FALSE(report.errors.isEmpty());
    CHECK_THAT(report.errors.toStdString(), ContainsSubstring("shader:14: error:"));
    CHECK_THAT(report.errors.toStdString(), !ContainsSubstring("generated code"));
    // Only the stage that is wrong.
    CHECK_THAT(report.errors.toStdString(), !ContainsSubstring("shader:8:"));
    CHECK_THAT(report.errors.toStdString(), !ContainsSubstring("shader:10:"));
  }
  // An undeclared name in one stage, a type error in another: both reported.
  {
    std::string source = edited("prd = no_such_thing;");
    source.replace(source.find("prd = vec3(1.0);"), 16, "prd = 1.0;");
    const auto report = Gfx::compileRaytraceStages(processed(source), cache);
    INFO(report.errors.toStdString());
    CHECK_THAT(report.errors.toStdString(), ContainsSubstring("shader:14: error:"));
    CHECK_THAT(report.errors.toStdString(), ContainsSubstring("no_such_thing"));
    CHECK_THAT(report.errors.toStdString(), ContainsSubstring("shader:10: error:"));
  }
  // With its file, the errors name the file.
  {
    const QString file = QDir{tmp.path()}.filePath("my shader.rt");
    const auto report
        = Gfx::compileRaytraceStages(processed(edited("vec3 x = ;"), file), cache);
    INFO(report.errors.toStdString());
    CHECK_THAT(
        report.errors.toStdString(), ContainsSubstring(file.toStdString() + ":14: error:"));
  }
}

#if defined(__linux__)
TEST_CASE("RT editor: the stages are compiled when no other thread can be started", "[isf][rt][glslang][editor]")
{
  RT_REQUIRE_GLSLANG();
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString cache = QDir{tmp.path()}.filePath("cache");
  ScopedEnv glslang{"SCORE_GLSLANG", QByteArray{RT_TEST_GLSLANG}};
  const auto program = processed(edited("prd = BARYCENTRIC;"));

  // Compiled once: the compiler's version is known to the process and the
  // three modules are in the cache, so that the second time needs no glslang
  // process, which could not be started either.
  {
    const auto report = Gfx::compileRaytraceStages(program, cache);
    INFO(report.errors.toStdString());
    REQUIRE(report.errors.isEmpty());
    REQUIRE(report.note.isEmpty());
  }

  // No thread to be had (the user's limit of processes is reached): the
  // calling thread does the work.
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
  Gfx::RaytraceCompileReport report;
  if(starved)
    report = Gfx::compileRaytraceStages(program, cache);
  REQUIRE(setrlimit(RLIMIT_NPROC, &before) == 0);
  if(!starved)
  {
    // A privileged user is not bound by the limit.
    SKIP("threads that cannot be created: not checked, this user always gets one");
  }
  INFO(report.errors.toStdString());
  INFO(report.note.toStdString());
  CHECK(report.errors.isEmpty());
  CHECK(report.note.isEmpty());
}
#endif

TEST_CASE("RT editor: without a compiler the shader is accepted, and the editor says what that means", "[isf][rt][editor]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  // Nowhere to find one: not named, no SDK, an empty PATH.
  ScopedEnv glslang{"SCORE_GLSLANG", QByteArray{}};
  ScopedEnv sdk{"VULKAN_SDK", QDir{tmp.path()}.filePath("no sdk").toUtf8()};
  ScopedEnv path{"PATH", tmp.path().toUtf8()};

  const auto report = Gfx::compileRaytraceStages(
      processed(edited("vec3 x = ;")), QDir{tmp.path()}.filePath("cache"));
  CHECK(report.errors.isEmpty());
  CHECK_THAT(report.note.toStdString(), ContainsSubstring("no glslang executable"));
  CHECK_THAT(report.note.toStdString(), ContainsSubstring("renders nothing"));
}
#else
TEST_CASE("RT editor: a build without ray tracing says so", "[isf][rt][editor]")
{
  const auto report = Gfx::compileRaytraceStages(processed(edited("prd = BARYCENTRIC;")));
  CHECK(report.errors.isEmpty());
  CHECK_THAT(report.note.toStdString(), ContainsSubstring("no ray tracing support"));
}
#endif
