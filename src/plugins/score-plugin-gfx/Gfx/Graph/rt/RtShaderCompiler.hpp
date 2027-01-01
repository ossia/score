#pragma once
#include <Gfx/Graph/rt/RayTracingCaps.hpp>

// Only where there is a device to compile for: also keeps QProcess out of the
// platforms that have none.
#if defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <isf.hpp>

#include <score_plugin_gfx_export.h>

#include <QProcessEnvironment>
#include <QString>

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace score::gfx
{
/**
 * Where the SPIR-V of the stages of a RAW_RAYTRACE_PIPELINE shader comes
 * from. QShaderBaker has no ray tracing stage, and nothing here links to a
 * GLSL compiler; there are two sources, tried in this order by
 * rtAcquireSpirv:
 *
 * 1. Precompiled, next to the shader file. For `dir/shader.rt`:
 *
 *      dir/shader.rt.raygen.spv
 *      dir/shader.rt.miss.<name>.spv
 *      dir/shader.rt.closest_hit.<name>.spv
 *      dir/shader.rt.any_hit.<name>.spv
 *      dir/shader.rt.intersection.<name>.spv
 *      dir/shader.rt.callable.<name>.spv
 *      dir/shader.rt.spvkeys
 *
 *    <kind> is the word of the `#pragma stage` line, <name> the stage's name
 *    there. A module is the stage isf::parser generates
 *    (parser::raytrace_stages()), compiled for Vulkan 1.3 (SPIR-V 1.6) with
 *    no capability define, which is what rtWritePrecompiled does.
 *
 *    `.spvkeys` has one line per module, `<kind>[.<name>] <key>`, where the
 *    key (rtStageKey) is a hash of the generated stage. A module whose key
 *    differs from the one of the stage generated now is stale (the shader or
 *    the generator changed since) and is not used. Neither is a module
 *    without a line, or without a `.spvkeys` file: nothing says it is the
 *    module of the shader as it is now, and a module that declares other
 *    resources than the stage generated now is not valid for the pipeline.
 *
 * 2. Compiled by an external glslang (rtFindGlslang: `SCORE_GLSLANG`, then
 *    the one the packages install next to score, `$VULKAN_SDK/bin`, the PATH), with the device's capability defines,
 *    and cached under the user cache directory by a hash of everything that
 *    goes into the compilation. Errors come back with the file and line the
 *    author wrote.
 *
 * Nothing in this file needs a device, or Vulkan headers.
 */

/// The word of `#pragma stage`: raygen, miss, closest_hit, any_hit,
/// intersection, callable.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string_view rtStageKeyword(isf::raytrace_stage_kind kind) noexcept;
/// What glslang's -S takes: rgen, rmiss, rchit, rahit, rint, rcall.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string_view rtGlslangStage(isf::raytrace_stage_kind kind) noexcept;

/// `<kind>` or `<kind>.<name>`: the stage's part of a precompiled file name
/// and its name in `.spvkeys`.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string rtStageFileTag(isf::raytrace_stage_kind kind, std::string_view name);

SCORE_PLUGIN_GFX_TEST_EXPORT
QString rtPrecompiledPath(
    const QString& shaderFile, isf::raytrace_stage_kind kind, std::string_view name);
SCORE_PLUGIN_GFX_TEST_EXPORT
QString rtPrecompiledKeysPath(const QString& shaderFile);

/**
 * The key of a generated stage: 32 hex digits of the SHA-256 of its text,
 * with line endings unified and the file names of `#line` directives left
 * out, so that it is the same on every machine (the include resolver writes
 * absolute paths there).
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string rtStageKey(std::string_view glsl);

/// The glslang `--target-env` for the device: Vulkan 1.3, which gives the
/// SPIR-V 1.6 a newer Vulkan takes too. Empty when the smaller of the
/// instance and device versions, which is the Vulkan the application may
/// use, is below that.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string_view rtTargetEnv(const RayTracingCaps& caps) noexcept;
/// What precompiled modules are compiled for.
inline constexpr std::string_view rtPrecompiledTargetEnv = "vulkan1.3";

/// The `#define NAME VALUE` lines of a preamble
/// (isf::raytrace_capability_defines), as glslang -D arguments want them.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<std::pair<std::string, std::string>> rtPreambleDefines(std::string_view preamble);

/**
 * The generated stage as it is handed to the compiler: every `#line N`
 * without a file name gets @p authorFile as one. After that, the only lines
 * the compiler attributes to the file it was given are the generated ones
 * before the author's code, which is how rtParseCompilerLog tells them
 * apart.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string rtSourceForCompiler(std::string_view glsl, std::string_view authorFile);

struct RtCompilerMessage
{
  bool error{true};  //!< false: a warning
  std::string file;  //!< as the author knows it; empty for generated code
  int line{0};       //!< in `file`; in the generated stage when `generated`
  bool generated{false};
  std::string text;
};

/// The ERROR: / WARNING: lines of a glslang log. A message located in
/// @p compiledFile (the temporary file given to the compiler) is in generated
/// code. The "N compilation errors" summary and "compilation terminated"
/// lines are left out.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<RtCompilerMessage>
rtParseCompilerLog(std::string_view log, std::string_view compiledFile);

/// One line per message: `file:line: error: text`, or
/// `<stage>: error in generated code (line N): text`.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string rtFormatCompilerMessages(
    std::span<const RtCompilerMessage> messages, std::string_view stageTag);

/// The name of a compiled module in the cache: a hash of the compiler's
/// version, the target, the stage kind, the defines and the source.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::string rtCacheKey(
    std::string_view compilerVersion, std::string_view targetEnv,
    isf::raytrace_stage_kind kind,
    std::span<const std::pair<std::string, std::string>> defines, std::string_view source);

/// A SPIR-V module: the magic number, whole words, at least a header.
SCORE_PLUGIN_GFX_TEST_EXPORT bool rtIsSpirv(std::span<const uint32_t> words) noexcept;
/// What is wrong with the structure of @p words as a SPIR-V module, null
/// when nothing is: the header (magic number, a version from 1.0 to 1.6, an
/// id bound within the format's limit, the reserved word) and the
/// instruction stream (every instruction has a length, and the lengths add
/// up to the end of the module). A file that was cut short or is something
/// else does not get to the driver, which does not check what it is given.
/// This is not a validation of the module's content (spirv-val does that).
SCORE_PLUGIN_GFX_TEST_EXPORT const char* rtSpirvProblem(std::span<const uint32_t> words) noexcept;
/// Version word of a module (0x00010600 for 1.6), 0 if it is not one.
SCORE_PLUGIN_GFX_TEST_EXPORT uint32_t rtSpirvVersion(std::span<const uint32_t> words) noexcept;

/// The glslang executable: `SCORE_GLSLANG` when it names an executable file,
/// else `ossia-score-glslang` in @p appDir (the packages that are built with
/// the ossia SDK install it there), else `glslang` or `glslangValidator` in
/// `$VULKAN_SDK/bin`, else on the PATH. Empty when there is none.
/// An empty @p appDir stands for the directory of the running application.
SCORE_PLUGIN_GFX_TEST_EXPORT
QString rtFindGlslang(
    const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment(),
    QString appDir = {});

/// One stage to get SPIR-V for.
struct RtStageRequest
{
  /// The author's file. Empty for a source without one: there is then no
  /// precompiled lookup, and the messages call it `shader`.
  QString shaderFile;
  isf::raytrace_stage_kind kind{};
  std::string name;
  std::string glsl;     //!< parser::raytrace_stages()[i]
  std::string preamble; //!< isf::raytrace_capability_defines(...)
  std::string targetEnv{rtPrecompiledTargetEnv};
};

struct RtSpirvResult
{
  enum Origin
  {
    None,
    Precompiled,
    Cache,
    Compiled
  };
  std::vector<uint32_t> spirv;
  Origin origin{None};
  /// Why there is no module; for a compilation, the formatted messages.
  std::string error;
  std::vector<RtCompilerMessage> messages;
  /// A precompiled module was found and not used because its key differs.
  bool stale{false};
  /// There is no module and no compiler to make one with.
  bool noCompiler{false};

  explicit operator bool() const noexcept { return !spirv.empty(); }
};

/// The precompiled module of a stage, if there is a current one.
SCORE_PLUGIN_GFX_TEST_EXPORT
RtSpirvResult rtLoadPrecompiled(const RtStageRequest& stage);

/// Writes @p spirv as the precompiled module of @p stage and records its key
/// in `.spvkeys`.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool rtWritePrecompiled(
    const RtStageRequest& stage, std::span<const uint32_t> spirv, QString* error = nullptr);

/// An external glslang and its cache.
struct RtShaderCompiler
{
  QString executable; //!< empty: there is none
  QString version;    //!< what `--version` says first, e.g. "11:16.6.0"
  QString cacheDir;

  explicit operator bool() const noexcept { return !executable.isEmpty(); }

  /// @param cacheDir empty: `<user cache directory>/rt-spirv`.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtShaderCompiler locate(
      const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment(),
      QString cacheDir = {});

  /// The cached module of this exact compilation, or a new compilation.
  /// @param cancel when it becomes true, the compiler is killed and there is
  /// no module.
  SCORE_PLUGIN_GFX_TEST_EXPORT RtSpirvResult
  compile(const RtStageRequest& stage, const std::atomic_bool* cancel = nullptr) const;
};

/// What the modules in the user's cache may take on disk, in bytes.
inline constexpr qint64 rtSpirvCacheLimit = qint64(256) << 20;

/**
 * Deletes the modules of a cache directory that were used the longest time
 * ago, until the others take at most @p maxBytes. Only files named as
 * RtShaderCompiler::compile names a module are looked at. One that is used
 * while this runs is kept, and one that is deleted is compiled again the
 * next time it is needed.
 *
 * RtShaderCompiler::locate does this in the background, once per process,
 * for the user's cache directory.
 * @return how many were deleted.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
int rtPruneSpirvCache(const QString& cacheDir, qint64 maxBytes = rtSpirvCacheLimit);

/// Precompiled if current, otherwise compiled; the error says what was tried.
SCORE_PLUGIN_GFX_TEST_EXPORT
RtSpirvResult rtAcquireSpirv(const RtShaderCompiler& compiler, const RtStageRequest& stage);

/**
 * The same for every stage of a shader, in the order of @p stages. The
 * stages that have to be compiled are compiled at the same time, one glslang
 * process each (at most @p maxParallel at once; 0: as many as the machine
 * has threads): a shader with a dozen stages waits for the slowest of them,
 * not for their sum. The compiler is only looked for (@p locate, called at
 * most once) when a stage has no current precompiled module. @p cancel is
 * RtShaderCompiler::compile's; the stages not started yet are not compiled.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<RtSpirvResult> rtAcquireSpirvAll(
    std::span<const RtStageRequest> stages, unsigned maxParallel = 0,
    const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment(),
    QString cacheDir = {}, const std::atomic_bool* cancel = nullptr);
}

#endif
