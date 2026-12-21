#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/Script/ScriptProcess.hpp>

#include <Gfx/CommandFactory.hpp>
#include <Gfx/ShaderSamplerSource.hpp>
#include <Gfx/Filter/Metadata.hpp>
#include <Gfx/ShaderProgram.hpp>

#include <isf.hpp>

#include <score_plugin_gfx_export.h>

#include <array>
namespace Gfx
{
struct ISFHelpers;
};
namespace Gfx::Filter
{

class SCORE_PLUGIN_GFX_EXPORT Model final
    : public Process::ProcessModel
    , public Gfx::ShaderSamplerSource
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Gfx::Filter::Model)
  W_OBJECT(Model)
  friend struct Gfx::ISFHelpers;
  using Process::ProcessModel::m_inlets;
  using Process::ProcessModel::m_outlets;

public:
  const isf::sampler_config*
  shaderSampler(const Gfx::TextureInlet& inlet) const noexcept override;

  Model(const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);
  Model(
      const TimeVal& duration, const QString& init, const Id<Process::ProcessModel>& id,
      QObject* parent);

  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  ~Model() override;

  bool validate(const ShaderSource& txt) const noexcept;

  const QString& vertex() const noexcept { return m_program.vertex; }
  void setVertex(QString f);
  void vertexChanged(const QString& v) W_SIGNAL(vertexChanged, v);
  PROPERTY(QString, vertex READ vertex WRITE setVertex NOTIFY vertexChanged)

  const QString& fragment() const noexcept { return m_program.fragment; }
  void setFragment(QString f);
  void fragmentChanged(const QString& f) W_SIGNAL(fragmentChanged, f);
  PROPERTY(QString, fragment READ fragment WRITE setFragment NOTIFY fragmentChanged)

  const ShaderSource& program() const noexcept { return m_program; }
  [[nodiscard]] Process::ScriptChangeResult setProgram(const ShaderSource& f);
  void programChanged() W_SIGNAL(programChanged);
  PROPERTY(
      Gfx::ShaderSource, program READ program WRITE setProgram NOTIFY programChanged)

  const ProcessedProgram& processedProgram() const noexcept
  {
    return m_processedProgram;
  }

  // Absolute path of the shader file this model was loaded from. Used as
  // the base for quoted #include resolution in ProgramCache::get. Empty
  // when the shader source is in-memory (default preset, pasted text).
  // Mirrors JS::ProcessModel::m_root.
  QString rootPath() const noexcept { return m_scriptPath; }

  void errorMessage(const QString& arg_2) const W_SIGNAL(errorMessage, arg_2);

private:
  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

  ShaderSource m_program;
  ProcessedProgram m_processedProgram;
  QString m_scriptPath;
};

struct ProcessFactory final : Process::ProcessFactory_T<Gfx::Filter::Model>
{
public:
  Process::Descriptor descriptor(QString) const noexcept override;
  bool descriptorIsThreadSafe() const noexcept override { return true; }
};
}

#include <Scenario/Commands/ScriptEditCommand.hpp>

namespace Gfx
{
class ChangeShader : public Scenario::EditScript<Filter::Model, Filter::Model::p_program>
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ChangeShader, "Edit a script")
public:
  using EditScript::EditScript;
};
}

namespace score
{
template <>
struct StaticPropertyCommand<Gfx::Filter::Model::p_program> : Gfx::ChangeShader
{
  using ChangeShader::ChangeShader;
};
}
