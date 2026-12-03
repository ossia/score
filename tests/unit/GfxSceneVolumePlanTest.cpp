// Where the grids of a scene's volumes go in `scene_volume_data`, and the
// rows of `scene_volumes` (planSceneVolumes, Gfx/Graph/SceneGPUState.hpp):
// which grid is which by its name, what is left out, that a grid replaced by
// one that fits keeps every offset, and what a table row holds. No GPU.
#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>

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
}

TEST_CASE("scene volumes: the row of the table", "[volumes][scene]")
{
  // 192 bytes, the grids' words at 160.
  CHECK(sizeof(SceneVolumeGPU) == 192);
  CHECK(offsetof(SceneVolumeGPU, index_to_world) == 64);
  CHECK(offsetof(SceneVolumeGPU, index_min) == 128);
  CHECK(offsetof(SceneVolumeGPU, index_max) == 144);
  CHECK(offsetof(SceneVolumeGPU, grid) == 160);
  CHECK(offsetof(SceneVolumeGPU, grid_class) == 176);
  CHECK(offsetof(SceneVolumeGPU, grid_count) == 180);

  auto vol = volume({grid("density", 1000)});
  // Index space is half the node's, and the node is at x = 3.
  vol->index_to_local[0] = vol->index_to_local[5] = vol->index_to_local[10] = 0.5f;
  FlatScene fs;
  QMatrix4x4 world;
  world.translate(3.f, 0.f, 0.f);
  fs.volumes.push_back({vol, world});

  SceneVolumePlan plan;
  planSceneVolumes(fs, kNoLimit, {}, plan);
  REQUIRE(plan.table.size() == 1);
  REQUIRE(plan.placed.size() == 1);
  const SceneVolumeGPU& row = plan.table[0];
  CHECK(row.grid[0] == 0);
  CHECK(row.grid[1] == kNone);
  CHECK(row.grid[2] == kNone);
  CHECK(row.grid[3] == kNone);
  CHECK(row.grid_count == 1);
  CHECK(row.grid_class == 2); // fog volume
  // The box of the active voxels; its end is one past the last.
  CHECK(row.index_min[0] == -4.f);
  CHECK(row.index_min[1] == 0.f);
  CHECK(row.index_min[2] == 2.f);
  CHECK(row.index_max[0] == 4.f);
  CHECK(row.index_max[1] == 10.f);
  CHECK(row.index_max[2] == 3.f);
  // Column-major: index (2, 0, 0) is world (4, 0, 0), and back.
  CHECK(row.index_to_world[0] == Approx(0.5));
  CHECK(row.index_to_world[12] == Approx(3.));
  CHECK(row.world_to_index[0] == Approx(2.));
  CHECK(row.world_to_index[12] == Approx(-6.));

  // Whole 32-byte blocks, with a quarter to grow into.
  CHECK(plan.placed[0].offset == 0);
  CHECK(plan.placed[0].capacity == 1280);
  CHECK(plan.total == 1280);
  CHECK(plan.dropped == 0);
}

TEST_CASE("scene volumes: which grid is which", "[volumes][scene]")
{
  SECTION("by name")
  {
    const FlatScene fs = sceneOf({volume(
        {grid("temperature", 64), grid("density", 128), grid("v", 256, grid_type::vector_float),
         grid("Cd", 256, grid_type::vector_float)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    // Temperature comes first in the buffer, as in the volume. The velocity
    // and colour grids are not uploaded.
    REQUIRE(plan.placed.size() == 2);
    CHECK(plan.placed[0].cpu->byte_size == 64);
    CHECK(plan.placed[1].cpu->byte_size == 128);
    CHECK(plan.table[0].grid[1] == 0);
    CHECK(plan.table[0].grid[0] == plan.placed[1].offset / 4);
    CHECK(plan.table[0].grid[2] == kNone);
    CHECK(plan.table[0].grid[3] == kNone);
    CHECK(plan.table[0].grid_count == 2);
  }
  SECTION("the first scalar grid is the density when none is called so")
  {
    const FlatScene fs = sceneOf({volume({grid("smoke", 64), grid("other", 64)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    REQUIRE(plan.placed.size() == 1);
    CHECK(plan.table[0].grid[0] == 0);
    CHECK(plan.table[0].grid_count == 1);
  }
  SECTION("the names of a flame")
  {
    for(const char* name : {"temperature", "heat", "flame", "flames", "emission"})
    {
      INFO(name);
      const FlatScene fs = sceneOf({volume({grid("density", 32), grid(name, 32)})});
      SceneVolumePlan plan;
      planSceneVolumes(fs, kNoLimit, {}, plan);
      REQUIRE(plan.table.size() == 1);
      CHECK(plan.table[0].grid[1] != kNone);
      CHECK(plan.table[0].grid_count == 2);
    }
  }
  SECTION("a volume without a density has no row, and uploads nothing")
  {
    const FlatScene fs = sceneOf(
        {volume({grid("temperature", 64)}), volume({grid("v", 64, grid_type::vector_float)}),
         volume({grid("density", 32)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    REQUIRE(plan.placed.size() == 1);
    CHECK(plan.placed[0].cpu->byte_size == 32);
    CHECK(plan.table[0].grid[0] == 0);
  }
  SECTION("a grid without bytes is not there")
  {
    auto empty = grid("density", 64);
    empty.data.reset();
    const FlatScene fs = sceneOf({volume({empty, grid("fog", 64)})});
    SceneVolumePlan plan;
    planSceneVolumes(fs, kNoLimit, {}, plan);
    REQUIRE(plan.table.size() == 1);
    CHECK(plan.placed.size() == 1);
  }
}

TEST_CASE("scene volumes: a grid replaced by one that fits moves nothing", "[volumes][scene]")
{
  auto cloud = volume({grid("density", 4000, grid_type::scalar_float, 0xC10D)});
  FlatScene fs = sceneOf({volume({grid("density", 1000, grid_type::scalar_float, 0xA)}), cloud});
  SceneVolumePlan first;
  planSceneVolumes(fs, kNoLimit, {}, first);
  REQUIRE(first.placed.size() == 2);
  REQUIRE(first.placed[1].offset == first.placed[0].capacity);
  CHECK(first.placed[0].key == 0xA);
  CHECK(first.placed[1].key == 0xC10D);

  // The next frame of the sequence: a little larger, within its place.
  fs = sceneOf({volume({grid("density", 1200, grid_type::scalar_float, 0xB)}), cloud});
  SceneVolumePlan second;
  planSceneVolumes(fs, kNoLimit, first.placed, second);
  REQUIRE(second.placed.size() == 2);
  CHECK(second.placed[0].offset == first.placed[0].offset);
  CHECK(second.placed[0].capacity == first.placed[0].capacity);
  CHECK(second.placed[1].offset == first.placed[1].offset);
  CHECK(second.total == first.total);
  // Another grid in the first place, the same one in the second: one upload.
  CHECK(second.placed[0].key == 0xB);
  CHECK(second.placed[1].key == first.placed[1].key);
  CHECK(second.table[1].grid[0] == first.table[1].grid[0]);

  // A smaller one too.
  fs = sceneOf({volume({grid("density", 40, grid_type::scalar_float, 0xC)}), cloud});
  SceneVolumePlan third;
  planSceneVolumes(fs, kNoLimit, second.placed, third);
  CHECK(third.placed[1].offset == first.placed[1].offset);
  CHECK(third.total == first.total);

  // One that does not fit: everything is placed again, and the buffer has
  // to be larger.
  fs = sceneOf({volume({grid("density", 9000, grid_type::scalar_float, 0xD)}), cloud});
  SceneVolumePlan fourth;
  planSceneVolumes(fs, kNoLimit, third.placed, fourth);
  REQUIRE(fourth.placed.size() == 2);
  CHECK(fourth.placed[0].capacity >= 9000);
  CHECK(fourth.placed[1].offset == fourth.placed[0].capacity);
  CHECK(fourth.placed[1].offset != first.placed[1].offset);
  CHECK(fourth.total > first.total);

  // Another number of grids: placed again.
  fs = sceneOf({cloud});
  SceneVolumePlan fifth;
  planSceneVolumes(fs, kNoLimit, fourth.placed, fifth);
  REQUIRE(fifth.placed.size() == 1);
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
       volume({grid("density", 300), grid("temperature", 4000)})});
  SceneVolumePlan plan;
  // Room for the first with its margin (1280), not for the second; the
  // third's density goes in without a margin, its temperature does not.
  planSceneVolumes(fs, 1600, {}, plan);
  CHECK(plan.dropped == 2);
  REQUIRE(plan.placed.size() == 2);
  CHECK(plan.placed[0].offset == 0);
  CHECK(plan.placed[0].capacity == 1280);
  CHECK(plan.placed[1].offset == 1280);
  CHECK(plan.placed[1].capacity == 320);
  CHECK(plan.total == 1600);
  CHECK(plan.total <= 1600);
  // The volume whose density did not fit has no row; the other two do.
  REQUIRE(plan.table.size() == 2);
  CHECK(plan.table[0].grid[0] == 0);
  CHECK(plan.table[1].grid[0] == 1280 / 4);
  CHECK(plan.table[1].grid[1] == kNone);
  CHECK(plan.table[1].grid_count == 1);

  // The same scene again places the same grids at the same offsets.
  SceneVolumePlan again;
  planSceneVolumes(fs, 1600, plan.placed, again);
  REQUIRE(again.placed.size() == 2);
  CHECK(again.placed[1].offset == plan.placed[1].offset);
  CHECK(again.placed[1].capacity == plan.placed[1].capacity);
  CHECK(again.total == plan.total);
}
