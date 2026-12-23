#pragma once
#include <QImage>

#include <score_plugin_gfx_export.h>

#include <cstddef>
#include <cstdint>

namespace score::gfx
{
//! Whether these bytes start as a DDS file does.
SCORE_PLUGIN_GFX_EXPORT
bool isDds(const uint8_t* data, std::size_t size) noexcept;

//! The first and largest image of a DDS file as Format_RGBA8888, top row
//! first; null for a file that is damaged, or of a kind that is not read (cube
//! maps, volumes, formats other than those below).
//!
//! BC1 to BC7, the 8-bit formats with one to four channels, and any format of
//! up to 32 bits described by masks, with or without the DX10 header. The
//! bytes are given as they are stored: whether they are sRGB is for the caller
//! to say, as for any other image. The smaller mip levels are not read: the
//! renderer makes its own.
//!
//! - One channel (BC4, R8) is spread over the three colours.
//! - Two channels (BC5, R8G8) are the x and y of a normal map: z is rebuilt.
//! - BC6H is clamped to 0..1 and encoded as sRGB.
//! - The signed formats are moved to 0..255 as an 8-bit normal map is.
QImage decodeDds(const uint8_t* data, std::size_t size);

//! Whether the alpha of a DDS file cuts it out: see imageIsCutOut. Read in a
//! mip level of at most 512 texels when the file has one.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool ddsIsCutOut(const uint8_t* data, std::size_t size);

//! Whether an alpha test at one half would keep a part of a Format_RGBA8888
//! image and drop another, up to the rounding of compressed blocks.
bool alphaCutsOut(const QImage& image) noexcept;
}
