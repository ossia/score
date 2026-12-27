#include <Audio/AudioTick.hpp>
#include <Gfx/GfxExecContext.hpp>

#include <ossia/dataflow/audio_port.hpp>
#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <limits>

namespace Gfx
{

GfxExecutionAction::~GfxExecutionAction()
{
  *alive = false;
}

GfxExecutionAction::GfxExecutionAction(GfxContext& w)
    : ui{&w}
{
  prev_edges.reserve(1024);
  edges_cache.reserve(1024);

  // Fixme: do the same for audio & geometry buffers
  for(int i = 0; i < 500; i++)
  {
    std::vector<score::gfx::gfx_input> mbuf;
    mbuf.reserve(128);
    ui->m_buffers.release(std::move(mbuf));
  }
}

struct clear_msg_visitor
{
  void operator()(const auto& whatever) { }
  void operator()(ossia::audio_vector& vec)
  {
    while(!vec.empty())
    {
      ossia::audio_buffer_pool::instance().release(std::move(vec.back()));
      vec.pop_back();
    }
  }
};
score::gfx::Message GfxExecutionAction::allocateMessage(int inputs)
{
  score::gfx::Message m{
      .node_id = {},
      .token = {},
      .input = ui->m_buffers.acquire(),
      .tick = ticks.load(std::memory_order_relaxed),
  };

  for(auto& in : m.input)
  {
    visit(clear_msg_visitor{}, in);
  }

  m.input.clear();
  m.input.reserve(inputs);
  return m;
}

void GfxExecutionAction::releaseMessage(score::gfx::Message&& m)
{
  if(m.input.capacity() > 0)
  {
    ui->m_buffers.release(std::move(m.input));
  }
}

void GfxExecutionAction::startTick(const ossia::audio_tick_state& st) { }

void GfxExecutionAction::setEdge(
    port_index source, port_index sink, Process::CableType t, int32_t order)
{
  incoming_edges.enqueue({source, sink, t, order});
}

namespace
{
// Sent with the connections, so that both change in the same tick.
constexpr int32_t kept_port = -1;
constexpr int32_t if_drawn = std::numeric_limits<int32_t>::min();
}

void GfxExecutionAction::setEdgeIfDrawn(port_index source, port_index sink)
{
  incoming_edges.enqueue({source, sink, Process::CableType::ImmediateGlutton, if_drawn});
}

void GfxExecutionAction::keepNode(int32_t node)
{
  incoming_edges.enqueue(
      {{node, kept_port}, {node, kept_port}, Process::CableType::ImmediateGlutton});
}

void GfxExecutionAction::endTick(const ossia::audio_tick_state& st)
{
  std::atomic_thread_fence(std::memory_order_seq_cst);

  edges_cache.clear();
  edges_cache.reserve(std::max(prev_edges.size(), incoming_edges.size_approx()));

  EdgeSpec e;
  bool conditional = false;
  while(incoming_edges.try_dequeue(e))
  {
    edges_cache.push_back(e);
    conditional |= e.order == if_drawn;
  }
  if(conditional)
  {
    const auto others = std::partition(
        edges_cache.begin(), edges_cache.end(),
        [](const EdgeSpec& edge) { return edge.order != if_drawn; });
    const auto first = std::remove_if(others, edges_cache.end(), [&](const auto& edge) {
      return std::none_of(edges_cache.begin(), others, [&](const auto& other) {
        return other.second.node == edge.first.node;
      });
    });
    edges_cache.erase(first, edges_cache.end());
    for(auto it = others; it != edges_cache.end(); ++it)
      it->order = 0;
  }
  if(edges_cache != prev_edges)
  {
    // The same edge twice keeps the lowest place it was given.
    std::sort(edges_cache.begin(), edges_cache.end(), [](const auto& a, const auto& b) {
      return a < b || (!(b < a) && a.order < b.order);
    });
    edges_cache.erase(
        std::unique(
            edges_cache.begin(), edges_cache.end(),
            [](const auto& a, const auto& b) { return !(a < b) && !(b < a); }),
        edges_cache.end());
    if(edges_cache != prev_edges)
    {
      auto& to = ui->m_connections.write_buffer();
      to.edges.clear();
      to.kept.clear();
      for(const auto& edge : edges_cache)
      {
        if(edge.second.port == kept_port)
          to.kept.push_back(edge.first.node);
        else
          to.edges.push_back(edge);
      }
      ui->m_connections.publish();

      static const bool trace = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
      if(trace)
        fprintf(stderr, "GFX-EDGES publish %zu\n", edges_cache.size());
      std::swap(edges_cache, prev_edges);
    }
  }
  if(Audio::execution_status.load(std::memory_order_relaxed)
     == ossia::transport_status::playing)
    ui->m_playedTick.store(
        ticks.load(std::memory_order_relaxed), std::memory_order_release);
  ticks.fetch_add(1, std::memory_order_release);
}
}
