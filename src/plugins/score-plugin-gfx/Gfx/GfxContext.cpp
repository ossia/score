#include <typeinfo>

#include <Gfx/GfxContext.hpp>
#include <Gfx/Graph/Graph.hpp>
#include <Gfx/Graph/HandOverNode.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/PreviewHubNode.hpp>
#include <Gfx/Graph/PreviewTap.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Settings/Model.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/Timers.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <Execution/Clock/ClockFactory.hpp>

#include <ossia/detail/flicks.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <tuple>
#include <ossia/detail/logger.hpp>
#include <ossia/detail/thread.hpp>

#include <QGuiApplication>
#include <QTimer>
#include <wobjectimpl.h>
namespace Gfx
{
namespace
{
struct RenderDepth
{
  int& depth;
  explicit RenderDepth(int& d) noexcept
      : depth{d}
  {
    ++depth;
  }
  ~RenderDepth() { --depth; }
  RenderDepth(const RenderDepth&) = delete;
  RenderDepth& operator=(const RenderDepth&) = delete;
};
}

GfxContext::GfxContext(const score::DocumentContext& ctx)
    : m_context{ctx}
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  edges.reserve(100);

  auto& settings = m_context.app.settings<Gfx::Settings::Model>();
  con(settings, &Gfx::Settings::Model::GraphicsApiChanged, this,
      &GfxContext::recompute_graph);
  con(settings, &Gfx::Settings::Model::SamplesChanged, this,
      &GfxContext::recompute_graph);
  con(settings, &Gfx::Settings::Model::RateChanged, this, &GfxContext::recompute_graph);
  con(settings, &Gfx::Settings::Model::VSyncChanged, this, &GfxContext::recompute_graph);
  con(settings, &Gfx::Settings::Model::BuffersChanged, this,
      &GfxContext::recompute_graph);
  con(settings, &Gfx::Settings::Model::GpuChanged, this, &GfxContext::recompute_graph);

  m_graph = new score::gfx::Graph;
  // Hand the session-wide AssetTable down to the Graph so every
  // RenderList it creates can participate in content-hash decode
  // dedup: one decode per asset per session, N uploads.
  m_graph->setAssetTable(&m_assets);

  double rate = m_context.app.settings<Gfx::Settings::Model>().getRate();
  rate = qBound(1.0, rate, 1000.);


  // Queued, both of these, and it matters. Both callbacks call updateGraph(),
  // updateGraph() can reach recomputeTimers(), and recomputeTimers() destroys
  // the timer pool -- including the very timer whose timerEvent() is on the
  // stack, since HighResolutionTimer emits timeout() synchronously from it and
  // the pool owns its timers by unique_ptr. A direct connection therefore
  // returns into freed memory. recomputeTimers() already reconnects the
  // no-vsync timer queued; these two were the ones left direct.
  {
    m_no_vsync_timer = m_timers.acquireTimer(this, rate);
    connect(
        m_no_vsync_timer, &score::HighResolutionTimer::timeout, this,
        &GfxContext::on_no_vsync_timer,
        Qt::ConnectionType(Qt::UniqueConnection | Qt::QueuedConnection));
  }

  // A safety timer necessary to handle graph updates in case we had vsync and lost it
  {
    m_watchdog_timer = m_timers.acquireTimer(this, 20.);
    connect(
        m_watchdog_timer, &score::HighResolutionTimer::timeout, this,
        &GfxContext::on_watchdog_timer,
        Qt::ConnectionType(Qt::UniqueConnection | Qt::QueuedConnection));
  }
}

GfxContext::~GfxContext()
{
  Execution::Clock::requestStepping(m_context.document, false);

#if defined(SCORE_THREADED_GFX)
  if(m_thread.isRunning())
    m_thread.exit(0);
  m_thread.wait();
#endif

  // Stop all timers before destroying the graph and nodes,
  // to prevent timer callbacks from accessing stale pointers.
  // Render clocks first: their dtors release the shared timers back to the
  // still-live m_timers pool before it is destroyed below.
  m_renderClocks.clear();
  m_vsyncClock.reset();
  m_no_vsync_timer = nullptr;
  m_watchdog_timer = nullptr;
  delete m_freewheel_timer;
  m_freewheel_timer = nullptr;
  std::destroy_at(&m_timers);
  std::construct_at(&m_timers);

  Command c = NodeCommand{};
  while(tick_commands.try_dequeue(c))
    if(auto cmd = ossia::get_if<NodeCommand>(&c); cmd && cmd->node)
      if(isDisownedPending(cmd->index))
        (void)cmd->node.release();

  delete m_graph;
}

bool GfxContext::isDisownedPending(int32_t index)
{
  std::lock_guard l{m_disownedLock};
  if(auto it = m_disownedPending.find(index); it != m_disownedPending.end())
  {
    m_disownedPending.erase(it);
    return true;
  }
  return false;
}

int32_t GfxContext::register_node(std::unique_ptr<score::gfx::Node> node)
{
  // OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  auto next = index++;
  if(next == score::gfx::invalid_node_index)
    next = index++;

  node->nodeId = next;
  tick_commands.enqueue(NodeCommand{NodeCommand::ADD_NODE, next, std::move(node)});

  return next;
}

int32_t GfxContext::register_preview_node(std::unique_ptr<score::gfx::OutputNode> node)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  auto next = index++;
  if(next == score::gfx::invalid_node_index)
    next = index++;

  node->nodeId = next;
  node->preview = true;
  tick_commands.enqueue(
      NodeCommand{NodeCommand::ADD_PREVIEW_NODE, next, std::move(node)});

  return next;
}

void GfxContext::unregister_node(int32_t idx)
{
  // FIXME! we need to move back to spsc queue for ensured ordering,
  // thus enforcing a thread for node commands
  // OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  if(idx != score::gfx::invalid_node_index)
    tick_commands.enqueue(NodeCommand{NodeCommand::REMOVE_NODE, idx, {}});
}

void GfxContext::destroyOutput(score::gfx::OutputNode* node)
{
  // Synchronous counterpart to the async REMOVE_NODE path: releases the
  // output's RenderList (while its QRhi is still alive), calls destroyOutput()
  // and drops the node from Graph::m_outputs. Safe to call at shutdown, when
  // rendering is stopped and the tick queue will never be drained again.
  if(m_graph && node)
  {
    // Unregister from the render clocks FIRST. A clock keeps raw OutputNode*
    // and its timer tick iterates them calling render(); leaving a node that
    // is about to be freed in that list is a use-after-free as soon as the
    // next queued tick fires — which it does, because tearing an output down
    // (closing a preview, removing a device) pumps the event loop. The async
    // REMOVE_NODE path already does this; this synchronous one must too.
    for(auto it = m_renderClocks.begin(); it != m_renderClocks.end();)
    {
      (*it)->removeOutput(node);
      if((*it)->empty())
        it = m_renderClocks.erase(it);
      else
        ++it;
    }

    m_graph->destroyOutputRenderList(*node);

    // Drop the edges too. Graph::removeNode only erases the node pointer from
    // m_nodes: it leaves m_edges holding Edges that point at this
    // output's Ports. The device is about to free the node and its Ports, so
    // ~Graph -> clearEdges() would then delete those Edges and, in ~Edge,
    // unlink them from the freed Ports. This is the same call the async
    // REMOVE_NODE path makes; it leaves m_nodes alone, which removeNode below
    // handles.
    m_graph->removeNodeAndEdges(node);

    // Also drop it from m_nodes: ~Graph's belt-and-braces loop does
    // dynamic_cast<OutputNode*>(n) over m_nodes, which would deref this freed
    // node's vtable once the device destroys it. removeNode is a pure pointer
    // erase, so it is safe with the (still-alive) node here.
    m_graph->removeNode(node);

    // A device-owned output (offscreen BackgroundNode) is double-owned: the
    // device keeps it in a unique_ptr AND register_node() stored another
    // unique_ptr in `nodes`. The device is about to free it, so RELEASE (do
    // not delete) our copy of the ownership and drop the map entry — otherwise
    // ~GfxContext's `nodes` map frees it a second time (double-free).
    if(auto it = nodes.find(node->nodeId); it != nodes.end())
    {
      (void)it->second.release();
      nodes.erase(it);
    }
    else if(node->nodeId != score::gfx::invalid_node_index)
    {
      std::lock_guard l{m_disownedLock};
      m_disownedPending.insert(node->nodeId);
    }
  }
}

void GfxContext::unregister_preview_node(int32_t idx)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  if(idx != score::gfx::invalid_node_index)
    tick_commands.enqueue(NodeCommand{NodeCommand::REMOVE_PREVIEW_NODE, idx, {}});
}

namespace
{
//! A preview is a thumbnail: at most max_preview_size, with the aspect asked
QSize boundedPreviewSize(QSize size) noexcept
{
  constexpr int m = GfxContext::max_preview_size;
  if(size.width() > m || size.height() > m)
    size = size.scaled(QSize{m, m}, Qt::KeepAspectRatio).expandedTo({1, 1});
  return size;
}
}

int32_t GfxContext::add_preview(
    port_index producer, QSize size, std::shared_ptr<QRhiReadbackResult> readback)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  size = boundedPreviewSize(size);
  const int32_t id = m_nextPreview++;
  Preview p;
  p.producer = producer;
  p.size = size;
  p.readback = readback;
  p.tap = std::make_shared<score::gfx::PreviewTap>();
  p.tap->readback = std::move(readback);
  m_previews.emplace(id, std::move(p));
  // Right away: with no output yet, nothing would tick to bring the preview's
  // own output up
  updatePreviews();
  return id;
}

void GfxContext::set_preview_producer(int32_t id, port_index producer)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  if(auto it = m_previews.find(id); it != m_previews.end() && it->second.producer != producer)
  {
    it->second.producer = producer;
    updatePreviews();
  }
}

void GfxContext::set_preview_size(int32_t id, QSize size)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  if(size.width() <= 0 || size.height() <= 0)
    return;
  size = boundedPreviewSize(size);
  if(auto it = m_previews.find(id); it != m_previews.end() && it->second.size != size)
  {
    auto& p = it->second;
    p.size = size;
    p.tap->size = size;
    if(p.hubInput >= 0 && m_previewHub)
      m_previewHub->setInputSize(p.hubInput, size);
    if(p.fallback)
      p.fallback->setSize(size);
  }
}

void GfxContext::remove_preview(int32_t id)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  auto it = m_previews.find(id);
  if(it == m_previews.end())
    return;
  auto& p = it->second;
  stopPreviewFallback(p);
  leavePreviewHub(p);
  if(auto n = nodes.find(p.tappedNode); n != nodes.end())
    std::erase(n->second->previewTaps, p.tap);
  m_previews.erase(it);
  releaseUnusedPreviewHub();
}

void GfxContext::releaseUnusedPreviewHub()
{
  // An output more takes the windows off their display's vsync: the hub only
  // exists while a preview needs it
  if(m_previewHub && !m_previewHub->anyInputUsed())
  {
    unregister_preview_node(m_previewHubId);
    m_previewHub = nullptr;
    m_previewHubId = -1;
  }
}

void GfxContext::want_preview_frame(int32_t id) const noexcept
{
  if(auto it = m_previews.find(id); it != m_previews.end())
    it->second.tap->wanted.store(true, std::memory_order_relaxed);
}

bool GfxContext::preview_is_on_hub(int32_t id) const noexcept
{
  auto it = m_previews.find(id);
  return it != m_previews.end() && it->second.hubInput >= 0 && it->second.tap->active;
}

bool GfxContext::plays(const score::gfx::Node& n) const noexcept
{
  // Those that end and start again right away do not blink
  constexpr uint64_t tolerance = 4;
  const auto played = m_playedTick.load(std::memory_order_acquire);
  return played == 0 || (n.ranAt > 0 && n.ranAt + tolerance > played);
}

bool GfxContext::preview_is_drawn(int32_t id) const noexcept
{
  const auto it = m_previews.find(id);
  if(it == m_previews.end())
    return false;
  const auto node = nodes.find(it->second.producer.node);
  return node != nodes.end() && plays(*node->second);
}

bool GfxContext::joinPreviewHub(Preview& p)
{
  if(!m_previewHub)
  {
    auto hub = std::make_unique<score::gfx::PreviewHubNode>();
    m_previewHub = hub.get();
    m_previewHubId = register_preview_node(std::move(hub));
    if(m_previewHubId == score::gfx::invalid_node_index)
    {
      m_previewHub = nullptr;
      return false;
    }
  }
  if(p.hubInput < 0)
  {
    p.hubInput = m_previewHub->acquireInput();
    if(p.hubInput < 0)
      return false;
    m_previewHub->setInputSize(p.hubInput, p.size);
  }
  if(p.hubProducer != p.producer)
  {
    if(p.hubProducer.node != score::gfx::invalid_node_index)
      disconnect_preview_node(EdgeSpec{p.hubProducer, {m_previewHubId, p.hubInput}});
    p.hubProducer = p.producer;
    connect_preview_node(EdgeSpec{p.producer, {m_previewHubId, p.hubInput}});
  }
  return true;
}

void GfxContext::leavePreviewHub(Preview& p)
{
  if(p.hubInput < 0 || !m_previewHub)
  {
    p.hubInput = -1;
    p.hubProducer = {-1, -1};
    return;
  }
  if(p.hubProducer.node != score::gfx::invalid_node_index)
    disconnect_preview_node(EdgeSpec{p.hubProducer, {m_previewHubId, p.hubInput}});
  m_previewHub->releaseInput(p.hubInput);
  p.hubInput = -1;
  p.hubProducer = {-1, -1};
}

bool GfxContext::preview_is_tapped(int32_t id) const noexcept
{
  auto it = m_previews.find(id);
  return it != m_previews.end() && it->second.tap->active && it->second.hubInput < 0;
}

void GfxContext::startPreviewFallback(Preview& p)
{
  if(!p.fallback)
  {
    // Previews come and go with the selection: share the process-wide device
    // instead of creating one each time
    auto node = std::make_unique<score::gfx::BackgroundNode>(
        score::gfx::SharedDeviceMode::Cached);
    node->setSingleSample(true);
    node->shared_readback = p.readback;
    if(p.size.width() > 0 && p.size.height() > 0)
      node->setSize(p.size);
    p.fallback = node.get();
    // The preview path brings this output up on its own, without rebuilding
    // the render lists of the other outputs
    p.fallbackId = register_preview_node(std::move(node));
    if(p.fallbackId == score::gfx::invalid_node_index)
    {
      p.fallback = nullptr;
      return;
    }
  }
  if(p.fallbackProducer != p.producer)
  {
    if(p.fallbackProducer.node != score::gfx::invalid_node_index)
      disconnect_preview_node(EdgeSpec{p.fallbackProducer, {p.fallbackId, 0}});
    p.fallbackProducer = p.producer;
    if(p.producer.node != score::gfx::invalid_node_index)
      connect_preview_node(EdgeSpec{p.producer, {p.fallbackId, 0}});
  }
}

void GfxContext::stopPreviewFallback(Preview& p)
{
  if(!p.fallback)
    return;
  if(p.fallbackProducer.node != score::gfx::invalid_node_index)
    disconnect_preview_node(EdgeSpec{p.fallbackProducer, {p.fallbackId, 0}});
  unregister_preview_node(p.fallbackId);
  p.fallback = nullptr;
  p.fallbackId = -1;
  p.fallbackProducer = {-1, -1};
}

void GfxContext::updatePreviews()
{
  static const bool trace = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
  for(auto& [id, p] : m_previews)
  {
    const int before = p.fallback ? 3 : p.hubInput >= 0 ? 2 : p.tap->active ? 1 : 0;
    score::gfx::Node* node{};
    if(auto n = nodes.find(p.producer.node); n != nodes.end())
      node = n->second.get();

    // The tap stays on the producer whether it reads or not: the list that
    // renders it says whether it could
    if(p.tappedNode != p.producer.node || p.tap->port != p.producer.port)
    {
      if(auto n = nodes.find(p.tappedNode); n != nodes.end())
        std::erase(n->second->previewTaps, p.tap);
      p.tappedNode = -1;
      if(node)
      {
        node->previewTaps.push_back(p.tap);
        p.tappedNode = p.producer.node;
      }
      // Another producer: the hub may read this one
      p.tap->readable = true;
      p.hubUnreadable = false;
    }
    p.tap->port = p.producer.port;
    p.tap->size = p.size;

    if(!node || p.producer.port < 0)
    {
      p.tap->active = false;
      leavePreviewHub(p);
      stopPreviewFallback(p);
      continue;
    }

    // An output of the patch that renders the producer, can read the port and
    // keeps rendering: the same list RenderList::renderPreviewTaps reads from
    const auto* host = score::gfx::RenderList::previewHost(*node, p.producer.port);
    const bool tapped = host && !host->output.preview;
    bool renderedLive = tapped;
    if(!renderedLive)
      for(const auto& [rl, rn] : node->renderedNodes)
        if(rl && !rl->output.preview && rl->rendersLive())
        {
          renderedLive = true;
          break;
        }

    // The hub rendered it and could not read it
    if(p.hubInput >= 0 && !p.tap->readable && host && host->output.previewHub)
      p.hubUnreadable = true;

    if(tapped)
    {
      // Read back where the patch renders it
      p.tap->active = true;
      leavePreviewHub(p);
      stopPreviewFallback(p);
    }
    else if(!renderedLive && !p.hubUnreadable && joinPreviewHub(p))
    {
      // Rendered for the previews, read back there
      p.tap->active = true;
      stopPreviewFallback(p);
    }
    else
    {
      // The patch renders it into nothing a preview can read, the hub cannot
      // read it either, or the hub is full: an output of its own
      p.tap->active = false;
      leavePreviewHub(p);
      startPreviewFallback(p);
    }

    if(trace)
    {
      const int after = p.fallback ? 3 : p.hubInput >= 0 ? 2 : p.tap->active ? 1 : 0;
      if(after != before)
        fprintf(
            stderr, "GFX-PREVIEW %d producer=%d:%d %s\n", id, p.producer.node,
            p.producer.port,
            after == 1   ? "tap in the patch"
            : after == 2 ? "hub"
            : after == 3 ? "own output"
                         : "idle");
    }
  }
  releaseUnusedPreviewHub();
}

void GfxContext::connect_preview_node(EdgeSpec e)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  tick_commands.enqueue(EdgeCommand{EdgeCommand::CONNECT_PREVIEW_NODE, e});
}

void GfxContext::disconnect_preview_node(EdgeSpec e)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  tick_commands.enqueue(EdgeCommand{EdgeCommand::DISCONNECT_PREVIEW_NODE, e});
}

void GfxContext::add_edge(EdgeSpec edge)
{
  static const bool trace = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
  auto source_node_it = this->nodes.find(edge.first.node);
  if(source_node_it == this->nodes.end())
  {
    if(trace) fprintf(stderr, "GFX-ADDEDGE drop: no source node %d\n", edge.first.node);
    return;
  }
  auto sink_node_it = this->nodes.find(edge.second.node);
  if(sink_node_it == this->nodes.end())
  {
    if(trace) fprintf(stderr, "GFX-ADDEDGE drop: no sink node %d\n", edge.second.node);
    return;
  }
  if(!source_node_it->second || !sink_node_it->second)
  {
    if(trace) fprintf(stderr, "GFX-ADDEDGE drop: null node %d->%d\n", edge.first.node, edge.second.node);
    return;
  }

  auto& source_ports = source_node_it->second->output;
  auto& sink_ports = sink_node_it->second->input;
  if(trace) fprintf(stderr, "GFX-ADDEDGE ok %d:%d -> %d:%d\n", edge.first.node, edge.first.port, edge.second.node, edge.second.port);

  // Silently drop malformed edges. A live-coded or half-wired patch can
  // produce an edge whose declared port index doesn't exist on either side
  // (e.g. a shader that parses to zero input ports but the script still
  // issued a `connect(..., 0, consumer, 0)`). Aborting the whole renderer
  // on a script-level wiring mistake is not an option — drop the edge and
  // keep rendering.
  if(edge.first.port >= source_ports.size()
     || edge.second.port >= sink_ports.size())
    return;

  m_graph->addEdge(source_ports[edge.first.port], sink_ports[edge.second.port],
                   edge.type, edge.order);
}

void GfxContext::remove_edge(EdgeSpec edge)
{
  auto source_node_it = this->nodes.find(edge.first.node);
  if(source_node_it == this->nodes.end())
    return;
  auto sink_node_it = this->nodes.find(edge.second.node);
  if(sink_node_it == this->nodes.end())
    return;
  if(!source_node_it->second || !sink_node_it->second)
    return;

  auto& source_ports = source_node_it->second->output;
  auto& sink_ports = sink_node_it->second->input;
  if(edge.first.port >= source_ports.size()
     || edge.second.port >= sink_ports.size())
    return;

  // Release the per-edge passes / input RTs keyed on the Edge* before it is
  // freed: this path (preview disconnect) does not go through
  // incrementalEdgeUpdate, which does its own onEdgeRemoved.
  auto* src = source_ports[edge.first.port];
  auto* snk = sink_ports[edge.second.port];
  if(auto* e = m_graph->findEdge(src, snk))
    m_graph->onEdgeRemoved(*e);
  m_graph->removeEdge(src, snk);
}

port_index GfxContext::topmost(std::span<const port_index> producers)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Ui);
  const auto clipOpacity = [this](int32_t node) -> std::optional<float> {
    const auto it = nodes.find(node);
    const auto n = it != nodes.end()
                       ? dynamic_cast<const score::gfx::HandOverNode*>(it->second.get())
                       : nullptr;
    return n ? n->clipOpacity() : std::nullopt;
  };

  std::lock_guard l{edges_lock};
  // A clip that fades is drawn by its opacity, and a track in a clip by both
  ossia::small_vector<port_index, 8> drawn(producers.begin(), producers.end());
  ossia::small_vector<port_index, 8> hidden;
  ossia::small_vector<std::size_t, 8> places(producers.size());
  std::iota(places.begin(), places.end(), 0);
  ossia::small_vector<port_index, 8> faded;
  for(std::size_t i = 0; i < drawn.size(); i++)
    for(const auto& e : edges)
      if(e.first == drawn[i] && e.second.port == 0)
        if(const auto opacity = clipOpacity(e.second.node))
        {
          const port_index out{e.second.node, 0};
          faded.push_back(drawn[i]);
          if(!ossia::contains(drawn, out))
          {
            drawn.push_back(out);
            places.push_back(places[i]);
          }
          if(!(*opacity > 0.f) && !ossia::contains(hidden, out))
            hidden.push_back(out);
        }

  const EdgeSpec* top{};
  bool topSeen = false;
  for(const auto& e : edges)
  {
    if(!ossia::contains(drawn, e.first) || clipOpacity(e.second.node))
      continue;
    const bool seen = !ossia::contains(hidden, e.first);
    if(!top || std::pair{seen, e.order} > std::pair{topSeen, top->order})
    {
      top = &e;
      topSeen = seen;
    }
  }
  if(top)
    return top->first;

  std::optional<std::size_t> best;
  std::tuple<bool, bool, std::size_t> highest;
  for(std::size_t i = 0; i < drawn.size(); i++)
  {
    if(ossia::contains(faded, drawn[i]))
      continue;
    const auto it = nodes.find(drawn[i].node);
    if(it == nodes.end())
      continue;
    const std::tuple place{
        plays(*it->second), !ossia::contains(hidden, drawn[i]), places[i]};
    if(!best || place > highest)
    {
      best = i;
      highest = place;
    }
  }
  // Nothing was brought up yet: whoever shows it does that
  return best ? drawn[*best] : producers.empty() ? port_index{-1, -1} : producers.back();
}

void GfxContext::recompute_edges()
{
  m_graph->clearEdges();

  // Snapshot under lock: writer in updateGraph reassigns `edges` under
  // edges_lock on the render-driving thread, while this can be invoked from
  // settings-change signals on the UI thread. Iterating the live container
  // would race with that reassignment.
  ossia::flat_set<EdgeSpec> edges_snapshot;
  ossia::flat_set<EdgeSpec> preview_snapshot;
  {
    std::lock_guard l{edges_lock};
    edges_snapshot = edges;
    preview_snapshot = preview_edges;
  }

  for(auto edge : edges_snapshot)
  {
    add_edge(edge);
  }
  for(auto edge : preview_snapshot)
  {
    add_edge(edge);
  }
}

void GfxContext::recomputeTimers()
{
  // Tear down the render clocks BEFORE nuking the timer pool, so their dtors
  // release the shared timers back to a still-live m_timers.
  m_renderClocks.clear();
  m_vsyncClock.reset();

  // Clear previous timers
  std::destroy_at(&m_timers);
  std::construct_at(&m_timers);
  {
    m_watchdog_timer = m_timers.acquireTimer(this, 20.);
    // Queued for the same reason as the constructor's: on_watchdog_timer calls
    // updateGraph(), which can reach back into here and destroy this timer.
    connect(
        m_watchdog_timer, &score::HighResolutionTimer::timeout, this,
        &GfxContext::on_watchdog_timer,
        Qt::ConnectionType(Qt::UniqueConnection | Qt::QueuedConnection));
  }
  m_no_vsync_timer = nullptr;
  delete m_freewheel_timer;
  m_freewheel_timer = nullptr;

  for(auto& output : m_graph->outputs())
  {
    output->setVSyncCallback({});
  }

  auto& settings = m_context.app.settings<Gfx::Settings::Model>();
  const double settings_rate = settings.getRate();
  const auto api = settings.graphicsApiEnum();

  // Recreate new timers
  // The vsync render loop drives itself through QWindow::requestUpdate(). On
  // Wayland requestUpdate() is frame-callback gated and does not self-heal: a
  // render() cycle that early-returns without committing a buffer breaks the
  // frame-callback chain and the loop stalls for good, leaving the window frozen
  // on its startup black clear. The render itself is fine there -- an offscreen
  // readback of the same frame returns correct pixels. The timer-driven path
  // below re-drives render() unconditionally (commit-independent) and presents
  // correctly; the compositor supplies pacing on Wayland regardless. xcb, eglfs
  // and the embedded backends keep the swap-chain vsync loop unchanged.
  const bool waylandThrottled
      = QGuiApplication::platformName().contains(QLatin1String("wayland"));
  const bool vsync
      = settings.getVSync() && m_graph->canDoVSync() && !waylandThrottled;

  // Update and render
  // This starts the timer for updating the graph, that is, reading the new parameters.
  if(vsync)
  {
    // Only one thread / renderer, best case, we use it for updating the graph, reading the commands etc.
#if defined(SCORE_THREADED_GFX)
    if(api == Vulkan)
    {
      //:startTimer(rate, Qt::PreciseTimer);
      moveToThread(&m_thread);
      m_thread.start();
    }
#endif
    SCORE_ASSERT(m_graph->outputs().size() == 1);
    SCORE_ASSERT(m_graph->outputs()[0]);
    // Clock #1: the display swap-chain vsync callback (push). Wrapping it in a
    // DisplayVSyncClock is behaviour-identical to calling setVSyncCallback here.
    m_vsyncClock
        = std::make_unique<score::gfx::DisplayVSyncClock>(*m_graph->outputs().front());
    m_vsyncClock->start([this] {
      if(renderInProgress())
        return;
      const RenderDepth scope{m_renderDepth};
      updateGraph();
    });
  }
  else
  {
    // Multiple renderers, so we have one timer at the highest fps for updating the graph before anything gets rendered.

    // rate in fps
    double rate = settings_rate;

    for(auto& output : m_graph->outputs())
    {
      auto conf = output->configuration();
      if(conf.manualRenderingRate)
      {
        rate = std::max(1000. / *conf.manualRenderingRate, rate);
      }
    }

    // Rate 0 with vsync off: free-wheel. A zero-interval timer fires once per
    // event-loop pass, so update + render run back-to-back, bounded only by
    // the GPU — not by timer granularity (the wall timers cap at 1000 Hz).
    if(rate <= 0.)
    {
      m_freewheel_timer = new QTimer{this};
      m_freewheel_timer->setTimerType(Qt::PreciseTimer);
      m_freewheel_timer->setInterval(0);
      connect(m_freewheel_timer, &QTimer::timeout, this, [this] {
        if(refuseNestedRender("free-wheel tick"))
          return;
        const RenderDepth scope{m_renderDepth};
        updateGraph();
        for(auto* output : m_graph->outputs())
          if(output && !output->configuration().hostDriven && output->canRender())
            output->render();
      });
      m_freewheel_timer->start();
      return;
    }

    rate = qBound(1.0, rate, 1000.);

    m_no_vsync_timer = m_timers.acquireTimer(this, rate);
    connect(m_no_vsync_timer, &score::HighResolutionTimer::timeout, this, &GfxContext::on_no_vsync_timer, Qt::ConnectionType(Qt::UniqueConnection|Qt::QueuedConnection));


    // Clock #2 (the default): the shared wall-timer at manualRenderingRate.
    // Outputs at the same rate coalesce onto one TimerClock / one shared
    // timer, which then fans out to each of its outputs.
    for(auto& output : m_graph->outputs())
    {
      auto conf = output->configuration();
      if(conf.manualRenderingRate)
      {
        const double freq = 1000. / *conf.manualRenderingRate;

        score::gfx::TimerClock* clock{};
        for(auto& c : m_renderClocks)
        {
          if(c->frequency() == freq)
          {
            clock = c.get();
            break;
          }
        }

        if(!clock)
        {
          auto owned = std::make_unique<score::gfx::TimerClock>(m_timers, this, freq);
          clock = owned.get();
          m_renderClocks.push_back(std::move(owned));
          clock->start([this, clock] {
            if(refuseNestedRender("render clock tick"))
              return;
            const RenderDepth scope{m_renderDepth};
            for(auto* out : clock->outputs())
              if(out && out->canRender())
                out->render();
          });
        }

        clock->addOutput(output);
      }
    }
  }
}

void GfxContext::recomputeGraphTopology()
{
  recompute_edges();

  auto& settings = m_context.app.settings<Gfx::Settings::Model>();
  const auto api = settings.graphicsApiEnum();

  m_graph->createAllRenderLists(api);
}

void GfxContext::recompute_graph()
{
  // Topology first: refreshes m_graph->outputs() which recomputeTimers reads.
  recomputeGraphTopology();
  recomputeTimers();
}

void GfxContext::add_preview_output(score::gfx::OutputNode& node)
{
  auto& settings = m_context.app.settings<Gfx::Settings::Model>();
  auto api = settings.graphicsApiEnum();

  m_graph->createSingleRenderList(node, api);

  // Then the clocks, but ONLY for a preview that expects to be driven from
  // here. The old preview widget rendered its own node off its own 16ms timer
  // -- hence "render is done in the widget" -- and the QML texture source
  // still does; those declare no manualRenderingRate and must be left exactly
  // as they were, because recomputeTimers rebuilds the whole timer pool and
  // would, as a side effect, drop a lone window off its vsync clock the moment
  // a second output appeared.
  //
  // The inspector's texture-port preview is the other kind: a BackgroundNode
  // that declares a rate and needs its TimerClock to be rendered at all. It
  // used to obtain one by registering through the generic node path, which
  // rebuilt every render list to get there and blinked whatever was already on
  // screen. recomputeTimers touches no render list, so it gets its clock and
  // the outputs already running keep theirs.
  if(node.configuration().manualRenderingRate)
    recomputeTimers();
}

std::span<score::gfx::OutputNode* const> GfxContext::outputs() const noexcept
{
  if(!m_graph)
    return {};
  return m_graph->outputs();
}

void GfxContext::recompute_connections()
{
  recompute_graph();
}

void GfxContext::forgetDeferredEdge(const EdgeSpec& spec) noexcept
{
  if(m_deferredEdges.empty())
    return;
  auto it = std::find_if(
      m_deferredEdges.begin(), m_deferredEdges.end(),
      [&](const auto& e) { return e.first == spec; });
  if(it != m_deferredEdges.end())
    m_deferredEdges.erase(it);
}

void GfxContext::incrementalEdgeUpdate(
    const ossia::flat_set<EdgeSpec>& old_edges,
    const ossia::flat_set<EdgeSpec>& cur_edges)
{
  // Compute diff
  std::vector<EdgeSpec> removed;
  std::vector<EdgeSpec> added;

  std::set_difference(
      old_edges.begin(), old_edges.end(),
      cur_edges.begin(), cur_edges.end(),
      std::back_inserter(removed));

  std::set_difference(
      cur_edges.begin(), cur_edges.end(),
      old_edges.begin(), old_edges.end(),
      std::back_inserter(added));

  // Pre-compute the set of sink ports that will be fed by an incoming edge
  // in this same batch. Handing that set to onEdgeRemoved prevents the
  // "remove A→B, add F→B" sequence from destroying B's input RT in the
  // gap between the two -- pure churn when both feeds share a sink port
  // (classic filter insertion). Reconcile reallocates RTs only when the
  // slot is empty, so preserving the existing RT lets the new pass slot
  // straight into place; Graph.cpp's createPassForEdgeIfMissing treats a
  // present RT as valid regardless of the edge that produced it.
  ossia::hash_set<const score::gfx::Port*> preserveSinks;
  preserveSinks.reserve(added.size());
  for(auto& spec : added)
  {
    auto sink_it = nodes.find(spec.second.node);
    if(sink_it == nodes.end())
      continue;
    // EdgeSpecs are script-supplied: guard against null nodes and
    // out-of-range port indices before indexing, exactly as
    // add_edge/remove_edge do. An OOB std::vector access is UB, not a
    // catchable exception, so the try/catch around the caller cannot
    // save us here.
    if(!sink_it->second)
      continue;
    auto& sink_ports = sink_it->second->input;
    if(spec.second.port >= sink_ports.size())
      continue;
    preserveSinks.insert(sink_ports[spec.second.port]);
  }
  for(int32_t id : m_keptNodes)
    if(auto it = nodes.find(id); it != nodes.end() && it->second)
      preserveSinks.insert(it->second->input.begin(), it->second->input.end());

  // Process removals first (while edge objects still exist).
  for(auto& spec : removed)
  {
    forgetDeferredEdge(spec);
    auto source_it = nodes.find(spec.first.node);
    auto sink_it = nodes.find(spec.second.node);
    if(source_it == nodes.end() || sink_it == nodes.end())
      continue;
    if(!source_it->second || !sink_it->second)
      continue;

    auto& source_ports = source_it->second->output;
    auto& sink_ports = sink_it->second->input;
    if(spec.first.port >= source_ports.size()
       || spec.second.port >= sink_ports.size())
      continue;

    auto* source_port = source_ports[spec.first.port];
    auto* sink_port = sink_ports[spec.second.port];

    // Find the actual Edge object
    score::gfx::Edge* edge = nullptr;
    for(auto* e : source_port->edges)
    {
      if(e->sink == sink_port)
      {
        edge = e;
        break;
      }
    }

    if(edge)
    {
      // Notify graph BEFORE destroying the edge
      m_graph->onEdgeRemoved(*edge, &preserveSinks);
      m_graph->removeEdge(source_port, sink_port);
    }
  }

  // Edges whose endpoint node is not present YET must NOT be treated as
  // applied: updateGraph already committed cur_edges to the authoritative
  // `edges` baseline, so unless we roll them back the next diff sees
  // old_edges == cur_edges for them and never re-emits them. We drop them
  // from the baseline and raise m_retryEdges so the next tick re-emits
  // and wires them.
  std::vector<EdgeSpec> deferred;
  for(auto& spec : added)
  {
    auto source_it = nodes.find(spec.first.node);
    auto sink_it = nodes.find(spec.second.node);
    if(source_it == nodes.end() || sink_it == nodes.end())
    {
      deferred.push_back(spec);
      continue;
    }
    if(!source_it->second || !sink_it->second)
    {
      deferred.push_back(spec);
      continue;
    }

    auto& source_ports = source_it->second->output;
    auto& sink_ports = sink_it->second->input;
    if(spec.first.port >= source_ports.size()
       || spec.second.port >= sink_ports.size())
    {
      // Ports don't grow after registration, so this spec can never apply —
      // not deferred, but not silent either: it means the producer published
      // a bad port index.
      //
      // Name the nodes and their port counts: bare indices such as
      // "8:0 -> 3:0" say an edge was dropped without saying which node lacks
      // the port or what either of them is.
      fprintf(
          stderr,
          "gfx: dropping edge with out-of-range port: %d:%d -> %d:%d "
          "(%s has %zu output(s), %s has %zu input(s))\n",
          spec.first.node, spec.first.port, spec.second.node, spec.second.port,
          typeid(*source_it->second).name(), source_ports.size(),
          typeid(*sink_it->second).name(), sink_ports.size());
      continue;
    }

    auto* source_port = source_ports[spec.first.port];
    auto* sink_port = sink_ports[spec.second.port];

    m_graph->addEdge(source_port, sink_port, spec.type, spec.order);
    forgetDeferredEdge(spec);
  }

  // The edges that stay but were moved among those of their sink
  for(auto& spec : cur_edges)
  {
    auto old = old_edges.find(spec);
    if(old == old_edges.end() || old->order == spec.order)
      continue;
    auto source_it = nodes.find(spec.first.node);
    auto sink_it = nodes.find(spec.second.node);
    if(source_it == nodes.end() || sink_it == nodes.end() || !source_it->second
       || !sink_it->second)
      continue;
    auto& source_ports = source_it->second->output;
    auto& sink_ports = sink_it->second->input;
    if(spec.first.port >= source_ports.size() || spec.second.port >= sink_ports.size())
      continue;
    if(auto e = m_graph->findEdge(
           source_ports[spec.first.port], sink_ports[spec.second.port]))
    {
      e->setOrder(spec.order);
      for(auto& [list, renderer] : sink_it->second->renderedNodes)
        if(renderer)
          renderer->inputsReordered();
    }
  }

  if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
    fprintf(
        stderr, "GFX-EDGES applied added=%zu deferred=%zu\n", added.size(),
        deferred.size());
  std::erase_if(m_deferredEdges, [&](const auto& e) {
    return !cur_edges.contains(e.first);
  });

  std::vector<EdgeSpec> abandoned;
  if(!deferred.empty())
  {
    std::lock_guard l{edges_lock};
    for(const auto& spec : deferred)
    {
      auto it = std::find_if(
          m_deferredEdges.begin(), m_deferredEdges.end(),
          [&](const auto& e) { return e.first == spec; });
      if(it == m_deferredEdges.end())
        it = m_deferredEdges.emplace(m_deferredEdges.end(), spec, 0);

      if(++it->second < 8)
      {
        edges.erase(spec);
      }
      else
      {
        m_deferredEdges.erase(it);
        abandoned.push_back(spec);
      }
    }
    // Force updateGraph to re-enter the edge-diff path next tick even if the
    // producer publishes nothing new; old_edges will then lack the
    // deferred edges so set_difference re-emits them once their node exists.
    // An abandoned edge stays in the baseline, so it is not re-emitted.
    if(abandoned.size() < deferred.size())
      m_retryEdges = true;
  }
  if(!abandoned.empty())
  {
    QString list;
    for(const auto& spec : abandoned)
    {
      if(!list.isEmpty())
        list += ", ";
      list += QStringLiteral("%1:%2 -> %3:%4")
                  .arg(spec.first.node)
                  .arg(spec.first.port)
                  .arg(spec.second.node)
                  .arg(spec.second.port);
    }
    qWarning().noquote() << "gfx: dropping" << abandoned.size()
                         << "edge(s) whose node is still not registered after 8 "
                            "ticks:"
                         << list;
  }

  // Reconcile: ensure all reachable nodes have renderers and passes.
  // This handles NEW nodes (creates renderers + passes for all their edges).
  if(!added.empty() || !removed.empty())
    m_graph->reconcileAllRenderLists();

  // Create missing passes and update samplers for ALL edges in the graph,
  // not just the newly-added ones. When a node becomes reachable through a
  // new edge (e.g. filter→Grid makes filter reachable), pre-existing edges
  // TO that node (e.g. A→filter) also need passes created. Checking only
  // the diff misses these.
  m_graph->createAllMissingPasses();
  m_graph->updateAllSinkSamplers();
}

void GfxContext::update_inputs()
{
  // Controls are edge-triggered upstream: the exec node clears its `changed`
  // flag when it builds the message, so a message dropped here is never sent
  // again for the whole play — e.g. an Images list that never shows. A
  // message can arrive before its node's ADD_NODE command has been processed
  // (threaded config, or any off-UI-thread register_node), so retry unknown
  // ids for a few ticks instead of dropping them.
  if(!m_deferredMessages.empty())
  {
    auto pending = std::move(m_deferredMessages);
    m_deferredMessages.clear();
    for(auto& [m, tries] : pending)
    {
      if(auto it = nodes.find(m.node_id); it != nodes.end())
      {
        it->second->process(std::move(m));
        if(m.input.capacity() > 0)
          m_buffers.release(std::move(m).input);
      }
      else if(tries < 8)
      {
        m_deferredMessages.emplace_back(std::move(m), tries + 1);
      }
      else
      {
        // Normal on stop: messages in flight for a node just removed.
        if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
          fprintf(stderr, "GFX-MSG dropped for unregistered node %d\n", m.node_id);
        if(m.input.capacity() > 0)
          m_buffers.release(std::move(m).input);
      }
    }
  }

  // The queue is FIFO for each sending thread only, and a parallel execution
  // runs a node on any of its threads: a node's message of one tick can come
  // out after the one of the next tick, and would undo it. Every message of
  // a tick is in the queue before the next tick starts, so ordering what one
  // drain takes is enough.
  const auto played = m_playedTick.load(std::memory_order_acquire);
  {
    score::gfx::Message m;
    while(tick_messages.try_dequeue(m))
      m_drainedMessages.push_back(std::move(m));
  }
  constexpr auto by_tick
      = [](const score::gfx::Message& a, const score::gfx::Message& b) noexcept {
    return a.tick < b.tick;
  };
  if(!std::is_sorted(m_drainedMessages.begin(), m_drainedMessages.end(), by_tick))
    std::stable_sort(m_drainedMessages.begin(), m_drainedMessages.end(), by_tick);

  for(int32_t id : m_keptNodes)
    if(auto it = nodes.find(id); it != nodes.end())
      it->second->ranAt = played + 1;

  for(auto& msg : m_drainedMessages)
  {
    if(auto it = nodes.find(msg.node_id); it != nodes.end())
    {
      auto& node = it->second;
      node->ranAt = std::max(node->ranAt, uint64_t(msg.tick) + 1);
      node->process(std::move(msg));
    }
    else
    {
      m_deferredMessages.emplace_back(std::move(msg), 0);
      continue;
    }

    if(msg.input.capacity() > 0)
      m_buffers.release(std::move(msg).input);
  }
  m_drainedMessages.clear();

  for(auto& n : nodes)
  {
    n.second->update();
  }
}

void GfxContext::remove_node(
    std::vector<std::unique_ptr<score::gfx::Node>>& nursery, int32_t index)
{
  // Remove all edges involving that node. recompute_edges snapshots
  // `edges` under edges_lock, so take it here too while mutating.
  {
    std::lock_guard l{edges_lock};
    for(auto it = this->edges.begin(); it != this->edges.end();)
    {
      if(it->first.node == index || it->second.node == index)
        it = this->edges.erase(it);
      else
        ++it;
    }
  }

  if(auto node_it = nodes.find(index); node_it != nodes.end())
  {
    auto node = node_it->second.get();

    // Remove the node from the render clocks if it's in there. An emptied
    // TimerClock is dropped; its dtor releases the shared timer back to the
    // pool (same as the old releaseTimer path).
    for(auto it = m_renderClocks.begin(); it != m_renderClocks.end();)
    {
      (*it)->removeOutput((score::gfx::OutputNode*)node);

      if((*it)->empty())
        it = m_renderClocks.erase(it);
      else
        ++it;
    }

    // An output holds resources outside the graph (a port, a sender name, a
    // pipeline) until destroyOutput(); the node itself only goes with the
    // nursery, later. A replacement created in the same tick needs them free.
    // REMOVE_PREVIEW_NODE has already done this and dropped it from outputs().
    if(auto out = dynamic_cast<score::gfx::OutputNode*>(node);
       out && ossia::contains(m_graph->outputs(), out))
      m_graph->destroyOutputRenderList(*out);

    m_graph->removeNode(node);

    // Needed because when removing edges in recompute_graph,
    // they remove themselves from the nodes / ports in their dtor
    // thus if the items are deleted before that, it would crash
    nursery.push_back(std::move(node_it->second));

    nodes.erase(node_it);
  }
}

void GfxContext::run_commands()
{
  std::vector<std::unique_ptr<score::gfx::Node>> nursery;

  bool recompute = false;
  bool preview_edges_changed = false;
  std::vector<score::gfx::Node*> add_output;
  Command c = NodeCommand{};
  while(tick_commands.try_dequeue(c))
  {
    if(auto cnode = ossia::get_if<NodeCommand>(&c))
    {
      auto& cmd = *cnode;
      switch(cmd.cmd)
      {
        case NodeCommand::ADD_PREVIEW_NODE: {
          if(isDisownedPending(cmd.index))
          {
            (void)cmd.node.release();
            break;
          }
          m_graph->addNode(cmd.node.get());
          add_output.push_back(cmd.node.get());
          nodes[cmd.index] = {std::move(cmd.node)};
          break;
        }
        case NodeCommand::ADD_NODE: {
          if(isDisownedPending(cmd.index))
          {
            (void)cmd.node.release();
            break;
          }
          m_graph->addNode(cmd.node.get());
          nodes[cmd.index] = {std::move(cmd.node)};
          // Only output nodes require a full rebuild (new window/timer).
          // Non-output nodes just wait for edges — the incremental
          // reconciliation path creates their renderers when connected.
          if(dynamic_cast<score::gfx::OutputNode*>(nodes[cmd.index].get()))
            recompute = true;
          break;
        }
        case NodeCommand::REMOVE_PREVIEW_NODE: {
          // find, not at(): the inspector's preview widget outlives its
          // GfxContext on a queued DeferredDelete (see RhiPreviewWidget's
          // liveNode()), so a removal can arrive for a node some other
          // teardown path has already taken out. That is a no-op, not a
          // std::out_of_range in the middle of a tick.
          auto node_it = nodes.find(cmd.index);
          if(node_it == nodes.end())
            break;
          auto n = dynamic_cast<score::gfx::OutputNode*>(node_it->second.get());
          if(!n)
            break;
          {
            // recompute_edges snapshots preview_edges under edges_lock,
            // so guard reads/mutations of it here too. remove_edge only
            // touches m_graph, so keep it outside the lock.
            EdgeSpec to_remove;
            bool found = false;
            {
              std::lock_guard l{edges_lock};
              auto it = ossia::find_if(this->preview_edges, [idx = cmd.index](EdgeSpec e) {
                return e.second.node == idx;
              });
              if(it != this->preview_edges.end())
              {
                to_remove = *it;
                found = true;
              }
            }
            if(found)
            {
              this->remove_edge(to_remove);
              std::lock_guard l{edges_lock};
              this->preview_edges.erase(to_remove);
            }
          }
          // Whether this output was on a clock decides if the pool has to be
          // rebuilt once it is gone: a rate-driven preview leaving restores
          // the single-output case, and with it the vsync clock the window
          // gave up when the preview arrived. Read it before remove_node,
          // which destroys the node.
          const bool wasClocked = bool(n->configuration().manualRenderingRate);

          m_graph->destroyOutputRenderList(*n);
          remove_node(nursery, cmd.index);
          if(wasClocked)
            recomputeTimers();
          break;
        }
        case NodeCommand::REMOVE_NODE: {
          if(auto node_it = nodes.find(cmd.index); node_it != nodes.end())
          {
            bool is_output = dynamic_cast<score::gfx::OutputNode*>(node_it->second.get());
            if(!is_output)
            {
              // Incremental removal: clean up edges, renderers, retopo sort.
              // Must happen BEFORE remove_node deletes the node.
              m_graph->removeNodeAndEdges(node_it->second.get());
            }
            remove_node(nursery, cmd.index);
            if(is_output)
            {
              // Recompute immediately so subsequent commands in this tick
              // see a consistent graph state. Deferring until the end of
              // the loop leaves the graph half-broken (node gone from
              // m_nodes but renderer/output still wired) for any further
              // commands or render frames that fire in this window.
              recompute_graph();
              m_fullRebuildThisFrame = true;
            }
          }
          break;
        }
        case NodeCommand::RELINK: {
          recompute = true;
          break;
        }
      }
    }
    else if(auto cedge = ossia::get_if<EdgeCommand>(&c))
    {
      auto& cmd = *cedge;
      switch(cmd.cmd)
      {
        case EdgeCommand::CONNECT_PREVIEW_NODE: {
          {
            std::lock_guard l{edges_lock};
            this->preview_edges.emplace(cmd.edge);
          }
          add_edge(cmd.edge);
          preview_edges_changed = true;
          break;
        }
        case EdgeCommand::DISCONNECT_PREVIEW_NODE: {
          {
            std::lock_guard l{edges_lock};
            this->preview_edges.erase(cmd.edge);
          }
          remove_edge(cmd.edge);
          break;
        }
      }
    }
  }

  for(auto& node : nursery)
  {
    ossia::remove_erase(add_output, node.get());
  }
  for(auto* out : add_output)
    add_preview_output(*safe_cast<score::gfx::OutputNode*>(out));
  if(recompute)
  {
    recompute_graph();
    // Signal to updateGraph() that a full rebuild happened this frame.
    // The incremental edge path should NOT run after a full rebuild,
    // because the graph was just rebuilt with the old edge set and
    // applying an incremental diff would result in a half-built state.
    m_fullRebuildThisFrame = true;
  }
  else if(preview_edges_changed)
  {
    // Rewiring an existing preview (setProducerNodeId) arrives with no node
    // command: the bare add_edge above puts the edge in the graph but builds
    // no renderer or output pass for the new source, so the preview clears
    // to black every frame. Run the same repair pass incrementalEdgeUpdate
    // ends with.
    m_graph->reconcileAllRenderLists();
    m_graph->createAllMissingPasses();
    m_graph->updateAllSinkSamplers();
  }

  // This will force the nodes to be deleted in the main thread a bit later
  // as for some reason when the ScreenNode is deleted, it still gets rendered to...
  if(!nursery.empty())
  {
    QTimer::singleShot(
        100, qApp, [nodes = std::move(nursery)]() mutable { nodes.clear(); });
    nursery.clear();
  }
}

void GfxContext::updateGraph()
{
  if(frameInProgress())
  {
    refuseNestedRender("updateGraph");
    return;
  }
  m_lastGraphUpdate = std::chrono::steady_clock::now();

  updatePreviews();

  // DATE goes back to the wall clock with the next update after a step, not
  // right after the step: an output whose render() only schedules a frame (a
  // vsync'd window) draws it later, and has to see the step's date too.
  // renderFrames() pins it again after its own updateGraph().
  if(m_graph)
    for(auto& rl : m_graph->renderLists())
      if(rl)
        rl->dateFromStepClock = false;

  run_commands();

  update_inputs();

  // A full rebuild ran in run_commands with no edge change pending: it used
  // the current edge baseline, so don't let the flag linger and downgrade a
  // future incremental diff into another full rebuild.
  if(m_fullRebuildThisFrame && !m_retryEdges && !m_connections.has_new_data())
    m_fullRebuildThisFrame = false;

  if(m_graph)
    m_graph->createMissingRenderLists();

  // A set published after this consume is found by the next update.
  const bool retry = std::exchange(m_retryEdges, false);
  if(m_connections.consume() || retry)
  {
    ossia::flat_set<EdgeSpec> old_edges;
    ossia::flat_set<EdgeSpec> cur_edges;
    bool keptChanged = false;
    {
      const auto& [published, kept] = m_connections.read_buffer();
      if(m_keptNodes != kept)
      {
        m_keptNodes.assign(kept.begin(), kept.end());
        keptChanged = true;
      }
      std::lock_guard l{edges_lock};
      old_edges = edges;
      edges.tree().get_sequence_ref().assign(published.begin(), published.end());
      cur_edges = edges;
    }
    if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
      fprintf(
          stderr, "GFX-EDGES consume old=%zu new=%zu full=%d\n", old_edges.size(),
          cur_edges.size(), int(m_fullRebuildThisFrame));

    if(m_fullRebuildThisFrame)
    {
      m_fullRebuildThisFrame = false;
      recompute_connections();
      return;
    }
    // Incremental edge update: apply the diff between old and new edges.
    try
    {
      if(!m_keptNodes.empty() || keptChanged)
      {
        std::vector<const score::gfx::Node*> kept;
        kept.reserve(m_keptNodes.size());
        for(int32_t id : m_keptNodes)
          if(auto it = nodes.find(id); it != nodes.end() && it->second)
            kept.push_back(it->second.get());
        m_graph->setKeptNodes(kept);
      }
      incrementalEdgeUpdate(old_edges, cur_edges);
      if(keptChanged && old_edges == cur_edges)
        m_graph->reconcileAllRenderLists();
    }
    catch(const std::exception& e)
    {
      qWarning("Incremental edge update failed (%s), falling back to full rebuild",
               e.what());
      recompute_connections();
    }
    catch(...)
    {
      qWarning("Incremental edge update failed, falling back to full rebuild");
      recompute_connections();
    }
  }
}

void GfxContext::on_no_vsync_timer(score::HighResolutionTimer* self)
{
  if(refuseNestedRender("graph update timer"))
    return;
  const RenderDepth scope{m_renderDepth};
  updateGraph();
}

void GfxContext::on_watchdog_timer(score::HighResolutionTimer* self)
{
  using namespace std::chrono_literals;
  const bool noClock = m_renderClocks.empty() && !m_no_vsync_timer && !m_freewheel_timer;
  if(!noClock && std::chrono::steady_clock::now() - m_lastGraphUpdate < 250ms)
    return;
  if(refuseNestedRender("watchdog timer"))
    return;
  const RenderDepth scope{m_renderDepth};
  updateGraph();
}

bool GfxContext::frameInProgress() const noexcept
{
  if(!m_graph)
    return false;
  for(const auto& rl : m_graph->renderLists())
    if(rl && rl->rendering())
      return true;
  for(auto* out : m_graph->outputs())
    if(out)
      if(const auto st = out->renderState(); st && st->rhi && st->rhi->isRecordingFrame())
        return true;
  return false;
}

bool GfxContext::renderInProgress() const noexcept
{
  return m_renderDepth > 0 || frameInProgress();
}

bool GfxContext::refuseNestedRender(const char* entry) noexcept
{
  if(!renderInProgress())
    return false;
  if((m_nestedRenders++ % 600) == 0)
    qWarning().nospace().noquote()
        << "score.gfx: " << entry
        << " refused: a frame is already being rendered, so it was skipped. It was "
           "reached from inside that frame: a node's tick() or a readback callback "
           "called renderFrames/grab or pumped the event loop. Call renderFrames/grab "
           "outside a node's tick() or a readback callback. (occurrence "
        << m_nestedRenders << ")";
  return true;
}

void GfxContext::renderFrames(int frames)
{
  if(frames <= 0 || !m_graph)
    return;
  if(refuseNestedRender("renderFrames"))
    return;
  const RenderDepth scope{m_renderDepth};

  const bool step = m_stepRate > 0.;
  const int64_t frame_flicks
      = step ? int64_t(std::llround(ossia::flicks_per_second<double> / m_stepRate)) : 0;
  const double frame_seconds = frame_flicks / ossia::flicks_per_second<double>;
  // The span must not depend on how the caller batched its frames.
  // WindowDevice documents the contract: "the clock keeps counting across
  // calls, so renderFrames(1) sixty times is the timeline renderFrames(60)
  // is." Frame k is at k * frame_flicks either way, so the span must be
  // computed per frame from the step counter alone -- deriving it from the
  // size of THIS call would give PROGRESS k/60 for renderFrames(60) and
  // k/(k+1) for sixty renderFrames(1): same frames, same dates, different
  // PROGRESS.
  //
  // renderFrames is a free-running stepper and nobody declares how many
  // frames will ultimately be drawn, so PROGRESS is not a true 0..1 sweep
  // here; it is k/(k+1) in both forms, which is what the contract asks for.

  Execution::Clock* clock{};
  if(step)
  {
    if(const auto plays = Execution::Clock::playCount(); plays != m_stepPlayCount)
    {
      m_stepPlayCount = plays;
      m_stepFrame = 0;
    }
    // The execution follows the frames only once setStepRate() armed it: a
    // frame rendered for a grab must not take the clock from the audio engine.
    clock = Execution::Clock::running(m_context.document);
    if(clock && !clock->stepping())
      clock = nullptr;
  }

  for(int i = 0; i < frames; i++)
  {
    if(clock && !clock->stepTo((m_stepFrame + 1) / m_stepRate))
    {
      if(!clock->paused())
        qWarning() << "renderFrames: the execution did not advance with the step clock";
      clock = nullptr;
    }

    // The tick may have queued work on the UI thread, which the event loop
    // runs between frames when the clock drives them: a GPU script registers
    // its gfx node that way. This loop blocks the event loop, so run it here.
    QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);

    // Same order as the clock-driven path: parameters first, then draw, so a
    // value written by the script is visible in the frame that follows it.
    updateGraph();

    // After updateGraph, which would otherwise overwrite the UBO with the date
    // the transport last sent.
    if(step)
    {
      const ossia::time_value span{frame_flicks * (m_stepFrame + 1)};
      const score::gfx::Timings tk{
          .date = ossia::time_value{frame_flicks * m_stepFrame},
          .parent_duration = span};
      for(auto& [id, node] : nodes)
      {
        if(auto proc = dynamic_cast<score::gfx::ProcessNode*>(node.get()))
        {
          proc->process(tk);
          // updateGraph() may just have fed the node the transport's
          // wall-clock date: TIMEDELTA derived from it would not be one step.
          proc->standardUBO.timeDelta = frame_seconds;
        }
      }

      // DATE too: the render lists would otherwise read the wall clock every
      // frame, and the same step rendered twice would not be the same image.
      // A fixed day, with the step time as the seconds since midnight.
      const float stepSeconds = float(double(m_stepFrame) / m_stepRate);
      for(auto& rl : m_graph->renderLists())
      {
        if(!rl)
          continue;
        rl->dateFromStepClock = true;
        rl->currentDate[0] = 2000.f;
        rl->currentDate[1] = 1.f;
        rl->currentDate[2] = 1.f;
        rl->currentDate[3] = stepSeconds;
      }
      m_stepFrame++;
    }

    // Each frame of a step is read back: the previews show the last one
    for(auto& [id, p] : m_previews)
      p.tap->wanted.store(true, std::memory_order_relaxed);

    for(auto output : m_graph->outputs())
    {
      if(output && !output->configuration().hostDriven && output->canRender())
        output->render();
    }
  }
}

void GfxContext::setStepRate(double fps)
{
  m_stepRate = fps;
  Execution::Clock::requestStepping(m_context.document, fps > 0.);
  if(auto clock = Execution::Clock::running(m_context.document))
    clock->setStepping(fps > 0.);
}

bool GfxContext::executionStepped() const noexcept
{
  auto clock = Execution::Clock::running(m_context.document);
  return clock && clock->stepping();
}
}
