// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/TimeValue.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Interval/IntervalPorts.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONValueVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/std/Optional.hpp>

static_assert(is_template<Scenario::Rack>::value);
static_assert(is_template<Scenario::FullRack>::value);

static void addLoaded(Scenario::IntervalModel& interval, Process::ProcessModel* proc)
{
  const auto color = proc->metadata().getColor();
  interval.processes.add(proc);
  proc->metadata().setColor(color);
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void
DataStreamReader::read(const ossia::time_signature& slot)
{
  m_stream << slot.upper << slot.lower;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamWriter::write(ossia::time_signature& slot)
{
  m_stream >> slot.upper >> slot.lower;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONReader::read(const ossia::time_signature& slot)
{
  stream.StartArray();
  stream.Int(slot.upper);
  stream.Int(slot.lower);
  stream.EndArray();
}
template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONWriter::write(ossia::time_signature& slot)
{
  const auto& arr = base.GetArray();
  slot.upper = arr[0].GetInt();
  slot.lower = arr[1].GetInt();
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamReader::read(const Scenario::Slot& slot)
{
  m_stream << slot.processes << slot.frontProcess << slot.height << slot.nodal;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamWriter::write(Scenario::Slot& slot)
{
  m_stream >> slot.processes >> slot.frontProcess >> slot.height >> slot.nodal;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONReader::read(const Scenario::Slot& slot)
{
  stream.StartObject();
  obj[strings.Processes] = slot.processes;
  obj[strings.Process] = slot.frontProcess;
  obj[strings.Height] = slot.height;
  obj["Nodal"] = slot.nodal;
  stream.EndObject();
}
template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONWriter::write(Scenario::Slot& slot)
{
  slot.processes <<= obj[strings.Processes];
  slot.frontProcess <<= obj[strings.Process];
  slot.height = obj[strings.Height].toDouble();
  assign_with_default(slot.nodal, obj.tryGet("Nodal"), false);
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamReader::read(const Scenario::FullSlot& slot)
{
  m_stream << slot.process << slot.nodal;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamWriter::write(Scenario::FullSlot& slot)
{
  m_stream >> slot.process >> slot.nodal;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONReader::read(const Scenario::FullSlot& slot)
{
  stream.StartObject();
  obj[strings.Process] = slot.process;
  obj["Nodal"] = slot.nodal;
  stream.EndObject();
}
template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONWriter::write(Scenario::FullSlot& slot)
{
  slot.process <<= obj[strings.Process];
  assign_with_default(slot.nodal, obj.tryGet("Nodal"), false);
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamReader::read(const Scenario::SlotPath& slot)
{
  m_stream << slot.interval << slot.index << slot.full_view;
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void DataStreamWriter::write(Scenario::SlotPath& slot)
{
  m_stream >> slot.interval >> slot.index >> slot.full_view;
}

static std::pair<Process::Inlets, Process::Outlets>
usedPorts(const Scenario::IntervalModel& interval)
{
  std::pair<Process::Inlets, Process::Outlets> res;
  for(const auto& p : interval.otherInlets)
    if(p && Scenario::isUsed(*p))
      res.first.push_back(p.get());
  for(const auto& p : interval.otherOutlets)
    if(p && Scenario::isUsed(*p))
      res.second.push_back(p.get());
  return res;
}

//! Each at the place of its type
static void takePorts(
    Scenario::IntervalModel& interval, const Process::Inlets& ins,
    const Process::Outlets& outs)
{
  using enum Process::PortType;
  static constexpr Process::PortType types[]{Midi, Texture, Geometry};
  const auto take = [](auto& to, auto* port) {
    const auto it = ossia::find(types, port->type());
    if(it != std::end(types) && !to[it - std::begin(types)])
      to[it - std::begin(types)].reset(port);
    else
      delete port;
  };
  for(auto p : ins)
    take(interval.otherInlets, p);
  for(auto p : outs)
    take(interval.otherOutlets, p);
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void
DataStreamReader::read(const Scenario::IntervalModel& interval)
{
  insertDelimiter();
  m_stream << interval.m_graphal;
  if(interval.m_graphal)
  {
    m_stream << interval.duration << interval.m_startState << interval.m_endState
             << interval.m_date << interval.m_heightPercentage;
    return;
  }

  // Ports
  m_stream << *interval.inlet << *interval.outlet;

  // Processes
  m_stream << (int32_t)interval.processes.size();
  for(const auto& process : interval.processes)
  {
    readFrom(process);
  }

  // Racks
  m_stream << interval.m_smallView << interval.m_fullView;

  // Common data

  m_stream << interval.m_signatures << interval.duration << interval.m_startState
           << interval.m_endState

           << interval.m_date << interval.m_heightPercentage
           << interval.m_nodalFullViewSlotHeight << interval.m_quantRate
           << interval.m_zoom << interval.m_center << interval.m_nodalOffset
           << interval.m_nodalScale << interval.m_nodalCenter << interval.m_viewMode
           << interval.m_smallViewShown << interval.m_hasSignature
           << bool(interval.m_viewModeSettled) << interval.m_muted << interval.m_soloed
           << interval.m_exclusiveGroup << interval.m_scriptable;

  m_stream << bool(interval.m_ownScenes) << bool(interval.m_scenes);
  if(interval.m_scenes)
    m_stream << *interval.m_scenes;
  for(const auto& scene : interval.m_sceneModels)
    m_stream << scene->id() << scene->processes;
  {
    const auto [ins, outs] = usedPorts(interval);
    Process::readPorts(*this, ins, outs);
  }

  insertDelimiter();
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void
DataStreamWriter::write(Scenario::IntervalModel& interval)
{
  checkDelimiter();
  bool gr{};
  m_stream >> gr;
  if((interval.m_graphal = gr))
  {
    m_stream >> interval.duration >> interval.m_startState >> interval.m_endState
        >> interval.m_date >> interval.m_heightPercentage;
    return;
  }

  // Ports
  interval.inlet = Process::load_audio_inlet(*this, &interval);
  interval.outlet = Process::load_audio_outlet(*this, &interval);

  // Processes
  int32_t process_count;
  m_stream >> process_count;

  auto& pl = components.interfaces<Process::ProcessFactoryList>();
  // Adds in stream order: EntityMap::add() appends, so the container ends up
  // in exactly the order the writer wrote -- the same order the JSON reader
  // below produces.
  for(; process_count-- > 0;)
  {
    auto proc = deserialize_interface(pl, *this, interval.context(), &interval);
    // TODO why isn't AddProcess used here ?!
    if(proc)
      addLoaded(interval, proc);
    else
      SCORE_TODO;
  }

  // Rackes
  m_stream >> interval.m_smallView >> interval.m_fullView;

  // Common data
  Scenario::IntervalModel::ViewMode vm{Scenario::IntervalModel::ViewMode::Temporal};
  bool sv{};
  bool hs{};
  bool settled{};
  bool muted{};
  bool soloed{};
  m_stream >> interval.m_signatures >> interval.duration >> interval.m_startState
      >> interval.m_endState

      >> interval.m_date >> interval.m_heightPercentage
      >> interval.m_nodalFullViewSlotHeight >> interval.m_quantRate >> interval.m_zoom
      >> interval.m_center >> interval.m_nodalOffset >> interval.m_nodalScale
      >> interval.m_nodalCenter >> vm >> sv >> hs >> settled >> muted >> soloed
      >> interval.m_exclusiveGroup >> interval.m_scriptable;
  interval.m_viewMode = vm;
  interval.m_smallViewShown = sv;
  interval.m_hasSignature = hs;
  interval.m_viewModeSettled = settled;
  interval.m_muted = muted;
  interval.m_liveMuted = muted;
  interval.m_soloed = soloed;

  bool own{}, scenes{};
  m_stream >> own >> scenes;
  interval.m_ownScenes = own;
  if(scenes)
  {
    interval.m_scenes = std::make_unique<Process::SceneSettings>();
    m_stream >> *interval.m_scenes;
  }
  interval.updateSceneModels();
  for(std::size_t i = 0; i < interval.m_sceneModels.size(); i++)
  {
    Id<Scenario::SceneModel> id;
    m_stream >> id;
    auto& scene = *interval.sceneModel(Id<Process::Scene>{id.val()});
    EntityMapSerializer::writeTo<Process::ProcessFactoryList>(
        *this, scene.processes, interval.context(), &scene);
  }
  {
    Process::Inlets ins;
    Process::Outlets outs;
    Process::writePorts(
        *this, components.interfaces<Process::PortFactoryList>(), ins, outs, &interval);
    takePorts(interval, ins, outs);
  }
  interval.makeOtherPorts();

  checkDelimiter();
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void
JSONReader::read(const Scenario::IntervalModel& interval)
{
  if(interval.graphal())
  {
    obj["Graphal"] = true;
    readFrom(interval.duration);
    obj[strings.StartState] = interval.m_startState;
    obj[strings.EndState] = interval.m_endState;

    obj[strings.StartDate] = interval.m_date;
    obj[strings.HeightPercentage] = interval.m_heightPercentage;
    return;
  }

  // Ports
  obj["Inlet"] = *interval.inlet;
  obj["Outlet"] = *interval.outlet;

  if(const auto [ins, outs] = usedPorts(interval); !ins.empty() || !outs.empty())
  {
    stream.Key("OtherPorts");
    stream.StartObject();
    Process::readPorts(*this, ins, outs);
    stream.EndObject();
  }

  // Processes
  obj[strings.Processes] = interval.processes;

  // Rackes
  obj[strings.SmallViewRack] = interval.smallView();
  obj[strings.FullViewRack] = interval.fullView();

  // Common data

  // The fields will go in the same level as the
  // rest of the interval
  readFrom(interval.duration);

  obj["Signatures"] = interval.m_signatures;

  obj[strings.StartState] = interval.m_startState;
  obj[strings.EndState] = interval.m_endState;

  obj[strings.StartDate] = interval.m_date;
  obj[strings.HeightPercentage] = interval.m_heightPercentage;
  // 0: as tall as the small view's nodal slot. NodalSlotHeight is what
  // documents stored before: it is only read.
  obj["NodalFullViewHeight"] = interval.m_nodalFullViewSlotHeight;
  obj["QuantizationRate"] = interval.m_quantRate;

  obj[strings.Zoom] = interval.m_zoom;
  obj[strings.Center] = interval.m_center;
  // NodalOffset is what documents stored before NodalCenter; it is only read.
  if(interval.m_nodalCenter)
    obj["NodalCenter"] = *interval.m_nodalCenter;
  else if(interval.m_nodalOffset != QPointF{})
    obj["NodalOffset"] = interval.m_nodalOffset;
  if(interval.m_nodalScale != 1.0)
    obj["NodalScale"] = interval.m_nodalScale;
  obj["ViewMode"] = (int)interval.m_viewMode;
  if(interval.m_viewModeSettled)
    obj["ViewModeSettled"] = true;
  obj[strings.SmallViewShown] = interval.m_smallViewShown;

  obj["HasSignature"] = interval.m_hasSignature;
  if(interval.m_muted)
    obj["Muted"] = true;
  if(interval.m_soloed)
    obj["Soloed"] = true;
  if(interval.m_exclusiveGroup >= 0)
    obj["ExclusiveGroup"] = interval.m_exclusiveGroup;
  if(interval.m_scriptable)
    obj["Scriptable"] = true;
  obj["OwnScenes"] = bool(interval.m_ownScenes);
  if(const auto s = interval.sceneSettings(); s && *s != Process::SceneSettings{})
    obj["Scenes"] = *s;
  if(ossia::any_of(
         interval.m_sceneModels, [](const auto& s) { return !s->processes.empty(); }))
  {
    stream.Key("SceneProcesses");
    stream.StartArray();
    for(const auto& scene : interval.m_sceneModels)
      if(!scene->processes.empty())
      {
        stream.StartObject();
        obj["Scene"] = scene->id();
        obj[strings.Processes] = scene->processes;
        stream.EndObject();
      }
    stream.EndArray();
  }
}

template <>
SCORE_PLUGIN_SCENARIO_EXPORT void JSONWriter::write(Scenario::IntervalModel& interval)
{
  if(auto it = obj.tryGet("Graphal"); it && it->toBool())
  {
    interval.m_graphal = true;
    writeTo(interval.duration);

    interval.m_startState <<= obj[strings.StartState];
    interval.m_endState <<= obj[strings.EndState];

    interval.m_date <<= obj[strings.StartDate];
    interval.m_heightPercentage = obj[strings.HeightPercentage].toDouble();
    return;
  }

  if(auto inl = obj.tryGet("Inlet"))
  {
    JSONWriter writer{*inl};
    interval.inlet = Process::load_audio_inlet(writer, &interval);
  }
  else
  {
    interval.inlet = std::make_unique<Process::AudioInlet>(
        "Audio In", Id<Process::Port>(0), &interval);
  }

  if(auto outl = obj.tryGet("Outlet"))
  {
    JSONWriter writer{*outl};
    interval.outlet = Process::load_audio_outlet(writer, &interval);
  }
  else
  {
    interval.outlet = std::make_unique<Process::AudioOutlet>(
        "Audio Out", Id<Process::Port>(0), &interval);
  }

  if(const auto ports = obj.tryGet("OtherPorts"))
  {
    Process::Inlets ins;
    Process::Outlets outs;
    Process::writePorts(
        JSONWriter{*ports}, components.interfaces<Process::PortFactoryList>(), ins, outs,
        &interval);
    takePorts(interval, ins, outs);
  }
  interval.makeOtherPorts();

  auto& pl = components.interfaces<Process::ProcessFactoryList>();

  const auto& process_array = obj[strings.Processes].toArray();
  for(const auto& json_vref : process_array)
  {
    JSONObject::Deserializer deserializer{json_vref};
    auto proc = deserialize_interface(pl, deserializer, interval.context(), &interval);
    if(proc)
      addLoaded(interval, proc);
    else
      SCORE_TODO;
  }

  auto sv_it = obj.constFind(strings.SmallViewRack);
  if(sv_it != obj.constEnd())
  {
    interval.m_smallView <<= *sv_it;
    interval.m_smallViewShown = obj[strings.SmallViewShown].toBool();
  }
  else if(!interval.processes.empty())
  {
    // To support old scores...
    Scenario::Slot s;
    for(auto& proc : interval.processes)
      s.processes.push_back(proc.id());
    s.frontProcess = s.processes.front();
    interval.m_smallView.push_back(s);
    interval.m_smallViewShown = true;
  }

  auto fv_it = obj.constFind(strings.FullViewRack);
  if(fv_it != obj.constEnd())
  {
    interval.m_fullView <<= *fv_it;
  }
  else
  {
    // Create a slot for every process
    interval.m_fullView.clear();
    for(auto& proc : interval.processes)
      interval.m_fullView.push_back(Scenario::FullSlot{proc.id()});
  }

  writeTo(interval.duration);

  assign_with_default(
      interval.m_signatures, obj.tryGet("Signatures"), Scenario::TimeSignatureMap{});

  interval.m_startState <<= obj[strings.StartState];
  interval.m_endState <<= obj[strings.EndState];

  interval.m_date <<= obj[strings.StartDate];
  interval.m_heightPercentage = obj[strings.HeightPercentage].toDouble();

  if(auto h = obj.tryGet("NodalFullViewHeight"))
  {
    interval.m_nodalFullViewSlotHeight = h->toDouble();
  }
  else
  {
    // Before: NodalSlotHeight, saved with its default of 100 whether it was
    // resized or not. That value is taken as never resized.
    assign_with_default(
        interval.m_nodalFullViewSlotHeight, obj.tryGet("NodalSlotHeight"), 0.);
    if(interval.m_nodalFullViewSlotHeight == 100.)
      interval.m_nodalFullViewSlotHeight = 0.;
  }
  assign_with_default(interval.m_quantRate, obj.tryGet("QuantizationRate"), 0.);

  {
    int viewMode{};
    assign_with_default(
        viewMode, obj.tryGet("ViewMode"), Scenario::IntervalModel::ViewMode::Temporal);
    interval.m_viewMode = (Scenario::IntervalModel::ViewMode)viewMode;
    // Before it was saved: decided if it was the nodes, the default otherwise
    bool settled = interval.m_viewMode == Scenario::IntervalModel::ViewMode::Nodal;
    assign_with_default(settled, obj.tryGet("ViewModeSettled"), settled);
    interval.m_viewModeSettled = settled;
  }

  {
    bool sign{};
    assign_with_default(sign, obj.tryGet("HasSignature"), false);
    interval.m_hasSignature = sign;
  }
  {
    bool muted{}, soloed{};
    assign_with_default(muted, obj.tryGet("Muted"), false);
    assign_with_default(soloed, obj.tryGet("Soloed"), false);
    interval.m_muted = muted;
    interval.m_liveMuted = muted;
    interval.m_soloed = soloed;
  }
  auto zit = obj.constFind(strings.Zoom);
  if(zit != obj.constEnd())
    interval.m_zoom = zit->toDouble();
  auto cit = obj.constFind(strings.Center);
  if(cit != obj.constEnd() && cit->obj.IsNumber())
    interval.m_center <<= *cit;
  assign_with_default(interval.m_nodalOffset, obj.tryGet("NodalOffset"), QPointF{});
  assign_with_default(interval.m_nodalScale, obj.tryGet("NodalScale"), 1.0);
  interval.m_nodalCenter.reset();
  if(auto it = obj.tryGet("NodalCenter"))
  {
    QPointF center;
    center <<= *it;
    interval.m_nodalCenter = center;
  }
  assign_with_default(interval.m_exclusiveGroup, obj.tryGet("ExclusiveGroup"), -1);
  interval.m_exclusiveGroup = std::clamp(
      interval.m_exclusiveGroup, -1, Scenario::IntervalModel::maxExclusiveGroup);
  assign_with_default(interval.m_scriptable, obj.tryGet("Scriptable"), false);
  if(auto s = obj.tryGet("Scenes"))
  {
    interval.m_scenes = std::make_unique<Process::SceneSettings>();
    *interval.m_scenes <<= *s;
  }
  const auto own = obj.tryGet("OwnScenes");
  interval.m_ownScenes = own ? own->toBool() : bool(interval.m_scenes);
  interval.updateSceneModels();
  if(const auto scenes = obj.tryGet("SceneProcesses"))
    for(const auto& saved : scenes->toArray())
    {
      JSONWriter w{saved};
      Id<Process::Scene> id;
      id <<= w.obj["Scene"];
      if(const auto scene = interval.sceneModel(id))
        EntityMapSerializer::writeTo<Process::ProcessFactoryList>(
            JSONWriter(w.obj[strings.Processes].obj), scene->processes,
            interval.context(), scene);
    }
}
