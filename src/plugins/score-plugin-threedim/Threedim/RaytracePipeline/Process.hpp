#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/Script/ScriptProcess.hpp>

#include <Gfx/CommandFactory.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Library/LibraryInterface.hpp>

#include <score/command/PropertyCommand.hpp>

#include <Threedim/RaytracePipeline/Metadata.hpp>

#include <isf.hpp>

#include <optional>
namespace Gfx
{
struct ISFHelpers;
};
namespace Gfx::RaytracePipeline
{
//! Hosts a RAW_RAYTRACE_PIPELINE shader: one source file holding the JSON
//! header, the code common to every stage, and one `#pragma stage` section per
//! shader stage. The geometry to trace comes in on the first inlet; the other
//! ports are the shader's INPUTS and OUTPUTS.
//!
//! The program travels as a ShaderSource whose `fragment` member is that
//! source and whose `vertex` member is empty: the program cache and the
//! executor carry that pair. The editor edits the one source.
class Model final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Gfx::RaytracePipeline::Model)
  W_OBJECT(Model)
  friend struct Gfx::ISFHelpers;
  using Process::ProcessModel::m_inlets;
  using Process::ProcessModel::m_outlets;

public:
  Model(
      const TimeVal& duration, const QString& init, const Id<Process::ProcessModel>& id,
      QObject* parent);

  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
    init();
  }

  ~Model() override;

  //! Whether @p txt can replace the source: it parses, and its stages
  //! compile where they can be compiled. What is wrong, and what the parser
  //! warns about, goes to errorMessage.
  bool validate(const QString& txt) const noexcept;

  //! The two halves of validate(), for the editor, which compiles the stages
  //! (compileRaytraceStages) elsewhere in between.
  //! The program @p txt is; nothing, and an errorMessage, if it does not parse.
  std::optional<ProcessedProgram> parseSource(const QString& txt) const noexcept;
  //! Sends what @p report says of @p program to errorMessage. Whether the
  //! program can replace the source.
  bool reportCompilation(
      const ProcessedProgram& program,
      const RaytraceCompileReport& report) const noexcept;

  const QString& source() const noexcept { return m_program.fragment; }
  const QString& shaderFile() const noexcept { return m_shaderFile; }

  [[nodiscard]] Process::ScriptChangeResult setSource(QString f);
  void sourceChanged(const QString& f) W_SIGNAL(sourceChanged, f);
  PROPERTY(QString, source READ source WRITE setSource NOTIFY sourceChanged)

  const ShaderSource& program() const noexcept { return m_program; }
  [[nodiscard]] Process::ScriptChangeResult setProgram(ShaderSource f);
  void programChanged() W_SIGNAL(programChanged);

  const ProcessedProgram& processedProgram() const noexcept
  {
    return m_processedProgram;
  }

  void errorMessage(int line, const QString& err) const
      W_SIGNAL(errorMessage, line, err);

  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

private:
  void init();
  void addCameraInlet();
  QString prettyName() const noexcept override;
  ShaderSource m_program;
  ProcessedProgram m_processedProgram;
  //! The file the shader was created from, empty for one typed in the editor.
  //! Includes resolve from its folder, also once the source was edited.
  //! Precompiled SPIR-V is looked up next to it for as long as the source is
  //! the file's text (the processed program then has it as its `file`).
  QString m_shaderFile;
};

struct ProcessFactory final : Process::ProcessFactory_T<Gfx::RaytracePipeline::Model>
{
public:
  Process::Descriptor descriptor(QString) const noexcept override;
};
}

#include <Scenario/Commands/ScriptEditCommand.hpp>

namespace Gfx
{
class ChangeRaytracePipelineShader
    : public Scenario::EditScript<
          RaytracePipeline::Model, RaytracePipeline::Model::p_source>
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ChangeRaytracePipelineShader, "Edit a script")
public:
  using EditScript::EditScript;
};
}

namespace score
{
template <>
struct StaticPropertyCommand<Gfx::RaytracePipeline::Model::p_source>
    : Gfx::ChangeRaytracePipelineShader
{
  using ChangeRaytracePipelineShader::ChangeRaytracePipelineShader;
};
}
