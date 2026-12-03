// The scene the Asset Loader makes of a volume file: one node, one volume
// with its grids, the grid a renderer marches through first, and one index
// space for the boxes of all of them.

#include <Threedim/Vdb/SceneFromVolume.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>

namespace vdb = Threedim::vdb;
using Catch::Approx;

namespace
{
std::string slurp(const char* name)
{
  std::ifstream f(std::string(THREEDIM_TEST_DIR) + "/" + name, std::ios::binary);
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

const ossia::volume_component* volumeOf(const std::shared_ptr<ossia::scene_state>& scene)
{
  REQUIRE(scene);
  REQUIRE(scene->roots);
  REQUIRE(scene->roots->size() == 1);
  const ossia::scene_node& node = *scene->roots->front();
  REQUIRE(node.children);
  REQUIRE(node.children->size() == 1);
  const auto* volume = ossia::get_if<ossia::volume_component_ptr>(&node.children->front());
  REQUIRE(volume);
  REQUIRE(*volume);
  return volume->get();
}

// A grid of 10^3 voxels from the origin, scaled and moved.
vdb::nano_grid grid(const char* name, int components, double scale, double tx)
{
  vdb::nano_grid g;
  g.name = name;
  g.components = components;
  g.cls = vdb::grid_class::fog_volume;
  g.byte_size = 64;
  for(int c = 0; c < 3; c++)
  {
    g.bbox_min[c] = 0;
    g.bbox_max[c] = 9;
    g.index_to_world[c * 5] = scale;
  }
  g.index_to_world[12] = tx;
  return g;
}
}

TEST_CASE("a volume file becomes a scene of one volume", "[threedim][vdb][scene]")
{
  const std::string bytes = slurp("vdb-fog.vdb");
  for(const bool nano : {false, true})
  {
    CAPTURE(nano);
    const std::string file = nano ? slurp("vdb-fog-blosc.nvdb") : bytes;
    const auto scene = vdb::loadVolumeScene(file, "some/folder/smoke.vdb", nano);
    const ossia::volume_component& volume = *volumeOf(scene);
    CHECK(scene->roots->front()->name == "smoke.vdb");

    REQUIRE(volume.grids.size() == 2);
    const ossia::volume_grid& density = volume.grids[0];
    CHECK(density.name == "density");
    CHECK(density.type == ossia::volume_grid::value_type::scalar_float);
    CHECK(density.cls == ossia::volume_grid::grid_class::fog_volume);
    CHECK(density.index_min[0] == -5);
    CHECK(density.index_min[1] == -12);
    CHECK(density.index_min[2] == 11);
    CHECK(density.index_max[0] == 13);
    CHECK(density.index_max[1] == 6);
    CHECK(density.index_max[2] == 29);
    CHECK(volume.grids[1].type == ossia::volume_grid::value_type::vector_float);

    // Voxels of 0.5, moved by (1, 2, 3); the box is the one of the voxels,
    // their far faces included.
    CHECK(volume.index_to_local[0] == Approx(0.5f));
    CHECK(volume.index_to_local[5] == Approx(0.5f));
    CHECK(volume.index_to_local[12] == Approx(1.f));
    CHECK(volume.index_to_local[14] == Approx(3.f));
    CHECK(volume.bounds_min[0] == Approx(0.5f * -5 + 1));
    CHECK(volume.bounds_max[0] == Approx(0.5f * 14 + 1));
    CHECK(volume.bounds_min[2] == Approx(0.5f * 11 + 3));
    CHECK(volume.bounds_max[2] == Approx(0.5f * 30 + 3));

    // The grids are the buffers a shader walks, each with its own identity.
    REQUIRE(density.data);
    const auto* cpu = ossia::get_if<ossia::buffer_data>(&density.data->resource);
    REQUIRE(cpu);
    CHECK(cpu->data);
    CHECK(cpu->byte_size > 0);
    REQUIRE(volume.grids[1].data);
    CHECK(density.data->content_hash != 0);
    CHECK(density.data->content_hash != volume.grids[1].data->content_hash);
  }

  CHECK(vdb::loadVolumeScene("not a volume", "x.vdb", false) == nullptr);
  CHECK(vdb::loadVolumeScene("not a volume", "x.nvdb", true) == nullptr);
  CHECK(vdb::sceneStateFromVolume(vdb::nano_file{}, "empty") == nullptr);
}

TEST_CASE("the grid that is marched comes first and gives the volume its transform", "[threedim][vdb][scene]")
{
  // A density wherever it is in the file.
  {
    vdb::nano_file f;
    f.grids.push_back(grid("v", 3, 1.0, 0.0));
    f.grids.push_back(grid("temperature", 1, 1.0, 0.0));
    f.grids.push_back(grid("density", 1, 0.25, 7.0));
    const auto scene = vdb::sceneStateFromVolume(std::move(f), "a");
    const ossia::volume_component& volume = *volumeOf(scene);
    REQUIRE(volume.grids.size() == 3);
    CHECK(volume.grids[0].name == "density");
    CHECK(volume.grids[1].name == "v");
    CHECK(volume.grids[2].name == "temperature");
    CHECK(volume.index_to_local[0] == Approx(0.25f));
    CHECK(volume.index_to_local[12] == Approx(7.f));
  }
  // Without one: the first scalar grid that is not a temperature, not a
  // vector grid that happens to be first.
  {
    vdb::nano_file f;
    f.grids.push_back(grid("v", 3, 1.0, 0.0));
    f.grids.push_back(grid("temperature", 1, 2.0, 0.0));
    f.grids.push_back(grid("smoke", 1, 1.0, 10.0));
    const auto scene = vdb::sceneStateFromVolume(std::move(f), "a");
    const ossia::volume_component& volume = *volumeOf(scene);
    REQUIRE(volume.grids.size() == 3);
    CHECK(volume.grids[0].name == "smoke");
    CHECK(volume.index_to_local[0] == Approx(1.f));
    CHECK(volume.index_to_local[12] == Approx(10.f));
  }
  // Nothing to march through: the order of the file.
  {
    vdb::nano_file f;
    f.grids.push_back(grid("v", 3, 3.0, 0.0));
    f.grids.push_back(grid("flame", 1, 2.0, 0.0));
    const auto scene = vdb::sceneStateFromVolume(std::move(f), "a");
    const ossia::volume_component& volume = *volumeOf(scene);
    CHECK(volume.grids[0].name == "v");
    CHECK(volume.index_to_local[0] == Approx(3.f));
  }
}

TEST_CASE("the box of a grid with another transform is given in the index space of the volume", "[threedim][vdb][scene]")
{
  // A temperature at half the resolution of the density: voxels of 2, from
  // the origin, where the density has voxels of 1 that start at x = 10.
  vdb::nano_file f;
  f.grids.push_back(grid("temperature", 1, 2.0, 0.0));
  f.grids.push_back(grid("density", 1, 1.0, 10.0));
  f.grids.push_back(grid("v", 3, 1.0, 10.0));
  const auto scene = vdb::sceneStateFromVolume(std::move(f), "a");
  const ossia::volume_component& volume = *volumeOf(scene);
  REQUIRE(volume.grids.size() == 3);

  // The density and the grid that shares its transform: as they are.
  for(int g : {0, 2})
    for(int c = 0; c < 3; c++)
    {
      CHECK(volume.grids[g].index_min[c] == 0);
      CHECK(volume.grids[g].index_max[c] == 9);
    }

  // The temperature covers the world from 0 to 20: voxels -10 to 9 of the
  // density along x, 0 to 19 along the others.
  const ossia::volume_grid& heat = volume.grids[1];
  CHECK(heat.name == "temperature");
  CHECK(heat.index_min[0] == -10);
  CHECK(heat.index_max[0] == 9);
  CHECK(heat.index_min[1] == 0);
  CHECK(heat.index_max[1] == 19);
  CHECK(heat.index_min[2] == 0);
  CHECK(heat.index_max[2] == 19);

  // The box of the volume holds both, in the space of the file.
  CHECK(volume.bounds_min[0] == Approx(0.f));
  CHECK(volume.bounds_max[0] == Approx(20.f));
  CHECK(volume.bounds_max[1] == Approx(20.f));
}
