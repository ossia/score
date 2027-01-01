// Scene meshes whose vertices live in GPU buffers something else writes.
//
// The Scene Preprocessor copies such a mesh into its arena every frame, and
// nothing tells it when the buffer's contents change. Its bottom level is
// therefore brought up to date every frame: refitted when only the positions
// are on the GPU (the triangles are the same), rebuilt when the indices are
// too.
//
// A producer publishes one quad whose positions (and, in the second run,
// indices) are QRhi buffers, and rewrites them in place between frames
// without publishing anything; then replaces the buffer. The picture has to
// follow, and the counters say how.
//
// A producer that says when it writes its buffers
// (RenderList::noteBufferContent) is refitted in those frames only.
#include "GfxSceneRt.hpp"

#include <Gfx/Graph/BufferWriteSerial.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

// Four corners of a square of half side 0.4 around (cx, cy), vec4 each.
std::vector<float> corners(float cx, float cy)
{
  const float h = 0.4f;
  return {cx - h, cy - h, 0, 1, cx + h, cy - h, 0, 1, cx + h, cy + h, 0, 1, cx - h, cy + h, 0, 1};
}
// The same as six vertices, two triangles.
std::vector<float> soup(float cx, float cy)
{
  const auto c = corners(cx, cy);
  std::vector<float> out;
  for(int i : {0, 1, 2, 0, 2, 3})
    out.insert(out.end(), c.begin() + i * 4, c.begin() + i * 4 + 4);
  return out;
}

struct GpuMeshNode final : score::gfx::ProcessNode
{
  // Indexed: four vertices and an index buffer, both on the GPU. Otherwise
  // six vertices on the GPU and no indices.
  bool indexed{};
  std::vector<float> positions;
  std::vector<uint32_t> indices{0, 1, 2, 0, 2, 3};
  // Bumped by the test: the buffers are rewritten where they are, and
  // nothing is published.
  int64_t content{1};
  // Bumped by the test: new buffers, and a new scene state.
  int64_t buffers{1};
  // The producer says when it writes its buffers.
  bool vouches{};

  explicit GpuMeshNode(bool withIndices)
      : indexed{withIndices}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct GpuMeshRenderer final : scene::SourceRenderer
{
  const GpuMeshNode& self;
  QRhiBuffer* m_positions{};
  QRhiBuffer* m_indices{};
  int64_t m_content{-1};
  int64_t m_buffers{-1};

  explicit GpuMeshRenderer(const GpuMeshNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  std::shared_ptr<ossia::scene_state> state(int64_t version) const
  {
    const auto resource = [&](QRhiBuffer* buf, int64_t bytes) {
      auto res = std::make_shared<ossia::buffer_resource>();
      ossia::gpu_buffer_handle h;
      h.native_handle = buf;
      h.byte_size = bytes;
      res->resource = h;
      res->dirty_index = version;
      return res;
    };
    ossia::mesh_primitive prim;
    prim.vertex_buffers.push_back(
        resource(m_positions, int64_t(self.positions.size() * sizeof(float))));
    ossia::vertex_attribute a;
    a.semantic = ossia::attribute_semantic::position;
    a.format = ossia::vertex_format::float4;
    a.buffer_index = 0;
    a.byte_offset = 0;
    a.byte_stride = 16;
    a.rate = ossia::vertex_attribute::input_rate::per_vertex;
    prim.attributes.push_back(a);
    prim.topology = ossia::primitive_topology::triangles;
    prim.vertex_count = uint32_t(self.positions.size() / 4);
    if(m_indices)
    {
      prim.index_buffer
          = resource(m_indices, int64_t(self.indices.size() * sizeof(uint32_t)));
      prim.index_type = ossia::index_format::uint32;
      prim.index_count = uint32_t(self.indices.size());
    }
    prim.stable_id = 0xD1A0001u;
    prim.bounds = {{-2.f, -2.f, 0.f}, {2.f, 2.f, 0.f}};
    auto mesh = std::make_shared<ossia::mesh_component>();
    mesh->primitives.push_back(std::move(prim));
    mesh->bounds = mesh->primitives[0].bounds;
    mesh->dirty_index = version;
    return makeScene({{mesh, {0.f, 0.f, 0.f}}}, {}, version);
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*) override
  {
    const quint32 positionBytes = quint32(self.positions.size() * sizeof(float));
    const quint32 indexBytes = quint32(self.indices.size() * sizeof(uint32_t));
    if(m_buffers != self.buffers)
    {
      // New buffers; the old ones may still be read by this frame's slot.
      forget();
      if(m_positions)
        m_positions->deleteLater();
      if(m_indices)
        m_indices->deleteLater();
      m_indices = nullptr;
      m_positions = r.state.rhi->newBuffer(
          QRhiBuffer::Static, QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer,
          positionBytes);
      m_positions->setName("GpuMeshNode::positions");
      m_positions->create();
      res.uploadStaticBuffer(m_positions, self.positions.data());
      if(self.indexed)
      {
        m_indices = r.state.rhi->newBuffer(
            QRhiBuffer::Static, QRhiBuffer::IndexBuffer | QRhiBuffer::StorageBuffer,
            indexBytes);
        m_indices->setName("GpuMeshNode::indices");
        m_indices->create();
        res.uploadStaticBuffer(m_indices, self.indices.data());
      }
      m_buffers = self.buffers;
      m_content = self.content;
      m_scene.state = state(self.buffers);
      note();
    }
    else if(m_content != self.content)
    {
      // In place: the scene state is the one already published.
      res.uploadStaticBuffer(m_positions, 0, positionBytes, self.positions.data());
      if(m_indices)
        res.uploadStaticBuffer(m_indices, 0, indexBytes, self.indices.data());
      m_content = self.content;
      note();
    }
  }

  void note() const
  {
    if(!self.vouches)
      return;
    score::gfx::RenderList::noteBufferContent(m_positions);
    score::gfx::RenderList::noteBufferContent(m_indices);
  }
  // The buffers are not freed through RenderList::releaseBuffer.
  void forget() const
  {
    score::gfx::RenderList::forgetBufferContent(m_positions);
    score::gfx::RenderList::forgetBufferContent(m_indices);
  }

  void releaseState(score::gfx::RenderList& r) override { release(r); }
  void release(score::gfx::RenderList& r) override
  {
    forget();
    delete m_positions;
    delete m_indices;
    m_positions = nullptr;
    m_indices = nullptr;
    m_buffers = -1;
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
GpuMeshNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GpuMeshRenderer{*this};
}

struct Phase
{
  ReadbackImage img;
  NodeStats node;
  SceneStats scene;
  uint64_t tlasBuilds{};
  uint64_t sceneSerial{};
  const void* meshList{};
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
  std::vector<std::string> validation;
};

Out run(bool indexed, bool vouches = false)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    GfxPipeline p;
    auto source = std::make_unique<GpuMeshNode>(indexed);
    source->vouches = vouches;
    source->positions = indexed ? corners(-1.f, 0.f) : soup(-1.f, 0.f);
    auto* mesh = source.get();
    const int sceneIdx = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rtn-camera.rt"));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    const auto grab = [&](const std::string& name) {
      Phase ph;
      ph.img = p.readback(sink);
      ph.node = rtStats(*p.isf(node));
      ph.scene = sceneStats(*p.isf(node));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
      if(const auto tlas = publishedTlas(*p.isf(node)))
      {
        ph.tlasBuilds = tlas->builds;
        ph.sceneSerial = tlas->sceneSerial;
      }
#endif
      if(auto* r = rtRenderer(*p.isf(node)))
        ph.meshList = r->geometry.meshes.get();
      out.phase[name] = std::move(ph);
    };

    p.render(4);
    grab("first");

    // Frames in which nothing is written.
    p.render(5);
    grab("still");

    // The buffer is rewritten where it is: the square is on the right.
    mesh->positions = indexed ? corners(1.f, 0.f) : soup(1.f, 0.f);
    mesh->content++;
    p.render(3);
    grab("rewritten");

    if(indexed)
    {
      // The indices are rewritten where they are: only the first triangle,
      // twice. The upper left half of the square is gone.
      mesh->indices = {0, 1, 2, 0, 1, 2};
      mesh->content++;
      p.render(3);
      grab("reindexed");
      mesh->indices = {0, 1, 2, 0, 2, 3};
    }

    // New buffers, a new scene state: the square is at the top.
    mesh->positions = indexed ? corners(0.f, 1.f) : soup(0.f, 1.f);
    mesh->buffers++;
    p.render(3);
    grab("replaced");
  });
  out.validation = MessageCapture::validationMessages();
  return out;
}

const Out& required(bool indexed, bool vouches = false)
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Out plain = run(false);
  static const Out withIndices = run(true);
  static const Out vouched = run(false, true);
  static const Out vouchedWithIndices = run(true, true);
  const Out& out = vouches ? (indexed ? vouchedWithIndices : vouched)
                           : (indexed ? withIndices : plain);
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  return out;
}

const Phase& phase(const Out& out, const char* name)
{
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  INFO("refusal: " << it->second.node.refusal);
  REQUIRE(it->second.node.refusal.empty());
  REQUIRE(it->second.img.valid());
  return it->second;
}

void expect(const ReadbackImage& img, double x, double y, const RGBA& colour)
{
  const RGBA got = at(img, x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(colour));
  CHECK(close(got, colour));
}

void expectSquare(const ReadbackImage& img, double cx, double cy)
{
  expect(img, cx, cy, kRed);
  expect(img, cx - 0.3, cy - 0.3, kRed);
  expect(img, cx + 0.3, cy + 0.3, kRed);
  expect(img, cx - 0.3, cy + 0.3, kRed);
  expect(img, cx + 0.3, cy - 0.3, kRed);
}
}

TEST_CASE(
    "scene TLAS: a mesh whose positions are a GPU buffer is refitted every frame",
    "[gfx][rt][scene][dynamic][vulkan]")
{
  // With a Qt whose QRhi tracks buffer writes there is no such producer: QRhi
  // sees the uploads of the one that says nothing, and the mesh behaves as in
  // the "says when it writes" cases below, which then run for it too.
  if(score::gfx::qrhiHasBufferWriteSerial<>)
    SKIP("QRhi tracks the writes of every buffer in this build");
  const Out& out = required(false);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  expectSquare(first.img, -1., 0.);
  expect(first.img, 1., 0., kMiss);
  expect(first.img, 0., 1., kMiss);

  // Built once, in the frame it appeared; refitted in every frame since,
  // whether or not anything was written: nothing says when.
  CHECK(first.scene.blasCount == 1);
  CHECK(first.scene.blasBuilds == 1);
  CHECK(first.scene.blasRefits >= 2);
  CHECK(still.scene.blasBuilds == 1);
  CHECK(still.scene.blasRefits == first.scene.blasRefits + 5);
  // Each time from a copy of the positions and of the indices.
  CHECK(still.scene.copies == first.scene.copies + 10);
  // The top level is built again over the refitted bottom level.
  CHECK(still.tlasBuilds == first.tlasBuilds + 5);
  CHECK(still.meshList == first.meshList);
  // What is traced may have changed in each of them.
  CHECK(still.sceneSerial == first.sceneSerial + 5);
  expectSquare(still.img, -1., 0.);

  // Rewritten in place, nothing published: the picture follows.
  const Phase& rewritten = phase(out, "rewritten");
  expectSquare(rewritten.img, 1., 0.);
  expect(rewritten.img, -1., 0., kMiss);
  CHECK(rewritten.meshList == still.meshList);
  CHECK(rewritten.scene.blasBuilds == 1);
  CHECK(rewritten.scene.blasRefits == still.scene.blasRefits + 3);

  // Another buffer, published: the same mesh in the same place of the arena,
  // with the same triangles. Still the one bottom level, refitted.
  const Phase& replaced = phase(out, "replaced");
  expectSquare(replaced.img, 0., 1.);
  expect(replaced.img, 1., 0., kMiss);
  expect(replaced.img, -1., 0., kMiss);
  CHECK(replaced.meshList != rewritten.meshList);
  CHECK(replaced.scene.blasCount == 1);
  CHECK(replaced.scene.blasBuilds == 1);
  CHECK(replaced.scene.blasRefits == rewritten.scene.blasRefits + 3);

  for(const auto& [name, ph] : out.phase)
  {
    INFO(name);
    CHECK(ph.node.skippedTraces == 0);
    CHECK(ph.node.publishedStructures == 1);
    // The node itself copies and builds nothing.
    CHECK(ph.node.gpuCopies == 0);
    CHECK(ph.node.blasBuilds == 0);
  }
}

TEST_CASE(
    "scene TLAS: a mesh whose indices are a GPU buffer too is rebuilt every frame",
    "[gfx][rt][scene][dynamic][vulkan]")
{
  // With a Qt whose QRhi tracks buffer writes there is no such producer: QRhi
  // sees the uploads of the one that says nothing, and the mesh behaves as in
  // the "says when it writes" cases below, which then run for it too.
  if(score::gfx::qrhiHasBufferWriteSerial<>)
    SKIP("QRhi tracks the writes of every buffer in this build");
  const Out& out = required(true);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  expectSquare(first.img, -1., 0.);
  expect(first.img, 1., 0., kMiss);
  CHECK(first.scene.blasCount == 1);
  CHECK(first.scene.blasRefits == 0);
  CHECK(first.scene.blasBuilds >= 3);
  CHECK(still.scene.blasBuilds == first.scene.blasBuilds + 5);
  CHECK(still.scene.blasRefits == 0);
  CHECK(still.scene.blasCount == 1);
  // In place: the one structure is built again, none is made or dropped.
  CHECK(still.scene.blasEvictions == first.scene.blasEvictions);

  const Phase& rewritten = phase(out, "rewritten");
  expectSquare(rewritten.img, 1., 0.);
  expect(rewritten.img, -1., 0., kMiss);
  CHECK(rewritten.meshList == still.meshList);

  // The indices rewritten in place: the triangle (0, 1, 2) only, the lower
  // right half of the square.
  const Phase& reindexed = phase(out, "reindexed");
  expect(reindexed.img, 1.2, -0.2, kRed);
  expect(reindexed.img, 1.3, 0.1, kRed);
  expect(reindexed.img, 0.8, 0.2, kMiss);
  expect(reindexed.img, 0.7, 0.3, kMiss);
  CHECK(reindexed.meshList == rewritten.meshList);

  const Phase& replaced = phase(out, "replaced");
  expectSquare(replaced.img, 0., 1.);
  expect(replaced.img, 1., 0., kMiss);
  CHECK(replaced.scene.blasCount == 1);
  CHECK(replaced.scene.blasRefits == 0);
}

TEST_CASE(
    "scene TLAS: a GPU mesh whose producer says when it writes is refitted in those "
    "frames only",
    "[gfx][rt][scene][dynamic][vulkan]")
{
  // The producer reports its writes, or says nothing and QRhi tracks them.
  const bool vouches = GENERATE(true, false);
  CAPTURE(vouches);
  if(!vouches && !score::gfx::qrhiHasBufferWriteSerial<>)
    SKIP("without QRhi's write tracking, a producer that says nothing is refitted "
         "every frame: the cases above");
  const Out& out = required(false, vouches);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  expectSquare(first.img, -1., 0.);
  CHECK(first.scene.blasCount == 1);
  CHECK(first.scene.blasBuilds == 1);
  // Built in the frame it appeared, from one copy of the positions and one
  // of the indices; nothing since.
  CHECK(first.scene.blasRefits == 0);
  CHECK(first.scene.copies == 2);
  CHECK(first.tlasBuilds == 1);
  CHECK(still.scene.blasBuilds == 1);
  CHECK(still.scene.blasRefits == 0);
  CHECK(still.scene.copies == 2);
  CHECK(still.tlasBuilds == 1);
  CHECK(still.sceneSerial == first.sceneSerial);
  expectSquare(still.img, -1., 0.);

  // Rewritten in place, and said: one refit, in the first of the three
  // frames, and the picture follows.
  const Phase& rewritten = phase(out, "rewritten");
  expectSquare(rewritten.img, 1., 0.);
  expect(rewritten.img, -1., 0., kMiss);
  CHECK(rewritten.meshList == still.meshList);
  CHECK(rewritten.scene.blasBuilds == 1);
  CHECK(rewritten.scene.blasRefits == 1);
  CHECK(rewritten.scene.copies == 4);
  CHECK(rewritten.tlasBuilds == 2);
  CHECK(rewritten.sceneSerial == still.sceneSerial + 1);

  // Other buffers, published: refitted once more.
  const Phase& replaced = phase(out, "replaced");
  expectSquare(replaced.img, 0., 1.);
  expect(replaced.img, 1., 0., kMiss);
  CHECK(replaced.scene.blasCount == 1);
  CHECK(replaced.scene.blasBuilds == 1);
  CHECK(replaced.scene.blasRefits == 2);
}

TEST_CASE(
    "scene TLAS: a GPU mesh with GPU indices whose producer says when it writes is "
    "rebuilt in those frames only",
    "[gfx][rt][scene][dynamic][vulkan]")
{
  // The producer reports its writes, or says nothing and QRhi tracks them.
  const bool vouches = GENERATE(true, false);
  CAPTURE(vouches);
  if(!vouches && !score::gfx::qrhiHasBufferWriteSerial<>)
    SKIP("without QRhi's write tracking, a producer that says nothing is refitted "
         "every frame: the cases above");
  const Out& out = required(true, vouches);
  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");

  expectSquare(first.img, -1., 0.);
  CHECK(first.scene.blasBuilds == 1);
  CHECK(still.scene.blasBuilds == 1);
  CHECK(still.scene.blasRefits == 0);
  CHECK(still.tlasBuilds == first.tlasBuilds);
  CHECK(still.sceneSerial == first.sceneSerial);

  const Phase& rewritten = phase(out, "rewritten");
  expectSquare(rewritten.img, 1., 0.);
  expect(rewritten.img, -1., 0., kMiss);
  CHECK(rewritten.scene.blasBuilds == 2);

  // The indices rewritten in place: the lower right half of the square.
  const Phase& reindexed = phase(out, "reindexed");
  expect(reindexed.img, 1.2, -0.2, kRed);
  expect(reindexed.img, 0.8, 0.2, kMiss);
  CHECK(reindexed.scene.blasBuilds == 3);
  CHECK(reindexed.scene.blasRefits == 0);
  CHECK(reindexed.sceneSerial == rewritten.sceneSerial + 1);

  const Phase& replaced = phase(out, "replaced");
  expectSquare(replaced.img, 0., 1.);
  CHECK(replaced.scene.blasCount == 1);
}

TEST_CASE(
    "scene TLAS: GPU-sourced meshes, no validation message",
    "[gfx][rt][scene][dynamic][vulkan]")
{
  for(const bool vouches : {false, true})
    for(const bool indexed : {false, true})
    {
      const Out& out = required(indexed, vouches);
      requireValidationLayer();
      INFO((indexed ? "indexed" : "not indexed") << (vouches ? ", vouched" : ""));
      for(const auto& m : out.validation)
        UNSCOPED_INFO(m);
      CHECK(out.validation.empty());
    }
}
