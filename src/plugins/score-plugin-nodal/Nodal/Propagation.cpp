#include "Propagation.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Nodal/Process.hpp>

namespace Nodal
{
//! What is in a mixer is heard through its own outlets only.
static Process::ProcessHost* gatheringHost(const Process::ProcessModel& process)
{
  const auto host = const_cast<Process::ProcessModel&>(process).asHost();
  return host && !host->mixesGraphs() ? host : nullptr;
}

static bool sendsAudio(const Process::ProcessModel& process)
{
  const auto nodal = qobject_cast<const Model*>(&process);
  const auto isOwn = [&](const Process::Outlet* o) {
    return nodal && o == nodal->outlet.get();
  };
  if(ossia::any_of(process.outlets(), [&](const Process::Outlet* o) {
    return o->type() == Process::PortType::Audio && !isOwn(o)
           && Process::isPropagated(*o);
  }))
    return true;
  if(nodal && !Process::isPropagated(*nodal->outlet))
    return false;
  if(const auto inside = nodal ? nodal->innerPort(*nodal->outlet) : nullptr;
     inside && !inside->cables().empty())
    return true;
  return propagatesAudio(process);
}

bool propagatesAudio(const Process::ProcessModel& graph)
{
  const auto host = gatheringHost(graph);
  return host && ossia::any_of(host->childProcesses(), sendsAudio);
}

PropagationWatch::PropagationWatch(
    Process::ProcessModel& graph, std::function<void()> changed,
    std::function<void()> renamed)
    : m_graph{graph}
    , m_changed{std::move(changed)}
    , m_renamed{std::move(renamed)}
{
  if(const auto host = gatheringHost(graph))
    watch(*host);
}

PropagationWatch::~PropagationWatch() = default;

void PropagationWatch::watch(Process::ProcessHost& host)
{
  auto& children = host.childProcesses();
  children.mutable_added.connect<&PropagationWatch::added>(this);
  children.removed.connect<&PropagationWatch::removed>(this);
  for(const auto& child : children)
    watch(child);
}

void PropagationWatch::watch(const Process::ProcessModel& process)
{
  connect(
      &process, &Process::ProcessModel::outletsChanged, this, [this, &process] {
    watchOutlets(process);
    m_changed();
  });
  connect(
      &process, &Process::ProcessModel::prettyNameChanged, this,
      &PropagationWatch::renamed);
  watchOutlets(process);
  if(const auto inner = gatheringHost(process))
    watch(*inner);
}

void PropagationWatch::unwatch(const Process::ProcessModel& process)
{
  QObject::disconnect(&process, nullptr, this, nullptr);
  for(const auto outlet : process.outlets())
    QObject::disconnect(outlet, nullptr, this, nullptr);
  if(const auto inner = gatheringHost(process))
  {
    auto& children = inner->childProcesses();
    children.mutable_added.disconnect<&PropagationWatch::added>(this);
    children.removed.disconnect<&PropagationWatch::removed>(this);
    for(const auto& child : children)
      unwatch(child);
  }
}

void PropagationWatch::watchOutlets(const Process::ProcessModel& process)
{
  for(const auto outlet : process.outlets())
  {
    if(outlet->type() != Process::PortType::Audio)
      continue;
    connect(
        outlet, &Process::Outlet::propagateChanged, this, &PropagationWatch::changed,
        Qt::UniqueConnection);
    connect(
        outlet, &Process::Port::cablesChanged, this, &PropagationWatch::changed,
        Qt::UniqueConnection);
    connect(
        outlet, &Process::Port::cableSwitched, this, &PropagationWatch::changed,
        Qt::UniqueConnection);
  }
}

void PropagationWatch::added(Process::ProcessModel& process)
{
  watch(process);
  m_changed();
}

void PropagationWatch::removed(const Process::ProcessModel& process)
{
  unwatch(process);
  m_changed();
}

void PropagationWatch::changed()
{
  m_changed();
}

void PropagationWatch::renamed()
{
  if(m_renamed)
    m_renamed();
}
}
