// A mesh whose bounds nobody set, through the frustum culling filter.
//
//   scene (camera, two quads) -> Scene Preprocessor -> filter -> raster
//
// The filter is presets/filters/scene_filter_aabb_cull of the shader library.
// The camera sees the first one but not the origin of their meshes, which is where
// a box of zeros is: taken for one, the quad is culled. The other quad,
// whose box says that it is out of view, shows that the filter works.
#include "GfxSceneSource.hpp"

#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <cstring>
#include <memory>
#include <vector>

using namespace score::test::gfx;
using scene::StaticSceneNode;

namespace
{
constexpr int kSize = 64;
constexpr ossia::aabb kNone{{1.f, 1.f, 1.f}, {-1.f, -1.f, -1.f}};

// The positions are the picture's, whatever the camera.
constexpr const char* kVertex = R"(void main()
{
  isf_vertShaderInit();
  gl_Position = clipSpaceCorrMatrix * vec4(position, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kFragment = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec3", "NAME": "position" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" }
}*/
void main() { isf_FragColor = vec4(1.0); }
)";

QString writeText(const QTemporaryDir& dir, const char* name, const char* text)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    f.write(text, qint64(std::strlen(text)));
  return path;
}

// 8 x 8 pixels, its lower left corner at (left, bottom).
ossia::mesh_component_ptr quad(float left, float bottom, uint64_t id, ossia::aabb bounds)
{
  const float l = left, r = left + .25f, b = bottom, t = bottom + .25f;
  ossia::mesh_primitive prim;
  prim.vertex_buffers = {scene::cpu_buffer(
      std::vector<float>{l, b, .5f, r, b, .5f, r, t, .5f, l, b, .5f, r, t, .5f, l, t, .5f},
      ossia::buffer_data::usage::vertex_buffer)};
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.buffer_index = 0;
  a.byte_stride = 12;
  prim.attributes.push_back(a);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = 6;
  prim.stable_id = id;
  prim.bounds = bounds;
  auto m = std::make_shared<ossia::mesh_component>();
  m->primitives.push_back(std::move(prim));
  m->bounds = bounds;
  m->dirty_index = 1;
  return m;
}

std::shared_ptr<ossia::scene_state> world(ossia::aabb bounds)
{
  auto camera = std::make_shared<ossia::camera_component>();
  camera->yfov = 0.155f;
  camera->stable_id = 0xCA;
  ossia::scene_transform at;
  at.translation[0] = at.translation[1] = 0.5f;
  at.translation[2] = 5.f;

  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  const auto add = [&](std::vector<ossia::scene_payload> what) {
    auto n = std::make_shared<ossia::scene_node>();
    n->id.value = 0x700 + roots->size();
    n->children
        = std::make_shared<std::vector<ossia::scene_payload>>(std::move(what));
    roots->push_back(std::move(n));
  };
  add({at, ossia::camera_component_ptr{camera}});
  add({quad(.25f, .25f, 0x61, bounds)});
  // Said to be where the camera does not look.
  add({quad(.5f, .5f, 0x62, {{-9.f, -9.f, 0.f}, {-8.f, -8.f, 1.f}})});

  auto st = std::make_shared<ossia::scene_state>();
  st->active_camera_id = (*roots)[0]->id;
  st->roots = std::move(roots);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}
}

TEST_CASE("a mesh whose bounds nobody set is not culled", "[gfx][scene][bounds]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The bounds of a box, those of a new mesh, and those that say there is none.
  const int kind = GENERATE(0, 1, 2);
  CAPTURE(backend_name(api), kind);
  const auto state = world(
      kind == 0   ? ossia::aabb{{.25f, .25f, .5f}, {.5f, .5f, .5f}}
      : kind == 1 ? ossia::aabb{}
                  : kNone);

  bool skipped = false;
  std::string err;
  // The filter on, and off.
  std::vector<int> lit;
  QTemporaryDir dir;
  const QString vs = writeText(dir, "bounds.vert", kVertex);
  const QString fs = writeText(dir, "bounds.frag", kFragment);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int source = p.addNode(std::make_unique<StaticSceneNode>(state));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int filter = p.addCsf(
        QStringLiteral(GFX_TEST_CORPUS_DIR) + "/csf-scene-filter-aabb-cull.cs");
    const int raster = p.addRaster(vs, fs);
    if(source < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(filter, 0));
    p.wire(p.geometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    for(const int on : {1, 0})
    {
      setControl(*p.isf(filter), nth_control_input(*p.isf(filter), 2), ossia::value{on});
      p.render(4);
      const auto img = p.readback(sink);
      int n = 0;
      for(int y = 0; img.valid() && y < img.height; ++y)
        for(int x = 0; x < img.width; ++x)
          n += img.at(x, y)[0] > 100;
      lit.push_back(n);
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(err);
  REQUIRE(err.empty());
  CHECK(lit == std::vector<int>{64, 2 * 64});
}
