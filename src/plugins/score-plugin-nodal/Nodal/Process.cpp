#include "Process.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>

#include <Process/Dataflow/UserPorts.hpp>

#include <Dataflow/Commands/UserPorts.hpp>

#include <EffectSequencer/LaneChain.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <NoteRack/PadEvents.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>


#include <wobjectimpl.h>
W_OBJECT_IMPL(Nodal::Model)
namespace Nodal
{

Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::ProcessModel{duration, id, "NodalProcess", parent}
    , inlet{std::make_unique<Process::AudioInlet>(
          "Audio In", Id<Process::Port>(0), this)}
    , outlet{std::make_unique<Process::AudioOutlet>(
          "Audio Out", Id<Process::Port>(0), this)}
    , m_context{ctx}
{
  metadata().setInstanceName(*this);
  outlet->setPropagate(true);
  init();
}

Model::~Model() { }

const Process::Port* Model::innerPort(const Process::Port& port) const noexcept
{
  if(!m_userPorts.contains(port) && &port != inlet.get() && &port != outlet.get())
    return nullptr;
  const auto block = portsNode(qobject_cast<const Process::Inlet*>(&port));
  return block ? block->find(port.id()) : nullptr;
}

std::span<const Process::PortType> Model::chainedSignals() const noexcept
{
  if(EffectSequencer::sequencerOf(*this))
    return NoteRack::outputTypes;
  return {};
}

bool Model::usesOwnPorts() const noexcept
{
  return !EffectSequencer::sequencerOf(*this) && !NoteRack::isPadGraph(*this);
}

const Process::Port* Model::chainEnd(Process::PortType type, bool input) const noexcept
{
  const auto k = NoteRack::outputIndex(type);
  const auto ports = EffectSequencer::lanePorts(*this);
  const Process::Port* port{};
  if(input)
    port = ports.in[k];
  else
    port = ports.out[k];
  return port ? innerPort(*port) : nullptr;
}

score::Command* Model::makeChainPort(Process::PortType type) const
{
  const auto sequencer = EffectSequencer::sequencerOf(*this);
  return sequencer ? EffectSequencer::nextLanePort(*sequencer, type) : nullptr;
}

score::Command* Model::chainStarted() const
{
  const auto sequencer = EffectSequencer::sequencerOf(*this);
  return sequencer ? EffectSequencer::laneStarted(*sequencer, *this) : nullptr;
}

QString Model::prettyName() const noexcept
{
  if(const auto parent = Process::parentProcess(this))
    if(const auto host = parent->asHost())
      if(auto name = host->childName(*this); !name.isEmpty())
        return name;
  return tr("Nodal Process");
}

void Model::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : this->nodes)
    n.setParentDuration(ExpandMode::Scale, newDuration);
}

void Model::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : this->nodes)
    n.setParentDuration(ExpandMode::GrowShrink, newDuration);
}

void Model::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : this->nodes)
    n.setParentDuration(ExpandMode::GrowShrink, newDuration);
}

void Model::ancestorStartDateChanged()
{
  for(Process::ProcessModel& n : this->nodes)
    n.ancestorStartDateChanged();
}

void Model::ancestorTempoChanged()
{
  for(Process::ProcessModel& n : this->nodes)
    n.ancestorTempoChanged();
}

PortsModel* Model::portsNode(bool inputs) const noexcept
{
  return Nodal::portsNode(nodes, inputs);
}

Model& Model::Ports::nodal() const noexcept
{
  return static_cast<Model&>(m_process);
}

PortsBlock Model::Ports::block(bool input) const noexcept
{
  auto& self = nodal();
  return {self.nodes, self, input, self.m_context};
}

bool Model::Ports::canAdd(bool input, Process::PortType type) const noexcept
{
  return !input || type != Process::PortType::Midi || !NoteRack::isPadGraph(nodal())
         || ossia::none_of(inlets(), [](const Process::Inlet* in) {
              return in->type() == Process::PortType::Midi;
            });
}

Process::Port*
Model::Ports::counterpart(const Process::Port& port) const noexcept
{
  return block(qobject_cast<const Process::Inlet*>(&port)).find(port);
}

const Process::Inlet* Model::Ports::output(
    const QObject&, Process::PortType type) const noexcept
{
  auto& self = nodal();
  const Process::Port* outer = self.outlet.get();
  if(type != Process::PortType::Audio || !self.usesOwnPorts())
    outer = EffectSequencer::lanePorts(self).out[NoteRack::outputIndex(type)];
  return outer ? qobject_cast<const Process::Inlet*>(block(false).find(*outer)) : nullptr;
}

score::Command*
Model::Ports::makeOutput(const QObject& inside, Process::PortType type) const
{
  if(const auto sequencer = EffectSequencer::sequencerOf(nodal()))
    return EffectSequencer::nextLanePort(*sequencer, type);
  return output(inside, type) ? nullptr : makeOutletFor(inside, type, {});
}

void Model::Ports::setOwnPortInside(bool input, bool there)
{
  auto& self = nodal();
  const Process::Port& port = input ? static_cast<const Process::Port&>(*self.inlet)
                                    : static_cast<const Process::Port&>(*self.outlet);
  auto ports = block(input);
  if(!there)
    ports.remove(port);
  else if(!ports.find(port))
    ports.insert(port, port.name(), 0, self.duration());
}

score::Command* Model::Ports::makeOwnPortInside(bool input) const
{
  const auto& self = nodal();
  const Process::Port& port = input ? static_cast<const Process::Port&>(*self.inlet)
                                    : static_cast<const Process::Port&>(*self.outlet);
  if(!self.usesOwnPorts() || block(input).find(port))
    return nullptr;
  return new Dataflow::AddOwnPortInside{self, input};
}

std::vector<Process::UserPorts::NewPort>
Model::Ports::newInletsFor(const QObject& inside) const
{
  auto res = UserPortList::newInletsFor(inside);
  if(const auto own = std::unique_ptr<score::Command>{
         makeOwnPortInside(true)})
    res.insert(res.begin(), {nodal().inlet->name(), [this] { return makeOwnPortInside(true); }});
  return res;
}

std::vector<Process::UserPorts::NewPort>
Model::Ports::newOutletsFor(const QObject& inside) const
{
  auto res = UserPortList::newOutletsFor(inside);
  if(const auto own = std::unique_ptr<score::Command>{
         makeOwnPortInside(false)})
    res.insert(res.begin(), {nodal().outlet->name(), [this] { return makeOwnPortInside(false); }});
  return res;
}

score::Command* Model::Ports::makeInletFor(
    const QObject&, Process::PortType type, QString name) const
{
  if(type == Process::PortType::Audio)
    if(const auto own = makeOwnPortInside(true))
      return own;
  return makeAdd(true, type, std::move(name));
}

score::Command* Model::Ports::makeOutletFor(
    const QObject&, Process::PortType type, QString name) const
{
  if(type == Process::PortType::Audio)
    if(const auto own = makeOwnPortInside(false))
      return own;
  return makeAdd(false, type, std::move(name));
}

std::vector<const Process::Outlet*>
Model::Ports::leavingBy(const Process::Outlet& outlet) const
{
  std::vector<const Process::Outlet*> res;
  const auto inner = contains(outlet) ? counterpart(outlet) : nullptr;
  if(!inner)
    return res;
  for(const auto& path : inner->cables())
  {
    const auto cable = path.try_find(nodal().m_context);
    const auto source = cable ? qobject_cast<const Process::Outlet*>(
                                    cable->source().try_find(nodal().m_context))
                              : nullptr;
    if(!source)
      continue;
    const auto process = qobject_cast<Process::ProcessModel*>(source->parent());
    const auto ports
        = process ? dynamic_cast<const UserPortList*>(process->userPorts()) : nullptr;
    const auto inside
        = ports ? ports->leavingBy(*source) : std::vector<const Process::Outlet*>{};
    if(inside.empty())
      res.push_back(source);
    else
      res.insert(res.end(), inside.begin(), inside.end());
  }
  return res;
}

void Model::Ports::inserted(Process::Port& port)
{
  auto& self = nodal();
  const auto event = NoteRack::isPadGraph(self) ? NoteRack::padEvent(port) : nullptr;
  if(event)
    port.setDescription(event->description);
  connect(&port, &Process::Port::nameChanged, &self, [this, &port](const QString& n) {
    if(auto inner = counterpart(port))
      inner->setName(n);
  });
  if(qobject_cast<Process::Inlet*>(&port))
    EffectSequencer::renameFormerStepPort(port);
  if(self.m_loadingPreset || counterpart(port))
    return;

  const bool input = qobject_cast<Process::Inlet*>(&port);
  const Process::Port& own = input ? static_cast<const Process::Port&>(*self.inlet)
                                   : static_cast<const Process::Port&>(*self.outlet);
  // After the one that the process has by itself
  auto ports = block(input);
  ports.insert(
      port, port.name(), position(port) + int(ports.find(own) != nullptr),
      self.duration());
}

void Model::Ports::removed(Process::Port& port)
{
  auto& self = nodal();
  QObject::disconnect(&port, nullptr, &self, nullptr);
  block(qobject_cast<Process::Inlet*>(&port)).remove(port);
}

QByteArray Model::Ports::saveCounterpart(const Process::Port& port) const
{
  return block(qobject_cast<const Process::Inlet*>(&port)).save(port);
}

void Model::Ports::loadCounterpart(bool input, int position, const QByteArray& data)
{
  block(input).load(data);
}

void Model::loadPreset(const Process::Preset& preset)
{
  const auto json = readJson(preset.data);
  if(!json.IsObject())
    return;

  m_loadingPreset = true;
  m_userPorts.replaceFromPreset(json);
  m_loadingPreset = false;
  Scenario::Command::loadHostPresetChildren(*this, preset.data);
  for(const auto port : m_userPorts.inlets())
  {
    EffectSequencer::renameFormerStepPort(*port);
    if(const auto inner = m_userPorts.counterpart(*port))
      EffectSequencer::renameFormerStepPort(*inner);
  }
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  // Other nodes take their cables with them
  return !Scenario::Command::hostPresetKeepsChildren(*this, preset);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  std::vector<const Process::ProcessModel*> vp{this};
  std::vector<Path<Process::ProcessModel>> vpath{*this};
  const auto& ctx = score::IDocument::documentContext(*this);

  JSONReader r;
  r.stream.StartObject();
  r.obj["Nodes"] = this->nodes;
  r.obj["Cables"] = Process::cablesToCopy(vp, vpath, ctx);
  if(!m_userPorts.empty())
  {
    r.stream.Key("Ports");
    r.stream.StartObject();
    m_userPorts.write(r);
    r.stream.EndObject();
  }
  r.stream.EndObject();

  p.data = r.toByteArray();
  return p;
}
}

template <>
void DataStreamReader::read(const Nodal::Model& proc)
{
  // Ports
  m_stream << *proc.inlet << *proc.outlet;
  proc.m_userPorts.write(*this);

  // Nodes
  m_stream << (int32_t)proc.nodes.size();
  for(const auto& node : proc.nodes)
    readFrom(node);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Nodal::Model& process)
{
  // Ports
  process.inlet = Process::load_audio_inlet(*this, &process);
  process.outlet = Process::load_audio_outlet(*this, &process);
  process.m_userPorts.load(*this);

  // Nodes
  auto& pl = components.interfaces<Process::ProcessFactoryList>();
  int32_t process_count = 0;
  m_stream >> process_count;
  for(; process_count-- > 0;)
  {
    auto proc = deserialize_interface(pl, *this, process.m_context, &process);
    if(proc)
    {
      process.nodes.add(proc);
    }
    else
    {
      SCORE_TODO;
    }
  }
  checkDelimiter();
}

template <>
void JSONReader::read(const Nodal::Model& proc)
{
  obj["Nodes"] = proc.nodes;
  obj["Inlet"] = *proc.inlet;
  obj["Outlet"] = *proc.outlet;
  if(!proc.m_userPorts.empty())
  {
    stream.Key("Ports");
    stream.StartObject();
    proc.m_userPorts.write(*this);
    stream.EndObject();
  }
}

template <>
void JSONWriter::write(Nodal::Model& proc)
{
  {
    JSONWriter writer{obj["Inlet"]};
    proc.inlet = Process::load_audio_inlet(writer, &proc);
  }
  {
    JSONWriter writer{obj["Outlet"]};
    proc.outlet = Process::load_audio_outlet(writer, &proc);
  }
  if(auto ports = obj.tryGet("Ports"); ports && ports->obj.IsObject())
  {
    JSONWriter writer{*ports};
    proc.m_userPorts.load(writer);
  }

  auto& pl = components.interfaces<Process::ProcessFactoryList>();
  const auto& nodes = obj["Nodes"].toArray();
  for(const auto& json_vref : nodes)
  {
    JSONObject::Deserializer deserializer{json_vref};
    auto p = deserialize_interface(pl, deserializer, proc.m_context, &proc);
    if(p)
      proc.nodes.add(p);
    else
      SCORE_TODO;
  }
}
