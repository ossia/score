// A scene mesh whose position stream is an upstream GPU buffer is copied into
// the preprocessor's arena, and follows that buffer when the producer swaps it
// for another behind the same mesh.
//
// The preprocessor keeps the upstream QRhiBuffer* in m_pendingGpuCopies and
// re-issues the copies every frame while the mesh fingerprint holds; the
// fingerprint mixes in each attribute buffer's identity, so a swap must force
// a rebuild that copies from the new buffer, and must stop copying from the
// old one, which the producer deletes.
//
// Phase 1 publishes a quad over the left half of the screen, phase 2 the same
// mesh (same stable_id) with its positions in a new buffer covering the right
// half, the old buffer deleteLater'd.
//
// The same holds when the producer keeps its buffer and changes what the mesh
// reads from it: a vertex count (PBR Mesh keeps its stable_id, CustomMesh
// resizes its buffer in place), or the attribute's byte offset. The copies are
// re-issued with the count, offset and stride they were queued with, so these
// must force a rebuild as well.
#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <atomic>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64;

QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

std::array<float, 24> quad(float x0, float x1)
{
  const float y0 = -0.8f, y1 = 0.8f;
  return {x0, y0, 0, 1, x1, y0, 0, 1, x1, y1, 0, 1,
          x0, y0, 0, 1, x1, y1, 0, 1, x0, y1, 0, 1};
}

std::shared_ptr<ossia::scene_state> makeState(
    QRhiBuffer* positions, int64_t version, int vertexCount = 6, int byteOffset = 0,
    int64_t byteSize = 24 * sizeof(float))
{
  auto posRes = std::make_shared<ossia::buffer_resource>();
  ossia::gpu_buffer_handle h;
  h.native_handle = positions;
  h.byte_size = byteSize;
  posRes->resource = h;
  posRes->dirty_index = version;

  ossia::mesh_primitive prim;
  prim.vertex_buffers.push_back(posRes);
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float4;
  a.buffer_index = 0;
  a.byte_offset = byteOffset;
  a.byte_stride = 16;
  a.rate = ossia::vertex_attribute::input_rate::per_vertex;
  prim.attributes.push_back(a);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = vertexCount;
  prim.stable_id = 0x5CA7E501u;
  prim.bounds = {{-1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = version;

  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::mesh_component_ptr(std::move(mesh)));
  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(root));

  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  st->version = version;
  st->dirty_index = version;
  return st;
}

struct GpuPosNode final : score::gfx::ProcessNode
{
  std::atomic<int> requestedPhase{1};
  // Written by the renderer, which only holds the node as const.
  mutable std::atomic<int> appliedPhase{0};

  GpuPosNode()
  {
    output.push_back(
        new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct GpuPosRenderer final : score::test::gfx::scene::SourceRenderer
{
  const GpuPosNode& self;
  QRhiBuffer* m_current{};

  explicit GpuPosRenderer(const GpuPosNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    const int want = self.requestedPhase.load();
    if(want == self.appliedPhase.load())
      return;
    const auto data = want == 1 ? quad(-0.9f, -0.1f) : quad(0.1f, 0.9f);
    auto* buf = r.state.rhi->newBuffer(
        QRhiBuffer::Static,
        score::gfx::compatibleBufferUsage(
            *r.state.rhi, QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer),
        sizeof(float) * data.size());
    buf->setName(want == 1 ? "gpu_pos_left" : "gpu_pos_right");
    if(!buf->create())
      qFatal("gpu position buffer: create() failed");
    res.uploadStaticBuffer(buf, data.data());
    if(m_current)
      m_current->deleteLater();
    m_current = buf;
    m_scene.state = makeState(buf, want);
    self.appliedPhase.store(want);
  }

  void release(score::gfx::RenderList& r) override
  {
    delete m_current;
    m_current = nullptr;
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
GpuPosNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GpuPosRenderer{*this};
}
}

TEST_CASE(
    "a scene mesh follows its GPU position buffer when the producer swaps it",
    "[gfx][scene][lifetime][gpu-attribute]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  bool built = false;
  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> l1{}, r1{}, l2{}, r2{};

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<GpuPosNode>();
    auto* producer = node.get();
    const int hn = p.addNode(std::move(node));
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus("syn-scene-gpu-pos.vs"), corpus("syn-scene-gpu-pos.fs"));
    if(hn < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    built = true;

    p.render(4);
    const auto img1 = p.readback(sink);
    if(!img1.valid())
    {
      err = "readback failed in phase 1";
      return;
    }
    l1 = img1.at(kSize / 4, kSize / 2);
    r1 = img1.at(3 * kSize / 4, kSize / 2);

    producer->requestedPhase.store(2);
    p.render(6);
    const auto img2 = p.readback(sink);
    if(!img2.valid())
    {
      err = "readback failed in phase 2";
      return;
    }
    l2 = img2.at(kSize / 4, kSize / 2);
    r2 = img2.at(3 * kSize / 4, kSize / 2);
  });

  if(skipped)
    SKIP("backend unavailable");

  INFO("backend=" << backend_name(api) << " error=" << err);
  INFO(
      "phase1 left g=" << int(l1[1]) << " right g=" << int(r1[1])
                       << " | phase2 left g=" << int(l2[1])
                       << " right g=" << int(r2[1]));
  REQUIRE(err.empty());
  REQUIRE(built);

  CHECK(l1[1] > 215);
  CHECK(r1[1] < 40);
  CHECK(l2[1] < 40);
  CHECK(r2[1] > 215);
}

namespace
{
// One position buffer holding the left quad, then the right one, kept for the
// whole run. Phase 1 reads the left quad; phase 2 changes what the mesh reads
// from the same buffer.
enum class LayoutChange
{
  // 12 vertices: both quads.
  VertexCount,
  // The attribute starts at the right quad.
  ByteOffset
};

struct GpuLayoutNode final : score::gfx::ProcessNode
{
  LayoutChange change{};
  std::atomic<int> requestedPhase{1};
  mutable std::atomic<int> appliedPhase{0};

  explicit GpuLayoutNode(LayoutChange c)
      : change{c}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct GpuLayoutRenderer final : score::test::gfx::scene::SourceRenderer
{
  const GpuLayoutNode& self;
  QRhiBuffer* m_buffer{};
  static constexpr int64_t kBytes = 48 * sizeof(float);

  explicit GpuLayoutRenderer(const GpuLayoutNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    const int want = self.requestedPhase.load();
    if(want == self.appliedPhase.load())
      return;
    if(!m_buffer)
    {
      std::array<float, 48> data{};
      const auto l = quad(-0.9f, -0.1f);
      const auto rq = quad(0.1f, 0.9f);
      std::copy(l.begin(), l.end(), data.begin());
      std::copy(rq.begin(), rq.end(), data.begin() + 24);
      m_buffer = r.state.rhi->newBuffer(
          QRhiBuffer::Static,
          score::gfx::compatibleBufferUsage(
              *r.state.rhi, QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer),
          kBytes);
      m_buffer->setName("gpu_pos_both");
      if(!m_buffer->create())
        qFatal("gpu position buffer: create() failed");
      res.uploadStaticBuffer(m_buffer, data.data());
    }
    if(want == 1)
      m_scene.state = makeState(m_buffer, want, 6, 0, kBytes);
    else if(self.change == LayoutChange::VertexCount)
      m_scene.state = makeState(m_buffer, want, 12, 0, kBytes);
    else
      m_scene.state = makeState(m_buffer, want, 6, 24 * sizeof(float), kBytes);
    self.appliedPhase.store(want);
  }

  void release(score::gfx::RenderList& r) override
  {
    delete m_buffer;
    m_buffer = nullptr;
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
GpuLayoutNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GpuLayoutRenderer{*this};
}
}

TEST_CASE(
    "a scene mesh follows a new vertex count or attribute offset in the same GPU "
    "buffer",
    "[gfx][scene][gpu-attribute]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto change = GENERATE(LayoutChange::VertexCount, LayoutChange::ByteOffset);
  CAPTURE(backend_name(api), int(change));

  bool built = false;
  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> l1{}, r1{}, l2{}, r2{};

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<GpuLayoutNode>(change);
    auto* producer = node.get();
    const int hn = p.addNode(std::move(node));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster
        = p.addRaster(corpus("syn-scene-gpu-pos.vs"), corpus("syn-scene-gpu-pos.fs"));
    if(hn < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    built = true;

    p.render(4);
    const auto img1 = p.readback(sink);
    if(!img1.valid())
    {
      err = "readback failed in phase 1";
      return;
    }
    l1 = img1.at(kSize / 4, kSize / 2);
    r1 = img1.at(3 * kSize / 4, kSize / 2);

    producer->requestedPhase.store(2);
    p.render(6);
    const auto img2 = p.readback(sink);
    if(!img2.valid())
    {
      err = "readback failed in phase 2";
      return;
    }
    l2 = img2.at(kSize / 4, kSize / 2);
    r2 = img2.at(3 * kSize / 4, kSize / 2);
  });

  if(skipped)
    SKIP("backend unavailable");

  INFO("backend=" << backend_name(api) << " error=" << err);
  INFO(
      "phase1 left g=" << int(l1[1]) << " right g=" << int(r1[1])
                       << " | phase2 left g=" << int(l2[1])
                       << " right g=" << int(r2[1]));
  REQUIRE(err.empty());
  REQUIRE(built);

  CHECK(l1[1] > 215);
  CHECK(r1[1] < 40);
  // Both quads with the new count; the right one alone from the new offset.
  if(change == LayoutChange::VertexCount)
    CHECK(l2[1] > 215);
  else
    CHECK(l2[1] < 40);
  CHECK(r2[1] > 215);
}
