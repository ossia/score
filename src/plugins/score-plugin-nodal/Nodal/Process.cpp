#include "Process.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>

#include <Process/Dataflow/UserPorts.hpp>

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

void Model::loadPreset(const Process::Preset& preset)
{
  Scenario::Command::loadHostPresetChildren(*this, preset.data);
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
