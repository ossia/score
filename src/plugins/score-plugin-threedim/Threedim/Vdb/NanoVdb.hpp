#pragma once
#include <Threedim/Vdb/VdbReader.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Threedim::vdb
{
// One NanoVDB grid: `data` points at its nanovdb::GridData, 32-byte aligned,
// followed by the tree; `byte_size` bytes in all. This is the buffer a shader
// walks with PNanoVDB.h.
struct nano_grid
{
  std::string name;
  grid_class cls{grid_class::unknown};
  // Values per voxel: 1 (float) or 3 (three floats).
  int components{1};

  std::shared_ptr<const void> data;
  uint64_t byte_size{};

  // Inclusive index-space bounds of the active voxels; empty when max < min.
  int32_t bbox_min[3]{};
  int32_t bbox_max[3]{-1, -1, -1};
  uint64_t active_voxels{};

  // Index space to world space: world = M * (i, j, k, 1), column-major.
  double index_to_world[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct nano_file
{
  std::vector<nano_grid> grids;
  // "name (type)" of each grid that was not loaded.
  std::vector<std::string> skipped;
  // Empty on success.
  std::string error;
};

// An OpenVDB file (.vdb), converted to NanoVDB grids. The grids are decoded
// and converted one after the other, on the calling thread; a grid is built
// as it is decoded, so that at most one of them exists twice at a time.
nano_file load_vdb(std::string_view bytes, const limits& lim = {});

// A NanoVDB file (.nvdb), uncompressed or compressed with zlib or Blosc. The
// file is a memory image of the grids: each is checked (header, node ranges,
// child offsets) and refused when something in it points outside of it.
// `lim.file_bytes` bounds what the grids take together: a compressed file
// is not trusted to be of the size it has.
nano_file load_nvdb(std::string_view bytes, const limits& lim = {});
}
