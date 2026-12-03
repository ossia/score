// Where the grids of a scene's volumes go in `scene_volume_data`, and the
// rows of `scene_volumes` and `scene_volume_grids` (planSceneVolumes,
// Gfx/Graph/SceneGPUState.hpp): every grid of every volume has a row, with
// its name, its type, its class, its own transform and box and its place in
// the data; no grid has a role; a grid replaced by one that fits keeps every
// offset; what the device cannot bind is left out. No GPU.
#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QVector3D>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string_view>

using namespace score::gfx;
using Catch::Approx;

namespace
{
using grid_type = ossia::volume_grid::value_type;

// A grid of `bytes` bytes (their content does not matter here).
ossia::volume_grid grid(
    std::string name, int64_t bytes, grid_type type = grid_type::scalar_float,
    uint64_t contentHash = 0)
{
  auto storage = std::make_shared<std::vector<char>>(std::size_t(bytes), char(0));
  ossia::buffer_data data;
  data.data = std::shared_ptr<const void>(storage, storage->data());
  data.byte_size = bytes;
  auto res = std::make_shared<ossia::buffer_resource>();
  res->resource = data;
  res->content_hash = contentHash;
  res->dirty_index = 1;

  ossia::volume_grid g;
  g.name = std::move(name);
  g.data = std::move(res);
  g.type = type;
  g.cls = ossia::volume_grid::grid_class::fog_volume;
  g.index_min[0] = -4;
  g.index_min[1] = 0;
  g.index_min[2] = 2;
  g.index_max[0] = 3;
  g.index_max[1] = 9;
  g.index_max[2] = 2;
  return g;
}

std::shared_ptr<ossia::volume_component> volume(std::vector<ossia::volume_grid> grids)
{
  auto v = std::make_shared<ossia::volume_component>();
  for(auto& g : grids)
    v->grids.push_back(std::move(g));
  return v;
}

FlatScene sceneOf(std::vector<ossia::volume_component_ptr> volumes)
{
  FlatScene fs;
  for(auto& v : volumes)
    fs.volumes.push_back({std::move(v), QMatrix4x4{}});
  return fs;
}

constexpr uint64_t kNoLimit = 0xFFFFFFFFull - 64;
constexpr uint32_t kNone = 0xFFFFFFFFu;

// The name of a grid as a shader has it: FNV-1a, 32 bits. Written out here
// on its own: the shaders of the library hold these numbers.
uint32_t fnv1a(std::string_view name)
{
  uint32_t h = 2166136261u;
  for(unsigned char c : name)
    h = (h ^ c) * 16777619u;
  return h;
}

void setScale(float* m, float scale, float tx)
{
  m[0] = m[5] = m[10] = scale;
  m[12] = tx;
}
}

TEST_CASE("scene volumes: the rows of the two tables", "[volumes][scene]")
{
  CHECK(sizeof(SceneVolumeGPU) == 112);
  CHECK(offsetof(SceneVolumeGPU, bounds_min) == 64);
  CHECK(offsetof(SceneVolumeGPU, bounds_max) == 80);
  CHECK(offsetof(SceneVolumeGPU, first_grid) == 96);
  CHECK(offsetof(SceneVolumeGPU, grid_count) == 100);

  CHECK(sizeof(SceneVolumeGridGPU) == 192);
  CHECK(offsetof(SceneVolumeGridGPU, index_to_world) == 64);
  CHECK(offsetof(SceneVolumeGridGPU, index_min) == 128);
  CHECK(offsetof(SceneVolumeGridGPU, index_max) == 144);
  CHECK(offsetof(SceneVolumeGridGPU, name_hash) == 160);
  CHECK(offsetof(SceneVolumeGridGPU, word) == 164);
  CHECK(offsetof(SceneVolumeGridGPU, words) == 168);
  CHECK(offsetof(SceneVolumeGridGPU, value_type) == 172);
  CHECK(offsetof(SceneVolumeGridGPU, components) == 176);
  CHECK(offsetof(SceneVolumeGridGPU, grid_class) == 180);
  CHECK(offsetof(SceneVolumeGridGPU, volume) == 184);
  CHECK(offsetof(SceneVolumeGridGPU, index) == 188);

  // The numbers the library's shaders hold for the usual names.
  CHECK(sceneVolumeGridNameHash("density") == 0x72b9059bu);
  CHECK(sceneVolumeGridNameHash("temperature") == 0xe9f2a935u);
  CHECK(sceneVolumeGridNameHash("v") == 0xf30c40c9u);
  CHECK(sceneVolumeGridNameHash("") == 0x811c9dc5u);
  CHECK(sceneVolumeGridNameHash("my grid #2") == fnv1a("my grid #2"));

  auto g = grid("density", 1000);
  // Index space is half the node's, and the node is at x = 3.
  setScale(g.index_to_local, 0.5f, 0.f);
  auto vol = volume({g});
  FlatScene fs;
  QMatrix4x4 world;
  world.translate(3.f, 0.f, 0.f);
  fs.volumes.push_back({vol, world});

  SceneVolumePlan plan;
  planSceneVolumes(fs, kNoLimit, {}, plan);
  REQUIRE(plan.table.size() == 1);
  REQUIRE(plan.grids.size() == 1);
  REQUIRE(plan.placed.size() == 1);

  const SceneVolumeGPU& row = plan.table[0];
  CHECK(row.first_grid == 0);
  CHECK(row.grid_count == 1);
  // The node of the volume, to world.
  CHECK(row.local_to_world[0] == Approx(1.));
  CHECK(row.local_to_world[12] == Approx(3.));
  // The box of the active voxels in world space: voxels -4 to 3, 0 to 9 and
  // 2, far faces included, halved, moved by 3 along x.
  CHECK(row.bounds_min[0] == Approx(1.));
  CHECK(row.bounds_max[0] == Approx(5.));
  CHECK(row.bounds_min[1] == Approx(0.));
  CHECK(row.bounds_max[1] == Approx(5.));
  CHECK(row.bounds_min[2] == Approx(1.));
  CHECK(row.bounds_max[2] == Approx(1.5));

  const SceneVolumeGridGPU& gr = plan.grids[0];
  CHECK(gr.name_hash == fnv1a("density"));
  CHECK(gr.word == 0);
  CHECK(gr.words == 250);
  CHECK(gr.value_type == 1); // PNANOVDB_GRID_TYPE_FLOAT
  CHECK(gr.components == 1);
  CHECK(gr.grid_class == 2); // fog volume
  CHECK(gr.volume == 0);
  CHECK(gr.index == 0);
  // The box of the active voxels in its index space; its end is one past
  // the last.
  CHECK(gr.index_min[0] == -4.f);
  CHECK(gr.index_min[1] == 0.f);
  CHECK(gr.index_min[2] == 2.f);
  CHECK(gr.index_max[0] == 4.f);
  CHECK(gr.index_max[1] == 10.f);
  CHECK(gr.index_max[2] == 3.f);
  // Column-major: index (2, 0, 0) is world (4, 0, 0), and back.
  CHECK(gr.index_to_world[0] == Approx(0.5));
  CHECK(gr.index_to_world[12] == Approx(3.));
  CHECK(gr.world_to_index[0] == Approx(2.));
  CHECK(gr.world_to_index[12] == Approx(-6.));

  // Whole 32-byte blocks, with a quarter to grow into.
  CHECK(plan.placed[0].offset == 0);
  CHECK(plan.placed[0].capacity == 1280);
  CHECK(plan.total == 1280);
  CHECK(plan.dropped == 0);
}

TEST_CASE("scene volumes: every grid is published, under its name", "[volumes][scene]")
{
  SECTION("a density, a temperature, a vector grid and a grid with a name of its own")
  {
    auto odd = grid("my grid #2", 96);
    odd.cls = ossia::volume_grid::grid_class::unknown;
    auto vel = grid("vel", 256, grid_type::vector_float);
    vel.cls = ossia::volume_grid::grid_class::staggered;
    const FlatScene fs = sceneOf(
        {volume({grid("temperature", 64), grid("density", 128), vel, odd})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    CHECK(plan.table[0].first_grid == 0);
    CHECK(plan.table[0].grid_count == 4);
    // All four are in the buffer, in the order of the volume.
    REQUIRE(plan.grids.size() == 4);
    REQUIRE(plan.placed.size() == 4);
    CHECK(plan.dropped == 0);
    const char* names[4]{"temperature", "density", "vel", "my grid #2"};
    const int64_t bytes[4]{64, 128, 256, 96};
    uint64_t at = 0;
    for(int i = 0; i < 4; i++)
    {
      CAPTURE(i);
      const SceneVolumeGridGPU& g = plan.grids[i];
      CHECK(g.name_hash == fnv1a(names[i]));
      CHECK(g.volume == 0);
      CHECK(g.index == uint32_t(i));
      CHECK(plan.placed[i].cpu->byte_size == bytes[i]);
      CHECK(plan.placed[i].offset == at);
      CHECK(g.word == at / 4);
      CHECK(g.words == uint32_t(bytes[i] / 4));
      at += plan.placed[i].capacity;
    }
    CHECK(plan.total == at);
    // What a voxel holds, and the class, as each grid says.
    CHECK(plan.grids[0].value_type == 1);
    CHECK(plan.grids[0].components == 1);
    CHECK(plan.grids[2].value_type == 6); // PNANOVDB_GRID_TYPE_VEC3F
    CHECK(plan.grids[2].components == 3);
    CHECK(plan.grids[2].grid_class == 3); // staggered
    CHECK(plan.grids[3].value_type == 1);
    CHECK(plan.grids[3].grid_class == 0);
    // Four names, four numbers.
    for(int i = 0; i < 4; i++)
      for(int j = i + 1; j < 4; j++)
        CHECK(plan.grids[i].name_hash != plan.grids[j].name_hash);
  }
  SECTION("no grid has a role: a volume without a density is published like any other")
  {
    const FlatScene fs = sceneOf(
        {volume({grid("temperature", 64)}), volume({grid("v", 64, grid_type::vector_float)}),
         volume({grid("smoke", 32), grid("other", 32)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 3);
    REQUIRE(plan.grids.size() == 4);
    REQUIRE(plan.placed.size() == 4);
    // Each volume says which rows are its grids.
    CHECK(plan.table[0].first_grid == 0);
    CHECK(plan.table[0].grid_count == 1);
    CHECK(plan.table[1].first_grid == 1);
    CHECK(plan.table[1].grid_count == 1);
    CHECK(plan.table[2].first_grid == 2);
    CHECK(plan.table[2].grid_count == 2);
    CHECK(plan.grids[0].name_hash == fnv1a("temperature"));
    CHECK(plan.grids[1].name_hash == fnv1a("v"));
    CHECK(plan.grids[2].name_hash == fnv1a("smoke"));
    CHECK(plan.grids[3].name_hash == fnv1a("other"));
    CHECK(plan.grids[3].volume == 2);
    CHECK(plan.grids[3].index == 1);
    for(const SceneVolumeGridGPU& g : plan.grids)
      CHECK(g.word != kNone);
  }
  SECTION("a grid without bytes is not there, a volume without grids neither")
  {
    auto empty = grid("density", 64);
    empty.data.reset();
    const FlatScene fs = sceneOf({volume({empty}), volume({empty, grid("fog", 64)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    REQUIRE(plan.grids.size() == 1);
    CHECK(plan.placed.size() == 1);
    CHECK(plan.table[0].first_grid == 0);
    CHECK(plan.table[0].grid_count == 1);
    CHECK(plan.grids[0].name_hash == fnv1a("fog"));
    CHECK(plan.grids[0].index == 0);
  }
}

TEST_CASE("scene volumes: the grids of a volume each have their transform", "[volumes][scene]")
{
  // A density with voxels of 1 that starts at x = 10, a temperature at half
  // its resolution from the origin, a velocity on the grid of the density;
  // the node is twice as large and moved by 1 along y.
  auto density = grid("density", 64);
  setScale(density.index_to_local, 1.f, 10.f);
  auto heat = grid("temperature", 64);
  setScale(heat.index_to_local, 2.f, 0.f);
  auto vel = grid("vel", 64, grid_type::vector_float);
  setScale(vel.index_to_local, 1.f, 10.f);
  for(auto* g : {&density, &heat, &vel})
    for(int c = 0; c < 3; c++)
    {
      g->index_min[c] = 0;
      g->index_max[c] = 9;
    }

  FlatScene fs;
  QMatrix4x4 world;
  world.translate(0.f, 1.f, 0.f);
  world.scale(2.f);
  fs.volumes.push_back({volume({density, heat, vel}), world});

  SceneVolumePlan plan;
  planSceneVolumes(fs, kNoLimit, {}, plan);
  REQUIRE(plan.table.size() == 1);
  REQUIRE(plan.grids.size() == 3);

  // Voxel (1, 0, 0) of the density is at (11, 0, 0) in the file and
  // (22, 1, 0) in the world; of the temperature, at (2, 0, 0) and (4, 1, 0).
  const SceneVolumeGridGPU& d = plan.grids[0];
  const SceneVolumeGridGPU& h = plan.grids[1];
  const SceneVolumeGridGPU& v = plan.grids[2];
  CHECK(d.index_to_world[0] == Approx(2.));
  CHECK(d.index_to_world[12] == Approx(20.));
  CHECK(d.index_to_world[13] == Approx(1.));
  CHECK(h.index_to_world[0] == Approx(4.));
  CHECK(h.index_to_world[12] == Approx(0.));
  CHECK(h.index_to_world[13] == Approx(1.));
  CHECK(h.world_to_index[0] == Approx(0.25));
  CHECK(h.world_to_index[13] == Approx(-0.25));
  CHECK(std::equal(d.index_to_world, d.index_to_world + 16, v.index_to_world));
  CHECK_FALSE(std::equal(d.index_to_world, d.index_to_world + 16, h.index_to_world));

  // A world point, through each grid: the density and the temperature read
  // it at their own voxels.
  const auto toIndex = [](const SceneVolumeGridGPU& g, QVector3D w) {
    QMatrix4x4 m;
    std::copy_n(g.world_to_index, 16, m.data());
    return m.map(w);
  };
  const QVector3D w(30.f, 9.f, 4.f);
  CHECK(toIndex(d, w).x() == Approx(5.));
  CHECK(toIndex(d, w).y() == Approx(4.));
  CHECK(toIndex(d, w).z() == Approx(2.));
  CHECK(toIndex(h, w).x() == Approx(7.5));
  CHECK(toIndex(h, w).y() == Approx(2.));
  CHECK(toIndex(h, w).z() == Approx(1.));

  // Each box is in the index space of its grid.
  for(const SceneVolumeGridGPU& g : plan.grids)
    for(int c = 0; c < 3; c++)
    {
      CHECK(g.index_min[c] == 0.f);
      CHECK(g.index_max[c] == 10.f);
    }
  // The box of the volume holds them all, in the world: the temperature
  // from 0 to 40, the two others from 20 to 40 along x.
  CHECK(plan.table[0].bounds_min[0] == Approx(0.));
  CHECK(plan.table[0].bounds_max[0] == Approx(40.));
  CHECK(plan.table[0].bounds_min[1] == Approx(1.));
  CHECK(plan.table[0].bounds_max[1] == Approx(41.));
}

TEST_CASE("scene volumes: a grid replaced by one that fits moves nothing", "[volumes][scene]")
{
  // A sequence with two grids per frame next to a volume that does not
  // change, which has a vector grid too.
  auto cloud = volume(
      {grid("density", 4000, grid_type::scalar_float, 0xC10D),
       grid("vel", 2000, grid_type::vector_float, 0xC10E)});
  const auto frame = [&](int64_t density, int64_t vel, uint64_t id) {
    return sceneOf(
        {volume(
             {grid("density", density, grid_type::scalar_float, id),
              grid("vel", vel, grid_type::vector_float, id + 0x100)}),
         cloud});
  };
  FlatScene fs = frame(1000, 3000, 0xA);
  SceneVolumePlan first;
  planSceneVolumes(fs, kNoLimit, {}, first);
  REQUIRE(first.placed.size() == 4);
  REQUIRE(first.placed[1].offset == first.placed[0].capacity);
  CHECK(first.placed[0].key == 0xA);
  CHECK(first.placed[1].key == 0x10A);
  CHECK(first.placed[2].key == 0xC10D);
  CHECK(first.placed[3].key == 0xC10E);

  // The next frame of the sequence: a little larger, within its places.
  fs = frame(1200, 3300, 0xB);
  SceneVolumePlan second;
  planSceneVolumes(fs, kNoLimit, first.placed, second);
  REQUIRE(second.placed.size() == 4);
  for(int i = 0; i < 4; i++)
  {
    CAPTURE(i);
    CHECK(second.placed[i].offset == first.placed[i].offset);
    CHECK(second.placed[i].capacity == first.placed[i].capacity);
    CHECK(second.grids[i].word == first.grids[i].word);
  }
  CHECK(second.total == first.total);
  // Other grids in the first two places, the same ones in the others: two
  // uploads, and not the volume that did not change.
  CHECK(second.placed[0].key == 0xB);
  CHECK(second.placed[1].key == 0x10B);
  CHECK(second.placed[2].key == first.placed[2].key);
  CHECK(second.placed[3].key == first.placed[3].key);
  // The rows say how large the grids are now.
  CHECK(second.grids[0].words == 300);
  CHECK(second.grids[1].words == 825);

  // Only one of the two grids changed: the other keeps its key.
  fs = sceneOf(
      {volume(
           {grid("density", 1100, grid_type::scalar_float, 0xE),
            grid("vel", 3300, grid_type::vector_float, 0x10B)}),
       cloud});
  SceneVolumePlan one;
  planSceneVolumes(fs, kNoLimit, second.placed, one);
  REQUIRE(one.placed.size() == 4);
  CHECK(one.placed[0].key != second.placed[0].key);
  CHECK(one.placed[1].key == second.placed[1].key);
  CHECK(one.placed[1].offset == second.placed[1].offset);

  // A smaller one too.
  fs = frame(40, 100, 0xC);
  SceneVolumePlan third;
  planSceneVolumes(fs, kNoLimit, second.placed, third);
  CHECK(third.placed[2].offset == first.placed[2].offset);
  CHECK(third.total == first.total);

  // One that does not fit: everything is placed again, and the buffer has
  // to be larger.
  fs = frame(9000, 3000, 0xD);
  SceneVolumePlan fourth;
  planSceneVolumes(fs, kNoLimit, third.placed, fourth);
  REQUIRE(fourth.placed.size() == 4);
  CHECK(fourth.placed[0].capacity >= 9000);
  CHECK(fourth.placed[1].offset == fourth.placed[0].capacity);
  CHECK(fourth.placed[2].offset != first.placed[2].offset);
  CHECK(fourth.total > first.total);

  // Another number of grids: placed again.
  fs = sceneOf({cloud});
  SceneVolumePlan fifth;
  planSceneVolumes(fs, kNoLimit, fourth.placed, fifth);
  REQUIRE(fifth.placed.size() == 2);
  CHECK(fifth.placed[0].offset == 0);
}

TEST_CASE("scene volumes: a grid its producer gave no identity", "[volumes][scene]")
{
  auto a = grid("density", 256);
  FlatScene fs = sceneOf({volume({a})});
  SceneVolumePlan one, two, three;
  planSceneVolumes(fs, kNoLimit, {}, one);
  planSceneVolumes(fs, kNoLimit, one.placed, two);
  REQUIRE(one.placed.size() == 1);
  CHECK(one.placed[0].key != 0);
  // The same grid again: the same key.
  CHECK(two.placed[0].key == one.placed[0].key);

  // The same bytes at the same address, said to be another version.
  auto res = std::make_shared<ossia::buffer_resource>(*a.data);
  res->dirty_index = 2;
  a.data = res;
  fs = sceneOf({volume({a})});
  planSceneVolumes(fs, kNoLimit, two.placed, three);
  CHECK(three.placed[0].key != one.placed[0].key);
}

TEST_CASE("scene volumes: what the device cannot bind is left out", "[volumes][scene]")
{
  const FlatScene fs = sceneOf(
      {volume({grid("density", 1000)}), volume({grid("density", 4000)}),
       volume({grid("density", 300), grid("vel", 4000, grid_type::vector_float)})});
  SceneVolumePlan plan;
  // Room for the first with its margin (1280), not for the second; the
  // third's density goes in without a margin, its velocity does not.
  planSceneVolumes(fs, 1600, {}, plan);
  CHECK(plan.dropped == 2);
  REQUIRE(plan.placed.size() == 2);
  CHECK(plan.placed[0].offset == 0);
  CHECK(plan.placed[0].capacity == 1280);
  CHECK(plan.placed[1].offset == 1280);
  CHECK(plan.placed[1].capacity == 320);
  CHECK(plan.total == 1600);
  CHECK(plan.total <= 1600);
  // Every grid keeps its row, which says whether it is in the buffer.
  REQUIRE(plan.table.size() == 3);
  REQUIRE(plan.grids.size() == 4);
  CHECK(plan.grids[0].word == 0);
  CHECK(plan.grids[1].word == kNone);
  CHECK(plan.grids[2].word == 1280 / 4);
  CHECK(plan.grids[3].word == kNone);
  CHECK(plan.grids[3].name_hash == fnv1a("vel"));
  CHECK(plan.table[2].first_grid == 2);
  CHECK(plan.table[2].grid_count == 2);

  // The same scene again places the same grids at the same offsets.
  SceneVolumePlan again;
  planSceneVolumes(fs, 1600, plan.placed, again);
  REQUIRE(again.placed.size() == 2);
  CHECK(again.placed[1].offset == plan.placed[1].offset);
  CHECK(again.placed[1].capacity == plan.placed[1].capacity);
  CHECK(again.total == plan.total);
  CHECK(again.grids[2].word == plan.grids[2].word);
}
