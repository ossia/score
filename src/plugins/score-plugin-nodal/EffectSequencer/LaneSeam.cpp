#include "LaneChain.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Dataflow/Commands/UserPorts.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <Nodal/Process.hpp>
#include <Nodal/Propagation.hpp>

namespace EffectSequencer
{
bool hasLevel(LaneSignals s, Process::Level level) noexcept
{
  using enum Process::PortType;
  return s.hasOut(Audio) || (level == Process::Level::Mix && s.hasOut(Texture));
}

bool hasCut(LaneSignals s) noexcept
{
  using enum Process::PortType;
  // Not for what is only rendered
  const auto uses = [&](Process::PortType t) { return s.hasIn(t) || s.hasOut(t); };
  return uses(Audio) || uses(Midi) || uses(Message) || s == LaneSignals{};
}

bool hasCut(LaneSignals s, CutMode m) noexcept
{
  using enum Process::PortType;
  // A value does not ring
  return m != CutMode::Input || s.hasOut(Audio) || s.hasOut(Midi) || s.hasIn(Audio)
         || s.hasIn(Midi) || s == LaneSignals{};
}

const std::array<QString, 4>& stepPortNames() noexcept
{
  static const std::array<QString, 4> names{
      QStringLiteral("Step start"), QStringLiteral("Step end"),
      QStringLiteral("Step gate"), QStringLiteral("Step intensity")};
  return names;
}

static constexpr int32_t firstStepPort = Dataflow::UserPortList::firstReservedId;

static int stepPortIndex(const Process::Port& port) noexcept
{
  const int k = port.id().val() - firstStepPort;
  return port.type() == Process::PortType::Message
                 && ossia::valid_index(k, stepPortNames())
             ? k
             : -1;
}

// After those of the events of a pad
static const Id<Process::Port> mixPortId{firstStepPort + 0x300};

static bool isMixPort(const Process::Port& port) noexcept
{
  return port.id() == mixPortId && port.type() == Process::PortType::Message;
}

const QString& mixPortName() noexcept
{
  static const QString name = QStringLiteral("Mix");
  return name;
}

Process::Outlet* mixPort(const Process::ProcessModel& graph) noexcept
{
  if(auto nodal = qobject_cast<const Nodal::Model*>(&graph))
    for(auto port : nodal->userPortList().outlets())
      if(isMixPort(*port))
        return port;
  return nullptr;
}

Process::Outlet* cabledMixPort(const Nodal::Model& graph) noexcept
{
  const auto port = mixPort(graph);
  const auto inner = port ? graph.innerPort(*port) : nullptr;
  return inner && !inner->cables().empty() ? port : nullptr;
}

score::Command* makeAddMixPort(const Nodal::Model& graph)
{
  if(mixPort(graph))
    return nullptr;
  return new Dataflow::AddUserPort{
      graph, false, Process::PortType::Message, mixPortName(), mixPortId};
}

void renameFormerStepPort(Process::Port& port)
{
  if(stepPortIndex(port) == 3 && port.name() == QLatin1String("Step velocity"))
    port.setName(stepPortNames()[3]);
}

StepPorts stepPorts(const Process::ProcessModel& graph) noexcept
{
  StepPorts res{};
  if(auto nodal = qobject_cast<const Nodal::Model*>(&graph))
    for(auto port : nodal->userPortList().inlets())
      if(const int k = stepPortIndex(*port); k >= 0 && !res[k])
        res[k] = port;
  return res;
}

LanePorts lanePorts(const Process::ProcessModel& graph) noexcept
{
  LanePorts res;
  const auto nodal = qobject_cast<const Nodal::Model*>(&graph);
  const auto take = [](auto& to, auto* port) {
    if(auto& p = to[NoteRack::outputIndex(port->type())]; !p)
      p = port;
  };
  for(auto port : nodal ? nodal->userPortList().inlets() : graph.inlets())
    if(!qobject_cast<const Process::ControlInlet*>(port)
       && !(nodal && stepPortIndex(*port) >= 0))
      take(res.in, port);
  for(auto port : nodal ? nodal->userPortList().outlets() : graph.outlets())
    if(!qobject_cast<const Process::ControlOutlet*>(port) && !(nodal && isMixPort(*port)))
      take(res.out, port);
  return res;
}

LaneSignals laneSignals(const Process::ProcessModel& graph) noexcept
{
  const auto nodal = qobject_cast<const Nodal::Model*>(&graph);
  const auto used = [nodal](const Process::Port* port) {
    if(!port || !nodal)
      return port != nullptr;
    const auto inner = nodal->innerPort(*port);
    return inner && !inner->cables().empty();
  };
  const auto ports = lanePorts(graph);
  LaneSignals res;
  for(std::size_t k = 0; k < signalCount; k++)
  {
    res.hears |= uint8_t(used(ports.in[k])) << k;
    res.gives |= uint8_t(used(ports.out[k])) << k;
  }
  if(Nodal::propagatesAudio(graph))
    res.gives |= 1 << NoteRack::outputIndex(Process::PortType::Audio);
  return res;
}

//! Before the ports of the steps and of the mix, in the order of the types.
template <typename Ports>
static int lanePortPosition(const Ports& ports, Process::PortType type)
{
  const auto after = [k = NoteRack::outputIndex(type)](const Process::Port* p) {
    return stepPortIndex(*p) >= 0 || isMixPort(*p) || NoteRack::outputIndex(p->type()) > k;
  };
  return int(ossia::find_if(ports, after) - ports.begin());
}

score::Command* nextLanePort(const Model& model, Process::PortType type)
{
  const auto k = NoteRack::outputIndex(type);
  const auto name = Process::portTypeKey(type);
  if(!model.signalIn[k])
    return nullptr;
  for(const Process::ProcessModel& child : model.nodes)
  {
    const auto nodal = qobject_cast<const Nodal::Model*>(&child);
    if(!nodal)
      continue;
    const auto ports = lanePorts(child);
    const auto& list = nodal->userPortList();
    if(!ports.in[k])
      return new Dataflow::AddUserPort{
          child, true, type, name + QStringLiteral(" In"), list.newId(),
          lanePortPosition(list.inlets(), type)};
    if(!ports.out[k])
      return new Dataflow::AddUserPort{
          child, false, type, name + QStringLiteral(" Out"), list.newId(),
          lanePortPosition(list.outlets(), type)};
  }
  return nullptr;
}

score::Command* laneStarted(const Model& model, const Process::ProcessModel& graph)
{
  auto lanes = model.lanes();
  const auto it = ossia::find_if(lanes, [&](auto& l) { return l.graph == graph.id(); });
  if(it == lanes.end() || it->cut != CutMode::Both || !laneSignals(graph).isPlayed())
    return nullptr;
  const auto host = graph.asHost();
  if(!host || ossia::count_if(host->childProcesses(), [&](auto& child) {
       return !host->ownsChild(child);
     }) != 1)
    return nullptr;
  it->cut = CutMode::Input;
  return new EditLanes{model, std::move(lanes)};
}

void addUsedPorts(Scenario::Command::Macro& m, const Model& model)
{
  const auto used = model.signalsUsed();
  for(const auto type : NoteRack::outputTypes)
    if(used.hasIn(type) || used.hasOut(type))
      while(auto cmd = nextLanePort(model, type))
        m.submit(cmd);
}

score::Command* makeAddStepPort(const Nodal::Model& graph, int k)
{
  if(!ossia::valid_index(k, stepPortNames()) || stepPorts(graph)[k])
    return nullptr;
  return new Dataflow::AddUserPort{
      graph, true, Process::PortType::Message, stepPortNames()[k],
      Id<Process::Port>{firstStepPort + k}};
}

void addStepPorts(
    Scenario::Command::Macro& m, const Process::ProcessModel& graph,
    const score::DocumentContext& ctx)
{
  const auto nodal = qobject_cast<const Nodal::Model*>(&graph);
  if(!nodal)
    return;
  for(int k = 0; k < std::ssize(stepPortNames()); k++)
    if(auto cmd = makeAddStepPort(*nodal, k))
      m.submit(cmd);
  if(auto cmd = makeAddMixPort(*nodal))
  {
    m.submit(cmd);
    const auto from = nodal->innerPort(*stepPorts(*nodal)[3]);
    const auto to = nodal->innerPort(*mixPort(*nodal));
    if(from && to)
      m.createCable(
          ctx.model<Scenario::ScenarioDocumentModel>(), *from, *to,
          Process::CableType::ImmediateGlutton);
  }
}

NewEffect fromPreset(const Process::Preset& preset)
{
  return {preset.key.key, preset.key.effect, &preset};
}

NewEffect fromPicker(const Library::PickedProcess& picked)
{
  if(picked.preset)
    return fromPreset(*picked.preset);
  return {picked.key, picked.customData, nullptr, {}, picked.name};
}

Process::ProcessModel* createEffect(
    Scenario::Command::Macro& m, const Process::ProcessModel& host,
    const NewEffect& effect, QPointF pos)
{
  if(effect.make)
    return effect.make(m, host, pos);
  if(effect.preset)
    return m.loadChildProcessFromPreset(host, *effect.preset, pos);
  const auto process = m.createChildProcess(host, effect.key, effect.data, pos);
  if(process)
  {
    score::Dispatcher_T disp{m};
    Scenario::keepPickedName(
        *process, effect.pickedName, score::IDocument::documentContext(host).app, disp);
  }
  return process;
}

Process::ProcessModel* chainEffect(
    Scenario::Command::Macro& m, const Process::ProcessModel& graph, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  const auto host = graph.asHost();
  if(!host)
    return nullptr;
  const auto nodal = qobject_cast<const Nodal::Model*>(&graph);
  const Process::ProcessModel* output = nodal ? nodal->portsNode(false) : nullptr;

  constexpr double margin = 40.;
  const auto after = [&](const Process::ProcessModel& p) {
    const double width = p.size().width();
    if(host->ownsChild(p))
      return p.position().x() + width + margin;
    const bool shown = p.size() != Scenario::Command::AddChildProcess::unshownSize();
    return p.position().x()
           + std::max(shown ? width : Scenario::nodeRect(p, ctx).right(), 280.) + margin;
  };
  double x = 0.;
  for(auto& child : host->childProcesses())
    if(&child != output)
      x = std::max(x, after(child));

  auto effect = createEffect(m, graph, made, QPointF{x, margin});
  if(!effect || !nodal)
    return effect;
  Scenario::insertInChain(m, *effect, ctx, Scenario::ChainPlace::End);

  output = nodal->portsNode(false);
  if(!output)
    return effect;
  const double end
      = std::max(after(*effect), x + Scenario::nodeRect(*effect, ctx).right() + margin);
  if(output->position().x() < end)
    m.setProperty<Process::ProcessModel::p_position>(
        *output, QPointF{end, output->position().y()});
  return effect;
}

static Process::ProcessModel* insertNew(
    const Process::ProcessModel& graph, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new InsertEffectMacro, ctx};
  auto effect = chainEffect(m, graph, made, ctx);
  if(effect)
    m.commit();
  return effect;
}

Process::ProcessModel* insertEffect(
    const Process::ProcessModel& graph, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx)
{
  return insertNew(graph, {key, data}, ctx);
}

Process::ProcessModel* insertEffect(
    const Process::ProcessModel& graph, const Process::Preset& preset,
    const score::DocumentContext& ctx)
{
  return insertNew(graph, fromPreset(preset), ctx);
}

UuidKey<Process::ProcessModel> laneGraphKey() noexcept
{
  return Metadata<ConcreteKey_k, Nodal::Model>::get();
}
}
