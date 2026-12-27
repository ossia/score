#include "Process.hpp"

#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/PresetHelpers.hpp>

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/ShaderCache.hpp>
#include <Gfx/ISFProcess.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/DeleteAll.hpp>
#include <score/tools/File.hpp>
#include <score/tools/FilePath.hpp>

#include <QFileInfo>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Gfx::Filter::Model)

namespace Gfx::Filter
{

const isf::sampler_config*
Model::shaderSampler(const Gfx::TextureInlet& inlet) const noexcept
{
  return Gfx::declaredSampler(m_processedProgram.descriptor, inlet.name());
}
Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
{
  metadata().setInstanceName(*this);
  m_outlets.push_back(new TextureOutlet{"Texture Out", Id<Process::Port>(1), this});

  const auto defaultFrag = QStringLiteral(R"_(/*{
"CREDIT": "ossia score",
"ISFVSN": "2",
"DESCRIPTION": "Colorize",
"CATEGORIES": [ "Color Effect", "Utility" ],
"INPUTS": [
  {
    "NAME": "inputImage",
    "TYPE": "image"
  },
  {
    "NAME": "color",
    "TYPE": "color",
    "DEFAULT": [
      0.8,
      0.4,
      0.2,
      1.
    ]
  }
]
}*/

void main() {
  vec4 srcPixel = IMG_THIS_PIXEL(inputImage);
  gl_FragColor = srcPixel * color;
}
)_");

  (void)setProgram({ShaderSource::ProgramType::ISF, QByteArray{}, defaultFrag});
}

static bool isShaderSource(const QString& init) noexcept
{
  if(init.contains(QLatin1Char('\n')))
    return true;
  const qsizetype comment = init.indexOf(QStringLiteral("/*"));
  if(comment < 0)
    return false;
  for(qsizetype i = comment + 2; i < init.size(); i++)
    if(!init[i].isSpace())
      return init[i] == QLatin1Char('{');
  return false;
}

Model::Model(
    const TimeVal& duration, const QString& init, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
{
  metadata().setInstanceName(*this);
  m_outlets.push_back(new TextureOutlet{"Texture Out", Id<Process::Port>(1), this});

  if(isShaderSource(init))
  {
    (void)setProgram(programFromISFFragmentShaderPath({}, init.toUtf8()));
    return;
  }

  const QString path = locateShaderPath(init, *this);
  if(path.endsWith("fs") || path.endsWith("frag"))
  {
    m_scriptPath = path;
    (void)setProgram(programFromISFFragmentShaderPath(path, {}));
  }
  else if(path.endsWith("vs") || path.endsWith("vert"))
  {
    m_scriptPath = path;
    (void)setProgram(programFromVSAVertexShaderPath(path, {}));
  }
}

Model::~Model() { }

void Model::mapExternalFiles(Process::ExternalFileMap& map)
{
  Process::ProcessModel::mapExternalFiles(map);
  if(!m_scriptPath.isEmpty())
    map.script(m_scriptPath, Process::FileUsage::Origin);
}

bool Model::validate(const ShaderSource& txt) const noexcept
{
  const auto& [_, error] = ProgramCache::instance().get(txt, m_scriptPath);
  if(!error.isEmpty())
  {
    this->errorMessage(error);
    return false;
  }
  return true;
}

void Model::setVertex(QString f)
{
  if(f == m_program.vertex)
    return;
  m_program.vertex = std::move(f);
  m_processedProgram.vertex.clear();

  vertexChanged(m_program.vertex);
}

void Model::setFragment(QString f)
{
  if(f == m_program.fragment)
    return;
  m_program.fragment = std::move(f);
  m_processedProgram.fragment.clear();

  fragmentChanged(m_program.fragment);
}

Process::ScriptChangeResult Model::setProgram(const ShaderSource& f)
{
  setVertex(f.vertex);
  setFragment(f.fragment);
  if(const auto& [processed, error]
     = ProgramCache::instance().get(f, m_scriptPath);
     bool(processed))
  {
    ossia::flat_map<QString, ossia::value> previous_values;
    for(auto inl : m_inlets)
      if(auto control = qobject_cast<Process::ControlInlet*>(inl))
        previous_values.emplace(control->name(), control->value());

    auto inls = score::clearAndDeleteLater(m_inlets);
    m_processedProgram = *processed;

    ISFHelpers::setupISFModelPorts(
        *this, m_processedProgram.descriptor, previous_values);
    return {.valid = true, .inlets = std::move(inls), .outlets = {}};
  }
  else
  {
    logShaderError(*this, error);
  }
  return {};
}

//! The shader a preset loads, if it has one
static std::optional<ShaderSource> presetProgram(const rapidjson::Value& obj)
{
  const auto vert = Process::presetString(obj, "Vertex");
  const auto frag = Process::presetString(obj, "Fragment");
  if(!vert || !frag)
    return {};
  ShaderSource::ProgramType type = ShaderSource::ProgramType::ISF;
  if(auto it = obj.FindMember("Type"); it != obj.MemberEnd() && it->value.IsInt())
    type = (ShaderSource::ProgramType)it->value.GetInt();
  return ShaderSource{type, *vert, *frag};
}

void Model::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  const auto program = presetProgram(doc);
  if(!program)
    return;
  // The same shader keeps its inlets: only its controls change
  const bool changed = *program != m_program;
  if(changed)
    (void)this->setProgram(*program);

  Process::loadPresetControls(doc, *this);

  // The executor only rebuilds its node and ports on programChanged: without
  // it, a preset loaded while playing would leave the old shader running on
  // unregistered inlets.
  if(changed)
    programChanged();
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  const auto program = presetProgram(readJson(preset.data));
  return program && *program != m_program;
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();

  JSONReader r;
  {
    r.stream.StartObject();
    r.obj["Type"] = (int)this->m_program.type;
    r.obj["Fragment"] = this->m_program.fragment;
    r.obj["Vertex"] = this->m_program.vertex;

    r.stream.Key("Controls");
    Process::saveFixedControls(r, *this);
    r.stream.EndObject();
  }

  p.data = r.toByteArray();
  return p;
}

Process::Descriptor ProcessFactory::descriptor(QString path) const noexcept
{
  return ISFHelpers::descriptorFromISFFile<Filter::Model>(path);
}
}

// Exported: Threedim::RenderPipeline saves a ShaderSource too
template <>
SCORE_PLUGIN_GFX_EXPORT void DataStreamReader::read(const Gfx::ShaderSource& p)
{
  m_stream << p.vertex << p.fragment;
}

template <>
SCORE_PLUGIN_GFX_EXPORT void DataStreamWriter::write(Gfx::ShaderSource& p)
{
  m_stream >> p.vertex >> p.fragment;
}

template <>
void DataStreamReader::read(const Gfx::Filter::Model& proc)
{
  // documentContext() SCORE_ASSERTs when the model isn't in a document
  // (e.g. saving a template / copy). Only relativize against the document
  // when there's an actual script path to relativize — mirrors the
  // JSON/load guards. The empty case writes an empty path verbatim.
  QString relativeScriptPath;
  if(!proc.m_scriptPath.isEmpty())
  {
    auto& ctx = score::IDocument::documentContext(proc);
    relativeScriptPath = score::relativizeFilePath(proc.m_scriptPath, ctx);
  }
  m_stream << proc.m_program << relativeScriptPath;

  readPorts(*this, proc.m_inlets, proc.m_outlets);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::Filter::Model& proc)
{
  Gfx::ShaderSource s;
  m_stream >> s >> proc.m_scriptPath;
  if(!proc.m_scriptPath.isEmpty())
  {
    auto& ctx = score::IDocument::documentContext(proc);
    proc.m_scriptPath = score::locateFilePath(proc.m_scriptPath, ctx);
  }
  s.type = isf::parser::ShaderType::ISF;
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);

  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::Filter::Model& proc)
{
  obj["Vertex"] = proc.vertex();
  obj["Fragment"] = proc.fragment();
  if(!proc.m_scriptPath.isEmpty())
  {
    auto& ctx = score::IDocument::documentContext(proc);
    obj["Root"] = score::relativizeFilePath(proc.m_scriptPath, ctx);
  }

  readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(Gfx::Filter::Model& proc)
{
  Gfx::ShaderSource s;
  s.vertex = obj["Vertex"].toString();
  s.fragment = obj["Fragment"].toString();
  s.type = isf::parser::ShaderType::ISF;
  if(auto r = obj.tryGet("Root"))
  {
    proc.m_scriptPath <<= *r;
    if(!proc.m_scriptPath.isEmpty())
    {
      auto& ctx = score::IDocument::documentContext(proc);
      proc.m_scriptPath = score::locateFilePath(proc.m_scriptPath, ctx);
    }
  }
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
}
