#include "ProcessCreation.hpp"

#include <Scenario/DialogWidget/PickProcess.hpp>

#include <Process/ProcessHost.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>

#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <Library/ProcessesItemModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>

#include <array>

namespace Scenario
{
// Signal ports first: a control port of the right type is still a valid target
// (a value chain feeding a parameter), just never the preferred one.
const Process::Inlet*
firstInletOfType(const Process::ProcessModel& proc, Process::PortType type) noexcept
{
  for(auto* inlet : proc.inlets())
    if(inlet->type() == type && !qobject_cast<Process::ControlInlet*>(inlet))
      return inlet;
  if(const auto host = proc.asHost())
    if(const auto port = host->portOnDemand(type, true))
      return qobject_cast<const Process::Inlet*>(port);
  for(auto* inlet : proc.inlets())
    if(inlet->type() == type)
      return inlet;
  return nullptr;
}

const Process::Outlet*
firstOutletOfType(const Process::ProcessModel& proc, Process::PortType type) noexcept
{
  for(auto* outlet : proc.outlets())
    if(outlet->type() == type && !qobject_cast<Process::ControlOutlet*>(outlet))
      return outlet;
  if(const auto host = proc.asHost())
    if(const auto port = host->portOnDemand(type, false))
      return qobject_cast<const Process::Outlet*>(port);
  for(auto* outlet : proc.outlets())
    if(outlet->type() == type)
      return outlet;
  return nullptr;
}

const Process::Outlet* firstSignalOutlet(const Process::ProcessModel& proc) noexcept
{
  for(auto* outlet : proc.outlets())
    if(!qobject_cast<Process::ControlOutlet*>(outlet))
      return outlet;
  // A process whose outlets are all controls still chains, as it did before
  // signal ports were preferred.
  return proc.outlets().empty() ? nullptr : proc.outlets().front();
}

//! Which outlet of `parentProcess` the newly created `proc` gets chained after:
//! `preferred` when the new process accepts its type, else the first other
//! signal outlet whose type it does accept.
static std::pair<const Process::Outlet*, const Process::Inlet*> matchOutletToNewProcess(
    const Process::ProcessModel& parentProcess, const Process::Outlet& preferred,
    const Process::ProcessModel& proc, bool tryOtherOutlets) noexcept
{
  if(auto in = firstInletOfType(proc, preferred.type()))
    return {&preferred, in};

  if(tryOtherOutlets)
  {
    for(auto* out : parentProcess.outlets())
    {
      if(out == &preferred || qobject_cast<Process::ControlOutlet*>(out))
        continue;
      if(auto in = firstInletOfType(proc, out->type()))
        return {out, in};
    }
  }
  return {&preferred, nullptr};
}

OutletRouting outletRouting(const Process::Outlet& p) noexcept
{
  OutletRouting r{p.address(), {}};
  if(auto* audio = qobject_cast<const Process::AudioOutlet*>(&p))
    r.propagate = audio->propagate();
  return r;
}

void applyOutletRouting(
    Command::Macro& m, const Process::Outlet& to, const OutletRouting& routing)
{
  if(routing.address != State::AddressAccessor{})
    m.setProperty<Process::Port::p_address>(to, routing.address);

  if(routing.propagate)
    if(auto* audio = qobject_cast<const Process::AudioOutlet*>(&to))
      m.setProperty<Process::AudioOutlet::p_propagate>(*audio, *routing.propagate);
}

//! Chain `proc` after `src`: the new process becomes the tail of the chain and
//! takes over the routing `src` was carrying. When `src` already feeds
//! something, its routing went there: the new process starts another branch,
//! with the routing of a process made on its own.
static void chainAfterOutlet(
    Command::Macro& m, const Scenario::ScenarioDocumentModel& sm,
    const Process::Outlet& src, const Process::Inlet& new_inlet,
    const Process::ProcessModel& proc)
{
  const auto& ctx = score::IDocument::documentContext(src);
  const auto new_outlet = firstOutletOfType(proc, src.type());
  const bool branch
      = !new_outlet
        || ossia::any_of(src.cables(), [&](const Path<Process::Cable>& path) {
             const auto cable = path.try_find(ctx);
             const auto sink = cable ? cable->sink().try_find(ctx) : nullptr;
             return !sink || !Dataflow::isOfOutputs(*sink);
           });
  auto routing = outletRouting(src);

  if(!branch && !src.cables().empty())
  {
    // Its place at the outputs is for the new one
    std::vector<std::pair<const Process::Port*, Process::CableType>> leaving;
    for(const auto& path : src.cables())
      if(const auto cable = path.try_find(ctx); cable && cable->enabled())
        leaving.emplace_back(&cable->sink().find(ctx), cable->type());
    Dataflow::removeFromOutputs(m, src);
    m.createCable(sm, src, new_inlet, Process::CableType::ImmediateGlutton);
    for(const auto& [sink, type] : leaving)
      m.createCable(sm, *new_outlet, *sink, type);
    routing.propagate.reset();
  }
  else
  {
    m.createCable(sm, src, new_inlet, Process::CableType::ImmediateGlutton);
  }

  if(branch)
    return;
  {
    applyOutletRouting(m, *new_outlet, routing);
    if(routing.address != State::AddressAccessor{})
      m.setProperty<Process::Port::p_address>(src, State::AddressAccessor{});
  }
}

//! Chain `proc` before `dst` and hand over the address of `dst` to the head of the chain.
static void chainBeforeInlet(
    Command::Macro& m, const Scenario::ScenarioDocumentModel& sm,
    const Process::Outlet& new_outlet, const Process::Inlet& dst,
    const Process::ProcessModel& proc)
{
  m.createCable(sm, new_outlet, dst, Process::CableType::ImmediateGlutton);

  auto new_inlet = firstInletOfType(proc, dst.type());
  if(!new_inlet)
    return;

  if(auto addr = dst.address(); addr != State::AddressAccessor{})
  {
    m.setProperty<Process::Port::p_address>(*new_inlet, addr);
    m.setProperty<Process::Port::p_address>(dst, State::AddressAccessor{});
  }
}

//! Whether @p port is one of @p proc or of what it hosts.
static bool isPortIn(const Process::Port& port, const Process::ProcessModel& proc) noexcept
{
  for(const QObject* obj = port.parent(); obj; obj = obj->parent())
    if(obj == &proc)
      return true;
  return false;
}

bool canInsertProcessInCable(
    const Process::Context& ctx, const Process::ProcessModel& proc,
    const Process::Cable& cbl)
{
  auto source = cbl.source().try_find(ctx);
  auto sink = cbl.sink().try_find(ctx);
  if(!source || !sink)
    return false;
  if(isPortIn(*source, proc) || isPortIn(*sink, proc))
    return false;

  // Only an unwired node can be inserted in a cable; a wired one would end up
  // in two chains.
  for(auto* port : proc.inlets())
    if(!port->cables().empty())
      return false;
  for(auto* port : proc.outlets())
    if(!port->cables().empty())
      return false;

  const auto type = source->type();
  return firstInletOfType(proc, type) || firstOutletOfType(proc, type);
}

void insertProcessInCable(
    score::Dispatcher& disp, const Process::Context& ctx,
    const Scenario::ScenarioDocumentModel& model, const Process::ProcessModel& proc,
    const Process::Cable& cbl)
{
  auto source = cbl.source().try_find(ctx);
  auto sink = cbl.sink().try_find(ctx);
  if(!source || !sink)
    return;
  if(isPortIn(*source, proc) || isPortIn(*sink, proc))
    return;

  const auto type = source->type();
  const auto cable_type = cbl.type();
  auto new_inlet = firstInletOfType(proc, type);
  auto new_outlet = firstOutletOfType(proc, type);

  auto connect = [&](const Process::Port& from, const Process::Port& to,
                     Process::CableType t) {
    auto [src, snk] = Dataflow::getPortsForConnection(from, to);
    if(!src || !snk)
      return;
    disp.submit(
        new Dataflow::CreateCable{model, getStrongId(model.cables), t, *src, *snk});
  };

  if(new_inlet && new_outlet)
  {
    // The cable and everything reachable from it are gone once this runs.
    disp.submit(new Dataflow::RemoveCable{model, cbl});
    connect(*source, *new_inlet, Process::CableType::ImmediateGlutton);
    connect(*new_outlet, *sink, cable_type);
  }
  else if(new_inlet)
  {
    connect(*source, *new_inlet, Process::CableType::ImmediateGlutton);
  }
  else if(new_outlet)
  {
    connect(*new_outlet, *sink, Process::CableType::ImmediateGlutton);
  }
}

//! The host holding @p proc, when @p proc is the child of a process host
//! (Nodal, Javascript): what is inserted next to it goes in that host.
static const Process::ProcessModel* hostOf(const QObject* proc) noexcept
{
  auto p = qobject_cast<const Process::ProcessModel*>(proc);
  if(!p)
    return nullptr;
  auto host = qobject_cast<const Process::ProcessModel*>(p->parent());
  return host && host->asHost() ? host : nullptr;
}

static QPointF positionAfterChild(const Process::ProcessModel& proc) noexcept
{
  // Its node was never laid out: room for most of them
  constexpr double room = 320.;
  const double width
      = proc.size() == Command::AddChildProcess::unshownSize()
            ? room
            : nodeFootprint(proc).width();
  return proc.position() + QPointF{width + nodeHorizontalMargin, 0.};
}

QPointF newChildPosition(const Process::ProcessHost& host) noexcept
{
  QPointF pos{20., 20.};
  for(const auto& child : host.childProcesses())
    if(!child.madeByParent())
      pos.setX(std::max(pos.x(), positionAfterChild(child).x()));
  return pos;
}

static QPointF positionBeforeChild(const Process::ProcessModel& proc) noexcept
{
  return proc.position() - QPointF{proc.size().width() + 40., 0.};
}

// The port a cable starts from may belong to a process nested deeper than
// `itv`: only its direct children share the interval's nodal coordinates.
static QPointF
positionAfterSourceOf(const IntervalModel& itv, const Process::Port& source) noexcept
{
  if(auto proc = qobject_cast<Process::ProcessModel*>(source.parent()))
    if(proc->parent() == &itv)
      return newProcessPositionAfter(itv, *proc);
  return newProcessPosition(itv);
}

void placeNodesNear(
    Command::Macro& m, const IntervalModel& interval, QPointF pos,
    std::span<const Process::ProcessModel* const> nodes)
{
  QRectF bounds;
  for(const auto* node : nodes)
    bounds |= QRectF{node->position(), nodeFootprint(*node)};

  const QPointF delta
      = freeProcessPositionNear(interval, pos, bounds.size(), nodes) - bounds.topLeft();
  if(delta.isNull())
    return;
  for(const auto* node : nodes)
    m.setProperty<Process::ProcessModel::p_position>(*node, node->position() + delta);
}

void createProcessInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::ProcessData& dat, std::optional<TimeVal> tv,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)> setup,
    const Process::Cable& cbl, std::optional<QPointF> nodePos)
{
  auto& orig_source = cbl.source().find(context);
  SCORE_ASSERT(orig_source.type() == cbl.sink().find(context).type());

  if(auto host = hostOf(orig_source.parent()))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, context};
    auto& source = *static_cast<const Process::ProcessModel*>(orig_source.parent());
    auto proc = m.createChildProcess(
        *host, dat.key, dat.customData, positionAfterChild(source));
    if(proc)
    {
      score::Dispatcher_T<Scenario::Command::Macro> disp{m};
      keepPickedName(*proc, dat.prettyName, context.app, disp);
      if(setup)
        setup(*proc, disp);
      insertProcessInCable(disp, context, model, *proc, cbl);
      makeRoom(m, *proc, context);
      context.selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv = Scenario::closestParentInterval(&orig_source))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, context};

    const auto pos
        = nodePos ? *nodePos : positionAfterSourceOf(*parent_itv, orig_source);

    auto proc = m.createProcessInNewSlot(*parent_itv, dat, pos);
    if(proc)
    {
      if(nodePos)
        placeNodesNear(m, *parent_itv, *nodePos,
            std::array<const Process::ProcessModel*, 1>{proc});

      score::Dispatcher_T<Scenario::Command::Macro> disp{m};
      if(setup)
        setup(*proc, disp);

      // TODO all of this should be made atomic...
      insertProcessInCable(disp, context, model, *proc, cbl);

      context.selectionStack.pushNewSelection({proc});
    }

    m.commit();
  }
}

void moveProcessInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::ProcessModel& proc, const Process::Cable& cbl,
    std::optional<QPointF> nodePos, bool slot)
{
  if(!canInsertProcessInCable(context, proc, cbl))
    return;
  auto& orig_source = cbl.source().find(context);
  auto& source_proc = *static_cast<const Process::ProcessModel*>(orig_source.parent());

  // Where the cable is: its source's host, else its interval.
  QObject* target{};
  QPointF pos;
  if(auto host = hostOf(orig_source.parent()))
  {
    target = const_cast<Process::ProcessModel*>(host);
    pos = positionAfterChild(source_proc);
  }
  else if(auto itv = Scenario::closestParentInterval(&orig_source))
  {
    target = itv;
    pos = nodePos ? *nodePos : positionAfterSourceOf(*itv, orig_source);
  }
  if(!target)
    return;

  Command::Macro m{new Command::DropProcessInIntervalMacro, context};
  const Process::ProcessModel* moved = &proc;
  auto left = slot && proc.parent() != target
                  ? qobject_cast<const IntervalModel*>(proc.parent())
                  : nullptr;
  if(proc.parent() != target)
  {
    if(!Command::ReparentProcess::canMove(proc, *target))
      return;
    auto cmd = new Command::ReparentProcess{proc, *target, pos};
    const auto id = cmd->newProcessId();
    m.submit(cmd);
    moved = nullptr;
    for(auto child : target->findChildren<Process::ProcessModel*>(
            QString{}, Qt::FindDirectChildrenOnly))
      if(child->id() == id)
        moved = child;
    if(!moved)
    {
      m.commit();
      return;
    }
  }
  if(auto itv = qobject_cast<const IntervalModel*>(target); itv && nodePos)
    placeNodesNear(
        m, *itv, *nodePos, std::array<const Process::ProcessModel*, 1>{moved});

  score::Dispatcher_T<Scenario::Command::Macro> disp{m};
  insertProcessInCable(disp, context, model, *moved, cbl);
  context.selectionStack.pushNewSelection({const_cast<Process::ProcessModel*>(moved)});
  if(left)
    removeEmptiedBox(m, *left);
  m.commit();
}

void loadPresetInCable(
    const Process::Context& context, const Scenario::ScenarioDocumentModel& model,
    const Process::Preset& dat, const Process::Cable& cbl,
    std::optional<QPointF> nodePos)
{
  auto& orig_source = cbl.source().find(context);
  SCORE_ASSERT(orig_source.type() == cbl.sink().find(context).type());

  if(auto host = hostOf(orig_source.parent()))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, context};
    auto& source = *static_cast<const Process::ProcessModel*>(orig_source.parent());
    auto proc = m.loadChildProcessFromPreset(*host, dat, positionAfterChild(source));
    if(proc)
    {
      score::Dispatcher_T<Scenario::Command::Macro> disp{m};
      insertProcessInCable(disp, context, model, *proc, cbl);
      makeRoom(m, *proc, context);
      context.selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv = Scenario::closestParentInterval(&orig_source))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, context};

    const auto pos
        = nodePos ? *nodePos : positionAfterSourceOf(*parent_itv, orig_source);

    auto proc = m.loadProcessFromPreset(*parent_itv, dat, pos);
    if(proc)
    {
      if(nodePos)
        placeNodesNear(m, *parent_itv, *nodePos,
            std::array<const Process::ProcessModel*, 1>{proc});

      score::Dispatcher_T<Scenario::Command::Macro> disp{m};

      // TODO all of this should be made atomic...
      insertProcessInCable(disp, context, model, *proc, cbl);

      context.selectionStack.pushNewSelection({proc});
    }

    m.commit();
  }
}

void createProcessBeforePort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::ProcessData& dat,
    std::optional<TimeVal> tv,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)> setup,
    const Process::ProcessModel& parentProcess, const Process::Inlet& p)
{
  if(auto host = hostOf(&parentProcess))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    auto proc = m.createChildProcess(
        *host, dat.key, dat.customData, positionBeforeChild(parentProcess));
    if(proc)
    {
      score::Dispatcher_T<Scenario::Command::Macro> disp{m};
      keepPickedName(*proc, dat.prettyName, parent.context().app, disp);
      if(setup)
        setup(*proc, disp);
      if(auto new_outlet = firstOutletOfType(*proc, p.type()))
        chainBeforeInlet(m, parent.model(), *new_outlet, p, *proc);
      makeRoom(m, *proc, parent.context());
      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv
          = Scenario::closestParentInterval(const_cast<Process::Inlet*>(&p)))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};

    auto proc = m.createProcessInNewSlot(*parent_itv, dat, QPointF{});
    if(proc)
    {
      if(setup)
      {
        score::Dispatcher_T<Scenario::Command::Macro> disp{m};
        setup(*proc, disp);
      }

      const auto pos = newProcessPositionBefore(*parent_itv, parentProcess, proc);
      m.setProperty<Process::ProcessModel::p_position>(*proc, pos);

      // TODO all of this should be made atomic...
      if(auto new_outlet = firstOutletOfType(*proc, p.type()))
        chainBeforeInlet(m, parent.model(), *new_outlet, p, *proc);

      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
}

void createProcessAfterPort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::ProcessData& dat,
    std::optional<TimeVal> tv,
    std::function<void(Process::ProcessModel&, score::Dispatcher&)> setup,
    const Process::ProcessModel& parentProcess, const Process::Outlet& p,
    bool tryOtherOutlets)
{
  if(auto host = hostOf(&parentProcess))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    auto proc = m.createChildProcess(
        *host, dat.key, dat.customData, positionAfterChild(parentProcess));
    if(proc)
    {
      score::Dispatcher_T<Scenario::Command::Macro> disp{m};
      keepPickedName(*proc, dat.prettyName, parent.context().app, disp);
      if(setup)
        setup(*proc, disp);
      auto [src, new_inlet]
          = matchOutletToNewProcess(parentProcess, p, *proc, tryOtherOutlets);
      if(new_inlet)
        chainAfterOutlet(m, parent.model(), *src, *new_inlet, *proc);
      makeRoom(m, *proc, parent.context());
      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv
          = Scenario::closestParentInterval(const_cast<Process::Outlet*>(&p)))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};

    const auto pos = newProcessPositionAfter(*parent_itv, parentProcess);
    auto proc = m.createProcessInNewSlot(*parent_itv, dat, pos);
    if(proc)
    {
      if(setup)
      {
        score::Dispatcher_T<Scenario::Command::Macro> disp{m};
        setup(*proc, disp);
      }

      // TODO all of this should be made atomic...
      auto [src, new_inlet]
          = matchOutletToNewProcess(parentProcess, p, *proc, tryOtherOutlets);
      if(new_inlet)
        chainAfterOutlet(m, parent.model(), *src, *new_inlet, *proc);

      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
}

void loadPresetBeforePort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::Preset& dat,
    const Process::ProcessModel& parentProcess, const Process::Inlet& p)
{
  if(auto host = hostOf(&parentProcess))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    auto proc
        = m.loadChildProcessFromPreset(*host, dat, positionBeforeChild(parentProcess));
    if(proc)
    {
      if(auto new_outlet = firstOutletOfType(*proc, p.type()))
        chainBeforeInlet(m, parent.model(), *new_outlet, p, *proc);
      makeRoom(m, *proc, parent.context());
      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv
          = Scenario::closestParentInterval(const_cast<Process::Inlet*>(&p)))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};

    auto proc = m.loadProcessFromPreset(*parent_itv, dat, QPointF{});
    if(proc)
    {
      const auto pos = newProcessPositionBefore(*parent_itv, parentProcess, proc);
      m.setProperty<Process::ProcessModel::p_position>(*proc, pos);

      // TODO all of this should be made atomic...
      if(auto new_outlet = firstOutletOfType(*proc, p.type()))
        chainBeforeInlet(m, parent.model(), *new_outlet, p, *proc);

      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
}

void loadPresetAfterPort(
    Scenario::ScenarioDocumentPresenter& parent, const Process::Preset& dat,
    const Process::ProcessModel& parentProcess, const Process::Outlet& p,
    bool tryOtherOutlets)
{
  if(auto host = hostOf(&parentProcess))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};
    auto proc
        = m.loadChildProcessFromPreset(*host, dat, positionAfterChild(parentProcess));
    if(proc)
    {
      auto [src, new_inlet]
          = matchOutletToNewProcess(parentProcess, p, *proc, tryOtherOutlets);
      if(new_inlet)
        chainAfterOutlet(m, parent.model(), *src, *new_inlet, *proc);
      makeRoom(m, *proc, parent.context());
      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
  else if(auto parent_itv
          = Scenario::closestParentInterval(const_cast<Process::Outlet*>(&p)))
  {
    Command::Macro m{new Command::DropProcessInIntervalMacro, parent.context()};

    const auto pos = newProcessPositionAfter(*parent_itv, parentProcess);
    auto proc = m.loadProcessFromPreset(*parent_itv, dat, pos);
    if(proc)
    {
      // TODO all of this should be made atomic...
      auto [src, new_inlet]
          = matchOutletToNewProcess(parentProcess, p, *proc, tryOtherOutlets);
      if(new_inlet)
        chainAfterOutlet(m, parent.model(), *src, *new_inlet, *proc);

      parent.context().selectionStack.pushNewSelection({proc});
    }
    m.commit();
  }
}

bool cableNewProcessToPort(
    Command::Macro& m, const score::DocumentContext& ctx,
    const Scenario::IntervalModel& interval, Process::ProcessModel& proc,
    const Process::Port& from, std::optional<QPointF> nodePos,
    const std::function<bool(Process::ProcessModel&, score::Dispatcher&)>& setup)
{
  // The port may be in a process, or in a port of one (an audio outlet's gain)
  auto* fromProc = Process::parentProcess(&from);
  auto* outlet = qobject_cast<const Process::Outlet*>(&from);
  auto* inlet = qobject_cast<const Process::Inlet*>(&from);

  // Its size is known once it exists
  const bool sameInterval = fromProc && fromProc->parent() == &interval;
  QPointF pos;
  if(nodePos)
  {
    // The port that gets the cable on the cursor's side: an inlet on its
    // left edge, an outlet on its right one
    const auto size = nodeFootprint(proc);
    QPointF desired{nodePos->x(), nodePos->y() - 10.};
    if(inlet)
      desired.rx() -= size.width();
    pos = freeProcessPositionNear(interval, desired, size, &proc);
  }
  else if(sameInterval)
  {
    pos = outlet ? newProcessPositionAfter(interval, *fromProc, &proc)
                 : newProcessPositionBefore(interval, *fromProc, &proc);
  }
  else
  {
    pos = newProcessPosition(interval);
  }
  m.setProperty<Process::ProcessModel::p_position>(proc, pos);

  if(setup)
  {
    score::Dispatcher_T<Scenario::Command::Macro> disp{m};
    if(!setup(proc, disp))
      return false;
  }

  // In another interval, which lives for another time: a plain cable. The
  // routing of the port (its address, an audio outlet's propagation) is only
  // handed over along a chain that lives as long.
  auto& sm = ctx.model<Scenario::ScenarioDocumentModel>();
  if(outlet)
  {
    const auto new_inlet = firstInletOfType(proc, outlet->type());
    if(!new_inlet)
      return false;
    if(sameInterval)
      chainAfterOutlet(m, sm, *outlet, *new_inlet, proc);
    else
      m.createCable(sm, *outlet, *new_inlet, Process::CableType::ImmediateGlutton);
    return true;
  }
  if(inlet)
  {
    const auto new_outlet = firstOutletOfType(proc, inlet->type());
    if(!new_outlet)
      return false;
    if(sameInterval)
      chainBeforeInlet(m, sm, *new_outlet, *inlet, proc);
    else
      m.createCable(sm, *new_outlet, *inlet, Process::CableType::ImmediateGlutton);
    return true;
  }
  return false;
}

Process::ProcessModel* addProcessCabledToPort(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
    const Process::Port& from, std::optional<QPointF> nodePos,
    const std::function<Process::ProcessModel*(Command::Macro&)>& create,
    const std::function<bool(Process::ProcessModel&, score::Dispatcher&)>& setup)
{
  Command::Macro m{new Command::DropProcessInIntervalMacro, ctx};
  const auto proc = create(m);
  // Nothing made if it cannot be cabled: the macro rolls back
  if(!proc || !cableNewProcessToPort(m, ctx, interval, *proc, from, nodePos, setup))
    return nullptr;
  // A rack folded away would hide it
  m.showRack(interval);
  m.commit();
  ctx.selectionStack.pushNewSelection({proc});
  return proc;
}
}
