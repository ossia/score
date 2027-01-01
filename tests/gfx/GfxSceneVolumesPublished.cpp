// The volumes of a scene as the Scene Preprocessor publishes them:
// `scene_volumes` (one 112-byte row per volume), `scene_volume_grids` (one
// 192-byte row per grid, whatever the grid is called) and `scene_volume_data`
// (the grids, each in a place it keeps).
//
// What is checked here is what is published and what is uploaded, on every
// backend, with a rasterizer as the consumer:
//   - the three auxiliaries exist, with the sizes the grids ask for (every
//     grid: a vector grid and one with a name of its own too), and go away
//     with the volumes;
//   - a volume that moves uploads no grid and publishes nothing again;
//   - a mesh that moves next to volumes that do not writes its matrices only;
//   - the next frame of a sequence (another grid, which fits where the last
//     one was) uploads that grid alone: not the other volume's;
//   - a grid that does not fit its place gets a larger buffer, published
//     again, and everything is uploaded into it;
//   - a scene that does not change uploads nothing.
// What a shader reads in the buffers is tests/gfx/GfxLibraryVdbRaymarch.cpp's
// (the library's shaders on a real file). The layout of the rows and the
// choice of the offsets are tests/unit/GfxSceneVolumePlanTest.cpp's.
#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;
using Work = score::gfx::GpuResourceRegistry::SceneWorkStats;

namespace
{
constexpr int kSize = 32;

QString corpusFile(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

// A grid of `bytes` bytes: nothing reads them here.
ossia::volume_grid grid(
    const char* name, int64_t bytes, uint64_t contentHash,
    ossia::volume_grid::value_type type = ossia::volume_grid::value_type::scalar_float)
{
  auto storage = std::make_shared<std::vector<char>>(std::size_t(bytes), char(0x5A));
  ossia::buffer_data data;
  data.data = std::shared_ptr<const void>(storage, storage->data());
  data.byte_size = bytes;
  data.usage_hint = ossia::buffer_data::usage::storage_buffer;
  auto res = std::make_shared<ossia::buffer_resource>();
  res->resource = data;
  res->content_hash = contentHash;
  res->dirty_index = 1;

  ossia::volume_grid g;
  g.name = name;
  g.data = std::move(res);
  g.type = type;
  g.cls = ossia::volume_grid::grid_class::fog_volume;
  g.index_max[0] = g.index_max[1] = g.index_max[2] = 7;
  return g;
}

ossia::volume_component_ptr volume(std::vector<ossia::volume_grid> grids)
{
  auto v = std::make_shared<ossia::volume_component>();
  for(auto& g : grids)
    v->grids.push_back(std::move(g));
  v->dirty_index = 1;
  return v;
}

// One triangle in CPU buffers, so that the scene has a draw.
ossia::mesh_component_ptr triangleMesh()
{
  static const float positions[]{-0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f, 0.f, 0.5f, 0.f};
  static const uint32_t indices[]{0, 1, 2};
  const auto resource
      = [](const void* data, int64_t bytes, ossia::buffer_data::usage usage) {
    std::shared_ptr<void> copy(new char[bytes], std::default_delete<char[]>());
    std::memcpy(copy.get(), data, std::size_t(bytes));
    auto res = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = copy;
    bd.byte_size = bytes;
    bd.usage_hint = usage;
    res->resource = bd;
    res->dirty_index = 1;
    return res;
  };
  ossia::mesh_primitive prim;
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.buffer_index = 0;
  a.byte_offset = 0;
  a.byte_stride = 12;
  a.rate = ossia::vertex_attribute::input_rate::per_vertex;
  prim.attributes.push_back(a);
  prim.vertex_buffers.push_back(
      resource(positions, sizeof(positions), ossia::buffer_data::usage::vertex_buffer));
  prim.index_buffer
      = resource(indices, sizeof(indices), ossia::buffer_data::usage::index_buffer);
  prim.index_type = ossia::index_format::uint32;
  prim.index_count = 3;
  prim.vertex_count = 3;
  prim.topology = ossia::primitive_topology::triangles;
  prim.stable_id = 0x70170001;
  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->dirty_index = 1;
  return mesh;
}

ossia::scene_node_ptr placed(uint64_t id, float x, ossia::scene_payload what)
{
  ossia::scene_transform tr;
  tr.translation[0] = x;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(std::move(what));
  auto node = std::make_shared<ossia::scene_node>();
  node->id = ossia::scene_node_id{id};
  node->children = std::move(children);
  return node;
}

struct World
{
  ossia::mesh_component_ptr mesh = triangleMesh();
  // The second volume never changes. Four grids: the two a smoke renderer
  // reads, a vector grid and one that only its author knows.
  ossia::volume_component_ptr cloud = volume(
      {grid("density", 8192, 0xB1), grid("temperature", 2048, 0xB2),
       grid("vel", 3072, 0xB3, ossia::volume_grid::value_type::vector_float),
       grid("my grid #2", 512, 0xB4)});

  // `first`: the volume that changes, null for a scene without volumes,
  // placed at x = `firstX`. The mesh is at x = `meshX`.
  std::shared_ptr<ossia::scene_state> scene(
      ossia::volume_component_ptr first, float firstX, int64_t version,
      float meshX = 0.f) const
  {
    auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
    roots->push_back(placed(0x501, meshX, mesh));
    if(first)
    {
      roots->push_back(placed(0x502, firstX, first));
      roots->push_back(placed(0x503, 2.f, cloud));
    }
    auto st = std::make_shared<ossia::scene_state>();
    st->roots = std::move(roots);
    st->version = version;
    st->dirty_index = version;
    return st;
  }
};

struct Phase
{
  bool table{}, grids{}, data{};
  int64_t tableBytes{}, gridBytes{}, dataBytes{};
  const void* meshList{};
  Work work;
  uint64_t transformUpdates{};
};

struct Out
{
  bool skipped{};
  std::string err;
  ossia::flat_map<std::string, Phase> phase;
};

Out run(score::gfx::GraphicsApi api)
{
  Out out;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    World world;
    // The first frame of the sequence.
    const auto sequence0 = volume({grid("density", 4096, 0xA1)});
    GfxPipeline p;
    auto source = std::make_unique<scene::StaticSceneNode>(world.scene(sequence0, 0.f, 1));
    auto* sceneNode = source.get();
    const int sceneIdx = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpusFile("rr-sinkdepth-greater.vs"), corpusFile("rr-sinkdepth-greater.fs"));
    if(sceneIdx < 0 || flat < 0 || raster < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    auto& consumer = *p.isf(raster);
    const auto grab = [&](int frames, const std::string& name) {
      p.render(frames);
      Phase ph;
      for(auto& [rl, r] : consumer.renderedNodes)
      {
        if(!rl || !r)
          continue;
        ph.work = rl->registry().sceneWork();
        ph.transformUpdates = score::gfx::scenePreprocessorStats().transformUpdates;
        ph.meshList = r->geometry.meshes.get();
        if(r->geometry.meshes && !r->geometry.meshes->meshes.empty())
        {
          const auto& g = r->geometry.meshes->meshes[0];
          if(const auto* a = g.find_auxiliary("scene_volumes"))
          {
            ph.table = true;
            ph.tableBytes = a->byte_size;
          }
          if(const auto* a = g.find_auxiliary("scene_volume_grids"))
          {
            ph.grids = true;
            ph.gridBytes = a->byte_size;
          }
          if(const auto* a = g.find_auxiliary("scene_volume_data"))
          {
            ph.data = true;
            ph.dataBytes = a->byte_size;
          }
        }
        break;
      }
      out.phase[name] = ph;
    };

    grab(4, "first");
    grab(4, "still");

    // The first volume moves.
    sceneNode->state = world.scene(sequence0, -1.f, 2);
    grab(2, "moved");

    // The mesh moves, the volumes stay.
    sceneNode->state = world.scene(sequence0, -1.f, 3, 0.25f);
    grab(2, "mesh moved");

    // The volume moves again: its row is written, whatever came before.
    sceneNode->state = world.scene(sequence0, -0.5f, 4, 0.25f);
    grab(2, "moved again");

    // The next frame of the sequence: another grid, a little larger, which
    // fits where the first one was.
    sceneNode->state = world.scene(volume({grid("density", 4500, 0xA2)}), -1.f, 5);
    grab(2, "next");

    // One that does not fit.
    sceneNode->state = world.scene(volume({grid("density", 6000, 0xA3)}), -1.f, 6);
    grab(2, "larger");

    // No volume any more.
    sceneNode->state = world.scene({}, 0.f, 7);
    grab(2, "none");
  });
  return out;
}

const Phase& phase(const Out& out, const char* name)
{
  INFO("phase: " << name);
  const auto it = out.phase.find(name);
  REQUIRE(it != out.phase.end());
  return it->second;
}
}

TEST_CASE(
    "scene volumes: every grid published in two tables and a buffer, uploaded when "
    "it changes and only what changed",
    "[gfx][scene][volumes]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Out out = run(api);
  if(out.skipped)
    SKIP("backend unavailable");
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());

  const Phase& first = phase(out, "first");
  const Phase& still = phase(out, "still");
  const Phase& moved = phase(out, "moved");
  const Phase& meshMoved = phase(out, "mesh moved");
  const Phase& movedAgain = phase(out, "moved again");
  const Phase& next = phase(out, "next");
  const Phase& larger = phase(out, "larger");
  const Phase& none = phase(out, "none");

  // Two volumes: two rows of 112 bytes. Five grids, the vector grid and the
  // one with a name of its own among them: five rows of 192 bytes, and each
  // grid in whole 32-byte blocks with a quarter to grow into:
  // 5120 + 10240 + 2560 + 3840 + 640.
  constexpr int64_t kCloudBytes = 8192 + 2048 + 3072 + 512;
  constexpr int64_t kCloudRoom = 10240 + 2560 + 3840 + 640;
  REQUIRE(first.table);
  REQUIRE(first.grids);
  REQUIRE(first.data);
  CHECK(first.tableBytes == 2 * 112);
  CHECK(first.gridBytes == 5 * 192);
  CHECK(first.dataBytes == 5120 + kCloudRoom);
  CHECK(first.work.volumeBytesUploaded == 4096 + kCloudBytes);

  // Nothing changes: nothing is uploaded.
  CHECK(still.work.volumeBytesUploaded == first.work.volumeBytesUploaded);
  CHECK(still.work.rebuilds == first.work.rebuilds);
  CHECK(still.meshList == first.meshList);

  // A volume moved: its row of the table, no grid, and the same geometry.
  CHECK(moved.work.volumeBytesUploaded == first.work.volumeBytesUploaded);
  CHECK(moved.work.rebuilds == first.work.rebuilds);
  CHECK(moved.work.fastUpdates == still.work.fastUpdates + 1);
  CHECK(moved.meshList == first.meshList);
  CHECK(moved.dataBytes == first.dataBytes);

  // Only the mesh moved: its matrices, without packing the scene again.
  CHECK(meshMoved.transformUpdates == moved.transformUpdates + 1);
  CHECK(meshMoved.work.rebuilds == moved.work.rebuilds);
  CHECK(meshMoved.work.volumeBytesUploaded == moved.work.volumeBytesUploaded);
  CHECK(meshMoved.meshList == moved.meshList);
  CHECK(movedAgain.transformUpdates == meshMoved.transformUpdates);
  CHECK(movedAgain.work.fastUpdates == meshMoved.work.fastUpdates + 1);

  // The next frame of the sequence: its 4500 bytes, and none of the four
  // grids of the volume that did not change.
  CHECK(next.work.volumeBytesUploaded == moved.work.volumeBytesUploaded + 4500);
  CHECK(next.work.rebuilds == moved.work.rebuilds);
  CHECK(next.meshList == moved.meshList);
  CHECK(next.dataBytes == first.dataBytes);
  CHECK(next.tableBytes == first.tableBytes);
  CHECK(next.gridBytes == first.gridBytes);

  // A grid that does not fit its place: a larger buffer (7520 for it),
  // published again, into which everything is uploaded.
  CHECK(larger.work.rebuilds > next.work.rebuilds);
  CHECK(larger.meshList != next.meshList);
  REQUIRE(larger.data);
  CHECK(larger.dataBytes == 7520 + kCloudRoom);
  CHECK(larger.tableBytes == 2 * 112);
  CHECK(larger.gridBytes == 5 * 192);
  CHECK(larger.work.volumeBytesUploaded
        == next.work.volumeBytesUploaded + 6000 + kCloudBytes);

  // Without volumes the three buffers are not published.
  CHECK_FALSE(none.table);
  CHECK_FALSE(none.grids);
  CHECK_FALSE(none.data);
  CHECK(none.work.volumeBytesUploaded == larger.work.volumeBytesUploaded);
}
