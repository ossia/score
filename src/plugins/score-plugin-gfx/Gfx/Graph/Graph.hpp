#pragma once
#include <Process/Dataflow/CableData.hpp>

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <string>

#include <score_plugin_gfx_export.h>
namespace Gfx
{
class AssetTable;
}
namespace score::gfx
{
class OutputNode;
class Window;
/**
 * @brief Represents a graph of renderers.
 */
struct SCORE_PLUGIN_GFX_EXPORT Graph
{
  /**
   * @brief Create a render graph.
   */
  explicit Graph();

  ~Graph();

  /**
   * @brief Add a node to the graph.
   */
  void addNode(score::gfx::Node* n);

  /**
   * @brief Remove a node from the graph.
   */
  void removeNode(score::gfx::Node* n);

  /**
   * @brief Add an edge between two nodes.
   */
  void addEdge(Port* source, Port* sink, Process::CableType t, int32_t order = 0);

  /**
   * @brief Remove an edge between two nodes.
   */
  void removeEdge(Port* source, Port* sink);

  /// Live edge for a port pair, or null.
  Edge* findEdge(Port* source, Port* sink);

  /// Remove a node's renderers from all render lists.
  void removeNodeFromRenderLists(Node* node);

  /// Incrementally remove a non-output node: notify renderers of each
  /// edge being removed, delete edges from m_edges, release the node's
  /// renderers, retopological sort affected render lists, remove from m_nodes.
  void removeNodeAndEdges(Node* node);

  /// Called when an edge is removed from the graph.
  ///
  /// @param preserveSinks Optional set of sink Ports whose input render
  ///   target should be kept alive even if this edge was their only feed.
  ///   GfxContext::incrementalEdgeUpdate uses this to bridge the brief
  ///   "sink has 0 edges" window that appears during a mid-batch filter
  ///   insertion (A→B removed, A→F and F→B added in the same batch).
  ///   Without this, B's input RT would be destroyed and immediately
  ///   re-allocated with the same spec.
  void
  onEdgeRemoved(Edge& edge, const ossia::hash_set<const Port*>* preserveSinks = nullptr);

  /// For an added edge, update the sink renderer's input sampler
  /// to point to the (possibly new) render target texture.
  void updateSinkSampler(Edge& edge);

  /// Create missing passes and update samplers for ALL edges in ALL render lists.
  void createAllMissingPasses();
  void updateAllSinkSamplers();

  /// For an added edge, create the output pass on the source renderer
  /// if it exists but doesn't already have a pass for this edge.
  void createPassForEdgeIfMissing(Edge& edge);

  /// After all edges have been added/removed, reconcile all render lists:
  /// retopological sort, create renderers for newly-reachable nodes,
  /// create render targets and passes, remove unreachable nodes.
  void reconcileAllRenderLists();

  /// Nodes which stay as they are when nothing draws them anymore: their
  /// renderers and input targets wait for them to be connected again.
  /// Applied by the next reconcileAllRenderLists().
  void setKeptNodes(std::span<const Node* const> nodes);

  /**
   * @brief Remove all edges.
   */
  void clearEdges();

  /**
   * @brief For each output node, create the sequence of render events that will be called.
   */
  void createAllRenderLists(GraphicsApi graphicsApi);

  /**
   * @brief Create a sequence of render events for a single output node
   */
  void createSingleRenderList(score::gfx::OutputNode& node, GraphicsApi graphicsApi);

  /**
   * @brief Free the render list of an output node if any
   */
  void destroyOutputRenderList(score::gfx::OutputNode& node);

  /**
   * @brief Release + deregister the render list built against @p node's
   *        QRhi, leaving the output itself alone.
   *
   * This is the half of destroyOutputRenderList() that must run before an
   * output destroys its own device (live swapchain-flag / -format toggles).
   * Handed to outputs as OutputConfiguration::onReleaseRenderList.
   */
  void releaseOutputRenderList(score::gfx::OutputNode& node);

  /**
   * @brief Recreate the connections between renderers when edges changed.
   */
  void relinkGraph();

  /**
   * @brief True if the graph supports being driven by the screen vertical synchronization.
   */
  bool canDoVSync() const noexcept;

  /**
   * @brief Build render lists for outputs that lost or never got one.
   *
   * An output whose swapchain was not ready when the graph was built gets no
   * RenderList (initializeOutput does nothing when renderState() exists but
   * canRender() is false), and a createOutputRenderList that threw leaves it
   * renderer-less too. Both are invisible to every incremental path until
   * the next full rebuild. Called once per graph tick as a recovery.
   */
  void createMissingRenderLists();

  const std::vector<std::shared_ptr<RenderList>>& renderLists() const noexcept
  {
    return m_renderers;
  }

  std::span<OutputNode* const> outputs() const noexcept
  {
    return m_outputs;
  }

  /**
   * @brief Inject the session-wide AssetTable.
   *
   * GfxContext owns the AssetTable and calls this once at graph
   * construction. All RenderLists subsequently created by this
   * Graph receive the pointer via their constructor, so the
   * preprocessor can hit the content-hash cache when decoding
   * texture_source / buffer_resource payloads.
   *
   * Null is allowed (tests, early teardown) — consumers guard.
   */
  void setAssetTable(Gfx::AssetTable* a) noexcept { m_assetTable = a; }
  Gfx::AssetTable* assetTable() const noexcept { return m_assetTable; }

private:
  /// Re-run topological sort for a render list and rebuild renderer ordering.
  void retopologicalSort(RenderList& rl);

  void initializeOutput(OutputNode* output, GraphicsApi graphicsApi);
  void createOutputRenderList(OutputNode& output);
  void recreateOutputRenderList(OutputNode& output);
  std::shared_ptr<RenderList>
  createRenderList(OutputNode*, std::shared_ptr<RenderState> state);

  std::vector<std::shared_ptr<RenderList>> m_renderers;
  std::vector<std::shared_ptr<Window>> m_unused_windows;

  std::vector<score::gfx::Node*> m_nodes;
  std::vector<Edge*> m_edges;

  std::vector<OutputNode*> m_outputs;

  ossia::flat_set<const Node*> m_kept;

  // Session-wide decode cache. Non-owning; GfxContext owns the
  // actual AssetTable. May be null in tests or during teardown.
  Gfx::AssetTable* m_assetTable{};

  ossia::hash_set<std::string> m_warnedCycles;
};
}
