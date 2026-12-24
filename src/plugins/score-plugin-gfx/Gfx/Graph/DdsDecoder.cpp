#include <Gfx/Graph/DdsDecoder.hpp>

#include <QDebug>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define BCDEC_STATIC
#define BCDEC_BC4BC5_PRECISE
#define BCDEC_IMPLEMENTATION
#include <bcdec.h>
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace score::gfx
{
namespace
{
constexpr uint32_t fourcc(const char (&s)[5]) noexcept
{
  return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8
         | uint32_t(uint8_t(s[2])) << 16 | uint32_t(uint8_t(s[3])) << 24;
}

uint32_t readU32(const uint8_t* p) noexcept
{
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16
         | uint32_t(p[3]) << 24;
}

enum class DdsFormat : uint8_t
{
  Unknown,
  BC1,
  BC2,
  BC3,
  BC4,
  BC4S,
  BC5,
  BC5S,
  BC6U,
  BC6S,
  BC7,
  Masks
};

struct DdsMasks
{
  int bits{};
  uint32_t r{}, g{}, b{}, a{};
  bool two_channels{};
};

struct DdsLayout
{
  DdsFormat format{DdsFormat::Unknown};
  DdsMasks masks;
  std::size_t header{};
  uint32_t width{}, height{};
  // Of the header, for the uncompressed formats. 0 when it does not say.
  uint32_t pitch{};
  // Whether the header says that a BC1 image has transparent texels, or none.
  enum : uint8_t { Unsaid, Transparent, Opaque } alpha{Unsaid};
};

// Little-endian words, hence the red mask in the low byte for R8G8B8A8.
constexpr DdsMasks rgba8{32, 0xFFu, 0xFF00u, 0xFF0000u, 0xFF000000u};
constexpr DdsMasks bgra8{32, 0xFF0000u, 0xFF00u, 0xFFu, 0xFF000000u};
constexpr DdsMasks bgrx8{32, 0xFF0000u, 0xFF00u, 0xFFu, 0u};
constexpr DdsMasks r8{8, 0xFFu, 0xFFu, 0xFFu, 0u};
constexpr DdsMasks rg8{16, 0xFFu, 0xFF00u, 0u, 0u, true};

// The formats of the DX10 header (DXGI_FORMAT), typeless ones included.
bool setDxgiFormat(DdsLayout& l, uint32_t dxgi) noexcept
{
  const auto masks = [&](const DdsMasks& m) {
    l.format = DdsFormat::Masks;
    l.masks = m;
  };
  switch(dxgi)
  {
    case 27: case 28: case 29: masks(rgba8); break;
    case 48: case 49: masks(rg8); break;
    case 60: case 61: masks(r8); break;
    case 87: case 90: case 91: masks(bgra8); break;
    case 88: case 92: case 93: masks(bgrx8); break;
    case 70: case 71: case 72: l.format = DdsFormat::BC1; break;
    case 73: case 74: case 75: l.format = DdsFormat::BC2; break;
    case 76: case 77: case 78: l.format = DdsFormat::BC3; break;
    case 79: case 80: l.format = DdsFormat::BC4; break;
    case 81: l.format = DdsFormat::BC4S; break;
    case 82: case 83: l.format = DdsFormat::BC5; break;
    case 84: l.format = DdsFormat::BC5S; break;
    case 94: case 95: l.format = DdsFormat::BC6U; break;
    case 96: l.format = DdsFormat::BC6S; break;
    case 97: case 98: case 99: l.format = DdsFormat::BC7; break;
    default: return false;
  }
  return true;
}

bool setFourCC(DdsLayout& l, uint32_t code) noexcept
{
  switch(code)
  {
    case fourcc("DXT1"): l.format = DdsFormat::BC1; break;
    case fourcc("DXT2"):
    case fourcc("DXT3"): l.format = DdsFormat::BC2; break;
    case fourcc("DXT4"):
    case fourcc("DXT5"): l.format = DdsFormat::BC3; break;
    case fourcc("ATI1"):
    case fourcc("BC4U"): l.format = DdsFormat::BC4; break;
    case fourcc("BC4S"): l.format = DdsFormat::BC4S; break;
    case fourcc("ATI2"):
    case fourcc("BC5U"): l.format = DdsFormat::BC5; break;
    case fourcc("BC5S"): l.format = DdsFormat::BC5S; break;
    default: return false;
  }
  return true;
}

// Null when the header can be used, else what is wrong with it.
const char* readHeader(DdsLayout& l, const uint8_t* data, std::size_t size) noexcept
{
  static constexpr std::size_t header_size = 128;
  static constexpr uint32_t has_pitch = 0x8, has_fourcc = 0x4, has_alpha = 0x1,
                            has_alpha_only = 0x2, has_rgb = 0x40,
                            has_luminance = 0x20000, cubemap = 0x200,
                            volume = 0x200000;
  if(size < header_size || readU32(data + 4) != 124 || readU32(data + 76) != 32)
    return "not a DDS header";

  const uint32_t flags = readU32(data + 8);
  l.height = readU32(data + 12);
  l.width = readU32(data + 16);
  l.pitch = (flags & has_pitch) ? readU32(data + 20) : 0;
  l.header = header_size;
  const uint32_t pixel_flags = readU32(data + 80);
  const uint32_t code = readU32(data + 84);
  if(readU32(data + 112) & (cubemap | volume))
    return "cube maps and volumes are not read";

  // The largest that Direct3D has, below what QImage can address.
  if(l.width == 0 || l.height == 0 || l.width > 16384 || l.height > 16384)
    return "impossible size";

  if((pixel_flags & has_fourcc) && code == fourcc("DX10"))
  {
    if(size < header_size + 20)
      return "truncated header";
    l.header += 20;
    const uint32_t dimension = readU32(data + header_size + 4);
    const uint32_t misc = readU32(data + header_size + 8);
    if(dimension != 3 || (misc & 0x4))
      return "only 2D images are read";
    if(!setDxgiFormat(l, readU32(data + header_size)))
      return "unknown DXGI format";
    // DDS_ALPHA_MODE: straight, premultiplied, opaque; the others say nothing.
    const uint32_t mode = readU32(data + header_size + 16) & 7;
    l.alpha = mode == 3               ? DdsLayout::Opaque
              : mode == 1 || mode == 2 ? DdsLayout::Transparent
                                       : DdsLayout::Unsaid;
    return nullptr;
  }
  if((pixel_flags & has_fourcc) && (pixel_flags & has_alpha))
    l.alpha = DdsLayout::Transparent;
  if(pixel_flags & has_fourcc)
    return setFourCC(l, code) ? nullptr : "unknown FourCC";

  auto& m = l.masks;
  l.format = DdsFormat::Masks;
  m.bits = int(std::min(readU32(data + 88), 255u));
  if(m.bits != 8 && m.bits != 16 && m.bits != 24 && m.bits != 32)
    return "unknown pixel size";
  if(pixel_flags & has_rgb)
  {
    m.r = readU32(data + 92);
    m.g = readU32(data + 96);
    m.b = readU32(data + 100);
  }
  else if(pixel_flags & has_luminance)
    m.r = m.g = m.b = readU32(data + 92);
  else if(!(pixel_flags & has_alpha_only))
    return "unknown pixel format";
  if(pixel_flags & (has_alpha | has_alpha_only))
    m.a = readU32(data + 104);
  return nullptr;
}

std::size_t blockSize(DdsFormat f) noexcept
{
  return f == DdsFormat::BC1 || f == DdsFormat::BC4 || f == DdsFormat::BC4S ? 8 : 16;
}

uint8_t unorm8(float v) noexcept
{
  return uint8_t(std::clamp(v * 255.f + 0.5f, 0.f, 255.f));
}

// The third component of a unit vector of which two are stored.
uint8_t normalZ(float x, float y) noexcept
{
  return unorm8(0.5f + 0.5f * std::sqrt(std::max(0.f, 1.f - x * x - y * y)));
}

float srgbEncode(float v) noexcept
{
  // Written so that a NaN gives 0
  if(!(v > 0.f))
    return 0.f;
  if(v >= 1.f)
    return 1.f;
  return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
}

// The halves of a BC6H block. By its bits: a NaN does not exist for a compiler
// told to do fast maths.
float finiteHalf(uint16_t h) noexcept
{
  if((h & 0x8000) || (h & 0x7C00) == 0x7C00)
    return (h & 0x8000) || (h & 0x3FF) ? 0.f : 1.f;
  const int exponent = h >> 10;
  const int mantissa = h & 0x3FF;
  return exponent == 0 ? std::ldexp(float(mantissa), -24)
                       : std::ldexp(float(mantissa | 0x400), exponent - 25);
}

// A signed block as the unsigned one that decodes to the same values plus 128:
// its two end points are the first two bytes.
void toUnsignedBlock(uint8_t* block) noexcept
{
  block[0] ^= 0x80;
  block[1] ^= 0x80;
}

// What a stored value stands for in -1..1.
template <bool Signed>
float component(uint8_t v) noexcept
{
  if constexpr(Signed)
    return std::max(float(int(v) - 128) / 127.f, -1.f);
  else
    return float(v) / 255.f * 2.f - 1.f;
}

// Decodes one block to 4 x 4 RGBA8 texels.
void decodeBlock(DdsFormat format, const uint8_t* block, uint8_t (&out)[64]) noexcept
{
  const auto grey = [&](const uint8_t (&v)[16], auto convert) {
    for(int i = 0; i < 16; ++i)
    {
      out[4 * i] = out[4 * i + 1] = out[4 * i + 2] = convert(v[i]);
      out[4 * i + 3] = 255;
    }
  };
  const auto normal = [&]<bool Signed>(const uint8_t (&v)[32]) {
    for(int i = 0; i < 16; ++i)
    {
      const float x = component<Signed>(v[2 * i]), y = component<Signed>(v[2 * i + 1]);
      out[4 * i] = Signed ? unorm8(0.5f + 0.5f * x) : v[2 * i];
      out[4 * i + 1] = Signed ? unorm8(0.5f + 0.5f * y) : v[2 * i + 1];
      out[4 * i + 2] = normalZ(x, y);
      out[4 * i + 3] = 255;
    }
  };

  switch(format)
  {
    case DdsFormat::BC1:
      bcdec_bc1(block, out, 16);
      break;
    case DdsFormat::BC2:
      bcdec_bc2(block, out, 16);
      break;
    case DdsFormat::BC3:
      bcdec_bc3(block, out, 16);
      break;
    case DdsFormat::BC4: {
      uint8_t v[16];
      bcdec_bc4(block, v, 4, 0);
      grey(v, [](uint8_t x) { return x; });
      break;
    }
    case DdsFormat::BC4S: {
      uint8_t copy[8], v[16];
      std::memcpy(copy, block, 8);
      toUnsignedBlock(copy);
      bcdec_bc4(copy, v, 4, 0);
      grey(v, [](uint8_t x) { return unorm8(0.5f + 0.5f * component<true>(x)); });
      break;
    }
    case DdsFormat::BC5: {
      uint8_t v[32];
      bcdec_bc5(block, v, 8, 0);
      normal.template operator()<false>(v);
      break;
    }
    case DdsFormat::BC5S: {
      uint8_t copy[16], v[32];
      std::memcpy(copy, block, 16);
      toUnsignedBlock(copy);
      toUnsignedBlock(copy + 8);
      bcdec_bc5(copy, v, 8, 0);
      normal.template operator()<true>(v);
      break;
    }
    case DdsFormat::BC6U:
    case DdsFormat::BC6S: {
      uint16_t v[48];
      bcdec_bc6h_half(block, v, 12, format == DdsFormat::BC6S);
      for(int i = 0; i < 16; ++i)
      {
        for(int c = 0; c < 3; ++c)
          out[4 * i + c] = unorm8(srgbEncode(finiteHalf(v[3 * i + c])));
        out[4 * i + 3] = 255;
      }
      break;
    }
    case DdsFormat::BC7:
      bcdec_bc7(block, out, 16);
      break;
    case DdsFormat::Unknown:
    case DdsFormat::Masks:
      break;
  }
}

QImage decodeBlocks(const DdsLayout& l, const uint8_t* data, std::size_t size)
{
  const std::size_t bytes = blockSize(l.format);
  const std::size_t columns = (l.width + 3) / 4, rows = (l.height + 3) / 4;
  if(columns * rows * bytes > size)
    return {};

  QImage image{int(l.width), int(l.height), QImage::Format_RGBA8888};
  if(image.isNull())
    return {};
  uint8_t* const pixels = image.bits();
  const std::size_t stride = image.bytesPerLine();
  for(std::size_t by = 0; by < rows; ++by)
  {
    const std::size_t height = std::min<std::size_t>(4, l.height - 4 * by);
    for(std::size_t bx = 0; bx < columns; ++bx, data += bytes)
    {
      uint8_t texels[64];
      decodeBlock(l.format, data, texels);
      const std::size_t width = std::min<std::size_t>(4, l.width - 4 * bx);
      for(std::size_t y = 0; y < height; ++y)
        std::memcpy(
            pixels + (4 * by + y) * stride + 16 * bx, texels + 16 * y, 4 * width);
    }
  }
  return image;
}

// One channel of a masked format, brought to 8 bits.
struct MaskedChannel
{
  uint32_t mask, shift, max;
  uint8_t missing;

  MaskedChannel(uint32_t m, uint8_t if_missing) noexcept
      : mask{m}
      , shift{m ? uint32_t(std::countr_zero(m)) : 0}
      , max{m >> shift}
      , missing{if_missing}
  {
  }

  uint8_t operator()(uint32_t pixel) const noexcept
  {
    if(mask == 0)
      return missing;
    const uint32_t v = (pixel & mask) >> shift;
    return max == 255 ? uint8_t(std::min(v, 255u))
                      : uint8_t((uint64_t(v) * 255 + max / 2) / max);
  }
};

QImage decodeMasks(const DdsLayout& l, const uint8_t* data, std::size_t size)
{
  const std::size_t bytes = l.masks.bits / 8;
  const std::size_t row = l.width * bytes;
  // Some writers pad their rows, and say so.
  std::size_t pitch = row;
  if(l.pitch > row && l.pitch - row < 256
     && std::size_t(l.pitch) * (l.height - 1) + row <= size)
    pitch = l.pitch;
  if(pitch * (l.height - 1) + row > size)
    return {};

  QImage image{int(l.width), int(l.height), QImage::Format_RGBA8888};
  if(image.isNull())
    return {};

  const MaskedChannel r{l.masks.r, 0}, g{l.masks.g, 0}, b{l.masks.b, 0},
      a{l.masks.a, 255};
  for(uint32_t y = 0; y < l.height; ++y)
  {
    const uint8_t* src = data + y * pitch;
    uint8_t* dst = image.scanLine(int(y));
    for(uint32_t x = 0; x < l.width; ++x, src += bytes, dst += 4)
    {
      uint32_t pixel = 0;
      for(std::size_t i = 0; i < bytes; ++i)
        pixel |= uint32_t(src[i]) << (8 * i);
      dst[0] = r(pixel);
      dst[1] = g(pixel);
      dst[2] = l.masks.two_channels
                   ? normalZ(component<false>(dst[0]), component<false>(dst[1]))
                   : b(pixel);
      dst[3] = a(pixel);
    }
  }
  return image;
}
}

bool isDds(const uint8_t* data, std::size_t size) noexcept
{
  return size >= 4 && std::memcmp(data, "DDS ", 4) == 0;
}

QImage decodeDds(const uint8_t* data, std::size_t size)
{
  if(!isDds(data, size))
    return {};
  DdsLayout layout;
  const char* error = readHeader(layout, data, size);
  QImage image;
  if(!error)
  {
    data += layout.header;
    size -= layout.header;
    image = layout.format == DdsFormat::Masks ? decodeMasks(layout, data, size)
                                              : decodeBlocks(layout, data, size);
    if(image.isNull())
      error = "fewer bytes than its size needs";
  }
  if(error)
    qWarning() << "DDS image refused:" << error;
  return image;
}

bool alphaCutsOut(const QImage& image) noexcept
{
  int least = 255, most = 0;
  for(int y = 0; y < image.height(); ++y)
  {
    const uchar* line = image.constScanLine(y);
    for(int x = 0; x < image.width(); ++x)
    {
      const int a = line[4 * x + 3];
      least = std::min(least, a);
      most = std::max(most, a);
    }
    if(least < 250 && most >= 128)
      return true;
  }
  return false;
}

// Whether the transparent texels of a BC1 image are holes. Encoders use the
// same texels as a fourth colour, black, in images that are opaque, and few
// headers tell the two apart. Those of a hole fill whole blocks, but for its
// edges; the black ones are scattered.
static bool bc1HasHoles(const DdsLayout& l, const uint8_t* data, std::size_t size)
{
  const std::size_t blocks
      = std::size_t((l.width + 3) / 4) * std::size_t((l.height + 3) / 4);
  if(blocks * 8 > size)
    return false;
  std::size_t some = 0, whole = 0;
  for(std::size_t i = 0; i < blocks; ++i, data += 8)
  {
    // Three colours, the fourth index transparent, when the first is not larger
    const uint32_t colours = readU32(data), indices = readU32(data + 4);
    if((colours & 0xFFFF) > (colours >> 16))
      continue;
    some += (indices & (indices >> 1) & 0x55555555u) != 0;
    whole += indices == 0xFFFFFFFFu;
  }
  return whole * 10 > some;
}

bool ddsIsCutOut(const uint8_t* data, std::size_t size)
{
  DdsLayout layout;
  if(!isDds(data, size) || readHeader(layout, data, size))
    return false;
  const bool masks = layout.format == DdsFormat::Masks;
  if(masks ? layout.masks.a == 0
           : layout.format != DdsFormat::BC1 && layout.format != DdsFormat::BC2
                 && layout.format != DdsFormat::BC3 && layout.format != DdsFormat::BC7)
    return false;
  const bool bc1 = layout.format == DdsFormat::BC1;
  if(bc1 && layout.alpha == DdsLayout::Opaque)
    return false;

  // Some writers do not set the flag that goes with the count.
  const uint32_t levels = readU32(data + 28);
  data += layout.header;
  size -= layout.header;
  const auto decode = [&](const DdsLayout& l, std::size_t offset) {
    if(bc1 && layout.alpha == DdsLayout::Unsaid
       && !bc1HasHoles(l, data + offset, size - offset))
      return QImage{};
    return masks ? decodeMasks(l, data + offset, size - offset)
                 : decodeBlocks(l, data + offset, size - offset);
  };

  DdsLayout small = layout;
  std::size_t offset = 0;
  for(uint32_t level = 1; level < levels && std::max(small.width, small.height) > 512;
      ++level)
  {
    offset += masks ? std::size_t(small.width) * small.height * (layout.masks.bits / 8)
                    : std::size_t((small.width + 3) / 4) * ((small.height + 3) / 4)
                          * blockSize(layout.format);
    small.width = std::max(small.width / 2, 1u);
    small.height = std::max(small.height / 2, 1u);
    small.pitch = 0;
  }
  // The largest level too when the small one has no holes: thin ones are not
  // whole blocks any more in it.
  QImage image;
  if(offset < size)
    image = decode(small, offset);
  if(image.isNull() && offset > 0)
    image = decode(layout, 0);
  return alphaCutsOut(image);
}
}
