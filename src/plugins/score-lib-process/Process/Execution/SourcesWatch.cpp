#include "SourcesWatch.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <ossia/dataflow/for_each_port.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>

namespace Execution
{
SourcesWatch::SourcesWatch(
    const Process::Inlet& inlet, const Execution::Context& ctx,
    std::span<const Process::Cable* const> cables)
    : m_context{ctx.weakSelf()}
    , m_inlet{&inlet}
{
  if(ctx.retired)
    return;
  const auto it = ctx.setup.inlets.find(const_cast<Process::Inlet*>(&inlet));
  if(it == ctx.setup.inlets.end() || !it->second.first || !it->second.second
     || it->second.second->which() != ossia::value_port::which)
    return;
  m_node = it->second.first;
  m_port = it->second.second;

  std::vector<ossia::inlet_watch::source> sources(cables.size() + 2);
  for(std::size_t i = 0; i < cables.size(); i++)
    if(const auto e = ctx.setup.m_cables.find(cables[i]->id());
       e != ctx.setup.m_cables.end())
      sources[i].edge = e->second.get();
  sources[cables.size()].what = ossia::inlet_watch::address;
  sources[cables.size() + 1].what = ossia::inlet_watch::direct;

  m_watch = std::make_shared<ossia::inlet_watch>(std::move(sources));
  set(m_watch);
}

SourcesWatch::~SourcesWatch()
{
  if(m_watch)
    set({});
}

void SourcesWatch::set(std::shared_ptr<ossia::inlet_watch> watch)
{
  const auto ctx = m_context.lock();
  if(!ctx || ctx->retired)
    return;
  // The one it had goes with the command, freed off the audio thread
  ctx->executionQueue.enqueue([wn = m_node, port = m_port, old = m_watch,
                               watch = std::move(watch)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    const auto n = wn.lock();
    if(!n
       || !ossia::any_of_inlet(*n, [&](const ossia::inlet& p) { return &p == port; }))
      return;
    if(watch || port->watcher == old)
      port->watch(watch);
  });
}

bool SourcesWatch::valid() const noexcept
{
  if(!m_watch)
    return false;
  const auto ctx = m_context.lock();
  if(!ctx || ctx->retired)
    return false;
  const auto it = ctx->setup.inlets.find(const_cast<Process::Inlet*>(m_inlet));
  return it != ctx->setup.inlets.end() && it->second.second == m_port
         && it->second.first == m_node.lock();
}

bool SourcesWatch::read(ossia::inlet_watch::state& s) noexcept
{
  return m_watch && m_watch->read(s);
}
}
