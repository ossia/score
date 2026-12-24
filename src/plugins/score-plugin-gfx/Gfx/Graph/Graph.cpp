#include "ISFNode.hpp"

#include <Gfx/Graph/CustomMesh.hpp>
#include <Gfx/Graph/Graph.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/Window.hpp>

#include <score/gfx/Vulkan.hpp>
#include <score/tools/Debug.hpp>

#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/ssize.hpp>

#include <boost/core/demangle.hpp>
#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/filtered_graph.hpp>
#include <boost/graph/topological_sort.hpp>

namespace score::gfx
{
template <typename Graph_T, typename IO>
void print_graph(Graph_T& g, IO& stream)
{
#if 0
  std::stringstream s;
  boost::write_graphviz(
      s, g,
      [&](auto& out, auto v) {
    if(g[v])
    {

      out << "[label=\"";
      auto n = g[v];
      if(auto i = dynamic_cast<ISFNode*>(n))
        out << i->m_descriptor.description;
      else
        out << "output";
      out << "\"]";
    }
    else
      out << "[]";
      },
      [](auto&&...) {});

  stream << s.str() << "\n";
#endif
}

using Vertex = score::gfx::Node*;
using GraphImpl = boost::adjacency_list<
    boost::vecS, boost::vecS, boost::directedS, Vertex, Process::CableType>;
using VertexMap = ossia::hash_map<score::gfx::Node*, GraphImpl::vertex_descriptor>;
using EdgeSet = ossia::hash_set<const score::gfx::Edge*>;

static bool isImmediate(Process::CableType t) noexcept
{
  switch(t)
  {
    case Process::CableType::ImmediateGlutton:
    case Process::CableType::ImmediateStrict:
      return true;
    default:
      return false;
  }
}

struct no_delay_edges
{
  const GraphImpl* g{};

  bool operator()(const boost::graph_traits<GraphImpl>::edge_descriptor& e) const
  {
    return isImmediate((*g)[e]);
  }
};

static std::string nodeLabel(const score::gfx::Node* n)
{
  return "#" + std::to_string(n->nodeId) + " " + boost::core::demangle(typeid(*n).name());
}

static std::vector<const score::gfx::Edge*>
immediateInputEdges(const score::gfx::Node* node)
{
  std::vector<const score::gfx::Edge*> res;
  for(auto* in : node->input)
    for(auto* edge : in->edges)
      if(edge->sink == in && isImmediate(edge->type))
        res.push_back(edge);
  return res;
}

static EdgeSet findImmediateCycleEdges(
    const std::vector<score::gfx::Node*>& nodes, ossia::hash_set<std::string>* warned)
{
  EdgeSet res;
  enum Color : uint8_t
  {
    White,
    Grey,
    Black
  };
  ossia::hash_map<const score::gfx::Node*, Color> color;
  struct Frame
  {
    const score::gfx::Node* node{};
    std::vector<const score::gfx::Edge*> edges;
    std::size_t next{};
  };
  std::vector<Frame> stack;

  for(auto* root : nodes)
  {
    if(color[root] != White)
      continue;
    color[root] = Grey;
    stack.push_back({root, immediateInputEdges(root), 0});
    while(!stack.empty())
    {
      if(stack.back().next == stack.back().edges.size())
      {
        color[stack.back().node] = Black;
        stack.pop_back();
        continue;
      }

      auto* edge = stack.back().edges[stack.back().next++];
      auto* src = edge->source->node;
      auto& c = color[src];
      if(c == White)
      {
        c = Grey;
        stack.push_back({src, immediateInputEdges(src), 0});
      }
      else if(c == Grey)
      {
        res.insert(edge);

        std::string cycle;
        auto it = ossia::find_if(stack, [src](const Frame& f) { return f.node == src; });
        for(; it != stack.end(); ++it)
          cycle += nodeLabel(it->node) + " <- ";
        cycle += nodeLabel(src);

        std::string msg = "immediate cables form a cycle: " + cycle
                          + "; the cable " + nodeLabel(src) + " -> "
                          + nodeLabel(edge->sink->node)
                          + " is rendered as delayed (one frame late). Make it a "
                            "delayed cable to silence this warning.";
        if(!warned || warned->insert(msg).second)
          qWarning("gfx: %s", msg.c_str());
      }
    }
  }
  return res;
}

static void graphwalk(
    score::gfx::Node* node, std::vector<score::gfx::Node*>& list, GraphImpl& g,
    VertexMap& m, ossia::hash_set<score::gfx::Node*>& visited, const EdgeSet& delayed)
{
  auto sink_desc = m[node];
  for(auto inputs : node->input)
  {
    for(auto edge : inputs->edges)
    {
      auto* src_node = edge->source->node;
      const auto type
          = delayed.contains(edge) ? Process::CableType::DelayedGlutton : edge->type;
      if(visited.insert(src_node).second)
      {
        list.push_back(src_node);

        auto src_desc = boost::add_vertex(src_node, g);
        m[src_node] = src_desc;
        boost::add_edge(src_desc, sink_desc, type, g);
      }
      else
      {
        auto src_desc = m[src_node];
        boost::add_edge(src_desc, sink_desc, type, g);
      }
    }
  }
}

static void graphwalk(
    std::vector<score::gfx::Node*>& model_nodes,
    ossia::hash_set<std::string>* warned = nullptr)
{
  {
    ossia::hash_set<score::gfx::Node*> seen{model_nodes.front()};
    for(std::size_t i = 0; i < model_nodes.size(); i++)
      for(auto* in : model_nodes[i]->input)
        for(auto* edge : in->edges)
          if(seen.insert(edge->source->node).second)
            model_nodes.push_back(edge->source->node);
  }
  const EdgeSet delayed = findImmediateCycleEdges(model_nodes, warned);
  model_nodes.resize(1);

  GraphImpl g;
  VertexMap m;
  ossia::hash_set<score::gfx::Node*> visited;

  auto k = boost::add_vertex(model_nodes.front(), g);
  m[model_nodes.front()] = k;
  visited.insert(model_nodes.front());

  std::size_t processed = 0;
  while(processed != model_nodes.size())
  {
    graphwalk(model_nodes[processed], model_nodes, g, m, visited, delayed);
    processed++;
  }

  ossia::int_vector topo_order;
  topo_order.reserve(model_nodes.size());

  try
  {
    auto view = boost::filtered_graph(g, no_delay_edges{&g});
    boost::topological_sort(view, std::back_inserter(topo_order));
    std::vector<score::gfx::Node*> sorted;
    sorted.reserve(topo_order.size());
    for(auto it = topo_order.begin(); it != topo_order.end(); ++it)
    {
      auto e = *it;
      SCORE_ASSERT(g[e]);
      sorted.push_back(g[e]);
    }
    model_nodes = std::move(sorted);
  }
  catch(const std::exception& e)
  {
    qWarning() << "Invalid gfx graph: " << e.what();
  }
}

void Graph::createAllRenderLists(GraphicsApi graphicsApi)
{
#if QT_HAS_VULKAN
  if(graphicsApi == Vulkan)
  {
    if(!staticVulkanInstance())
    {
      qWarning("Failed to create Vulkan instance, switching to OpenGL");
      graphicsApi = OpenGL;
    }
  }
#endif

  for(auto output : m_outputs)
  {
    output->stopRendering();
  }

  for(auto node : m_nodes)
  {
    node->renderedNodes.clear();
    node->renderedNodesChanged();
  }

  for(auto& renderer : m_renderers)
  {
    // Commit anything still sitting in the initial batch before tearing the
    // list down. Some of what it holds seeds PERSISTENT resources -- the
    // GpuResourceRegistry arenas outlive the render list and the rebuilt list
    // gets the same buffers back -- so dropping the batch would leave those
    // buffers holding whatever was in VRAM; a rebuild with no render in
    // between (live edit, backend switch) is enough to lose the seed.
    // flushInitialBatch() no-ops when there is no batch and when the rhi is
    // gone, and opens its own offscreen frame; rendering is already stopped
    // above.
    renderer->flushInitialBatch();
    renderer->release();
  }

  m_renderers.clear();
  m_outputs.clear();

  ossia::flat_set<OutputNode*> parent_nodes;
  for(auto node : m_nodes)
  {
    if(auto out = dynamic_cast<OutputNode*>(node))
    {
      m_outputs.push_back(out);
      if(auto ptr = out->configuration().parent)
        parent_nodes.insert(ptr);
    }
  }

  // For multi-viewport renders
  for(auto node : parent_nodes)
  {
    if(!ossia::contains(m_outputs, node))
    {
      m_outputs.push_back(node);
    }
  }

  m_renderers.reserve(ossia::max(16, std::ssize(m_outputs)));

  for(auto output : m_outputs)
  {
    initializeOutput(output, graphicsApi);
    output->startRendering();
  }
}

void Graph::createSingleRenderList(
    score::gfx::OutputNode& output, GraphicsApi graphicsApi)
{
#if QT_HAS_VULKAN
  if(graphicsApi == Vulkan)
  {
    if(!staticVulkanInstance())
    {
      qWarning("Failed to create Vulkan instance, switching to OpenGL");
      graphicsApi = OpenGL;
    }
  }
#endif

  // Promote it into m_outputs before bringing it up. That vector is what
  // outputs() returns, and GfxContext::recomputeTimers() walks it to decide
  // what to put on a render clock. Only createAllRenderLists used to fill it,
  // so an output brought up through this function was invisible to the clocks:
  // it got a render list, a renderer and an edge, and then nothing ever called
  // render() on it. That is the inspector's texture-port preview, black.
  if(!ossia::contains(m_outputs, &output))
    m_outputs.push_back(&output);

  initializeOutput(&output, graphicsApi);
  output.startRendering();
}

void Graph::createOutputRenderList(OutputNode& output)
try
{
  static const bool trace = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
  // Already built: multiple recovery paths (onReady, onResize, the per-tick
  // createMissingRenderLists sweep) can race to build the same list.
  if(auto* r = output.renderer())
    for(auto& rl : m_renderers)
      if(rl.get() == r)
        return;
  if(output.renderState())
  {
    if(auto rl = createRenderList(&output, output.renderState()))
    {
      if(trace)
        fprintf(
            stderr, "GFX-RENDERLIST created for %p, %zu renderers\n", (void*)&output,
            rl->renderers.size());
      m_renderers.push_back(std::move(rl));
    }
    else if(trace)
      fprintf(stderr, "GFX-RENDERLIST creation FAILED for %p\n", (void*)&output);
  }
  else if(trace)
    fprintf(stderr, "GFX-RENDERLIST skipped, no renderState for %p\n", (void*)&output);
}
catch(...)
{
  // createRenderList sets output->setRenderer() before RenderList::init()
  // runs; init() can throw (SCORE_ASSERT throws in release). Left as-is, the
  // output holds a half-built RenderList that is not in m_renderers, which
  // makes the resize fast path in initializeOutput report success forever
  // and no recovery ever runs. Reset so retries see a renderer-less output.
  fprintf(stderr, "gfx: render list creation threw for output %p\n", (void*)&output);
  output.setRenderer({});
  if(output.renderState())
    output.renderState()->renderer = {};
}

void Graph::recreateOutputRenderList(OutputNode& output)
{
  auto it = ossia::find_if(
      m_renderers, [rend = output.renderer()](const std::shared_ptr<RenderList>& r) {
        return r.get() == rend;
      });


  if(it == m_renderers.end())
  {
    // No render list yet for this output -- either it has never been built, or
    // a previous attempt failed. Build it now instead of leaving the output
    // permanently without a renderer, but only against a usable swapchain:
    // setRenderSize() reaches here with no such guarantee.
    if(output.canRender())
      createOutputRenderList(output);
    return;
  }

  {
    std::shared_ptr<RenderList>& renderer = *it;
    if(renderer.get() == output.renderer())
    {
      auto state = output.renderState();
      if(!state)
        return;

      // Pre-condition: recreateOutputRenderList MUST be called outside
      // any active beginFrame/endFrame block. The Window::resize ->
      // resizeSwapChain -> onResize -> here chain is invoked at the
      // top of Window::render BEFORE beginFrame,
      // so this should always hold. Assert it to catch any future
      // path that triggers the resize from inside a render frame.
      if(auto rs = output.renderState(); rs && rs->rhi)
        SCORE_ASSERT(!rs->rhi->isRecordingFrame());

      // Drain the GPU before tearing down the old RenderList. release() walks every
      // renderer and triggers a torrent of delete / deleteLater on QRhi objects, and
      // on Vulkan sibling outputs -- BackgroundNode's beginOffscreenFrame,
      // MultiWindowNode per-window CBs, the resizing window's own previous-frame CB
      // -- may still hold them in pending state. The
      // Window::resize -> onResize -> recreateOutputRenderList path tears the
      // RenderList down directly and never enters the destroyOutput drains.
      if(auto rs = output.renderState(); rs && rs->rhi)
      {
        auto* rhi = rs->rhi;
        rhi->finish();

        // Force a no-op offscreen frame on each frame slot so BOTH command pools are
        // reset symmetrically: QRhi-Vulkan's finish() resets only
        // cmdPool[currentFrameSlot]. A sibling output driving its own
        // beginOffscreenFrame on a separate timer would otherwise find, on the
        // un-reset slot, CBs still pending from before the resize.
        //
        // beginOffscreenFrame advances currentFrameSlot and resets the new slot's pool;
        // endOffscreenFrame waits on ofr.cmdFence, draining every queued CB. Two
        // iterations cover QVK_FRAMES_IN_FLIGHT=2.
        for(int i = 0; i < 2; ++i)
        {
          OffscreenFrame frame{*rhi};
        }
      }
      auto old_renderer = renderer;
      old_renderer->release();
      old_renderer.reset();

      auto new_renderer = createRenderList(&output, state);

      renderer = new_renderer;

      if(!renderer)
      {
        output.setRenderer({});
        it = m_renderers.erase(it);
      }
    }
    else
    {
    }
  }
}

void Graph::createMissingRenderLists()
{
  for(auto* output : m_outputs)
    if(output && output->canRender() && !output->renderer())
      createOutputRenderList(*output);
}

void Graph::initializeOutput(OutputNode* output, GraphicsApi graphicsApi)
{
  static const bool trace = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
  if(trace)
    fprintf(
        stderr, "GFX-INITOUT output=%p renderState=%d canRender=%d\n", (void*)output,
        int(!!output->renderState()), int(output->canRender()));
  output->updateGraphicsAPI(graphicsApi);
  // Only when there is no output yet: createOutput() replaces ScreenNode's
  // Window outright, so calling it on a live output that merely is not ready
  // to render would leak its QRhi and orphan an embedded window from its
  // container. An output that exists but cannot render yet waits for the
  // onResize below instead.
  if(!output->renderState())
  {
    auto onReady = [this, output] {
      if(output->canRender())
        createOutputRenderList(*output);
    };

    auto onResize = [this, output] {
      // Fast path for a pure viewport resize: skip the full release+createRenderList
      // -- pipeline compiles, ScenePreprocessor rebuild, mesh slab and texture array
      // re-upload, every preprocessor SSBO from cap=0 -- and instead mark the
      // output's targets stale so the next frame's rt_changed block rebuilds the
      // output and only what follows its size. The persistent GpuResourceRegistry
      // and ScenePreprocessor caches make the heavier work unnecessary for a
      // size-only change.
      //
      // Returns false when it cannot handle the change (no renderers yet, invalid
      // size); the fallback below covers initial setup and any future format or
      // sample-count change.
      if(auto* rl = output->renderer())
        if(auto rs = output->renderState(); rs)
          // Only when the list is still built against this device. A window that
          // was closed and re-shown comes back on a NEW QRhi -- exposeEvent's
          // init() builds a fresh RenderState -- and resizing the old list
          // succeeds against the dead one, which is a black window that nothing
          // rebuilds. Window::releaseSwapChain() sets m_newlyExposed for the
          // same reason.
          if(rl->state.rhi == rs->rhi)
            if(rl->resizeSwapchainSizedTargets(rs->outputSize, rs->renderSize))
              return;
      recreateOutputRenderList(*output);
    };

    auto onReleaseRenderList = [this, output] { releaseOutputRenderList(*output); };

    // TODO only works for one output !!
    output->createOutput(
        {.graphicsApi = graphicsApi,
         .onReady = onReady,
         .onResize = onResize,
         .onReleaseRenderList = onReleaseRenderList});
  }
  else if(output->canRender())
  {
    createOutputRenderList(*output);
    // output->window->state.hasSwapChain = true;
  }
}

void Graph::relinkGraph()
{
  for(auto r_it = m_renderers.begin(); r_it != m_renderers.end();)
  {
    auto& r = **r_it;

    assert(!r.nodes.empty());

    // The reused renderers below go through release() before re-init; a pending
    // initial batch may still name the resources release() deletes.
    r.flushInitialBatch();

    auto out = r.nodes.back();
    r.nodes.clear();
    r.nodes.push_back(out);

    r.clearRenderers();

    auto& model_nodes = r.nodes;
    {
      // In which order do we want to render stuff
      graphwalk(model_nodes, &m_warnedCycles);

      if(model_nodes.size() > 1)
      {
        bool invalid_renderlist = false;
        // Acquire a resource update batch for both brand-new renderers
        // (whose init() uploads material UBOs, creates samplers, etc.) and
        // reused renderers that we just released (whose init() must recreate
        // freed resources). Without reinitialising the reused path, a
        // second execution after stop/start leaves every reused renderer
        // in its released state forever.
        QRhiResourceUpdateBatch* batch = r.state.rhi
            ? r.state.rhi->nextResourceUpdateBatch()
            : nullptr;
        for(auto node : model_nodes)
        {
          score::gfx::NodeRenderer* rn{};
          auto it = node->renderedNodes.find(&r);
          const bool is_new = (it == node->renderedNodes.end());
          if(is_new)
          {
            if((rn = node->createRenderer(r)))
            {
              rn->nodeId = node->nodeId;
              node->renderedNodes.emplace(&r, rn);

              node->renderedNodesChanged();
            }
            else
            {
              invalid_renderlist = true;
              break;
            }
          }
          else
          {
            rn = it->second;
            SCORE_ASSERT(rn);
            rn->release(r);
          }
          SCORE_ASSERT(rn);
          if(batch)
            rn->init(r, *batch);
          r.renderers.push_back(rn);
        }

        // Fold the batch into the RenderList's initial batch so its uploads
        // (vertex buffers, placeholder UBOs, samplers) land before the first
        // render frame. `merge` copies entries but doesn't release `batch`
        // back to the pool — release it explicitly, or we leak a pool slot
        // per relinkGraph call and eventually exhaust the 64-slot pool.
        if(batch)
        {
          if(r.initialBatch())
          {
            r.initialBatch()->merge(batch);
            batch->release();
          }
          else
          {
            r.setInitialBatch(batch);
          }
        }

        // If a node couldn't be recreated, we skip the whole thing
        if(invalid_renderlist)
        {
          r.output.setRenderer({});
          r_it = m_renderers.erase(r_it);
          break;
        }
      }
      else if(model_nodes.size() == 1)
      {
        SCORE_ASSERT(
            model_nodes[0]->renderedNodes.find(&r)
            != model_nodes[0]->renderedNodes.end());
        auto rn = model_nodes[0]->renderedNodes.find(&r)->second;
        SCORE_ASSERT(rn);
        rn->release(r);
      }
    }
    r.output.onRendererChange();

    ++r_it;
  }

  if(m_outputs.size() > m_renderers.size())
  {
    // Try to recreate missing ones
    for(auto& output : m_outputs)
    {
      if(!output->renderer() && output->canRender())
      {
        createOutputRenderList(*output);
      }
    }
  }
}

bool Graph::canDoVSync() const noexcept
{
  return m_outputs.size() == 1
         && m_outputs[0]->configuration().supportsVSync;
}

static bool createNodeRenderer(score::gfx::Node& node, RenderList& r)
{
  // Register the node with the renderer
  if(auto rn = node.createRenderer(r))
  {
    rn->nodeId = node.nodeId;
    r.renderers.push_back(rn);

    // Register the rendered nodes with their parents
    SCORE_ASSERT(node.renderedNodes.find(&r) == node.renderedNodes.end());
    node.renderedNodes.emplace(&r, rn);
    node.renderedNodesChanged();
    return true;
  }

  return false;
}

std::shared_ptr<RenderList>
Graph::createRenderList(OutputNode* output, std::shared_ptr<RenderState> state)
{
  auto ptr = std::make_shared<RenderList>(*output, state);
  ptr->setAssetTable(m_assetTable);
  state->renderer = ptr;
  output->setRenderer(ptr);
#if 0
  for(auto& model : m_nodes)
    qDebug() << "Model: " << typeid(*model).name();
  for(auto node : m_nodes)
  {
    qDebug() << node->nodeId << typeid(*node).name();
    for(auto inlet : node->input)
    {
      qDebug() << "Inlet: " << magic_enum::enum_name(inlet->type) << inlet->edges.size();
      for(auto edge : inlet->edges) {
        qDebug() << edge->source->node << " => "<< edge->sink->node;
      }
    }
    for(auto outlet : node->output)
    {
      qDebug() << "Outlet: " << magic_enum::enum_name(outlet->type) << outlet->edges.size();
      for(auto edge : outlet->edges) {
        qDebug() << edge->source->node << " => "<< edge->sink->node;
      }
    }
  }
  for(auto edge  : m_edges)
  {
    qDebug() << "Edge:" << edge->source->node << " => "<< edge->sink->node;
  }
#endif

  RenderList& r = *ptr;
  auto& model_nodes = r.nodes;

  {
    model_nodes.push_back(output);

    // In which order do we want to render stuff
    graphwalk(model_nodes, &m_warnedCycles);

    // Now we have the nodes in the order in which they are going to
    // be init'd (e.g. output node first to create the render targets)
    // We create renderers for each of them
    for(auto node : model_nodes)
    {
      if(!createNodeRenderer(*node, r))
      {
        output->setRenderer(nullptr);
        return {};
      }
    }
  }

  output->onRendererChange();
  {
    r.init();

    // Compute m_requiresDepth from the node graph BEFORE
    // createAllInputRenderTargets -- RT creation reads it. Mirrors
    // maybeRebuild's recompute.
    {
      bool requiresDepth = false;
      for(auto node : r.nodes)
        requiresDepth |= node->requiresDepth;
      r.markRequiresDepth(requiresDepth);
    }
    // What a ray tracing consumer of the previous list left in the
    // registry, if this graph has none.
    r.releaseUnrequestedSceneStructures(/*listIsNew=*/true);

    // Create all input render targets centrally before any node init(), so
    // they are available regardless of init order (matches maybeRebuild).
    r.createAllInputRenderTargets();

    // Always init all renderers, even when only the output node exists, so the
    // output renderer's internal render target (e.g.
    // ScaledRenderer::m_inputTarget) exists for incremental edge additions
    // later.
    auto batch = r.initialBatch();
    for(auto node : r.renderers)
    {
      node->init(r, *batch);
      // Sync change indices so the first render frame does not see a spurious
      // rt_changed: between init and the first render, update_inputs() can deliver
      // render_target_spec messages that increment the node's counter, and the
      // renderer's stale index would mismatch. materialChanged and geometryChanged
      // are then set so the first update() uploads data and processes geometry.
      node->checkForChanges();
      node->materialChanged = true;
      node->geometryChanged = true;
      node->renderTargetSpecsChanged = false;
    }

    // Mark built, so the first render frame does not fire maybeRebuild(false)'s
    // mid-frame release()+init() -- that would tear the RenderList down twice in
    // quick succession on every viewport resize. The synchronous drain in
    // maybeRebuild stays in place for forced rebuilds and later size changes.
    r.markBuilt();
  }

  return ptr;
}

void Graph::removeNodeFromRenderLists(Node* node)
{
  for(auto& [rl, renderer] : node->renderedNodes)
  {
    // releaseState deletes buffers the RL's pending initial batch may still
    // name (e.g. a material UBO whose upload was queued by initState in this
    // same inter-frame window); submit it first.
    rl->flushInitialBatch();
    rl->releaseRendererState(*renderer);
    delete renderer;

    ossia::remove_erase(rl->renderers, renderer);
    ossia::remove_erase(rl->nodes, node);

    // Release the centralized input render targets this node's ports own.
    //
    // removeInputRenderTarget() is otherwise reached only from the EDGE
    // removal path, keyed on edge.sink, so a port with NO edge into it would
    // never be released -- and an unconnected image input is still allocated a
    // centralized target by the RL. Removing such a node would leave its
    // target allocated for the lifetime of the render list, keyed on a Port
    // the graph no longer contains.
    for(auto* in : node->input)
      rl->removeInputRenderTarget(in);
  }

  node->renderedNodes.clear();
  node->renderedNodesChanged();
}

void Graph::removeNodeAndEdges(Node* node)
{
  // 1. For each edge involving this node, notify the render lists
  //    so that upstream/downstream renderers clean up their passes.
  //    Must happen BEFORE edge deletion (onEdgeRemoved reads the edge).
  //
  //    Its inputs first: a renderer losing one may publish again to its
  //    consumers (the scene preprocessor does, without the textures it
  //    borrowed). Were they told already that it leaves, they would take back
  //    a geometry whose buffers are freed right after.
  const auto notify = [&](Edge& edge) {
    Node* other
        = (edge.source->node == node) ? edge.sink->node : edge.source->node;
    for(auto& rl : m_renderers)
      if(ossia::contains(rl->nodes, other) || ossia::contains(rl->nodes, node))
        rl->onEdgeRemoved(edge);
  };
  for(auto* edge : m_edges)
    if(edge->sink->node == node && edge->source->node != node)
      notify(*edge);
  for(auto* edge : m_edges)
    if(edge->source->node == node)
      notify(*edge);

  // 2. Delete all edges involving this node from m_edges.
  //    Edge destructor removes from source->edges and sink->edges.
  for(auto it = m_edges.begin(); it != m_edges.end();)
  {
    Edge* edge = *it;
    if(edge->source->node == node || edge->sink->node == node)
    {
      delete edge;
      it = m_edges.erase(it);
      m_warnedCycles.clear();
    }
    else
    {
      ++it;
    }
  }

  // 3. Release the node's own renderers from all render lists.
  removeNodeFromRenderLists(node);

  // 4. Reconcile all render lists. Removing an intermediate node can make its
  //    whole upstream chain transitively unreachable (A->M->N->Output: removing
  //    N orphans both M and A). A bare retopologicalSort() only rebuilds
  //    rl->nodes and rl->renderers from the reachable set; it neither releases
  //    the unreachable upstream renderers nor erases their node->renderedNodes
  //    entries. reconcileAllRenderLists() step 3 does exactly that, and step 8
  //    calls output.onRendererChange() per render list. No new nodes become
  //    reachable by a removal, so step 5 creates nothing.
  reconcileAllRenderLists();

  // Note: does NOT remove from m_nodes — the caller (GfxContext::remove_node)
  // handles that via Graph::removeNode().
}

void Graph::onEdgeRemoved(
    Edge& edge, const ossia::hash_set<const Port*>* preserveSinks)
{
  Node* source = edge.source->node;

  for(auto& rl : m_renderers)
  {
    // Only act on render lists that contain the source node
    if(!ossia::contains(rl->nodes, source))
      continue;

    // Delegate to the render list (must happen before edge destruction)
    rl->onEdgeRemoved(edge, preserveSinks);

    // Do not retopological-sort or destroy unreachable renderers here. Removals are
    // processed before additions, so a node that becomes temporarily unreachable
    // may become reachable again; destroying its renderer would lose runtime state
    // that cannot be trivially recreated. reconcileAllRenderLists() runs after all
    // adds and removes and handles the final reachability check, cleanup and
    // retopo sort.
  }
}

void Graph::createPassForEdgeIfMissing(Edge& edge)
{
  Node* source = edge.source->node;
  // Other feeds of a sink whose target is recreated below
  std::vector<Edge*> rerouted;

  for(auto& rl : m_renderers)
  {
    auto rn_it = source->renderedNodes.find(rl.get());
    if(rn_it == source->renderedNodes.end())
      continue;

    auto* renderer = rn_it->second;

    if(!ossia::contains(rl->nodes, edge.sink->node))
      continue;

    if(renderer->hasOutputPassForEdge(edge))
      continue;

    // A render list that is pending a rebuild is INCOHERENT with its output's
    // GPU objects, and so are the output's targets while they wait for the next
    // frame: a fast-path viewport resize (RenderList::
    // resizeSwapchainSizedTargets, reached from BackgroundNode::resize ->
    // onResize) destroys the output's QRhiTextureRenderTarget and its
    // QRhiRenderPassDescriptor and installs fresh ones, and the output renderer
    // is re-init'd on the NEXT render frame. Building a pass into the output in
    // that window reads the output renderer's pre-resize snapshot (e.g.
    // InvertYRenderer::m_inputTarget) and calls through a freed
    // QRhiRenderPassDescriptor. Nothing is lost by skipping: maybeRebuild, or
    // RenderList::rebuildOutputTargets, adds a pass for every edge concerned.
    if(!rl->isBuilt()
       || (edge.sink->node == &rl->output && rl->outputTargetsStale()))
      continue;

    // Ensure the sink port has a render target (if needed)
    Port* sink = edge.sink;
    if(sink->type == Types::Image
       && (sink->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource
       && sink->node != &rl->output)
    {
      if(rl->renderTargetForInputPort(*sink).renderTarget == nullptr)
      {
        int cur_port = 0;
        for(auto* in : sink->node->input)
        {
          if(in == sink)
            break;
          cur_port++;
        }
        auto spec = sink->node->resolveRenderTargetSpecs(cur_port, *rl);
        if(!sink->node->hasExplicitRenderTargetSize(cur_port))
        {
          ossia::small_flat_map<const Port*, RenderTargetSpecs, 16> emptySpecs;
          QSize downstream = rl->resolveDownstreamSize(sink->node, emptySpecs);
          if(!downstream.isEmpty())
            spec.size = downstream;
        }
        bool wantsDepth = rl->requiresDepth(*sink);
        bool wantsSamplableDepth
            = (sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
        // Same mip rule as the full build in RenderList.cpp: a chain is only
        // worth allocating when the consuming sampler filters across levels.
        // Omitting it here is not a missing optimisation -- the texture is
        // allocated with one level, so generateMips() has nowhere to write and
        // a spec that asked for mipmaps silently gets none.
        QRhiTexture::Flags texFlags{};
        if(spec.mipmap_mode != QRhiSampler::None)
          texFlags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
        auto rt = createRenderTarget(
            rl->state, spec.format, spec.size, rl->samples(),
            wantsDepth || wantsSamplableDepth, wantsSamplableDepth, texFlags);
        rl->clearOnFirstUse(rt);
        rl->m_inputRenderTargets[sink] = std::move(rt);
      }
      else if(rl->requiresDepth(*sink))
      {
        // A target made while no source of the port needed depth -- e.g. by a
        // reconcile that ran after the previous feed went and before this edge
        // came -- has no depth attachment: a depth-testing source would draw
        // into it without a depth test.
        auto& rt = rl->m_inputRenderTargets[sink];
        if(rt.texture && !rt.depthTexture && !rt.depthRenderBuffer && !rt.msDepthTexture)
        {
          // The passes and the target released below may be named by a batch
          // still pending from an earlier edit in this same inter-frame window
          rl->flushInitialBatch();

          // The passes drawing into the old target go with it
          for(auto* other : sink->edges)
          {
            auto it = other->source->node->renderedNodes.find(rl.get());
            if(it != other->source->node->renderedNodes.end()
               && it->second->hasOutputPassForEdge(*other))
            {
              it->second->removeOutputPass(*rl, *other);
              if(other != &edge)
                rerouted.push_back(other);
            }
          }

          const auto format = rt.texture->format();
          const auto size = rt.texture->pixelSize();
          const auto texFlags
              = rt.texture->flags()
                & (QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips);
          const bool samplable
              = (sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
          rl->removeSelfFeedbackTarget(sink);
          rl->releaseOwnedTarget(rt);
          rt = createRenderTarget(
              rl->state, format, size, rl->samples(), true, samplable, texFlags);
          rl->clearOnFirstUse(rt);
        }
      }
      rl->ensureSelfFeedbackTarget(*sink);
    }

    // Create the output pass on the source renderer.
    // Allocate a fresh batch, collect `addOutputPass`'s updates, then
    // either promote it to the RL's initial batch or merge + release.
    // QRhiResourceUpdateBatch::merge does NOT release the source batch
    // — without the explicit release() the 64-slot pool exhausts after
    // enough edges (e.g. when a live-connected shader triggers
    // createAllMissingPasses over a large scene graph) and the next
    // nextResourceUpdateBatch() returns null → crash on merge.
    auto* batch = rl->state.rhi->nextResourceUpdateBatch();
    if(!batch)
      continue;
    if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
      fprintf(
          stderr, "GFX-PASS add src=%p sink=%p rl=%p\n", (void*)source,
          (void*)edge.sink->node, (void*)rl.get());
    renderer->addOutputPass(*rl, edge, *batch);

    if(rl->initialBatch())
    {
      rl->initialBatch()->merge(batch);
      batch->release();
    }
    else
    {
      rl->setInitialBatch(batch);
    }
  }

  for(Edge* other : rerouted)
    createPassForEdgeIfMissing(*other);
}

void Graph::createAllMissingPasses()
{
  for(auto* edge : m_edges)
    createPassForEdgeIfMissing(*edge);
}

void Graph::updateAllSinkSamplers()
{
  for(auto* edge : m_edges)
    updateSinkSampler(*edge);
}

void Graph::updateSinkSampler(Edge& edge)
{
  Port* sink = edge.sink;
  if(sink->type != Types::Image)
    return;

  // GrabsFromSource ports don't have a render target — they need the
  // upstream's QRhiTexture directly via textureForOutput(). This path
  // covers cubemaps, 3D textures, AND texture arrays (e.g.
  // ScenePreprocessor's base_color_array feeding classic_pbr_textured).
  // Without this, the sink keeps binding emptyTexture (2D, single-layer)
  // into what the shader expects as sampler2DArray → Vulkan validation
  // error VUID-vkCmdDrawIndexed-viewType-07752, nothing renders.
  if((sink->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
  {
    Port* source = edge.source;
    if(!source || !source->node)
      return;
    for(auto& rl : m_renderers)
    {
      auto sink_rn_it = sink->node->renderedNodes.find(rl.get());
      if(sink_rn_it == sink->node->renderedNodes.end())
        continue;
      auto src_rn_it = source->node->renderedNodes.find(rl.get());
      if(src_rn_it == source->node->renderedNodes.end())
        continue;
      if(auto* tex = src_rn_it->second->textureForOutput(*source))
        sink_rn_it->second->updateInputTexture(*sink, tex);
    }
    return;
  }

  for(auto& rl : m_renderers)
  {
    auto sink_rn_it = sink->node->renderedNodes.find(rl.get());
    if(sink_rn_it == sink->node->renderedNodes.end())
      continue;

    // For output nodes, the RT comes from the renderer itself
    if(sink->node == &rl->output)
    {
      auto rt = sink_rn_it->second->renderTargetForInput(*sink);
      if(rt.texture)
        sink_rn_it->second->updateInputTexture(*sink, rt.texture, rt.depthTexture);
    }
    else
    {
      // For intermediate nodes, the RT comes from the centralized map
      auto rt = rl->renderTargetForInputPort(*sink);
      if(rt.texture)
        sink_rn_it->second->updateInputTexture(*sink, rt.texture, rt.depthTexture);
    }
  }
}

void Graph::reconcileAllRenderLists()
{
  for(auto& rl : m_renderers)
  {
    // 1. Re-walk the graph from output to discover all reachable nodes.
    auto* outputNode = rl->nodes.front();
    rl->nodes.clear();
    rl->nodes.push_back(outputNode);
    graphwalk(rl->nodes, &m_warnedCycles);

    {
      bool requiresDepth = false;
      for(auto* node : rl->nodes)
        requiresDepth |= node->requiresDepth;
      rl->markRequiresDepth(requiresDepth);
    }

    ossia::flat_set<Node*> reachable(rl->nodes.begin(), rl->nodes.end());
    // Collect all nodes that have renderers for this RL
    std::vector<Node*> nodesWithRenderers;
    for(auto* node : m_nodes)
    {
      if(node->renderedNodes.find(rl.get()) != node->renderedNodes.end())
        nodesWithRenderers.push_back(node);
    }

    for(auto* node : nodesWithRenderers)
    {
      if(!reachable.contains(node))
      {
        auto rn_it = node->renderedNodes.find(rl.get());
        if(rn_it != node->renderedNodes.end())
        {
          auto* renderer = rn_it->second;
          // Same contract as removeNodeFromRenderLists: the pending initial
          // batch may name resources releaseState is about to delete.
          rl->flushInitialBatch();
          rl->releaseRendererState(*renderer);
          delete renderer;
          node->renderedNodes.erase(rn_it);
          node->renderedNodesChanged();
        }
      }
    }
    // A Scene Preprocessor that left with the edit was the last one building
    // from the scene's bottom-level structures: they go too.
    rl->releaseUnrequestedSceneStructures(/*listIsNew=*/false);

    // Free the input render targets of the nodes that left: they are keyed on
    // the port, not the renderer, so deleting the renderer does not free them.
    // Matched by key only: the node and its ports may already be destroyed.
    {
      ossia::flat_set<const Port*> reachableInputs;
      for(auto* node : rl->nodes)
        for(auto* in : node->input)
          reachableInputs.insert(in);
      ossia::flat_set<const Port*> stale;
      for(auto& [port, rt] : rl->m_inputRenderTargets)
        if(!reachableInputs.contains(port))
          stale.insert(port);
      if(!stale.empty())
      {
        // Live sources keep passes drawing into these targets, with pipelines
        // built for them: remove the passes too. The stale ports may dangle, so
        // they are reached through the live sources' edges.
        for(auto* node : rl->nodes)
        {
          auto rn_it = node->renderedNodes.find(rl.get());
          if(rn_it == node->renderedNodes.end())
            continue;
          for(auto* out : node->output)
            for(auto* edge : out->edges)
              if(edge->sink && stale.contains(edge->sink))
                rn_it->second->removeOutputPass(*rl, *edge);
        }
        for(auto* port : stale)
          rl->removeInputRenderTarget(port);
      }
    }

    // 4. Ensure render targets exist for all input ports BEFORE creating
    //    renderers. initState() → initInputSamplers() looks up the RT
    //    texture — if the RT doesn't exist yet, the sampler gets emptyTexture
    //    and the SRB will have wrong bindings.
    for(auto* node : rl->nodes)
    {
      if(node == &rl->output)
        continue;
      int cur_port = 0;
      for(auto* in : node->input)
      {
        if(in->type == Types::Image
           && (in->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource)
        {
          if(rl->renderTargetForInputPort(*in).renderTarget == nullptr)
          {
            auto spec = node->resolveRenderTargetSpecs(cur_port, *rl);
            if(!node->hasExplicitRenderTargetSize(cur_port))
            {
              ossia::small_flat_map<const Port*, RenderTargetSpecs, 16> emptySpecs;
              QSize downstream = rl->resolveDownstreamSize(node, emptySpecs);
              if(!downstream.isEmpty())
                spec.size = downstream;
            }
            bool wantsDepth = rl->requiresDepth(*in);
            bool wantsSamplableDepth
                = (in->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
            // Same mip rule as the full build -- see the sink path above.
            QRhiTexture::Flags texFlags{};
            if(spec.mipmap_mode != QRhiSampler::None)
              texFlags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
            auto rt = createRenderTarget(
                rl->state, spec.format, spec.size, rl->samples(),
                wantsDepth || wantsSamplableDepth, wantsSamplableDepth, texFlags);
            rl->clearOnFirstUse(rt);
            rl->m_inputRenderTargets[in] = std::move(rt);
          }
        }
        cur_port++;
      }
    }
    rl->ensureSelfFeedbackTargets();

    // On pool exhaustion, STILL fall through to the step that rebuilds
    // rl->renderers from renderedNodes: unreachable renderers were already
    // deleted above, so a `continue` here would leave their freed pointers
    // live in rl->renderers → UAF.
    QRhiResourceUpdateBatch* batch = rl->state.rhi->nextResourceUpdateBatch();
    if(!batch)
      qWarning("reconcileAllRenderLists: resource update batch pool exhausted");
    bool batchUsed = false;

    for(auto* node : rl->nodes)
    {
      if(batch
         && node->renderedNodes.find(rl.get()) == node->renderedNodes.end())
      {
        if(auto* rn = node->createRenderer(*rl))
        {
          rn->nodeId = node->nodeId;
          node->renderedNodes.emplace(rl.get(), rn);
          node->renderedNodesChanged();

          // Pass creation for individual edges is handled by
          // createPassForEdgeIfMissing after reconciliation, once all
          // renderers and RTs exist.
          if(qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
            fprintf(
                stderr, "GFX-RECONCILE initState node=%p rl=%p\n", (void*)node,
                (void*)rl.get());
          rn->initState(*rl, *batch);
          rn->checkForChanges();
          rn->materialChanged = true;
          rn->geometryChanged = true;
          rn->renderTargetSpecsChanged = false;

          // Seed downstream consumers with this newly-created renderer's
          // outputs so live-inserted scene producers (Camera, Environment,
          // Light) don't need a full stop/restart to take
          // effect. Default no-op for everything else.
          rn->seedInitialOutputs(*rl);

          batchUsed = true;
        }
      }
    }

    // 6. Pass creation is handled entirely by createPassForEdgeIfMissing
    //    in incrementalEdgeUpdate, after reconciliation completes and all
    //    renderers + RTs exist. No sweep needed here.

    // 7. Rebuild renderers vector from node order.
    //    Also sync change indices for ALL renderers (not just newly created)
    //    to prevent spurious rt_changed on the first render frame.
    //    Without this, existing renderers whose nodes received process()
    //    messages (via update_inputs) between reconciliation and rendering
    //    could have stale indices, triggering a full release+init in the
    //    rt_changed block — which destroys the feedback ISF's persistent textures.
    rl->renderers.clear();
    std::vector<score::gfx::Node*> validNodes;
    validNodes.reserve(rl->nodes.size());
    for(auto* node : rl->nodes)
    {
      auto rn_it = node->renderedNodes.find(rl.get());
      if(rn_it != node->renderedNodes.end())
      {
        validNodes.push_back(node);
        auto* rn = rn_it->second;
        rl->renderers.push_back(rn);

        // Sync change indices.
        //
        // This renderer is RETAINED: it already ran initState() in an earlier
        // build, so there is no spurious rt_changed to suppress here -- that
        // concern belongs to the freshly-created path above, which is why
        // syncRenderTargetIndex() exists. hasRenderTargetChanged() is
        // edge-triggered on an index, so checkForChanges() CONSUMES a pending
        // change; clearing the flag straight afterwards would throw away a
        // real render-target change and the new size would never reach the
        // target.
        rn->checkForChanges();
      }
    }
    rl->nodes = std::move(validNodes);

    // 8. Submit batch and notify output. `merge()` copies entries but
    // does NOT release the source batch, so we have to do it ourselves
    // — otherwise the 64-slot pool leaks one slot per reconcile.
    if(batchUsed)
    {
      if(rl->initialBatch())
      {
        rl->initialBatch()->merge(batch);
        batch->release();
      }
      else
      {
        rl->setInitialBatch(batch);
      }
    }
    else if(batch)
    {
      batch->release();
    }

    rl->output.onRendererChange();
  }
}

void Graph::retopologicalSort(RenderList& rl)
{
  // Save the output node (always first in the list)
  auto* outputNode = rl.nodes.front();

  rl.nodes.clear();
  rl.nodes.push_back(outputNode);
  graphwalk(rl.nodes, &m_warnedCycles);

  // Rebuild renderers vector from the new node order.
  // Only include nodes that actually have a renderer for this RenderList.
  // Nodes discovered by the graph walk but without renderers (e.g. just
  // added to the graph but not yet processed by reconcileAllRenderLists) are excluded
  // from both lists to prevent the render loop from asserting.
  rl.renderers.clear();
  std::vector<score::gfx::Node*> valid_nodes;
  valid_nodes.reserve(rl.nodes.size());
  for(auto* node : rl.nodes)
  {
    auto it = node->renderedNodes.find(&rl);
    if(it != node->renderedNodes.end())
    {
      valid_nodes.push_back(node);
      rl.renderers.push_back(it->second);
    }
  }
  rl.nodes = std::move(valid_nodes);
}

Graph::Graph() { }

Graph::~Graph()
{
  for(auto& renderer : m_renderers)
  {
    renderer->release();
  }

  for(auto out : m_outputs)
  {
    out->destroyOutput();
  }

  // Any OutputNode registered via addNode but not yet
  // promoted into m_outputs (e.g. preview outputs added via
  // createSingleRenderList without a subsequent createAllRenderLists)
  // would otherwise leak its swapchain / RPD on shutdown.
  for(auto* n : m_nodes)
  {
    if(auto* out = dynamic_cast<OutputNode*>(n))
    {
      if(!ossia::contains(m_outputs, out))
        out->destroyOutput();
    }
  }

  clearEdges();
}

void Graph::addNode(Node* n)
{
  m_nodes.push_back(n);
}

void Graph::removeNode(Node* n)
{
  ossia::remove_erase(m_nodes, n);
  // m_outputs holds raw pointers and is no longer rebuilt from scratch on
  // every topology change: createSingleRenderList adds to it directly, so a
  // node leaving has to leave it too or the clocks keep rendering a corpse.
  if(auto* out = dynamic_cast<OutputNode*>(n))
  {
    ossia::remove_erase(m_outputs, out);

    // And the render list built for it: RenderList keeps its output by
    // reference and in `nodes`, and ~RenderList calls
    // node->renderedNodes.erase(this) on each. Left in m_renderers it outlives
    // the node the device then frees, and createAllRenderLists() destroys it on
    // the next topology recompute - a SIGSEGV in the gfx tick.
    //
    // Erasing here runs ~RenderList while the node is still alive, which the
    // caller guarantees.
    std::erase_if(m_renderers, [out](const std::shared_ptr<RenderList>& rl) {
      return rl && &rl->output == out;
    });
  }
}

void Graph::clearEdges()
{
  for(auto edge : m_edges)
  {
    delete edge;
  }
  m_edges.clear();
  m_warnedCycles.clear();
}

void Graph::addEdge(Port* source, Port* sink, Process::CableType t)
{
  auto it = ossia::find_if(
      m_edges, [=](Edge* e) { return e->source == source && e->sink == sink; });

  if(it == m_edges.end())
  {
    m_edges.push_back(new Edge{source, sink, t});
  }
  else
  {
    if((*it)->type != t)
      m_warnedCycles.clear();
    (*it)->type = t;
#if defined(SCORE_DEBUG)
    qDebug() << "Tried to add edge between " << source << sink << "\n   ==> "
             << typeid(*source->node).name() << typeid(*sink->node).name();
#endif
  }
}

void Graph::removeEdge(Port* source, Port* sink)
{
  auto it = ossia::find_if(
      m_edges, [=](Edge* e) { return e->source == source && e->sink == sink; });
  if(it != m_edges.end())
  {
    delete *it;
    m_edges.erase(it);
    m_warnedCycles.clear();
  }
}

Edge* Graph::findEdge(Port* source, Port* sink)
{
  auto it = ossia::find_if(
      m_edges, [=](Edge* e) { return e->source == source && e->sink == sink; });
  return it != m_edges.end() ? *it : nullptr;
}

void Graph::releaseOutputRenderList(score::gfx::OutputNode& output)
{
  auto it = ossia::find_if(
      m_renderers, [rend = output.renderer()](const std::shared_ptr<RenderList>& r) {
        return r.get() == rend;
      });

  if(it != m_renderers.end())
  {
    std::shared_ptr<RenderList>& renderer = *it;
    if(renderer.get() == output.renderer())
    {
      renderer->release();
      renderer.reset();

      output.setRenderer({});
      it = m_renderers.erase(it);
    }
    else
    {
    }
  }
}

void Graph::destroyOutputRenderList(score::gfx::OutputNode& output)
{
  releaseOutputRenderList(output);

  output.destroyOutput();
  ossia::remove_erase(m_outputs, &output);
}

}
