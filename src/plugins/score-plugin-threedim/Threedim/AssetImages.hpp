#pragma once
#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash.hpp>

#include <string>
#include <string_view>

namespace Threedim
{
//! What the decoded images are cached under: the bytes when they are in the
//! asset, else the path.
inline void hashTextureSource(ossia::texture_source& source)
{
  if(source.embedded_data && !source.embedded_data->empty())
    source.content_hash
        = ossia::hash_bytes(source.embedded_data->data(), source.embedded_data->size());
  else if(!source.file_path.empty())
    source.content_hash
        = ossia::hash_bytes(source.file_path.data(), source.file_path.size());
}

//! In the media type of the images of the formats with a V axis that goes up
//! them: setVUp was done on the textures that use them.
inline constexpr std::string_view v_up_parameter = ";v=up";

inline bool isVUp(const ossia::texture_source& source) noexcept
{
  return source.mime_type.find(v_up_parameter) != std::string::npos;
}

//! For the formats with a V axis that goes up the image: the texture
//! coordinates stay the ones of the file, and are turned where the image, of
//! which the first row is the top one, is read. Done twice, it undoes itself.
inline void setVUp(ossia::texture_ref& texture)
{
  auto& t = texture.uv_transform;
  t.offset[1] = 1.f - t.offset[1];
  t.scale[1] = -t.scale[1];
}
}
