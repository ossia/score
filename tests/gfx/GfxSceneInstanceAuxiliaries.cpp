// The instances of a scene, read and thinned out by a compute shader.
//
//   scene (a group of four quads, a quad) -> Scene Preprocessor -> filter -> raster
//
// The Scene Preprocessor publishes the slots of the per-instance attributes
// (`instance_attribs`), the draw of each (`instance_draw_ids`) and the box of
// each draw's mesh (`instance_bounds`, the prototype's for a group). The filter
// keeps the instances right of a limit, packs their attributes and rewrites the
// commands. "ENABLED_BY" names its switch: off, the geometry goes on as it came,
// and what the filter writes into has no memory.
//
// The geometry is placed in pixels of the 64 x 64 target and counted: a quad
// is 8 x 8.
#include "GfxSceneSource.hpp"

#include <Gfx/Graph/RenderedCSFNode.hpp>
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

constexpr const char* kVertex = R"(void main()
{
  isf_vertShaderInit();
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy + translation.xy, position.z, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kFragment = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "translation", "REQUIRED": false }
  ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" }
}*/
void main() { isf_FragColor = vec4(1.0); }
)";

// `aux`: the name of one more auxiliary to read.
std::string filterShader(const std::string& aux = {})
{
  return R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "ENABLED_BY": "enabled",
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "INSTANCE_COUNT": "$COUNT_instance_draw_ids",
      "ATTRIBUTES": [
        { "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "TYPE": "uint", "ACCESS": "read_only", "RATE": "instance" },
        { "NAME": "translation", "SEMANTIC": "translation", "TYPE": "vec4", "ACCESS": "write_only", "RATE": "instance" }
      ],
      "AUXILIARY": [)"
         + (aux.empty() ? std::string{}
                        : R"({ "NAME": ")" + aux
                              + R"(", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] },)")
         + R"(
        { "NAME": "indirect_draw_cmds", "ACCESS": "read_write", "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] },
        { "NAME": "instance_attribs", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] },
        { "NAME": "instance_draw_ids", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] },
        { "NAME": "instance_bounds", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] }
      ] },
    { "NAME": "enabled", "TYPE": "long", "DEFAULT": 1, "VALUES": [0, 1], "LABELS": ["Off", "On"] },
    { "NAME": "limit", "TYPE": "float", "DEFAULT": 0.0, "MIN": -10.0, "MAX": 10.0 }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main()
{
  // Writes nothing: what is drawn then is what the attribute holds.
  if(limit < -5.0)
    return;
  // Keeps the draws without a box, whose instances are not looked at.
  if(limit > 5.0)
  {
    for(uint d = 0u; d < uint(indirect_draw_cmds.data.length()) / 5u; d++)
      if(instance_bounds.data[d * 2u].x > -1e37 || instance_bounds.data[d * 2u + 1u].x < 1e37)
        indirect_draw_cmds.data[d * 5u + 1u] = 0u;
      else
        ISF_WRITE(scene, translation)[indirect_draw_cmds.data[d * 5u + 4u]] = vec4(0.0);
    return;
  }
  // Two vec4s a slot: the group has no matrices.
  uint n = uint(instance_draw_ids.data.length());
  for(uint d = 0u; d < uint(indirect_draw_cmds.data.length()) / 5u; d++)
  {
    uint base = indirect_draw_cmds.data[d * 5u + 4u], left = 0u;
    for(uint s = 0u; s < n; s++)
    {
      if(instance_draw_ids.data[s] != d)
        continue;
      vec4 t = instance_attribs.data[s * 2u];
      // The left side of its box: the quad's own in the group's rows too.
      if(t.x + instance_bounds.data[d * 2u].x < limit)
        continue;
      ISF_WRITE(scene, translation)[base + left] = t;
      left++;
    }
    indirect_draw_cmds.data[d * 5u + 1u] = left;
  }
}
)";
}

QString writeText(const QTemporaryDir& dir, const char* name, const std::string& text)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    f.write(text.data(), qint64(text.size()));
  return path;
}

// 8 x 8 pixels, its left side at `left` in normalized device coordinates.
ossia::mesh_component_ptr quad(float left, float bottom, uint64_t id)
{
  const float l = left, r = left + 0.25f, b = bottom, t = bottom + 0.25f;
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
  prim.bounds = {{l, b, .5f}, {r, t, .5f}};
  auto m = std::make_shared<ossia::mesh_component>();
  m->primitives.push_back(std::move(prim));
  m->bounds = m->primitives[0].bounds;
  m->dirty_index = 1;
  return m;
}

std::shared_ptr<ossia::scene_state> sceneOf(const std::vector<ossia::scene_payload>& what)
{
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  for(const auto& w : what)
  {
    auto n = std::make_shared<ossia::scene_node>();
    n->id.value = 0x700 + roots->size();
    n->children
        = std::make_shared<std::vector<ossia::scene_payload>>(std::vector<ossia::scene_payload>{w});
    roots->push_back(std::move(n));
  }
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

std::shared_ptr<ossia::scene_state> world()
{
  // Left sides at -1, -0.5, 0 and 0.5; and one at 0.25, in the row above.
  auto group = std::make_shared<ossia::instance_component>();
  group->prototype = quad(-1.f, -1.f, 0x61);
  group->instance_count = 4;
  group->transform_type = ossia::instance_component::transform_format::translation;
  group->instance_transforms = scene::cpu_buffer(
      std::vector<float>{0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.5f, 0.f, 0.f},
      ossia::buffer_data::usage::vertex_buffer);
  return sceneOf({ossia::instance_component_ptr(group), quad(0.25f, 0.f, 0x62)});
}

// Splats, which the Scene Preprocessor publishes as a geometry of their own.
ossia::primitive_cloud_component_ptr cloud()
{
  auto c = std::make_shared<ossia::primitive_cloud_component>();
  c->raw_data = scene::cpu_buffer(
      std::vector<float>(7 * 4, 1.f), ossia::buffer_data::usage::storage_buffer);
  c->row_stride = 16;
  c->primitive_count = 7;
  c->format_id = "test.cloud";
  c->bounds = {{0.f, 0.f, 0.f}, {4.f, 1.f, 1.f}};
  c->stable_id = 0x71;
  return c;
}

struct Step
{
  int enabled;
  float limit;
  int frames{4};
};

struct Result
{
  bool skipped{};
  std::string err;
  // Per step: lit pixels, and whether the raster has the Scene
  // Preprocessor's own geometry.
  std::vector<int> lit;
  std::vector<bool> untouched;
  // The vertices of each mesh the raster has.
  std::vector<std::vector<int>> vertices;
  // Bytes of the filter's write_only attributes.
  std::vector<int64_t> bytes;
  // The auxiliaries of the first mesh are one buffer.
  bool sameBounds{};
};

const ossia::mesh_list* received(const score::gfx::Node& node)
{
  for(auto& [rl, r] : node.renderedNodes)
    if(r && r->geometry.meshes)
      return r->geometry.meshes.get();
  return nullptr;
}

Result render(
    score::gfx::GraphicsApi api, const std::vector<Step>& steps, const std::string& aux = {},
    const std::shared_ptr<ossia::scene_state>& state = world())
{
  Result r;
  QTemporaryDir dir;
  const QString vs = writeText(dir, "instances.vert", kVertex);
  const QString fs = writeText(dir, "instances.frag", kFragment);
  const QString cs = writeText(dir, "instances.csf", filterShader(aux));
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int source = p.addNode(std::make_unique<StaticSceneNode>(state));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int filter = p.addCsf(cs);
    const int raster = p.addRaster(vs, fs);
    if(source < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      r.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(filter, 0));
    p.wire(p.geometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    const auto control = [&](const Step& s) {
      setControl(*p.isf(filter), nth_control_input(*p.isf(filter), 0), ossia::value{s.enabled});
      setControl(*p.isf(filter), nth_control_input(*p.isf(filter), 1), ossia::value{s.limit});
    };
    control(steps.front());
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    for(const Step& s : steps)
    {
      control(s);
      p.render(s.frames);
      const auto img = p.readback(sink);
      if(!img.valid())
      {
        r.err = "readback failed";
        return;
      }
      int lit = 0;
      for(int y = 0; y < img.height; ++y)
        for(int x = 0; x < img.width; ++x)
          lit += img.at(x, y)[0] > 100;
      r.lit.push_back(lit);
      const auto* here = received(*p.isf(raster));
      const auto* came = received(*p.isf(filter));
      r.untouched.push_back(here && here == came);
      auto& vertices = r.vertices.emplace_back();
      if(here)
        for(const auto& g : here->meshes)
          vertices.push_back(g.vertices);
      for(auto& [rl, n] : p.isf(filter)->renderedNodes)
        if(auto* csf = dynamic_cast<score::gfx::RenderedCSFNode*>(n))
          r.bytes.push_back(csf->writeOnlyBytes());
      if(came)
      {
        const auto handle = [&](const char* name) -> void* {
          const auto& g = came->meshes[0];
          const auto* a = g.find_auxiliary(name);
          auto* gpu = a ? ossia::get_if<ossia::geometry::gpu_buffer>(&g.buffers[a->buffer].data)
                        : nullptr;
          return gpu ? gpu->handle : nullptr;
        };
        r.sameBounds = handle("instance_bounds")
                       && handle("instance_bounds") == handle("per_draw_bounds");
      }
    }
  });
  return r;
}

void require(const Result& r, score::gfx::GraphicsApi api, std::size_t steps)
{
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  INFO(r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.lit.size() == steps);
}
}

TEST_CASE("a compute shader thins out the instances of a scene", "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = render(api, {{1, -2.f}, {1, -0.1f}, {1, 0.3f}, {1, 2.f}});
  require(r, api, 4);
  CHECK(r.lit == std::vector<int>{5 * 64, 3 * 64, 1 * 64, 0});
  CHECK(r.untouched == std::vector<bool>{false, false, false, false});
}

TEST_CASE("ENABLED_BY: switched off, the geometry goes on as it came", "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Off from the start, on, off, on with another limit.
  const auto r = render(api, {{0, -0.1f}, {1, -0.1f}, {0, -0.1f}, {1, 0.3f}});
  require(r, api, 4);
  CHECK(r.lit == std::vector<int>{5 * 64, 3 * 64, 5 * 64, 1 * 64});
  CHECK(r.untouched == std::vector<bool>{true, false, true, false});
}

TEST_CASE(
    "ENABLED_BY: a geometry without what the shader reads goes on as it came",
    "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto r = render(api, {{1, -0.1f}}, "not_in_a_scene");
  require(r, api, 1);
  CHECK(r.lit == std::vector<int>{5 * 64});
  CHECK(r.untouched == std::vector<bool>{true});
}

TEST_CASE(
    "ENABLED_BY: what the shader writes has memory while it is on",
    "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Off from the start; on; off, for a moment and for long; on again.
  const auto r = render(
      api, {{0, -0.1f}, {1, -0.1f}, {0, -0.1f}, {0, -0.1f, 310}, {1, -0.1f}});
  require(r, api, 5);
  CHECK(r.lit == std::vector<int>{5 * 64, 3 * 64, 5 * 64, 5 * 64, 3 * 64});
  // One vec4 for each of the five instances, or for none.
  CHECK(r.bytes == std::vector<int64_t>{16, 5 * 16, 5 * 16, 16, 5 * 16});
}

TEST_CASE(
    "an INSTANCE_COUNT is the first mesh's: the others go on as they came",
    "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string aux = GENERATE("", "not_in_a_scene");
  CAPTURE(backend_name(api), aux);
  const auto r = render(
      api, {{1, -2.f}, {0, -2.f}, {1, -2.f}}, aux,
      sceneOf({quad(0.25f, 0.f, 0x62), cloud()}));
  require(r, api, 3);
  REQUIRE(r.vertices[1].size() == 2);
  CHECK(r.vertices[0] == r.vertices[1]);
  CHECK(r.vertices[2] == r.vertices[1]);
  CHECK(r.untouched == std::vector<bool>{!aux.empty(), true, !aux.empty()});
}

TEST_CASE(
    "ENABLED_BY: a further mesh without what the shader reads goes on as it came",
    "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  Result r;
  QTemporaryDir dir;
  const QString cs = writeText(dir, "switch.csf", R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "ENABLED_BY": "enabled",
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only", "REQUIRED": false },
        { "NAME": "extra", "SEMANTIC": "custom", "TYPE": "vec4", "ACCESS": "write_only" } ],
      "AUXILIARY": [
        { "NAME": "instance_draw_ids", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] } ] },
    { "NAME": "enabled", "TYPE": "long", "DEFAULT": 1, "VALUES": [0, 1], "LABELS": ["Off", "On"] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main() { ISF_WRITE(scene, extra)[0] = vec4(1.0); }
)");
  const QString vs = writeText(dir, "instances.vert", kVertex);
  const QString fs = writeText(dir, "instances.frag", kFragment);
  // Per step: whether each mesh the raster has holds the shader's attribute.
  std::vector<std::vector<bool>> extra;
  // Whether the further mesh is the one that came, buffers and all.
  std::vector<bool> same;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int source = p.addNode(
        std::make_unique<StaticSceneNode>(sceneOf({quad(0.25f, 0.f, 0x62), cloud()})));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int filter = p.addCsf(cs);
    const int raster = p.addRaster(vs, fs);
    if(source < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      r.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(filter, 0));
    p.wire(p.geometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    for(const int on : {1, 0, 1})
    {
      setControl(*p.isf(filter), nth_control_input(*p.isf(filter), 0), ossia::value{on});
      p.render(4);
      auto& e = extra.emplace_back();
      if(const auto* here = received(*p.isf(raster)))
        for(const auto& g : here->meshes)
          e.push_back(
              score::gfx::findGeometryAttribute(g, "extra", "custom") != nullptr);
      const auto* here = received(*p.isf(raster));
      const auto* came = received(*p.isf(filter));
      same.push_back(
          here && came && here->meshes.size() == 2 && came->meshes.size() == 2
          && here->meshes[1].vertices > 0
          && here->meshes[1].vertices == came->meshes[1].vertices
          && here->meshes[1].buffers.size() == came->meshes[1].buffers.size());
      r.lit.push_back(0);
    }
  });
  require(r, api, 3);
  CHECK(extra[0] == std::vector<bool>{true, false});
  CHECK(extra[1] == std::vector<bool>{false, false});
  CHECK(extra[2] == std::vector<bool>{true, false});
  CHECK(same == std::vector<bool>{true, true, true});
}

TEST_CASE(
    "the bounds of the instances are those of the draws without instance groups",
    "[gfx][scene][instances][bounds]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  SECTION("a scene with a group")
  {
    const auto r = render(api, {{1, -0.1f}});
    require(r, api, 1);
    CHECK_FALSE(r.sameBounds);
  }
  SECTION("a scene without")
  {
    const auto r = render(
        api, {{1, -0.1f}}, {}, sceneOf({quad(0.25f, 0.f, 0x62), quad(-.5f, 0.f, 0x63)}));
    require(r, api, 1);
    CHECK(r.lit == std::vector<int>{64});
    CHECK(r.sameBounds);
  }
  SECTION("a mesh whose bounds nobody set, one that has none, one that has some")
  {
    const auto unset = std::make_shared<ossia::mesh_component>(*quad(0.25f, 0.f, 0x62));
    unset->primitives[0].bounds = unset->bounds = {};
    const auto none = std::make_shared<ossia::mesh_component>(*quad(-.5f, 0.f, 0x63));
    none->primitives[0].bounds = none->bounds = {{1.f, 1.f, 1.f}, {-1.f, -1.f, -1.f}};
    const auto r = render(
        api, {{1, 9.f}}, {},
        sceneOf(
            {ossia::mesh_component_ptr(unset), ossia::mesh_component_ptr(none),
             quad(-.5f, .5f, 0x64)}));
    require(r, api, 1);
    CHECK(r.lit == std::vector<int>{2 * 64});
  }
}

TEST_CASE("a write_only attribute is not filled from upstream", "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // The first step packs two of the group's four instances, and the lone quad's.
  // The second one writes nothing and leaves all four drawn: the two others are
  // where a new buffer's zeros put them, one over the other.
  const auto r = render(api, {{1, -0.1f}, {1, -9.f}});
  require(r, api, 2);
  CHECK(r.lit == std::vector<int>{3 * 64, 4 * 64});
}

TEST_CASE(
    "a write_only attribute is not written into the upstream's buffer",
    "[gfx][scene][instances]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // The first shader's positions are laid out as the second one reads them.
  const auto shader = [](const char* attribute, const char* main) {
    return std::string(R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "VERTEX_COUNT": "6", "TOPOLOGY": "triangles",
      "ATTRIBUTES": [ { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": ")")
           + attribute + R"(" } ] } ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
)" + main;
  };
  constexpr const char* kQuad = R"(void main()
{
  const vec2 c[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
  for(int i = 0; i < 6; i++)
    ISF_WRITE(scene, position)[i] = vec4(c[i] * 0.25, 0.5, 1.0);
}
)";
  const auto generator = shader("write_only", kQuad);
  auto filter = shader("write_only", R"(void main()
{
  for(int i = 0; i < 6; i++)
    ISF_WRITE(scene, position)[i] = vec4(0.0);
}
)");
  // A filter: without a count of its own, and with an input.
  const std::string count = R"("VERTEX_COUNT": "6", )", list = R"("write_only" })";
  filter.erase(filter.find(count), count.size());
  filter.insert(
      filter.find(list) + list.size(),
      R"(, { "NAME": "before", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only" })");
  Result r;
  QTemporaryDir dir;
  const QString gen = writeText(dir, "generator.csf", generator);
  const QString flt = writeText(dir, "filter.csf", filter);
  const QString vs = writeText(dir, "instances.vert", kVertex);
  const QString fs = writeText(dir, "instances.frag", kFragment);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int g = p.addCsf(gen), f = p.addCsf(flt);
    const int direct = p.addRaster(vs, fs), filtered = p.addRaster(vs, fs);
    if(g < 0 || f < 0 || direct < 0 || filtered < 0)
    {
      r.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.geometryOut(g, 0), p.geometryIn(f, 0));
    p.wire(p.geometryOut(f, 0), p.geometryIn(filtered, 0));
    p.wire(p.geometryOut(g, 0), p.geometryIn(direct, 0));
    // One output: each has renderers, and buffers, of its own.
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(filtered, 0), p.sinkInput(sink));
    p.wire(p.imageOut(direct, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    const auto* up = received(*p.isf(direct));
    const auto* down = received(*p.isf(filtered));
    const auto buffer = [](const ossia::mesh_list* l) -> void* {
      if(!l || l->meshes.empty() || l->meshes[0].buffers.empty())
        return nullptr;
      auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&l->meshes[0].buffers[0].data);
      return gpu ? gpu->handle : nullptr;
    };
    r.untouched.push_back(buffer(up) && buffer(down) && buffer(up) != buffer(down));
    const auto img = p.readback(sink);
    int lit = 0;
    for(int y = 0; img.valid() && y < img.height; ++y)
      for(int x = 0; x < img.width; ++x)
        lit += img.at(x, y)[0] > 100;
    r.lit.push_back(lit);
  });
  require(r, api, 1);
  CHECK(r.untouched == std::vector<bool>{true});
  // The upstream's quad: the filter's has no size.
  CHECK(r.lit == std::vector<int>{64});
}
