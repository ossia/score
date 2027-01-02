#include "LauncherModel.hpp"

#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessMetadata.hpp>
#include <Process/Scene/ScenePatterns.hpp>
#include <Process/Style/Volume.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Track/Copy.hpp>

#include <score/tools/Bind.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::Launcher::Model)

namespace Clips::Launcher
{
namespace
{

ObjectPath pathOf(const Scenario::IntervalModel& interval)
{
  return score::IDocument::path(interval).unsafePath();
}
}

Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::ProcessModel{duration, id, "Launcher", parent}
    , launch{std::make_unique<Process::ValueInlet>("Launch", Id<Process::Port>(0), this)}
    , notes{std::make_unique<Process::MidiInlet>("Notes", Id<Process::Port>(1), this)}
    , m_context{ctx}
{
  metadata().setInstanceName(*this);
  launch->setDescription(
      tr("Launches a clip by its name, by \"lane/scene\", or by the numbers of its lane "
         "and scene, from 0. A scene of -1 stops the lane."));
  notes->setDescription(
      tr("Each note launches a scene, the first one with the first note of the launcher."));
  init();
}

Model::~Model() = default;

std::optional<int64_t> Model::pictureRank(const QObject& object) const noexcept
{
  std::optional<Id<Lane>> lane;
  if(const auto clip = qobject_cast<const LauncherClip*>(&object))
    lane = clip->lane();
  else if(const auto port = qobject_cast<const Process::Port*>(&object))
    lane = m_portsOfLanes.laneOf(*port);
  const auto it = ossia::find_if(m_lanes, [&](const Lane& l) { return l.id == lane; });
  if(it == m_lanes.end())
    return std::nullopt;
  return it - m_lanes.begin();
}

void Model::init()
{
  m_inlets.push_back(launch.get());
  m_inlets.push_back(notes.get());
  m_portsOfLanes.attach();

  for(auto& clip : clips)
    on_clipAdded(clip);
  clips.mutable_added.connect<&Model::on_clipAdded>(this);
}

void Model::on_clipAdded(LauncherClip& clip)
{
  con(*this, &Process::ProcessModel::resetExecution, &clip.clip(),
      &ClipModel::resetExecution);
  con(clip.metadata(), &score::ModelMetadata::NameChanged, this,
      [this] { clipsChanged(); });
  con(clip.metadata(), &score::ModelMetadata::ColorChanged, this,
      [this] { clipsChanged(); });
  con(clip.clip(), &ClipModel::contentChanged, this, &Model::contentsChanged);
  for(const auto state : {&clip.clip().startState(), &clip.clip().endState()})
    con(*state, &Scenario::StateModel::sig_statesUpdated, this, &Model::contentsChanged);
  for(const auto event : {&clip.clip().startEvent(), &clip.clip().endEvent()})
    con(*event, &Scenario::EventModel::conditionChanged, this,
        [this] { contentsChanged(); });
  for(const auto sync : {&clip.clip().startTimeSync(), &clip.clip().endTimeSync()})
  {
    con(*sync, &Scenario::TimeSyncModel::activeChanged, this, &Model::contentsChanged);
    con(*sync, &Scenario::TimeSyncModel::triggerChanged, this,
        [this] { contentsChanged(); });
  }
  con(clip, &LauncherClip::addressesChanged, this, [this] { clipsChanged(); });
  m_portsOfLanes.addPortsTo(clip);
}

QString Model::prettyName() const noexcept
{
  return metadata().touchedName() ? metadata().getName() : tr("Clip launcher");
}

const Lane* Model::lane(const Id<Lane>& id) const noexcept
{
  const auto it = ossia::find_if(m_lanes, [&](const Lane& l) { return l.id == id; });
  return it != m_lanes.end() ? &*it : nullptr;
}

void Model::setLanes(std::vector<Lane> lanes)
{
  m_lanes = std::move(lanes);
  for(auto& lane : m_lanes)
    lane.gain = Process::boundedVolume(lane.gain);
  m_portsOfLanes.sort();
}

void Model::setFirstNote(int note) noexcept
{
  m_firstNote = std::clamp(note, 0, 127);
}

void Model::setFollowsScenes(bool b)
{
  if(b == m_followsScenes)
    return;
  m_followsScenes = b;
  followsScenesChanged(b);
}

bool Model::hasScenes() const noexcept
{
  return bool(Scenario::closestParentWithScenes(*this));
}

const Scenario::IntervalModel* Model::scenesInterval() const noexcept
{
  const auto itv = Scenario::closestParentInterval(parent());
  return itv ? &Scenario::sceneLevel(*itv) : nullptr;
}

std::vector<Row> Model::rows() const
{
  const_cast<Model*>(this)->matchScenes();

  std::vector<Row> res;
  if(const auto src = Scenario::closestParentWithScenes(*this))
  {
    res.reserve(src.settings->scenes.size() + 1);
    for(const auto& s : src.settings->scenes)
      res.push_back({s.id, s.name, s.color, true});
  }

  ossia::hash_set<int32_t> there;
  there.reserve(res.size() + 1);
  for(const auto& r : res)
    there.insert(r.scene.val());

  const auto known = std::ssize(res);
  for(const auto& c : clips)
    if(there.insert(c.scene().val()).second)
      res.push_back(
          {c.scene(), unknownName(c.scene()), score::ColorRef(&score::Skin::Gray), false});
  std::sort(res.begin() + known, res.end(), [](const Row& a, const Row& b) {
    return a.scene.val() < b.scene.val();
  });
  return res;
}

LauncherClip*
Model::at(const Id<Lane>& lane, const Id<Process::Scene>& scene) const noexcept
{
  for(auto& c : clips)
    if(c.lane() == lane && c.scene() == scene)
      return &c;
  return nullptr;
}

QString Model::unknownName(const Id<Process::Scene>& id) const
{
  const auto it
      = ossia::find_if(m_names.names, [&](const auto& n) { return n.first == id; });
  return it != m_names.names.end() ? it->second : tr("Removed scene");
}

Process::SceneFollow Model::sceneNames() const
{
  auto res = m_names;
  if(!m_matched)
    return res;
  res.names.clear();
  if(const auto src = Scenario::closestParentWithScenes(*this))
    res.setScenes(pathOf(*src.interval), *src.settings);
  for(const auto& row : rows())
    if(!row.known)
      res.names.emplace_back(row.scene, row.name);
  return res;
}

void Model::matchScenes()
{
  if(m_matched)
    return;
  const auto src = Scenario::closestParentWithScenes(*this);
  if(!src)
    return;
  m_matched = true;

  const auto path = pathOf(*src.interval);
  if(m_names.names.empty() || m_names.isFor(path, *src.settings))
    return;

  Process::SceneSettings from;
  for(const auto& [id, name] : m_names.names)
    from.scenes.push_back({.id = id, .name = name});
  auto mapping = Process::matchScenes(from, *src.settings);

  std::vector<std::pair<Id<Process::Scene>, QString>> unknown;
  const auto mapped = [&](const Id<Process::Scene>& id) {
    if(auto it = mapping.find(id); it != mapping.end())
      return it->second;
    const Id<Process::Scene> other{firstUnknownScene + int32_t(unknown.size())};
    unknown.emplace_back(other, unknownName(id));
    mapping.insert({id, other});
    return other;
  };
  for(auto& c : clips)
  {
    auto p = c.placement();
    p.scene = mapped(p.scene);
    c.setPlacement(p);
  }
  for(auto& l : m_lanes)
    for(auto& k : l.kept)
      k = mapped(k);
  m_names.owner = path;
  m_names.names = std::move(unknown);
}

void Model::setSceneNames(Process::SceneFollow names)
{
  m_names = std::move(names);
  m_matched = false;
  matchScenes();
}

Model::Placement Model::placement() const
{
  Placement p{.names = m_names, .kept = {}, .clips = {}, .matched = m_matched};
  p.kept.reserve(m_lanes.size());
  p.clips.reserve(clips.size());
  for(const auto& l : m_lanes)
    p.kept.emplace_back(l.id, l.kept);
  for(const auto& c : clips)
    p.clips.emplace_back(c.id(), c.scene());
  return p;
}

void Model::setPlacement(const Placement& p)
{
  for(const auto& [id, kept] : p.kept)
    if(const auto it
       = ossia::find_if(m_lanes, [&](const Lane& l) { return l.id == id; });
       it != m_lanes.end())
      it->kept = kept;
  for(const auto& [id, scene] : p.clips)
    if(const auto it = clips.find(id); it != clips.end())
    {
      auto place = it->placement();
      place.scene = scene;
      it->setPlacement(place);
    }
  m_names = p.names;
  m_matched = p.matched;
  clipsChanged();
}

score::Command* Model::changeLevel(const Process::SceneLevelChange& change) const
{
  if(clips.empty()
     && ossia::all_of(m_lanes, [](const Lane& l) { return l.kept.empty(); }))
    return nullptr;

  Process::SceneSettings from = change.from;
  const auto add = [&](const Id<Process::Scene>& id) {
    if(!from.find(id))
      from.scenes.push_back({.id = id, .name = unknownName(id)});
  };
  for(const auto& c : clips)
    add(c.scene());
  for(const auto& l : m_lanes)
    for(const auto& k : l.kept)
      add(k);

  const auto mapping = Process::matchScenes(from, change.to);
  auto after = placement();
  after.matched = true;
  after.names.names.clear();
  after.names.owner = change.after;
  const auto mapped = [&](const Id<Process::Scene>& id) {
    if(const auto it = mapping.find(id); it != mapping.end())
      return it->second;
    const auto& name = from.find(id)->name;
    auto& unknown = after.names.names;
    const auto it = ossia::find_if(unknown, [&](const auto& n) { return n.second == name; });
    if(it != unknown.end())
      return it->first;
    return unknown.emplace_back(firstUnknownScene + int32_t(unknown.size()), name).first;
  };
  for(auto& [id, scene] : after.clips)
    scene = mapped(scene);
  for(auto& [id, kept] : after.kept)
    for(auto& scene : kept)
      scene = mapped(scene);
  return after == placement() ? nullptr
                              : new Command::ChangeScenes{*this, std::move(after)};
}

void Model::setPending(Request r)
{
  if(r.kind == Request::StopAll)
    forgetPending();
  else if(r.kind == Request::Press || r.kind == Request::Start || !m_pending.empty())
    m_pending.emplace_back(std::move(r));
}

void Model::setPending(const Id<Process::Scene>& scene)
{
  std::erase_if(m_pending, [](const auto& asked) {
    return std::holds_alternative<Id<Process::Scene>>(asked);
  });
  m_pending.emplace_back(scene);

  const auto src = Scenario::closestParentWithScenes(*this);
  if(!src || src.interval->sceneStatus().running)
    return;
  auto& itv = const_cast<Scenario::IntervalModel&>(*src.interval);
  itv.setSceneStatus({.pending = scene, .pendingAsker = Process::SceneAsker::Launcher});
  connect(
      &itv, &Scenario::IntervalModel::sceneRequested, this, &Model::on_sceneRequested,
      Qt::UniqueConnection);
}

void Model::on_sceneRequested(const Process::SceneRequest& r)
{
  if(r.kind == Process::SceneRequest::Cancel)
    forgetPending();
}

void Model::forgetPending()
{
  m_pending.clear();
  if(const auto src = Scenario::closestParentWithScenes(*this))
    const_cast<Scenario::IntervalModel&>(*src.interval).forgetWaitingScene();
}

LaneStatus Model::status(const Id<Lane>& lane) const noexcept
{
  for(const auto& [id, s] : m_status)
    if(id == lane)
      return s;
  return {};
}

void Model::setTriggerStates(Process::TriggerStates s)
{
  if(s == m_triggers)
    return;
  m_triggers = std::move(s);
  triggerStatesChanged();
}

void Model::setStatus(std::vector<std::pair<Id<Lane>, LaneStatus>> s)
{
  if(s == m_status)
    return;
  m_status = std::move(s);
  statusChanged();
}

bool Model::canRecord() const noexcept
{
  return qobject_cast<const Scenario::IntervalModel*>(parent());
}

void Model::setRecording(bool b)
{
  if(b == m_recording || (b && !canRecord()))
    return;
  m_recording = b;
  recordingChanged(b);
}

void Model::setExecuting(bool b)
{
  if(b == m_executing)
    return;
  m_executing = b;
  executingChanged(b);
}

void Model::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void Model::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void Model::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

Selection Model::selectableChildren() const noexcept
{
  Selection s;
  for(auto& clip : clips)
    s.append(clip);
  return s;
}

Selection Model::selectedChildren() const noexcept
{
  Selection s;
  for(auto& clip : clips)
    if(clip.selection.get())
      s.append(clip);
  return s;
}

void Model::setSelection(const Selection& s) const noexcept
{
  for(auto& clip : clips)
    clip.selection.set(s.contains(&clip));
}

void Model::ancestorStartDateChanged()
{
  for(auto& clip : clips)
    clip.content().ancestorStartDateChanged();
}

void Model::ancestorTempoChanged()
{
  for(auto& clip : clips)
    clip.content().ancestorTempoChanged();
}

QByteArray Model::scenePlacement() const
{
  QByteArray res;
  DataStream::Serializer out{&res};
  auto& s = out.stream();
  s << sceneNames() << (int32_t)m_lanes.size() << (int32_t)clips.size();
  for(const auto& l : m_lanes)
    s << l.id << l.kept;
  for(const auto& c : clips)
    s << c.id() << c.scene();
  return res;
}

void Model::setScenePlacement(const QByteArray& data)
{
  DataStream::Deserializer in{data};
  auto& s = in.stream();
  Process::SceneFollow names;
  int32_t lanes{}, placed{};
  s >> names >> lanes >> placed;
  for(; lanes-- > 0;)
  {
    Id<Lane> id;
    std::vector<Id<Process::Scene>> kept;
    s >> id >> kept;
    if(auto it = ossia::find_if(m_lanes, [&](const Lane& l) { return l.id == id; });
       it != m_lanes.end())
      it->kept = std::move(kept);
  }
  for(; placed-- > 0;)
  {
    Id<LauncherClip> id;
    Id<Process::Scene> scene;
    s >> id >> scene;
    if(auto it = clips.find(id); it != clips.end())
    {
      auto p = it->placement();
      p.scene = scene;
      it->setPlacement(p);
    }
  }
  setSceneNames(std::move(names));
  clipsChanged();
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  JSONReader r;
  r.stream.StartObject();
  r.obj["Lanes"] = m_lanes;
  r.obj["FirstNote"] = m_firstNote;
  r.obj["Scenes"] = sceneNames();
  r.stream.Key("Cells");
  copyCells(r, byId(*this));
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}

Edit Model::presetEdit(const Process::Preset& preset, PresetCables cables) const
{
  const auto json = readJson(preset.data);
  if(!json.IsObject() || !json.HasMember("Lanes") || !json.HasMember("Cells")
     || !isCopy(json["Cells"]))
    return {};

  std::vector<Lane> lanes;
  lanes <<= JsonValue{json["Lanes"]};

  EditBuilder edit{m_context};
  const auto cells = keepSame(edit, *this, json["Cells"], cables);
  edit.setLanes(*this, std::move(lanes));
  if(auto it = json.FindMember("FirstNote"); it != json.MemberEnd() && it->value.IsInt())
    edit.setFirstNote(*this, it->value.GetInt());
  loadCells(edit, *this, cells, {}, true);
  if(auto it = json.FindMember("Scenes"); it != json.MemberEnd())
  {
    Process::SceneFollow names;
    names <<= JsonValue{it->value};
    edit.setSceneNames(*this, std::move(names));
  }
  auto res = edit.finish();
  for(auto& l : res.launchers)
    l.recalls = true;
  if(cables == PresetCables::OfHost)
    res.forgetCables();
  return res;
}

void Model::loadPreset(const Process::Preset& preset)
{
  presetEdit(preset).redo(m_context);
}
}

template <>
void DataStreamReader::read(const Clips::Launcher::Model& proc)
{
  m_stream << *proc.launch << *proc.notes << proc.m_firstNote << proc.m_followsScenes
           << proc.m_lanes;
  proc.m_portsOfLanes.write(*this);
  m_stream << proc.sceneNames() << (int32_t)proc.clips.size();
  for(const auto* clip : Clips::byId(proc))
    readFrom(*clip);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clips::Launcher::Model& proc)
{
  proc.launch = Process::load_value_inlet(*this, &proc);
  proc.notes = Process::load_midi_inlet(*this, &proc);
  m_stream >> proc.m_firstNote >> proc.m_followsScenes >> proc.m_lanes;
  proc.m_portsOfLanes.load(*this);
  int32_t n = 0;
  m_stream >> proc.m_names >> n;
  for(; n-- > 0;)
    proc.clips.add(new Clips::LauncherClip{*this, proc.m_context, &proc});
  proc.m_matched = false;
  checkDelimiter();
}

template <>
void JSONReader::read(const Clips::Launcher::Model& proc)
{
  obj["Launch"] = *proc.launch;
  obj["Notes"] = *proc.notes;
  obj["FirstNote"] = proc.m_firstNote;
  if(!proc.m_followsScenes)
    obj["FollowsScenes"] = false;
  obj["Lanes"] = proc.m_lanes;
  proc.m_portsOfLanes.write(*this);
  obj["Scenes"] = proc.sceneNames();
  obj["Clips"] = Clips::byId(proc);
}

template <>
void JSONWriter::write(Clips::Launcher::Model& proc)
{
  {
    JSONWriter writer{obj["Launch"]};
    proc.launch = Process::load_value_inlet(writer, &proc);
  }
  {
    JSONWriter writer{obj["Notes"]};
    proc.notes = Process::load_midi_inlet(writer, &proc);
  }
  if(auto v = obj.tryGet("FirstNote"))
    proc.setFirstNote(v->toInt());
  if(auto v = obj.tryGet("FollowsScenes"))
    proc.m_followsScenes = v->toBool();
  proc.m_lanes <<= obj["Lanes"];
  proc.m_portsOfLanes.load(*this);
  if(auto v = obj.tryGet("Scenes"))
    proc.m_names <<= *v;
  for(const auto& json : obj["Clips"].toArray())
  {
    JSONObject::Deserializer s{json};
    proc.clips.add(new Clips::LauncherClip{s, proc.m_context, &proc});
  }
  proc.m_matched = false;
}
