#include "ClipFade.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/clip.hpp>

#include <Clips/ClipModel.hpp>
#include <Clips/ClipPorts.hpp>

namespace Clips
{
FadeComponent::FadeComponent(
    const ClipModel& clip, std::shared_ptr<ossia::clip> played,
    const Execution::Context& ctx)
    : m_clip{clip}
    , m_ctx{ctx}
    , m_played{std::move(played)}
{
  ctx.setup.sharedPorts.insert_or_assign(&clip, this);
}

FadeComponent::~FadeComponent() = default;

std::pair<ossia::node_ptr, ossia::outlet_ptr>
FadeComponent::source(const Id<Process::Port>& inlet)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(inlet != fadePortId || !m_played)
    return {};
  if(const auto port = fadePort(m_clip); port != m_port)
  {
    if(m_port)
      QObject::disconnect(m_port, nullptr, this, nullptr);
    m_port = port;
    if(port)
      connect(port, &Process::Port::cablesChanged, this, &FadeComponent::on_cablesChanged);
  }
  if(!m_port || m_port->cables().empty())
    return {};
  if(!m_node)
  {
    auto node = std::make_shared<ossia::nodes::fade_level_node>();
    node->prepare(*m_ctx.execState);
    m_ctx.setup.register_node({}, {}, node);
    setNode(std::move(node));
  }
  return {m_node, m_node->root_outputs().front()};
}

void FadeComponent::on_cablesChanged()
{
  const bool cabled = m_port && !m_port->cables().empty();
  if(cabled == bool(m_node))
    return;
  changed();
  if(!cabled)
    setNode({});
}

void FadeComponent::setNode(ossia::node_ptr node)
{
  m_ctx.executionQueue.enqueue(
      [clip = m_played, node, gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    std::swap(clip->fade_level, node);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(clip), std::move(node)));
  });
  std::swap(m_node, node);
  if(node)
    m_ctx.setup.unregister_node({}, {}, node);
}

void FadeComponent::cleanup()
{
  m_ctx.setup.sharedPorts.erase(&m_clip);
  if(m_port)
    QObject::disconnect(m_port, nullptr, this, nullptr);
  if(m_node)
    setNode({});
  m_played.reset();
}
}
