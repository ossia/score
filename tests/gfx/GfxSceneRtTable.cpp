// The Scene Preprocessor's vertex streams and per-draw table, as a shader
// that does not rasterize the scene reads them.
//
// The merged geometry's vertex and index buffers are published by name
// (`scene_vtx_position`, `scene_vtx_normal`, `scene_vtx_texcoord0`,
// `scene_vtx_tangent`, `scene_vtx_color0`, `scene_vtx_texcoord1`,
// `scene_indices`), always: they are the buffers the vertex bindings name.
// The table that says where each draw's mesh is in them, `scene_rt_draws`, is
// only made for consumers that ask (Node::sceneTlasRequest), which a ray
// tracing pipeline tracing `scene_tlas` does.
//
// rts-table.rt writes, for every draw, its row of the table and the
// attributes of the three vertices of its first triangle, found through the
// row and the index stream. They are compared with the meshes the scene was
// made of, bit for bit.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;

namespace
{
// 12 table words and 24 vertex words, two pixels each.
constexpr int W = 72;
constexpr int H = 4;

const char* const kStreams[] = {
    "scene_vtx_position", "scene_vtx_normal", "scene_vtx_texcoord0", "scene_vtx_tangent",
    "scene_vtx_color0",   "scene_vtx_texcoord1", "scene_indices"};

struct World
{
  std::shared_ptr<ossia::material_component> materialA = makeMaterial(0x7AB1E0A);
  std::shared_ptr<ossia::material_component> materialB = makeMaterial(0x7AB1E0B);
  MeshData quadData = quad(0.5f, 0.25f, 3.f, {0.f, 0.6f, 0.8f});
  MeshData triData = triangle(0.75f);
  ossia::mesh_component_ptr quadMesh, triMesh;

  World()
  {
    materialA->double_sided = true;
    materialA->alpha = ossia::alpha_mode::mask;
    quadMesh = makeMesh(quadData, 0x7AB1E01, materialA);
    triMesh = makeMesh(triData, 0x7AB1E02, materialB);
  }

  std::vector<ossia::material_component_ptr> materials() const
  {
    return {materialA, materialB};
  }

  // The quad, the triangle, the quad again: three draws, two meshes.
  std::shared_ptr<ossia::scene_state> three(float triX, int64_t version) const
  {
    return makeScene(
        {{quadMesh, {-1.f, 0.f, 0.f}}, {triMesh, {triX, 0.f, 0.f}}, {quadMesh, {1.f, 1.f, 0.f}}},
        materials(), version);
  }
  // The first quad removed.
  std::shared_ptr<ossia::scene_state> two(int64_t version) const
  {
    return makeScene(
        {{triMesh, {0.f, 0.f, 0.f}}, {quadMesh, {1.f, 1.f, 0.f}}}, materials(), version);
  }
};

struct Published
{
  bool hasGeometry{};
  std::vector<std::string> auxiliaries;
  std::size_t accelerationStructures{};
  const void* meshList{};

  bool has(std::string_view name) const
  {
    return std::find(auxiliaries.begin(), auxiliaries.end(), name) != auxiliaries.end();
  }
};

Published published(score::gfx::Node& consumer)
{
  Published out;
  auto [rl, r] = rendererOf(consumer);
  if(const auto* g = receivedGeometry(consumer))
  {
    out.hasGeometry = true;
    for(const auto& a : g->auxiliary)
      out.auxiliaries.push_back(a.name);
    out.accelerationStructures = g->auxiliary_acceleration_structures.size();
    out.meshList = r->geometry.meshes.get();
  }
  return out;
}

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  // Whether the device can trace: the pictures exist.
  bool traced{};
  std::string backend;
  ossia::flat_map<std::string, ReadbackImage> img;
  ossia::flat_map<std::string, Published> pub;
  ossia::flat_map<std::string, std::string> refusal;
};

// One picture per scene, by name.
using Steps
    = std::vector<std::pair<std::string, std::shared_ptr<ossia::scene_state>>>;

// scene -> preprocessor -> rts-table.rt -> sink.
Out runTable(score::gfx::GraphicsApi api, const Steps& steps)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto scene = std::make_unique<scene::StaticSceneNode>(steps.front().second);
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rts-table.rt"));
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
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
    out.traced = rtUnavailable(p).empty();

    const auto grab = [&](const std::string& name) {
      out.img[name] = p.readback(sink);
      out.pub[name] = published(*p.isf(node));
      out.refusal[name] = rtStats(*p.isf(node)).refusal;
    };

    for(const auto& [name, state] : steps)
    {
      sceneNode->state = state;
      p.render(4);
      grab(name);
    }
  });
  return out;
}

// scene -> preprocessor -> a raster shader -> sink: nothing asks for ray
// tracing.
Out runRaster(score::gfx::GraphicsApi api)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const World world;
    const int sceneIdx
        = p.addNode(std::make_unique<scene::StaticSceneNode>(world.three(0.f, 1)));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus("guide-rawraster-scene.vs"), corpus("guide-rawraster-scene.fs"));
    if(sceneIdx < 0 || flat < 0 || raster < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({64, 64});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    out.backend = p.backend();
    p.render(4);
    out.img["first"] = p.readback(sink);
    out.pub["first"] = published(*p.isf(raster));
  });
  return out;
}

const Out& table()
{
  static const Out out = [] {
    const World world;
    // The triangle moves: transforms only, the preprocessor's fast path. Then
    // a draw is removed: the commands after it move up.
    return runTable(
        platform_backends().front(), {{"first", world.three(0.f, 1)},
                                      {"moved", world.three(0.5f, 2)},
                                      {"removed", world.two(3)}});
  }();
  return out;
}

const Out& raster()
{
  static const Out out = runRaster(platform_backends().front());
  return out;
}

const Out& usable(const Out& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  return out;
}

// The pictures need a device that traces.
const Out& traced()
{
  REQUIRE_FALSE(platform_backends().empty());
  const Out& out = usable(table());
  if(!out.traced)
    SKIP("the per-draw table is read back through a ray tracing pipeline, which this "
         "run cannot make ("
         << out.backend << ")");
  return out;
}

const ReadbackImage& image(const Out& out, const char* name)
{
  const auto it = out.img.find(name);
  REQUIRE(it != out.img.end());
  INFO("refusal: " << out.refusal.at(name));
  REQUIRE(out.refusal.at(name).empty());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  return it->second;
}

score::gfx::SceneRtDrawGPU row(const ReadbackImage& img, int draw)
{
  score::gfx::SceneRtDrawGPU r;
  uint32_t words[12];
  for(int i = 0; i < 12; i++)
    words[i] = word(img, i, draw);
  std::memcpy(&r, words, sizeof(r));
  return r;
}

// The attributes of the first triangle of `draw`, as the shader read them
// through the table, against the mesh the draw was made of.
void checkFirstTriangle(const ReadbackImage& img, int draw, const MeshData& mesh)
{
  for(int corner = 0; corner < 3; corner++)
  {
    const uint32_t v = mesh.indices[corner];
    const int base = 12 + corner * 8;
    for(int k = 0; k < 3; k++)
    {
      INFO("draw " << draw << ", corner " << corner << ", component " << k);
      CHECK(wordAsFloat(img, base + k, draw) == mesh.positions[v * 3 + k]);
      CHECK(wordAsFloat(img, base + 3 + k, draw) == mesh.normals[v * 3 + k]);
    }
    for(int k = 0; k < 2; k++)
    {
      INFO("draw " << draw << ", corner " << corner << ", uv " << k);
      CHECK(wordAsFloat(img, base + 6 + k, draw) == mesh.uvs[v * 2 + k]);
    }
  }
}
}

TEST_CASE(
    "scene_rt_draws: a row per draw, which finds the draw's vertices in the streams",
    "[gfx][rt][scene][table][vulkan]")
{
  const Out& out = traced();
  const auto& img = image(out, "first");
  const World world;
  using namespace score::gfx;

  const SceneRtDrawGPU quad0 = row(img, 0);
  const SceneRtDrawGPU tri = row(img, 1);
  const SceneRtDrawGPU quad1 = row(img, 2);

  // The counts of the meshes.
  CHECK(quad0.index_count == 6);
  CHECK(quad0.vertex_count == 4);
  CHECK(tri.index_count == 3);
  CHECK(tri.vertex_count == 3);
  CHECK(quad1.index_count == 6);
  CHECK(quad1.vertex_count == 4);

  // Two draws of one mesh read the same vertices; the other mesh is
  // elsewhere in the streams.
  CHECK(quad0.first_index == quad1.first_index);
  CHECK(quad0.base_vertex == quad1.base_vertex);
  CHECK(tri.first_index != quad0.first_index);
  CHECK(tri.base_vertex != quad0.base_vertex);

  // The materials: a slot of scene_materials each, not the default one.
  CHECK(quad0.material_index == quad1.material_index);
  CHECK(tri.material_index != quad0.material_index);
  CHECK(quad0.material_index != 0);
  CHECK(tri.material_index != 0);
  CHECK(quad0.flags == (SceneRtDrawFlag::DoubleSided | SceneRtDrawFlag::AlphaMask));
  CHECK(tri.flags == 0);
  CHECK(quad1.flags == quad0.flags);

  // One instance each, in the order of the draws.
  CHECK(quad0.tlas_instance_base == 0);
  CHECK(tri.tlas_instance_base == 1);
  CHECK(quad1.tlas_instance_base == 2);
  CHECK(quad0.inst_slot_base == 0);
  CHECK(tri.inst_slot_base == 1);
  CHECK(quad1.inst_slot_base == 2);

  // Nothing is deformed, nothing emits.
  for(const auto& r : {quad0, tri, quad1})
  {
    CHECK(r.deformed_vertex == 0xFFFFFFFFu);
    CHECK(r.deformed_vertex_prev == 0xFFFFFFFFu);
    CHECK(r.emitter_index == 0xFFFFFFFFu);
  }

  // And what the row is for.
  checkFirstTriangle(img, 0, world.quadData);
  checkFirstTriangle(img, 1, world.triData);
  checkFirstTriangle(img, 2, world.quadData);

  // No fourth draw: the row past the last one was never written by this
  // scene. (The buffer is at least a row long; what is past the rows is not
  // read by a shader that stays within scene_counts.)
  CHECK(out.pub.at("first").has("scene_rt_draws"));
}

TEST_CASE(
    "scene_rt_draws: unchanged by a transform, rewritten when the draws change",
    "[gfx][rt][scene][table][vulkan]")
{
  const Out& out = traced();
  const auto& first = image(out, "first");
  const auto& moved = image(out, "moved");
  const World world;

  // A transform is not in the table: every word is what it was, and the
  // geometry was not published again.
  for(int draw = 0; draw < 3; draw++)
    for(int i = 0; i < 36; i++)
    {
      INFO("draw " << draw << ", word " << i);
      CHECK(word(moved, i, draw) == word(first, i, draw));
    }
  CHECK(out.pub.at("moved").meshList == out.pub.at("first").meshList);

  // The first quad removed: the triangle is draw 0, the other quad draw 1.
  const auto& removed = image(out, "removed");
  CHECK(out.pub.at("removed").meshList != out.pub.at("first").meshList);
  const auto tri = row(removed, 0);
  const auto quad1 = row(removed, 1);
  CHECK(tri.index_count == 3);
  CHECK(quad1.index_count == 6);
  CHECK(tri.tlas_instance_base == 0);
  CHECK(quad1.tlas_instance_base == 1);
  CHECK(tri.inst_slot_base == 0);
  CHECK(quad1.inst_slot_base == 1);
  // The meshes did not move in the streams.
  CHECK(tri.first_index == row(first, 1).first_index);
  CHECK(tri.base_vertex == row(first, 1).base_vertex);
  CHECK(quad1.first_index == row(first, 2).first_index);
  CHECK(quad1.base_vertex == row(first, 2).base_vertex);
  checkFirstTriangle(removed, 0, world.triData);
  checkFirstTriangle(removed, 1, world.quadData);
}

TEST_CASE(
    "scene_rt_draws: points and lines have a row and are in no top level structure",
    "[gfx][rt][scene][table][topology][vulkan]")
{
  REQUIRE_FALSE(platform_backends().empty());
  const World world;
  // The vertices of the quad, as the points and the line strip of it: six
  // indices each, two triangles if they were read as some.
  const auto as = [&](ossia::primitive_topology t, uint64_t id) {
    auto m = std::make_shared<ossia::mesh_component>(
        *makeMesh(world.quadData, id, world.materialB));
    m->primitives[0].topology = t;
    return ossia::mesh_component_ptr(std::move(m));
  };
  const auto points = as(ossia::primitive_topology::points, 0x7AB1E03);
  const auto strip = as(ossia::primitive_topology::line_strip, 0x7AB1E04);
  const auto instances = instanceGroup(points, 2);
  const Out ran = runTable(
      platform_backends().front(),
      {{"first",
        makeScene(
            {{points, {-1.f, 0.f, 0.f}},
             {world.quadMesh, {0.f, 0.f, 0.f}},
             {strip, {1.f, 0.f, 0.f}},
             {.at = {0.f, 1.f, 0.f}, .instances = instances}},
            world.materials(), 1)}});
  const Out& out = usable(ran);
  if(!out.traced)
    SKIP("the per-draw table is read back through a ray tracing pipeline, which this "
         "run cannot make ("
         << out.backend << ")");
  const auto& img = image(out, "first");
  // The triangles first, then the others, the instance groups last.
  CHECK(row(img, 0).tlas_instance_base == 0);
  checkFirstTriangle(img, 0, world.quadData);
  for(int draw = 1; draw < 4; draw++)
  {
    INFO("draw " << draw);
    const auto r = row(img, draw);
    CHECK(r.index_count == 6);
    CHECK(r.material_index != row(img, 0).material_index);
    CHECK(r.tlas_instance_base == 0xFFFFFFFFu);
  }
}

TEST_CASE(
    "the vertex streams are published by name to every consumer, the table to those "
    "that ask",
    "[gfx][rt][scene][table]")
{
  REQUIRE_FALSE(platform_backends().empty());

  SECTION("a raster consumer: the streams, no table")
  {
    const Out& out = usable(raster());
    const Published& pub = out.pub.at("first");
    REQUIRE(pub.hasGeometry);
    for(const char* name : kStreams)
    {
      INFO(name);
      CHECK(pub.has(name));
    }
    CHECK_FALSE(pub.has("scene_rt_draws"));
    CHECK(pub.accelerationStructures == 0);
    // And the raster still draws: the picture is not empty.
    const auto& img = out.img.at("first");
    REQUIRE(img.valid());
    bool drawn = false;
    for(int y = 0; y < img.height && !drawn; y++)
      for(int x = 0; x < img.width && !drawn; x++)
        drawn = pixel(img, x, y) != pixel(img, 0, 0);
    CHECK(drawn);
  }

  SECTION("a ray tracing consumer: the streams and the table, on any backend")
  {
    // The node asks whatever the device can do; where it cannot trace, the
    // table is an ordinary buffer nobody reads.
    const Out& out = usable(table());
    const Published& pub = out.pub.at("first");
    REQUIRE(pub.hasGeometry);
    for(const char* name : kStreams)
    {
      INFO(name);
      CHECK(pub.has(name));
    }
    CHECK(pub.has("scene_rt_draws"));
  }
}

namespace
{
// scene -> preprocessor -> rts-table.rt -> sink, and -> rts-emitters.rt, which
// asks for the emitter tables, until its cable is removed. The triangle emits.
Out runEmitterRows()
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const World world;
    for(float& f : world.materialB->emissive_factor)
      f = 1.f;
    world.materialB->emissive_strength = 1.f;
    auto scene = std::make_unique<scene::StaticSceneNode>(world.three(0.f, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rts-table.rt"));
    const int sampler = p.addRaytrace(fixture("rts-emitters.rt"));
    if(sceneIdx < 0 || flat < 0 || node < 0 || sampler < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(sampler, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    const int samplerSink = p.addSink({16, 16});
    p.wire(p.imageOut(sampler, 0), p.sinkInput(samplerSink));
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
    out.backend = p.backend();
    out.traced = rtUnavailable(p).empty();
    if(!out.traced)
      return;

    const auto grab = [&](const std::string& name) {
      out.img[name] = p.readback(sink);
      out.refusal[name] = rtStats(*p.isf(node)).refusal;
    };

    p.render(4);
    grab("asked");

    // Nothing asks for the emitter tables any more: they go.
    p.removeEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(sampler, 0));
    p.render(3);
    grab("gone");

    // The triangle moves: transforms only, the rows are brought up to date
    // in place.
    sceneNode->state = world.three(0.5f, 2);
    p.render(3);
    grab("moved");
  });
  return out;
}
}

TEST_CASE(
    "scene_rt_draws: no row names an emitter once the emitter tables are gone",
    "[gfx][rt][scene][table][emitters][vulkan]")
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Out ran = runEmitterRows();
  const Out& out = usable(ran);
  if(!out.traced)
    SKIP("the per-draw table is read back through a ray tracing pipeline, which this "
         "run cannot make ("
         << out.backend << ")");

  // While a consumer asks: the triangle, the one draw that emits, has the
  // first row of the emitter tables.
  {
    const auto& img = image(out, "asked");
    CHECK(row(img, 0).emitter_index == 0xFFFFFFFFu);
    CHECK(row(img, 1).emitter_index == 0);
    CHECK(row(img, 2).emitter_index == 0xFFFFFFFFu);
  }
  for(const char* name : {"gone", "moved"})
  {
    INFO(name);
    const auto& img = image(out, name);
    for(int draw = 0; draw < 3; draw++)
    {
      INFO("draw " << draw);
      CHECK(row(img, draw).emitter_index == 0xFFFFFFFFu);
    }
  }
}
