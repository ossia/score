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
//! or, for Nodal, "Nodes". None is as no list of children: such a preset is
//! one of the host alone.
const rapidjson::Value* savedChildren(const rapidjson::Value& obj) noexcept
{
  if(!obj.IsObject())
    return nullptr;
  for(const char* key : {"Children", "Nodes"})
    if(auto it = obj.FindMember(key);
       it != obj.MemberEnd() && it->value.IsArray() && !it->value.Empty())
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

//! Those of @p cables that are in the document.
Dataflow::SerializedCables
existing(const Dataflow::SerializedCables& cables, const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  Dataflow::SerializedCables ret;
  for(auto& c : cables)
    if(doc.cables.find(c.first) != doc.cables.end())
      ret.push_back(c);
  return ret;
}
}

AddChildProcess::AddChildProcess(
    const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
    const QString& data, QPointF position)
    : AddChildProcess{
          host, key, data, position,
          getStrongId(hostOf(host).childProcesses())}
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
    , m_index{indexOf(hostOf(host), child.id())}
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
  moveLastTo(host, m_index);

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

LoadHostPreset::LoadHostPreset(
    const Process::ProcessModel& proc, Process::Preset preset,
    const score::DocumentContext& ctx)
    : m_path{proc}
    , m_old{proc.savePreset()}
    , m_new{std::move(preset)}
    , m_oldName{proc.metadata()}
    , m_buses{saveBuses({const_cast<Process::ProcessModel*>(&proc)}, ctx)}
{
  auto host = proc.asHost();
  SCORE_ASSERT(host);

  m_newChildren = m_new.data;
  m_new.data = withoutChildren(m_new.data);
  m_old.data = withoutChildren(m_old.data);

  DataStream::Serializer s{&m_oldChildren};
  writeChildren(s, *host);

  // Every cable of the host and of what it hosts, once.
  auto inside = [&](const Path<Process::Port>& port) {
    const QObject* obj = port.try_find(ctx);
    while(obj && !qobject_cast<const Process::ProcessModel*>(obj))
      obj = obj->parent();
    if(obj == &proc)
      return false;
    for(; obj; obj = obj->parent())
      if(obj == &proc)
        return true;
    return false;
  };
  for(auto& c : Dataflow::saveOwnCables(proc, ctx))
  {
    if(inside(c.second.source) || inside(c.second.sink))
      m_oldInnerCables.push_back(std::move(c));
    else
      m_oldOwnCables.push_back(std::move(c));
  }
  for(auto& c : cablesOfChildren(*host, ctx))
    if(!ossia::any_of(m_oldInnerCables, [&](auto& o) { return o.first == c.first; }))
      m_oldChildCables.push_back(std::move(c));

  for(auto& port : proc.inlets())
    m_oldInlets.emplace_back(
        Dataflow::SavedPort{port->name(), port->type(), port->saveData()});
  for(auto& port : proc.outlets())
    m_oldOutlets.emplace_back(
        Dataflow::SavedPort{port->name(), port->type(), port->saveData()});

  const auto json = readJson(m_newChildren);
  m_newCables = presetCables(json, m_path, ctx);
  if(sameChildren(*host, savedChildren(json)))
    for(auto& c : m_oldChildCables)
      if(!inside(c.second.source) || !inside(c.second.sink))
        m_keptCables.push_back(c);
}

void LoadHostPreset::redo(const score::DocumentContext& ctx) const
{
  auto& proc = m_path.find(ctx);
  auto& host = *proc.asHost();

  Dataflow::removeCables(m_oldChildCables, ctx);
  Dataflow::removeCables(m_oldInnerCables, ctx);
  Dataflow::removeCables(m_oldOwnCables, ctx);
  pruneChildren(host, ctx);
  host.childProcesses().clear();

  std::vector<int> inletIds, outletIds;
  for(auto* port : proc.inlets())
    inletIds.push_back(port->id().val());
  for(auto* port : proc.outlets())
    outletIds.push_back(port->id().val());
  proc.loadPreset(m_new);

  // Cables and addresses only: the values are the preset's.
  auto cables = Dataflow::reloadPortsInNewProcess(
      m_oldInlets, m_oldOutlets, m_oldOwnCables, proc, Process::PortLoadDataFlags{}, ctx,
      inletIds, outletIds);
  // The ports got back the list of their cables: those to the children that
  // went away are not there any more.
  forgetCables(proc, m_oldInnerCables, ctx);

  loadHostChildren(readJson(m_newChildren), proc, ctx);
  auto added = m_newCables;
  for(auto& c : m_keptCables)
    if(Dataflow::isValidCable(c.second, ctx))
      added.push_back(c);
  for(auto cable : Dataflow::restoreCablesWithoutTouchingPorts(added, ctx))
    cables.push_back(cable);
  Dataflow::reattachCablesToPorts(cables, ctx);

  proc.inletsChanged();
  proc.outletsChanged();
  Dataflow::notifyAddedCables(cables, ctx);
}

void LoadHostPreset::undo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx, &m_buses};
  auto& proc = m_path.find(ctx);
  auto& host = *proc.asHost();

  // What the redo made, and what it matched again on the host's ports.
  Dataflow::removeCables(existing(m_newCables, ctx), ctx);
  Dataflow::removeCables(existing(m_keptCables, ctx), ctx);
  Dataflow::removeCables(Dataflow::saveOwnCables(proc, ctx), ctx);
  pruneChildren(host, ctx);
  host.childProcesses().clear();

  proc.loadPreset(m_old);
  m_oldName.restore(proc.metadata());

  // The ports are expected back as they were, and get their data back.
  SCORE_ASSERT(m_oldInlets.size() == proc.inlets().size());
  SCORE_ASSERT(m_oldOutlets.size() == proc.outlets().size());
  for(std::size_t i = 0; i < m_oldInlets.size(); i++)
    proc.inlets()[i]->loadData(m_oldInlets[i].data);
  for(std::size_t i = 0; i < m_oldOutlets.size(); i++)
    proc.outlets()[i]->loadData(m_oldOutlets[i].data);

  DataStream::Deserializer s{m_oldChildren};
  readChildren(s, host, ctx);

  // The host's ports list their cables again; the other ends do not.
  auto own = m_oldOwnCables;
  own.insert(own.end(), m_oldInnerCables.begin(), m_oldInnerCables.end());
  auto cables = Dataflow::restoreCablesWithoutTouchingPorts(
      Dataflow::retargetCablesToPorts(own, proc, ctx), ctx);
  for(auto cable : Dataflow::restoreCablesWithoutTouchingPorts(m_oldChildCables, ctx))
    cables.push_back(cable);
  Dataflow::reattachCablesToPorts(cables, ctx);

  proc.inletsChanged();
  proc.outletsChanged();
  Dataflow::notifyAddedCables(cables, ctx);
  restoreBuses(m_buses, ctx);
}

void LoadHostPreset::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_old << m_new << m_oldChildren << m_newChildren << m_oldInlets
    << m_oldOutlets << m_oldOwnCables << m_oldInnerCables << m_oldChildCables
    << m_newCables << m_keptCables << m_oldName.name << m_oldName.label
    << m_oldName.touched << m_buses;
}

void LoadHostPreset::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_old >> m_new >> m_oldChildren >> m_newChildren >> m_oldInlets
      >> m_oldOutlets >> m_oldOwnCables >> m_oldInnerCables >> m_oldChildCables
      >> m_newCables >> m_keptCables >> m_oldName.name >> m_oldName.label
      >> m_oldName.touched >> m_buses;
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

//! Where a moved process goes in its new parent, and how big.
struct Placement
{
  //! In a host, or in an interval's node view; kept if empty.
  std::optional<QPointF> position;
  QSizeF size;
  //! Kept if empty.
  std::optional<TimeVal> duration;
};

void moveTo(
    QObject& src, QObject& tgt, Process::ProcessModel& proc,
    const Id<Process::ProcessModel>& new_id, const Placement& place, bool addSlot,
    const score::DocumentContext& ctx)
{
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
  proc.setSize(place.size);

  if(auto itv = qobject_cast<IntervalModel*>(&tgt))
  {
    AddProcess(*itv, &proc);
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
  }

  Dataflow::loadCables(old_path, score::IDocument::unsafe_path(proc), cables, ctx);
}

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
  moveTo(tgt, src, *proc, m_oldId, {m_oldPos, m_oldSize, m_oldDuration}, false, ctx);
  if(auto host = Process::asHost(&src))
    moveLastTo(*host, m_oldIndex);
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

  Placement place{m_newPos, m_oldSize, {}};
  TimeVal d;
  if(auto itv = qobject_cast<IntervalModel*>(&tgt))
    d = itv->duration.defaultDuration();
  else if(auto host = Process::asHost(&tgt))
    d = durationIn(host->hostProcess());
  // A parent without a duration yet does not empty the content.
  if(d > TimeVal::zero())
    place.duration = d;
  if(Process::asHost(&tgt) && place.size.isEmpty())
    place.size = {100, 100};
  moveTo(src, tgt, *proc, m_newId, place, true, ctx);
}

void ReparentProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_src << m_tgt << m_oldId << m_newId << m_oldIndex << m_oldName << m_oldPos
    << m_newPos
    << m_oldSize << m_oldDuration << m_innerDurations << m_oldSmall << m_oldFull << m_oldVisible << m_tgtSmall
    << m_tgtFull << m_tgtVisible;
}

void ReparentProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_src >> m_tgt >> m_oldId >> m_newId >> m_oldIndex >> m_oldName >> m_oldPos
      >> m_newPos
      >> m_oldSize >> m_oldDuration >> m_innerDurations >> m_oldSmall >> m_oldFull >> m_oldVisible >> m_tgtSmall
      >> m_tgtFull >> m_tgtVisible;
}
}
