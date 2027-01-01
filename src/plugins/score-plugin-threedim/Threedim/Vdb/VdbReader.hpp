#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Threedim::vdb
{
// Reader for OpenVDB files (.vdb), without the OpenVDB library.
//
// Reads the grids whose tree is the standard one (root, 32^3, 16^3 and 8^3
// nodes, "5_4_3") and whose values are floats, doubles, 32 or 64 bit integers
// or vectors of three floats or doubles; every value comes out as float.
// Files from format version 220 on (OpenVDB 1.0, 2012), compressed with zlib
// or Blosc or not at all, values stored in full or half precision.
// Other grids (points, booleans, masks, other tree shapes), and the ones
// that cannot be read, are listed in `file::skipped`.

enum class grid_class : uint8_t
{
  unknown,
  level_set,
  fog_volume,
  staggered
};

// A region of 8^3 voxels with one value each.
struct leaf
{
  int32_t origin[3];
  // Bit (x * 64 + y * 8 + z) is set when the voxel at origin + (x, y, z) is
  // active.
  uint64_t mask[8];
};

// A cubic region, 8, 128 or 4096 voxels wide, whose voxels all have the same
// value. Inactive ones are kept when their value is not the background: the
// inside of a level set, away from its surface, is made of them.
struct tile
{
  int32_t origin[3];
  int32_t dim;
  float value[3];
  bool active{true};
};

struct grid
{
  std::string name;
  std::string type; // As in the file, e.g. "Tree_float_5_4_3".
  grid_class cls{grid_class::unknown};

  // Values per voxel: 1, or 3 for a vector grid.
  int components{1};
  float background[3]{};

  // Index space to world space: world = M * (i, j, k, 1), column-major. A
  // grid with a frustum transform is not read.
  double index_to_world[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

  std::vector<leaf> leaves;
  // 512 * components floats per leaf, in the order of `leaves`; the value of
  // the voxel at origin + (x, y, z) is at index (x * 64 + y * 8 + z).
  std::vector<float> values;
  std::vector<tile> tiles;

  // Inclusive bounds of the active voxels, and their count.
  int32_t bbox_min[3]{};
  int32_t bbox_max[3]{-1, -1, -1};
  uint64_t active_voxels{};
};

// What a node weighs once it is built, as a tree that is being made or as a
// NanoVDB grid: a slot per child, which holds a pointer or a value, two bits
// for each, and a header (place, box, statistics).
constexpr uint64_t node_bytes(int log2, int components) noexcept
{
  const uint64_t count = uint64_t(1) << (3 * log2);
  const uint64_t slot = components > 1 ? 2 * sizeof(uint64_t) : sizeof(uint64_t);
  return count * slot + count / 4 + 96;
}
// The same for a leaf, its values apart.
constexpr uint64_t leaf_node_bytes = 128;

struct file
{
  std::vector<grid> grids;
  // "name (type)" or "name (reason)" of each grid that was not read.
  std::vector<std::string> skipped;
  // Empty on success.
  std::string error;
};

// The memory of the machine that the decodes running at the same time share.
// Each has a share of its own. The rest goes to one decode at a time, for the
// file that needs more than a share: another such file waits for its turn.
// What a decode leaves once it is done is not counted here.
struct memory_pool
{
  // `physical` is the memory of the machine, 0 when it is not known; a quarter
  // of it is left to everything else.
  memory_pool(uint64_t physical, int decodes) noexcept;

  // The most one decode can take.
  uint64_t most() const noexcept { return share + rest; }

  uint64_t share{};
  uint64_t rest{};
  std::mutex rest_taken;
};

// What one decode has taken from the pool, given back at its end. Not for a
// thread that must not wait.
class memory_use
{
public:
  explicit memory_use(memory_pool& p) noexcept
      : m_pool{p}
  {
  }
  memory_use(const memory_use&) = delete;
  memory_use& operator=(const memory_use&) = delete;

  // Throws when the decode would take more than the pool has for one.
  void take(uint64_t bytes);
  void give(uint64_t bytes) noexcept;
  uint64_t taken() const noexcept { return m_taken; }

private:
  memory_pool& m_pool;
  uint64_t m_taken{};
  std::unique_lock<std::mutex> m_rest;
};

// What a file may ask for. The numbers of a file are not trusted: a few
// kilobytes can describe terabytes of voxels.
struct limits
{
  // Most bytes the values of the leaves of one grid may take: what a NanoVDB
  // grid holds, addressed with 32 bits by the shaders.
  uint64_t grid_bytes{uint64_t(1) << 32};
  // Most bytes the grids of one file may take while they are decoded (nodes,
  // leaves, their values, tiles), all together.
  uint64_t file_bytes{uint64_t(16) << 30};

  // When set, the bytes are also taken from what the decodes share.
  memory_use* memory{};

  // When set, the reading ends with an error as soon as `*latest` is not
  // `number` any more: the file is not wanted any longer.
  const std::atomic<uint32_t>* latest{};
  uint32_t number{};

  bool stopped() const noexcept
  {
    return latest && latest->load(std::memory_order_relaxed) != number;
  }
};

// Receives the grids of a file one after the other, each as it is decoded:
// what builds something else out of a grid does not need its values held
// whole next to what it builds.
struct sink
{
  virtual ~sink() = default;
  // The tree of `g` is known: name, type, class, transform, background,
  // tiles, and the leaves with their origins and masks. `g.values` is empty.
  virtual void begin(grid& g) = 0;
  // Where the 512 * components values of leaf `index` of `g.leaves` go. They
  // are written before the next call.
  virtual float* leaf(grid& g, std::size_t index) = 0;
  // Every leaf was written and the bounds are known. `g` can be moved from.
  virtual void end(grid& g) = 0;
  // The grid that began cannot be read to its end, or begin() threw: what
  // was made of it is dropped.
  virtual void fail(grid& g) noexcept = 0;
  // Whether the grid exists a second time while it is made, which then counts
  // against the limits until end() returns.
  virtual bool twice() const noexcept { return false; }
};

// Every grid, with its values in `grid::values`.
file read(std::string_view bytes, const limits& lim = {});

// The grids go to `to`; `report.grids` stays empty. Does not throw: what
// `to` throws for a grid is that grid's reason in `report.skipped`.
void read(std::string_view bytes, sink& to, file& report, const limits& lim = {});
}
