// The OpenVDB reader of the Asset Loader and its conversion to NanoVDB, on
// two files written by OpenVDB 10 (format 224, Blosc, active-mask
// compression):
//   vdb-fog.vdb     density(i, j, k) = 0.01 * (1 + i + 2 j + 3 k) on the 3071
//                   voxels of a ball of radius 9 around (4, -3, 20), and a
//                   vector grid `v` holding (i, j, k) there; voxels of 0.5,
//                   translated by (1, 2, 3); fog volume
//   vdb-sphere.vdb  the level set of a sphere of radius 5 voxels, half width
//                   3 voxels of 0.5, stored as half floats

#include <Threedim/Vdb/Blosc.hpp>
#include <Threedim/Vdb/NanoVdb.hpp>
#include <Threedim/Vdb/VdbReader.hpp>

#include <nanovdb/NanoVDB.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <zlib.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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

// The values of voxel (i, j, k) and whether it is active; false when no leaf
// holds it.
bool lookup(const vdb::grid& g, int i, int j, int k, float* out, bool* active)
{
  for(std::size_t l = 0; l < g.leaves.size(); l++)
  {
    const int* o = g.leaves[l].origin;
    if(i < o[0] || i >= o[0] + 8 || j < o[1] || j >= o[1] + 8 || k < o[2] || k >= o[2] + 8)
      continue;
    const int n = (i - o[0]) * 64 + (j - o[1]) * 8 + (k - o[2]);
    *active = (g.leaves[l].mask[n >> 6] >> (n & 63)) & 1;
    for(int c = 0; c < g.components; c++)
      out[c] = g.values[(l * 512 + n) * g.components + c];
    return true;
  }
  return false;
}

bool in_ball(int i, int j, int k)
{
  return (i - 4) * (i - 4) + (j + 3) * (j + 3) + (k - 20) * (k - 20) <= 81;
}
}

TEST_CASE("an OpenVDB fog volume is read voxel for voxel", "[threedim][vdb]")
{
  const std::string bytes = slurp("vdb-fog.vdb");
  const vdb::file f = vdb::read(bytes);
  REQUIRE(f.error.empty());
  REQUIRE(f.skipped.empty());
  REQUIRE(f.grids.size() == 2);

  const vdb::grid& d = f.grids[0];
  CHECK(d.name == "density");
  CHECK(d.type == "Tree_float_5_4_3");
  CHECK(d.cls == vdb::grid_class::fog_volume);
  CHECK(d.components == 1);
  CHECK(d.active_voxels == 3071);
  CHECK(d.bbox_min[0] == -5);
  CHECK(d.bbox_min[1] == -12);
  CHECK(d.bbox_min[2] == 11);
  CHECK(d.bbox_max[0] == 13);
  CHECK(d.bbox_max[1] == 6);
  CHECK(d.bbox_max[2] == 29);
  CHECK(d.index_to_world[0] == Approx(0.5));
  CHECK(d.index_to_world[5] == Approx(0.5));
  CHECK(d.index_to_world[10] == Approx(0.5));
  CHECK(d.index_to_world[12] == Approx(1.0));
  CHECK(d.index_to_world[13] == Approx(2.0));
  CHECK(d.index_to_world[14] == Approx(3.0));

  const vdb::grid& v = f.grids[1];
  CHECK(v.name == "v");
  CHECK(v.components == 3);
  CHECK(v.active_voxels == 3071);

  int checked = 0;
  for(int i = -6; i < 15; i++)
    for(int j = -13; j < 8; j++)
      for(int k = 10; k < 31; k++)
      {
        float value[3]{};
        bool active = false;
        const bool found = lookup(d, i, j, k, value, &active);
        if(!in_ball(i, j, k))
        {
          if(found)
          {
            CHECK_FALSE(active);
            CHECK(value[0] == 0.f);
          }
          continue;
        }
        REQUIRE(found);
        REQUIRE(active);
        REQUIRE(value[0] == Approx(0.01f * float(1 + i + 2 * j + 3 * k)).margin(1e-6));

        REQUIRE(lookup(v, i, j, k, value, &active));
        REQUIRE(active);
        REQUIRE(value[0] == float(i));
        REQUIRE(value[1] == float(j));
        REQUIRE(value[2] == float(k));
        checked++;
      }
  CHECK(checked == 3071);
}

TEST_CASE("a half-float level set is read with its inactive values", "[threedim][vdb]")
{
  const std::string bytes = slurp("vdb-sphere.vdb");
  const vdb::file f = vdb::read(bytes);
  REQUIRE(f.error.empty());
  REQUIRE(f.grids.size() == 1);

  const vdb::grid& s = f.grids[0];
  CHECK(s.name == "surface");
  CHECK(s.cls == vdb::grid_class::level_set);
  CHECK(s.active_voxels == 2070);
  CHECK(s.background[0] == Approx(1.5f));
  CHECK(s.bbox_min[0] == -7);
  CHECK(s.bbox_max[2] == 7);

  // The distance to the sphere, in world units, where the band has voxels;
  // minus the half width inside of it.
  float value[3]{};
  bool active = false;
  REQUIRE(lookup(s, 5, 0, 0, value, &active));
  CHECK(active);
  CHECK(value[0] == Approx(0.0f).margin(1e-3));
  REQUIRE(lookup(s, 3, 1, 2, value, &active));
  CHECK(active);
  CHECK(value[0] == Approx(0.5f * (std::sqrt(14.f) - 5.f)).margin(1e-3));
  REQUIRE(lookup(s, 0, 0, 0, value, &active));
  CHECK_FALSE(active);
  CHECK(value[0] == Approx(-1.5f));
}

TEST_CASE("the grids of an OpenVDB file become NanoVDB grids", "[threedim][vdb]")
{
  const std::string bytes = slurp("vdb-fog.vdb");
  const vdb::nano_file f = vdb::load_vdb(bytes);
  REQUIRE(f.error.empty());
  REQUIRE(f.grids.size() == 2);

  const vdb::nano_grid& d = f.grids[0];
  CHECK(d.name == "density");
  CHECK(d.cls == vdb::grid_class::fog_volume);
  CHECK(d.components == 1);
  CHECK(d.active_voxels == 3071);
  CHECK(d.bbox_min[1] == -12);
  CHECK(d.bbox_max[2] == 29);
  CHECK(d.index_to_world[0] == Approx(0.5));
  CHECK(d.index_to_world[14] == Approx(3.0));
  REQUIRE(d.byte_size > 0);
  REQUIRE((reinterpret_cast<uintptr_t>(d.data.get()) & 31) == 0);

  const auto* grid = static_cast<const nanovdb::GridData*>(d.data.get());
  REQUIRE(grid->isValid());
  const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(grid);
  REQUIRE(floats->gridType() == nanovdb::GridType::Float);
  auto acc = floats->getAccessor();
  CHECK(acc.getValue(nanovdb::Coord(4, -3, 20)) == Approx(0.01f * 59.f));
  CHECK(acc.isActive(nanovdb::Coord(4, -3, 20)));
  CHECK(acc.getValue(nanovdb::Coord(13, -3, 20)) == Approx(0.01f * 68.f));
  CHECK(acc.getValue(nanovdb::Coord(14, -3, 20)) == 0.f);
  CHECK_FALSE(acc.isActive(nanovdb::Coord(14, -3, 20)));
  CHECK(acc.getValue(nanovdb::Coord(400, 400, 400)) == 0.f);

  const vdb::nano_grid& v = f.grids[1];
  CHECK(v.components == 3);
  const auto* vectors = reinterpret_cast<const nanovdb::NanoGrid<nanovdb::Vec3f>*>(v.data.get());
  REQUIRE(vectors->gridType() == nanovdb::GridType::Vec3f);
  const nanovdb::Vec3f at = vectors->getAccessor().getValue(nanovdb::Coord(2, -7, 15));
  CHECK(at[0] == 2.f);
  CHECK(at[1] == -7.f);
  CHECK(at[2] == 15.f);
}

TEST_CASE("a NanoVDB file is loaded, a damaged one refused", "[threedim][vdb]")
{
  // vdb-fog.vdb, written as .nvdb with Blosc by NanoVDB 14.
  const std::string bytes = slurp("vdb-fog-blosc.nvdb");
  const vdb::nano_file f = vdb::load_nvdb(bytes);
  REQUIRE(f.error.empty());
  REQUIRE(f.skipped.empty());
  REQUIRE(f.grids.size() == 2);
  CHECK(f.grids[0].name == "density");
  CHECK(f.grids[0].cls == vdb::grid_class::fog_volume);
  CHECK(f.grids[0].active_voxels == 3071);
  CHECK(f.grids[0].bbox_min[0] == -5);
  CHECK(f.grids[0].index_to_world[12] == Approx(1.0));
  CHECK(f.grids[1].components == 3);

  const auto* floats
      = static_cast<const nanovdb::NanoGrid<float>*>(f.grids[0].data.get());
  CHECK(floats->getAccessor().getValue(nanovdb::Coord(4, -3, 20)) == Approx(0.01f * 59.f));

  // The same grid as the conversion of the .vdb gives, byte for byte.
  const std::string source = slurp("vdb-fog.vdb");
  const vdb::nano_file converted = vdb::load_vdb(source);
  REQUIRE(converted.grids.size() == 2);
  REQUIRE(converted.grids[0].byte_size == f.grids[0].byte_size);
  CHECK(
      std::memcmp(converted.grids[0].data.get(), f.grids[0].data.get(), f.grids[0].byte_size)
      == 0);

  // A grid whose tree points outside of it is not handed to a renderer.
  std::string grid(static_cast<const char*>(f.grids[0].data.get()), f.grids[0].byte_size);
  {
    const vdb::nano_file bare = vdb::load_nvdb(grid);
    REQUIRE(bare.error.empty());
    REQUIRE(bare.grids.size() == 1);
  }
  // The offset of the leaves, first field of the tree header after the grid's.
  const int64_t far_offset = int64_t(1) << 40;
  std::memcpy(grid.data() + sizeof(nanovdb::GridData), &far_offset, sizeof(far_offset));
  const vdb::nano_file damaged = vdb::load_nvdb(grid);
  CHECK(damaged.grids.empty());
  CHECK_FALSE(damaged.error.empty());

  CHECK_FALSE(vdb::load_nvdb("not a volume, not even sixteen bytes").error.empty());
  CHECK_FALSE(vdb::load_nvdb(std::string_view(bytes).substr(0, bytes.size() / 2)).error.empty());
}

TEST_CASE("a file that is not an OpenVDB file reports an error", "[threedim][vdb]")
{
  CHECK_FALSE(vdb::read("not a volume").error.empty());
  CHECK_FALSE(vdb::read(std::string(64, '\0')).error.empty());

  // Cut short anywhere, a real file must fail cleanly.
  const std::string bytes = slurp("vdb-sphere.vdb");
  for(std::size_t n : {std::size_t(8), std::size_t(60), std::size_t(500), bytes.size() / 2, bytes.size() - 1})
  {
    const vdb::file f = vdb::read(std::string_view(bytes).substr(0, n));
    CHECK_FALSE(f.error.empty());
  }
}

// -----------------------------------------------------------------------------
// Files that no program wrote: what the reader does with numbers it cannot
// trust. They are made here, byte by byte, in the format the reader takes
// (224, offsets, active-mask compression, no zip): the first case shows that
// what is made is a file the reader reads.
namespace
{
struct Bytes
{
  std::string b;
  template <typename T>
  void put(T v)
  {
    b.append(reinterpret_cast<const char*>(&v), sizeof(T));
  }
  void str(std::string_view s)
  {
    put<uint32_t>(uint32_t(s.size()));
    b.append(s);
  }
  void zeros(std::size_t n) { b.append(n, '\0'); }
  void ones(std::size_t n) { b.append(n, '\xff'); }
  void origin(int32_t x, int32_t y, int32_t z)
  {
    put(x);
    put(y);
    put(z);
  }
};

void fileHeader(Bytes& f, int32_t grids)
{
  f.put<int64_t>(0x56444220);
  f.put<uint32_t>(224);
  f.zeros(8);         // library version
  f.put<uint8_t>(1);  // grid offsets
  f.zeros(36);        // UUID
  f.put<uint32_t>(0); // file metadata
  f.put<int32_t>(grids);
}

// Compression flags, metadata, transform, and the head of the root.
void gridHead(Bytes& f, uint32_t tiles, uint32_t children)
{
  f.put<uint32_t>(0x2); // active-mask compression only
  f.put<uint32_t>(0);   // grid metadata
  f.str("UniformScaleMap");
  for(int i = 0; i < 15; i++)
    f.put<double>(1.0);
  f.put<int32_t>(1);  // buffers per leaf
  f.put<float>(0.f);  // background
  f.put<uint32_t>(tiles);
  f.put<uint32_t>(children);
}

// A 32^3 node with nothing in it.
void emptyNode32(Bytes& f)
{
  f.zeros(4096 * 2);
  f.put<int8_t>(0);
}

// A 32^3 node whose first slot is a 16^3 node, written by `child`.
template <typename F>
void node32With(Bytes& f, int children, F child)
{
  std::string mask(4096, '\0');
  for(int i = 0; i < children; i++)
    mask[i >> 3] |= char(1 << (i & 7));
  f.b += mask;
  f.zeros(4096);
  f.put<int8_t>(0);
  for(int i = 0; i < children; i++)
    child(f);
}

// A 16^3 node of 4096 active tiles, each the size of a leaf.
void node16OfTiles(Bytes& f)
{
  f.zeros(512);
  f.ones(512);
  f.put<int8_t>(0);
  for(int i = 0; i < 4096; i++)
    f.put<float>(1.f);
}

// A 16^3 node with one leaf, whose first voxel is active.
void node16WithLeaf(Bytes& f)
{
  f.put<uint64_t>(1);
  f.zeros(504);
  f.zeros(512);
  f.put<int8_t>(0);
  f.put<uint64_t>(1);
  f.zeros(56);
}

void leafBuffer(Bytes& f, float v)
{
  f.put<uint64_t>(1);
  f.zeros(56);
  f.put<int8_t>(0);
  f.put<float>(v);
}

// One grid: its entry in the list of grids, then what `body` writes. The
// offsets are the real ones unless `offsets` changes them.
template <typename F>
void grid(Bytes& f, F body, void (*offsets)(int64_t entry, int64_t& pos, int64_t& end) = nullptr)
{
  const int64_t entry = int64_t(f.b.size());
  f.str("density");
  f.str("Tree_float_5_4_3");
  f.str("");
  const std::size_t at = f.b.size();
  f.zeros(24);
  int64_t pos = int64_t(f.b.size());
  body(f);
  int64_t end = int64_t(f.b.size());
  if(offsets)
    offsets(entry, pos, end);
  std::memcpy(f.b.data() + at, &pos, 8);
  std::memcpy(f.b.data() + at + 16, &end, 8);
}

bool mentions(const vdb::file& f, std::string_view what)
{
  if(f.error.find(what) != std::string::npos)
    return true;
  for(const auto& s : f.skipped)
    if(s.find(what) != std::string::npos)
      return true;
  return false;
}
}

TEST_CASE("a file made by hand is read: one leaf, one voxel", "[threedim][vdb][hostile]")
{
  Bytes f;
  fileHeader(f, 1);
  grid(f, [](Bytes& f) {
    gridHead(f, 0, 1);
    f.origin(4096, 0, -4096);
    node32With(f, 1, node16WithLeaf);
    leafBuffer(f, 7.f);
  });
  const vdb::file r = vdb::read(f.b);
  REQUIRE(r.error.empty());
  REQUIRE(r.skipped.empty());
  REQUIRE(r.grids.size() == 1);
  REQUIRE(r.grids[0].leaves.size() == 1);
  CHECK(r.grids[0].leaves[0].origin[0] == 4096);
  CHECK(r.grids[0].leaves[0].origin[2] == -4096);
  CHECK(r.grids[0].active_voxels == 1);
  CHECK(r.grids[0].values[0] == 7.f);

  const vdb::nano_file n = vdb::load_vdb(f.b);
  REQUIRE(n.error.empty());
  REQUIRE(n.grids.size() == 1);
  const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(n.grids[0].data.get());
  CHECK(floats->getAccessor().getValue(nanovdb::Coord(4096, 0, -4096)) == 7.f);
}

TEST_CASE("a root that lists a region twice is refused", "[threedim][vdb][hostile]")
{
  // Two children at one origin, a tile and a child at one origin, two tiles:
  // what is built from the root relies on regions that do not overlap.
  SECTION("two children")
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [](Bytes& f) {
      gridHead(f, 0, 2);
      f.origin(0, 0, 0);
      node32With(f, 1, node16WithLeaf);
      f.origin(0, 0, 0);
      node32With(f, 1, node16WithLeaf);
      leafBuffer(f, 1.f);
      leafBuffer(f, 2.f);
    });
    const vdb::file r = vdb::read(f.b);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "root entry listed twice"));
    CHECK(vdb::load_vdb(f.b).grids.empty());
  }
  SECTION("a tile and a child")
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [](Bytes& f) {
      gridHead(f, 1, 1);
      f.origin(0, 4096, 0);
      f.put<float>(3.f);
      f.put<uint8_t>(1);
      f.origin(0, 4096, 0);
      node32With(f, 1, node16WithLeaf);
      leafBuffer(f, 1.f);
    });
    const vdb::file r = vdb::read(f.b);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "root entry listed twice"));
  }
  SECTION("two tiles")
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [](Bytes& f) {
      gridHead(f, 2, 0);
      for(int i = 0; i < 2; i++)
      {
        f.origin(-4096, 0, 0);
        f.put<float>(3.f);
        f.put<uint8_t>(1);
      }
    });
    CHECK(mentions(vdb::read(f.b), "root entry listed twice"));
  }
}

TEST_CASE("a root entry off the grid of the tree is refused", "[threedim][vdb][hostile]")
{
  // 64 is inside the region at 0; the last multiple of 4096 an int holds has
  // no room for its own voxels.
  for(int32_t x : {64, -1, 2147479552})
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [x](Bytes& f) {
      gridHead(f, 0, 1);
      f.origin(x, 0, 0);
      emptyNode32(f);
    });
    const vdb::file r = vdb::read(f.b);
    CAPTURE(x);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "root entry outside of the grid of the tree"));
  }
}

TEST_CASE("grid offsets only go forward, and the grid count fits the file", "[threedim][vdb][hostile]")
{
  const auto oneLeaf = [](Bytes& f) {
    gridHead(f, 0, 1);
    f.origin(0, 0, 0);
    node32With(f, 1, node16WithLeaf);
    leafBuffer(f, 1.f);
  };

  // More grids than the bytes left could describe.
  {
    Bytes f;
    fileHeader(f, 2000000000);
    grid(f, oneLeaf);
    const vdb::file r = vdb::read(f.b);
    CHECK(r.grids.empty());
    CHECK(r.error == "invalid grid count");
  }
  // The end of a grid is its own entry: the same grid, read for ever.
  {
    Bytes f;
    fileHeader(f, 100);
    grid(f, oneLeaf, [](int64_t entry, int64_t&, int64_t& end) { end = entry; });
    const vdb::file r = vdb::read(f.b);
    CHECK(r.grids.empty());
    CHECK(r.error == "grid offset outside of the file");
  }
  // The grid is said to start before its own entry.
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, oneLeaf, [](int64_t entry, int64_t& pos, int64_t&) { pos = entry; });
    CHECK(vdb::read(f.b).error == "grid offset outside of the file");
  }
}

TEST_CASE("tiles the size of a leaf stay tiles, and a file has a budget", "[threedim][vdb][hostile]")
{
  // 600 nodes of 4096 tiles the size of a leaf: 10 MB here, 5 GB if each
  // tile were made a leaf of 512 voxels.
  Bytes f;
  fileHeader(f, 1);
  grid(f, [](Bytes& f) {
    gridHead(f, 0, 1);
    f.origin(0, 0, 0);
    node32With(f, 600, node16OfTiles);
  });
  const vdb::file r = vdb::read(f.b);
  REQUIRE(r.error.empty());
  REQUIRE(r.grids.size() == 1);
  CHECK(r.grids[0].tiles.size() == 600 * 4096);
  CHECK(r.grids[0].active_voxels == uint64_t(600) * 4096 * 512);

  const vdb::nano_file n = vdb::load_vdb(f.b);
  REQUIRE(n.error.empty());
  REQUIRE(n.skipped.empty());
  REQUIRE(n.grids.size() == 1);
  CHECK(n.grids[0].byte_size < (uint64_t(64) << 20));
  CHECK(n.grids[0].active_voxels == uint64_t(600) * 4096 * 512);
  const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(n.grids[0].data.get());
  CHECK(floats->tree().nodeCount(0) == 0);
  auto acc = floats->getAccessor();
  // The last of the 600 nodes is slot 599 of the 32^3 node: (0, 18, 23) * 128.
  CHECK(acc.getValue(nanovdb::Coord(1, 2305, 2945)) == 1.f);
  CHECK(acc.isActive(nanovdb::Coord(1, 2305, 2945)));
  CHECK(acc.getValue(nanovdb::Coord(1, 2305, 3073)) == 0.f);
  CHECK_FALSE(acc.isActive(nanovdb::Coord(1, 2305, 3073)));

  // What the file decodes to is counted as it is read, and the reading stops
  // at the budget: 2.4 million tiles do not fit in 8 MiB.
  vdb::limits tight;
  tight.file_bytes = uint64_t(8) << 20;
  const vdb::file refused = vdb::read(f.b, tight);
  CHECK(refused.grids.empty());
  CHECK(mentions(refused, "decode to more than 8 MiB"));
  CHECK(vdb::load_vdb(f.b, tight).grids.empty());
}

TEST_CASE("the nodes and the values of a grid count against the budget", "[threedim][vdb][hostile]")
{
  // Forty 32^3 nodes with nothing in them: 330 kB of file, a quarter of a
  // megabyte each once they are nodes of a tree.
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [](Bytes& f) {
      gridHead(f, 0, 40);
      for(int i = 0; i < 40; i++)
      {
        f.origin(i * 4096, 0, 0);
        emptyNode32(f);
      }
    });
    REQUIRE(vdb::read(f.b).grids.size() == 1);
    vdb::limits tight;
    tight.file_bytes = uint64_t(4) << 20;
    const vdb::file r = vdb::read(f.b, tight);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "decode to more than 4 MiB"));
  }
  // The values of the leaves of one grid have their own limit, known before
  // any of them is decoded.
  {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [](Bytes& f) {
      gridHead(f, 0, 1);
      f.origin(0, 0, 0);
      node32With(f, 1, node16WithLeaf);
      leafBuffer(f, 1.f);
    });
    vdb::limits tight;
    tight.grid_bytes = 1024;
    const vdb::file r = vdb::read(f.b, tight);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "grid too large"));
    CHECK(vdb::load_vdb(f.b, tight).grids.empty());
  }
}

TEST_CASE("a Blosc frame cannot ask for more memory than it decodes", "[threedim][vdb][hostile]")
{
  // Eight bytes, shuffled floats, in a frame that says its blocks are 4 GiB:
  // the frame is valid (a block is never larger than the whole), and
  // decoding it takes eight bytes of scratch, not four billion.
  const auto frame = [](uint32_t blocksize) {
    Bytes f;
    f.put<uint8_t>(2);
    f.put<uint8_t>(1);
    f.put<uint8_t>(0x1 | (1 << 5)); // shuffled, LZ4
    f.put<uint8_t>(4);              // type size
    f.put<uint32_t>(8);             // uncompressed size
    f.put<uint32_t>(blocksize);
    f.put<uint32_t>(32);            // compressed size
    f.put<uint32_t>(20);            // where the block starts
    f.put<uint32_t>(8);             // a stream as long as the block: stored
    // Two floats, byte 0 of each, then byte 1 of each, ...
    for(uint8_t b : {0x11, 0x55, 0x22, 0x66, 0x33, 0x77, 0x44, 0x88})
      f.put<uint8_t>(b);
    return f.b;
  };
  for(uint32_t blocksize : {8u, 0x7fffffffu, 0xffffffffu})
  {
    const std::string src = frame(blocksize);
    uint8_t out[8]{};
    CAPTURE(blocksize);
    REQUIRE(
        vdb::blosc_decompress(reinterpret_cast<const uint8_t*>(src.data()), src.size(), out, 8)
        == 8);
    const uint8_t expected[8]{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    CHECK(std::memcmp(out, expected, 8) == 0);
  }
  // A block size of zero is no frame.
  {
    const std::string src = frame(0);
    uint8_t out[8]{};
    CHECK(
        vdb::blosc_decompress(reinterpret_cast<const uint8_t*>(src.data()), src.size(), out, 8)
        == -1);
  }
}

// -----------------------------------------------------------------------------
// The layouts no fixture has: files before 222, zlib, no compression at all,
// the other transforms, tiles at every level.
namespace
{
struct Layout
{
  uint32_t version{224};
  // 0x1: zlib; 0x2: only the active values of a node are stored.
  uint32_t flags{0x2};
};

void zipped(Bytes& f, std::string_view raw)
{
  // An empty array is stored as is, in no bytes.
  if(raw.empty())
  {
    f.put<int64_t>(0);
    return;
  }
  uLongf n = compressBound(uLong(raw.size()));
  std::string out(n, '\0');
  REQUIRE(
      compress(
          reinterpret_cast<Bytef*>(out.data()), &n,
          reinterpret_cast<const Bytef*>(raw.data()), uLong(raw.size()))
      == Z_OK);
  f.put<int64_t>(int64_t(n));
  f.b.append(out.data(), n);
}

void floats(Bytes& f, const Layout& l, const std::vector<float>& v)
{
  const std::string_view raw(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(float));
  if(l.flags & 0x1)
    zipped(f, raw);
  else
    f.b.append(raw);
}

void layoutHeader(Bytes& f, const Layout& l, int32_t grids)
{
  f.put<int64_t>(0x56444220);
  f.put<uint32_t>(l.version);
  f.zeros(8);        // library version
  f.put<uint8_t>(1); // grid offsets
  // Before 222 the file says once whether it is compressed.
  if(l.version < 222)
    f.put<uint8_t>(l.flags & 0x1);
  f.zeros(36);        // UUID
  f.put<uint32_t>(0); // file metadata
  f.put<int32_t>(grids);
}

void unitMap(Bytes& f)
{
  f.str("UniformScaleMap");
  for(int i = 0; i < 15; i++)
    f.put<double>(1.0);
}

template <typename Map>
void layoutGridHead(
    Bytes& f, const Layout& l, float background, uint32_t tiles, uint32_t children, Map map)
{
  if(l.version >= 222)
    f.put<uint32_t>(l.flags);
  f.put<uint32_t>(0); // grid metadata
  map(f);
  f.put<int32_t>(1); // buffers per leaf
  f.put<float>(background);
  f.put<uint32_t>(tiles);
  f.put<uint32_t>(children);
}

// The values of an internal node of `count` slots, `children` of them
// nodes, the others inactive and at the background.
void emptyNodeValues(Bytes& f, const Layout& l, std::size_t count, std::size_t children)
{
  if(l.version >= 222)
  {
    f.put<int8_t>(0);
    floats(f, l, std::vector<float>((l.flags & 0x2) ? 0 : count, 0.f));
  }
  else
  {
    // No value for the slots that hold a node.
    floats(f, l, std::vector<float>(count - children, 0.f));
  }
}

// A tree of one leaf at the origin, with these 512 values and this mask of
// active voxels. `values_at`: where the block of the leaf's values starts.
void oneLeafTree(
    Bytes& f, const Layout& l, const std::vector<float>& values, const uint64_t* mask,
    std::size_t* values_at = nullptr)
{
  const std::string_view mask_bytes(reinterpret_cast<const char*>(mask), 64);
  f.origin(0, 0, 0);
  f.put<uint64_t>(1);
  f.zeros(4096 - 8);
  f.zeros(4096);
  emptyNodeValues(f, l, 32768, 1);
  f.put<uint64_t>(1);
  f.zeros(512 - 8);
  f.zeros(512);
  emptyNodeValues(f, l, 4096, 1);
  f.b.append(mask_bytes);

  f.b.append(mask_bytes);
  const bool packed = l.version >= 222 && (l.flags & 0x2);
  if(l.version < 222)
  {
    f.origin(0, 0, 0);
    f.put<int8_t>(1); // buffers of this leaf
  }
  else
  {
    f.put<int8_t>(0);
  }
  std::vector<float> stored;
  for(int i = 0; i < 512; i++)
    if(!packed || ((mask[i >> 6] >> (i & 63)) & 1))
      stored.push_back(values[i]);
  if(values_at)
    *values_at = f.b.size();
  floats(f, l, stored);
}

std::vector<float> ramp()
{
  std::vector<float> v(512);
  for(int i = 0; i < 512; i++)
    v[i] = float(i) + 0.25f;
  return v;
}

// Voxels 0, 63 and 511: (0, 0, 0), (0, 7, 7) and (7, 7, 7).
const uint64_t three_voxels[8]{
    0x8000000000000001ull, 0, 0, 0, 0, 0, 0, uint64_t(1) << 63};

std::string oneLeafFile(const Layout& l, std::size_t* values_at = nullptr)
{
  Bytes f;
  layoutHeader(f, l, 1);
  grid(f, [&](Bytes& f) {
    layoutGridHead(f, l, 0.f, 0, 1, unitMap);
    oneLeafTree(f, l, ramp(), three_voxels, values_at);
  });
  return f.b;
}
}

TEST_CASE("every layout of the values is read: plain, zlib, packed, before 222", "[threedim][vdb]")
{
  const std::vector<float> values = ramp();
  for(const Layout l :
      {Layout{224, 0x0}, Layout{224, 0x1}, Layout{224, 0x2}, Layout{224, 0x3}, Layout{223, 0x1},
       Layout{222, 0x3}, Layout{221, 0x1}, Layout{220, 0x0}})
  {
    CAPTURE(l.version, l.flags);
    const std::string bytes = oneLeafFile(l);
    const vdb::file r = vdb::read(bytes);
    REQUIRE(r.error.empty());
    REQUIRE(r.skipped.empty());
    REQUIRE(r.grids.size() == 1);
    const vdb::grid& g = r.grids[0];
    REQUIRE(g.leaves.size() == 1);
    REQUIRE(g.values.size() == 512);
    CHECK(g.tiles.empty());
    CHECK(g.active_voxels == 3);
    CHECK(g.bbox_min[0] == 0);
    CHECK(g.bbox_min[1] == 0);
    CHECK(g.bbox_max[0] == 7);
    CHECK(g.bbox_max[2] == 7);
    CHECK(std::memcmp(g.leaves[0].mask, three_voxels, 64) == 0);

    // Packed, a node only has the values of its active voxels; the others
    // read as the background.
    const bool packed = l.version >= 222 && (l.flags & 0x2);
    int wrong = 0;
    for(int i = 0; i < 512; i++)
    {
      const bool active = (three_voxels[i >> 6] >> (i & 63)) & 1;
      wrong += g.values[i] != ((active || !packed) ? values[i] : 0.f);
    }
    CHECK(wrong == 0);

    const vdb::nano_file n = vdb::load_vdb(bytes);
    REQUIRE(n.error.empty());
    REQUIRE(n.grids.size() == 1);
    CHECK(n.grids[0].active_voxels == 3);
    const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(n.grids[0].data.get());
    auto acc = floats->getAccessor();
    CHECK(acc.getValue(nanovdb::Coord(7, 7, 7)) == values[511]);
    CHECK(acc.isActive(nanovdb::Coord(7, 7, 7)));
    CHECK(acc.getValue(nanovdb::Coord(0, 0, 1)) == (packed ? 0.f : values[1]));
    CHECK_FALSE(acc.isActive(nanovdb::Coord(0, 0, 1)));
  }
}

TEST_CASE("a file format outside of 220 to 224 is refused", "[threedim][vdb]")
{
  // A later layout is not this one with more in it.
  for(uint32_t version : {219u, 225u, 300u, 0xffffffffu})
  {
    std::string bytes = oneLeafFile(Layout{224, 0x2});
    std::memcpy(bytes.data() + 8, &version, 4);
    const vdb::file r = vdb::read(bytes);
    CAPTURE(version);
    CHECK(r.grids.empty());
    CHECK(r.error.find(version < 220 ? "too old" : "too new") != std::string::npos);
  }
}

TEST_CASE("the size of a block is a number of the file", "[threedim][vdb][hostile]")
{
  // The size before the values of the leaf: negative for a block stored as
  // is, positive for a zlib stream.
  std::size_t at = 0;
  const std::string good = oneLeafFile(Layout{224, 0x3}, &at);
  REQUIRE(vdb::read(good).grids.size() == 1);

  const auto with_size = [&](int64_t n) {
    std::string bytes = good;
    std::memcpy(bytes.data() + at, &n, 8);
    return vdb::read(bytes);
  };
  // The smallest number has no opposite.
  {
    const vdb::file r = with_size(std::numeric_limits<int64_t>::min());
    CHECK(r.grids.empty());
    CHECK(mentions(r, "unexpected size of an uncompressed block"));
  }
  CHECK(mentions(with_size(-5), "unexpected size of an uncompressed block"));
  CHECK(mentions(with_size(std::numeric_limits<int64_t>::max()), "unexpected end of file"));
  CHECK(with_size(int64_t(1) << 40).grids.empty());

  // A zlib stream that is damaged, or that holds something else than the
  // values of a leaf.
  {
    const std::string whole = oneLeafFile(Layout{224, 0x1}, &at);
    REQUIRE(vdb::read(whole).grids.size() == 1);
    std::string bytes = whole;
    bytes[bytes.size() - 6] ^= char(0x5a);
    const vdb::file r = vdb::read(bytes);
    CHECK(r.grids.empty());
    CHECK(mentions(r, "cannot decompress a zlib block"));

    // Sixteen bytes where 2048 are expected.
    Bytes other;
    zipped(other, std::string(16, 'x'));
    bytes = whole.substr(0, at) + other.b;
    CHECK(vdb::read(bytes).grids.empty());
  }
}

TEST_CASE("the transforms of a grid are read as a matrix", "[threedim][vdb]")
{
  const auto with_map = [](auto map) {
    Bytes f;
    fileHeader(f, 1);
    grid(f, [&](Bytes& f) {
      layoutGridHead(f, Layout{}, 0.f, 0, 1, map);
      oneLeafTree(f, Layout{}, ramp(), three_voxels);
    });
    return f.b;
  };
  const auto doubles = [](Bytes& f, std::initializer_list<double> v) {
    for(double d : v)
      f.put<double>(d);
  };

  SECTION("scale and translation")
  {
    const vdb::file r = vdb::read(with_map([&](Bytes& f) {
      f.str("ScaleTranslateMap");
      doubles(f, {10, 20, 30, 2, 3, 4});
      f.zeros(4 * 24);
    }));
    REQUIRE(r.grids.size() == 1);
    const double* M = r.grids[0].index_to_world;
    CHECK(M[0] == 2.0);
    CHECK(M[5] == 3.0);
    CHECK(M[10] == 4.0);
    CHECK(M[12] == 10.0);
    CHECK(M[13] == 20.0);
    CHECK(M[14] == 30.0);
    CHECK(M[15] == 1.0);
  }
  SECTION("scale")
  {
    const vdb::file r = vdb::read(with_map([&](Bytes& f) {
      f.str("ScaleMap");
      doubles(f, {2, 3, 4});
      f.zeros(4 * 24);
    }));
    REQUIRE(r.grids.size() == 1);
    CHECK(r.grids[0].index_to_world[5] == 3.0);
    CHECK(r.grids[0].index_to_world[12] == 0.0);
  }
  SECTION("translation")
  {
    const vdb::file r = vdb::read(with_map([&](Bytes& f) {
      f.str("TranslationMap");
      doubles(f, {-1, -2, -3});
    }));
    REQUIRE(r.grids.size() == 1);
    CHECK(r.grids[0].index_to_world[0] == 1.0);
    CHECK(r.grids[0].index_to_world[14] == -3.0);
  }
  SECTION("affine, kept through the conversion")
  {
    // By rows, for row vectors: the second number is what x adds to y.
    const std::string bytes = with_map([&](Bytes& f) {
      f.str("AffineMap");
      doubles(f, {2, 0.5, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 10, 20, 30, 1});
    });
    const vdb::file r = vdb::read(bytes);
    REQUIRE(r.grids.size() == 1);
    const double* M = r.grids[0].index_to_world;
    CHECK(M[0] == 2.0);
    CHECK(M[1] == 0.5);
    CHECK(M[4] == 0.0);
    CHECK(M[13] == 20.0);

    const vdb::nano_file n = vdb::load_vdb(bytes);
    REQUIRE(n.grids.size() == 1);
    const double* N = n.grids[0].index_to_world;
    CHECK(N[0] == Approx(2.0));
    CHECK(N[1] == Approx(0.5));
    CHECK(N[4] == Approx(0.0).margin(1e-12));
    CHECK(N[5] == Approx(3.0));
    CHECK(N[10] == Approx(4.0));
    CHECK(N[12] == Approx(10.0));
    CHECK(N[14] == Approx(30.0));
    // The world position of voxel (1, 0, 0), from the grid itself.
    const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(n.grids[0].data.get());
    const nanovdb::Vec3d w = floats->indexToWorld(nanovdb::Vec3d(1.0, 0.0, 0.0));
    CHECK(w[0] == Approx(12.0));
    CHECK(w[1] == Approx(20.5));
    CHECK(w[2] == Approx(30.0));
  }
  SECTION("a matrix with no inverse does not stop the conversion")
  {
    const std::string bytes = with_map([&](Bytes& f) {
      f.str("AffineMap");
      f.zeros(128);
    });
    const vdb::nano_file n = vdb::load_vdb(bytes);
    REQUIRE(n.grids.size() == 1);
    CHECK(n.grids[0].active_voxels == 3);
  }
  SECTION("a frustum is not read")
  {
    const vdb::file r = vdb::read(with_map([&](Bytes& f) { f.str("NonlinearFrustumMap"); }));
    CHECK(r.grids.empty());
    CHECK(mentions(r, "unsupported transform NonlinearFrustumMap"));
  }
}

TEST_CASE("tiles are kept at every level, active or not", "[threedim][vdb]")
{
  // A background of 3, as a level set of half width 3 has: its inside, away
  // from the surface, is made of inactive tiles at -3, which must not read
  // as the outside.
  Bytes f;
  fileHeader(f, 1);
  grid(f, [](Bytes& f) {
    layoutGridHead(f, Layout{}, 3.f, 3, 1, unitMap);
    // Root tiles: origin, value, active.
    f.origin(4096, 0, 0);
    f.put<float>(5.f);
    f.put<uint8_t>(1);
    f.origin(0, 4096, 0);
    f.put<float>(-3.f);
    f.put<uint8_t>(0);
    f.origin(0, 0, 4096);
    f.put<float>(3.f);
    f.put<uint8_t>(0);

    // The 32^3 node at the origin: slot 0 is a node, slot 1 an active tile
    // of 7, slot 2 inactive at minus the background, the others inactive at
    // the background. Metadata 3: a mask says which inactive slots have the
    // background, the others have its opposite; then the active values.
    f.origin(0, 0, 0);
    f.put<uint64_t>(1);
    f.zeros(4096 - 8);
    f.put<uint64_t>(2);
    f.zeros(4096 - 8);
    f.put<int8_t>(3);
    f.put<uint8_t>(0xfb);
    f.ones(4096 - 1);
    f.put<float>(7.f);

    // The 16^3 node, the same way: a leaf, an active tile of 9, an inactive
    // one at minus the background.
    f.put<uint64_t>(1);
    f.zeros(512 - 8);
    f.put<uint64_t>(2);
    f.zeros(512 - 8);
    f.put<int8_t>(3);
    f.put<uint8_t>(0xfb);
    f.ones(512 - 1);
    f.put<float>(9.f);

    f.put<uint64_t>(1);
    f.zeros(56);
    leafBuffer(f, 1.f);
  });

  const vdb::file r = vdb::read(f.b);
  REQUIRE(r.error.empty());
  REQUIRE(r.skipped.empty());
  REQUIRE(r.grids.size() == 1);
  const vdb::grid& g = r.grids[0];
  REQUIRE(g.tiles.size() == 6);
  const auto is = [&](int i, int x, int y, int z, int dim, float v, bool active) {
    const vdb::tile& t = g.tiles[i];
    return t.origin[0] == x && t.origin[1] == y && t.origin[2] == z && t.dim == dim
           && t.value[0] == v && t.active == active;
  };
  CHECK(is(0, 4096, 0, 0, 4096, 5.f, true));
  CHECK(is(1, 0, 4096, 0, 4096, -3.f, false));
  CHECK(is(2, 0, 0, 128, 128, 7.f, true));
  CHECK(is(3, 0, 0, 256, 128, -3.f, false));
  CHECK(is(4, 0, 0, 8, 8, 9.f, true));
  CHECK(is(5, 0, 0, 16, 8, -3.f, false));
  // Only what is active counts, and bounds the grid.
  const uint64_t active = uint64_t(4096) * 4096 * 4096 + uint64_t(128) * 128 * 128 + 512 + 1;
  CHECK(g.active_voxels == active);
  CHECK(g.bbox_min[0] == 0);
  CHECK(g.bbox_min[1] == 0);
  CHECK(g.bbox_min[2] == 0);
  CHECK(g.bbox_max[0] == 8191);
  CHECK(g.bbox_max[1] == 4095);
  CHECK(g.bbox_max[2] == 4095);

  const vdb::nano_file n = vdb::load_vdb(f.b);
  REQUIRE(n.error.empty());
  REQUIRE(n.skipped.empty());
  REQUIRE(n.grids.size() == 1);
  CHECK(n.grids[0].active_voxels == active);
  CHECK(n.grids[0].bbox_max[0] == 8191);
  const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(n.grids[0].data.get());
  // One leaf: no tile was made one.
  CHECK(floats->tree().nodeCount(0) == 1);
  auto acc = floats->getAccessor();
  const auto at = [&](int x, int y, int z, float v, bool active) {
    const nanovdb::Coord c(x, y, z);
    return acc.getValue(c) == v && acc.isActive(c) == active;
  };
  CHECK(at(5000, 10, 10, 5.f, true));
  CHECK(at(10, 5000, 10, -3.f, false));
  CHECK(at(10, 10, 5000, 3.f, false));
  CHECK(at(0, 0, 130, 7.f, true));
  CHECK(at(100, 100, 255, 7.f, true));
  CHECK(at(0, 0, 260, -3.f, false));
  CHECK(at(0, 0, 400, 3.f, false));
  CHECK(at(0, 0, 9, 9.f, true));
  CHECK(at(7, 7, 15, 9.f, true));
  CHECK(at(0, 0, 17, -3.f, false));
  CHECK(at(0, 0, 30, 3.f, false));
  CHECK(at(0, 0, 0, 1.f, true));
  CHECK(at(0, 0, 1, 3.f, false));
  CHECK(at(-5, -5, -5, 3.f, false));
}

TEST_CASE("a grid is handed out as it is decoded, and one that fails is dropped", "[threedim][vdb]")
{
  struct recorder final : vdb::sink
  {
    std::vector<std::string> log;
    std::vector<float> storage;
    bool refuse_first{};
    void begin(vdb::grid& g) override
    {
      log.push_back("begin " + g.name + " " + std::to_string(g.leaves.size()));
      // Nothing was decoded yet.
      CHECK(g.values.empty());
      if(refuse_first && log.size() == 1)
        throw std::runtime_error("not wanted");
      storage.assign(512, -1.f);
    }
    float* leaf(vdb::grid&, std::size_t index) override
    {
      log.push_back("leaf " + std::to_string(index));
      return storage.data();
    }
    void end(vdb::grid& g) override
    {
      log.push_back("end " + std::to_string(g.active_voxels) + " " + std::to_string(storage[0]));
    }
    void fail(vdb::grid&) noexcept override { log.push_back("fail"); }
  };

  const auto oneLeaf = [](float v) {
    return [v](Bytes& f) {
      gridHead(f, 0, 1);
      f.origin(0, 0, 0);
      node32With(f, 1, node16WithLeaf);
      leafBuffer(f, v);
    };
  };
  Bytes f;
  fileHeader(f, 3);
  grid(f, oneLeaf(4.f));
  // The second grid ends before its values.
  grid(f, [](Bytes& f) {
    gridHead(f, 0, 1);
    f.origin(0, 0, 0);
    node32With(f, 1, node16WithLeaf);
  });
  grid(f, oneLeaf(6.f));

  {
    recorder to;
    vdb::file report;
    vdb::read(f.b, to, report);
    CHECK(report.error.empty());
    CHECK(report.grids.empty());
    REQUIRE(report.skipped.size() == 1);
    const std::vector<std::string> expected{
        "begin density 1", "leaf 0", "end 1 4.000000", "begin density 1", "fail",
        "begin density 1", "leaf 0", "end 1 6.000000"};
    CHECK(to.log == expected);
  }
  // What the receiver throws for a grid is that grid's reason, and the next
  // grids are still read.
  {
    recorder to;
    to.refuse_first = true;
    vdb::file report;
    vdb::read(f.b, to, report);
    CHECK(report.error.empty());
    REQUIRE(report.skipped.size() == 2);
    CHECK(report.skipped[0] == "density (not wanted)");
    REQUIRE(to.log.size() >= 2);
    CHECK(to.log[1] == "fail");
    CHECK(to.log.back() == "end 1 6.000000");
  }
}

// -----------------------------------------------------------------------------
// The decoders, on streams that no compressor wrote.
namespace
{
// Decodes into a buffer of `capacity` bytes followed by guard bytes, which
// must stay as they are.
template <typename Decode>
std::ptrdiff_t guarded(Decode decode, const std::string& src, std::size_t capacity, std::string* out = nullptr)
{
  std::vector<uint8_t> buffer(capacity + 16, 0xab);
  const std::ptrdiff_t n
      = decode(reinterpret_cast<const uint8_t*>(src.data()), src.size(), buffer.data(), capacity);
  for(std::size_t i = capacity; i < buffer.size(); i++)
    REQUIRE(buffer[i] == 0xab);
  if(out && n >= 0)
    out->assign(reinterpret_cast<const char*>(buffer.data()), std::size_t(n));
  return n;
}

std::string bytes(std::initializer_list<int> v)
{
  std::string s;
  for(int b : v)
    s.push_back(char(b));
  return s;
}

// A Blosc frame of one block, with one stream.
std::string bloscFrame(uint8_t flags, uint8_t typesize, uint32_t nbytes, const std::string& stream)
{
  Bytes f;
  f.put<uint8_t>(2);
  f.put<uint8_t>(1);
  f.put<uint8_t>(flags);
  f.put<uint8_t>(typesize);
  f.put<uint32_t>(nbytes);
  f.put<uint32_t>(nbytes);                         // block size
  f.put<uint32_t>(uint32_t(24 + stream.size())); // compressed size
  f.put<uint32_t>(20);                             // where the block starts
  f.put<uint32_t>(uint32_t(stream.size()));
  f.b += stream;
  return f.b;
}
}

TEST_CASE("the LZ4 decoder refuses what overruns its input or its output", "[threedim][vdb][hostile]")
{
  const auto lz4 = [](const std::string& src, std::size_t capacity, std::string* out = nullptr) {
    return guarded(vdb::lz4_decompress, src, capacity, out);
  };

  // One literal, then a match of eight bytes one byte back: nine times 'a'.
  {
    std::string out;
    REQUIRE(lz4(bytes({0x14, 'a', 0x01, 0x00}), 9, &out) == 9);
    CHECK(out == std::string(9, 'a'));
    // The same, with no room for the match.
    CHECK(lz4(bytes({0x14, 'a', 0x01, 0x00}), 8) == -1);
  }
  // Literals only.
  {
    std::string out;
    REQUIRE(lz4(bytes({0x30, 'x', 'y', 'z'}), 3, &out) == 3);
    CHECK(out == "xyz");
    CHECK(lz4(bytes({0x30, 'x', 'y', 'z'}), 2) == -1);
  }
  CHECK(lz4("", 4) == 0);
  // A match that starts before the output.
  CHECK(lz4(bytes({0x00, 0x01, 0x00}), 64) == -1);
  CHECK(lz4(bytes({0x10, 'a', 0x02, 0x00}), 64) == -1);
  // A match at no distance.
  CHECK(lz4(bytes({0x10, 'a', 0x00, 0x00}), 64) == -1);
  // More literals than the input has.
  CHECK(lz4(bytes({0x50, 'a', 'b'}), 64) == -1);
  // A literal length that goes on past the end of the input.
  CHECK(lz4(bytes({0xf0, 0xff, 0xff}), 1024) == -1);
  // An offset cut in two.
  CHECK(lz4(bytes({0x10, 'a', 0x01}), 64) == -1);
  // A match length that goes on past the end of the input.
  CHECK(lz4(bytes({0x1f, 'a', 0x01, 0x00, 0xff}), 4096) == -1);
  // A match longer than the output: 1 + 4 + 15 + 255 + 10 bytes.
  CHECK(lz4(bytes({0x1f, 'a', 0x01, 0x00, 0xff, 0x0a}), 64) == -1);
  {
    std::string out;
    REQUIRE(lz4(bytes({0x1f, 'a', 0x01, 0x00, 0xff, 0x0a}), 285, &out) == 285);
    CHECK(out == std::string(285, 'a'));
  }
}

TEST_CASE("the Blosc decoder refuses a frame that is not what it says", "[threedim][vdb][hostile]")
{
  const auto blosc = [](const std::string& src, std::size_t capacity, std::string* out = nullptr) {
    return guarded(vdb::blosc_decompress, src, capacity, out);
  };
  enum : uint8_t { shuffled = 0x1, stored = 0x2, bit_shuffled = 0x4, lz4 = 1 << 5 };
  const std::string eight_a = bytes({0x13, 'a', 0x01, 0x00});

  // Eight bytes of 'a', as an LZ4 stream.
  const std::string good = bloscFrame(lz4, 1, 8, eight_a);
  {
    std::string out;
    REQUIRE(blosc(good, 8, &out) == 8);
    CHECK(out == std::string(8, 'a'));
    REQUIRE(blosc(good, 64, &out) == 8);
  }
  // No room for what the frame says it holds.
  CHECK(blosc(good, 7) == -1);
  // Cut short anywhere, it is refused.
  for(std::size_t n = 0; n < good.size(); n++)
  {
    CAPTURE(n);
    CHECK(blosc(good.substr(0, n), 8) == -1);
  }

  const auto patched = [&](std::size_t at, uint32_t v) {
    std::string s = good;
    std::memcpy(s.data() + at, &v, 4);
    return s;
  };
  // More bytes than the stream decodes to.
  CHECK(blosc(patched(4, 9), 64) == -1);
  CHECK(blosc(patched(4, 0xffffffffu), 64) == -1);
  // A compressed size beyond the frame.
  CHECK(blosc(patched(12, 0x7fffffffu), 8) == -1);
  // A block that starts past the end, or at the very end.
  CHECK(blosc(patched(16, 0xfffffff0u), 8) == -1);
  CHECK(blosc(patched(16, uint32_t(good.size())), 8) == -1);
  CHECK(blosc(patched(16, uint32_t(good.size() - 2)), 8) == -1);
  // A stream longer than what is left.
  CHECK(blosc(patched(20, 0xffffffffu), 8) == -1);
  CHECK(blosc(patched(20, 5), 8) == -1);

  // A type size of zero, bit shuffling, the compressors that are not read.
  CHECK(blosc(bloscFrame(lz4, 0, 8, eight_a), 8) == -1);
  CHECK(blosc(bloscFrame(lz4 | bit_shuffled, 4, 8, eight_a), 8) == -1);
  for(int compressor : {0, 2, 4, 5, 6, 7})
    CHECK(blosc(bloscFrame(uint8_t(compressor << 5), 1, 8, eight_a), 8) == -1);

  // A stream that decodes to fewer bytes than the block.
  CHECK(blosc(bloscFrame(lz4, 1, 8, bytes({0x30, 'x', 'y', 'z'})), 8) == -1);

  // Stored as is: the bytes follow the header.
  {
    Bytes f;
    f.put<uint8_t>(2);
    f.put<uint8_t>(1);
    f.put<uint8_t>(stored);
    f.put<uint8_t>(4);
    f.put<uint32_t>(8);
    f.put<uint32_t>(8);
    f.put<uint32_t>(24);
    f.b += "12345678";
    std::string out;
    REQUIRE(blosc(f.b, 8, &out) == 8);
    CHECK(out == "12345678");
    CHECK(blosc(f.b.substr(0, 20), 8) == -1);
    CHECK(blosc(f.b, 4) == -1);
  }

  // zlib inside Blosc.
  {
    Bytes z;
    zipped(z, std::string(64, 'q'));
    const std::string frame = bloscFrame(uint8_t(3 << 5), 1, 64, z.b.substr(8));
    std::string out;
    REQUIRE(blosc(frame, 64, &out) == 64);
    CHECK(out == std::string(64, 'q'));
    std::string damaged = frame;
    damaged[damaged.size() - 3] ^= char(0x40);
    CHECK(blosc(damaged, 64) == -1);
  }

  CHECK(guarded(vdb::zlib_decompress, "not a zlib stream", 64) == -1);

  // "abc", stored: the stream the build without zlib refuses
  // (VdbWithoutZlib.cpp) is one zlib reads.
  CHECK(vdb::has_zlib);
  const uint8_t abc_stream[]{0x78, 0x01, 0x01, 0x03, 0x00, 0xfc, 0xff,
                             'a',  'b',  'c',  0x02, 0x4d, 0x01, 0x27};
  uint8_t abc[3]{};
  REQUIRE(vdb::zlib_decompress(abc_stream, sizeof(abc_stream), abc, sizeof(abc)) == 3);
  CHECK(std::memcmp(abc, "abc", 3) == 0);
}

TEST_CASE("a NanoVDB grid of another version, or without its box, is not taken as it is", "[threedim][vdb]")
{
  const std::string source = slurp("vdb-fog.vdb");
  const vdb::nano_file converted = vdb::load_vdb(source);
  REQUIRE(converted.grids.size() == 2);
  const std::string bare(
      static_cast<const char*>(converted.grids[0].data.get()), converted.grids[0].byte_size);

  // The grid says it has the layout of another version.
  {
    std::string old = bare;
    auto* gd = reinterpret_cast<nanovdb::GridData*>(old.data());
    gd->mVersion = nanovdb::Version(31, 0, 0);
    const vdb::nano_file f = vdb::load_nvdb(old);
    CHECK(f.grids.empty());
    REQUIRE(f.skipped.size() == 1);
    CHECK(f.skipped[0].find("NanoVDB format 31 is not supported") != std::string::npos);
  }
  // Written without statistics, a grid has no box of its active voxels: it
  // is found again from the nodes, a leaf counting whole.
  {
    std::string plain = bare;
    auto* gd = reinterpret_cast<nanovdb::GridData*>(plain.data());
    gd->setBBoxOn(false);
    const vdb::nano_file f = vdb::load_nvdb(plain);
    REQUIRE(f.error.empty());
    REQUIRE(f.grids.size() == 1);
    const int lo[3]{-5, -12, 11}, hi[3]{13, 6, 29};
    for(int c = 0; c < 3; c++)
    {
      CAPTURE(c);
      CHECK(f.grids[0].bbox_min[c] <= lo[c]);
      CHECK(f.grids[0].bbox_min[c] > lo[c] - 8);
      CHECK(f.grids[0].bbox_max[c] >= hi[c]);
      CHECK(f.grids[0].bbox_max[c] < hi[c] + 8);
    }
  }

  // The header of a .nvdb file: its version, its compression, the size of
  // a grid.
  const std::string file = slurp("vdb-fog-blosc.nvdb");
  {
    std::string other = file;
    const uint32_t version = 31u << 21;
    std::memcpy(other.data() + 8, &version, 4);
    const vdb::nano_file f = vdb::load_nvdb(other);
    CHECK(f.grids.empty());
    CHECK(f.error.find("NanoVDB file format 31 is not supported") != std::string::npos);
  }
  {
    std::string other = file;
    const uint16_t codec = 7;
    std::memcpy(other.data() + 14, &codec, 2);
    const vdb::nano_file f = vdb::load_nvdb(other);
    CHECK(f.grids.empty());
    CHECK(f.error == "unknown compression");
  }
  uint64_t real_size = 0;
  std::memcpy(&real_size, file.data() + 16, 8);
  for(uint64_t size : {uint64_t(0), real_size - 32, real_size + 32, uint64_t(1) << 40, ~uint64_t(0)})
  {
    std::string other = file;
    std::memcpy(other.data() + 16, &size, 8);
    const vdb::nano_file f = vdb::load_nvdb(other);
    CAPTURE(size);
    CHECK(f.grids.empty());
    CHECK_FALSE(f.error.empty());
  }

  // What the grids of a file take together has a limit, as for a .vdb.
  {
    vdb::limits tight;
    tight.file_bytes = real_size / 2;
    const vdb::nano_file f = vdb::load_nvdb(file, tight);
    CHECK(f.grids.empty());
    CHECK(f.error.find("take more than") != std::string::npos);
  }
}

TEST_CASE("the NanoVDB magic number of before 32.6 is that of a file or of a bare grid", "[threedim][vdb]")
{
  // "NanoVDB0": written before files and bare grids had each their own.
  const auto old_magic = [](std::string& bytes) { bytes[7] = '0'; };

  // A file: its version comes next.
  const std::string file = slurp("vdb-fog-blosc.nvdb");
  {
    std::string same = file;
    old_magic(same);
    const vdb::nano_file f = vdb::load_nvdb(same);
    CHECK(f.error.empty());
    CHECK(f.grids.size() == 2);
  }
  // A file of an older format is refused as that, not read as a bare grid.
  {
    std::string older = file;
    old_magic(older);
    const uint32_t version = 31u << 21;
    std::memcpy(older.data() + 8, &version, 4);
    const vdb::nano_file f = vdb::load_nvdb(older);
    CHECK(f.grids.empty());
    CHECK(f.error == "NanoVDB file format 31 is not supported (32 is)");
  }

  // A bare grid: its checksum comes next, then its version.
  const vdb::nano_file loaded = vdb::load_nvdb(file);
  REQUIRE(loaded.grids.size() == 2);
  const std::string bare(
      static_cast<const char*>(loaded.grids[0].data.get()), loaded.grids[0].byte_size);
  for(uint64_t checksum : {uint64_t(0), ~uint64_t(0), uint64_t(0x123456789abcdef0)})
  {
    CAPTURE(checksum);
    std::string grid = bare;
    old_magic(grid);
    std::memcpy(grid.data() + 8, &checksum, 8);
    const vdb::nano_file f = vdb::load_nvdb(grid);
    CHECK(f.error.empty());
    CHECK(f.grids.size() == 1);
  }
}

TEST_CASE("a damaged file is refused or read, never more", "[threedim][vdb][hostile]")
{
  // Every byte of the head of each file changed in turn, then bytes anywhere,
  // then the file cut at every length of its head: whatever comes out, the
  // readers return. What a damaged file may ask for is kept small.
  vdb::limits lim;
  lim.file_bytes = uint64_t(64) << 20;

  const auto damage = [&](const char* name, auto&& load) {
    const std::string good = slurp(name);
    const std::size_t head = std::min<std::size_t>(good.size(), 768);
    std::string bad = good;
    for(std::size_t i = 0; i < head; i++)
    {
      // The low bit, the high bit, or all of them.
      bad[i] = char(uint8_t(good[i]) ^ uint8_t(i % 3 == 0 ? 0xff : i % 3 == 1 ? 0x01 : 0x80));
      load(bad);
      bad[i] = good[i];
    }
    // A fixed sequence, so that a failure can be found again.
    uint32_t state = 0x9e3779b9u;
    const auto next = [&] {
      state = state * 1664525u + 1013904223u;
      return state >> 8;
    };
    for(int n = 0; n < 400; n++)
    {
      const std::size_t i = next() % good.size();
      bad[i] = char(next());
      load(bad);
      bad[i] = good[i];
    }
    for(std::size_t n = 0; n < head / 2; n++)
      load(std::string_view(good).substr(0, n));
    for(std::size_t n = head / 2; n < good.size(); n += 997)
      load(std::string_view(good).substr(0, n));
  };

  int loaded = 0;
  const auto check = [&](const vdb::nano_file& f) {
    // What is handed out is a grid a shader can walk.
    for(const vdb::nano_grid& g : f.grids)
    {
      REQUIRE(g.data);
      REQUIRE(g.byte_size >= sizeof(nanovdb::GridData));
      REQUIRE(static_cast<const nanovdb::GridData*>(g.data.get())->mGridSize == g.byte_size);
    }
    loaded += !f.grids.empty();
  };
  damage("vdb-fog.vdb", [&](std::string_view b) { check(vdb::load_vdb(b, lim)); });
  damage("vdb-sphere.vdb", [&](std::string_view b) { check(vdb::load_vdb(b, lim)); });
  damage("vdb-fog-blosc.nvdb", [&](std::string_view b) { check(vdb::load_nvdb(b, lim)); });
  // Most single bytes do not matter to the grids: the loop did read files.
  CHECK(loaded > 100);
}

TEST_CASE("a grid is refused for an offset no grid holds, or for padding", "[threedim][vdb][hostile]")
{
  const vdb::nano_file good = vdb::load_nvdb(slurp("vdb-fog-blosc.nvdb"));
  REQUIRE(good.grids.size() == 2);
  const auto* bytes = static_cast<const char*>(good.grids[0].data.get());
  const std::string bare(bytes, good.grids[0].byte_size);

  // The child of the root, at the ends of what an offset can say.
  const auto* floats = reinterpret_cast<const nanovdb::NanoGrid<float>*>(bytes);
  const auto* child
      = reinterpret_cast<const char*>(&floats->tree().root().data()->tile(0)->child);
  for(int64_t offset :
      {std::numeric_limits<int64_t>::max(), std::numeric_limits<int64_t>::min(),
       int64_t(bare.size()), -int64_t(bare.size())})
  {
    CAPTURE(offset);
    std::string bad = bare;
    std::memcpy(bad.data() + (child - bytes), &offset, sizeof(offset));
    const vdb::nano_file f = vdb::load_nvdb(bad);
    CHECK(f.grids.empty());
    REQUIRE(f.skipped.size() == 1);
    CHECK(f.skipped[0] == "density (damaged grid)");
  }

  // The same nodes, and megabytes of nothing after them: zeros weigh next to
  // nothing in a compressed file.
  std::string padded = bare;
  padded.resize(bare.size() * 4 + (std::size_t(1) << 20));
  const uint64_t size = padded.size();
  std::memcpy(
      padded.data() + offsetof(nanovdb::GridData, mGridSize), &size, sizeof(size));
  const vdb::nano_file f = vdb::load_nvdb(padded);
  CHECK(f.grids.empty());
  REQUIRE(f.skipped.size() == 1);
  CHECK(f.skipped[0] == "density (damaged grid)");
}

TEST_CASE("a grid counts twice while it is converted", "[threedim][vdb]")
{
  const std::string bytes = slurp("vdb-fog.vdb");
  vdb::memory_pool pool{uint64_t(1) << 32, 1};
  uint64_t once = 0, left = 0;
  {
    vdb::memory_use use{pool};
    vdb::limits lim;
    lim.memory = &use;
    REQUIRE(vdb::read(bytes, lim).grids.size() == 2);
    once = use.taken();
  }
  REQUIRE(once > 0);
  {
    vdb::memory_use use{pool};
    vdb::limits lim;
    lim.memory = &use;
    REQUIRE(vdb::load_vdb(bytes, lim).grids.size() == 2);
    left = use.taken();
  }
  // Once both are made, each is there once.
  CHECK(left == once);

  // What is counted is what they weigh, with little more: a vector grid too,
  // whose nodes are twice those of a scalar one.
  uint64_t weight = 0;
  for(const vdb::nano_grid& g : vdb::load_vdb(bytes).grids)
    weight += g.byte_size;
  CAPTURE(weight);
  CHECK(left + 2 * 4096 >= weight);
  CHECK(left <= weight + weight / 8);

  // Room for the two grids, and for no second one of the vector grid, which
  // is more than half of them.
  vdb::limits tight;
  tight.file_bytes = once + once / 8;
  CHECK(vdb::read(bytes, tight).grids.size() == 2);
  const vdb::nano_file f = vdb::load_vdb(bytes, tight);
  REQUIRE(f.skipped.size() == 1);
  CHECK(f.skipped[0].starts_with("v (the grids of the file decode to more than"));
}

TEST_CASE("the decodes share a part of the memory of the machine", "[threedim][vdb]")
{
  for(uint64_t physical :
      {uint64_t(0), uint64_t(1) << 30, uint64_t(16) << 30, uint64_t(512) << 30})
    for(int decodes : {1, 2, 4})
    {
      CAPTURE(physical, decodes);
      const vdb::memory_pool pool{physical, decodes};
      const uint64_t known = physical ? physical : uint64_t(16) << 30;
      CHECK(pool.share * decodes + pool.rest <= known / 4 * 3);
      CHECK(pool.most() > known / 3);
    }

  // 384 MiB: 96 for each of two decodes, 192 for the one that needs more.
  constexpr uint64_t MiB = uint64_t(1) << 20;
  vdb::memory_pool pool{512 * MiB, 2};
  REQUIRE(pool.share == 96 * MiB);
  REQUIRE(pool.most() == 288 * MiB);

  std::atomic<bool> large_done{false}, small_ran{false}, second_ran{false};
  std::optional<vdb::memory_use> large{pool};
  large->take(200 * MiB);
  // Any number a file holds.
  CHECK_THROWS(large->take(100 * MiB));
  CHECK_THROWS(large->take(~uint64_t(0)));
  CHECK(large->taken() == 200 * MiB);

  // A decode within its share does not wait for the large one.
  std::thread{[&] {
    vdb::memory_use use{pool};
    use.take(96 * MiB);
    small_ran = true;
  }}.join();
  CHECK(small_ran);

  // Another large one does: what it needs is held by the first, and then by
  // itself. Asked from another thread, as the one that holds it may not.
  const auto rest_is_free = [&] {
    bool free = false;
    std::thread{[&] {
      if(std::unique_lock rest{pool.rest_taken, std::try_to_lock})
        free = true;
    }}.join();
    return free;
  };
  CHECK_FALSE(rest_is_free());
  std::atomic<bool> second_holds{false};
  std::thread second{[&] {
    vdb::memory_use use{pool};
    use.take(100 * MiB);
    second_ran = large_done.load();
    second_holds = !rest_is_free();
  }};
  large_done = true;
  large.reset();
  second.join();
  CHECK(second_ran);
  CHECK(second_holds);
  CHECK(rest_is_free());

  // A file is charged to the decode, and refused when it asks for more.
  vdb::memory_pool small{MiB, 1};
  vdb::memory_use use{small};
  vdb::limits lim;
  lim.memory = &use;
  Bytes f;
  fileHeader(f, 1);
  grid(f, [](Bytes& f) {
    gridHead(f, 0, 1);
    f.origin(0, 0, 0);
    node32With(f, 600, node16OfTiles);
  });
  const vdb::file r = vdb::read(f.b, lim);
  CHECK(r.grids.empty());
  CHECK(mentions(r, "there are for it on this machine"));
  CHECK(use.taken() == 0);
}

TEST_CASE("the reading of a file that is not wanted any more stops", "[threedim][vdb]")
{
  // Two grids: the second is not tried after the first was given up.
  std::atomic<uint32_t> latest{3};
  vdb::limits lim;
  lim.latest = &latest;
  lim.number = 3;
  const std::string vdb_file = slurp("vdb-fog.vdb"), nvdb_file = slurp("vdb-fog-blosc.nvdb");
  CHECK(vdb::load_vdb(vdb_file, lim).grids.size() == 2);
  CHECK(vdb::load_nvdb(nvdb_file, lim).grids.size() == 2);

  latest = 4;
  for(const vdb::nano_file& f : {vdb::load_vdb(vdb_file, lim), vdb::load_nvdb(nvdb_file, lim)})
  {
    CHECK(f.grids.empty());
    CHECK(f.skipped.empty());
    CHECK(f.error == "not wanted any more");
  }
}

TEST_CASE("an instance of another grid is reported as one", "[threedim][vdb]")
{
  Bytes f;
  fileHeader(f, 1);
  f.str("smoke");
  f.str("Tree_float_5_4_3");
  f.str("density");
  const std::size_t at = f.b.size();
  f.zeros(24);
  const int64_t end = int64_t(f.b.size());
  std::memcpy(f.b.data() + at, &end, 8);
  std::memcpy(f.b.data() + at + 16, &end, 8);
  const vdb::file r = vdb::read(f.b);
  CHECK(r.grids.empty());
  REQUIRE(r.skipped.size() == 1);
  CHECK(r.skipped[0] == "smoke (instance of the grid density)");
}
