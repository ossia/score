#include <Gfx/Graph/EffectLaneNode.hpp>
#include <Gfx/Graph/MergeGeometriesNode.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_flat_map.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <algorithm>
#include <memory>
#include <optional>

namespace score::gfx
{
namespace
{
//! What one producer sent last.
struct Content
{
  ossia::geometry_spec geometry;
  ossia::scene_spec scene;
  std::optional<ossia::transform3d> transform;

  bool operator==(const Content& other) const noexcept
  {
    return geometry == other.geometry && scene.state == other.scene.state;
  }
  explicit operator bool() const noexcept { return geometry.meshes || scene.state; }

  ossia::scene_spec asScene() const
  {
    if(scene.state)
      return scene;
    auto res = ossia::wrap_geometry_as_scene(geometry);
    return transform ? transformedScene(res, *transform) : res;
  }
};
}

struct RenderedEffectLaneNode final : NodeRenderer
{
  using Key = std::pair<int32_t, const void*>;
  const EffectLaneNode& m_node;
  ossia::small_flat_map<Key, Content, 4> m_inputs;
  // The producer that a transform is for sends it right after its geometry.
  std::array<Key, 2> m_lastInput{};

  // The inputs to hand over, from the first to the last.
  ossia::small_vector<const Content*, 4> m_selected;

  // Several geometries: Merge Geometries knows how.
  MergeGeometriesNode m_mergeNode;
  std::unique_ptr<NodeRenderer> m_merge;
  int m_mergeInputs{};

  // As soon as there is a scene among them, all are.
  ossia::small_vector<std::pair<Content, int64_t>, 4> m_mergedFrom;
  Content m_merged;

  struct Delivered
  {
    bool geometry{};
    bool transformed{};
  };
  ossia::small_flat_map<const Edge*, Delivered, 2> m_delivered;

  explicit RenderedEffectLaneNode(const EffectLaneNode& n)
      : NodeRenderer{n}
      , m_node{n}
  {
  }

  void init(RenderList& r, QRhiResourceUpdateBatch& res) override { initState(r, res); }

  void initState(RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    m_merge.reset(m_mergeNode.createRenderer(r));
    m_merge->init(r, res);
    m_initialized = true;
  }

  void release(RenderList& r) override { releaseState(r); }

  void releaseState(RenderList& r) override
  {
    if(m_merge)
      m_merge->release(r);
    m_merge.reset();
    m_mergeInputs = 0;
    m_inputs.clear();
    m_selected.clear();
    m_mergedFrom.clear();
    m_merged = {};
    m_delivered.clear();
    m_initialized = false;
  }

  Content& input(int32_t port, const void* source)
  {
    const Key key{port, source};
    m_lastInput[port] = key;
    return m_inputs[key];
  }

  void process(
      int32_t port, const ossia::geometry_spec& v, const void* source) override
  {
    if(port != 0 && port != 1)
      return;
    auto& in = input(port, source);
    in.geometry = v;
    in.scene = {};
  }
  void
  process(int32_t port, const ossia::scene_spec& v, const void* source) override
  {
    if(port != 0 && port != 1)
      return;
    input(port, source) = Content{.geometry = {}, .scene = v, .transform = {}};
  }
  void process(int32_t port, const ossia::transform3d& v) override
  {
    if(port != 0 && port != 1)
      return;
    if(auto it = m_inputs.find(m_lastInput[port]); it != m_inputs.end())
      it->second.transform = v;
  }

  void removeInputEdge(RenderList& r, Edge& edge) override
  {
    const auto& ports = edge.sink->node->input;
    const auto it = std::find(ports.begin(), ports.end(), edge.sink);
    m_selected.clear();
    const auto port = int32_t(it - ports.begin());
    if(!m_inputs.erase(Key{port, edge.source}))
      m_inputs.erase(Key{port, nullptr});
    NodeRenderer::removeInputEdge(r, edge);
  }

  void select()
  {
    m_selected.clear();
    const auto add = [&](int port) {
      const auto addFrom = [&](const void* source) {
        const auto it = m_inputs.find(Key{port, source});
        if(it != m_inputs.end() && it->second)
          m_selected.push_back(&it->second);
        return it != m_inputs.end();
      };
      const auto& edges = m_node.input[port]->edges;
      const auto named = ossia::count_if(edges, [&](const Edge* e) {
        return addFrom(e->source);
      });
      // Not every producer says which one it is.
      if(named < std::ssize(edges))
        addFrom(nullptr);
    };
    if(m_node.selection == EffectLaneNode::Base
       || m_node.selection == EffectLaneNode::Both)
      add(0);
    if(m_node.selection == EffectLaneNode::Lane
       || m_node.selection == EffectLaneNode::Both)
      add(1);
  }

  bool selectedAreGeometries() const noexcept
  {
    return m_selected.size() <= MergeGeometriesNode::kMaxInputs
           && ossia::all_of(m_selected, [](auto* c) { return !c->scene.state; });
  }

  void update(RenderList& r, QRhiResourceUpdateBatch& res, Edge*) override
  {
    select();
    if(m_selected.size() < 2)
      return;

    if(selectedAreGeometries())
    {
      const int n = int(m_selected.size());
      for(int i = 0; i < n; i++)
      {
        m_merge->process(i, m_selected[i]->geometry, nullptr);
        m_merge->process(i, m_selected[i]->transform.value_or(ossia::transform3d{}));
      }
      for(int i = n; i < m_mergeInputs; i++)
        m_merge->process(i, ossia::geometry_spec{}, nullptr);
      m_mergeInputs = n;
      m_merge->update(r, res, nullptr);
    }
    else if(!std::equal(
                m_selected.begin(), m_selected.end(), m_mergedFrom.begin(),
                m_mergedFrom.end(), [](const Content* c, const auto& from) {
      return *c == from.first && version(*c) == from.second
             && sameTransform(c->transform, from.first.transform);
    }))
    {
      m_mergedFrom.clear();
      ossia::small_vector<ossia::scene_spec, 4> scenes;
      for(auto* c : m_selected)
      {
        m_mergedFrom.emplace_back(*c, version(*c));
        scenes.push_back(c->asScene());
      }
      m_merged.scene = ossia::merge_scenes({scenes.data(), scenes.size()});
    }
  }

  static int64_t version(const Content& c) noexcept
  {
    return c.scene.state      ? c.scene.state->version
           : c.geometry.meshes ? c.geometry.meshes->dirty_index
                               : -1;
  }

  static bool sameTransform(
      const std::optional<ossia::transform3d>& a,
      const std::optional<ossia::transform3d>& b) noexcept
  {
    return a.has_value() == b.has_value()
           && (!a || std::ranges::equal(a->matrix, b->matrix));
  }

  void runInitialPasses(
      RenderList& r, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
      Edge& edge) override
  {
    if(m_selected.size() > 1 && selectedAreGeometries())
    {
      if(auto it = m_delivered.find(&edge);
         it != m_delivered.end() && it->second.transformed)
        deliver(r, edge, {});
      m_merge->runInitialPasses(r, commands, res, edge);
      m_delivered[&edge] = {.geometry = true, .transformed = false};
      return;
    }
    static const Content nothing{
        .geometry
        = {std::make_shared<ossia::mesh_list>(),
           std::make_shared<ossia::geometry_filter_list>()},
        .scene = {},
        .transform = {}};
    deliver(
        r, edge,
        m_selected.empty()       ? nothing
        : m_selected.size() == 1 ? *m_selected[0]
                                 : m_merged);
  }

  void deliver(RenderList& r, const Edge& edge, const Content& c)
  {
    if(!edge.sink || !edge.sink->node)
      return;
    const auto& node = *edge.sink->node;
    const auto rn = node.renderedNodes.find(&r);
    const auto port = std::find(node.input.begin(), node.input.end(), edge.sink);
    if(rn == node.renderedNodes.end() || port == node.input.end())
      return;
    auto& sink = *rn->second;
    const auto idx = int32_t(port - node.input.begin());

    auto& last = m_delivered[&edge];
    if(c.scene.state)
    {
      // The first geometry of a scene replaces the one before it, but a scene
      // without any would leave it there.
      if(last.geometry)
        sink.process(idx, ossia::geometry_spec{}, edge.source);
      sink.process(idx, c.scene, edge.source);
    }
    else
    {
      sink.process(idx, c.geometry, edge.source);
    }
    if(c.transform || last.transformed)
      sink.process(idx, c.transform.value_or(ossia::transform3d{}));
    last = {!c.scene.state, c.transform.has_value()};
  }

  void runRenderPass(RenderList&, QRhiCommandBuffer&, Edge&) override { }
  void removeOutputPass(RenderList&, Edge& edge) override { m_delivered.erase(&edge); }
};

EffectLaneNode::EffectLaneNode()
{
  input.push_back(new Port{this, {}, Types::Geometry, {}});
  input.push_back(new Port{this, {}, Types::Geometry, {}});
  input.push_back(new Port{this, &selection, Types::Int, {}});
  output.push_back(new Port{this, {}, Types::Geometry, {}});
}

EffectLaneNode::~EffectLaneNode() = default;

void EffectLaneNode::process(int32_t port, const ossia::value& v)
{
  if(port != 2)
    return ProcessNode::process(port, v);
  if(const int s = std::clamp(ossia::convert<int>(v), int(Base), int(Nothing));
     s != selection)
  {
    selection = s;
    materialChange();
  }
}

NodeRenderer* EffectLaneNode::createRenderer(RenderList&) const noexcept
{
  return new RenderedEffectLaneNode{*this};
}
}
