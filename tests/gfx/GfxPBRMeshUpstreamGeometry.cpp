// PBR Mesh keeps what the geometry wired into it carries besides its vertices:
// its auxiliary buffers and textures, and its transform.
//
// The harness node plays the part of the avnd wrapper around Threedim::PBRMesh:
// it fills the node's GPU geometry inlet the way the wrapper does (GPU buffer
// handles, auxiliaries, the upstream transform matrix), runs operator()(),
// init() and update() on the render thread, and publishes the node's scene.
// Downstream is the real ScenePreprocessorNode and a raw raster, read back as
// pixels.
//
// - auxiliaries: the raster declares a pbr_aux_color buffer and a pbr_aux_tex
//   texture, resolved by name from the preprocessor's output geometry. The
//   geometry carries them as auxiliaries; the quad's red comes from the
//   buffer and its blue from the texture.
// - transform: the geometry's transform translates by +0.4 in x and rotates,
//   PBR Mesh scales by 2. PBR Mesh's TRS applies on top of the upstream one,
//   so the quad centred at the origin lands at x = 2 * 0.4 = 0.8 (and not at
//   0.4, the other order, nor at 0, dropping the upstream transform).
// - a geometry coming out of another Scene Preprocessor carries that
//   preprocessor's scene auxiliaries; here an all-red scene_materials. The
//   quad must take PBR Mesh's own green material from the next
//   preprocessor's scene_materials, not the forwarded one.
// - a Material Override after PBR Mesh: the quad takes the override's blue,
//   not the green PBR Mesh keeps writing into its own Material arena slot.
// - bounds: the vertices are on the GPU, so PBR Mesh says that it has no box,
//   and a shader that culls keeps the quad. So does it for a mesh whose bounds
//   nobody set.
// - motion: when the geometry's transform (the controls of the Cube wired in)
//   or PBR Mesh's own TRS moves, shaders find where the mesh was a frame ago.
#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"

#include <score/tools/Debug.hpp> // SCORE_ASSERT, used by avnd geometry.hpp

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <Threedim/BufferToGeometry2.hpp>
#include <Threedim/MaterialOverride.hpp>
#include <Threedim/PBRMesh.hpp>
#include <Threedim/PCLToGeometry.hpp>

#include <avnd/binding/ossia/geometry.hpp>

#include <QColor>
#include <QFile>
#include <QImage>
#include <QMatrix4x4>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <cstring>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64;

QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

// Where the geometry of PBR Mesh comes from.
enum class Upstream
{
  Triangles,
  Pointcloud,
  BuffersPoints,
  BuffersTriangles,
  // The inlet of the harness
  Cable
};

struct PBRMeshHarness final : score::gfx::ProcessNode
{
  float upstream[16]{};
  float scale{1.f};
  float position[3]{};
  float turnZ{};
  // The geometry also carries a scene_materials auxiliary, as the output of
  // another Scene Preprocessor does.
  bool preprocessed{false};
  // A Material Override overrides the base colour downstream of PBR Mesh.
  bool overridden{false};
  // The primitive's bounds are left as constructed, by another producer.
  bool unsetBounds{false};
  Upstream from{Upstream::Triangles};
  // Written on the render thread; read after the render on the test thread.
  mutable ossia::scene_spec published;
  mutable int64_t transformSlot{-1};

  PBRMeshHarness()
  {
    input.push_back(
        new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
    output.push_back(
        new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct PBRMeshHarnessRenderer final : score::test::gfx::scene::SourceRenderer
{
  const PBRMeshHarness& self;
  Threedim::PBRMesh pbr;
  Threedim::MaterialOverride mo;
  QRhiBuffer* m_pos{};
  QRhiBuffer* m_aux{};
  QRhiTexture* m_tex{};
  QRhiBuffer* m_mats{};

  explicit PBRMeshHarnessRenderer(const PBRMeshHarness& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    // A quad of half-size 0.1 centred at the origin, vec4 positions.
    const float h = 0.1f;
    const float quad[24]{-h, -h, 0, 1, h, -h, 0, 1, h, h, 0, 1,
                         -h, -h, 0, 1, h, h,  0, 1, -h, h, 0, 1};
    m_pos = r.state.rhi->newBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer, sizeof(quad));
    m_pos->create();
    res.uploadStaticBuffer(m_pos, quad);

    const float color[4]{1.f, 0.f, 0.f, 1.f};
    m_aux = r.state.rhi->newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, sizeof(color));
    m_aux->create();
    res.uploadStaticBuffer(m_aux, color);

    QImage img(4, 4, QImage::Format_RGBA8888);
    img.fill(QColor(0, 0, 192, 255));
    m_tex = r.state.rhi->newTexture(QRhiTexture::RGBA8, QSize(4, 4));
    m_tex->create();
    res.uploadTexture(m_tex, img);

    auto& m = pbr.inputs.geometry_in.mesh;
    m.buffers.push_back({.handle = m_pos, .byte_size = sizeof(quad)});
    m.buffers.push_back({.handle = m_aux, .byte_size = sizeof(color)});
    m.bindings.push_back(
        {.stride = 16,
         .step_rate = 1,
         .classification = halp::binding_classification::per_vertex});
    m.attributes.push_back(
        {.binding = 0,
         .semantic = halp::attribute_semantic::position,
         .format = halp::attribute_format::float4});
    m.input.push_back({.buffer = 0, .byte_offset = 0});
    m.auxiliary.push_back(
        {.name = "pbr_aux_color",
         .buffer = 1,
         .byte_offset = 0,
         .byte_size = sizeof(color)});
    m.auxiliary_textures.push_back({.name = "pbr_aux_tex", .handle = m_tex});
    if(self.preprocessed)
    {
      // 16 red MaterialGPU entries (80 bytes, baseColor first).
      std::vector<float> mats(16 * 20, 0.f);
      for(int i = 0; i < 16; i++)
      {
        mats[i * 20 + 0] = 1.f;
        mats[i * 20 + 3] = 1.f;
      }
      const auto bytes = int64_t(mats.size() * sizeof(float));
      m_mats = r.state.rhi->newBuffer(
          QRhiBuffer::Static, QRhiBuffer::StorageBuffer, bytes);
      m_mats->create();
      res.uploadStaticBuffer(m_mats, mats.data());
      m.buffers.push_back({.handle = m_mats, .byte_size = bytes});
      m.auxiliary.push_back(
          {.name = "scene_materials",
           .buffer = (int)m.buffers.size() - 1,
           .byte_offset = 0,
           .byte_size = bytes});
    }
    m.vertices = 6;
    m.topology = halp::primitive_topology::triangles;
    const halp::gpu_buffer positions{.handle = m_pos, .byte_size = sizeof(quad)};
    switch(self.from)
    {
      case Upstream::Triangles:
        break;
      case Upstream::Cable:
        m = {};
        break;
      case Upstream::Pointcloud: {
        Threedim::PCLToMesh2 node;
        node.inputs.in.buffer = positions;
        node.inputs.type.value = Threedim::PCLToMesh2::XYZW;
        node();
        m = node.outputs.geometry.mesh;
        break;
      }
      case Upstream::BuffersPoints:
      case Upstream::BuffersTriangles: {
        Threedim::BuffersToGeometry2 node;
        node.inputs.buffer_0.buffer = positions;
        node.inputs.attribute_buffer_0.value = 0;
        node.inputs.attribute_stride_0.value = 16;
        node.inputs.format_0.value = Threedim::AttributeFormat::Float4;
        node.inputs.semantic_0.value = "position";
        node.inputs.vertices.value = 6;
        node.inputs.instances.value = 1;
        node.inputs.topology.value = self.from == Upstream::BuffersPoints
                                         ? Threedim::PrimitiveTopology::Points
                                         : Threedim::PrimitiveTopology::Triangles;
        node();
        m = node.outputs.geometry.mesh;
        break;
      }
    }
    pbr.inputs.base_color.value = {0.f, 1.f, 0.f, 1.f};

    pbr.init(r, res);
    self.transformSlot = pbr.raw_transform_slot.slot_index;
    m_initialized = true;
  }

  // What an edit of the graph calls, as in the avnd wrapper.
  void initState(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    if(!m_initialized)
      init(r, res);
  }
  void releaseState(score::gfx::RenderList& r) override
  {
    if(m_initialized)
      release(r);
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge* e) override
  {
    std::copy_n(self.upstream, 16, pbr.inputs.geometry_in.transform);
    pbr.inputs.position.value = {self.position[0], self.position[1], self.position[2]};
    pbr.inputs.rotation.value = {0.f, 0.f, self.turnZ};
    pbr.inputs.scale.value = {self.scale, self.scale, self.scale};
    pbr();
    pbr.update(r, res, e);
    m_scene = pbr.outputs.scene_out.scene;
    if(self.overridden)
    {
      mo.inputs.scene_in.scene = m_scene;
      mo.inputs.use_base_color.value = true;
      mo.inputs.base_color.value = {0.f, 0.f, 1.f, 1.f};
      mo();
      m_scene = mo.outputs.scene_out.scene;
    }
    if(self.unsetBounds)
      for(const auto& node : *m_scene.state->roots)
        for(const auto& payload : *node->children)
          if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
            for(const auto& primitive : (*mesh)->primitives)
              const_cast<ossia::mesh_primitive&>(primitive).bounds = {};
    self.published = m_scene;
  }

  // As the avnd wrapper does for a geometry that comes by cable.
  void runInitialPasses(
      score::gfx::RenderList& r, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& res,
      score::gfx::Edge& e) override
  {
    if(self.from == Upstream::Cable && this->geometry.meshes
       && !this->geometry.meshes->meshes.empty())
    {
      const auto none = [](auto&&...) { };
      oscr::mesh_from_ossia(
          this->geometry.meshes->meshes[0], pbr.inputs.geometry_in.mesh, none, none);
      pbr();
      m_scene = self.published = pbr.outputs.scene_out.scene;
    }
    SourceRenderer::runInitialPasses(r, cb, res, e);
  }

  void release(score::gfx::RenderList& r) override
  {
    pbr.release(r);
    delete m_pos;
    delete m_aux;
    delete m_tex;
    delete m_mats;
    m_pos = m_aux = m_mats = nullptr;
    m_tex = nullptr;
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
PBRMeshHarness::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new PBRMeshHarnessRenderer{*this};
}

struct Result
{
  bool skipped{};
  std::string err;
  ReadbackImage img;
  ossia::scene_spec scene;
};

Result render(
    score::gfx::GraphicsApi api, const char* vs, const char* fs, const float* upstream,
    float scale, bool preprocessed = false, bool overridden = false,
    const QString& filter = {}, bool unsetBounds = false,
    Upstream from = Upstream::Triangles, const QStringList& shaders = {})
{
  Result res;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<PBRMeshHarness>();
    std::copy_n(upstream, 16, node->upstream);
    node->scale = scale;
    node->preprocessed = preprocessed;
    node->overridden = overridden;
    node->unsetBounds = unsetBounds;
    node->from = from;
    auto* harness = node.get();
    const int hn = p.addNode(std::move(node));
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(corpus(vs), corpus(fs));
    if(hn < 0 || flat < 0 || raster < 0)
    {
      res.err = "chain build failed: " + p.error();
      return;
    }
    int before = -1;
    for(const QString& shader : shaders)
    {
      const int csf = p.addCsf(shader);
      if(csf < 0)
      {
        res.err = "shader build failed: " + p.error();
        return;
      }
      if(before >= 0)
        p.wire(p.geometryOut(before, 0), p.geometryIn(csf, 0));
      before = csf;
    }
    if(before >= 0)
      p.wire(p.geometryOut(before, 0), p.nodeGeometryIn(hn, 0));
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    if(filter.isEmpty())
    {
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    }
    else
    {
      const int csf = p.addCsf(filter);
      if(csf < 0)
      {
        res.err = "filter build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(csf, 0));
      p.wire(p.geometryOut(csf, 0), p.geometryIn(raster, 0));
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      res.skipped = p.skipped();
      res.err = res.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    res.img = p.readback(sink);
    if(!res.img.valid())
      res.err = "readback failed";
    res.scene = harness->published;
  });
  return res;
}

// Forwards the scene it holds, from an inlet that carries geometry or a scene
// as those of the avnd nodes do (Threedim::Instancer).
struct SceneRelay final : score::gfx::ProcessNode
{
  SceneRelay()
  {
    input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct SceneRelayRenderer final : score::test::gfx::scene::SourceRenderer
{
  using SourceRenderer::SourceRenderer;
  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }
  void runInitialPasses(
      score::gfx::RenderList& r, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& res,
      score::gfx::Edge& e) override
  {
    // As the Instancer does: without anything to show, an empty scene.
    m_scene = this->scene;
    if(!m_scene.state)
      m_scene.state = m_nothing;
    SourceRenderer::runInitialPasses(r, cb, res, e);
  }
  std::shared_ptr<ossia::scene_state> m_nothing = std::make_shared<ossia::scene_state>();
};

score::gfx::NodeRenderer*
SceneRelay::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new SceneRelayRenderer{*this};
}

constexpr float kIdentity[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

// The quad of the harness, written by a compute shader.
std::string quadShader(const std::string& topology)
{
  return R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [ { "NAME": "geo", "TYPE": "geometry", "VERTEX_COUNT": "6",
    "ATTRIBUTES": [ { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" } ])"
         + topology + R"( } ],
  "PASSES": [ { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX", "TARGET": "geo" } } ]
}*/
void main()
{
  uint i = gl_GlobalInvocationID.x;
  if(i >= 6u) return;
  vec2 corner = vec2(i == 1u || i == 2u || i == 4u, i == 2u || i == 4u || i == 5u);
  ISF_WRITE(geo, position)[i] = vec4(corner * 0.2 - 0.1, 0.0, 1.0);
}
)";
}

// Hands its geometry on.
std::string filterShader(const std::string& topology)
{
  return R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [ { "NAME": "geo", "TYPE": "geometry", "ATTRIBUTES": [])" + topology
         + R"( } ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main() { }
)";
}
}

TEST_CASE(
    "the auxiliaries of the geometry wired into PBR Mesh reach a raster after "
    "the Scene Preprocessor",
    "[gfx][scene][pbrmesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto r = render(
      api, "syn-scene-pbrmesh-aux.vs", "syn-scene-pbrmesh-aux.fs", kIdentity, 1.f);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());

  const auto c = r.img.at(kSize / 2, kSize / 2);
  const auto bg = r.img.at(2, 2);
  INFO(
      "centre rgba=" << score::test::gfx::scene::rgba_string(c)
                     << " background rgba=" << score::test::gfx::scene::rgba_string(bg));
  // The quad is drawn (g), r comes from the pbr_aux_color buffer, b from the
  // pbr_aux_tex texture.
  REQUIRE(c[1] > 240);
  CHECK(c[0] > 240);
  CHECK(c[2] > 180);
  CHECK(c[2] < 205);
}

TEST_CASE(
    "PBR Mesh places its mesh with its own TRS on top of the transform of the "
    "geometry wired into it",
    "[gfx][scene][pbrmesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // The rotation leaves the square quad's footprint unchanged; the flattened
  // matrix below checks it.
  QMatrix4x4 up;
  up.translate(0.4f, 0.f, 0.f);
  up.rotate(30.f, 0.f, 0.f, 1.f);
  float upstream[16];
  std::memcpy(upstream, up.constData(), sizeof(upstream));

  const auto r = render(
      api, "syn-scene-perdraw-solid.vs", "syn-scene-perdraw-solid.fs", upstream, 2.f);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());

  // The flattened draw's model matrix is scale(2) * upstream.
  score::gfx::FlatScene flat;
  score::gfx::flattenScene(r.scene, flat, 1.f);
  REQUIRE(flat.draws.size() == 1);
  QMatrix4x4 expected;
  expected.scale(2.f);
  expected *= up;
  const float* got = flat.draws[0].worldTransform.constData();
  for(int i = 0; i < 16; i++)
  {
    CAPTURE(i);
    CHECK(got[i] == Catch::Approx(expected.constData()[i]).margin(1e-5));
  }

  // x in NDC: 0 -> column 32, 0.4 -> 44.8, 0.8 -> 57.6. The quad is centred
  // at x = 0.8 and at least 0.2 wide on each side.
  const auto at0 = r.img.at(32, kSize / 2);
  const auto at04 = r.img.at(45, kSize / 2);
  const auto at08 = r.img.at(57, kSize / 2);
  INFO(
      "x=0 " << int(at0[0]) << " x=0.4 " << int(at04[0]) << " x=0.8 "
             << int(at08[0]));
  CHECK(at0[0] < 40);
  CHECK(at04[0] < 40);
  CHECK(at08[0] > 215);
}

TEST_CASE(
    "PBR Mesh fed a geometry that never sent a transform places its mesh with "
    "its own TRS alone",
    "[gfx][scene][pbrmesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // The inlet's matrix stays zero-filled until the upstream sends one.
  const float none[16]{};
  const auto r = render(
      api, "syn-scene-perdraw-solid.vs", "syn-scene-perdraw-solid.fs", none, 2.f);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());

  // scale(2): the quad spans [-0.2, 0.2].
  const auto at0 = r.img.at(32, kSize / 2);
  const auto at08 = r.img.at(57, kSize / 2);
  INFO("x=0 " << int(at0[0]) << " x=0.8 " << int(at08[0]));
  CHECK(at0[0] > 215);
  CHECK(at08[0] < 40);
}

TEST_CASE(
    "a geometry coming out of a Scene Preprocessor into PBR Mesh does not "
    "shadow the next preprocessor's scene auxiliaries",
    "[gfx][scene][pbrmesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // The upstream scene_materials is all red; PBR Mesh's own material is green.
  const auto r = render(
      api, "syn-scene-pbrmesh-material.vs", "syn-scene-pbrmesh-material.fs",
      kIdentity, 1.f, true);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());

  const auto c = r.img.at(kSize / 2, kSize / 2);
  INFO("centre rgba=" << score::test::gfx::scene::rgba_string(c));
  CHECK(c[0] < 40);
  CHECK(c[1] > 215);
}

TEST_CASE(
    "a Material Override after PBR Mesh changes the colour the quad is drawn "
    "with",
    "[gfx][scene][pbrmesh]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // PBR Mesh's own material is green; the override's base colour is blue.
  const auto r = render(
      api, "syn-scene-pbrmesh-material.vs", "syn-scene-pbrmesh-material.fs",
      kIdentity, 1.f, false, true);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());

  const auto c = r.img.at(kSize / 2, kSize / 2);
  INFO("centre rgba=" << score::test::gfx::scene::rgba_string(c));
  CHECK(c[1] < 40);
  CHECK(c[2] > 215);
}

// raytracing-dome/sparks-sponza.score, PBR Mesh deleted: the Instancer after
// it went on publishing its mesh, and the Scene Preprocessor after that one
// copied from its freed buffers (SIGSEGV on OpenGL).
TEST_CASE(
    "a scene leaves an inlet that carries geometry too when its producer does",
    "[gfx][scene][pbrmesh][removal]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const bool withdrawn = GENERATE(false, true);
  CAPTURE(withdrawn);
  Result before, after;
  bool had = false, keeps = true;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<PBRMeshHarness>();
    std::copy_n(kIdentity, 16, node->upstream);
    node->scale = 8.f;
    const int hn = p.addNode(std::move(node));
    const int relay = p.addNode(std::make_unique<SceneRelay>());
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus("syn-scene-perdraw-solid.vs"), corpus("syn-scene-perdraw-solid.fs"));
    if(hn < 0 || relay < 0 || flat < 0 || raster < 0)
    {
      before.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeGeometryIn(relay, 0));
    p.wire(p.nodeSceneOut(relay, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      before.skipped = p.skipped();
      before.err = before.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    before.img = p.readback(sink);
    auto& rn = *p.node(relay)->renderedNodes.begin()->second;
    had = bool(rn.scene.state);
    if(withdrawn)
    {
      rn.withdrawScene(0, p.node(hn)->output[0]);
      keeps = bool(rn.scene.state);
      return;
    }
    p.graph().removeNodeAndEdges(p.node(hn));
    p.graph().removeNode(p.node(hn));
    keeps = bool(rn.scene.state);
    p.render(8);
    after.img = p.readback(sink);
  });
  if(before.skipped)
    SKIP("backend unavailable");
  REQUIRE(before.err.empty());
  REQUIRE(before.img.valid());
  const auto lit = [](const ReadbackImage& i) {
    const auto c = i.center();
    return int(c[0]) + int(c[1]) + int(c[2]);
  };
  CHECK(lit(before.img) > 100);
  CHECK(had);
  CHECK_FALSE(keeps);
  if(!withdrawn)
  {
    REQUIRE(after.img.valid());
    CHECK(lit(after.img) == 0);
  }
}

TEST_CASE(
    "a mesh without bounds is not culled",
    "[gfx][scene][pbrmesh][bounds]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool unset = GENERATE(false, true);
  CAPTURE(backend_name(api), unset);

  // Keeps the draws whose box is the "no box" one, which has a finite size: a
  // shader that transforms its corners must not come to inf * 0.
  QTemporaryDir dir;
  const QString path = dir.filePath("keep-unbounded.csf");
  {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [],
      "AUXILIARY": [
        { "NAME": "indirect_draw_cmds", "ACCESS": "read_write", "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] },
        { "NAME": "per_draw_bounds", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main()
{
  vec3 lo = per_draw_bounds.data[0].xyz, hi = per_draw_bounds.data[1].xyz;
  if(lo.x > -1e17 || hi.x < 1e17 || !(hi.x - lo.x < 1e38))
    indirect_draw_cmds.data[1] = 0u;
}
)");
  }
  const auto r = render(
      api, "syn-scene-perdraw-solid.vs", "syn-scene-perdraw-solid.fs", kIdentity, 2.f,
      false, false, path, unset);
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  CHECK(r.img.at(kSize / 2, kSize / 2)[0] > 215);
}

namespace
{
struct Pose
{
  float upstreamX{};
  float x{};
  float turnZ{};

  QMatrix4x4 world() const
  {
    QMatrix4x4 m;
    m.translate(x, 0.f, 0.f);
    m.rotate(turnZ, 0.f, 0.f, 1.f);
    m.translate(upstreamX, 0.f, 0.f);
    return m;
  }
  void apply(PBRMeshHarness& n) const
  {
    QMatrix4x4 up;
    up.translate(upstreamX, 0.f, 0.f);
    std::copy_n(up.constData(), 16, n.upstream);
    n.position[0] = x;
    n.turnZ = turnZ;
  }
};

// The colour syn-scene-motion gives a pixel of the quad.
void checkMotion(const ReadbackImage& img, const Pose& before, const Pose& now)
{
  REQUIRE(img.valid());
  const QVector3D centre = now.world().map(QVector3D{});
  // Clip space y points up or down in the image: the quad is on one of the
  // two rows, blue on what was drawn.
  const int px = int((centre.x() * 0.5f + 0.5f) * kSize);
  const int py = int((centre.y() * 0.5f + 0.5f) * kSize);
  const QVector3D at{(px + 0.5f) * 2.f / kSize - 1.f, (py + 0.5f) * 2.f / kSize - 1.f, 0.f};
  const QVector3D moved = (before.world() * now.world().inverted()).map(at) - at;
  auto c = img.at(px, py);
  if(c[2] < 200)
    c = img.at(px, kSize - 1 - py);
  CAPTURE(px, py, int(c[0]), int(c[1]), int(c[2]));
  CHECK(int(c[2]) == 255);
  CHECK(std::abs(int(c[0]) - (0.5f + moved.x()) * 255.f) <= 1.5f);
  CHECK(std::abs(int(c[1]) - (0.5f + moved.y()) * 255.f) <= 1.5f);
}
}

TEST_CASE(
    "shaders find where a mesh was a frame ago when the geometry wired into PBR "
    "Mesh or PBR Mesh itself moves",
    "[gfx][scene][pbrmesh][motion]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // Each pose is drawn for two frames: the one that moves there, and a still one.
  const std::vector<Pose> poses{
      {},                     // nothing sets a transform
      {.upstreamX = 0.2f},    // the first move of the geometry
      {.upstreamX = 0.4f},    // the geometry alone
      {.upstreamX = 0.4f, .x = -0.3f},
      {.upstreamX = 0.4f, .x = -0.3f, .turnZ = 90.f},
      {.upstreamX = 0.2f, .x = -0.1f, .turnZ = 90.f}, // both at once
      {.x = -0.1f, .turnZ = 90.f},                    // back to an identity
      {.x = 0.2f, .turnZ = 90.f},                     // PBR Mesh alone
  };

  bool skipped = false;
  std::string err;
  std::vector<ReadbackImage> moving, still;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<PBRMeshHarness>();
    auto& harness = *node;
    poses[0].apply(harness);
    const int hn = p.addNode(std::move(node));
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster
        = p.addRaster(corpus("syn-scene-motion.vs"), corpus("syn-scene-motion.fs"));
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
    p.render(4);
    for(const auto& pose : poses)
    {
      pose.apply(harness);
      p.render(1);
      moving.push_back(p.readback(sink));
      p.render(1);
      still.push_back(p.readback(sink));
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  for(std::size_t i = 0; i < poses.size(); i++)
  {
    CAPTURE(i);
    checkMotion(moving[i], poses[i ? i - 1 : 0], poses[i]);
    checkMotion(still[i], poses[i], poses[i]);
  }
}

TEST_CASE(
    "a PBR Mesh removed and put back takes the transform slot it gave back, and "
    "has not moved",
    "[gfx][scene][pbrmesh][motion][removal]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  constexpr Pose pose{.upstreamX = 0.4f, .x = -0.3f};
  constexpr Pose next{.upstreamX = 0.2f, .x = -0.3f};

  bool skipped = false;
  std::string err;
  std::vector<int64_t> slots;
  std::vector<ReadbackImage> removed, back, moved;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const auto add = [&] {
      auto node = std::make_unique<PBRMeshHarness>();
      pose.apply(*node);
      return p.addNode(std::move(node));
    };
    int hn = add();
    const int flat
        = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster
        = p.addRaster(corpus("syn-scene-motion.vs"), corpus("syn-scene-motion.fs"));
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
    p.render(4);
    const auto harness = [&]() -> PBRMeshHarness& {
      return static_cast<PBRMeshHarness&>(*p.node(hn));
    };
    slots.push_back(harness().transformSlot);
    for(int i = 0; i < 3; i++)
    {
      p.graph().removeNodeAndEdges(p.node(hn));
      p.graph().removeNode(p.node(hn));
      p.render(3);
      removed.push_back(p.readback(sink));

      hn = add();
      p.addEdgeIncremental(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
      p.render(3);
      back.push_back(p.readback(sink));
      slots.push_back(harness().transformSlot);

      next.apply(harness());
      p.render(1);
      moved.push_back(p.readback(sink));
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  REQUIRE(slots.size() == 4);
  CHECK(slots[0] >= 0);
  for(int i = 0; i < 3; i++)
  {
    CAPTURE(i);
    CHECK(slots[i + 1] == slots[0]);
    REQUIRE(removed[i].valid());
    for(int x = 0; x < kSize; x++)
      REQUIRE(int(removed[i].at(x, kSize / 2)[2]) == 0);
    checkMotion(back[i], pose, pose);
    checkMotion(moved[i], pose, next);
  }
}

TEST_CASE(
    "points stay points in PBR Mesh unless a compute shader named no topology",
    "[gfx][scene][pbrmesh][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Upstream from;
  QStringList shaders;
  bool points{};
  QTemporaryDir dir;
  const auto shader = [&](const char* name, const std::string& source) {
    const QString path = dir.filePath(name);
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(source.c_str());
    shaders.push_back(path);
  };
  const std::string triangles = R"(, "TOPOLOGY": "triangles")";
  const std::string declared = R"(, "TOPOLOGY": "points")";

  SECTION("Pointcloud to mesh")
  {
    from = Upstream::Pointcloud;
    points = true;
  }
  SECTION("Buffers to geometry, points")
  {
    from = Upstream::BuffersPoints;
    points = true;
  }
  SECTION("Buffers to geometry, triangles")
  {
    from = Upstream::BuffersTriangles;
  }
  SECTION("a compute shader without TOPOLOGY")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader({}));
  }
  SECTION("a compute shader with TOPOLOGY points")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader(declared));
    points = true;
  }
  SECTION("a compute shader with TOPOLOGY triangles")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader(triangles));
  }
  SECTION("a filter without TOPOLOGY after a shader without")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader({}));
    shader("filter.cs", filterShader({}));
  }
  SECTION("a filter without TOPOLOGY after one with points")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader(declared));
    shader("filter.cs", filterShader({}));
    points = true;
  }
  SECTION("a filter with TOPOLOGY points after a shader without")
  {
    from = Upstream::Cable;
    shader("quad.cs", quadShader({}));
    shader("filter.cs", filterShader(declared));
    points = true;
  }

  const auto r = render(
      api, "syn-scene-perdraw-solid.vs", "syn-scene-perdraw-solid.fs", kIdentity, 2.f,
      false, false, {}, false, from, shaders);
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO("error=" << r.err);
  REQUIRE(r.err.empty());
  // The mesh arrived, in this topology.
  score::gfx::FlatScene flat;
  score::gfx::flattenScene(r.scene, flat, 1.f);
  REQUIRE(flat.draws.size() == 1);
  CHECK(flat.draws[0].mesh->vertices == 6);
  CHECK(
      flat.draws[0].mesh->topology
      == (points ? ossia::geometry::points : ossia::geometry::triangles));
  // The middle of the quad is inside its triangles, and on none of its corners.
  CHECK((r.img.at(kSize / 2, kSize / 2)[0] > 215) == !points);
}
