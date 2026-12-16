#include "Process.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>

#include <Gfx/TexturePort.hpp>

#include <Process/ExternalFiles.hpp>

#include <score/application/ApplicationComponents.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <Threedim/AssetLoader.hpp>
#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Commands.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <wobjectimpl.h>

#include <algorithm>

W_OBJECT_IMPL(Gfx::SceneEditor::Model)
namespace Gfx::SceneEditor
{
Model::Model(const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
    , m_scene{SceneData::defaultScene()}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model()
{
  // The editor reads this model: it cannot outlive it, not even until a
  // deferred deletion.
  if(auto ui = externalUI)
  {
    externalUI = nullptr;
    delete ui;
  }
}

namespace
{
std::shared_ptr<const ossia::scene_state>
parseWithAssetLoader(std::string_view bytes, std::string_view filename)
{
  bool dispatched = false;
  return Threedim::parseAssetFile(
      halp::text_file_view{.bytes = bytes, .filename = filename}, dispatched);
}
}

void Model::init()
{
  // Asset nodes read the files the Asset Loader reads, with its parsers.
  AssetCache::setParser(&parseWithAssetLoader);
  // The files of a loaded score: on their way before anything asks, and as
  // they are now: another score may have read them before.
  if(auto* doc = score::IDocument::try_documentFromObject(*this))
  {
    m_files.emplace(doc->context());
    for(const auto& n : m_scene.nodes)
      if(n.kind == NodeKind::Asset)
        AssetCache::instance().reloadIfChanged((*m_files)(n.assetPath));
  }
  connect(&AssetCache::instance(), &AssetCache::changed, this, [this] { holdAssets(); });
  holdAssets();
  if(m_outlets.empty())
    m_outlets.push_back(new GeometryOutlet{"Scene", Id<Process::Port>(0), this});
  // A saved score has its inlets already; this only repairs one whose inlets
  // and scene do not go together.
  syncInlets(false);
}

void Model::holdAssets()
{
  if(!m_files)
    return;
  // The new ones before the old ones go: most are the same.
  std::vector<std::shared_ptr<const LoadedAsset>> assets;
  for(const auto& n : m_scene.nodes)
    if(n.kind == NodeKind::Asset)
      if(auto asset = AssetCache::instance().get((*m_files)(n.assetPath)))
        assets.push_back(std::move(asset));
  m_assets = std::move(assets);
}

LiveView::~LiveView() = default;

void Model::setLiveView(LiveView* v)
{
  if(v == m_liveView)
    return;
  m_liveView = v;
  liveViewChanged();
}

Process::Inlet* Model::inputInlet(int32_t node) const noexcept
{
  const auto id = inputInletId(node);
  for(auto* p : m_inlets)
    if(p->id() == id)
      return p;
  return nullptr;
}

void Model::syncInlets(bool removeCables)
{
  Process::Inlets next;
  for(int32_t node : m_scene.inputs())
  {
    const QString name = m_scene.find(node)->name;
    auto* inlet = inputInlet(node);
    if(!inlet)
      inlet = new GeometryInlet{name, inputInletId(node), this};
    else if(inlet->name() != name)
      inlet->setName(name);
    next.push_back(inlet);
  }

  if(std::equal(next.begin(), next.end(), m_inlets.begin(), m_inlets.end()))
    return;

  QObjectList gone;
  for(auto* p : m_inlets)
    if(std::find(next.begin(), next.end(), p) == next.end())
      gone.push_back(p);
  m_inlets = std::move(next);

  // A cable whose end no longer exists is a dangling path in the document.
  // The command that removes an Input node has saved and removed them
  // already (and puts them back when undone), so this finds none then.
  if(removeCables && !gone.empty())
  {
    score::Document* doc{};
    for(QObject* o = this->parent(); o && !doc; o = o->parent())
      doc = qobject_cast<score::Document*>(o);
    if(doc)
      if(auto cables = Dataflow::saveCables(gone, doc->context()); !cables.empty())
        Dataflow::removeCables(cables, doc->context());
  }

  inletsChanged();
  for(auto* p : gone)
    delete p;
}

QString Model::prettyName() const noexcept
{
  return tr("Scene Editor");
}

void Model::mapExternalFiles(Process::ExternalFileMap& map)
{
  Process::ProcessModel::mapExternalFiles(map);

  // The paths are in the scene: those that move are rewritten together, as
  // one edit of it.
  SceneData scene = m_scene;
  for(auto& n : scene.nodes)
  {
    if(n.kind != NodeKind::Asset || n.assetPath.isEmpty())
      continue;
    const QString next = map.map(
        {.path = n.assetPath,
         .kind = score::FileKind::Model3D,
         .usage = Process::FileUsage::Input,
         .directory = false,
         .rewritable = true,
         .owner = map.owner});
    if(!next.isEmpty())
      n.assetPath = next;
  }
  if(scene != m_scene)
    map.addCommand(new SetSceneEditorScene{*this, scene});
}

void Model::loadPreset(const Process::Preset& preset)
{
  if(const auto scene = sceneFromJson(preset.data))
    setScene(*scene);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = metadata().getName();
  p.key.key = concreteKey();
  p.data = sceneToJson(m_scene);
  return p;
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  const auto scene = sceneFromJson(preset.data);
  return scene && scene->inputs() != m_scene.inputs();
}

void Model::setScene(const SceneData& scene)
{
  if(scene == m_scene)
    return;
  m_scene = scene;
  holdAssets();
  syncInlets(true);
  sceneChanged();
}
}

// One node: every field, in a fixed order. A field added later goes at the
// end of the JSON object (read with a default) and bumps nothing: the binary
// form is only used for undo and copy / paste within one run.
template <>
void DataStreamReader::read(const Gfx::SceneEditor::SceneNode& n)
{
  m_stream << n.id << n.parent << n.name << (int32_t)n.kind << n.visible << n.position
           << n.rotation << n.scale << n.color << n.metallic << n.roughness << n.emissive
           << n.emissiveStrength << (int32_t)n.light << n.lightColor << n.intensity
           << n.range << n.innerCone << n.outerCone << n.castShadow << n.fov
           << n.nearPlane << n.farPlane << n.activeCamera << n.assetPath
           << (int32_t)n.decay << n.lightWidth << n.lightHeight << n.lightRadius
           << n.shadowBias << n.shadowNormalBias << n.partPath;
}

template <>
void DataStreamWriter::write(Gfx::SceneEditor::SceneNode& n)
{
  int32_t kind{}, light{}, decay{};
  m_stream >> n.id >> n.parent >> n.name >> kind >> n.visible >> n.position >> n.rotation
      >> n.scale >> n.color >> n.metallic >> n.roughness >> n.emissive
      >> n.emissiveStrength >> light >> n.lightColor >> n.intensity >> n.range
      >> n.innerCone >> n.outerCone >> n.castShadow >> n.fov >> n.nearPlane
      >> n.farPlane >> n.activeCamera >> n.assetPath >> decay >> n.lightWidth
      >> n.lightHeight >> n.lightRadius >> n.shadowBias >> n.shadowNormalBias
      >> n.partPath;
  n.decay = (Gfx::SceneEditor::LightDecay)decay;
  n.kind = (Gfx::SceneEditor::NodeKind)kind;
  n.light = (Gfx::SceneEditor::LightKind)light;
}

template <>
void DataStreamReader::read(const Gfx::SceneEditor::SceneData& s)
{
  m_stream << s.nextId << (int32_t)s.nodes.size();
  for(auto& n : s.nodes)
    readFrom(n);
}

template <>
void DataStreamWriter::write(Gfx::SceneEditor::SceneData& s)
{
  int32_t count{};
  m_stream >> s.nextId >> count;
  s.nodes.clear();
  for(int32_t i = 0; i < count && i < 1000000; i++)
  {
    Gfx::SceneEditor::SceneNode n;
    writeTo(n);
    s.nodes.push_back(std::move(n));
  }
}

namespace
{
QJsonArray toJson(QVector3D v)
{
  return QJsonArray{v.x(), v.y(), v.z()};
}
QJsonArray toJson(QVector4D v)
{
  return QJsonArray{v.x(), v.y(), v.z(), v.w()};
}
QVector3D readVec3(const QJsonValue& v, QVector3D def)
{
  const auto a = v.toArray();
  if(a.size() < 3)
    return def;
  return {(float)a[0].toDouble(), (float)a[1].toDouble(), (float)a[2].toDouble()};
}
QVector4D readVec4(const QJsonValue& v, QVector4D def)
{
  const auto a = v.toArray();
  if(a.size() < 4)
    return def;
  return {(float)a[0].toDouble(), (float)a[1].toDouble(), (float)a[2].toDouble(),
          (float)a[3].toDouble()};
}

}

QByteArray Gfx::SceneEditor::sceneToJson(const SceneData& s)
{
  QJsonArray nodes;
  for(auto& n : s.nodes)
  {
    QJsonObject o;
    o["Id"] = n.id;
    o["Parent"] = n.parent;
    o["Name"] = n.name;
    o["Kind"] = (int)n.kind;
    o["Visible"] = n.visible;
    o["Position"] = toJson(n.position);
    o["Rotation"] = toJson(n.rotation);
    o["Scale"] = toJson(n.scale);
    if(n.isPrimitive())
    {
      o["Color"] = toJson(n.color);
      o["Metallic"] = n.metallic;
      o["Roughness"] = n.roughness;
      o["Emissive"] = toJson(n.emissive);
      o["EmissiveStrength"] = n.emissiveStrength;
    }
    else if(n.kind == NodeKind::Light)
    {
      o["Light"] = (int)n.light;
      o["LightColor"] = toJson(n.lightColor);
      o["Intensity"] = n.intensity;
      o["Range"] = n.range;
      o["InnerCone"] = n.innerCone;
      o["OuterCone"] = n.outerCone;
      o["CastShadow"] = n.castShadow;
      o["Falloff"] = (int)n.decay;
      o["Width"] = n.lightWidth;
      o["Height"] = n.lightHeight;
      o["Radius"] = n.lightRadius;
      o["ShadowBias"] = n.shadowBias;
      o["ShadowNormalBias"] = n.shadowNormalBias;
    }
    else if(n.kind == NodeKind::Camera)
    {
      o["Fov"] = n.fov;
      o["Near"] = n.nearPlane;
      o["Far"] = n.farPlane;
      o["Active"] = n.activeCamera;
    }
    else if(n.kind == NodeKind::Asset)
    {
      o["Asset"] = n.assetPath;
    }
    else if(n.kind == NodeKind::Part)
    {
      o["Part"] = n.partPath;
    }
    nodes.push_back(o);
  }
  QJsonObject root;
  root["NextId"] = s.nextId;
  root["Nodes"] = nodes;
  return QJsonDocument{root}.toJson(QJsonDocument::Compact);
}

std::optional<Gfx::SceneEditor::SceneData>
Gfx::SceneEditor::sceneFromJson(const QByteArray& json)
{
  const QJsonObject root = QJsonDocument::fromJson(json).object();
  if(!root["Nodes"].isArray())
    return std::nullopt;
  SceneData s;
  ossia::hash_set<int32_t> ids;
  int32_t maxId = 0;
  for(const auto& v : root["Nodes"].toArray())
  {
    const auto o = v.toObject();
    SceneNode n;
    n.id = o["Id"].toInt();
    n.parent = o["Parent"].toInt(-1);
    n.name = o["Name"].toString();
    n.kind = (NodeKind)std::clamp(o["Kind"].toInt(), 0, (int)NodeKind::Part);
    n.visible = o["Visible"].toBool(true);
    n.position = readVec3(o["Position"], n.position);
    n.rotation = readVec3(o["Rotation"], n.rotation);
    n.scale = readVec3(o["Scale"], n.scale);
    n.color = readVec4(o["Color"], n.color);
    n.metallic = (float)o["Metallic"].toDouble(n.metallic);
    n.roughness = (float)o["Roughness"].toDouble(n.roughness);
    n.emissive = readVec3(o["Emissive"], n.emissive);
    n.emissiveStrength = (float)o["EmissiveStrength"].toDouble(n.emissiveStrength);
    n.light = (LightKind)std::clamp(o["Light"].toInt((int)n.light), 0, (int)LightKind::Dome);
    n.decay = (LightDecay)std::clamp(o["Falloff"].toInt((int)n.decay), 0, (int)LightDecay::Cubic);
    n.lightWidth = (float)o["Width"].toDouble(n.lightWidth);
    n.lightHeight = (float)o["Height"].toDouble(n.lightHeight);
    n.lightRadius = (float)o["Radius"].toDouble(n.lightRadius);
    n.shadowBias = (float)o["ShadowBias"].toDouble(n.shadowBias);
    n.shadowNormalBias = (float)o["ShadowNormalBias"].toDouble(n.shadowNormalBias);
    n.lightColor = readVec3(o["LightColor"], n.lightColor);
    n.intensity = (float)o["Intensity"].toDouble(n.intensity);
    n.range = (float)o["Range"].toDouble(n.range);
    n.innerCone = (float)o["InnerCone"].toDouble(n.innerCone);
    n.outerCone = (float)o["OuterCone"].toDouble(n.outerCone);
    n.castShadow = o["CastShadow"].toBool(n.castShadow);
    n.fov = (float)o["Fov"].toDouble(n.fov);
    n.nearPlane = (float)o["Near"].toDouble(n.nearPlane);
    n.farPlane = (float)o["Far"].toDouble(n.farPlane);
    n.activeCamera = o["Active"].toBool(false);
    n.assetPath = o["Asset"].toString();
    n.partPath = o["Part"].toString();
    // Ids are what parents and the GPU caches refer to: no duplicates.
    if(n.id <= 0 || !ids.insert(n.id).second)
      continue;
    maxId = std::max(maxId, n.id);
    s.nodes.push_back(std::move(n));
  }
  s.nextId = std::max(root["NextId"].toInt(1), maxId + 1);
  return s;
}

template <>
void DataStreamReader::read(const Gfx::SceneEditor::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);
  readFrom(proc.m_scene);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::SceneEditor::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  writeTo(proc.m_scene);
  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::SceneEditor::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);
  // As text: the JSON writer of score has no direct path for a QJsonObject,
  // and the scene is small.
  obj["Scene"] = Gfx::SceneEditor::sceneToJson(proc.m_scene);
}

template <>
void JSONWriter::write(Gfx::SceneEditor::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  if(auto s = obj.tryGet("Scene"); s && s->isString())
    if(auto scene = Gfx::SceneEditor::sceneFromJson(s->toByteArray()))
      proc.m_scene = std::move(*scene);
}
