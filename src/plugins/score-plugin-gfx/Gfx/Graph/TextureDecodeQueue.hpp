#pragma once
#include <ossia/dataflow/geometry_port.hpp>

#include <QImage>

#include <score_plugin_gfx_export.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>

namespace score::gfx
{
//! What a loader puts in its materials for a texture it has just described.
//! When that is a DDS image, the task pool starts to decode it: a scene has
//! hundreds of them, which the first frame would otherwise decode one after the
//! other on the render thread. The other formats are decoded there, as before.
//!
//! The decoded pixels are freed along with the source. With the ones that the
//! renderer took and still holds, they are limited to an eighth of the memory:
//! past that, an image waits for the renderer. One that nobody took in ten
//! seconds leaves its place to those of a new scene.
SCORE_PLUGIN_GFX_EXPORT
std::shared_ptr<const ossia::texture_source>
decodeTextureAhead(ossia::texture_source source);

//! Hands over the pixels of a source given to decodeTextureAhead, once. Waits
//! for them if they are being decoded, decodes them here if nothing started to.
//! Empty when the source is not one of those; a null image when it cannot be
//! decoded.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::optional<QImage> takeDecodedTexture(const ossia::texture_source& source);

//! The same image with its green channel inverted once decoded: a normal map
//! written for DirectX, of which the Y axis goes down, as OpenGL and glTF want
//! it. The pixels decoded ahead for `source`, if any, are freed.
SCORE_PLUGIN_GFX_EXPORT
std::shared_ptr<const ossia::texture_source>
invertGreen(const ossia::texture_source& source);

//! The pixels of a source, as RGBA8888. Null when it cannot be decoded.
SCORE_PLUGIN_GFX_TEST_EXPORT
QImage decodeTexture(const ossia::texture_source& source);

//! The bytes of the pixels that count against the limit.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::size_t decodedTextureBytes();

//! For the tests: another limit, and another time before a place is given away.
SCORE_PLUGIN_GFX_TEST_EXPORT
void setDecodedTextureLimit(std::size_t bytes, std::chrono::milliseconds unused);

//! For a source of which the pixels are already known.
void dropDecodedTexture(const ossia::texture_source& source);
}
