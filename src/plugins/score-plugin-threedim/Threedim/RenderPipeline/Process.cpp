#include "Process.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/PresetHelpers.hpp>

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/ISFProcess.hpp>
#include <Gfx/TexturePort.hpp>

#include <QDir>
#include <QFileInfo>
#include <QImageReader>

#include <wobjectimpl.h>

#include <optional>

W_OBJECT_IMPL(Gfx::RenderPipeline::Model)
namespace Gfx::RenderPipeline
{

Model::Model(
    const TimeVal& duration, const QString& init, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
{
  metadata().setInstanceName(*this);

  {
    const QString path = locateShaderPath(init, *this);
    if(QFile fs{path}; !path.isEmpty() && fs.open(QIODevice::ReadOnly))
    {
      // No sibling vertex shader: the ISF parser then builds the default one.
      QByteArray vertex;
      if(const QString vsPath = vertexShaderSibling(path); !vsPath.isEmpty())
      {
        if(QFile vs{vsPath}; vs.open(QIODevice::ReadOnly))
          vertex = vs.readAll();
      }

      (void)setProgram(
          {ShaderSource::ProgramType::RawRasterPipeline, vertex, fs.readAll()});
      return;
    }
  }
  this->init();
}

Model::~Model() = default;

void Model::initDefaultPorts() { }

void Model::addCameraInlet()
{
  static constexpr int camera_inlet_id = 1001;
  if(!score::gfx::ISFNode::hasCameraInput(m_processedProgram.descriptor))
    return;
  for(auto* inl : m_inlets)
    if(inl->id().val() == camera_inlet_id)
      return;
  m_inlets.push_back(
      new GeometryInlet{"Camera", Id<Process::Port>(camera_inlet_id), this});
}

void Model::init()
{
  // (Saved shaders that do not parse any more leave no ports: they stay.)
  if(m_inlets.empty() && m_outlets.empty() && m_program.vertex.isEmpty()
     && m_program.fragment.isEmpty())
  {
    const auto defaultVert = QStringLiteral(R"_(
void main()
{
  gl_Position = clipSpaceCorrMatrix * vec4(position, 0.0, 1.0);
  isf_FragNormCoord = vec2((gl_Position.x + 1.0) / 2.0, (gl_Position.y + 1.0) / 2.0);

#if defined(QSHADER_SPIRV) || defined(QSHADER_HLSL) || defined(QSHADER_MSL)
  gl_Position.y = - gl_Position.y;
#endif
}
)_");
    const auto defaultFrag = QStringLiteral(R"_(/*{
    "CREDIT": "jm",
    "ISFVSN": "2",
    "MODE": "RAW_RASTER_PIPELINE",
    "CATEGORIES": [
      "Color Adjustment"
    ],
    "VERTEX_INPUTS": [
     { "LOCATION": 0, "TYPE": "vec2", "NAME": "position" },
     { "LOCATION": 1, "TYPE": "vec2", "NAME": "texcoord" }
    ],
    "VERTEX_OUTPUTS": [
     { "LOCATION": 0, "TYPE": "vec2", "NAME": "isf_FragNormCoord" }
    ],
    "FRAGMENT_INPUTS": [
     { "LOCATION": 0, "TYPE": "vec2", "NAME": "isf_FragNormCoord" }
    ],
    "FRAGMENT_OUTPUTS": [
     { "LOCATION": 0, "TYPE": "vec4", "NAME": "isf_FragColor" }
    ],
    "INPUTS": [
      {
        "NAME": "inputImage",
        "TYPE": "image"
      },
      {
        "NAME": "bright",
        "TYPE": "float",
        "MIN": -1.0,
        "MAX": 1.0,
        "DEFAULT": 0.0
      }
    ]
  }*/


void main()
{
  isf_FragColor = vec4(0, 1, 0, 1);
}
)_");

    (void)setProgram(
        {ShaderSource::ProgramType::RawRasterPipeline, defaultVert, defaultFrag});
  }
}

QString Model::prettyName() const noexcept
{
  return tr("Render Pipeline");
}

bool Model::validate(const std::vector<QString>& txt) const noexcept
{
  ShaderSource src{txt};
  src.type = isf::parser::ShaderType::RawRasterPipeline;
  const auto& [_, error] = ProgramCache::instance().get(src);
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

Process::ScriptChangeResult Model::setProgram(ShaderSource f)
{
  f.type = ProcessedProgram::ProgramType::RawRasterPipeline;
  setVertex(f.vertex);
  setFragment(f.fragment);
  if(const auto& [processed, error] = ProgramCache::instance().get(f); bool(processed))
  {
    ossia::flat_map<QString, ossia::value> previous_values;
    for(auto inl : m_inlets)
      if(auto control = qobject_cast<Process::ControlInlet*>(inl))
        previous_values.emplace(control->name(), control->value());

    auto inls = score::clearAndDeleteLater(m_inlets);
    auto outls = score::clearAndDeleteLater(m_outlets);

    m_processedProgram = *processed;

    qDebug() << (int)f.type << (int)processed->type;
    //    initDefaultPorts();

    m_inlets.push_back(new GeometryInlet{"Geometry In", Id<Process::Port>(1000), this});
    m_outlets.push_back(new TextureOutlet{"Texture Out", Id<Process::Port>(1000), this});

    ISFHelpers::setupISFModelPorts(
        *this, m_processedProgram.descriptor, previous_values);
    addCameraInlet();

    return {.valid = true, .inlets = std::move(inls), .outlets = std::move(outls)};
  }
  else
  {
    Gfx::logShaderError(*this, error);
  }
  return {};
}

//! The shaders a preset loads, if it has them
static std::optional<ShaderSource> presetProgram(const rapidjson::Value& obj)
{
  const auto vert = Process::presetString(obj, "Vertex");
  const auto frag = Process::presetString(obj, "Fragment");
  if(!vert || !frag)
    return {};
  return ShaderSource{ShaderSource::ProgramType::RawRasterPipeline, *vert, *frag};
}

static bool sameShaders(const ShaderSource& a, const ShaderSource& b) noexcept
{
  return a.vertex == b.vertex && a.fragment == b.fragment;
}

void Model::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  // A preset of the controls alone, without their shaders
  if(doc.IsArray())
  {
    Process::loadFixedControls(doc.GetArray(), *this);
    return;
  }
  const auto program = presetProgram(doc);
  if(!program)
    return;

  // The same shaders keep their ports: only the controls change
  const bool changed = !sameShaders(*program, m_program);
  if(changed)
    (void)setProgram(*program);

  Process::loadPresetControls(doc, *this);

  // The executor makes its node and ports again on programChanged only
  if(changed)
    programChanged();
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  const auto program = presetProgram(readJson(preset.data));
  return program && !sameShaders(*program, m_program);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();

  JSONReader r;
  {
    r.stream.StartObject();
    r.obj["Vertex"] = m_program.vertex;
    r.obj["Fragment"] = m_program.fragment;

    r.stream.Key("Controls");
    Process::saveFixedControls(r, *this);
    r.stream.EndObject();
  }

  p.data = r.toByteArray();
  return p;
}

Process::Descriptor ProcessFactory::descriptor(QString path) const noexcept
{
  return ISFHelpers::descriptorFromISFFile<RenderPipeline::Model>(path);
}
}
template <>
void DataStreamReader::read(const Gfx::RenderPipeline::Model& proc)
{
  m_stream << proc.m_program;

  readPorts(*this, proc.m_inlets, proc.m_outlets);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::RenderPipeline::Model& proc)
{
  Gfx::ShaderSource s;
  m_stream >> s;
  s.type = isf::parser::ShaderType::RawRasterPipeline;
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.addCameraInlet();

  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::RenderPipeline::Model& proc)
{
  obj["Vertex"] = proc.vertex();
  obj["Fragment"] = proc.fragment();

  readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(Gfx::RenderPipeline::Model& proc)
{
  Gfx::ShaderSource s;
  s.vertex = obj["Vertex"].toString();
  s.fragment = obj["Fragment"].toString();
  s.type = isf::parser::ShaderType::ISF;
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.addCameraInlet();
}
