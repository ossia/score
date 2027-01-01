#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>

#include <score/document/DocumentInterface.hpp>

#include <ossia/detail/algorithms.hpp>

#include <array>

namespace Dataflow
{
static const UserPortList* outputsIn(const Process::ProcessModel* container) noexcept
{
  const auto ports
      = container ? dynamic_cast<const UserPortList*>(container->userPorts()) : nullptr;
  return ports && ports->hasOutputs() ? ports : nullptr;
}

const UserPortList* outputsAround(const Process::ProcessModel& process) noexcept
{
  return process.madeByParent() ? nullptr : outputsIn(Process::parentProcess(&process));
}

bool isOfOutputs(const Process::Port& sink) noexcept
{
  const auto process = qobject_cast<const Process::ProcessModel*>(sink.parent());
  return process && process->madeByParent() && qobject_cast<const Process::Inlet*>(&sink)
         && sink.type() != Process::PortType::Message;
}

static const Process::ProcessModel* processOf(const Process::Outlet& outlet) noexcept
{
  return qobject_cast<const Process::ProcessModel*>(outlet.parent());
}

bool cableToOutputs(Scenario::Command::Macro& m, const Process::Outlet& outlet)
{
  const auto process = processOf(outlet);
  const auto ports = process ? outputsAround(*process) : nullptr;
  if(!ports)
    return false;
  const auto type = outlet.type();
  const auto& owner = *Process::parentProcess(process);
  const auto before = owner.outlets();
  while(const auto cmd = ports->makeOutput(*process, type))
    m.submit(cmd);
  const auto sink = ports->output(*process, type);
  if(!sink)
    return false;

  // It still goes where it went without this outlet
  if(const auto mixer = Process::asHost(static_cast<const QObject*>(owner.parent()));
     outlet.propagate() && !(mixer && mixer->mixesGraphs()))
    for(const Process::Outlet* made : owner.outlets())
      if(made->type() == type && !made->propagate() && !ossia::contains(before, made))
        m.submit(new Process::SetPropagate{*made, true});

  m.createCable(
      score::IDocument::documentContext(owner).model<Scenario::ScenarioDocumentModel>(),
      outlet, *sink, Process::CableType::ImmediateGlutton);
  return true;
}

void removeFromOutputs(Scenario::Command::Macro& m, const Process::Outlet& outlet)
{
  const auto& ctx = score::IDocument::documentContext(outlet);
  const auto& doc = ctx.model<Scenario::ScenarioDocumentModel>();
  const auto cables = outlet.cables();
  for(const auto& path : cables)
    if(const auto cable = path.try_find(ctx))
      if(const auto sink = cable->sink().try_find(ctx); sink && isOfOutputs(*sink))
        m.removeCable(doc, *cable);
}

void setPropagates(
    Scenario::Command::Macro& m, const Process::Outlet& outlet, bool propagates)
{
  const auto process = processOf(outlet);
  if(process && outputsAround(*process))
  {
    removeFromOutputs(m, outlet);
    if(propagates != outlet.propagate())
      m.submit(new Process::SetPropagate{outlet, propagates});
    if(propagates)
      cableToOutputs(m, outlet);
  }
  else if(propagates != outlet.propagate())
  {
    m.submit(new Process::SetPropagate{outlet, propagates});
  }
}

static bool givesSound(const Process::ProcessModel& process) noexcept
{
  const auto host = process.asHost();
  return (host && host->portOnDemand(Process::PortType::Audio, false))
         || ossia::any_of(process.outlets(), [](const Process::Outlet* o) {
              return o->type() == Process::PortType::Audio;
            });
}

bool replacesOutput(const Process::Outlet& source, const Process::Inlet& sink) noexcept
{
  const auto to = Process::parentProcess(&sink);
  return source.type() == Process::PortType::Audio && to && !isOfOutputs(sink)
         && givesSound(*to) && Process::isCabledToOutputs(source);
}

static bool isCabledByOthers(
    const Process::Inlet& sink, std::span<const Process::ProcessModel* const> added,
    const score::DocumentContext& ctx)
{
  return ossia::any_of(sink.cables(), [&](const Path<Process::Cable>& path) {
    const auto cable = path.try_find(ctx);
    const auto source = cable ? cable->source().try_find(ctx) : nullptr;
    return source
           && !ossia::contains(
               added, qobject_cast<const Process::ProcessModel*>(source->parent()));
  });
}

void cableAdded(
    Scenario::Command::Macro& m, const Process::ProcessHost& host,
    std::span<const Process::ProcessModel* const> processes)
{
  const auto ports = outputsIn(&host.hostProcess());
  if(!ports)
    return;
  const auto& ctx = score::IDocument::documentContext(host.hostProcess());
  const bool chained = !host.chainedSignals().empty();
  static constexpr std::array types{
      Process::PortType::Midi, Process::PortType::Texture, Process::PortType::Geometry};
  std::array<bool, types.size()> taken{};
  for(std::size_t i = 0; i < types.size() && !processes.empty(); i++)
    if(const auto sink = ports->output(*processes.front(), types[i]))
      taken[i] = isCabledByOthers(*sink, processes, ctx);

  for(const auto process : processes)
  {
    if(process->madeByParent())
      continue;
    const auto outlets = process->outlets();
    for(const Process::Outlet* outlet : outlets)
    {
      if(Process::isPropagated(*outlet))
      {
        cableToOutputs(m, *outlet);
        continue;
      }
      const auto it = ossia::find(types, outlet->type());
      if(!chained && it != types.end() && !taken[it - types.begin()]
         && !outlet->propagate() && outlet->cables().empty())
        cableToOutputs(m, *outlet);
    }
  }
  Scenario::clearPortNodes(m, host.childProcesses(), processes, ctx);
}

void leaveOutputs(Scenario::Command::Macro& m, const Process::ProcessModel& process)
{
  if(!outputsAround(process))
    return;
  for(const Process::Outlet* outlet : process.outlets())
  {
    const bool heard = Process::isCabledToOutputs(*outlet);
    removeFromOutputs(m, *outlet);
    if(heard && !outlet->propagate())
      m.submit(new Process::SetPropagate{*outlet, true});
  }
}
}
