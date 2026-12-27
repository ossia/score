#include "ForwardedPorts.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Process.hpp>

#include <Dataflow/UserPorts.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>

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
    , m_process{process}
    , m_outlets{std::move(outlets)}
    , m_node{node}
{
  update();
  connect(
      &process, &Process::ProcessModel::outletsChanged, this, &ForwardedPorts::update);
}

ForwardedPorts::~ForwardedPorts() = default;

void ForwardedPorts::setForwards(Process::PortType type, bool forwards, bool alone)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_ctx.executionQueue.enqueue(
      [wg = std::weak_ptr{m_ctx.execGraph}, n = std::weak_ptr{m_node},
       which = portKind(type), forwards, alone,
       stock = ForwardStock::make(m_process, m_ctx)]() mutable {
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

void ForwardedPorts::update()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const auto ports = m_outlets();
  if(ports.empty() && m_forwarded.empty())
    return;
  auto& setup = m_ctx.setup;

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
    const auto forward = [this, port] {
      setForwards(
          port->type(), Process::isSentToParent(*port), Process::isInMixedGraph(*port));
    };
    forward();
    watchSentToParent(*port, *this, forward);
  }
}
}
