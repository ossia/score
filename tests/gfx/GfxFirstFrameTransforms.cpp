// The first frame of a scene has no frame before it: world_transforms_prev holds
// zeros then, by which a shader sees that it does not know where an object was.
// On Vulkan it held this frame's matrices: QRhi stages every upload of a static
// buffer in one memory per frame, so the zero-fill recorded before the copy into
// world_transforms_prev already read the matrices written after it, and every
// object claimed to have been where it is.
#include "GfxSceneSource.hpp"

#include <score_test/Gfx.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QFile>
#include <QTemporaryDir>

using namespace score::test::gfx;
using Reg = score::gfx::GpuResourceRegistry;

namespace
{
constexpr int kSize = 64;

// A square over the whole picture, below a transform with a slot of its own.
struct SlottedNode final : score::gfx::ProcessNode
{
  float x{};

  SlottedNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct SlottedRenderer final : scene::SourceRenderer
{
  const SlottedNode& self;
  Reg::Slot m_slot;
  ossia::mesh_component_ptr m_mesh;
  float m_shown{-1.f};
  int64_t m_version{};

  explicit SlottedRenderer(const SlottedNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch&) override
  {
    m_slot = r.registry().allocate(Reg::Arena::RawTransform, 64);

    ossia::mesh_primitive prim;
    prim.vertex_buffers.push_back(scene::cpu_buffer(
        {-2, -2, 0, 2, -2, 0, 2, 2, 0, -2, -2, 0, 2, 2, 0, -2, 2, 0},
        ossia::buffer_data::usage::vertex_buffer));
    prim.vertex_count = 6;
    ossia::vertex_attribute pos;
    pos.semantic = ossia::attribute_semantic::position;
    pos.format = ossia::vertex_format::float3;
    pos.buffer_index = 0;
    pos.byte_offset = 0;
    pos.byte_stride = 12;
    prim.attributes.push_back(pos);
    auto mesh = std::make_shared<ossia::mesh_component>();
    mesh->primitives.push_back(std::move(prim));
    m_mesh = std::move(mesh);
    m_initialized = true;
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch&, score::gfx::Edge*) override
  {
    if(m_scene.state && m_shown == self.x)
      return;
    m_shown = self.x;
    ossia::scene_transform tr;
    tr.translation[0] = self.x;
    tr.raw_slot = r.registry().toOssiaRef(m_slot);
    auto node = std::make_shared<ossia::scene_node>();
    node->children = std::make_shared<const std::vector<ossia::scene_payload>>(
        std::vector<ossia::scene_payload>{tr, m_mesh});
    auto state = std::make_shared<ossia::scene_state>();
    state->roots = std::make_shared<const std::vector<ossia::scene_node_ptr>>(
        std::vector<ossia::scene_node_ptr>{node});
    state->version = state->dirty_index = ++m_version;
    m_scene.state = std::move(state);
  }

  void release(score::gfx::RenderList& r) override
  {
    r.registry().free(m_slot);
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
SlottedNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new SlottedRenderer{*this};
}

constexpr const char* kVertex = R"(void main()
{
  isf_vertShaderInit();
  uint slot = per_draws.data[draw_id].transform_slot;
  mat4 now = world_transforms.data[slot], before = world_transforms_prev.data[slot];
  v_color = vec4(before[3][3], 0.5 + now[3].x - before[3].x, now[3][3], 1.0);
  gl_Position = vec4(position.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kFragment = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec4", "NAME": "v_color" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec4", "NAME": "v_color" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "CULL_MODE": "none" },
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "world_transforms", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "mat4[]" } ] },
    { "NAME": "world_transforms_prev", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "mat4[]" } ] }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model",           "TYPE": "mat4" },
        { "NAME": "normal",          "TYPE": "mat4" },
        { "NAME": "material_index",  "TYPE": "uint" },
        { "NAME": "tag_hash",        "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "skeleton_offset", "TYPE": "uint" }
    ] }
  ]
}*/
void main() { isf_FragColor = v_color; }
)";
}

TEST_CASE(
    "world_transforms_prev is empty in the first frame of a scene, then a frame late",
    "[gfx][scene][motion]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const char* name, const char* text) {
    QFile f{dir.filePath(QString::fromUtf8(name))};
    if(f.open(QIODevice::WriteOnly))
      f.write(text);
    return f.fileName();
  };
  const QString vs = write("prev.vs", kVertex), fs = write("prev.fs", kFragment);

  bool skipped = false;
  std::string err;
  std::vector<std::array<uint8_t, 4>> seen;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<SlottedNode>();
    auto& source = *node;
    const int src = p.addNode(std::move(node));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(src < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    // Still, still, moved by 0.25, still.
    for(float x : {0.25f, 0.25f, 0.5f, 0.5f})
    {
      source.x = x;
      p.render(1);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        err = "empty readback";
        return;
      }
      seen.push_back(img.at(kSize / 2, kSize / 2));
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());

  // Red: whether the previous matrix is one. Green: 0.5 + how far it moved.
  const int motion[]{0, 128, 191, 128};
  for(int i = 0; i < 4; i++)
  {
    CAPTURE(i, scene::rgba_string(seen[i]));
    CHECK(int(seen[i][2]) == 255);
    CHECK(int(seen[i][0]) == (i == 0 ? 0 : 255));
    if(i > 0)
      CHECK(std::abs(int(seen[i][1]) - motion[i]) <= 1);
  }
}
