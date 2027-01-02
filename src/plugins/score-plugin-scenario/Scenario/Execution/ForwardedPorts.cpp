#include "ForwardedPorts.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Process.hpp>

#include <Dataflow/UserPorts.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPorts.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>

namespace Execution
{
ForwardedPorts::ForwardedPorts(
    const Process::ProcessModel& process, const Dataflow::UserPortList& ports,
    const std::shared_ptr<ossia::graph_node>& node, const Context& ctx, QObject* parent)
    : ForwardedPorts{
          process, [&ports] { return ports.outlets(); }, node, ctx, parent}
{
}

ForwardedPorts::ForwardedPorts(
    const Process::ProcessModel& process, std::function<Process::Outlets()> outlets,
    const std::shared_ptr<ossia::graph_node>& node, const Context& ctx, QObject* parent)
    : QObject{parent}
    , m_ctx{ctx}
    , m_owner{process}
    , m_outlets{std::move(outlets)}
    , m_node{node}
{
  update();
  connect(
      &process, &Process::ProcessModel::outletsChanged, this, &ForwardedPorts::update);
}

ForwardedPorts::ForwardedPorts(
    const Scenario::IntervalModel& interval,
    const std::shared_ptr<ossia::graph_node>& node, const Context& ctx, QObject* parent)
    : QObject{parent}
    , m_ctx{ctx}
    , m_owner{interval}
    , m_node{node}
{
  // One that was used stays: what it has plays on
  const auto used = [](const auto& ports, const auto& before) {
    std::remove_cvref_t<decltype(before)> res;
    for(const auto& port : ports)
      if(port && (Scenario::isUsed(*port) || ossia::contains(before, port.get())))
        res.push_back(port.get());
    return res;
  };
  m_outlets = [&interval, this, used] {
    const auto res = used(interval.otherOutlets, m_forwarded);
    return Process::Outlets(res.begin(), res.end());
  };
  m_inlets = [&interval, this, used] {
    const auto res = used(interval.otherInlets, m_received);
    return Process::Inlets(res.begin(), res.end());
  };
  update();
  const auto watch = [this](const auto& ports) {
    for(const auto& port : ports)
      if(port)
      {
        con(*port, &Process::Port::cablesChanged, this, &ForwardedPorts::update);
        con(*port, &Process::Port::addressChanged, this, &ForwardedPorts::update);
      }
  };
  watch(interval.otherInlets);
  watch(interval.otherOutlets);
  for(const auto& port : interval.otherOutlets)
    if(port)
      con(*port, &Process::Outlet::propagateChanged, this, &ForwardedPorts::update);
}

ForwardedPorts::~ForwardedPorts() = default;

void ForwardedPorts::setForwards(Process::PortType type, bool forwards, bool alone)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_ctx.executionQueue.enqueue(
      [wg = std::weak_ptr{m_ctx.execGraph}, n = std::weak_ptr{m_node},
       which = portKind(type), forwards, alone,
       stock = ForwardStock::make(m_owner, m_ctx)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto g = wg.lock();
    auto fw = std::dynamic_pointer_cast<ossia::nodes::forward_node>(n.lock());
    if(g && fw)
      stock->missing
          = !ossia::nodes::set_forwards(*g, fw, which, forwards, stock->ports, alone);
    ForwardStock::release(std::move(stock));
  });
}

ossia::nodes::forward_ports* ForwardedPorts::execPorts()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(m_execPorts)
    return m_execPorts;
  auto fw = std::dynamic_pointer_cast<ossia::nodes::forward_node>(m_node);
  if(!fw)
    return nullptr;

  auto ports = std::make_unique<ossia::nodes::forward_ports>();
  ports->graphics = m_ctx.setup.graphicsForward();
  m_execPorts = ports.get();
  m_ctx.executionQueue.enqueue(
      [fw, wg = std::weak_ptr{m_ctx.execGraph}, ports = std::move(ports), gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto old = fw->set_ports(std::move(ports), wg.lock().get());
    if(!old)
      return;
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(gc(std::move(old)));
  });
  return m_execPorts;
}

ossia::outlet* ForwardedPorts::outletOf(Process::PortType type)
{
  if(type == Process::PortType::Audio)
  {
    const auto fw = dynamic_cast<ossia::nodes::forward_node*>(m_node.get());
    return fw ? &fw->audio_out : nullptr;
  }
  const auto ports = execPorts();
  return ports ? ossia::nodes::forward_node::outlet_of(*ports, portKind(type)) : nullptr;
}

//! Those it got before it was registered
void ForwardedPorts::connectCables(const Process::Port& port)
{
  auto& setup = m_ctx.setup;
  if(!m_ctx.created)
    return;
  for(const auto& path : port.cables())
    if(const auto cable = path.try_find(m_ctx.doc);
       cable && !setup.m_cables.contains(cable->id()))
      setup.connectCable(*cable);
}

void ForwardedPorts::update()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto& setup = m_ctx.setup;
  if(m_inlets)
    for(auto port : m_inlets())
      if(!ossia::contains(m_received, port))
        if(const auto exec = execPorts())
          if(const auto in
             = ossia::nodes::forward_node::inlet_of(*exec, portKind(port->type())))
          {
            m_received.push_back(port);
            setup.register_inlet(*port, in, m_node);
            connectCables(*port);
          }

  const auto ports = m_outlets();
  if(ports.empty() && m_forwarded.empty())
    return;

  for(auto it = m_forwarded.begin(); it != m_forwarded.end();)
  {
    auto port = *it;
    if(ossia::contains(ports, port))
    {
      ++it;
      continue;
    }
    QObject::disconnect(port, nullptr, this, nullptr);
    setup.unregister_outlet(*port, m_node);
    // The weights it had are freed with the closure, off the audio thread
    m_ctx.executionQueue.enqueue(
        [n = m_node, out = outletOf(port->type()), pan = ossia::double_vector{}]() mutable {
      out->address = {};
      if(out->which() == ossia::audio_port::which)
      {
        auto& audio = static_cast<ossia::audio_outlet&>(*out);
        audio.gain = 1.;
        audio.swap_pan(pan);
        audio.upmix = ossia::audio_outlet::upmix_mode::none;
      }
    });
    setForwards(port->type(), true);
    it = m_forwarded.erase(it);
  }

  for(auto port : ports)
  {
    if(ossia::contains(m_forwarded, port))
      continue;
    const auto out = outletOf(port->type());
    if(!out)
      continue;
    m_forwarded.push_back(port);
    setup.register_outlet(*port, out, m_node);
    if(m_inlets)
      connectCables(*port);
    const auto forward = [this, port] {
      setForwards(
          port->type(), Process::isSentToParent(*port), Process::isInMixedGraph(*port));
    };
    forward();
    watchSentToParent(*port, *this, forward);
  }
}
}
