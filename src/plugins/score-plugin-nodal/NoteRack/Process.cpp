#include "Process.hpp"

#include <State/ValueSerialization.hpp>

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/Volume.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>

#include <Nodal/GraphName.hpp>
#include <Nodal/Process.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/math/safe_math.hpp>

#include <Nodal/SavedEnum.hpp>
#include <NoteRack/PadEvents.hpp>
#include <NoteRack/PadPorts.hpp>

#include <QScopedValueRollback>

#include <wobjectimpl.h>
W_OBJECT_IMPL(NoteRack::Model)

namespace NoteRack
{
static float sane(float v, float def, float lo, float hi) noexcept
{
  return ossia::safe_isfinite(v) ? std::clamp(v, lo, hi) : def;
}

void normalize(Pad& p) noexcept
{
  p.pan = sane(p.pan, 0.f, -1.f, 1.f);
  p.volume = Process::boundedVolume(p.volume);
  p.note &= 0x7F;
  p.notesAbove &= 0x7F;
  if(p.sends)
    *p.sends &= 0x7F;
  if(p.gate)
    p.gate = std::min(*p.gate, Gate::Toggle);
}

QString noteName(int note)
{
  static constexpr const char* names[12]
      = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return QString::fromLatin1(names[note % 12]) + QString::number(note / 12 - 1);
}

QString notesName(const Pad& p)
{
  return p.lastNote() > p.note
             ? QStringLiteral("%1 - %2").arg(noteName(p.note), noteName(p.lastNote()))
             : noteName(p.note);
}

std::vector<Pad> cutEachOther(std::vector<Pad> pads, int32_t pad)
{
  const auto it = ossia::find_if(pads, [&](const Pad& p) { return p.id == pad; });
  if(it == pads.end())
    return pads;
  auto group = it->cuts;
  group.push_back(pad);
  for(auto& p : pads)
    if(ossia::contains(group, p.id))
      for(const auto other : group)
        if(other != p.id && !ossia::contains(p.cuts, other))
          p.cuts.push_back(other);
  return pads;
}

QString gateName(Gate g)
{
  return g == Gate::Toggle ? Model::tr("Toggle") : Model::tr("Hold");
}

bool isEnabled(const std::vector<Pad>& pads, const Pad& p) noexcept
{
  return !p.mute && (p.solo || !ossia::any_of(pads, [](auto& o) { return o.solo; }));
}

Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::ProcessModel{duration, id, Metadata<ObjectKey_k, Model>::get(), parent}
    , inlet{std::make_unique<Process::MidiInlet>("MIDI In", Id<Process::Port>(0), this)}
    , m_context{ctx}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model()
{
  m_propagation.clear();
}

std::optional<int64_t> Model::pictureRank(const QObject& object) const noexcept
{
  const auto it
      = ossia::find_if(m_pads, [&](const auto& l) { return graph(l) == &object; });
  if(it == m_pads.end())
    return std::nullopt;
  return it - m_pads.begin();
}

void Model::init()
{
  m_inlets.push_back(inlet.get());
  sanitize();
  m_ports.attach();
  nodes.mutable_added.connect<&Model::childAdded>(this);
  nodes.removed.connect<&Model::childRemoved>(this);
  for(auto& p : m_pads)
    if(const auto g = graph(p))
    {
      p.name = Nodal::GraphNames::loaded(*g, p.name);
      m_names.keep(*g, p.name);
    }
  for(auto& child : nodes)
    watch(child);
  m_ports.readNames();
  m_ports.makeSpares();
  // What propagates may never have had one
  if(!m_ports.main(Process::PortType::Audio) && makes(Process::PortType::Audio))
    m_ports.updateMain(true);
}

void Model::watch(Process::ProcessModel& child)
{
  connect(&child, &Process::ProcessModel::outletsChanged, this, &Model::updateOutlets);
  connect(
      &child, &Process::ProcessModel::prettyNameChanged, this, &Model::updateNames);
  con(child.metadata(), &score::ModelMetadata::NameChanged, this,
      [this, &child] { graphRenamed(child); });
  if(child.asHost())
    m_propagation.push_back(std::make_unique<Nodal::PropagationWatch>(
        child,
        [this, &child] {
          updatePropagation();
          child.prettyNameChanged();
        },
        [&child] { child.prettyNameChanged(); }));
}

void Model::updatePropagation()
{
  updateOutlets();
  propagationChanged();
}

void Model::sanitize()
{
  if(std::ssize(m_pads) > maxPads)
    m_pads.resize(maxPads);
  for(auto& p : m_pads)
    normalize(p);
}

void Model::childAdded(Process::ProcessModel& child)
{
  watch(child);
  updateOutlets();
}

void Model::childRemoved(const Process::ProcessModel& child)
{
  ossia::remove_erase_if(
      m_propagation, [&](const auto& w) { return &w->graph() == &child; });
  updateOutlets();
}

void Model::updateOutlets()
{
  if(holdsPorts())
    return;
  m_ports.updateMain();
  m_ports.updateNames();
}

void Model::padsRenamed(const std::vector<Pad>& before)
{
  for(const auto& p : m_pads)
  {
    const auto g = graph(p);
    if(!g)
      continue;
    // One that comes back has its graph as it was
    const auto old = ossia::find_if(before, [&](auto& o) { return o.id == p.id; });
    if(old != before.end() && old->name != p.name)
    {
      {
        const QScopedValueRollback naming{m_naming, true};
        m_names.give(*g, p.name);
      }
      g->prettyNameChanged();
    }
    m_names.keep(*g, p.name);
  }
}

void Model::graphRenamed(const Process::ProcessModel& graph)
{
  if(m_naming)
    return;
  const auto it = ossia::find_if(m_pads, [&](auto& p) { return p.graph == graph.id(); });
  if(it == m_pads.end())
    return;
  auto name = m_names.own(graph);
  m_names.keep(graph, name);
  if(name == it->name)
    return;
  it->name = std::move(name);
  // What listened to it asked before the pad had it
  if(const auto g = this->graph(*it))
    g->prettyNameChanged();
  padsChanged();
}

void Model::updateNames()
{
  if(!holdsPorts())
    m_ports.updateNames();
}

void Model::updateDemand()
{
  if(!holdsPorts())
    m_ports.updateDemand();
}

const Process::Port*
Model::portOnDemand(Process::PortType type, bool input) const noexcept
{
  return input ? nullptr : m_ports.onDemand(type);
}

void Model::updatePorts()
{
  m_ports.sort();
  m_ports.updateMain(true);
  m_ports.updateDemand();
  m_ports.readNames();
}

const Pad* Model::pad(int32_t id) const noexcept
{
  const auto it = ossia::find_if(m_pads, [&](auto& p) { return p.id == id; });
  return it != m_pads.end() ? &*it : nullptr;
}

Process::ProcessModel* Model::graph(const Pad& p) const noexcept
{
  if(!p.graph)
    return nullptr;
  const auto it = nodes.find(*p.graph);
  return it != nodes.end() ? &*it : nullptr;
}

QString Model::childName(const Process::ProcessModel& graph) const
{
  const auto it = ossia::find_if(m_pads, [&](auto& p) { return p.graph == graph.id(); });
  return it != m_pads.end() ? padName(*it) : QString{};
}

bool Model::showChild(const Process::ProcessModel& graph) const
{
  const auto it = ossia::find_if(
      m_pads, [&](const auto& p) { return this->graph(p) == &graph; });
  if(it == m_pads.end())
    return false;
  setShownPad(it->id);
  return true;
}

const Process::ProcessModel* Model::shownChild() const noexcept
{
  const auto p = pad(m_shownPad);
  return p ? graph(*p) : nullptr;
}

bool Model::isEmpty(const Pad& p) const
{
  const Process::ProcessModel* process = graph(p);
  const auto nodal = qobject_cast<const Nodal::Model*>(process);
  return !process
         || (nodal && ossia::all_of(nodal->nodes, [&](auto& child) {
              return nodal->ownsChild(child);
            }));
}

QString Model::padName(const Pad& p) const
{
  if(!p.name.isEmpty())
    return p.name;
  const Process::ProcessModel* process = graph(p);
  if(!process)
    return tr("(empty)");
  if(auto nodal = qobject_cast<const Nodal::Model*>(process))
  {
    auto it = p.source ? nodal->nodes.find(*p.source) : nodal->nodes.end();
    if(it == nodal->nodes.end())
      it = ossia::find_if(
          nodal->nodes, [&](auto& child) { return !nodal->ownsChild(child); });
    if(it == nodal->nodes.end())
      return tr("(empty)");
    process = &*it;
  }
  return Process::titleOf(*process);
}

int32_t Model::newPadId() const noexcept
{
  int32_t id = 0;
  for(auto& p : m_pads)
  {
    id = std::max(id, p.id);
    for(int32_t c : p.cuts)
      id = std::max(id, c);
  }
  return id + 1;
}

static uint8_t firstNote(int from, auto isFree) noexcept
{
  for(int i = 0; i < 128; i++)
    if(const auto n = uint8_t((from + i) & 0x7F); isFree(n))
      return n;
  return uint8_t(from & 0x7F);
}

uint8_t Model::freePlace(int from) const noexcept
{
  return firstNote(from, [this](uint8_t n) {
    return !ossia::any_of(m_pads, [n](auto& p) { return p.note == n; });
  });
}

uint8_t Model::freeNote() const noexcept
{
  constexpr int first = 36;
  const auto n = firstNote(first, [this](uint8_t n) {
    return !ossia::any_of(
        m_pads, [n](auto& p) { return p.note <= n && n <= p.lastNote(); });
  });
  // They have them all: over one of them then
  return n == first ? freePlace(first) : n;
}

Scenario::CellGrid Model::cellGrid() const
{
  using Cells = Scenario::CellGrid;
  Cells res{.smallest = {4, 4}, .largest = {18, 12}};
  // The banks that have pads, side by side
  std::array<int, banks> at;
  at.fill(-1);
  for(const auto& p : m_pads)
    at[bankOf(p.note)] = 0;
  for(int& column : at)
    if(column == 0)
    {
      column = res.columns + (res.columns > 0);
      res.columns = column + 4;
    }
  res.cells.resize(res.columns * 4);
  for(int column : at)
    if(column >= 0)
      for(int place = 0; place < 16; place++)
        res.cells[place / 4 * res.columns + column + place % 4]
            = {Cells::Off};
  for(const auto& p : m_pads)
  {
    const int place = ((p.note + 124) & 0x7F) % 16;
    if(isEmpty(p))
      continue;
    // From the bottom, as in the rack
    res.cells[(3 - place / 4) * res.columns + at[bankOf(p.note)] + place % 4]
        = {Cells::On, isEnabled(m_pads, p)};
  }
  return res;
}

void Model::onCellGridChanged(QObject& context, std::function<void()> f) const
{
  connect(this, &Model::padsChanged, &context, f);
  // Also when a process enters or leaves the graph of a pad
  connect(this, &Model::propagationChanged, &context, f);
}

bool Model::makes(const Pad& p, Process::PortType type) const
{
  const auto g = graph(p);
  return g
         && (!padPorts(*g).of(type).empty()
             || (type == Process::PortType::Audio && Nodal::propagatesAudio(*g)));
}

bool Model::makes(Process::PortType type) const
{
  return ossia::any_of(m_pads, [&](const Pad& p) { return makes(p, type); });
}

void Model::setGate(Gate g)
{
  if(std::exchange(m_gate, g) != g)
    gateChanged(g);
}

void Model::setPads(std::vector<Pad> pads)
{
  if(std::ssize(pads) > maxPads)
    pads.resize(maxPads);
  for(auto& p : pads)
    normalize(p);
  if(pads == m_pads)
    return;
  const auto before = std::exchange(m_pads, std::move(pads));
  padsRenamed(before);
  if(!holdsPorts())
  {
    m_ports.sort();
    m_ports.updateMain();
    m_ports.updateNames();
  }
  padsChanged();
}

bool Model::play(int32_t id, uint8_t velocity) const
{
  if(!m_isPlaying || !pad(id))
    return false;
  playAsked(id, std::min<uint8_t>(velocity, 127));
  return true;
}

void Model::setLights(bool playing, Lights lights)
{
  if(playing == m_isPlaying && lights == m_lights)
    return;
  m_isPlaying = playing;
  m_lights = std::move(lights);
  lightsChanged();
}

void Model::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : nodes)
    n.setParentDuration(ExpandMode::Scale, newDuration);
}

void Model::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : nodes)
    n.setParentDuration(ExpandMode::GrowShrink, newDuration);
}

void Model::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDurationAndGrow(newDuration);
}

void Model::ancestorStartDateChanged()
{
  for(Process::ProcessModel& n : nodes)
    n.ancestorStartDateChanged();
}

void Model::ancestorTempoChanged()
{
  for(Process::ProcessModel& n : nodes)
    n.ancestorTempoChanged();
}

void Model::loadPreset(const Process::Preset& preset)
{
  const auto json = readJson(preset.data);
  if(!json.IsObject())
    return;

  const HoldPorts hold{*this};
  const JSONWriter w{json};
  std::vector<Pad> pads;
  if(auto v = w.obj.tryGet("Pads"))
    pads <<= *v;
  m_ports.loadPreset(json);
  Scenario::Command::loadHostPresetChildren(*this, preset.data);
  setPads(std::move(pads));
  if(auto v = w.obj.tryGet("Gate"))
    setGate(Nodal::savedEnum(*v, Gate::Hold));
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  return !Scenario::Command::hostPresetKeepsChildren(*this, preset)
         || !m_ports.sameAsPreset(readJson(preset.data));
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  const std::vector<const Process::ProcessModel*> vp{this};
  const std::vector<Path<Process::ProcessModel>> vpath{*this};
  const auto& ctx = score::IDocument::documentContext(*this);

  JSONReader r;
  r.stream.StartObject();
  r.obj["Pads"] = m_pads;
  r.obj["Gate"] = magic_enum::enum_name(m_gate);
  r.obj["Nodes"] = this->nodes;
  r.obj["Cables"] = Process::cablesToCopy(vp, vpath, ctx);
  if(!m_ports.empty())
  {
    r.stream.Key("Ports");
    r.stream.StartObject();
    m_ports.write(r);
    r.stream.EndObject();
  }
  r.stream.EndObject();

  p.data = r.toByteArray();
  return p;
}
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void DataStreamReader::read(const NoteRack::Pad& p)
{
  m_stream << p.id << p.pan << p.volume << p.graph << p.source << p.cuts << p.name
           << p.color << p.backTo << p.note << p.notesAbove << p.sends << p.gate << p.mute << p.solo
           << p.cutsItself << p.runsFreely;
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void DataStreamWriter::write(NoteRack::Pad& p)
{
  m_stream >> p.id >> p.pan >> p.volume >> p.graph >> p.source >> p.cuts >> p.name
      >> p.color >> p.backTo >> p.note >> p.notesAbove >> p.sends >> p.gate >> p.mute >> p.solo >> p.cutsItself
      >> p.runsFreely;
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void JSONReader::read(const NoteRack::Pad& p)
{
  stream.StartObject();
  obj["Id"] = p.id;
  if(p.graph)
    obj["Graph"] = *p.graph;
  if(p.source)
    obj["Source"] = *p.source;
  if(!p.cuts.empty())
    obj["Cuts"] = p.cuts;
  if(!p.name.isEmpty())
    obj["Name"] = p.name;
  if(p.color != score::ColorRef{})
    obj["Color"] = p.color.name();
  if(p.backTo.valid())
    obj["BackTo"] = p.backTo;
  obj["Note"] = int(p.note);
  if(p.notesAbove > 0)
    obj["NotesAbove"] = int(p.notesAbove);
  if(p.sends)
    obj["Sends"] = int(*p.sends);
  obj["Pan"] = p.pan;
  obj["Volume"] = p.volume;
  if(p.gate)
    obj["Gate"] = magic_enum::enum_name(*p.gate);
  obj["Mute"] = p.mute;
  obj["Solo"] = p.solo;
  obj["CutsItself"] = p.cutsItself;
  obj["RunsFreely"] = p.runsFreely;
  stream.EndObject();
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void JSONWriter::write(NoteRack::Pad& p)
{
  const auto number = [this](const auto& key, int def) {
    const auto v = obj.tryGet(key);
    return v ? std::clamp(v->toInt(), 0, 127) : def;
  };
  p.id = obj["Id"].toInt();
  const auto id = [this](const auto& key, OptionalId<Process::ProcessModel>& to) {
    if(auto v = obj.tryGet(key))
      to = Id<Process::ProcessModel>{v->toInt()};
  };
  id("Graph", p.graph);
  id("Source", p.source);
  if(auto v = obj.tryGet("Cuts"))
    p.cuts <<= *v;
  if(auto v = obj.tryGet("Name"))
    p.name = v->toString();
  if(auto v = obj.tryGet("Color"))
    if(const auto c = score::ColorRef::ColorFromString(v->toString()))
      p.color = *c;
  if(auto v = obj.tryGet("BackTo"))
    p.backTo <<= *v;
  p.note = number("Note", p.note);
  p.notesAbove = number("NotesAbove", 0);
  if(obj.tryGet("Sends"))
    p.sends = number("Sends", p.note);
  if(auto v = obj.tryGet("Pan"))
    p.pan = v->toDouble();
  if(auto v = obj.tryGet("Volume"))
    p.volume = v->toDouble();
  if(auto v = obj.tryGet("Gate"))
    p.gate = Nodal::savedEnum(*v, NoteRack::Gate::Hold);
  if(auto v = obj.tryGet("Mute"))
    p.mute = v->toBool();
  if(auto v = obj.tryGet("Solo"))
    p.solo = v->toBool();
  if(auto v = obj.tryGet("CutsItself"))
    p.cutsItself = v->toBool();
  if(auto v = obj.tryGet("RunsFreely"))
    p.runsFreely = v->toBool();
}

template <>
void DataStreamReader::read(const NoteRack::Model& proc)
{
  m_stream << *proc.inlet << proc.m_pads << proc.m_padsPart << proc.m_gate;
  proc.m_ports.write(*this);
  m_stream << (int32_t)proc.nodes.size();
  for(const auto& node : proc.nodes)
    readFrom(node);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(NoteRack::Model& proc)
{
  proc.inlet = Process::load_midi_inlet(*this, &proc);
  m_stream >> proc.m_pads >> proc.m_padsPart >> proc.m_gate;
  proc.m_ports.load(*this);

  auto& pl = components.interfaces<Process::ProcessFactoryList>();
  int32_t count = 0;
  m_stream >> count;
  for(; count-- > 0;)
  {
    if(auto p = deserialize_interface(pl, *this, proc.m_context, &proc))
      proc.nodes.add(p);
    else
      SCORE_TODO;
  }
  checkDelimiter();
}

template <>
void JSONReader::read(const NoteRack::Model& proc)
{
  obj["Inlet"] = *proc.inlet;
  obj["Pads"] = proc.m_pads;
  if(proc.m_gate != NoteRack::Gate::Hold)
    obj["Gate"] = magic_enum::enum_name(proc.m_gate);
  if(proc.m_padsPart > 0.)
    obj["PadsPart"] = proc.m_padsPart;
  if(!proc.m_ports.empty())
  {
    stream.Key("Ports");
    stream.StartObject();
    proc.m_ports.write(*this);
    stream.EndObject();
  }
  obj["Nodes"] = proc.nodes;
}

template <>
void JSONWriter::write(NoteRack::Model& proc)
{
  {
    JSONWriter writer{obj["Inlet"]};
    proc.inlet = Process::load_midi_inlet(writer, &proc);
  }
  if(auto v = obj.tryGet("Pads"))
    proc.m_pads <<= *v;
  if(auto v = obj.tryGet("Gate"))
    proc.m_gate = Nodal::savedEnum(*v, NoteRack::Gate::Hold);
  if(auto v = obj.tryGet("PadsPart"))
    proc.setPadsPart(v->toDouble());
  if(auto ports = obj.tryGet("Ports"); ports && ports->obj.IsObject())
  {
    JSONWriter writer{*ports};
    proc.m_ports.load(writer);
  }

  auto& pl = components.interfaces<Process::ProcessFactoryList>();
  for(const auto& json : obj["Nodes"].toArray())
  {
    JSONObject::Deserializer des{json};
    if(auto p = deserialize_interface(pl, des, proc.m_context, &proc))
      proc.nodes.add(p);
    else
      SCORE_TODO;
  }
}
