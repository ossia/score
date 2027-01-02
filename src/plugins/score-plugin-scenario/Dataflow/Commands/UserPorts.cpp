#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Process.hpp>

#include <Process/Dataflow/Cable.hpp>

#include <Dataflow/Commands/UserPorts.hpp>
#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

namespace Dataflow
{
static UserPortList&
userPorts(const Path<Process::ProcessModel>& path, const score::DocumentContext& ctx)
{
  auto ports = dynamic_cast<UserPortList*>(path.find(ctx).userPorts());
  SCORE_ASSERT(ports);
  return *ports;
}

AddUserPort::AddUserPort(
    const Process::ProcessModel& proc, bool input, Process::PortType type, QString name,
    Id<Process::Port> id, int position)
    : m_path{proc}
    , m_name{std::move(name)}
    , m_id{id}
    , m_position{position}
    , m_type{type}
    , m_input{input}
{
}

void AddUserPort::undo(const score::DocumentContext& ctx) const
{
  auto& ports = userPorts(m_path, ctx);
  if(auto port = ports.find(m_input, m_id))
    ports.remove(*port);
}

void AddUserPort::redo(const score::DocumentContext& ctx) const
{
  auto& ports = userPorts(m_path, ctx);
  if(auto port = Process::makePort(m_input, m_type, m_name, m_id, &m_path.find(ctx)))
    ports.insert(*port, m_position);
}

void AddUserPort::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_name << m_id << m_position << m_type << m_input;
}

void AddUserPort::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_name >> m_id >> m_position >> m_type >> m_input;
}

RemoveUserPort::RemoveUserPort(
    const Process::ProcessModel& proc, const Process::Port& port,
    const score::DocumentContext& ctx)
    : m_path{proc}
    , m_id{port.id()}
    , m_input{qobject_cast<const Process::Inlet*>(&port) != nullptr}
{
  auto& ports = userPorts(m_path, ctx);
  m_position = ports.position(port);

  QObjectList sides{const_cast<Process::Port*>(&port)};
  for(const auto inner : ports.counterparts(port))
    sides.push_back(inner);
  m_counterpart = ports.saveCounterpart(port);
  m_cables = saveCables(sides, ctx);
  if(!m_input && !proc.asHost())
    for(const auto inner : ports.counterparts(port))
      if(isOfOutputs(*inner))
        for(const auto& path : inner->cables())
          if(const auto cable = path.try_find(ctx); cable && cable->enabled())
            if(const auto source = qobject_cast<const Process::Outlet*>(
                   cable->source().try_find(ctx));
               source && !source->propagate())
              m_propagated.emplace_back(*source);

  DataStreamReader s{&m_port};
  Process::save_port(s, port);
}

void RemoveUserPort::redo(const score::DocumentContext& ctx) const
{
  removeCables(m_cables, ctx);
  auto& ports = userPorts(m_path, ctx);
  if(auto port = ports.find(m_input, m_id))
    ports.remove(*port);
  for(const auto& path : m_propagated)
    if(const auto outlet = path.try_find(ctx))
      outlet->setPropagate(true);
}

void RemoveUserPort::undo(const score::DocumentContext& ctx) const
{
  for(const auto& path : m_propagated)
    if(const auto outlet = path.try_find(ctx))
      outlet->setPropagate(false);
  auto& ports = userPorts(m_path, ctx);
  auto& proc = m_path.find(ctx);
  DataStreamWriter s{m_port};
  Process::Port* port{};
  if(m_input)
    port = Process::load_inlet(s, &proc).release();
  else
    port = Process::load_outlet(s, &proc).release();
  if(!port)
    return;

  ports.loadCounterpart(m_input, m_position, m_counterpart);
  ports.insert(*port, m_position);
  (void)restoreCables(m_cables, ctx);
}

void RemoveUserPort::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_id << m_port << m_cables << m_counterpart << m_propagated << m_position
    << m_input;
}

void RemoveUserPort::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_id >> m_port >> m_cables >> m_counterpart >> m_propagated >> m_position
      >> m_input;
}

AddOwnPortInside::AddOwnPortInside(const Process::ProcessModel& proc, bool input)
    : m_path{proc}
    , m_input{input}
{
}

void AddOwnPortInside::undo(const score::DocumentContext& ctx) const
{
  userPorts(m_path, ctx).setOwnPortInside(m_input, false);
}

void AddOwnPortInside::redo(const score::DocumentContext& ctx) const
{
  userPorts(m_path, ctx).setOwnPortInside(m_input, true);
}

void AddOwnPortInside::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_input;
}

void AddOwnPortInside::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_input;
}
}
