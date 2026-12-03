#pragma once
#include <Gfx/Graph/RenderState.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QDebug>
#include <QObject>
#include <QDateTime>
#include <QString>
#include <QtGui/private/qshader_p.h>

#include <isf.hpp>
#include <score_plugin_gfx_export.h>

#include <array>
#include <atomic>
#include <optional>
#include <verdigris>
namespace isf
{
struct descriptor;
}

namespace Gfx
{
struct SCORE_PLUGIN_GFX_EXPORT ShaderSource
{
  using ProgramType = isf::parser::ShaderType;
  ShaderSource() = default;
  ~ShaderSource() = default;
  ShaderSource(const ShaderSource&) = default;
  ShaderSource(ShaderSource&&) = default;

  ShaderSource(const QString& vert, const QString& frag)
      : type{isf::parser::ShaderType::ISF}
      , vertex{vert}
      , fragment{frag}
  {
  }

  ShaderSource(const std::vector<QString>& vec)
  {
    SCORE_ASSERT(vec.size() == 2);
    type = isf::parser::ShaderType::ISF;
    fragment = vec[0];
    vertex = vec[1];
  }
  ShaderSource(ProgramType tp, const QString& vert, const QString& frag)
      : type{tp}
      , vertex{vert}
      , fragment{frag}
  {
  }

  ShaderSource(ProgramType tp, const std::vector<QString>& vec)
  {
    SCORE_ASSERT(vec.size() == 2);
    type = tp;
    fragment = vec[0];
    vertex = vec[1];
  }

  ShaderSource(ProgramType tp, std::vector<QString>&& vec)
  {
    SCORE_ASSERT(vec.size() == 2);
    type = tp;
    fragment = std::move(vec[0]);
    vertex = std::move(vec[1]);
  }

  ShaderSource& operator=(const ShaderSource&) = default;
  ShaderSource& operator=(ShaderSource&&) = default;

  ProgramType type{};
  QString vertex;
  QString fragment;

  struct MemberSpec
  {
    const QString name;
    const QString ShaderSource::*pointer;
    const std::string_view language{};
  };

  static const inline std::array<MemberSpec, 2> specification{
      MemberSpec{QObject::tr("Fragment"), &ShaderSource::fragment, "GLSL"},
      MemberSpec{QObject::tr("Vertex"), &ShaderSource::vertex, "GLSL"},
  };

  friend QDebug& operator<<(QDebug& d, const ShaderSource& sp)
  {
    return (d << sp.vertex << sp.fragment);
  }
  friend bool operator==(const ShaderSource& lhs, const ShaderSource& rhs) noexcept
  {
    // `type` MUST be part of equality: std::hash<ShaderSource> seeds with
    // `type`, so two sources differing only by type hash differently. If ==
    // ignored type they'd be "equal but unequal-hash", breaking the
    // unordered-container invariant for ProgramCache / ProgramCacheKey.
    return lhs.type == rhs.type && lhs.vertex == rhs.vertex
           && lhs.fragment == rhs.fragment;
  }
  friend bool operator!=(const ShaderSource& lhs, const ShaderSource& rhs) noexcept
  {
    return !(lhs == rhs);
  }

  friend bool
  operator==(const std::vector<QString>& lhs, const ShaderSource& rhs) noexcept
  {
    SCORE_ASSERT(lhs.size() == 2);
    return lhs[0] == rhs.*(ShaderSource::specification[0].pointer)
           && lhs[1] == rhs.*(ShaderSource::specification[1].pointer);
  }
  friend bool
  operator!=(const std::vector<QString>& lhs, const ShaderSource& rhs) noexcept
  {
    return !(lhs == rhs);
  }
};

//! Which of the shader families a file on disk belongs to, read from the
//! "MODE" key of its ISF header. `Unknown` is a shader with no such key: an
//! ISF without MODE, a bare GLSL snippet, a hand-written companion vertex
//! shader. Deciding this is what lets several drop handlers share an
//! extension: each one claims its own family and leaves the rest alone.
enum class ShaderFamily
{
  Unknown,
  RawRaster,
  RawRaytrace,
  GeometryFilter,
  Compute,
  VertexShaderArt
};

SCORE_PLUGIN_GFX_EXPORT ShaderFamily shaderFileFamily(const QString& path) noexcept;

//! Path of the vertex shader that goes with @p fsPath -- `foo.vert` or
//! `foo.vs` next to `foo.fs` / `foo.frag` -- or an empty string.
SCORE_PLUGIN_GFX_EXPORT QString vertexShaderSibling(const QString& fsPath) noexcept;

//! Path of the fragment shader @p vsPath is the companion of, or an empty
//! string. A vertex shader that has one is not a standalone process.
SCORE_PLUGIN_GFX_EXPORT QString fragmentShaderSibling(const QString& vsPath) noexcept;

//! Absolute path of the shader a process was created with. Construction data
//! travels as a <PROJECT>: / <LIBRARY>: path so that it survives a project
//! being moved; the model needs the resolved one, like the load path does.
SCORE_PLUGIN_GFX_EXPORT
QString locateShaderPath(const QString& path, const QObject& process) noexcept;

//! The inverse, for what a process saves: the <PROJECT>: / <LIBRARY>: form of
//! an absolute path under the document's folder or the user library, the path
//! as it is anywhere else.
SCORE_PLUGIN_GFX_EXPORT
QString relativizeShaderPath(const QString& path, const QObject& process) noexcept;

SCORE_PLUGIN_GFX_TEST_EXPORT ShaderSource
programFromISFFragmentShaderPath(
    const QString& fsFilename, QByteArray fsData,
    ShaderSource::ProgramType type = ShaderSource::ProgramType::ISF);
SCORE_PLUGIN_GFX_TEST_EXPORT ShaderSource
programFromVSAVertexShaderPath(const QString& vertexFilename, QByteArray vertexData);

// Textual `#include` resolution for a single GLSL buffer. Used by
// callers that want include support without going through the full
// ProgramCache ISF pipeline — compute shaders are the current use case.
// Returns the expanded source and a non-empty error string on failure
// (missing header, include cycle, depth limit, …). The returned
// QByteArray is empty iff the error is non-empty.
SCORE_PLUGIN_GFX_EXPORT
std::pair<QByteArray, QString>
preprocessShaderIncludes(QByteArray source, const QString& originPath = {}) noexcept;

//! Logs, as a warning naming @p process, that its shader could not be used.
//! For the shader processes' setProgram / setScript, which a document load
//! runs: their errorMessage signal only reaches an open script editor.
SCORE_PLUGIN_GFX_EXPORT
void logShaderError(const QObject& process, const QString& error) noexcept;
}

namespace std
{
template <>
struct hash<Gfx::ShaderSource>
{
  std::size_t operator()(const Gfx::ShaderSource& program) const noexcept
  {
    // rapidhash, the primitive that produces content_hash values throughout
    // the gfx pipeline.
    std::size_t seed{(std::size_t)program.type};
    ossia::hash_combine(seed, ossia::hash<QString>{}(program.vertex));
    ossia::hash_combine(seed, ossia::hash<QString>{}(program.fragment));
    return seed;
  }
};
}

namespace Gfx
{
struct ProcessedProgram : ShaderSource
{
  isf::descriptor descriptor;
  //! The file the program was loaded from, when the renderer needs it: a ray
  //! tracing pipeline looks for precompiled SPIR-V next to it.
  QString file;
};

// Cache key. `originDir` is the *canonical directory* the shader was
// loaded from (derived by the cache from the caller-supplied origin
// path). Keying on both means two models loading the same source text
// from different directories don't collide — include resolution against
// each shader's own sibling dir stays correct.
struct ProgramCacheKey
{
  ShaderSource source;
  QString originDir;

  friend bool
  operator==(const ProgramCacheKey& a, const ProgramCacheKey& b) noexcept
  {
    return a.source == b.source && a.originDir == b.originDir;
  }
};
}

namespace std
{
template <>
struct hash<Gfx::ProgramCacheKey>
{
  std::size_t operator()(const Gfx::ProgramCacheKey& k) const noexcept
  {
    std::size_t seed = std::hash<Gfx::ShaderSource>{}(k.source);
    ossia::hash_combine(seed, ossia::hash<QString>{}(k.originDir));
    return seed;
  }
};
}

namespace Gfx
{
//! Gives the varyings a generated ISF stage pair declares without a layout
//! their locations, from 1 in declaration order, the fragment inputs taking
//! the location of the vertex output of the same name.
SCORE_PLUGIN_GFX_EXPORT
void updateToGlsl45(ShaderSource& program);

struct SCORE_PLUGIN_GFX_EXPORT ProgramCache
{
  static ProgramCache& instance() noexcept;

  // `originPath` is the absolute path of the shader file the source was
  // loaded from, used as the base for quoted `#include "..."` resolution
  // and as part of the cache key. Empty when the source is in-memory
  // with no associated file.
  std::pair<std::optional<ProcessedProgram>, QString>
  get(const ShaderSource& program, const QString& originPath = {}) noexcept;

  ossia::hash_map<ProgramCacheKey, ProcessedProgram> programs;
  //! The files each cached program #included, with the modification time
  //! and size they had: a hit whose includes changed on disk is rebuilt
  //! (shader board U52).
  struct IncludedFile
  {
    QString path;
    QDateTime modified;
    qint64 size{};
  };
  ossia::hash_map<ProgramCacheKey, std::vector<IncludedFile>> includes;
  //! Characters of source the entries of `programs` hold, keys included:
  //! what the cache is emptied on (every entry can be made again from its
  //! key), so that a session of edits does not keep every text it went
  //! through.
  qsizetype storedChars{};
};

//! What compiling the stages of a RAW_RAYTRACE_PIPELINE program says, for the
//! script editor. The stages are compiled for a device by the renderer, which
//! can only log; this compiles them the way the precompiled modules are
//! (Vulkan 1.3, no capability define), with the same external glslang.
struct RaytraceCompileReport
{
  //! The compiler's messages for the stages that do not compile, with the
  //! file and line the author wrote. Empty: every stage compiles, or nothing
  //! could be compiled (see `note`).
  QString errors;
  //! Why the stages could not be compiled here; the renderer is then in the
  //! same position and renders nothing. Empty when they were.
  QString note;
};

//! @param program what ProgramCache::get returned for a ray tracing shader.
//! @param cacheDir where compiled modules are kept; empty: the user cache
//! directory the renderer uses.
//! @param cancel when it becomes true, the compilers are killed and the report
//! means nothing.
//! It waits for one compiler process per stage: not for the GUI thread. It
//! reads nothing but its arguments, any thread can call it.
SCORE_PLUGIN_GFX_EXPORT
RaytraceCompileReport compileRaytraceStages(
    const ProcessedProgram& program, const QString& cacheDir = {},
    const std::atomic_bool* cancel = nullptr) noexcept;

}

Q_DECLARE_METATYPE(Gfx::ShaderSource)
W_REGISTER_ARGTYPE(Gfx::ShaderSource)
Q_DECLARE_METATYPE(Gfx::ProcessedProgram)
W_REGISTER_ARGTYPE(Gfx::ProcessedProgram)
