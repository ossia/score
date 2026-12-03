// The scene the Asset Loader makes of a volume file: one node, one volume
// with every float and vector grid of the file under its name, in the order
// of the file, each with its own transform and its own box. No grid has a
// role here: which one is a density is for the shader that reads them.

#include <Threedim/Vdb/SceneFromVolume.hpp>

#include "VdbHandMade.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <limits>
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

TEST_CASE("the grids of a file stay in its order, each with its own transform and box", "[threedim][vdb][scene]")
{
  // A vector grid first, a temperature at half the resolution of the
  // density, the density last: nothing is moved, nothing is re-expressed.
  vdb::nano_file f;
  f.grids.push_back(grid("v", 3, 1.0, 10.0));
  f.grids.push_back(grid("temperature", 1, 2.0, 0.0));
  f.grids.push_back(grid("density", 1, 1.0, 10.0));
  const auto scene = vdb::sceneStateFromVolume(std::move(f), "a");
  const ossia::volume_component& volume = *volumeOf(scene);
  REQUIRE(volume.grids.size() == 3);
  CHECK(volume.grids[0].name == "v");
  CHECK(volume.grids[1].name == "temperature");
  CHECK(volume.grids[2].name == "density");
  CHECK(volume.grids[0].type == ossia::volume_grid::value_type::vector_float);
  CHECK(volume.grids[1].type == ossia::volume_grid::value_type::scalar_float);

  // Each grid: its transform, and its box in its own index space.
  CHECK(volume.grids[0].index_to_local[0] == Approx(1.f));
  CHECK(volume.grids[0].index_to_local[12] == Approx(10.f));
  CHECK(volume.grids[1].index_to_local[0] == Approx(2.f));
  CHECK(volume.grids[1].index_to_local[5] == Approx(2.f));
  CHECK(volume.grids[1].index_to_local[12] == Approx(0.f));
  CHECK(volume.grids[2].index_to_local[10] == Approx(1.f));
  CHECK(volume.grids[2].index_to_local[12] == Approx(10.f));
  for(const ossia::volume_grid& g : volume.grids)
    for(int c = 0; c < 3; c++)
    {
      CHECK(g.index_min[c] == 0);
      CHECK(g.index_max[c] == 9);
    }

  // The transform of the volume is the one of its first grid, and its box
  // holds all of them, in the space of the file: 0 to 20 for the
  // temperature, 10 to 20 along x for the two others.
  CHECK(volume.index_to_local[0] == Approx(1.f));
  CHECK(volume.index_to_local[12] == Approx(10.f));
  CHECK(volume.bounds_min[0] == Approx(0.f));
  CHECK(volume.bounds_max[0] == Approx(20.f));
  CHECK(volume.bounds_min[1] == Approx(0.f));
  CHECK(volume.bounds_max[1] == Approx(20.f));
}

TEST_CASE("every grid of a file is loaded, whatever it is called", "[threedim][vdb][scene]")
{
  // A density, a temperature at another resolution, a vector grid, and a
  // scalar grid with a name of its own, somewhere else.
  using vdb_hand_made::Grid;
  const std::string bytes = vdb_hand_made::file({
      Grid{.name = "density", .value = 0.5f},
      Grid{.name = "temperature", .scale = 2.0, .value = 900.f},
      Grid{.name = "vel", .components = 3, .cls = "staggered", .value = 0.25f},
      Grid{.name = "my grid #2", .cls = "", .scale = 0.5, .translate = {4.0, 5.0, 6.0}, .value = 7.f},
  });
  const vdb::nano_file loaded = vdb::load_vdb(bytes);
  CHECK(loaded.error.empty());
  CHECK(loaded.skipped.empty());
  REQUIRE(loaded.grids.size() == 4);

  const auto scene = vdb::loadVolumeScene(bytes, "four.vdb", false);
  const ossia::volume_component& volume = *volumeOf(scene);
  REQUIRE(volume.grids.size() == 4);

  using type = ossia::volume_grid::value_type;
  using cls = ossia::volume_grid::grid_class;
  struct Expected
  {
    const char* name;
    type t;
    cls c;
    float scale;
    float tx;
  };
  const Expected expected[4]{
      {"density", type::scalar_float, cls::fog_volume, 1.f, 0.f},
      {"temperature", type::scalar_float, cls::fog_volume, 2.f, 0.f},
      {"vel", type::vector_float, cls::staggered, 1.f, 0.f},
      {"my grid #2", type::scalar_float, cls::unknown, 0.5f, 4.f},
  };
  for(int i = 0; i < 4; i++)
  {
    const ossia::volume_grid& g = volume.grids[i];
    CAPTURE(i, g.name);
    CHECK(g.name == expected[i].name);
    CHECK(g.type == expected[i].t);
    CHECK(g.cls == expected[i].c);
    CHECK(g.index_to_local[0] == Approx(expected[i].scale));
    CHECK(g.index_to_local[5] == Approx(expected[i].scale));
    CHECK(g.index_to_local[10] == Approx(expected[i].scale));
    CHECK(g.index_to_local[12] == Approx(expected[i].tx));
    // One leaf at the origin of its index space.
    for(int c = 0; c < 3; c++)
    {
      CHECK(g.index_min[c] == 0);
      CHECK(g.index_max[c] == 7);
    }
    REQUIRE(g.data);
    const auto* cpu = ossia::get_if<ossia::buffer_data>(&g.data->resource);
    REQUIRE(cpu);
    CHECK(cpu->data);
    CHECK(cpu->byte_size > 0);
  }
  CHECK(volume.grids[3].index_to_local[13] == Approx(5.f));
  CHECK(volume.grids[3].index_to_local[14] == Approx(6.f));
  // The box of the volume: the temperature reaches 16, the others start at 0.
  CHECK(volume.bounds_min[0] == Approx(0.f));
  CHECK(volume.bounds_max[0] == Approx(16.f));
}

TEST_CASE("the box of a grid that reaches the last voxel coordinate", "[threedim][vdb][scene]")
{
  // The far corner is one past the last voxel: past what a coordinate holds.
  vdb::nano_file file;
  vdb::nano_grid g = grid("density", 1, 1., 0.);
  for(int c = 0; c < 3; c++)
    g.bbox_max[c] = std::numeric_limits<int32_t>::max();
  file.grids.push_back(g);

  const auto scene = vdb::sceneStateFromVolume(std::move(file), "edge");
  const ossia::volume_component& volume = *volumeOf(scene);
  for(int c = 0; c < 3; c++)
  {
    CAPTURE(c);
    CHECK(volume.bounds_min[c] == 0.f);
    CHECK(volume.bounds_max[c] == 2147483648.f);
  }
}
