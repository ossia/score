#include "ChildProcessCommands.hpp"

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/SameContent.hpp>
#include <Scenario/Commands/Scenario/ScenarioPaste.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>
#include <Scenario/Commands/Scenario/ScenarioPaste.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/ChangeId.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/StringFactoryKeySerialization.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <QIODevice>

#include <algorithm>
#include <memory>
#include <stdexcept>

template <>
void DataStreamReader::read(const Scenario::Command::LoadHostPreset::PortState& v)
{
  m_stream << v.id << v.name << v.address << v.data << v.gain << v.pan << v.inner;
}
template <>
void DataStreamWriter::write(Scenario::Command::LoadHostPreset::PortState& v)
{
  m_stream >> v.id >> v.name >> v.address >> v.data >> v.gain >> v.pan >> v.inner;
}
template <>
void DataStreamReader::read(const Scenario::Command::LoadHostPreset::ProcessState& v)
{
  m_stream << v.metadata << v.position << v.startOffset << v.loopDuration << v.nodeState << v.loops << v.scriptable << v.inlets << v.outlets << v.preset;
}
template <>
void DataStreamWriter::write(Scenario::Command::LoadHostPreset::ProcessState& v)
{
  m_stream >> v.metadata >> v.position >> v.startOffset >> v.loopDuration >> v.nodeState >> v.loops >> v.scriptable >> v.inlets >> v.outlets >> v.preset;
}
template <>
void DataStreamReader::read(const Scenario::Command::LoadHostPreset::EditedProcess& v)
{
  m_stream << v.process << v.before << v.after;
}
template <>
void DataStreamWriter::write(Scenario::Command::LoadHostPreset::EditedProcess& v)
{
  m_stream >> v.process >> v.before >> v.after;
}
template <>
void DataStreamReader::read(const Scenario::Command::LoadHostPreset::EditedCable& v)
{
  m_stream << v.id << v.orderBefore << v.orderAfter << v.enabledBefore << v.enabledAfter;
}
template <>
void DataStreamWriter::write(Scenario::Command::LoadHostPreset::EditedCable& v)
{
  m_stream >> v.id >> v.orderBefore >> v.orderAfter >> v.enabledBefore >> v.enabledAfter;
}
template <>
void DataStreamReader::read(const Scenario::Command::LoadHostPreset::Children& v)
{
  m_stream << v.host << v.removed << v.added << v.before << v.after;
}
template <>
void DataStreamWriter::write(Scenario::Command::LoadHostPreset::Children& v)
{
  m_stream >> v.host >> v.removed >> v.added >> v.before >> v.after;
}

namespace Scenario::Command
{
namespace
{
Process::ProcessHost& findHost(
    const Path<Process::ProcessModel>& path, const score::DocumentContext& ctx)
{
  auto host = path.find(ctx).asHost();
  SCORE_ASSERT(host);
  return *host;
}

const Process::ProcessHost& hostOf(const Process::ProcessModel& proc)
{
  auto host = proc.asHost();
  SCORE_ASSERT(host);
  return *host;
}

//! How long what is in @p host lasts: as the interval the host is in. The
//! duration of the host itself can be older, as a Nodal process saved by
//! score 3.9 kept its first one when its interval was resized.
TimeVal durationIn(const Process::ProcessModel& host)
{
  auto itv = closestParentInterval(&host);
  return itv ? itv->duration.defaultDuration() : host.duration();
}

void addChild(Process::ProcessHost& host, Process::ProcessModel* proc)
{
  SCORE_ASSERT(proc);
  host.childProcesses().add(proc);
}

void writeChildren(DataStream::Serializer& s, const Process::ProcessHost& host)
{
  s.m_stream << (int32_t)host.childProcesses().size();
  for(const auto& child : host.childProcesses())
    s.readFrom(child);
}

void readChildren(
    DataStream::Deserializer& s, Process::ProcessHost& host,
    const score::DocumentContext& ctx)
{
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  int32_t count = 0;
  s.m_stream >> count;
  for(; count-- > 0;)
  {
    if(auto child = deserialize_interface(pl, s, ctx, &host.hostProcess()))
      addChild(host, child);
    else
      SCORE_TODO;
  }
}

//! The cables reaching the children; those plugged into the host itself stay.
Dataflow::SerializedCables
cablesOfChildren(const Process::ProcessHost& host, const score::DocumentContext& ctx)
{
  QObjectList children;
  for(auto& child : host.childProcesses())
    children.push_back(const_cast<Process::ProcessModel*>(&child));
  return Dataflow::saveCables(children, ctx);
}

void pruneChildren(Process::ProcessHost& host, const score::DocumentContext& ctx)
{
  for(auto& child : host.childProcesses())
    ctx.selectionStack.pruneRecursively(&child);
}

//! Where a child is among its siblings, in the order scripts see.
int indexOf(const Process::ProcessHost& host, const Id<Process::ProcessModel>& id)
{
  int i = 0;
  for(auto& child : host.childProcesses())
  {
    if(child.id() == id)
      return i;
    i++;
  }
  return -1;
}

//! Puts the child added last back at @p index among its siblings.
void moveLastTo(Process::ProcessHost& host, int index)
{
  auto& order = host.childProcesses().unsafe_map().ordered();
  if(index < 0 || index + 1 >= int(order.size()))
    return;
  order.splice(std::next(order.begin(), index), order, std::prev(order.end()));
}

//! In a preset of a host or in a saved host: its children, under "Children"
//! or, for Nodal, "Nodes". Null for a preset that says nothing of children, one
//! of the host alone; an empty list says that there are none.
const rapidjson::Value* savedChildren(const rapidjson::Value& obj) noexcept
{
  if(!obj.IsObject())
    return nullptr;
  for(const char* key : {"Children", "Nodes"})
    if(auto it = obj.FindMember(key); it != obj.MemberEnd() && it->value.IsArray())
      return &it->value;
  return nullptr;
}

//! The preset without what it says of children: the host's own part.
QByteArray withoutChildren(const QByteArray& data)
{
  auto doc = readJson(data);
  if(!doc.IsObject())
    return data;
  for(const char* key : {"Children", "Nodes", "Cables"})
    doc.RemoveMember(key);
  return jsonToByteArray(doc);
}

//! The cables of a preset, as saved: from the host they were in.
Dataflow::SerializedCables savedCables(const rapidjson::Value& obj)
{
  if(!obj.IsObject())
    return {};
  auto it = obj.FindMember("Cables");
  if(it == obj.MemberEnd() || !it->value.IsArray())
    return {};
  return JsonValue{it->value}.to<Dataflow::SerializedCables>();
}

/**
 * The cables of a preset, as they go in @p host: with ids free in the
 * document and distinct from each other, and paths through @p host. They
 * were saved from the parent of the host they were in, which had its own id.
 */
Dataflow::SerializedCables presetCables(
    const rapidjson::Value& obj, const Path<Process::ProcessModel>& host,
    const score::DocumentContext& ctx)
{
  Dataflow::SerializedCables cables = savedCables(obj);

  auto& document = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  const auto ids = getStrongIdRange<Process::Cable>(cables.size(), document.cables);

  const auto& prefix = host.unsafePath().vec();
  auto place = [&](ObjectPath& path) {
    auto& vec = path.vec();
    if(!vec.empty())
      vec.erase(vec.begin());
    vec.insert(vec.begin(), prefix.begin(), prefix.end());
  };
  for(std::size_t i = 0; i < cables.size(); i++)
  {
    cables[i].first = ids[i];
    place(cables[i].second.source.unsafePath());
    place(cables[i].second.sink.unsafePath());
  }
  return cables;
}

//! What each cable links inside a host, whatever the host and the cable's id,
//! sorted, and where the cable is in the list.
struct CableEnds
{
  std::tuple<QString, QString, int> ends;
  std::size_t cable{};
};
std::vector<CableEnds> cableEnds(const Dataflow::SerializedCables& cables)
{
  auto inHost = [](ObjectPath path) {
    auto& vec = path.vec();
    if(!vec.empty())
      vec.erase(vec.begin());
    return path.toString();
  };
  std::vector<CableEnds> ends;
  ends.reserve(cables.size());
  for(auto& [id, cable] : cables)
    ends.push_back(
        {{inHost(cable.source.unsafePath()), inHost(cable.sink.unsafePath()),
          int(cable.type)},
         ends.size()});
  std::ranges::stable_sort(ends, {}, &CableEnds::ends);
  return ends;
}

bool sameEnds(const std::vector<CableEnds>& a, const std::vector<CableEnds>& b)
{
  return std::ranges::equal(a, b, {}, &CableEnds::ends, &CableEnds::ends);
}

Dataflow::SerializedCables
cablesInside(const Process::ProcessModel& proc, const score::DocumentContext& ctx)
{
  std::vector<const Process::ProcessModel*> vp{&proc};
  std::vector<Path<Process::ProcessModel>> vpath{proc};
  return Process::cablesToCopy(vp, vpath, ctx);
}

//! Same ids and kinds of process, at every level.
bool sameChildren(const Process::ProcessHost& host, const rapidjson::Value* saved)
{
  const auto& children = host.childProcesses();
  if((saved ? saved->Size() : 0u) != children.size())
    return false;
  if(!saved)
    return true;

  for(const auto& json : saved->GetArray())
  {
    if(!json.IsObject() || !json.HasMember("id") || !json.HasMember("uuid"))
      return false;
    Id<Process::ProcessModel> id;
    id <<= JsonValue{json["id"]};
    auto it = children.find(id);
    if(it == children.end())
      return false;
    if(JsonValue{json["uuid"]}.to<UuidKey<Process::ProcessModel>>() != it->concreteKey())
      return false;
    if(auto nested = it->asHost(); nested && !sameChildren(*nested, savedChildren(json)))
      return false;
  }
  return true;
}

std::pair<std::vector<int>, std::vector<int>> portIds(const Process::ProcessModel& p)
{
  std::pair<std::vector<int>, std::vector<int>> ids;
  for(auto* port : p.inlets())
  {
    ids.first.push_back(port->id().val());
    ids.first.push_back(int(port->type()));
  }
  for(auto* port : p.outlets())
  {
    ids.second.push_back(port->id().val());
    ids.second.push_back(int(port->type()));
  }
  return ids;
}

//! Same ports, at every level: cables on one are valid on the other.
bool samePorts(const Process::ProcessModel& a, const Process::ProcessModel& b)
{
  if(portIds(a) != portIds(b))
    return false;
  auto ha = a.asHost();
  auto hb = b.asHost();
  if(!ha || !hb)
    return !ha && !hb;
  for(auto& child : ha->childProcesses())
  {
    auto it = hb->childProcesses().find(child.id());
    if(it == hb->childProcesses().end() || !samePorts(child, *it))
      return false;
  }
  return true;
}

/**
 * The children of a preset, made for real so that their ports and their own
 * presets can be asked: nothing else says what a saved process becomes.
 * They are kept out of the host's children and go away with this.
 */
struct PresetChildren
{
  //! Identified, as everything between a process and its document is: a
  //! process saving its preset asks for its own path.
  struct Holder final : IdentifiedObject<Holder>
  {
    explicit Holder(QObject* parent)
        : IdentifiedObject{Id<Holder>{0}, QStringLiteral("PresetChildren"), parent}
    {
    }
  };
  Holder holder;
  std::vector<Process::ProcessModel*> processes;

  // Under the host, so that they find the document as its children do.
  PresetChildren(
      const rapidjson::Value& saved, const Process::ProcessModel& host,
      const score::DocumentContext& ctx)
      : holder{const_cast<Process::ProcessModel*>(&host)}
  {
    auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
    for(const auto& json : saved.GetArray())
    {
      JSONObject::Deserializer des{json};
      if(auto proc = deserialize_interface(pl, des, ctx, &holder))
        processes.push_back(proc);
    }
  }

  bool samePortsAs(const Process::ProcessHost& host) const
  {
    if(processes.size() != host.childProcesses().size())
      return false;
    for(auto proc : processes)
    {
      auto it = host.childProcesses().find(proc->id());
      if(it == host.childProcesses().end() || !samePorts(*proc, *it))
        return false;
    }
    return true;
  }
};

//! A scenario, a track, a launcher... at any level: their presets add or
//! replace content instead of setting values.
bool hasTimeline(const Process::ProcessModel& proc)
{
  return proc.findChild<IntervalModel*>() || proc.findChild<TimeSyncModel*>();
}

//! The children of a preset, if it only gives values to those of the host and
//! to the cables between them; null otherwise.
std::unique_ptr<PresetChildren> presetValues(
    const Process::ProcessModel& proc, const rapidjson::Value& saved,
    const Dataflow::SerializedCables& cables, const Dataflow::SerializedCables& inside,
    const score::DocumentContext& ctx)
{
  const auto& host = hostOf(proc);
  if(!sameChildren(host, &saved) || !sameEnds(cableEnds(cables), cableEnds(inside)))
    return {};
  if(ossia::any_of(host.childProcesses(), hasTimeline))
    return {};
  auto children = std::make_unique<PresetChildren>(saved, proc, ctx);
  if(!children->samePortsAs(host)
     || ossia::any_of(children->processes, [](auto* p) { return hasTimeline(*p); }))
    return {};
  return children;
}

bool keepsChildren(
    const Process::ProcessModel& proc, const rapidjson::Value& obj,
    const score::DocumentContext& ctx)
{
  auto saved = savedChildren(obj);
  if(!proc.asHost() || !saved)
    return true;
  return presetValues(proc, *saved, savedCables(obj), cablesInside(proc, ctx), ctx)
         != nullptr;
}

//! Gives the cables @p inside a host the values of those of a preset, which
//! link the same ports.
void applyCableValues(
    const Dataflow::SerializedCables& cables, const Dataflow::SerializedCables& inside,
    const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  const auto from = cableEnds(cables), to = cableEnds(inside);
  SCORE_ASSERT(from.size() == to.size());
  for(std::size_t i = 0; i < from.size(); i++)
  {
    const auto& data = cables[from[i].cable].second;
    auto& cable = doc.cables.at(inside[to[i].cable].first);
    cable.setOrder(data.order);
    cable.setEnabled(data.enabled);
  }
}

//! Gives @p target the values of @p source, the same process in a preset.
void applyValues(Process::ProcessModel& target, const Process::ProcessModel& source)
{
  auto preset = source.savePreset();
  auto host = target.asHost();
  auto from = source.asHost();
  if(!host || !from)
  {
    target.loadPreset(preset);
    return;
  }

  // What it hosts is given its values one by one: a preset made of the saved
  // children does not have their cables.
  preset.data = withoutChildren(preset.data);
  target.loadPreset(preset);
  for(auto& child : host->childProcesses())
    if(auto it = from->childProcesses().find(child.id());
       it != from->childProcesses().end())
      applyValues(child, *it);
}

//! Takes the cables off the ports of @p proc that still list them.
void forgetCables(
    Process::ProcessModel& proc, const Dataflow::SerializedCables& cables,
    const score::DocumentContext& ctx)
{
  if(cables.empty())
    return;
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  for(auto port : proc.findChildren<Process::Port*>())
    for(auto& [id, data] : cables)
      port->removeCable(Path<Scenario::ScenarioDocumentModel>{doc}.extend(id));
}
}

//! Not after the ids of the children that the host makes itself: those are kept
//! apart, and the id of a process is in its default name.
static Id<Process::ProcessModel> newChildId(const Process::ProcessHost& host)
{
  std::vector<Id<Process::ProcessModel>> ids;
  ids.reserve(host.childProcesses().size());
  for(auto& child : host.childProcesses())
    if(!host.ownsChild(child))
      ids.push_back(child.id());
  if(ids.empty())
    return Id<Process::ProcessModel>{1};
  return getStrongId(ids);
}

AddChildProcess::AddChildProcess(
    const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
    const QString& data, QPointF position)
    : AddChildProcess{host, key, data, position, newChildId(hostOf(host))}
{
}

AddChildProcess::AddChildProcess(
    const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
    const QString& data, QPointF position, Id<Process::ProcessModel> id)
    : m_path{host}
    , m_pos{position}
    , m_key{key}
    , m_data{data}
    , m_id{std::move(id)}
{
}

void AddChildProcess::undo(const score::DocumentContext& ctx) const
{
  auto& host = findHost(m_path, ctx);
  if(auto it = host.childProcesses().find(m_id); it != host.childProcesses().end())
    ctx.selectionStack.pruneRecursively(&*it);
  host.childProcesses().remove(m_id);
}

void AddChildProcess::redo(const score::DocumentContext& ctx) const
{
  auto& host = findHost(m_path, ctx);
  auto fac = ctx.app.interfaces<Process::ProcessFactoryList>().get(m_key);
  SCORE_ASSERT(fac);
  auto& parent = host.hostProcess();
  auto proc = fac->make(durationIn(parent), m_data, m_id, ctx, &parent);
  SCORE_ASSERT(proc);
  proc->setSize(newChildSize);
  proc->setPosition(m_pos);
  addChild(host, proc);
}

void AddChildProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_pos << m_key << m_data << m_id;
}

void AddChildProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_pos >> m_key >> m_data >> m_id;
}

PasteChildProcesses::PasteChildProcesses(
    rapidjson::Value& copy, const Process::ProcessModel& host, QPointF center)
    : m_path{host}
{
  auto& ctx = score::IDocument::documentContext(host);
  const auto& children = hostOf(host).childProcesses();

  ProcessesBeingCopied copied{
      std::as_const(copy)["Processes"].GetArray(),
      const_cast<Process::ProcessModel&>(host), children, ctx};
  copied.remapAnchors(copy, host, ctx);

  m_copiedIds.reserve(copied.processes.size());
  for(std::size_t i = 0; i < copied.processes.size(); i++)
    m_copiedIds.emplace_back(
        copied.processes[i]->id().val(), copied.processes_ids[i].val());

  // The cables between what loads here: their ends start at the copies. One
  // with an end on a process that did not load is left out.
  if(auto it = copy.FindMember("Cables"); it != copy.MemberEnd() && it->value.IsArray())
  {
    auto& document = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
    m_cables = Dataflow::keepCopiedCables(
        Scenario::cableDataFromCablesJson(it->value.GetArray()),
        [&](ObjectPath& path) { return Dataflow::relocateToCopy(path, m_copiedIds); },
        document.cables);
    Dataflow::unstripCables(m_path.unsafePath(), m_cables);
  }

  // Keep the layout of what was copied, centred on where it goes.
  const QRectF rect = copiedProcessesRect(copy);
  const QPointF offset = center - rect.center();
  for(std::size_t i = 0; i < copied.processes.size(); i++)
  {
    auto proc = copied.processes[i];
    proc->setId(copied.processes_ids[i]);
    // Its cables are the pasted ones, given above.
    for(auto port : proc->findChildren<Process::Port*>())
      while(!port->cables().empty())
        port->removeCable(port->cables().back());
    // It lasts as its host does, as a child added to it.
    proc->setParentDuration(ExpandMode::GrowShrink, durationIn(host));
    proc->setPosition(proc->position() + offset);
    m_ids.push_back(proc->id());
    m_processes.push_back(score::marshall<DataStream>(*proc));
    delete proc;
  }
}

void PasteChildProcesses::undo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_cables, ctx);
  auto& host = findHost(m_path, ctx);
  for(const auto& id : m_ids)
  {
    if(auto it = host.childProcesses().find(id); it != host.childProcesses().end())
      ctx.selectionStack.pruneRecursively(&*it);
    host.childProcesses().remove(id);
  }
}

void PasteChildProcesses::redo(const score::DocumentContext& ctx) const
{
  auto& host = findHost(m_path, ctx);
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  for(const auto& block : m_processes)
  {
    DataStream::Deserializer des{block};
    if(auto proc = deserialize_interface(pl, des, ctx, &host.hostProcess()))
      addChild(host, proc);
    else
      SCORE_TODO;
  }
  Dataflow::restoreCables(m_cables, ctx);
}

void PasteChildProcesses::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_ids << m_processes << m_cables;
}

void PasteChildProcesses::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_ids >> m_processes >> m_cables;
}

RemoveChildProcess::RemoveChildProcess(
    const Process::ProcessModel& host, const Process::ProcessModel& child)
    : m_path{host}
    , m_id{child.id()}
    , m_index{hostOf(host).childProcesses().map().position(child.id())}
{
  DataStream::Serializer s{&m_block};
  s.readFrom(child);

  auto& ctx = score::IDocument::documentContext(host);
  const QObjectList objs{const_cast<Process::ProcessModel*>(&child)};
  m_cables = Dataflow::saveCables(objs, ctx);
  m_buses = saveBuses(objs, ctx);
}

void RemoveChildProcess::undo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx, &m_buses};
  auto& host = findHost(m_path, ctx);
  DataStream::Deserializer s{m_block};
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  addChild(host, deserialize_interface(pl, s, ctx, &host.hostProcess()));
  host.childProcesses().setPosition(m_id, m_index);

  Dataflow::restoreCables(m_cables, ctx);
  restoreBuses(m_buses, ctx);
}

void RemoveChildProcess::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_cables, ctx);

  auto& host = findHost(m_path, ctx);
  if(auto it = host.childProcesses().find(m_id); it != host.childProcesses().end())
    ctx.selectionStack.pruneRecursively(&*it);
  host.childProcesses().remove(m_id);
}

void RemoveChildProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_id << m_index << m_block << m_cables << m_buses;
}

void RemoveChildProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_id >> m_index >> m_block >> m_cables >> m_buses;
}

void writeHostContent(JSONReader& r, const Process::ProcessModel& proc)
{
  auto host = proc.asHost();
  SCORE_ASSERT(host);
  std::vector<const Process::ProcessModel*> vp{&proc};
  std::vector<Path<Process::ProcessModel>> vpath{proc};
  const auto& ctx = score::IDocument::documentContext(proc);
  r.obj["Children"] = host->childProcesses();
  r.obj["Cables"] = Process::cablesToCopy(vp, vpath, ctx);
}

void loadHostChildren(
    const rapidjson::Value& obj, Process::ProcessModel& proc,
    const score::DocumentContext& ctx)
{
  auto host = proc.asHost();
  SCORE_ASSERT(host);
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();

  auto saved = savedChildren(obj);
  if(!saved)
    return;
  for(const auto& json : saved->GetArray())
  {
    JSONObject::Deserializer des{json};
    if(auto child = deserialize_interface(pl, des, ctx, &proc))
      addChild(*host, child);
    else
      SCORE_TODO;
  }
}

ReplaceAllChildProcesses::ReplaceAllChildProcesses(
    const Process::ProcessModel& proc, const QByteArray& data)
    : m_path{proc}
    , m_newBlock{data}
{
  auto& ctx = score::IDocument::documentContext(proc);
  auto host = proc.asHost();
  SCORE_ASSERT(host);

  DataStream::Serializer s{&m_oldBlock};
  writeChildren(s, *host);
  m_oldCables = cablesOfChildren(*host, ctx);

  // A saved port does not list its cables, the cables carry the ports.
  m_newCables = presetCables(readJson(data), m_path, ctx);
}

void ReplaceAllChildProcesses::undo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_newCables, ctx);

  auto& host = findHost(m_path, ctx);
  pruneChildren(host, ctx);
  host.childProcesses().clear();

  DataStream::Deserializer s{m_oldBlock};
  readChildren(s, host, ctx);

  Dataflow::restoreCables(m_oldCables, ctx);
}

void ReplaceAllChildProcesses::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_oldCables, ctx);

  auto& proc = m_path.find(ctx);
  auto& host = *proc.asHost();
  pruneChildren(host, ctx);
  host.childProcesses().clear();

  auto doc = readJson(m_newBlock);
  if(doc.IsObject())
    loadHostChildren(doc, proc, ctx);

  Dataflow::restoreCables(m_newCables, ctx);
}

namespace
{
using PortState = LoadHostPreset::PortState;
using ProcessState = LoadHostPreset::ProcessState;

PortState stateOf(const Process::Port& port)
{
  PortState s;
  s.id = port.id().val();
  s.name = port.name();
  s.address = port.address();
  const auto audio = qobject_cast<const Process::AudioOutlet*>(&port);
  const auto saved = audio ? audio->Process::Port::saveData() : port.saveData();
  {
    QDataStream p{saved};
    DataStreamOutput op{p};
    std::vector<Path<Process::Cable>> cables;
    op >> cables;
    s.data = saved.mid(p.device()->pos());
  }
  if(audio)
  {
    s.gain = audio->gain();
    s.pan = audio->pan();
    s.inner = {stateOf(*audio->gainInlet), stateOf(*audio->panInlet)};
  }
  return s;
}

template <typename Ports>
std::vector<PortState> statesOf(const Ports& ports)
{
  std::vector<PortState> res;
  res.reserve(ports.size());
  for(const auto port : ports)
    res.push_back(stateOf(*port));
  return res;
}

void setState(Process::Port& port, const PortState& s)
{
  if(stateOf(port) == s)
    return;
  port.setName(s.name);
  port.setAddress(s.address);

  QByteArray data;
  {
    QDataStream p{&data, QIODevice::WriteOnly};
    DataStreamInput ip{p};
    ip << port.cables();
  }
  data += s.data;
  if(auto audio = qobject_cast<Process::AudioOutlet*>(&port); audio && s.inner.size() == 2)
  {
    audio->Process::Port::loadData(data, Process::PortLoadDataFlags::ReloadValue);
    audio->setGain(s.gain);
    audio->setPan(s.pan);
    setState(*audio->gainInlet, s.inner[0]);
    setState(*audio->panInlet, s.inner[1]);
  }
  else
  {
    port.loadData(data, Process::PortLoadDataFlags::ReloadValue);
  }
}

ProcessState stateOf(const Process::ProcessModel& proc)
{
  return {
      .metadata = score::marshall<DataStream>(proc.metadata()),
      .position = proc.position(),
      .startOffset = proc.startOffset(),
      .loopDuration = proc.loopDuration(),
      .nodeState = int32_t(proc.nodeState()),
      .loops = proc.loops(),
      .scriptable = proc.scriptable(),
      .inlets = statesOf(proc.inlets()),
      .outlets = statesOf(proc.outlets()),
      .preset = {}};
}

//! The preset last: its values are those of the ports too.
void setState(Process::ProcessModel& proc, const ProcessState& s)
{
  {
    score::ModelMetadata metadata;
    DataStream::Deserializer des{s.metadata};
    des.writeTo(metadata);
    copyMetadata(proc.metadata(), metadata);
  }
  proc.setPosition(s.position);
  proc.setLoops(s.loops);
  proc.setStartOffset(s.startOffset);
  proc.setLoopDuration(s.loopDuration);
  proc.setScriptable(s.scriptable);
  proc.setNodeState(Process::NodeState(s.nodeState));
  if(s.preset)
    proc.loadPreset(*s.preset);

  const auto set = [](const auto& ports, const std::vector<PortState>& states) {
    for(const auto port : ports)
      if(const auto it = ossia::find_if(
             states, [&](const PortState& p) { return p.id == port->id().val(); });
         it != states.end())
        setState(*port, *it);
  };
  set(proc.inlets(), s.inlets);
  set(proc.outlets(), s.outlets);
}

bool isIn(const ObjectPath& path, const ObjectPath& parent) noexcept
{
  const auto& p = path.vec();
  const auto& q = parent.vec();
  return p.size() >= q.size() && std::equal(q.begin(), q.end(), p.begin());
}

void order(
    Process::ProcessHost& host, const std::vector<Id<Process::ProcessModel>>& ids)
{
  auto& children = host.childProcesses();
  for(std::size_t i = 0; i < ids.size(); i++)
    if(children.find(ids[i]) != children.end())
      children.setPosition(ids[i], int(i));
}

void removeChildren(
    Process::ProcessHost& host, const LoadHostPreset::SavedProcesses& saved,
    const score::DocumentContext& ctx)
{
  auto& children = host.childProcesses();
  for(const auto& [id, data] : saved)
  {
    const auto it = children.find(id);
    if(it == children.end())
      continue;
    ctx.selectionStack.pruneRecursively(&*it);
    children.remove(id);
  }
}

void addChildren(
    Process::ProcessHost& host, const LoadHostPreset::SavedProcesses& saved,
    const score::DocumentContext& ctx)
{
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  for(const auto& [id, data] : saved)
  {
    DataStream::Deserializer des{data};
    if(auto proc = deserialize_interface(pl, des, ctx, &host.hostProcess()))
      addChild(host, proc);
    else
      SCORE_TODO;
  }
}

std::vector<std::unique_ptr<Process::ProcessHost::HoldPorts>> holdPorts(
    const std::vector<LoadHostPreset::Children>& hosts, const score::DocumentContext& ctx)
{
  std::vector<std::unique_ptr<Process::ProcessHost::HoldPorts>> res;
  res.reserve(hosts.size());
  for(const auto& h : hosts)
    res.push_back(
        std::make_unique<Process::ProcessHost::HoldPorts>(findHost(h.host, ctx)));
  return res;
}
}

struct LoadHostPreset::Plan
{
  LoadHostPreset& self;
  const score::DocumentContext& ctx;
  std::vector<ObjectPath> replaced{};

  static QByteArray played(const Process::ProcessModel& p)
  {
    JSONReader r;
    r.readFrom(p);
    return playedContent(readJson(r.toByteArray()));
  }

  void children(
      const Process::ProcessHost& host,
      const std::vector<const Process::ProcessModel*>& preset)
  {
    const auto at = self.m_children.size();
    self.m_children.push_back({.host = host.hostProcess()});
    Children res{.host = host.hostProcess()};
    const auto save = [](SavedProcesses& to, const Process::ProcessModel& p) {
      to.emplace_back(p.id(), score::marshall<DataStream>(p));
    };

    for(const auto& child : host.childProcesses())
    {
      res.before.push_back(child.id());
      const auto it = ossia::find_if(
          preset, [&](const auto* p) { return p->id() == child.id(); });
      if(it != preset.end() && edit(child, **it))
        continue;
      replaced.push_back(score::IDocument::unsafe_path(child));
      save(res.removed, child);
      if(it != preset.end())
        save(res.added, **it);
    }
    for(const auto p : preset)
    {
      res.after.push_back(p->id());
      if(host.childProcesses().find(p->id()) == host.childProcesses().end())
        save(res.added, *p);
    }
    self.m_children[at] = std::move(res);
  }

  //! False if it has to be made again
  bool edit(const Process::ProcessModel& child, const Process::ProcessModel& preset)
  {
    if(child.concreteKey() != preset.concreteKey() || portIds(child) != portIds(preset))
      return false;
    const auto wanted = played(preset);
    if(played(child) == wanted)
      return true;

    EditedProcess e{.process = child, .before = stateOf(child), .after = stateOf(preset)};
    const auto setPresets = [&](Process::Preset before, Process::Preset after) {
      if(playedContent(readJson(before.data)) == playedContent(readJson(after.data)))
        return;
      e.before.preset = std::move(before);
      e.after.preset = std::move(after);
    };

    if(const auto host = child.asHost())
    {
      const auto from = preset.asHost();
      if(!from)
        return false;
      setPresets(
          hostPresetOwnPart(child.savePreset()), hostPresetOwnPart(preset.savePreset()));
      self.m_edited.push_back(std::move(e));
      std::vector<const Process::ProcessModel*> all;
      all.reserve(from->childProcesses().size());
      for(const auto& p : from->childProcesses())
        all.push_back(&p);
      children(*host, all);
      return true;
    }

    std::vector<std::string_view> content;
    const Process::LoadPresetCommandFactory* factory{};
    if(hasTimeline(child) || hasTimeline(preset))
    {
      for(const auto& f : ctx.app.interfaces<Process::LoadPresetCommandFactoryList>())
        if(f.matches(child, unused_t{}, ctx))
          if(content = f.contentKeys(); !content.empty())
          {
            factory = &f;
            break;
          }
      if(!factory)
        return false;
    }
    else
    {
      setPresets(child.savePreset(), preset.savePreset());
    }

    if(!gives(child, e.after, wanted, content))
      return false;
    if(factory)
    {
      auto made = factory->makeContent(child, preset.savePreset(), ctx);
      if(!made.command)
        return false;
      self.m_content.addCommand(made.command.release());
      replaced.insert(replaced.end(), made.replaced.begin(), made.replaced.end());
    }
    self.m_edited.push_back(std::move(e));
    return true;
  }

  //! Whether a process with that state is the one of the preset, but for its
  //! content: nothing else says what the preset of a process leaves out.
  bool gives(
      const Process::ProcessModel& child, const ProcessState& state,
      const QByteArray& wanted, const std::vector<std::string_view>& content) const
  {
    PresetChildren::Holder holder{const_cast<Process::ProcessModel*>(&self.m_path.find(ctx))};
    DataStream::Deserializer des{score::marshall<DataStream>(child)};
    const auto copy = deserialize_interface(
        ctx.app.interfaces<Process::ProcessFactoryList>(), des, ctx, &holder);
    if(!copy)
      return false;
    // Its cables are those of the process it is a copy of
    for(auto port : copy->findChildren<Process::Port*>())
      while(!port->cables().empty())
        port->removeCable(port->cables().back());
    setState(*copy, state);
    const auto without = [&](const QByteArray& saved) {
      auto json = readJson(saved);
      for(const auto key : content)
        json.RemoveMember(std::string{key}.c_str());
      return jsonToByteArray(json);
    };
    return without(played(*copy)) == without(wanted);
  }
};

LoadHostPreset::LoadHostPreset(
    const Process::ProcessModel& proc, Process::Preset preset,
    const score::DocumentContext& ctx)
    : m_path{proc}
    , m_old{hostPresetOwnPart(proc.savePreset())}
    , m_new{std::move(preset)}
    , m_oldName{proc.metadata()}
    , m_buses{saveBuses({const_cast<Process::ProcessModel*>(&proc)}, ctx)}
{
  const auto host = proc.asHost();
  SCORE_ASSERT(host);

  const auto json = readJson(m_new.data);
  m_new = hostPresetOwnPart(std::move(m_new));
  m_ownChanges = playedContent(readJson(m_old.data)) != playedContent(readJson(m_new.data));
  if(m_ownChanges)
  {
    m_oldInlets = Dataflow::savePorts(proc.inlets());
    m_oldOutlets = Dataflow::savePorts(proc.outlets());
  }

  const auto saved = savedChildren(json);
  if(!saved)
    return;
  Plan plan{*this, ctx};
  {
    const PresetChildren made{*saved, proc, ctx};
    plan.children(*host, {made.processes.begin(), made.processes.end()});
  }

  // Every cable of the host and of what it hosts, once.
  enum End
  {
    Outside,
    Own,
    Inside
  };
  const auto end = [&](const Path<Process::Port>& port) {
    const QObject* obj = port.try_find(ctx);
    while(obj && !qobject_cast<const Process::ProcessModel*>(obj))
      obj = obj->parent();
    if(obj == &proc)
      return Own;
    for(; obj; obj = obj->parent())
      if(obj == &proc)
        return Inside;
    return Outside;
  };
  const auto goes = [&](End e, const Path<Process::Port>& port) {
    return (e == Own && m_ownChanges)
           || (e == Inside && ossia::any_of(plan.replaced, [&](const ObjectPath& p) {
                 return isIn(port.unsafePath(), p);
               }));
  };

  auto wanted = presetCables(json, m_path, ctx);
  std::vector<bool> there(wanted.size());
  const bool same = sameChildren(*host, saved);

  auto old = Dataflow::saveOwnCables(proc, ctx);
  for(auto& c : cablesOfChildren(*host, ctx))
    if(!ossia::any_of(old, [&](auto& o) { return o.first == c.first; }))
      old.push_back(std::move(c));
  for(auto& c : old)
  {
    const auto& cable = c.second;
    const End from = end(cable.source), to = end(cable.sink);
    const bool away = goes(from, cable.source) || goes(to, cable.sink);
    if(from == Outside || to == Outside)
    {
      if(!away)
        continue;
      if(from == Own || to == Own)
      {
        m_oldOwnCables.push_back(std::move(c));
        continue;
      }
      if(same)
        m_keptCables.push_back(c);
      m_oldChildCables.push_back(std::move(c));
      continue;
    }
    if(!away)
    {
      std::size_t i = 0;
      while(i < wanted.size()
            && (there[i] || wanted[i].second.source != cable.source
                || wanted[i].second.sink != cable.sink
                || wanted[i].second.type != cable.type))
        i++;
      if(i < wanted.size())
      {
        there[i] = true;
        const auto& now = wanted[i].second;
        if(now.order != cable.order || now.enabled != cable.enabled)
          m_editedCables.push_back(
              {c.first, cable.order, now.order, cable.enabled, now.enabled});
        continue;
      }
    }
    auto& cables = from == Own || to == Own ? m_oldInnerCables : m_oldChildCables;
    cables.push_back(std::move(c));
  }
  for(std::size_t i = 0; i < wanted.size(); i++)
    if(!there[i])
      m_newCables.push_back(std::move(wanted[i]));
}

void LoadHostPreset::redo(const score::DocumentContext& ctx) const
{
  auto& proc = m_path.find(ctx);
  auto& host = *proc.asHost();

  ossia::small_vector<Process::Cable*, 4> cables;
  {
    // A port may only be there for its cable.
    const Process::ProcessHost::HoldPorts hold{host};
    const auto holdInside = holdPorts(m_children, ctx);
    Dataflow::removeCables(m_oldChildCables, ctx);
    Dataflow::removeCables(m_oldInnerCables, ctx);
    Dataflow::removeCables(m_oldOwnCables, ctx);
    for(const auto& c : m_children)
      removeChildren(findHost(c.host, ctx), c.removed, ctx);

    if(m_ownChanges)
    {
      std::vector<int> inletIds, outletIds;
      for(auto* port : proc.inlets())
        inletIds.push_back(port->id().val());
      for(auto* port : proc.outlets())
        outletIds.push_back(port->id().val());
      proc.loadPreset(m_new);

      // Cables and addresses only: the values are the preset's.
      cables = Dataflow::reloadPortsInNewProcess(
          m_oldInlets, m_oldOutlets, m_oldOwnCables, proc, Process::PortLoadDataFlags{},
          ctx, inletIds, outletIds);
      // The ports got back the list of their cables: those to the children that
      // went away are not there any more.
      forgetCables(proc, m_oldInnerCables, ctx);
    }

    for(const auto& e : m_edited)
      setState(e.process.find(ctx), e.after);
    for(const auto& c : m_children)
    {
      auto& h = findHost(c.host, ctx);
      addChildren(h, c.added, ctx);
      order(h, c.after);
    }
    m_content.redo(ctx);

    setCables(ctx, true);
    auto added = m_newCables;
    for(auto& c : m_keptCables)
      if(Dataflow::isValidCable(c.second, ctx))
        added.push_back(c);
    for(auto cable : Dataflow::restoreCablesQuietly(added, ctx))
      cables.push_back(cable);
  }

  proc.inletsChanged();
  proc.outletsChanged();
  Dataflow::notifyAddedCables(cables, ctx);
}

void LoadHostPreset::undo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx, &m_buses};
  auto& proc = m_path.find(ctx);
  auto& host = *proc.asHost();

  ossia::small_vector<Process::Cable*, 4> cables;
  {
    const Process::ProcessHost::HoldPorts hold{host};
    const auto holdInside = holdPorts(m_children, ctx);
    // What the redo made, and what it matched again on the host's ports.
    Dataflow::removeCables(Dataflow::existingCables(m_newCables, ctx), ctx);
    Dataflow::removeCables(Dataflow::existingCables(m_keptCables, ctx), ctx);
    if(m_ownChanges)
      Dataflow::removeCables(Dataflow::saveOwnCables(proc, ctx), ctx);
    setCables(ctx, false);

    m_content.undo(ctx);
    for(const auto& c : m_children)
      removeChildren(findHost(c.host, ctx), c.added, ctx);
    if(m_ownChanges)
    {
      proc.loadPreset(m_old);
      m_oldName.restore(proc.metadata());
    }
    for(const auto& e : m_edited)
      setState(e.process.find(ctx), e.before);
    for(const auto& c : m_children)
    {
      auto& h = findHost(c.host, ctx);
      addChildren(h, c.removed, ctx);
      order(h, c.before);
    }
    if(m_ownChanges)
      Dataflow::restorePorts(m_oldInlets, m_oldOutlets, proc);

    auto all = m_oldOwnCables;
    all.insert(all.end(), m_oldInnerCables.begin(), m_oldInnerCables.end());
    // The host's new ports list their cables again; the other ends do not.
    if(m_ownChanges)
      all = Dataflow::retargetCablesToPorts(all, proc, ctx);
    all.insert(all.end(), m_oldChildCables.begin(), m_oldChildCables.end());
    cables = Dataflow::restoreCablesQuietly(all, ctx);
  }

  proc.inletsChanged();
  proc.outletsChanged();
  Dataflow::notifyAddedCables(cables, ctx);
  restoreBuses(m_buses, ctx);
}

void LoadHostPreset::setCables(const score::DocumentContext& ctx, bool after) const
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  for(const auto& c : m_editedCables)
  {
    auto& cable = doc.cables.at(c.id);
    cable.setOrder(after ? c.orderAfter : c.orderBefore);
    cable.setEnabled(after ? c.enabledAfter : c.enabledBefore);
  }
}

void LoadHostPreset::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_old << m_new << m_ownChanges << m_children << m_edited
    << m_editedCables << m_content.serialize() << m_oldInlets << m_oldOutlets
    << m_oldOwnCables << m_oldInnerCables << m_oldChildCables << m_newCables
    << m_keptCables << m_oldName.name << m_oldName.label << m_oldName.touched
    << m_buses;
}

void LoadHostPreset::deserializeImpl(DataStreamOutput& s)
{
  QByteArray content;
  s >> m_path >> m_old >> m_new >> m_ownChanges >> m_children >> m_edited
      >> m_editedCables >> content >> m_oldInlets >> m_oldOutlets >> m_oldOwnCables
      >> m_oldInnerCables >> m_oldChildCables >> m_newCables >> m_keptCables
      >> m_oldName.name >> m_oldName.label >> m_oldName.touched >> m_buses;
  m_content.deserialize(content);
}

Process::Preset hostPresetOwnPart(Process::Preset preset)
{
  preset.data = withoutChildren(preset.data);
  return preset;
}

bool hostPresetKeepsChildren(
    const Process::ProcessModel& host, const Process::Preset& preset)
{
  return keepsChildren(
      host, readJson(preset.data), score::IDocument::documentContext(host));
}

void loadHostPresetChildren(Process::ProcessModel& proc, const QByteArray& data)
{
  auto host = proc.asHost();
  SCORE_ASSERT(host);
  const auto& ctx = score::IDocument::documentContext(proc);
  const auto obj = readJson(data);
  auto saved = savedChildren(obj);
  if(!saved)
    return;

  const auto cables = savedCables(obj);
  const auto inside = cablesInside(proc, ctx);
  if(const auto from = presetValues(proc, *saved, cables, inside, ctx))
  {
    for(auto source : from->processes)
      applyValues(host->childProcesses().at(source->id()), *source);
    applyCableValues(cables, inside, ctx);
    return;
  }

  ReplaceAllChildProcesses cmd{proc, data};
  cmd.redo(ctx);
}

void ReplaceAllChildProcesses::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_oldBlock << m_newBlock << m_oldCables << m_newCables;
}

void ReplaceAllChildProcesses::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_oldBlock >> m_newBlock >> m_oldCables >> m_newCables;
}
}

namespace Scenario::Command
{
namespace
{
//! The free id for @p proc in @p parent.
Id<Process::ProcessModel> idIn(QObject& parent)
{
  if(auto itv = qobject_cast<IntervalModel*>(&parent))
    return getStrongId(itv->processes);
  return getStrongId(Process::asHost(&parent)->childProcesses());
}

QObject& findObject(const ObjectPath& p, const score::DocumentContext& ctx)
{
  return p.find<QObject>(ctx);
}

//! Grow and shrink scale content by old / new duration, so a process set
//! back to an earlier duration gets its content back. Nothing scales from or
//! to zero: there only the duration changes.
void resize(Process::ProcessModel& proc, TimeVal d)
{
  if(proc.duration() <= TimeVal::zero() || d <= TimeVal::zero())
    proc.setDuration(d);
  else
    proc.setParentDuration(ExpandMode::GrowShrink, d);
}

//! The processes inside @p proc, parents before their children.
QList<Process::ProcessModel*> descendants(Process::ProcessModel& proc)
{
  return proc.findChildren<Process::ProcessModel*>();
}

int indexAmongSiblings(const Process::ProcessModel& proc)
{
  if(auto itv = qobject_cast<const IntervalModel*>(proc.parent()))
    return itv->processes.map().position(proc.id());
  return Process::asHost(proc.parent())->childProcesses().map().position(proc.id());
}
}

ScenePlacements scenePlacements(const Process::ProcessModel& proc)
{
  ScenePlacements res;
  const auto root = score::IDocument::unsafe_path(proc).vec().size();
  const auto add = [&](const Process::ProcessModel& p) {
    if(auto data = p.scenePlacement(); !data.isEmpty())
    {
      const auto path = score::IDocument::unsafe_path(p);
      res.emplace_back(
          std::vector<ObjectIdentifier>{path.vec().begin() + root, path.vec().end()},
          std::move(data));
    }
  };
  add(proc);
  for(const auto* p : proc.findChildren<const Process::ProcessModel*>())
    add(*p);
  return res;
}

void moveProcess(
    QObject& src, QObject& tgt, Process::ProcessModel& proc,
    const Id<Process::ProcessModel>& new_id, const ProcessPlacement& place, bool addSlot,
    const score::DocumentContext& ctx)
{
  const auto scenes = place.scenes ? *place.scenes : scenePlacements(proc);
  auto cables = Dataflow::saveCables({&proc}, ctx);
  Dataflow::removeCables(cables, ctx);
  const auto old_path = score::IDocument::unsafe_path(proc);
  const bool nodal = proc.flags() & Process::ProcessFlags::TimeIndependent;

  if(auto itv = qobject_cast<IntervalModel*>(&src))
  {
    ossia::int_vector emptied;
    if(!nodal)
    {
      int i = 0;
      for(const Slot& slot : itv->smallView())
      {
        // A slot made by a merge of two can have it twice
        if(!slot.processes.empty()
           && ossia::all_of(slot.processes, [&](auto& id) { return id == proc.id(); }))
          emptied.push_back(i);
        i++;
      }
    }
    EraseProcess(*itv, proc.id());
    for(auto it = emptied.rbegin(); it != emptied.rend(); ++it)
      itv->removeSlot(*it);
  }
  else
  {
    auto host = Process::asHost(&src);
    SCORE_ASSERT(host);
    ctx.selectionStack.pruneRecursively(&proc);
    host->childProcesses().erase(proc);
  }

  proc.setParent(&tgt);
  score::IDocument::changeObjectId(proc, new_id);
  // The groups in the process may now be in others: before it plays again.
  ctx.model<ScenarioDocumentModel>().updateSoloMutes();
  if(place.duration)
    resize(proc, *place.duration);
  if(place.position)
    proc.setPosition(*place.position);
  if(place.size)
    proc.setSize(*place.size);

  const auto new_path = score::IDocument::unsafe_path(proc);
  for(const auto& [below, data] : scenes)
  {
    auto path = new_path.vec();
    path.insert(path.end(), below.begin(), below.end());
    if(auto p = ObjectPath{std::move(path)}.try_find<Process::ProcessModel>(ctx))
      p->setScenePlacement(data);
  }

  if(auto itv = qobject_cast<IntervalModel*>(&tgt))
  {
    AddProcess(*itv, &proc, place.index);
    if(addSlot && !nodal)
    {
      auto h = ctx.app.settings<Scenario::Settings::Model>().getSlotHeight();
      itv->addSlot(Slot{{new_id}, new_id, h});
      itv->setSmallViewVisible(true);
    }
  }
  else if(auto host = Process::asHost(&tgt))
  {
    host->childProcesses().add(&proc);
    host->childProcesses().setPosition(new_id, place.index);
  }

  Dataflow::loadCables(old_path, new_path, cables, ctx);
}

ReparentProcess::ReparentProcess(
    const Process::ProcessModel& proc, const QObject& target,
    std::optional<QPointF> position)
    : m_src{score::IDocument::unsafe_path(*proc.parent())}
    , m_tgt{score::IDocument::unsafe_path(target)}
    , m_oldId{proc.id()}
    , m_newId{idIn(const_cast<QObject&>(target))}
    , m_oldName{proc.metadata().getName()}
    , m_oldColor{proc.metadata().getColor()}
    , m_oldPos{proc.position()}
    , m_newPos{position.value_or(proc.position())}
    , m_oldSize{proc.size()}
    , m_oldDuration{proc.duration()}
{
  if(auto host = Process::asHost(proc.parent()))
    m_oldIndex = indexOf(*host, proc.id());
  for(auto p : descendants(const_cast<Process::ProcessModel&>(proc)))
    m_innerDurations.push_back(p->duration());
  if(auto itv = qobject_cast<const IntervalModel*>(proc.parent()))
  {
    m_oldSmall = itv->smallView();
    m_oldFull = itv->fullView();
    m_oldVisible = itv->smallViewVisible();
  }
  if(auto itv = qobject_cast<const IntervalModel*>(&target))
  {
    m_tgtSmall = itv->smallView();
    m_tgtFull = itv->fullView();
    m_tgtVisible = itv->smallViewVisible();
  }
}

bool ReparentProcess::canMove(
    const Process::ProcessModel& proc, const QObject& target) noexcept
{
  if(proc.parent() == &target)
    return false;
  auto movable = [](const QObject* o) {
    return o && (qobject_cast<const IntervalModel*>(o) || Process::asHost(o));
  };
  if(!movable(proc.parent()) || !movable(&target))
    return false;
  if(Process::ownedByHost(proc))
    return false;
  return !isInside(target, proc);
}

bool ReparentProcess::isInside(const QObject& object, const QObject& container) noexcept
{
  for(auto p = &object; p; p = p->parent())
    if(p == &container)
      return true;
  return false;
}

void ReparentProcess::undo(const score::DocumentContext& ctx) const
{
  auto& src = findObject(m_src, ctx);
  auto& tgt = findObject(m_tgt, ctx);
  Process::ProcessModel* proc{};
  for(auto child : tgt.findChildren<Process::ProcessModel*>(QString{}, Qt::FindDirectChildrenOnly))
    if(child->id() == m_newId)
      proc = child;
  SCORE_ASSERT(proc);
  moveProcess(
      tgt, src, *proc, m_oldId,
      {m_oldPos, m_oldSize, m_oldDuration, m_oldIndex, &m_oldScenes}, false, ctx);
  // Changed there if another one had it.
  proc->metadata().setName(m_oldName);
  proc->metadata().setColor(m_oldColor);
  // What it holds (a host's children) was resized with it.
  if(const auto inner = descendants(*proc); inner.size() == qsizetype(m_innerDurations.size()))
    for(qsizetype i = 0; i < inner.size(); i++)
      resize(*inner[i], m_innerDurations[i]);

  if(auto itv = qobject_cast<IntervalModel*>(&src))
  {
    itv->replaceSmallView(m_oldSmall);
    itv->replaceFullView(m_oldFull);
    itv->setSmallViewVisible(m_oldVisible);
  }
  if(auto itv = qobject_cast<IntervalModel*>(&tgt))
  {
    itv->replaceSmallView(m_tgtSmall);
    itv->replaceFullView(m_tgtFull);
    itv->setSmallViewVisible(m_tgtVisible);
  }
}

void ReparentProcess::redo(const score::DocumentContext& ctx) const
{
  auto& src = findObject(m_src, ctx);
  auto& tgt = findObject(m_tgt, ctx);
  Process::ProcessModel* proc{};
  for(auto child : src.findChildren<Process::ProcessModel*>(QString{}, Qt::FindDirectChildrenOnly))
    if(child->id() == m_oldId)
      proc = child;
  SCORE_ASSERT(proc);

  ProcessPlacement place{.position = m_newPos, .size = m_oldSize};
  TimeVal d;
  if(auto itv = qobject_cast<IntervalModel*>(&tgt))
    d = itv->duration.defaultDuration();
  else if(auto host = Process::asHost(&tgt))
    d = durationIn(host->hostProcess());
  // A parent without a duration yet does not empty the content.
  if(d > TimeVal::zero())
    place.duration = d;
  if(Process::asHost(&tgt) && m_oldSize.isEmpty())
    place.size = QSizeF{100, 100};
  moveProcess(src, tgt, *proc, m_newId, place, true, ctx);
}

void ReparentProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_src << m_tgt << m_oldId << m_newId << m_oldIndex << m_oldScenes << m_oldName << m_oldColor << m_oldPos
    << m_newPos << m_oldSize << m_oldDuration << m_innerDurations << m_oldSmall
    << m_oldFull << m_oldVisible << m_tgtSmall << m_tgtFull << m_tgtVisible;
}

void ReparentProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_src >> m_tgt >> m_oldId >> m_newId >> m_oldIndex >> m_oldScenes >> m_oldName >> m_oldColor >> m_oldPos
      >> m_newPos >> m_oldSize >> m_oldDuration >> m_innerDurations >> m_oldSmall
      >> m_oldFull >> m_oldVisible >> m_tgtSmall >> m_tgtFull >> m_tgtVisible;
}
}
