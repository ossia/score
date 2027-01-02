#include "PortsBlock.hpp"

#include <Process/ProcessHost.hpp>

#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Nodal/Ports.hpp>

#include <limits>

namespace Nodal
{
// Id generation goes on from there without overflow.
static constexpr int32_t inputsNodeId = Process::ownedByHostIds;
static constexpr int32_t outputsNodeId = Process::ownedByHostIds + 1;

PortsModel* portsNode(const PortsBlock::Processes& processes, bool inputs) noexcept
{
  for(auto& n : processes)
    if(auto p = qobject_cast<PortsModel*>(&n); p && p->inputs() == inputs)
      return p;
  return nullptr;
}

PortsBlock::PortsBlock(
    Processes& processes, QObject& parent, bool inputs,
    const score::DocumentContext& ctx)
    : m_processes{processes}
    , m_parent{parent}
    , m_context{ctx}
    , m_inputs{inputs}
{
}

PortsModel* PortsBlock::node() const noexcept
{
  return portsNode(m_processes, m_inputs);
}

Process::Port* PortsBlock::find(const Process::Port& port) const noexcept
{
  const auto n = node();
  const auto inner = n ? n->find(port.id()) : nullptr;
  return inner && inner->type() == port.type() ? inner : nullptr;
}

QPointF PortsBlock::place(
    const Processes& processes, bool inputs, const score::DocumentContext& ctx)
{
  if(ossia::all_of(processes, [](const auto& p) { return p.madeByParent(); }))
    return {inputs ? 0. : 400., 40.};
  double left = std::numeric_limits<double>::max(), right = -left, top = left;
  // Until its node is shown, the size of a process is not known
  const auto shown = [](const Process::ProcessModel& p) {
    return p.size() != Scenario::Command::AddChildProcess::unshownSize()
           && p.size() != Scenario::constructedSize;
  };
  for(auto& p : processes)
  {
    if(p.madeByParent())
      continue;
    left = std::min(left, p.position().x());
    top = std::min(top, p.position().y());
    if(inputs)
      continue;
    const double width
        = shown(p) ? p.size().width() : Scenario::nodeRect(p, ctx).right();
    right = std::max(right, p.position().x() + width);
  }
  return {inputs ? left - 150. : right + 50., top};
}

Process::Port* PortsBlock::insert(
    const Process::Port& port, const QString& name, int position,
    const TimeVal& duration)
{
  auto n = node();
  const bool created = !n;
  if(created)
  {
    Id<Process::ProcessModel> id{m_inputs ? inputsNodeId : outputsNodeId};
    // The first process added after the other one may have it
    if(m_processes.find(id) != m_processes.end())
      id = getStrongId(m_processes);
    n = new PortsModel{duration, id, m_inputs, &m_parent};
    n->setPosition(place(m_processes, m_inputs, m_context));
  }

  const auto inner = Process::makePort(!m_inputs, port.type(), name, port.id(), n);
  if(inner)
  {
    inner->setDescription(port.description());
    n->insert(*inner, position);
  }
  if(created)
    m_processes.add(n);
  return inner;
}

void PortsBlock::remove(const Process::Port& port)
{
  const auto inner = find(port);
  if(!inner)
    return;
  const auto n = node();
  n->remove(*inner);
  if(n->empty())
  {
    m_context.selectionStack.pruneRecursively(n);
    m_processes.remove(*n);
  }
}

QByteArray PortsBlock::save(const Process::Port& port) const
{
  QByteArray data;
  const auto inner = find(port);
  if(!inner)
    return data;
  const auto n = node();
  const bool whole = n->inlets().size() + n->outlets().size() == 1;
  DataStreamReader s{&data};
  s.m_stream << whole;
  if(whole)
  {
    s.m_stream << m_processes.map().position(n->id());
    s.readFrom(static_cast<const Process::ProcessModel&>(*n));
  }
  else
  {
    const auto place = [&](const auto& ports) {
      return int(ossia::find(ports, inner) - ports.begin());
    };
    s.m_stream << (m_inputs ? place(n->outlets()) : place(n->inlets()));
    Process::save_port(s, *inner);
  }
  return data;
}

void PortsBlock::load(const QByteArray& data)
{
  if(data.isEmpty())
    return;
  const auto n = node();
  DataStreamWriter s{data};
  bool whole{};
  int place{};
  s.m_stream >> whole >> place;
  if(whole)
  {
    if(n)
      return;
    auto& pl = s.components.interfaces<Process::ProcessFactoryList>();
    if(auto proc = deserialize_interface(pl, s, m_context, &m_parent))
    {
      m_processes.add(proc);
      m_processes.unsafe_map().setPosition(proc->id(), place);
    }
  }
  else if(n)
  {
    // What comes out of the node of the inputs is an outlet.
    Process::Port* inner{};
    if(m_inputs)
      inner = Process::load_outlet(s, n).release();
    else
      inner = Process::load_inlet(s, n).release();
    if(inner)
      n->insert(*inner, place);
  }
}
}
