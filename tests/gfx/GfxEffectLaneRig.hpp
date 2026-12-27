#pragma once
// What comes in and out of the nodes that hand geometries and scenes over: a
// producer of what the test sets, and a node that notes what it is handed.
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>

namespace score::test::gfx
{
struct DataOnlyRenderer : score::gfx::NodeRenderer
{
  using NodeRenderer::NodeRenderer;
  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }
  void release(score::gfx::RenderList&) override { m_initialized = false; }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }

  template <typename F>
  static void withSink(score::gfx::RenderList& r, score::gfx::Edge& edge, F&& f)
  {
    const auto& node = *edge.sink->node;
    auto rn = node.renderedNodes.find(&r);
    auto it = std::find(node.input.begin(), node.input.end(), edge.sink);
    if(rn != node.renderedNodes.end())
      f(*rn->second, int32_t(it - node.input.begin()));
  }
};

//! Sends what it has in every frame, as the producers of the library do.
struct ProducerNode final : score::gfx::ProcessNode
{
  ossia::geometry_spec geometry;
  ossia::scene_spec scene;
  std::optional<ossia::transform3d> transform;
  // The geometry filters do not say who they are.
  bool anonymous{};

  ProducerNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }

  struct Renderer final : DataOnlyRenderer
  {
    const ProducerNode& n;
    explicit Renderer(const ProducerNode& n)
        : DataOnlyRenderer{n}
        , n{n}
    {
    }
    void runInitialPasses(
        score::gfx::RenderList& r, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
        score::gfx::Edge& edge) override
    {
      withSink(r, edge, [&](NodeRenderer& sink, int32_t port) {
        if(n.scene.state)
          sink.process(port, n.scene, edge.source);
        else if(n.geometry.meshes)
          sink.process(port, n.geometry, n.anonymous ? nullptr : edge.source);
        if(n.transform)
          sink.process(port, *n.transform);
      });
    }
  };
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override
  {
    return new Renderer{*this};
  }
};

//! Notes what it is handed, and hands it over.
struct RecorderNode final : score::gfx::ProcessNode
{
  struct Seen
  {
    ossia::geometry_spec geometry;
    ossia::scene_spec scene;
    std::optional<ossia::transform3d> transform;
    int renderers{};
    // Frames that had something, whatever drew them.
    int frames{};
  };
  std::shared_ptr<Seen> seen = std::make_shared<Seen>();

  RecorderNode()
  {
    input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }

  struct Renderer final : DataOnlyRenderer
  {
    std::shared_ptr<Seen> seen;
    explicit Renderer(const RecorderNode& n)
        : DataOnlyRenderer{n}
        , seen{n.seen}
    {
      seen->renderers++;
    }
    void process(int32_t, const ossia::geometry_spec& v, const void*) override
    {
      seen->geometry = v;
      seen->scene = {};
    }
    void process(int32_t, const ossia::scene_spec& v, const void*) override
    {
      seen->geometry = {};
      seen->scene = v;
    }
    void process(int32_t, const ossia::transform3d& v) override { seen->transform = v; }
    void runInitialPasses(
        score::gfx::RenderList& r, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
        score::gfx::Edge& edge) override
    {
      if(seen->scene.state
         || (seen->geometry.meshes && !seen->geometry.meshes->meshes.empty()))
        seen->frames++;
      withSink(r, edge, [&](NodeRenderer& sink, int32_t port) {
        if(seen->scene.state)
          sink.process(port, seen->scene, edge.source);
        else
          sink.process(port, seen->geometry, edge.source);
      });
    }
  };
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override
  {
    return new Renderer{*this};
  }
};

//! A square of side 1 around (x, 0).
inline ossia::geometry_spec square(float x)
{
  const float l = x - 0.5f, r = x + 0.5f, b = -0.5f, t = 0.5f;
  const float quad[18] = {l, b, 0, r, b, 0, r, t, 0, l, b, 0, r, t, 0, l, t, 0};
  std::shared_ptr<void> data(new float[18], std::default_delete<float[]>());
  std::copy_n(quad, 18, static_cast<float*>(data.get()));

  ossia::geometry g;
  g.vertices = 6;
  g.topology = ossia::geometry::triangles;
  g.cull_mode = ossia::geometry::none;
  g.front_face = ossia::geometry::counter_clockwise;
  g.buffers.push_back(
      {.data = ossia::geometry::cpu_buffer{std::move(data), sizeof(quad)}});
  g.bindings.push_back({.byte_stride = 3 * sizeof(float)});
  g.input.push_back({.buffer = 0, .byte_offset = 0});
  ossia::geometry::attribute attr;
  attr.binding = 0;
  attr.location = 0;
  attr.format = ossia::geometry::attribute::float3;
  attr.semantic = ossia::attribute_semantic::position;
  g.attributes.push_back(attr);

  ossia::geometry_spec res;
  res.meshes = std::make_shared<ossia::mesh_list>();
  res.meshes->meshes.push_back(std::move(g));
  res.meshes->dirty_index = 1;
  res.filters = std::make_shared<ossia::geometry_filter_list>();
  return res;
}
}
