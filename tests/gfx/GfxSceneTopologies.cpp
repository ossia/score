// The points and lines of a scene are drawn as points and lines.
//
//   scene (points, lines, a line strip, a quad) -> Scene Preprocessor -> raster
//
// The Scene Preprocessor draws every mesh of a scene in one indirect draw,
// whose pipeline drew triangles: points became the triangles of every three of
// them, lines and strips something else again. The batch now says the topology
// of each command (a CPU "draw_topologies" auxiliary, there only when a draw is
// not a triangle list), and the raster draws each run with a pipeline of its
// topology.
//
// The geometry is placed in pixels of the 64 x 64 target and counted: a point
// of size 1 is one pixel, a line of 16 pixels is 16.
#include "GfxMeshListSource.hpp"
#include "GfxSceneSource.hpp"

#include <Gfx/Graph/FlattenedSceneFilterNode.hpp>
#include <Gfx/Graph/GeometryTopology.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <score_test/Gfx.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace score::test::gfx;
using scene::StaticSceneNode;

namespace
{
using Topology = ossia::primitive_topology;
constexpr int kSize = 64;

QString writeText(const QTemporaryDir& dir, const char* name, const std::string& text)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    f.write(text.data(), qint64(text.size()));
  return path;
}

std::string vertexShader(int pointSize)
{
  std::string s = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy + translation.xy, position.z, 1.0);
)";
  if(pointSize > 1)
    s += "  gl_PointSize = " + std::to_string(pointSize) + ".0;\n";
  return s + R"(  isf_vertShaderFinish();
}
)";
}

// The base colour of the draw's material. `state`: more of PIPELINE_STATE.
std::string fragmentShader(const std::string& state = {})
{
  return R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "translation", "REQUIRED": false },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none", "DEPTH_TEST": true, "DEPTH_WRITE": true)"
         + state + R"( },
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex+fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "scene_materials", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "normal", "TYPE": "mat4" },
        { "NAME": "material_index", "TYPE": "uint" }, { "NAME": "tag_hash", "TYPE": "uint" },
        { "NAME": "transform_slot", "TYPE": "uint" }, { "NAME": "skeleton_offset", "TYPE": "uint" } ] },
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor", "TYPE": "vec4" }, { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength", "TYPE": "vec4" }, { "NAME": "textureRefs", "TYPE": "uvec4" },
        { "NAME": "feature_mask", "TYPE": "uint" }, { "NAME": "hit_group_id", "TYPE": "uint" },
        { "NAME": "occlusion_textureRef", "TYPE": "uint" }, { "NAME": "alpha_cutoff", "TYPE": "float" } ] }
  ]
}*/
void main()
{
  isf_FragColor = scene_materials.entries[per_draws.data[v_drawID].material_index].baseColor;
}
)";
}

constexpr const char* kBlend = R"(, "BLEND": { "ENABLE": true,
  "SRC_COLOR": "src_alpha", "DST_COLOR": "one_minus_src_alpha", "OP_COLOR": "add",
  "SRC_ALPHA": "one", "DST_ALPHA": "one_minus_src_alpha", "OP_ALPHA": "add" })";

// A pixel's centre in normalized device coordinates.
float ndc(double pixel)
{
  return float((pixel + 0.5) / (kSize / 2) - 1.0);
}

struct Pixel
{
  double x, y;
};

using Color = std::array<float, 4>;
constexpr Color kRed{1, 0, 0, 1}, kGreen{0, 1, 0, 1}, kBlue{0, 0, 1, 1}, kWhite{1, 1, 1, 1};

std::shared_ptr<ossia::material_component> material(Color c, uint64_t id, bool blend = false)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  std::copy(c.begin(), c.end(), m->base_color_factor);
  if(blend)
    m->alpha = ossia::alpha_mode::blend;
  return m;
}

ossia::mesh_component_ptr mesh(
    Topology topology, const std::vector<Pixel>& at, uint64_t id,
    ossia::material_component_ptr mat, std::vector<uint32_t> indices = {}, float z = 0.5f)
{
  std::vector<float> pos;
  for(const auto& p : at)
    pos.insert(pos.end(), {ndc(p.x), ndc(p.y), z});
  ossia::mesh_primitive prim;
  prim.vertex_buffers
      = {scene::cpu_buffer(std::move(pos), ossia::buffer_data::usage::vertex_buffer)};
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.buffer_index = 0;
  a.byte_stride = 12;
  prim.attributes.push_back(a);
  if(!indices.empty())
  {
    auto owned = std::make_shared<std::vector<uint32_t>>(std::move(indices));
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(owned, owned->data());
    bd.byte_size = int64_t(owned->size() * sizeof(uint32_t));
    bd.usage_hint = ossia::buffer_data::usage::index_buffer;
    auto res = std::make_shared<ossia::buffer_resource>();
    res->resource = bd;
    res->dirty_index = 1;
    prim.index_buffer = res;
    prim.index_type = ossia::index_format::uint32;
    prim.index_count = uint32_t(owned->size());
  }
  prim.topology = topology;
  prim.vertex_count = uint32_t(at.size());
  prim.stable_id = id;
  prim.material = std::move(mat);
  prim.bounds = {{-1.f, -1.f, 0.f}, {1.f, 1.f, 1.f}};

  auto m = std::make_shared<ossia::mesh_component>();
  m->primitives.push_back(std::move(prim));
  m->bounds = m->primitives[0].bounds;
  m->dirty_index = 1;
  return m;
}

std::shared_ptr<ossia::scene_state> sceneOf(
    const std::vector<ossia::scene_payload>& what,
    std::vector<ossia::material_component_ptr> materials, int64_t version = 1)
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
  st->materials
      = std::make_shared<std::vector<ossia::material_component_ptr>>(std::move(materials));
  st->version = version;
  st->dirty_index = version;
  return st;
}

// Four points, two lines, a strip that turns a corner, and a quad, the quad
// between the others in the scene.
struct World
{
  std::shared_ptr<ossia::material_component> red, green, blue, white;
  ossia::mesh_component_ptr points, lines, strip, quad;

  explicit World(Color pointColor = kRed, bool blendedPoints = false)
      : red{material(pointColor, 0x51, blendedPoints)}
      , green{material(kGreen, 0x52)}
      , blue{material(kBlue, 0x53)}
      , white{material(kWhite, 0x54)}
  {
    points = mesh(Topology::points, {{8, 8}, {24, 8}, {8, 24}, {24, 24}}, 0x61, red);
    // Indexed: (4, 40)-(20, 40) and (4, 50)-(20, 50).
    lines = mesh(
        Topology::lines, {{4, 40}, {4, 50}, {20, 40}, {20, 50}}, 0x62, blue, {0, 2, 1, 3});
    strip = mesh(Topology::line_strip, {{40, 4}, {56, 4}, {56, 20}}, 0x63, green);
    // 16 x 16 pixels.
    quad = mesh(
        Topology::triangles,
        {{39.5, 39.5}, {55.5, 39.5}, {55.5, 55.5}, {39.5, 39.5}, {55.5, 55.5}, {39.5, 55.5}},
        0x64, white);
  }
  std::vector<ossia::material_component_ptr> materials() const
  {
    return {red, green, blue, white};
  }
  std::shared_ptr<ossia::scene_state> state(int64_t version = 1) const
  {
    return sceneOf({points, lines, quad, strip}, materials(), version);
  }
};

struct Counts
{
  int red{}, green{}, blue{}, white{}, other{};
};

Counts count(const ReadbackImage& img)
{
  Counts c;
  for(int y = 0; y < img.height; ++y)
    for(int x = 0; x < img.width; ++x)
    {
      const auto p = img.at(x, y);
      const bool r = p[0] > 100, g = p[1] > 100, b = p[2] > 100;
      if(r && g && b)
        c.white++;
      else if(r && !g && !b)
        c.red++;
      else if(g && !r && !b)
        c.green++;
      else if(b && !r && !g)
        c.blue++;
      else if(r || g || b)
        c.other++;
    }
  return c;
}

// The last pixel of a line is the rasterizer's to draw or not.
void checkLines(const Counts& c)
{
  CHECK(c.blue >= 2 * 16);
  CHECK(c.blue <= 2 * 17);
  CHECK(c.green >= 32);
  CHECK(c.green <= 34);
}

struct Published
{
  std::size_t meshes{};
  std::vector<ossia::geometry::draw_command> commands;
  bool hasTopologies{};
  std::vector<uint32_t> topologies;
  bool undeclaredTopology{};
};

Published published(const score::gfx::Node& consumer)
{
  Published out;
  for(auto& [rl, r] : consumer.renderedNodes)
  {
    if(!r || !r->geometry.meshes || r->geometry.meshes->meshes.empty())
      continue;
    out.meshes = r->geometry.meshes->meshes.size();
    const auto& g = r->geometry.meshes->meshes[0];
    out.commands.assign(g.cpu_draw_commands.begin(), g.cpu_draw_commands.end());
    out.undeclaredTopology = g.find_auxiliary("_undeclared_topology") != nullptr;
    if(const auto* a = g.find_auxiliary("draw_topologies"))
    {
      out.hasTopologies = true;
      if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[a->buffer].data))
      {
        out.topologies.resize(std::size_t(a->byte_size) / 4);
        std::memcpy(
            out.topologies.data(),
            static_cast<const char*>(cpu->raw_data.get()) + a->byte_offset,
            std::size_t(a->byte_size));
      }
    }
  }
  return out;
}

struct Result
{
  bool skipped{};
  std::string err;
  std::vector<ReadbackImage> img;
  std::vector<Published> pub;
};

struct Options
{
  int pointSize{1};
  std::string state{};
  // A Flattened Scene Filter before the raster.
  int filterMode{-1};
  int filterMatch{};
  // A compute shader before the raster.
  std::string csf{};
  // The raster comes into a graph that already renders.
  bool live{};
};

Result render(
    score::gfx::GraphicsApi api, const std::vector<std::shared_ptr<ossia::scene_state>>& states,
    const Options& opt = {})
{
  Result r;
  QTemporaryDir dir;
  const QString vs = writeText(dir, "topologies.vert", vertexShader(opt.pointSize));
  const QString fs = writeText(dir, "topologies.frag", fragmentShader(opt.state));
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto source = std::make_unique<StaticSceneNode>(states.front());
    auto* sourceNode = source.get();
    const int hn = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      r.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    if(opt.filterMode >= 0)
    {
      auto filter = std::make_unique<score::gfx::FlattenedSceneFilterNode>();
      filter->process(1, ossia::value{opt.filterMode});
      filter->process(2, ossia::value{opt.filterMatch});
      const int f = p.addNode(std::move(filter));
      p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(f, 0));
      p.wire(p.nodeGeometryOut(f, 0), p.geometryIn(raster, 0));
    }
    else if(!opt.csf.empty())
    {
      const int c = p.addCsf(writeText(dir, "topologies.csf", opt.csf));
      if(c < 0)
      {
        r.err = "compute shader build failed: " + p.error();
        return;
      }
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(c, 0));
      p.wire(p.geometryOut(c, 0), p.geometryIn(raster, 0));
    }
    else
    {
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    }
    const int sink = p.addSink({kSize, kSize});
    if(!opt.live)
      p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    if(opt.live)
    {
      p.render(1);
      p.addEdgeIncremental(p.imageOut(raster, 0), p.sinkInput(sink));
    }
    for(const auto& st : states)
    {
      sourceNode->state = st;
      p.render(4);
      r.img.push_back(p.readback(sink));
      r.pub.push_back(published(*p.isf(raster)));
    }
  });
  return r;
}

void require(const Result& r, score::gfx::GraphicsApi api, std::size_t images = 1)
{
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  INFO(r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.size() == images);
  for(const auto& img : r.img)
    REQUIRE(img.valid());
}

void requireCompute(const Result& r, score::gfx::GraphicsApi api)
{
  if(const char* why = r.skipped ? nullptr : compute_shader_skip_reason(api))
    SKIP(why);
  require(r, api);
}

// Four commands for each draw of the scene, three vertices each.
constexpr const char* kSplit = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "TYPES": [ { "NAME": "Cmd", "LAYOUT": [
      { "NAME": "indexCount", "TYPE": "uint" }, { "NAME": "instanceCount", "TYPE": "uint" },
      { "NAME": "firstIndex", "TYPE": "uint" }, { "NAME": "baseVertex", "TYPE": "int" },
      { "NAME": "baseInstance", "TYPE": "uint" } ] } ],
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [],
      "INDIRECT": { "COUNT": "16", "INDEXED": true },
      "AUXILIARY": [
        { "NAME": "indirect_draw_cmds", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "cmds", "TYPE": "Cmd[]" } ] }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [16, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main()
{
  uint i = gl_GlobalInvocationID.x, draw = i / 4u, first = (i % 4u) * 3u;
  DrawIndexedIndirectCommand c = DrawIndexedIndirectCommand(0u, 0u, 0u, 0, 0u);
  if(draw < uint(indirect_draw_cmds.cmds.length()))
  {
    Cmd s = indirect_draw_cmds.cmds[draw];
    if(first < s.indexCount)
      c = DrawIndexedIndirectCommand(
          min(3u, s.indexCount - first), s.instanceCount, s.firstIndex + first, s.baseVertex,
          s.baseInstance);
  }
  ISF_INDIRECT(scene)[i] = c;
}
)";

// Writes how many of the scene's commands to draw.
constexpr const char* kCount = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [],
      "AUXILIARY": [
        { "NAME": "_indirect_draw_count", "ACCESS": "write_only", "SIZE": "4",
          "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main() { _indirect_draw_count.data[0] = 1u; }
)";

std::string declares(const std::string& topology)
{
  return R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [ { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [])"
         + (topology.empty() ? std::string{} : R"(, "TOPOLOGY": ")" + topology + '"') + R"( } ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } } ]
}*/
void main() { }
)";
}

struct CpuDraws
{
  explicit CpuDraws(bool cpu)
  {
    if(cpu)
      qputenv("SCORE_GFX_NO_GPU_INDIRECT", "1");
  }
  ~CpuDraws() { qunsetenv("SCORE_GFX_NO_GPU_INDIRECT"); }
};
}

TEST_CASE("the points and lines of a scene are points and lines", "[gfx][scene][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool cpuDraws = GENERATE(false, true);
  const bool live = GENERATE(false, true);
  CAPTURE(backend_name(api), cpuDraws, live);
  const CpuDraws env{cpuDraws};

  const World world;
  const auto r = render(api, {world.state()}, {.live = live});
  require(r, api);
  const Counts c = count(r.img[0]);
  CAPTURE(c.red, c.green, c.blue, c.white, c.other);
  CHECK(c.red == 4);
  CHECK(c.white == 256);
  CHECK(c.other == 0);
  checkLines(c);

  // One geometry, the triangles first.
  const auto& pub = r.pub[0];
  CHECK(pub.meshes == 1);
  REQUIRE(pub.commands.size() == 4);
  using G = ossia::geometry;
  auto topologies = pub.topologies;
  REQUIRE(topologies.size() == 4);
  CHECK(topologies[0] == G::triangles);
  std::ranges::sort(topologies);
  std::vector<uint32_t> all{G::triangles, G::points, G::lines, G::line_strip};
  std::ranges::sort(all);
  CHECK(topologies == all);
  CHECK(pub.commands[0].index_or_vertex_count == 6);
}

TEST_CASE("a scene of triangles publishes no topologies", "[gfx][scene][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World world;
  // In the order of the scene, whatever their size.
  const auto a = mesh(Topology::triangles, {{4, 4}, {20, 4}, {4, 20}}, 0x65, world.red);
  const auto b = mesh(Topology::triangles, {{4, 40}, {20, 40}, {4, 56}}, 0x66, world.blue);
  const auto r = render(api, {sceneOf({a, world.quad, b}, world.materials())});
  require(r, api);
  const auto& pub = r.pub[0];
  CHECK(pub.meshes == 1);
  CHECK_FALSE(pub.hasTopologies);
  REQUIRE(pub.commands.size() == 3);
  CHECK(pub.commands[0].index_or_vertex_count == 3);
  CHECK(pub.commands[1].index_or_vertex_count == 6);
  CHECK(pub.commands[2].index_or_vertex_count == 3);
}

TEST_CASE("the points of a scene have the size the shader gives them", "[gfx][scene][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
#if defined(_WIN32)
  if(api == score::gfx::GraphicsApi::D3D11 || api == score::gfx::GraphicsApi::D3D12)
    SKIP("Direct3D draws the points of an indirect draw one pixel wide");
#endif
  const World world;
  const auto r = render(api, {world.state()}, {.pointSize = 4});
  require(r, api);
  const Counts c = count(r.img[0]);
  CAPTURE(c.red, c.green, c.blue, c.white, c.other);
  // A point covers 4 x 4 pixels, one more on a side where its edge is on the
  // centres of the pixels.
  CHECK(c.red >= 4 * 16);
  CHECK(c.red <= 4 * 25);
  CHECK(c.white == 256);
  checkLines(c);
}

TEST_CASE(
    "the blended points of a scene are drawn over what is behind them",
    "[gfx][scene][topology][blend]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // Half transparent points in front of a white quad, first in the scene:
  // drawn first, or as triangles, they would not be pink pixels on it.
  auto pointMaterial = material({1, 0, 0, 0.5f}, 0x51, true);
  auto white = material(kWhite, 0x54);
  const auto points = mesh(
      Topology::points, {{20, 20}, {30, 20}, {20, 30}, {30, 30}}, 0x61, pointMaterial, {}, 0.75f);
  const auto quad = mesh(
      Topology::triangles,
      {{7.5, 7.5}, {55.5, 7.5}, {55.5, 55.5}, {7.5, 7.5}, {55.5, 55.5}, {7.5, 55.5}}, 0x64,
      white, {}, 0.25f);
  const auto r = render(
      api, {sceneOf({points, quad}, {pointMaterial, white})}, {.state = kBlend});
  require(r, api);
  int pink = 0, plain = 0;
  for(int y = 0; y < kSize; ++y)
    for(int x = 0; x < kSize; ++x)
    {
      const auto p = r.img[0].at(x, y);
      plain += p[0] > 250 && p[1] > 250 && p[2] > 250;
      pink += p[0] > 250 && p[1] > 100 && p[1] < 160 && p[2] > 100 && p[2] < 160;
    }
  CHECK(pink == 4);
  CHECK(plain == 48 * 48 - 4);
}

TEST_CASE("the instances of a point prototype are points", "[gfx][scene][topology][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World world;
  auto group = std::make_shared<ossia::instance_component>();
  group->prototype = world.points;
  group->instance_count = 3;
  group->transform_type = ossia::instance_component::transform_format::translation;
  const float step = 4.f / (kSize / 2);
  group->instance_transforms = scene::cpu_buffer(
      {0, 0, 0, step, 0, 0, 0, step, 0}, ossia::buffer_data::usage::storage_buffer);
  group->dirty_index = 1;
  const auto r = render(
      api,
      {sceneOf({ossia::instance_component_ptr(group), world.quad}, world.materials())});
  require(r, api);
  const Counts c = count(r.img[0]);
  CAPTURE(c.red, c.green, c.blue, c.white, c.other);
  CHECK(c.red == 12);
  CHECK(c.white == 256);
}

TEST_CASE(
    "a change of colour or of topology reaches the points of a scene",
    "[gfx][scene][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World first;
  // The same meshes, the points blue and the lines red: the draws keep their
  // commands, whose rows are written again.
  World recoloured;
  recoloured.red = material(kBlue, 0x51);
  recoloured.blue = material(kRed, 0x53);
  recoloured.points
      = mesh(Topology::points, {{8, 8}, {24, 8}, {8, 24}, {24, 24}}, 0x61, recoloured.red);
  recoloured.lines = mesh(
      Topology::lines, {{4, 40}, {4, 50}, {20, 40}, {20, 50}}, 0x62, recoloured.blue,
      {0, 2, 1, 3});
  // The lines of the same stable id, as points.
  World retyped;
  retyped.lines = mesh(
      Topology::points, {{4, 40}, {4, 50}, {20, 40}, {20, 50}}, 0x62, retyped.blue,
      {0, 2, 1, 3});
  const auto r = render(api, {first.state(1), recoloured.state(2), retyped.state(3)});
  require(r, api, 3);
  {
    const Counts c = count(r.img[1]);
    CAPTURE(c.red, c.green, c.blue, c.white, c.other);
    CHECK(c.blue == 4);
    CHECK(c.red >= 32);
    CHECK(c.red <= 34);
    CHECK(c.white == 256);
  }
  {
    const Counts c = count(r.img[2]);
    CAPTURE(c.red, c.green, c.blue, c.white, c.other);
    CHECK(c.red == 4);
    CHECK(c.blue == 4);
    CHECK(c.white == 256);
  }
}

TEST_CASE(
    "a shader that declares its topology draws a scene in it", "[gfx][scene][topology]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World world;

  SECTION("triangles: without the points and lines")
  {
    const auto r = render(api, {world.state()}, {.state = R"(, "TOPOLOGY": "triangles")"});
    require(r, api);
    const Counts c = count(r.img[0]);
    CHECK(c.white == 256);
    CHECK(c.red + c.green + c.blue + c.other == 0);
  }
  SECTION("points: every vertex")
  {
    const auto r = render(api, {world.state()}, {.state = R"(, "TOPOLOGY": "points")"});
    require(r, api);
    const Counts c = count(r.img[0]);
    CHECK(c.red == 4);
    CHECK(c.green == 3);
    CHECK(c.blue == 4);
    CHECK(c.white <= 4);
  }
}

TEST_CASE(
    "the Flattened Scene Filter selects the draws of a scene by topology",
    "[gfx][scene][topology][scene-filter]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World world;

  SECTION("only the points")
  {
    const auto r = render(
        api, {world.state()},
        {.filterMode = 10, .filterMatch = int(ossia::geometry::points)});
    require(r, api);
    const Counts c = count(r.img[0]);
    CHECK(c.red == 4);
    CHECK(c.green + c.blue + c.white + c.other == 0);
  }
  SECTION("all but the triangles")
  {
    const auto r = render(
        api, {world.state()},
        {.filterMode = 11, .filterMatch = int(ossia::geometry::triangles)});
    require(r, api);
    const Counts c = count(r.img[0]);
    CHECK(c.red == 4);
    CHECK(c.white == 0);
    checkLines(c);
  }
}

TEST_CASE(
    "a compute shader's own commands are not taken for those of the scene",
    "[gfx][scene][topology][csf]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The other mesh: none, points, blended points, triangles.
  const int other = GENERATE(0, 1, 2, 3);
  CAPTURE(backend_name(api), other);
  const World world{kRed, other == 2};
  const auto triangles = mesh(
      Topology::triangles, {{8, 8}, {24, 8}, {8, 24}, {24, 24}}, 0x61, world.red);
  std::vector<ossia::scene_payload> what{world.quad};
  if(other)
    what.push_back(other == 3 ? triangles : world.points);
  const auto r = render(api, {sceneOf(what, world.materials())}, {.csf = kSplit});
  requireCompute(r, api);
  CHECK(count(r.img[0]).white == 256);
  CHECK_FALSE(r.pub[0].hasTopologies);
}

TEST_CASE(
    "a compute shader that declares a topology does not pass on those of the scene",
    "[gfx][scene][topology][csf]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string topology = GENERATE("", "triangles", "points");
  CAPTURE(backend_name(api), topology);
  const World world;
  const auto r = render(
      api, {sceneOf({world.quad, world.points}, world.materials())},
      {.csf = declares(topology)});
  requireCompute(r, api);
  const Counts c = count(r.img[0]);
  CAPTURE(c.red, c.white);
  CHECK(r.pub[0].hasTopologies == topology.empty());
  // The scene has said which.
  CHECK_FALSE(r.pub[0].undeclaredTopology);
  // The raster draws triangles, but the points the scene says are points.
  CHECK(c.white == 256);
  if(topology.empty())
    CHECK(c.red == 4);
}

TEST_CASE(
    "the draw count the GPU wrote holds for a scene of several topologies",
    "[gfx][scene][topology][csf]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const World world;
  const auto r = render(
      api, {sceneOf({world.points, world.quad}, world.materials())}, {.csf = kCount});
  requireCompute(r, api);
  const Counts c = count(r.img[0]);
  // The triangles come first in the commands.
  CHECK(c.white == 256);
  CHECK(c.red == 0);
}

// Blended draws test depth and write none: a surface behind another one shows
// through it, whichever is drawn first. A raster that comes into a graph that
// renders already used to write it, and hid what was drawn after and behind.
TEST_CASE(
    "a transparent surface does not hide the one behind it",
    "[gfx][scene][blend][incremental]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool live = GENERATE(false, true);
  const float first = GENERATE(0.25f, 0.75f);
  CAPTURE(backend_name(api), live, first);

  const auto red = material({1, 0, 0, 0.5f}, 0x51, true);
  const auto green = material({0, 1, 0, 0.5f}, 0x52, true);
  const std::vector<Pixel> square{{15.5, 15.5}, {47.5, 15.5}, {47.5, 47.5},
                                  {15.5, 15.5}, {47.5, 47.5}, {15.5, 47.5}};
  const auto world = sceneOf(
      {mesh(Topology::triangles, square, 0x61, red, {}, first),
       mesh(Topology::triangles, square, 0x62, green, {}, 1.f - first)},
      {red, green});
  const auto r = render(api, {world}, {.state = kBlend, .live = live});
  require(r, api);

  int both = 0, one = 0;
  for(int y = 0; y < kSize; ++y)
    for(int x = 0; x < kSize; ++x)
    {
      const auto p = r.img[0].at(x, y);
      const bool a = p[0] > 40, b = p[1] > 40;
      both += a && b;
      one += a != b;
    }
  CHECK(both == 32 * 32);
  CHECK(one == 0);
}

namespace
{
constexpr const char* kAddedPoints = R"(, "TOPOLOGY": "points",
  "DEPTH_COMPARE": "always", "BLEND": { "ENABLE": true,
  "SRC_COLOR": "one", "DST_COLOR": "one", "OP_COLOR": "add",
  "SRC_ALPHA": "one", "DST_ALPHA": "one", "OP_ALPHA": "add" })";

// Pixels by how many times a fifth of red, green or blue was added to them.
struct Added
{
  int once{}, more{};
};
std::array<Added, 3> added(const ReadbackImage& img)
{
  std::array<Added, 3> n{};
  for(int y = 0; y < img.height; ++y)
    for(int x = 0; x < img.width; ++x)
      for(int c = 0; c < 3; ++c)
      {
        const int v = img.at(x, y)[c];
        n[c].once += v > 40 && v < 62;
        n[c].more += v >= 62;
      }
  return n;
}
}

// A vertex of a mesh is in several triangles: as points, it was drawn once for
// each of them.
TEST_CASE(
    "a mesh drawn as points draws each vertex once", "[gfx][scene][topology][points]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool cpuDraws = GENERATE(false, true);
  CAPTURE(backend_name(api), cpuDraws);
  const CpuDraws env{cpuDraws};

  const bool blended = GENERATE(false, true);
  CAPTURE(blended);
  const auto red = material({0.2f, 0, 0, 1}, 0x51);
  const auto green = material({0, 0.2f, 0, 1}, 0x52, blended);
  const auto blue = material({0, 0, 0.2f, 1}, 0x53);
  const std::vector<uint32_t> quadIndices{0, 1, 2, 0, 2, 3};
  const auto quad = mesh(
      Topology::triangles, {{4, 4}, {20, 4}, {20, 20}, {4, 20}}, 0x61, red, quadIndices);
  // Its second vertex is in no triangle.
  const auto gap = mesh(
      Topology::triangles, {{40, 4}, {48, 12}, {56, 4}, {56, 20}, {40, 20}}, 0x62, green,
      {4, 3, 2, 4, 2, 0});
  // No vertex of it is in two triangles.
  const auto single = mesh(
      Topology::triangles, {{4, 40}, {20, 40}, {4, 56}}, 0x63, blue, {0, 1, 2});
  const auto world = sceneOf({quad, gap, single}, {red, green, blue});

  const auto check = [](const ReadbackImage& img, int r, int g, int b) {
    const auto n = added(img);
    CHECK(n[0].once == r);
    CHECK(n[1].once == g);
    CHECK(n[2].once == b);
    CHECK(n[0].more + n[1].more + n[2].more == 0);
  };

  SECTION("the draws of a scene")
  {
    const auto r = render(api, {world}, {.state = kAddedPoints});
    require(r, api);
    check(r.img[0], 4, 4, 3);
  }
  SECTION("another scene, then the first one")
  {
    const auto other = sceneOf({single, gap}, {red, green, blue}, 2);
    const auto again = sceneOf({quad, gap, single}, {red, green, blue}, 3);
    const auto r = render(api, {world, other, again}, {.state = kAddedPoints});
    require(r, api, 3);
    check(r.img[0], 4, 4, 3);
    check(r.img[1], 0, 4, 3);
    check(r.img[2], 4, 4, 3);
  }
  SECTION("instances of a mesh")
  {
    auto group = std::make_shared<ossia::instance_component>();
    group->prototype = quad;
    group->instance_count = 3;
    group->transform_type = ossia::instance_component::transform_format::translation;
    const float step = 4.f / (kSize / 2);
    group->instance_transforms = scene::cpu_buffer(
        {0, 0, 0, step, 0, 0, 0, step, 0}, ossia::buffer_data::usage::storage_buffer);
    group->dirty_index = 1;
    const auto r = render(
        api,
        {sceneOf({ossia::instance_component_ptr(group), gap}, {red, green})},
        {.state = kAddedPoints});
    require(r, api);
    check(r.img[0], 12, 4, 0);
  }
  SECTION("some draws of a scene")
  {
    const auto points = mesh(Topology::points, {{8, 8}}, 0x64, blue);
    const auto r = render(
        api, {sceneOf({points, gap, quad}, {red, green, blue})},
        {.state = kAddedPoints,
         .filterMode = 10,
         .filterMatch = int(ossia::geometry::triangles)});
    require(r, api);
    check(r.img[0], 4, 4, 0);
  }
  SECTION("after a compute shader that leaves the draws alone")
  {
    const auto r
        = render(api, {world}, {.state = kAddedPoints, .csf = declares("")});
    requireCompute(r, api);
    check(r.img[0], 4, 4, 3);
  }
}

TEST_CASE(
    "the commands a compute shader writes are drawn as points as they are",
    "[gfx][scene][topology][points][csf]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const auto red = material({0.2f, 0, 0, 1}, 0x51);
  const auto quad = mesh(
      Topology::triangles, {{4, 4}, {20, 4}, {20, 20}, {4, 20}}, 0x61, red,
      {0, 1, 2, 0, 2, 3});
  const auto r = render(
      api, {sceneOf({quad}, {red})}, {.state = kAddedPoints, .csf = kSplit});
  requireCompute(r, api);
  const auto n = added(r.img[0]);
  CHECK(n[0].once == 2);
  CHECK(n[0].more == 2);
}

// Without a Scene Preprocessor. Indices in a GPU buffer stay as they are: the
// CPU does not have them.
TEST_CASE(
    "the meshes of a geometry drawn as points draw each vertex once",
    "[gfx][topology][points]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool gpu = GENERATE(false, true);
  CAPTURE(backend_name(api), gpu);

  const auto source = [](const std::vector<Pixel>& at, std::vector<uint32_t> index) {
    SourceMesh m;
    for(const auto& p : at)
      m.data.insert(m.data.end(), {ndc(p.x), ndc(p.y), 0.5f});
    m.vertices = int(at.size());
    m.stride = 12;
    m.attributes.push_back(
        {ossia::attribute_semantic::position, ossia::geometry::attribute::float3, 0});
    m.index = std::move(index);
    m.topology = ossia::geometry::triangles;
    return m;
  };
  const std::vector<SourceMesh> meshes{
      source({{4, 4}, {20, 4}, {20, 20}, {4, 20}}, {0, 1, 2, 0, 2, 3}),
      source({{40, 4}, {56, 4}, {40, 20}}, {0, 1, 2}),
      source({{4, 40}, {20, 40}, {20, 56}, {4, 56}}, {2, 1, 0, 2, 0, 3})};

  Result r;
  QTemporaryDir dir;
  const QString vs = writeText(dir, "points.vert", R"(void main()
{
  isf_vertShaderInit();
  gl_Position = clipSpaceCorrMatrix * vec4(position, 1.0);
  isf_vertShaderFinish();
}
)");
  const QString fs = writeText(
      dir, "points.frag", std::string{R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec3", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none", "DEPTH_TEST": false, "DEPTH_WRITE": false)"}
          + kAddedPoints + R"( }
}*/
void main() { isf_FragColor = vec4(0.2, 0.0, 0.0, 1.0); }
)");
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int src = p.addNode(std::make_unique<MeshListSourceNode>(meshes, gpu));
    const int raster = p.addRaster(vs, fs);
    if(src < 0 || raster < 0)
    {
      r.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(src, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    r.img.push_back(p.readback(sink));
  });
  require(r, api);
  const auto n = added(r.img[0]);
  CHECK(n[0].once == (gpu ? 7 : 11));
  CHECK(n[0].more == (gpu ? 4 : 0));
}

TEST_CASE("the vertices of a mesh are listed once, in the order of its indices",
          "[gfx][topology][points]")
{
  using G = ossia::geometry;
  const auto meshOf = [](auto indices, int vertices, int64_t offset = 0) {
    using T = typename decltype(indices)::value_type;
    auto owned = std::make_shared<decltype(indices)>(std::move(indices));
    G g;
    g.topology = G::triangles;
    g.vertices = vertices;
    g.indices = int(owned->size() - offset / sizeof(T));
    g.instances = 2;
    g.buffers.push_back(
        {.data = G::cpu_buffer{
             std::shared_ptr<void>(owned, owned->data()),
             int64_t(owned->size() * sizeof(T))}});
    g.index.buffer = 0;
    g.index.byte_offset = offset;
    g.index.format
        = sizeof(T) == 2 ? decltype(g.index)::uint16 : decltype(g.index)::uint32;
    return g;
  };
  const auto list = [](const G& a) {
    ossia::mesh_list l;
    l.meshes.push_back(a);
    return l;
  };
  using Vertices = std::vector<uint32_t>;
  const auto vertices = [](const score::gfx::PointDraws& p) {
    return Vertices(p.vertices().begin(), p.vertices().end());
  };
  score::gfx::PointDraws points;

  CHECK(points.update(list(meshOf(Vertices{3, 0, 4, 3, 4, 1}, 5))));
  CHECK(vertices(points) == Vertices{3, 0, 4, 1});
  REQUIRE(points.mesh(0));
  CHECK(points.mesh(0)->commands[0].index_or_vertex_count == 4);
  CHECK(points.mesh(0)->commands[0].instance_count == 2);

  CHECK(points.update(list(meshOf(std::vector<uint16_t>{9, 2, 1, 2, 0}, 3, 2))));
  CHECK(vertices(points) == Vertices{2, 1, 0});

  // Nothing repeats; an index that names no vertex.
  CHECK(points.update(list(meshOf(Vertices{2, 1, 0}, 3))));
  CHECK_FALSE(points.mesh(0));
  CHECK_FALSE(points.update(list(meshOf(Vertices{0, 1, 3, 0}, 3))));
  CHECK_FALSE(points.mesh(0));
}
