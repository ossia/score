#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/LoadPreset.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/ProcessHost.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <Scenario/Application/ProcessAddedHandler.hpp>
#include <Scenario/Commands/Cohesion/CreateCurves.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Interval/Rack/SwapSlots.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioSelection.hpp>

#include <Automation/AutomationModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>
#include <LocalTree/ScriptableReference.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <score_plugin_scenario_commands_files.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Scenario
{
namespace Command
{

Macro::Macro(score::AggregateCommand* cmd, const score::DocumentContext& ctx)
    : m{std::unique_ptr<score::AggregateCommand>(cmd), ctx.commandStack}
{
}

Macro::~Macro()
{
  m.rollback();
}

StateModel&
Macro::createState(const ProcessModel& scenar, const Id<EventModel>& ev, double y)
{
  auto cmd = new Scenario::Command::CreateState{scenar, ev, y};
  m.submit(cmd);
  return scenar.states.at(cmd->createdState());
}

std::tuple<TimeSyncModel&, EventModel&, StateModel&>
Macro::createDot(const ProcessModel& scenar, Point pt)
{
  auto cmd = new CreateTimeSync_Event_State{scenar, pt.date, pt.y};
  m.submit(cmd);
  return std::tie(
      scenar.timeSyncs.at(cmd->createdTimeSync()), scenar.events.at(cmd->createdEvent()),
      scenar.states.at(cmd->createdState()));
}

IntervalModel&
Macro::createBox(const ProcessModel& scenar, TimeVal start, TimeVal end, double y)
{
  auto c_st = new CreateTimeSync_Event_State{scenar, start, y};
  m.submit(c_st);

  auto c_itv = new CreateInterval_State_Event_TimeSync{
      scenar, c_st->createdState(), end, y, false};
  m.submit(c_itv);

  return scenar.intervals.at(c_itv->createdInterval());
}

IntervalModel& Macro::createIntervalAfter(
    const ProcessModel& scenar, const Id<StateModel>& state, Point pt)
{
  auto cmd
      = new CreateInterval_State_Event_TimeSync{scenar, state, pt.date, pt.y, false};
  m.submit(cmd);
  return scenar.intervals.at(cmd->createdInterval());
}

IntervalModel& Macro::createInterval(
    const ProcessModel& scenar, const Id<StateModel>& start, const Id<StateModel>& end,
    bool graphal)
{
  auto cmd = new CreateInterval{scenar, start, end, graphal};
  m.submit(cmd);
  return scenar.intervals.at(cmd->createdInterval());
}

Process::ProcessModel* Macro::createProcess(
    const StateModel& st, const UuidKey<Process::ProcessModel>& key, const QString& data)
{
  auto process_cmd = new AddStateProcessToState{st, key, data};
  m.submit(process_cmd);
  auto it = st.stateProcesses.find(process_cmd->processId());
  if(it != st.stateProcesses.end())
    return &(*it);
  return nullptr;
}

Process::ProcessModel* Macro::createProcess(
    const IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const QPointF& pos)
{
  auto process_cmd = new AddOnlyProcessToInterval{interval, key, data, pos};
  m.submit(process_cmd);
  return created(interval, process_cmd->processId());
}

Process::ProcessModel* Macro::createProcess(
    const IntervalModel& interval, const Process::ProcessData& data, const QPointF& pos)
{
  auto process_cmd
      = new AddOnlyProcessToInterval{interval, data.key, data.customData, pos};
  m.submit(process_cmd);
  const auto p = created(interval, process_cmd->processId());
  if(p)
  {
    if(!data.prettyName.isEmpty())
      m.submit(new ChangeElementName<Process::ProcessModel>(*p, data.prettyName));
    begin(*p);
  }
  return p;
}

void Macro::begin(const Process::ProcessModel& proc)
{
  const auto& app = score::IDocument::documentContext(proc).app;
  if(const auto f = app.interfaces<Process::ProcessFactoryList>().get(proc.concreteKey()))
    f->begin(proc, [this](score::Command* cmd) { m.submit(cmd); });
}

void Macro::keepValuesAround(
    const IntervalModel& interval, std::span<const State::Address> addresses)
{
  const auto& scenario = *dynamic_cast<ScenarioInterface*>(interval.parent());
  submit(new KeepStateValues{startState(interval, scenario), addresses});
  submit(new KeepStateValues{endState(interval, scenario), addresses});
}

Process::ProcessModel* Macro::createProcessInNewSlot(
    const IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
    const QString& data)
{
  return createProcessInNewSlot(interval, key, data, newProcessPosition(interval));
}

void Macro::createViewForNewProcess(
    const IntervalModel& interval, const Process::ProcessModel& proc)
{
  const auto flags = proc.flags();
  if(!(flags & Process::ProcessFlags::TimeIndependent))
  {
    if(flags & Process::ProcessFlags::PutInNewSlot)
    {
      addLayerInNewSlot(interval, proc);
    }
    else
    {
      const auto& sv = interval.smallView();
      if(sv.empty())
      {
        addLayerInNewSlot(interval, proc);
      }
      else
      {
        auto it = ossia::find_if(sv, [](const Slot& slt) { return slt.nodal == false; });
        if(it != sv.end())
        {
          addLayer(interval, it - sv.begin(), proc);
        }
        else
        {
          addLayerInNewSlot(interval, proc);
        }
      }
    }
  }
  else
  {
    showRack(interval);
  }
}

Process::ProcessModel* Macro::createProcessInNewSlot(
    const IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const QPointF& pos)
{
  if(auto proc = createProcess(interval, key, data, pos))
  {
    createViewForNewProcess(interval, *proc);
    return proc;
  }
  return nullptr;
}

Process::ProcessModel* Macro::createProcessInNewSlot(
    const IntervalModel& interval, const Process::ProcessData& data, const QPointF& pos)
{
  if(auto p = createProcessInNewSlot(interval, data.key, data.customData, pos))
  {
    if(!data.prettyName.isEmpty())
      m.submit(new ChangeElementName<Process::ProcessModel>(*p, data.prettyName));
    begin(*p);
    return p;
  }
  return nullptr;
}

Process::ProcessModel* Macro::createProcessInNewSlot(
    const IntervalModel& interval, const Process::ProcessData& data)
{
  if(auto p = createProcessInNewSlot(interval, data.key, data.customData))
  {
    if(!data.prettyName.isEmpty())
      m.submit(new ChangeElementName<Process::ProcessModel>(*p, data.prettyName));
    begin(*p);
    return p;
  }
  return nullptr;
}

Process::ProcessModel*
Macro::loadProcess(const IntervalModel& interval, const rapidjson::Value& procdata)
{
  auto process_cmd
      = new LoadOnlyLayerInInterval{interval, Process::newProcessId(interval.processes), procdata};
  m.submit(process_cmd);
  return added(interval, process_cmd->processId());
}

Process::ProcessModel*
Macro::loadProcessInSlot(const IntervalModel& interval, const rapidjson::Value& procdata)
{
  if(auto p = loadProcess(interval, procdata))
  {
    createViewForNewProcess(interval, *p);
    return p;
  }
  return nullptr;
}

Process::ProcessModel* Macro::loadProcessFromPreset(
    const IntervalModel& interval, const Process::Preset& preset, QPointF pos)
{
  if(auto process
     = this->createProcessInNewSlot(interval, preset.key.key, preset.key.effect, pos))
  {
    {
      auto& load_preset_ifaces
          = interval.context().app.interfaces<Process::LoadPresetCommandFactoryList>();

      auto cmd = load_preset_ifaces.make(
          &Process::LoadPresetCommandFactory::make, *process, preset,
          interval.context());
      if(cmd)
        m.submit(cmd);
    }

    m.submit(new ChangeElementName{*process, preset.name});
    return process;
  }
  return nullptr;
}

Process::ProcessModel* Macro::createChildProcess(
    const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
    const QString& data, QPointF pos)
{
  auto h = host.asHost();
  if(!h)
    return nullptr;
  auto cmd = new AddChildProcess{host, key, data, pos};
  m.submit(cmd);
  const auto proc = hosted(host, cmd->processId());
  if(proc)
    showOwnPorts(*proc);
  return proc;
}

Process::ProcessModel* Macro::createChildProcess(
    const Process::ProcessModel& host, const Process::ProcessData& data, QPointF pos)
{
  auto p = createChildProcess(host, data.key, data.customData, pos);
  if(p)
  {
    if(!data.prettyName.isEmpty())
      m.submit(new ChangeElementName<Process::ProcessModel>(*p, data.prettyName));
    begin(*p);
  }
  return p;
}

Process::ProcessModel* Macro::loadChildProcessFromPreset(
    const Process::ProcessModel& host, const Process::Preset& preset, QPointF pos)
{
  auto process = createChildProcess(host, preset.key.key, preset.key.effect, pos);
  if(!process)
    return nullptr;
  auto& ctx = score::IDocument::documentContext(host);
  auto& load_preset_ifaces = ctx.app.interfaces<Process::LoadPresetCommandFactoryList>();
  if(auto cmd = load_preset_ifaces.make(
         &Process::LoadPresetCommandFactory::make, *process, preset, ctx))
    m.submit(cmd);
  m.submit(new ChangeElementName{*process, preset.name});
  return process;
}

void Macro::createSlot(const IntervalModel& interval)
{
  m.submit(new AddSlotToRack{interval});
}

void Macro::addLayer(
    const IntervalModel& interval, int slot_index, const Process::ProcessModel& proc)
{
  addLayer(SlotPath{interval, slot_index}, proc);
}

void Macro::addLayerToLastSlot(
    const IntervalModel& interval, const Process::ProcessModel& proc)
{
  addLayer(SlotPath{interval, int(interval.smallView().size() - 1)}, proc);
}

void Macro::addLayerInNewSlot(
    const IntervalModel& interval, const Process::ProcessModel& proc)
{
  m.submit(new AddLayerInNewSlot{interval, proc.id()});
}

void Macro::addLayer(const SlotPath& slotpath, const Process::ProcessModel& proc)
{
  m.submit(new AddLayerModelToSlot{slotpath, proc});
}

void Macro::showRack(const IntervalModel& interval)
{
  m.submit(new ShowRack{interval});
}

void Macro::moveSlot(const Scenario::IntervalModel& interval, int from, int to)
{
  if(from == to)
    return;
  const auto height = interval.getSmallViewSlot(from).height;
  m.submit(new MoveLayerInNewSlot{interval, from, to});
  resizeSlot(interval, SlotPath{interval, from < to ? to - 1 : to}, height);
}

void Macro::resizeSlot(
    const IntervalModel& interval, const SlotPath& slotPath, double newSize)
{
  auto cmd = new ResizeSlotVertically{interval, slotPath, newSize};
  m.submit(cmd);
}

void Macro::resizeSlot(
    const IntervalModel& interval, SlotPath&& slotPath, double newSize)
{
  auto cmd = new ResizeSlotVertically{interval, std::move(slotPath), newSize};
  m.submit(cmd);
}

Scenario::IntervalModel&
Macro::duplicate(const Scenario::ProcessModel& scenario, const IntervalModel& itv)
{
  auto cmd = new DuplicateInterval{scenario, itv};
  m.submit(cmd);
  return scenario.intervals.at(cmd->createdId());
}

Process::ProcessModel&
Macro::duplicateProcess(const IntervalModel& itv, const Process::ProcessModel& process)
{
  auto cmd = new DuplicateOnlyProcessToInterval{itv, process};
  m.submit(cmd);
  auto& copy = *added(itv, cmd->processId());
  const auto& from = process.outlets();
  const auto& to = copy.outlets();
  for(std::size_t i = 0; i < std::min(from.size(), to.size()); i++)
    if(Process::isCabledToOutputs(*from[i]) && !to[i]->propagate())
      m.submit(new Process::SetPropagate{*to[i], true});
  return copy;
}

void Macro::pasteProcesses(
    const IntervalModel& interval, rapidjson::Value& copy, ExpandMode mode, QPointF pos)
{
  auto cmd = new PasteProcessesInInterval{copy, interval, mode, pos};
  m.submit(cmd);
  for(const auto& id : cmd->processIds())
    added(interval, id);
}

void Macro::pasteElements(
    const ProcessModel& scenario, const rapidjson::Value& objs, Point pos)
{
  auto cmd = new ScenarioPasteElements(scenario, objs, pos);
  m.submit(cmd);
}

void Macro::pasteElementsAfter(
    const ProcessModel& scenario, const TimeSyncModel& sync,
    const rapidjson::Value& objs, double scale)
{
  auto cmd = new ScenarioPasteElementsAfter(scenario, sync, objs, scale);
  m.submit(cmd);
}

void Macro::mergeTimeSyncs(
    const ProcessModel& scenario, const Id<TimeSyncModel>& a, const Id<TimeSyncModel>& b)
{
  auto cmd = new Command::MergeTimeSyncs(scenario, a, b);
  m.submit(cmd);
}

void Macro::moveProcess(
    const IntervalModel& old_interval, const IntervalModel& new_interval,
    const Id<Process::ProcessModel>& proc)
{
  if(const auto it = old_interval.processes.find(proc); it != old_interval.processes.end())
    Dataflow::leaveOutputs(*this, *it);
  auto cmd = new Command::MoveProcess(old_interval, new_interval, proc);
  m.submit(cmd);
  added(new_interval, cmd->newProcessId());
}

void Macro::moveSlot(
    const IntervalModel& old_interval, const IntervalModel& new_interval, int slot_idx)
{
  const auto old_slot = old_interval.smallView()[slot_idx];
  const auto old_procs = old_slot.processes;

  // OPTIMIZEME by putting it in a single command.
  // Hard to do but the current approach wastes a lot of memory.
  // To the future reader: don't forget to do a getStrongIdRange.

  Scenario::Slot new_slot;
  new_slot.height = old_slot.height;
  for(auto& proc : old_procs)
  {
    if(const auto it = old_interval.processes.find(proc);
       it != old_interval.processes.end())
      Dataflow::leaveOutputs(*this, *it);
    auto cmd = new Command::MoveProcess(old_interval, new_interval, proc, false);
    m.submit(cmd);
    const auto& old_id = cmd->oldProcessId();
    const auto& new_id = cmd->newProcessId();
    added(new_interval, new_id);

    if(old_id == old_slot.frontProcess)
    {
      new_slot.frontProcess = new_id;
    }

    new_slot.processes.push_back(new_id);
  }

  auto cmd = new Command::AddSlotToRack{new_interval, std::move(new_slot)};
  m.submit(cmd);
}

void Macro::removeProcess(
    const IntervalModel& interval, const Id<Process::ProcessModel>& proc)
{
  m.submit(new RemoveProcessFromInterval{interval, proc});
}

Process::Cable& Macro::createCable(
    const ScenarioDocumentModel& dp, const Process::Port& source,
    const Process::Port& sink, Process::CableType t)
{
  auto id = getStrongId(dp.cables);
  m.submit(new Dataflow::CreateCable(dp, id, t, source, sink));
  return dp.cables.at(id);
}

void Macro::removeCable(const ScenarioDocumentModel& dp, const Process::Cable& theCable)
{
  m.submit(new Dataflow::RemoveCable(dp, theCable));
}

void Macro::loadCables(const ObjectPath& parent, const Dataflow::SerializedCables& c)
{
  m.submit(new Dataflow::LoadCables{parent, c});
}

void Macro::removeElements(const Scenario::ProcessModel& scenario, const Selection& sel)
{
  m.submit(new RemoveSelection{scenario, sel});
}

void Macro::addMessages(const StateModel& state, State::MessageList msgs)
{
  m.submit(new AddMessagesToState{state, std::move(msgs)});
}

void Macro::findAndReplace(
    std::span<QObject*> sel, const State::Address& m_oldAddress,
    const State::Address& m_newAddress)
{
  if(!m_newAddress.isSet())
    return;

  ossia::hash_set<QObject*> objs;
  for(auto o : sel)
  {
    if(auto it = objs.find(o); it != objs.end())
      continue;

    objs.insert(o);
    auto cld = o->findChildren<QObject*>();
    objs.insert(cld.begin(), cld.end());
  }

  // First, thus undone last: the processes write in the states around them when
  // the addresses of their ports change.
  for(auto* obj : objs)
    if(auto state = qobject_cast<const StateModel*>(obj);
       state && Scenario::usesAddresses(*state, m_oldAddress))
      m.submit(new Command::RenameAddressesInState(*state, m_oldAddress, m_newAddress));

  for(auto* obj : objs)
  {
    if(!Scenario::usesAddresses(*obj, m_oldAddress))
      continue;
    if(auto event = qobject_cast<EventModel*>(obj))
    {
      auto expr = event->condition();
      State::replaceAddress(expr, m_oldAddress, m_newAddress);
      m.submit(new Command::SetCondition(*event, std::move(expr)));
    }
    else if(auto ts = qobject_cast<TimeSyncModel*>(obj))
    {
      auto expr = ts->expression();
      State::replaceAddress(expr, m_oldAddress, m_newAddress);
      m.submit(new Command::SetTrigger(*ts, expr));
    }

    else if(auto port = qobject_cast<Process::Port*>(obj))
    {
      auto addr = port->address();
      State::rerootAddress(addr.address, m_oldAddress, m_newAddress);
      m.submit(new Process::ChangePortAddress(*port, addr));
    }
    else if(auto holder = dynamic_cast<LocalTree::AddressHolder*>(obj))
    {
      const auto map = [&](const State::AddressAccessor& a)
          -> std::optional<State::AddressAccessor> {
        if(!State::addressIsChildOf(m_oldAddress, a.address))
          return std::nullopt;
        auto res = a;
        State::rerootAddress(res.address, m_oldAddress, m_newAddress);
        return res;
      };
      if(auto cmd = holder->changeAddresses(map))
        m.submit(cmd);
    }
  }

  m.commit();
}
std::vector<Process::ProcessModel*>
Macro::automate(const IntervalModel& cst, const QString& str)
{
  // Find the address in the device explorer
  if(auto addr = State::parseAddressAccessor(str))
  {
    auto& ctx = m.stack().context();
    auto fa = Explorer::makeFullAddressAccessorSettings(
        *addr, ctx, ossia::value{}, ossia::value{}, ossia::value{});

    return CreateCurvesFromAddress(cst, std::move(fa), *this);
  }

  return {};
}

Process::ProcessModel*
Macro::automate(const IntervalModel& parent, const Process::Inlet& inl)
{
  if(inl.type() != Process::PortType::Message)
    return nullptr;

  auto autom = this->createProcessInNewSlot(
      parent, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
  if(!autom)
    return nullptr;

  auto& ctx = this->m.stack().context();
  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();
  auto outl = static_cast<Automation::ProcessModel*>(autom)->outlet.get();
  createCable(plug, *outl, inl, Process::CableType::ImmediateGlutton);

  return autom;
}

Process::ProcessModel& Macro::automate(
    const IntervalModel& interval, const std::vector<SlotPath>& slotList,
    Id<Process::ProcessModel> curveId, State::AddressAccessor address,
    const Curve::CurveDomain& dom, bool tween)
{
  auto c
      = new CreateAutomationFromStates{interval, slotList, curveId, address, dom, tween};
  m.submit(c);
  return interval.processes.at(c->processId());
}

void Macro::clearInterval(const IntervalModel& itv)
{
  m.submit(new ClearInterval{itv});
}

void Macro::resizeInterval(const IntervalModel& itv, const TimeVal& dur)
{
  auto& resizers = m.stack().context().app.interfaces<IntervalResizerList>();
  auto cmd = resizers.make(itv, dur);
  if(cmd)
    m.submit(cmd);
}

void Macro::setIntervalMin(const IntervalModel& itv, const TimeVal& dur, bool noMin)
{
  m.submit(new SetMinDuration{itv, dur, noMin});
}

void Macro::setIntervalMax(const IntervalModel& itv, const TimeVal& dur, bool inf)
{
  m.submit(new SetMaxDuration{itv, dur, inf});
}

void Macro::submit(score::Command* cmd)
{
  const auto& ctx = m.stack().context();
  if(const auto move = dynamic_cast<const ReparentProcess*>(cmd))
  {
    if(const auto process = move->process(ctx))
      Dataflow::leaveOutputs(*this, *process);
    m.submit(cmd);
    const auto target = move->target().try_find<QObject>(ctx);
    if(const auto interval = qobject_cast<const IntervalModel*>(target))
      added(*interval, move->newProcessId());
    else if(const auto host = qobject_cast<const Process::ProcessModel*>(target))
      hosted(*host, move->newProcessId());
    return;
  }
  m.submit(cmd);
  if(const auto paste = dynamic_cast<const PasteChildProcesses*>(cmd))
    if(const auto host = paste->host().try_find(ctx))
      for(const auto& id : paste->processIds())
        hosted(*host, id);
  if(const auto copy = dynamic_cast<const DuplicateOnlyProcessToInterval*>(cmd))
    if(const auto interval = copy->intervalPath().try_find(ctx))
      added(*interval, copy->processId());
}

static Process::ProcessModel* note(
    auto& list, const IntervalModel& interval, const Id<Process::ProcessModel>& id)
{
  const auto proc = interval.processes.find(id);
  if(proc == interval.processes.end())
    return nullptr;
  auto it = ossia::find_if(list, [&](const auto& a) { return a.interval == &interval; });
  if(it == list.end())
  {
    it = list.emplace(list.end());
    it->interval = &interval;
  }
  it->processes.push_back(&*proc);
  return &*proc;
}

Process::ProcessModel*
Macro::added(const IntervalModel& interval, const Id<Process::ProcessModel>& id)
{
  return note(m_added, interval, id);
}

Process::ProcessModel*
Macro::created(const IntervalModel& interval, const Id<Process::ProcessModel>& id)
{
  note(m_created, interval, id);
  const auto proc = added(interval, id);
  if(proc)
    showOwnPorts(*proc);
  return proc;
}

Process::ProcessModel*
Macro::hosted(const Process::ProcessModel& host, const Id<Process::ProcessModel>& id)
{
  const auto h = host.asHost();
  if(!h)
    return nullptr;
  auto& children = h->childProcesses();
  const auto proc = children.find(id);
  if(proc == children.end())
    return nullptr;
  auto it = ossia::find_if(m_hosted, [&](const auto& a) { return a.host == &host; });
  if(it == m_hosted.end())
    it = m_hosted.insert(it, Hosted{&host, {}});
  it->processes.push_back(&*proc);
  return &*proc;
}

void Macro::showOwnPorts(const Process::ProcessModel& proc)
{
  const auto ports = dynamic_cast<const Dataflow::UserPortList*>(proc.userPorts());
  if(!ports)
    return;
  for(const bool input : {true, false})
    if(const auto cmd = ports->makeOwnPortInside(input))
      m.submit(cmd);
}

void Macro::completeAdded()
{
  const auto& handlers
      = m.stack().context().app.interfaces<Scenario::ProcessAddedHandlerList>();
  std::vector<const Process::ProcessModel*> processes;
  const auto complete = [&](std::vector<Added>& list, auto handle) {
    for(const auto& [interval, procs] : std::exchange(list, {}))
    {
      if(!interval)
        continue;
      processes.clear();
      for(const auto& p : procs)
        if(p)
          processes.push_back(p);
      if(!processes.empty())
        for(auto& handler : handlers)
          (handler.*handle)(*this, *interval, processes);
    }
  };
  complete(m_created, &ProcessAddedHandler::created);
  complete(m_added, &ProcessAddedHandler::added);

  for(const auto& [host, procs] : std::exchange(m_hosted, {}))
  {
    if(!host)
      continue;
    processes.clear();
    for(const auto& p : procs)
      if(p && p->parent() == host && !ossia::contains(processes, p.data()))
        processes.push_back(p);
    Dataflow::cableAdded(*this, *host->asHost(), processes);
  }
}

void Macro::addApplied(score::Command* cmd)
{
  m.command()->addCommand(cmd);
}

void Macro::commit()
{
  completeAdded();
  m.commit();
}

void Macro::release()
{
  m.release();
}

int Macro::count() const
{
  return m.command()->count();
}

std::unique_ptr<score::Command> Macro::takeLast()
{
  return m.command()->takeLast();
}

void Macro::discard()
{
  auto cmd = m.command();
  m.release();
  delete cmd;
}
}
}
