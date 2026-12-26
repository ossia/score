#pragma once
// A geometry producer for the auxiliary tests: a viewport-covering triangle and an
// `items` auxiliary of `count` vec4 published at `offset` inside one fixed
// 4096-byte GPU buffer, the way ScenePreprocessor publishes its grown
// buckets. Changing `count` or `offset` republishes the same buffer handle
// with a new range; item i holds (i + 1, 0, 0, 0).
// With `meshes` = 2 the geometry is two meshes instead, one triangle around
// clip-space (-0.5, 0) and one around (0.5, 0), each publishing `items`.
// With `uniform` the buffer is a uniform buffer.
// Without `publishItems` the geometry carries no `items` auxiliary at all.
// With `inPlace` a change is written into the geometry already published
// (the same mesh list, no buffer flagged dirty), as the CSF fast path does,
// instead of publishing a new one: consumers see no geometry change.
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <algorithm>
#include <vector>

namespace aux_range
{
struct AuxProducerNode final : score::gfx::ProcessNode
{
  static constexpr int kCapacity = 4096;
  int count{24};
  int offset{0};
  int meshes{1};
  bool uniform{false};
  bool publishItems{true};
  bool inPlace{false};

  AuxProducerNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }

  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override;
};

struct AuxProducerRenderer final : score::gfx::NodeRenderer
{
  const AuxProducerNode& node;
  QRhiBuffer* pos{};
  QRhiBuffer* halves[2]{};
  QRhiBuffer* items{};
  ossia::geometry_spec m_spec;
  int m_count{-1};
  int m_offset{-1};
  bool m_publishItems{true};

  explicit AuxProducerRenderer(const AuxProducerNode& n)
      : NodeRenderer{n}
      , node{n}
  {
  }

  void publish()
  {
    m_spec.meshes = std::make_shared<ossia::mesh_list>();
    if(node.meshes == 2)
      for(auto* half : halves)
        m_spec.meshes->meshes.push_back(mesh(half));
    else
      m_spec.meshes->meshes.push_back(mesh(pos));
    published();
  }

  void published()
  {
    m_count = node.count;
    m_offset = node.offset;
    m_publishItems = node.publishItems;
  }

  ossia::geometry::auxiliary_buffer itemsAuxiliary() const
  {
    return {
        .name = "items",
        .buffer = 1,
        .byte_offset = node.offset,
        .byte_size = node.count * 16};
  }

  // The change written into the published meshes themselves.
  void updateInPlace()
  {
    for(auto& g : m_spec.meshes->meshes)
    {
      auto it = std::find_if(g.auxiliary.begin(), g.auxiliary.end(), [](const auto& a) {
        return a.name == "items";
      });
      if(!node.publishItems)
      {
        if(it != g.auxiliary.end())
          g.auxiliary.erase(it);
      }
      else if(it == g.auxiliary.end())
        g.auxiliary.push_back(itemsAuxiliary());
      else
      {
        it->byte_offset = node.offset;
        it->byte_size = node.count * 16;
      }
    }
    published();
  }

  ossia::geometry mesh(QRhiBuffer* pos) const
  {
    ossia::geometry g;
    g.vertices = 3;
    g.topology = ossia::geometry::triangles;
    g.cull_mode = ossia::geometry::none;
    g.front_face = ossia::geometry::counter_clockwise;
    g.buffers.push_back({.data = ossia::geometry::gpu_buffer{pos, 3 * 16}});
    g.buffers.push_back(
        {.data = ossia::geometry::gpu_buffer{items, AuxProducerNode::kCapacity}});
    g.bindings.push_back({.byte_stride = 16});
    ossia::geometry::attribute a_pos;
    a_pos.binding = 0;
    a_pos.location = 0;
    a_pos.format = ossia::geometry::attribute::float4;
    a_pos.semantic = ossia::attribute_semantic::position;
    g.attributes.push_back(a_pos);
    g.input.push_back({.buffer = 0, .byte_offset = 0});
    if(node.publishItems)
      g.auxiliary.push_back(itemsAuxiliary());
    return g;
  }

  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    auto& rhi = *renderer.state.rhi;
    pos = rhi.newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, 3 * 16);
    pos->setName("aux_range.pos");
    pos->create();
    items = node.uniform
                ? rhi.newBuffer(
                      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                      AuxProducerNode::kCapacity)
                : rhi.newBuffer(
                      QRhiBuffer::Static,
                      QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
                      AuxProducerNode::kCapacity);
    items->setName("aux_range.items");
    items->create();

    const float tri[12] = {-1.f, -1.f, 0.f, 1.f, 3.f, -1.f, 0.f, 1.f, -1.f, 3.f, 0.f, 1.f};
    res.uploadStaticBuffer(pos, 0, sizeof(tri), tri);
    const float sides[2][12]
        = {{-1.f, -1.f, 0.f, 1.f, 0.f, -1.f, 0.f, 1.f, -1.f, 1.5f, 0.f, 1.f},
           {1.f, -1.f, 0.f, 1.f, 0.f, -1.f, 0.f, 1.f, 1.f, 1.5f, 0.f, 1.f}};
    for(int k = 0; k < 2; k++)
    {
      halves[k] = rhi.newBuffer(
          QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
          3 * 16);
      halves[k]->setName("aux_range.half");
      halves[k]->create();
      res.uploadStaticBuffer(halves[k], 0, sizeof(sides[k]), sides[k]);
    }
    std::vector<float> v(AuxProducerNode::kCapacity / 4, 0.f);
    for(int i = 0; i < AuxProducerNode::kCapacity / 16; i++)
      v[i * 4] = float(i + 1);
    if(node.uniform)
      res.updateDynamicBuffer(items, 0, AuxProducerNode::kCapacity, v.data());
    else
      res.uploadStaticBuffer(items, 0, AuxProducerNode::kCapacity, v.data());
    publish();
    m_initialized = true;
  }

  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
    if(node.count == m_count && node.offset == m_offset
       && node.publishItems == m_publishItems)
      return;
    if(node.inPlace && m_spec.meshes)
      updateInPlace();
    else
      publish();
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    auto* sink = edge.sink;
    if(edge.source != node.output[0] || !m_spec.meshes || !sink || !sink->node)
      return;
    auto rn_it = sink->node->renderedNodes.find(&renderer);
    if(rn_it == sink->node->renderedNodes.end())
      return;
    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;
    rn_it->second->process(int(it - sink->node->input.begin()), m_spec, edge.source);
  }

  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList& r) override
  {
    for(auto** b : {&pos, &halves[0], &halves[1], &items})
    {
      if(*b)
        r.releaseBuffer(*b);
      *b = nullptr;
    }
    m_spec = {};
    m_initialized = false;
  }
};

inline score::gfx::NodeRenderer*
AuxProducerNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new AuxProducerRenderer{*this};
}
}
