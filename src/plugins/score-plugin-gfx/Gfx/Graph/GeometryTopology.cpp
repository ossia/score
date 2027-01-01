#include "GeometryTopology.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace score::gfx
{
std::vector<uint32_t> triangleFanToList(std::span<const uint32_t> order)
{
  std::vector<uint32_t> list;
  if(order.size() < 3)
    return list;
  list.reserve(3 * (order.size() - 2));
  for(std::size_t i = 2; i < order.size(); i++)
    list.insert(list.end(), {order[0], order[i - 1], order[i]});
  return list;
}

bool lowerTriangleFan(ossia::geometry& g)
{
  if(g.topology != ossia::geometry::triangle_fan)
    return false;
  if(!g.cpu_draw_commands.empty() || g.indirect_count.handle
     || g.find_auxiliary("_indirect_draw") || g.find_auxiliary("_indirect_draw_indexed"))
    return false;

  std::vector<uint32_t> order;
  if(g.index.buffer < 0)
  {
    order.resize(std::max(0, g.vertices));
    for(std::size_t i = 0; i < order.size(); i++)
      order[i] = uint32_t(i);
  }
  else
  {
    if(g.index.buffer >= (int)g.buffers.size())
      return false;
    const auto* cpu
        = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[g.index.buffer].data);
    if(!cpu || !cpu->raw_data)
      return false;
    const bool u16 = g.index.format == decltype(g.index)::uint16;
    const int64_t stride = u16 ? 2 : 4;
    const int64_t avail
        = std::max<int64_t>(0, (cpu->byte_size - g.index.byte_offset) / stride);
    const int64_t count = std::min<int64_t>(std::max(0, g.indices), avail);
    const auto* base = static_cast<const char*>(cpu->raw_data.get()) + g.index.byte_offset;
    order.resize(count);
    for(int64_t i = 0; i < count; i++)
    {
      if(u16)
      {
        uint16_t v;
        std::memcpy(&v, base + 2 * i, 2);
        order[i] = v;
      }
      else
      {
        std::memcpy(&order[i], base + 4 * i, 4);
      }
    }
  }

  const auto list = triangleFanToList(order);
  // An empty list still draws nothing, as the fan did; a zero-byte buffer
  // would be skipped as "not ready" by the mesh upload.
  const std::size_t bytes = std::max<std::size_t>(list.size(), 1) * sizeof(uint32_t);
  auto data = std::shared_ptr<uint32_t[]>(new uint32_t[bytes / sizeof(uint32_t)]{});
  std::memcpy(data.get(), list.data(), list.size() * sizeof(uint32_t));

  g.buffers.push_back(
      {.data = ossia::geometry::cpu_buffer{
           std::shared_ptr<void>(data, static_cast<void*>(data.get())), (int64_t)bytes},
       .dirty = true});

  g.index.buffer = int(g.buffers.size() - 1);
  g.index.byte_offset = 0;
  g.index.format = decltype(g.index)::uint32;
  g.indices = int(list.size());
  g.topology = ossia::geometry::triangles;
  return true;
}

std::span<const uint32_t> drawTopologies(const ossia::geometry& g) noexcept
{
  const auto* aux = g.find_auxiliary("draw_topologies");
  if(!aux || !ossia::valid_index(aux->buffer, g.buffers))
    return {};
  const auto* cpu
      = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[aux->buffer].data);
  if(!cpu || !cpu->raw_data || aux->byte_offset < 0
     || aux->byte_offset + aux->byte_size > cpu->byte_size)
    return {};
  const auto* bytes = static_cast<const char*>(cpu->raw_data.get()) + aux->byte_offset;
  return {
      reinterpret_cast<const uint32_t*>(bytes),
      std::size_t(aux->byte_size) / sizeof(uint32_t)};
}

static const ossia::geometry::cpu_buffer*
drawIndexSourceBuffer(const ossia::geometry& g) noexcept
{
  const auto* aux = g.find_auxiliary("draw_index_sources");
  if(!aux || !ossia::valid_index(aux->buffer, g.buffers))
    return nullptr;
  const auto* cpu
      = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[aux->buffer].data);
  return cpu && cpu->raw_data ? cpu : nullptr;
}

std::span<const DrawIndexSource> drawIndexSources(const ossia::geometry& g) noexcept
{
  const auto* cpu = drawIndexSourceBuffer(g);
  if(!cpu)
    return {};
  return {
      static_cast<const DrawIndexSource*>(cpu->raw_data.get()),
      std::size_t(cpu->byte_size) / sizeof(DrawIndexSource)};
}

static const void* gpuIndexBuffer(const ossia::geometry& g) noexcept
{
  if(!ossia::valid_index(g.index.buffer, g.buffers))
    return nullptr;
  const auto* gpu
      = ossia::get_if<ossia::geometry::gpu_buffer>(&g.buffers[g.index.buffer].data);
  return gpu ? gpu->handle : nullptr;
}

static bool sameCommands(
    std::span<const ossia::geometry::draw_command> a,
    std::span<const ossia::geometry::draw_command> b) noexcept
{
  return a.size() == b.size()
         && (a.empty() || std::memcmp(a.data(), b.data(), a.size_bytes()) == 0);
}

bool PointDraws::madeFrom(const ossia::mesh_list& meshes) const noexcept
{
  if(m_made.size() != meshes.meshes.size())
    return false;
  for(std::size_t i = 0; i < m_made.size(); i++)
  {
    const auto& g = meshes.meshes[i];
    const auto& made = m_made[i];
    const auto* sources = drawIndexSourceBuffer(g);
    if(!made.sources || !sources || sources->raw_data != made.sources
       || gpuIndexBuffer(g) != made.index_buffer
       || !sameCommands(g.cpu_draw_commands, made.commands))
      return false;
  }
  return true;
}

PointDraws::Range PointDraws::list(
    const void* indices, uint32_t count, uint32_t size, uint32_t vertexCount)
{
  const std::size_t first = m_vertices.size();
  m_seen.assign(vertexCount, false);
  const auto read = [&]<typename T>(const T*) {
    const auto* bytes = static_cast<const char*>(indices);
    for(std::size_t i = 0; i < count; i++)
    {
      T v;
      std::memcpy(&v, bytes + i * sizeof(T), sizeof(T));
      if(v >= vertexCount)
        return false;
      if(!m_seen[v])
      {
        m_seen[v] = true;
        m_vertices.push_back(v);
      }
    }
    return true;
  };
  const bool valid = size == 2 ? read((const uint16_t*)nullptr) : read((const uint32_t*)nullptr);
  const std::size_t listed = m_vertices.size() - first;
  if(!valid || listed == count)
  {
    m_vertices.resize(first);
    return {};
  }
  return {uint32_t(first), uint32_t(listed)};
}

void PointDraws::list(const ossia::geometry& g, Mesh& out)
{
  if(g.topology == ossia::geometry::points || !ossia::valid_index(g.index.buffer, g.buffers))
    return;

  const auto& buffer = g.buffers[g.index.buffer].data;
  if(const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&buffer))
  {
    if(!g.cpu_draw_commands.empty() || g.indirect_count.handle || g.indices <= 0
       || g.vertices <= 0 || g.index.byte_offset < 0 || !cpu->raw_data)
      return;
    const uint32_t size = g.index.format == decltype(g.index)::uint16 ? 2 : 4;
    if(g.index.byte_offset + int64_t(g.indices) * size > cpu->byte_size)
      return;
    const Range r = list(
        static_cast<const char*>(cpu->raw_data.get()) + g.index.byte_offset,
        uint32_t(g.indices), size, uint32_t(g.vertices));
    if(r.count == 0)
      return;
    out.commands.push_back(
        {.index_or_vertex_count = r.count,
         .instance_count = uint32_t(std::max(0, g.instances)),
         .first_index_or_vertex = r.first,
         .base_vertex = 0,
         .first_instance = 0});
    out.listed.push_back(1);
    return;
  }

  const auto* handle = ossia::get_if<ossia::geometry::gpu_buffer>(&buffer)->handle;
  const auto sources = drawIndexSources(g);
  if(sources.empty() || g.cpu_draw_commands.empty())
    return;

  bool any = false;
  out.commands.assign(g.cpu_draw_commands.begin(), g.cpu_draw_commands.end());
  out.listed.assign(out.commands.size(), 0);
  for(std::size_t c = 0; c < out.commands.size(); c++)
  {
    auto& cmd = out.commands[c];
    const auto it = std::ranges::lower_bound(
        sources, cmd.first_index_or_vertex, {}, &DrawIndexSource::first_index);
    if(it == sources.end() || it->first_index != cmd.first_index_or_vertex
       || it->index_count != cmd.index_or_vertex_count || it->index_buffer != handle)
      continue;

    auto [known, added] = m_ranges.try_emplace(it->serial, Range{});
    if(added)
    {
      if(const auto was = m_previousRanges.find(it->serial); was != m_previousRanges.end())
      {
        if(const Range old = was->second; old.count > 0)
        {
          known->second = {uint32_t(m_vertices.size()), old.count};
          const auto from = m_previousVertices.begin() + old.first;
          m_vertices.insert(m_vertices.end(), from, from + old.count);
        }
      }
      else
      {
        known->second
            = list(it->indices, it->index_count, it->index_size, it->vertex_count);
      }
    }
    if(const Range r = known->second; r.count > 0)
    {
      cmd.first_index_or_vertex = r.first;
      cmd.index_or_vertex_count = r.count;
      out.listed[c] = 1;
      any = true;
    }
  }
  if(!any)
    out.commands.clear();
}

bool PointDraws::update(const ossia::mesh_list& meshes)
{
  if(madeFrom(meshes))
    return false;

  bool changed = m_meshes.size() != meshes.meshes.size();
  std::swap(m_vertices, m_previousVertices);
  std::swap(m_ranges, m_previousRanges);
  m_vertices.clear();
  m_ranges.clear();
  m_meshes.resize(meshes.meshes.size());
  m_made.assign(meshes.meshes.size(), {});
  std::vector<ossia::geometry::draw_command> before;

  for(std::size_t i = 0; i < m_meshes.size(); i++)
  {
    const auto& g = meshes.meshes[i];
    auto& out = m_meshes[i];
    std::swap(before, out.commands);
    out.commands.clear();
    out.listed.clear();
    list(g, out);
    changed |= !sameCommands(before, out.commands);

    if(const auto* sources = drawIndexSourceBuffer(g))
      m_made[i] = {
          sources->raw_data, gpuIndexBuffer(g),
          {g.cpu_draw_commands.begin(), g.cpu_draw_commands.end()}};
  }
  return changed || m_vertices != m_previousVertices;
}

void PointDraws::clear()
{
  *this = {};
}
}
