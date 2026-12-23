#pragma once
#include <fastgltf/types.hpp>
#include <fastgltf/util.hpp>

#include <meshoptimizer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <variant>
#include <vector>

namespace Threedim
{

// The bytes of a buffer read in memory; empty when there are none (a fallback
// buffer, an URI that was not read).
inline std::span<const std::byte> gltfBufferBytes(const fastgltf::Buffer& buffer) noexcept
{
  return std::visit(
      fastgltf::visitor{
          [](const auto&) { return std::span<const std::byte>{}; },
          [](const fastgltf::sources::Array& a) {
            return std::span<const std::byte>{a.bytes.data(), a.bytes.size()};
          },
          [](const fastgltf::sources::Vector& v) {
            return std::span<const std::byte>{v.bytes.data(), v.bytes.size()};
          },
          [](const fastgltf::sources::ByteView& b) {
            return std::span<const std::byte>{b.bytes.data(), b.bytes.size()};
          },
      },
      buffer.data);
}

// Whether the decoder can be called on this view: it only asserts what it
// needs of the stride, the count and the filter.
inline bool meshoptViewIsValid(const fastgltf::CompressedBufferView& c) noexcept
{
  using Mode = fastgltf::MeshoptCompressionMode;
  using Filter = fastgltf::MeshoptCompressionFilter;
  const std::size_t stride = c.byteStride;
  if(c.count == 0)
    return false;
  if(c.mode != Mode::Attributes)
    return (stride == 2 || stride == 4) && c.filter == Filter::None
           && (c.mode != Mode::Triangles || c.count % 3 == 0);

  if(stride == 0 || stride > 256 || stride % 4 != 0)
    return false;
  switch(c.filter)
  {
    case Filter::None:
    case Filter::Exponential:
      return true;
    case Filter::Octahedral:
    case Filter::Color:
      return stride == 4 || stride == 8;
    case Filter::Quaternion:
      return stride == 8;
  }
  return false;
}

// The buffer views that the accessors and the images read.
inline std::vector<bool> usedBufferViews(const fastgltf::Asset& asset)
{
  std::vector<bool> used(asset.bufferViews.size());
  const auto use = [&](std::size_t view) {
    if(view < used.size())
      used[view] = true;
  };
  for(const auto& accessor : asset.accessors)
  {
    if(accessor.bufferViewIndex.has_value())
      use(*accessor.bufferViewIndex);
    if(accessor.sparse.has_value())
    {
      use(accessor.sparse->indicesBufferView);
      use(accessor.sparse->valuesBufferView);
    }
  }
  for(const auto& image : asset.images)
    if(const auto* view = std::get_if<fastgltf::sources::BufferView>(&image.data))
      use(view->bufferViewIndex);
  return used;
}

// Decodes the buffer views of EXT_meshopt_compression and
// KHR_meshopt_compression that something reads, each in a buffer of its own,
// which the view then names: the rest of the loader sees an uncompressed file.
// False when one of them cannot be decoded.
inline bool decodeMeshoptViews(fastgltf::Asset& asset)
{
  using Mode = fastgltf::MeshoptCompressionMode;
  using Filter = fastgltf::MeshoptCompressionFilter;

  const auto used = usedBufferViews(asset);
  for(std::size_t i = 0; i < used.size(); i++)
  {
    auto& view = asset.bufferViews[i];
    if(!view.meshoptCompression || !used[i])
      continue;
    const fastgltf::CompressedBufferView& c = *view.meshoptCompression;
    if(!meshoptViewIsValid(c) || c.bufferIndex >= asset.buffers.size())
      return false;

    const auto bytes = gltfBufferBytes(asset.buffers[c.bufferIndex]);
    if(c.byteLength == 0 || c.byteLength > bytes.size()
       || c.byteOffset > bytes.size() - c.byteLength)
      return false;
    if(c.count > view.byteLength / c.byteStride)
      return false;
    const std::size_t size = c.count * c.byteStride;

    const auto* input
        = reinterpret_cast<const unsigned char*>(bytes.data() + c.byteOffset);
    fastgltf::sources::Array decoded{fastgltf::StaticVector<std::byte>(size)};
    std::byte* out = decoded.bytes.data();
    int error = -1;
    switch(c.mode)
    {
      case Mode::Attributes:
        error = meshopt_decodeVertexBuffer(
            out, c.count, c.byteStride, input, c.byteLength);
        break;
      case Mode::Triangles:
        error = meshopt_decodeIndexBuffer(
            out, c.count, c.byteStride, input, c.byteLength);
        break;
      case Mode::Indices:
        error = meshopt_decodeIndexSequence(
            out, c.count, c.byteStride, input, c.byteLength);
        break;
    }
    if(error != 0)
      return false;

    switch(c.filter)
    {
      case Filter::None:
        break;
      case Filter::Octahedral:
        meshopt_decodeFilterOct(out, c.count, c.byteStride);
        break;
      case Filter::Quaternion:
        meshopt_decodeFilterQuat(out, c.count, c.byteStride);
        break;
      case Filter::Exponential:
        meshopt_decodeFilterExp(out, c.count, c.byteStride);
        break;
      case Filter::Color:
        meshopt_decodeFilterColor(out, c.count, c.byteStride);
        break;
    }

    if(c.mode == Mode::Attributes)
      view.byteStride = c.byteStride;
    view.bufferIndex = asset.buffers.size();
    view.byteOffset = 0;
    view.byteLength = size;
    view.meshoptCompression.reset();

    fastgltf::Buffer buffer;
    buffer.byteLength = size;
    buffer.data = std::move(decoded);
    asset.buffers.push_back(std::move(buffer));
  }
  return true;
}

}
