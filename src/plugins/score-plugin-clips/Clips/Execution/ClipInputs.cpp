#include "ClipInputs.hpp"

#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>

#include <Dataflow/UserPorts.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>

#include <Clips/ClipPorts.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsUpdate.hpp>

namespace Clips
{
SharedPortsComponent::SharedPortsComponent(
    const Process::ProcessModel& process, const Dataflow::UserPortList& ports,
    Requested inputs, Requested outputs, const Execution::Context& ctx)
    : m_process{process}
    , m_ports{ports}
    , m_ctx{ctx}
    , m_in{.requested = std::move(inputs), .input = true}
    , m_out{.requested = std::move(outputs), .input = false}
{
  ctx.setup.sharedPorts.insert_or_assign(&process, this);
  update(m_in);
  update(m_out);
  connect(&process, &Process::ProcessModel::inletsChanged, this, [this] {
    update(m_in);
  });
  connect(&process, &Process::ProcessModel::outletsChanged, this, [this] {
    update(m_out);
  });
}

SharedPortsComponent::~SharedPortsComponent() = default;

std::pair<ossia::node_ptr, ossia::outlet_ptr>
SharedPortsComponent::source(const Id<Process::Port>& inlet)
{
  for(const auto& p : m_in.pairs)
    if(p.port->id() == inlet)
      return {m_in.node, p.out};
  return {};
}

std::pair<ossia::node_ptr, ossia::inlet_ptr>
SharedPortsComponent::sink(const Id<Process::Port>& outlet)
{
  for(const auto& p : m_out.pairs)
    if(p.port->id() == outlet)
      return {m_out.node, p.in};
  return {};
}

void SharedPortsComponent::setRequested(const Side& side, ossia::node_ptr node)
{
  m_ctx.executionQueue.enqueue([to = side.requested, node = std::move(node),
                                gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    std::swap(*to, node);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(to), std::move(node)));
  });
}

void SharedPortsComponent::update(Side& side)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto ports = portsInClips(m_ports, side.input);
  if(!side.requested || (!side.node && ports.empty()))
    return;

  const auto in = [](const std::vector<Pair>& pairs, const Process::Port* port) {
    return ossia::find_if(pairs, [&](const Pair& p) { return p.port == port; });
  };
  std::vector<Pair> pairs;
  pairs.reserve(ports.size());
  for(const auto port : ports)
  {
    if(const auto it = in(side.pairs, port); it != side.pairs.end())
    {
      pairs.push_back(*it);
      continue;
    }
    const auto& p = pairs.emplace_back(
        port, Nodal::makeInlet(port->type()), Nodal::makeOutlet(port->type()));
    if(side.input)
      p.out->targets.reserve(16);
    else
      p.in->sources.reserve(16);
  }
  if(pairs == side.pairs)
    return;

  auto& setup = m_ctx.setup;
  Execution::Transaction commands{m_ctx};
  const bool first = !side.node;
  if(first)
  {
    side.node = std::make_shared<ossia::nodes::port_forward_node>();
    side.node->graphics = setup.graphicsForward();
    for(const auto& p : pairs)
      side.node->add(p.in, p.out);
    side.node->prepare(*m_ctx.execState);
    setup.register_node({}, {}, side.node, commands);
  }
  else
  {
    for(const auto& p : side.pairs)
    {
      if(in(pairs, p.port) != pairs.end())
        continue;
      if(side.input)
        setup.unregister_inlet(
            static_cast<Process::Inlet&>(*p.port), side.node, commands);
      else
        setup.unregister_outlet(
            static_cast<Process::Outlet&>(*p.port), side.node, commands);
    }
    commands.push_back(
        [n = side.node, ports = std::make_unique<Nodal::PortsUpdate>(side.pairs, pairs),
         wg = std::weak_ptr{m_ctx.execGraph}, gcq = m_ctx.weakGCQueue()]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      ports->apply(*n, wg.lock().get());
      if(auto q = gcq.lock())
        q->enqueue(Execution::gc(std::move(ports)));
    });
  }
  for(const auto& p : pairs)
  {
    if(in(side.pairs, p.port) != side.pairs.end())
      continue;
    if(side.input)
      setup.register_inlet(
          static_cast<Process::Inlet&>(*p.port), p.in, side.node, commands);
    else
      setup.register_outlet(
          static_cast<Process::Outlet&>(*p.port), p.out, side.node, commands);
  }
  side.pairs = std::move(pairs);
  commands.run_all();
  if(first)
    setRequested(side, side.node);
  changed();
}

void SharedPortsComponent::cleanup()
{
  QObject::disconnect(&m_process, nullptr, this, nullptr);
  m_ctx.setup.sharedPorts.erase(&m_process);
  cleanup(m_in);
  cleanup(m_out);
}

void SharedPortsComponent::cleanup(Side& side)
{
  if(side.node)
  {
    setRequested(side, {});
    Process::Inlets inlets;
    Process::Outlets outlets;
    for(const auto& p : side.pairs)
      if(side.input)
        inlets.push_back(static_cast<Process::Inlet*>(p.port));
      else
        outlets.push_back(static_cast<Process::Outlet*>(p.port));
    m_ctx.setup.unregister_node(inlets, outlets, side.node);
  }
  side = {.input = side.input};
}
}
