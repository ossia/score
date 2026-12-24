#pragma once
#include <ossia/dataflow/geometry_port.hpp>

#include <meshoptimizer.h>

#include <array>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace Threedim
{
//! Replaces the corners of a triangle list by its distinct vertices, and
//! returns the index of each corner. Two corners are one vertex when every
//! attribute has the same bytes in both, hence the triangles read through the
//! indices are exactly the ones given.
//!
//! The attributes hold `vertex_count` vertices each; null ones are left out.
//! Returns null, with nothing changed, when no two corners are the same.
template <typename... T>
std::shared_ptr<std::vector<uint32_t>> share_vertices(
    uint32_t& vertex_count, const std::shared_ptr<std::vector<T>>&... attributes)
{
  static_assert(sizeof...(T) <= 16, "meshoptimizer's limit");
  if(vertex_count == 0)
    return {};

  const auto vertex_bytes = [count = vertex_count](const auto& values) {
    return values.size() / count * sizeof(values[0]);
  };
  std::array<meshopt_Stream, sizeof...(T)> streams{};
  std::size_t stream_count = 0;
  const auto describe = [&](const auto& attribute) {
    if(attribute && !attribute->empty())
      streams[stream_count++] = {
          attribute->data(), vertex_bytes(*attribute), vertex_bytes(*attribute)};
  };
  (describe(attributes), ...);
  if(stream_count == 0)
    return {};

  auto indices = std::make_shared<std::vector<uint32_t>>(vertex_count);
  const std::size_t distinct = meshopt_generateVertexRemapMulti(
      indices->data(), nullptr, vertex_count, vertex_count, streams.data(),
      stream_count);
  if(distinct == vertex_count)
    return {};

  const auto compact = [&](const auto& attribute) {
    if(!attribute || attribute->empty())
      return;
    std::decay_t<decltype(*attribute)> kept(
        attribute->size() / vertex_count * distinct);
    meshopt_remapVertexBuffer(
        kept.data(), attribute->data(), vertex_count, vertex_bytes(*attribute),
        indices->data());
    *attribute = std::move(kept);
  };
  (compact(attributes), ...);
  vertex_count = uint32_t(distinct);
  return indices;
}

//! A buffer of a primitive that shares the ownership of `values`: no copy.
template <typename T>
ossia::buffer_resource_ptr
make_shared_buffer(std::shared_ptr<std::vector<T>> values, ossia::buffer_data::usage usage)
{
  auto buffer = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data data;
  data.byte_size = int64_t(values->size() * sizeof(T));
  data.data = std::shared_ptr<const void>(values, values->data());
  data.usage_hint = usage;
  buffer->resource = std::move(data);
  buffer->dirty_index = 1;
  return buffer;
}

//! Adds an attribute in a buffer of its own. Null or empty: not there.
template <typename T>
void add_attribute(
    ossia::mesh_primitive& primitive, std::shared_ptr<std::vector<T>> values,
    ossia::attribute_semantic semantic, ossia::vertex_format format, int components)
{
  if(!values || values->empty())
    return;
  ossia::vertex_attribute attribute;
  attribute.semantic = semantic;
  attribute.format = format;
  attribute.buffer_index = uint32_t(primitive.vertex_buffers.size());
  attribute.byte_offset = 0;
  attribute.byte_stride = uint32_t(components * sizeof(T));
  attribute.rate = ossia::vertex_attribute::input_rate::per_vertex;
  primitive.attributes.push_back(attribute);
  primitive.vertex_buffers.push_back(make_shared_buffer(
      std::move(values), ossia::buffer_data::usage::vertex_buffer));
}

//! Null indices: the vertices are the corners of the triangles, in order.
inline void set_indices(
    ossia::mesh_primitive& primitive, std::shared_ptr<std::vector<uint32_t>> indices)
{
  if(!indices)
    return;
  primitive.index_type = ossia::index_format::uint32;
  primitive.index_count = uint32_t(indices->size());
  primitive.index_buffer = make_shared_buffer(
      std::move(indices), ossia::buffer_data::usage::index_buffer);
}
}
