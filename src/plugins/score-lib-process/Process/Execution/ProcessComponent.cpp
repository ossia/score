// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ProcessComponent.hpp"

#include <Process/Execution/FreedOffAudioNode.hpp>
#include <Process/Execution/GraphicsForwarding.hpp>

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <ossia/detail/thread.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Execution::ProcessComponent)

namespace Execution
{
ProcessComponent::~ProcessComponent() = default;
GraphicsForwarding::~GraphicsForwarding() = default;
ProcessComponentFactory::~ProcessComponentFactory() = default;
ProcessComponentFactoryList::~ProcessComponentFactoryList() = default;

FreedOffAudioNode::~FreedOffAudioNode() = default;

bool clearedOnAudio(const ossia::graph_node& node) noexcept
{
  return !dynamic_cast<const FreedOffAudioNode*>(&node);
}

void ProcessComponent::lazy_init() { }

void ProcessComponent::aboutToSeek(ossia::time_value) { }

bool ProcessComponent::isLoaded(ossia::time_value) const
{
  return true;
}

ossia::time_value ProcessComponent::contentDate(ossia::time_value date) const
{
  const auto& model = process();
  if(const auto loop = system().time(model.loopDuration()).impl;
     model.loops() && loop > 0)
    date.impl = ((date.impl % loop) + loop) % loop;
  return date + system().time(model.startOffset());
}

void ProcessComponent::setRestartable(bool b, ossia::time_value)
{
  if(b)
    ProcessComponent::reserveRequests(ossia::graph_node::split_requests);
}

void ProcessComponent::reserveRequests(std::size_t count)
{
  reserveNodeRequests(node, count);
}

void ProcessComponent::reserveNodeRequests(const ossia::node_ptr& n, std::size_t count)
{
  if(!n)
    return;
  auto room = std::make_unique<ossia::token_request_vec>();
  room->reserve(count);
  in_exec([n, room = std::move(room)] { n->swap_requests_room(*room); });
}

ProcessComponent::ProcessComponent(
    Process::ProcessModel& proc, const Context& ctx, const QString& name,
    QObject* parent)
    : Process::GenericProcessComponent<const Context>{proc, ctx, name, parent}
{
}

void ProcessComponent::cleanup()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  node.reset();
  if(m_ossia_process)
  {
    this->system().setup.unregister_node(process(), m_ossia_process->node);
    const bool clear
        = m_ossia_process->node && clearedOnAudio(*m_ossia_process->node);
    in_exec([gcq = weak_gc, proc = std::move(m_ossia_process), clear] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);

      if(clear && proc->node.use_count() > 0)
        proc->node->clear();

      // SCORE_ASSERT(proc->node.use_count() <= 1);

      if(auto q = gcq.lock())
        q->enqueue(gc(std::move(proc->node)));
      else
        proc->node.reset();
    });
  }
  m_ossia_process.reset();
}
}
