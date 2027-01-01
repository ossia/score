#pragma once
#include <ossia/dataflow/geometry_port.hpp>

#include <ossia/detail/hash_map.hpp>

#include <score_plugin_gfx_export.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace score::gfx
{
// The triangle list a fan over `order` draws: {order[0], order[i - 1], order[i]}
// for every i >= 2, the fan's own winding.
SCORE_PLUGIN_GFX_EXPORT
std::vector<uint32_t> triangleFanToList(std::span<const uint32_t> order);

// Rewrites a triangle_fan geometry as an indexed triangle list on the CPU. The
// vertex buffers are kept as they are, CPU or GPU; a CPU uint32 index buffer is
// appended. Returns false and leaves `g` untouched when it is not a fan, or a
// fan whose order is not visible on the CPU: a GPU index buffer, an indirect
// draw, or per-command draws.
SCORE_PLUGIN_GFX_EXPORT
bool lowerTriangleFan(ossia::geometry& g);

// The topology (ossia::geometry::topology values) of each draw command of `g`,
// from the CPU auxiliary "draw_topologies" the Scene Preprocessor publishes when
// a scene has draws that are not triangle lists. Empty without: every command
// is then drawn in the topology of `g`. The list follows the command list: a
// filter that drops or moves commands does the same here.
SCORE_PLUGIN_GFX_EXPORT
std::span<const uint32_t> drawTopologies(const ossia::geometry& g) noexcept;

// Where the CPU has the indices of a mesh that the Scene Preprocessor copied
// into the index buffer of its batch. It publishes one for each such mesh in
// the CPU auxiliary "draw_index_sources", whose buffer keeps the indices alive.
// The commands that draw the mesh name the same first_index and index_count.
struct DrawIndexSource
{
  const void* index_buffer{}; // the batch's, a gpu_buffer::handle
  const void* indices{};
  uint64_t serial{}; // another one for other indices
  uint32_t first_index{};
  uint32_t index_count{};
  uint32_t vertex_count{};
  uint32_t index_size{}; // 2 or 4 bytes
};
std::span<const DrawIndexSource> drawIndexSources(const ossia::geometry& g) noexcept;

// What draws a geometry as points with each vertex of a draw once: as many
// indices as a triangle mesh has, most vertices are drawn five or six times.
//
// The vertices of a draw are listed in the order its indices first use them, so
// that of several points at one place the same one is in front as with all the
// indices. Only what the CPU can read is listed: a command keeps its own indices
// when they are in a GPU buffer, when none of them repeats, and when the GPU
// writes the commands.
class SCORE_PLUGIN_GFX_TEST_EXPORT PointDraws
{
public:
  struct Mesh
  {
    // The commands of the mesh, in their order, with the range of vertices()
    // in place of the range of indices where `listed`. Empty: nothing is.
    std::vector<ossia::geometry::draw_command> commands;
    std::vector<uint8_t> listed;
  };

  // Lists the vertices of `meshes`; returns whether the lists or the commands
  // are others than before. Those of a mesh of the Scene Preprocessor are kept
  // until it is gone, and nothing is done for a geometry that is the last one.
  bool update(const ossia::mesh_list& meshes);
  void clear();

  std::span<const uint32_t> vertices() const noexcept { return m_vertices; }
  const Mesh* mesh(std::size_t i) const noexcept
  {
    return i < m_meshes.size() && !m_meshes[i].commands.empty() ? &m_meshes[i] : nullptr;
  }

private:
  struct Range
  {
    uint32_t first{};
    uint32_t count{}; // 0: no index repeats, or one names no vertex
  };
  Range list(const void* indices, uint32_t count, uint32_t size, uint32_t vertexCount);

  void list(const ossia::geometry& g, Mesh& out);

  // What the commands of a mesh were made from; `sources` is null for a mesh
  // that has its indices on the CPU, which its producer can rewrite in place.
  struct Made
  {
    std::shared_ptr<void> sources;
    const void* index_buffer{};
    std::vector<ossia::geometry::draw_command> commands;
  };
  bool madeFrom(const ossia::mesh_list& meshes) const noexcept;

  std::vector<Mesh> m_meshes;
  std::vector<Made> m_made;
  std::vector<uint32_t> m_vertices;
  ossia::hash_map<uint64_t, Range> m_ranges; // by DrawIndexSource::serial

  // Of the last update(), for their memory.
  std::vector<uint32_t> m_previousVertices;
  ossia::hash_map<uint64_t, Range> m_previousRanges;
  std::vector<bool> m_seen;
};
}
