#include <Process/Dataflow/PortItem.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_set.hpp>

#include <vector>
namespace Dataflow
{

template <typename Vec>
static bool intersection_empty(const Vec& v1, const Vec& v2)
{
  for(const auto& e1 : v1)
  {
    for(const auto& e2 : v2)
    {
      if(e1 == e2)
        return false;
    }
  }
  return true;
}

std::pair<const Process::Outlet*, const Process::Inlet*> getPortsForConnection(
    const Process::Port& port1,
    const Process::Port& port2)
{
  if(!intersection_empty(port1.cables(), port2.cables()))
    return {};

  if(port1.type() != port2.type())
    return {};

  const Process::Port* source{};
  const Process::Port* sink{};
  auto o1 = qobject_cast<const Process::Outlet*>(&port1);
  auto i2 = qobject_cast<const Process::Inlet*>(&port2);
  if(o1 && i2)
  {
    return {o1, i2};
  }
  else
  {
    auto o2 = qobject_cast<const Process::Outlet*>(&port2);
    auto i1 = qobject_cast<const Process::Inlet*>(&port1);
    return {o2, i1};
  }

  return {};
}

void onCreateCable(
    const score::DocumentContext& ctx, const Process::Port& port1,
    const Process::Port& port2)
{
  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();
  CommandDispatcher<> disp{ctx.commandStack};

  auto [source, sink] = getPortsForConnection(port1, port2);
  if(!source || !sink)
    return;

  Process::CableType cd = Process::CableType::ImmediateGlutton;

  // Feedback handling
  if(port1.parent() == port2.parent())
  {
    // Note: we can't really make it work for now,
    // an intermediary passthrough node is always needed.
    return;
  }
  else
  {
    // Do a quick walk to see if we are already connected by a cable from sink to source
    auto sourceProcess = qobject_cast<const Process::ProcessModel*>(source->parent());
    auto sinkProcess = qobject_cast<const Process::ProcessModel*>(sink->parent());

    if(sourceProcess && sinkProcess)
    {
      if(sourceProcess == sinkProcess)
      {
        cd = Process::CableType::DelayedGlutton;
      }
      else
      {
        std::vector<const Process::ProcessModel*> stack;
        ossia::flat_set<const Process::ProcessModel*> visited;
        stack.reserve(30);
        visited.reserve(30);

        stack.push_back(sinkProcess);

        while(!stack.empty())
        {
          auto current = stack.back();
          stack.pop_back();

          if(current == sourceProcess)
          {
            cd = Process::CableType::DelayedGlutton;
            break;
          }

          // Avoid infinite loops if the graph already contains cycles
          if(visited.count(current))
            continue;

          visited.insert(current);

          // Traverse outlets of the current process.
          for(const auto& outlet : current->outlets())
          {
            for(const auto& cablePath : outlet->cables())
            {
              if(auto cable = cablePath.try_find(ctx); cable && cable->enabled())
              {
                if(auto nextInlet = cable->sink().try_find(ctx))
                {
                  if(auto nextProcess
                     = qobject_cast<const Process::ProcessModel*>(nextInlet->parent()))
                  {
                    stack.push_back(nextProcess);
                  }
                }
              }
            }
          }
        }
      }
    }
  }

  if(!replacesOutput(*source, *sink))
  {
    disp.submit<Dataflow::CreateCable>(
        plug, getStrongId(plug.cables), cd, *source, *sink);
    return;
  }
  Scenario::Command::Macro m{new ReplaceCable, ctx};
  removeFromOutputs(m, *source);
  m.createCable(plug, *source, *sink, cd);
  m.commit();
}

//! Appends the "unplug this end, plug it in newPort" pair into `m`; false when
//! the move is not legal, in which case nothing was appended.
static bool moveCableEndpoint(
    Scenario::Command::Macro& m, const Scenario::ScenarioDocumentModel& plug,
    const score::DocumentContext& ctx, const Process::Cable& currentCable,
    const Process::Port& newPort)
{
  auto old_source = currentCable.source().try_find(ctx);
  auto old_sink = currentCable.sink().try_find(ctx);
  if(!old_source || !old_sink)
    return false;
  if(newPort.type() != old_source->type())
    return false;

  const auto t = currentCable.type();
  if(auto new_source = qobject_cast<const Process::Outlet*>(&newPort))
  {
    auto [source, sink] = getPortsForConnection(*new_source, *old_sink);
    if(!source || !sink)
      return false;

    m.removeCable(plug, currentCable);
    m.createCable(plug, *new_source, *old_sink, t);
    return true;
  }
  else if(auto new_sink = qobject_cast<const Process::Inlet*>(&newPort))
  {
    auto [source, sink] = getPortsForConnection(*old_source, *new_sink);
    if(!source || !sink)
      return false;

    m.removeCable(plug, currentCable);
    m.createCable(plug, *old_source, *new_sink, t);
    return true;
  }
  return false;
}

void replaceCable(
    const score::DocumentContext& ctx, const Process::Cable& currentCable,
    const Process::Port& newPort)
{
  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();

  Scenario::Command::Macro m{new ReplaceCable, ctx};
  if(moveCableEndpoint(m, plug, ctx, currentCable, newPort))
    m.commit();
}

bool moveCableEndpoints(
    Scenario::Command::Macro& m, const score::DocumentContext& ctx,
    std::span<Process::Cable* const> cables, const Process::Port& newPort)
{
  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();
  bool any = false;
  for(auto* cable : cables)
  {
    if(cable)
      any |= moveCableEndpoint(m, plug, ctx, *cable, newPort);
  }
  return any;
}

void moveCableEndpoints(
    const score::DocumentContext& ctx, std::span<Process::Cable* const> cables,
    const Process::Port& newPort)
{
  Scenario::Command::Macro m{new ReplaceCable, ctx};
  if(moveCableEndpoints(m, ctx, cables, newPort))
    m.commit();
}

void removeCablesInOneStep(
    const score::DocumentContext& ctx, std::span<Process::Cable* const> cables)
{
  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();

  // Only the cables the document still has: the caller may have kept the
  // pointers through an event loop
  std::vector<const Process::Cable*> there;
  there.reserve(cables.size());
  for(const auto& cable : plug.cables)
    if(ossia::contains(cables, &cable))
      there.push_back(&cable);
  if(there.empty())
    return;

  Scenario::Command::Macro m{new RemoveCables, ctx};
  for(const auto* cable : there)
    m.removeCable(plug, *cable);
  m.commit();
}

CreateCable::CreateCable(
    const Scenario::ScenarioDocumentModel& dp, Id<Process::Cable> theCable,
    Process::CableType type, const Process::Port& source, const Process::Port& sink)
    : m_model{dp}
    , m_cable{std::move(theCable)}
    , m_dat{type, source, sink}
{
  SCORE_ASSERT(m_dat.source != m_dat.sink);

  if(isOfOutputs(sink))
  {
    m_previousPropagate = static_cast<const Process::Outlet&>(source).propagate();
  }
  else if(source.type() == Process::PortType::Audio)
  {
    if(auto sinkProcess = Process::parentProcess(&sink))
    {
      const auto host = sinkProcess->asHost();
      bool ok = host && host->portOnDemand(Process::PortType::Audio, false);
      for(auto& outlets : sinkProcess->outlets())
      {
        if(outlets->type() == Process::PortType::Audio)
        {
          ok = true;
          break;
        }
      }
      if(ok)
        m_previousPropagate
            = static_cast<const Process::AudioOutlet&>(source).propagate();
    }
  }
}

// We can have cases where source / sink aren't found with nodes with dynamic ports
// that update them randomly so we have to be graceful
void CreateCable::undo(const score::DocumentContext& ctx) const
{
  auto ext = m_model.extend(m_cable);
  auto source = m_dat.source.try_find(ctx);
  if(source)
    source->removeCable(ext);
  if(auto sink = m_dat.sink.try_find(ctx))
    sink->removeCable(ext);
  auto& cables = m_model.find(ctx).cables;
  if(cables.find(m_cable) != cables.end())
    cables.remove(m_cable);

  if(source && m_previousPropagate)
  {
    static_cast<Process::Outlet&>(*source).setPropagate(*m_previousPropagate);
  }
}

void CreateCable::redo(const score::DocumentContext& ctx) const
{
  auto& model = m_model.find(ctx);
  if(model.cables.find(m_cable) != model.cables.end())
    return;
  // The ports may have changed since this command was recorded.
  if(!isValidCable(m_dat, ctx))
    return;

  auto source = m_dat.source.try_find(ctx);
  auto sink = m_dat.sink.try_find(ctx);
  if(!source || !sink)
    return;

  auto c = new Process::Cable{m_cable, m_dat, &model};
  model.cables.add_quiet(c);
  // The sink first: what the source no longer propagates is known to go there.
  sink->addCable(*c);
  source->addCable(*c);
  Process::Cable* added[]{c};
  notifyAddedCables(added, ctx);

  if(m_previousPropagate && *m_previousPropagate)
  {
    static_cast<Process::Outlet&>(*source).setPropagate(false);
  }
}

void CreateCable::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_cable << m_dat << m_previousPropagate;
}

void CreateCable::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_cable >> m_dat >> m_previousPropagate;
}

UpdateCable::UpdateCable(const Process::Cable& cable, Process::CableType newDat)
    : m_model{cable}
    , m_new{newDat}
{
  m_old = cable.type();
}

void UpdateCable::undo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setType(m_old);
}

void UpdateCable::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setType(m_new);
}

void UpdateCable::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new;
}

void UpdateCable::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new;
}

RemoveCable::RemoveCable(
    const Scenario::ScenarioDocumentModel& dp, const Process::Cable& c)
    : m_model{dp}
    , m_cable{c.id()}
    , m_data{saveCable(c, dp.context())}
{
  auto& source = c.source().find(dp.context());
  if(source.type() == Process::PortType::Audio)
  {
    m_previousPropagate = static_cast<const Process::AudioOutlet&>(source).propagate();
  }
}

void RemoveCable::undo(const score::DocumentContext& ctx) const
{
  if(restoreCables({{m_cable, m_data}}, ctx).empty())
    return;

  if(m_previousPropagate)
  {
    static_cast<Process::AudioOutlet&>(m_data.source.find(ctx))
        .setPropagate(*m_previousPropagate);
  }
}

void RemoveCable::redo(const score::DocumentContext& ctx) const
{
  auto& cables = m_model.find(ctx).cables;
  auto cable_it = cables.find(m_cable);
  if(cable_it != cables.end())
  {
    auto& cable = *cable_it;
    auto source = cable.source().try_find(ctx);
    auto sink = cable.sink().try_find(ctx);
    if(source)
      source->removeCable(cable);
    if(sink)
      sink->removeCable(cable);

    cables.remove(m_cable);
  }
}

void RemoveCable::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_cable << m_data << m_previousPropagate;
}

void RemoveCable::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_cable >> m_data >> m_previousPropagate;
}
}
