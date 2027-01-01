#include "Process.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/PresetHelpers.hpp>

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/ISFProcess.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/TexturePort.hpp>

#include <QFile>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Gfx::RaytracePipeline::Model)
namespace Gfx::RaytracePipeline
{
namespace
{
constexpr auto programType = ShaderSource::ProgramType::RawRaytracePipeline;

// Whether `source` is still the text of the file at `path`: what is next to
// the file (precompiled SPIR-V) was made from that text.
bool sourceIsFile(const QString& path, const QString& source)
{
  if(path.isEmpty())
    return false;
  QFile f{path};
  return f.open(QIODevice::ReadOnly) && QString::fromUtf8(f.readAll()) == source;
}
}

Model::Model(
    const TimeVal& duration, const QString& init, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
{
  metadata().setInstanceName(*this);

  {
    const QString path = locateShaderPath(init, *this);
    if(QFile f{path}; !path.isEmpty() && f.open(QIODevice::ReadOnly))
    {
      m_shaderFile = path;
      (void)setProgram({programType, QString{}, f.readAll()});
      return;
    }
  }
  this->init();
}

Model::~Model() = default;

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
  // (A saved source that does not parse any more leaves no ports: it stays.)
  if(m_inlets.empty() && m_outlets.empty() && m_program.fragment.isEmpty())
  {
    // Primary rays through the camera; the sky where they miss, the
    // barycentric coordinates where they hit.
    const auto defaultSource = QStringLiteral(R"_(/*{
  "DESCRIPTION": "Primary rays: sky on miss, barycentrics on hit.",
  "MODE": "RAW_RAYTRACE_PIPELINE",
  "PAYLOADS": [ { "NAME": "prd", "TYPE": "vec3" } ],
  "MISS": [ "sky" ],
  "HIT_GROUPS": [ { "NAME": "surface", "CLOSEST_HIT": "bary" } ]
}*/

#pragma stage raygen
void main()
{
  // Row 0 of the output is the top of the picture; y of the camera's
  // normalized device coordinates points up.
  vec2 uv = (vec2(gl_LaunchIDEXT.xy) + 0.5) / vec2(gl_LaunchSizeEXT.xy);
  vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
  // Two points of the pixel's line, taken at two depths, give the ray
  // whatever the depth convention of the projection.
  mat4 inv = inverse(VIEWPROJECTION_MATRIX);
  vec4 a = inv * vec4(ndc, 0.25, 1.0);
  vec4 b = inv * vec4(ndc, 0.75, 1.0);
  vec3 pa = a.xyz / a.w;
  vec3 origin = CAMERA_POSITION;
  vec3 dir = normalize(b.xyz / b.w - pa);
  if(dot(dir, pa - origin) < 0.0)
    dir = -dir;

  prd = vec3(0.0);
  traceRayEXT(
      scene_tlas, gl_RayFlagsOpaqueEXT, 0xFF, RAY_TYPE_PRIMARY, RAY_TYPE_COUNT, MISS_SKY,
      origin, 0.001, dir, 1.0e4, PAYLOAD_PRD);
  imageStore(outputImage, ivec2(gl_LaunchIDEXT.xy), vec4(prd, 1.0));
}

#pragma stage miss sky
void main()
{
  prd = mix(vec3(1.0), vec3(0.4, 0.6, 1.0), 0.5 * gl_WorldRayDirectionEXT.y + 0.5);
}

#pragma stage closest_hit bary
void main()
{
  prd = BARYCENTRIC;
}
)_");

    (void)setProgram({programType, QString{}, defaultSource});
  }
}

QString Model::prettyName() const noexcept
{
  return tr("Ray Tracing Pipeline");
}

std::optional<ProcessedProgram> Model::parseSource(const QString& txt) const noexcept
{
  const ShaderSource src{programType, QString{}, txt};
  // With the shader's file, as setProgram() does: an #include next to it is
  // found by both, or an edit of a shader that loads would be refused.
  const auto& [processed, error] = ProgramCache::instance().get(src, m_shaderFile);
  if(!processed || !error.isEmpty())
  {
    this->errorMessage(0, error.isEmpty() ? tr("Unknown error") : error);
    return std::nullopt;
  }

  ProcessedProgram program = *processed;
  if(!sourceIsFile(m_shaderFile, txt))
    program.file.clear();
  return program;
}

bool Model::reportCompilation(
    const ProcessedProgram& program, const RaytraceCompileReport& report) const noexcept
{
  if(!report.errors.isEmpty())
  {
    this->errorMessage(0, report.errors);
    return false;
  }

  // Accepted; what the parser warns about and why nothing was compiled are
  // still worth reading.
  QString notes;
  for(const std::string& w : program.descriptor.warnings)
    notes += tr("Warning: %1\n").arg(QString::fromStdString(w));
  if(!report.note.isEmpty())
    notes += report.note + QLatin1Char('\n');
  if(Gfx::Settings::graphicsApiForCurrentApplication() != score::gfx::Vulkan)
    notes += tr("Ray tracing needs the Vulkan graphics API (Score Settings > Graphics): "
                "with another one, the process renders nothing.");
  if(!notes.isEmpty())
    this->errorMessage(0, notes.trimmed());
  return true;
}

bool Model::validate(const QString& txt) const noexcept
{
  // The parser accepts what is well formed; whether the stages are valid GLSL
  // is the compiler's to say, and the renderer, which compiles them for its
  // device, can only log. They are compiled here first, so that what is
  // wrong shows where the author is.
  const auto program = parseSource(txt);
  return program && reportCompilation(*program, compileRaytraceStages(*program));
}

Process::ScriptChangeResult Model::setSource(QString f)
{
  const bool changed = f != m_program.fragment;
  auto res = setProgram({programType, QString{}, f});
  if(changed)
    sourceChanged(m_program.fragment);
  return res;
}

Process::ScriptChangeResult Model::setProgram(ShaderSource f)
{
  f.type = programType;
  f.vertex.clear();
  m_program = f;
  if(const auto& [processed, error] = ProgramCache::instance().get(f, m_shaderFile);
     bool(processed))
  {
    ossia::flat_map<QString, ossia::value> previous_values;
    for(auto inl : m_inlets)
      if(auto control = qobject_cast<Process::ControlInlet*>(inl))
        previous_values.emplace(control->name(), control->value());

    auto inls = score::clearAndDeleteLater(m_inlets);
    auto outls = score::clearAndDeleteLater(m_outlets);

    m_processedProgram = *processed;
    // The modules next to the file were compiled from the file's text, and
    // one that comes without a key is used as it is: a source that is not
    // that text any more (edited here, or the file changed since the score
    // was saved) does not claim them.
    if(!sourceIsFile(m_shaderFile, m_program.fragment))
      m_processedProgram.file.clear();

    // The geometry the rays are traced against.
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

namespace
{
struct PresetProgram
{
  QString source;
  QString file;
};

//! The shader a preset loads, if it has one
std::optional<PresetProgram>
presetProgram(const rapidjson::Value& obj, const QObject& process)
{
  auto source = Process::presetString(obj, "Source");
  if(!source)
    return {};
  const auto file = Process::presetString(obj, "File");
  return PresetProgram{
      *std::move(source), locateShaderPath(file.value_or(QString{}), process)};
}
}

void Model::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  auto program = presetProgram(doc, *this);
  if(!program)
    return;

  // The same shader keeps its ports: only its controls change
  const bool sourceDiffers = program->source != m_program.fragment;
  const bool changed = sourceDiffers || program->file != m_shaderFile;
  if(changed)
  {
    m_shaderFile = std::move(program->file);
    (void)setProgram({programType, QString{}, std::move(program->source)});
    if(sourceDiffers)
      sourceChanged(m_program.fragment);
  }

  Process::loadPresetControls(doc, *this);

  // The executor makes its node and ports again on programChanged only
  if(changed)
    programChanged();
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  const auto program = presetProgram(readJson(preset.data), *this);
  return program
         && (program->source != m_program.fragment || program->file != m_shaderFile);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();

  JSONReader r;
  {
    r.stream.StartObject();
    r.obj["Source"] = m_program.fragment;
    r.obj["File"] = relativizeShaderPath(m_shaderFile, *this);

    r.stream.Key("Controls");
    Process::saveFixedControls(r, *this);
    r.stream.EndObject();
  }

  p.data = r.toByteArray();
  return p;
}

Process::Descriptor ProcessFactory::descriptor(QString path) const noexcept
{
  return ISFHelpers::descriptorFromISFFile<RaytracePipeline::Model>(path);
}
}
template <>
void DataStreamReader::read(const Gfx::RaytracePipeline::Model& proc)
{
  m_stream << proc.m_program << proc.m_shaderFile;

  readPorts(*this, proc.m_inlets, proc.m_outlets);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::RaytracePipeline::Model& proc)
{
  Gfx::ShaderSource s;
  m_stream >> s >> proc.m_shaderFile;
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.addCameraInlet();

  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::RaytracePipeline::Model& proc)
{
  obj["Source"] = proc.source();
  // As a <PROJECT>: / <LIBRARY>: path where there is one: the score is read
  // on other machines, with other folders.
  obj["File"] = Gfx::relativizeShaderPath(proc.shaderFile(), proc);

  readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(Gfx::RaytracePipeline::Model& proc)
{
  Gfx::ShaderSource s;
  s.fragment = obj["Source"].toString();
  if(auto file = obj.tryGet("File"))
    proc.m_shaderFile = Gfx::locateShaderPath(file->toString(), proc);
  (void)proc.setProgram(s);

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.addCameraInlet();
}
