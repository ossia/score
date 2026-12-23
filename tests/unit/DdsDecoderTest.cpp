// DDS images through the entry points the renderer uses. Every block is
// written by hand from the format's description (Microsoft's "Texture Block
// Compression in Direct3D 11"), so the expected texels are closed forms and not
// what another decoder says.

#include <Gfx/Graph/DdsDecoder.hpp>
#include <Gfx/Graph/TextureDecodeQueue.hpp>
#include <Gfx/Graph/TextureLoader.hpp>

#include <QByteArray>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct Header
{
  uint32_t width{4}, height{4};
  uint32_t flags{0x1007}, pitch{0}, mips{0};
  uint32_t pixel_flags{0x4};
  std::string code;
  uint32_t bits{0}, r{0}, g{0}, b{0}, a{0};
  uint32_t caps2{0};
  // DX10 header
  uint32_t dxgi{0}, dimension{3}, misc{0}, alpha_mode{0};
};

void put32(QByteArray& out, uint32_t v)
{
  for(int i = 0; i < 4; ++i)
    out.append(char(v >> (8 * i)));
}

QByteArray dds(const Header& h, const QByteArray& data)
{
  QByteArray out{"DDS "};
  for(uint32_t v : {124u, h.flags, h.height, h.width, h.pitch, 0u, h.mips})
    put32(out, v);
  for(int i = 0; i < 11; ++i)
    put32(out, 0);
  put32(out, 32);
  put32(out, h.pixel_flags);
  const std::string code = h.dxgi ? "DX10" : h.code;
  out.append(code.empty() ? QByteArray(4, '\0') : QByteArray::fromStdString(code));
  for(uint32_t v : {h.bits, h.r, h.g, h.b, h.a, 0x1000u, h.caps2, 0u, 0u, 0u})
    put32(out, v);
  if(h.dxgi)
    for(uint32_t v : {h.dxgi, h.dimension, h.misc, 1u, h.alpha_mode})
      put32(out, v);
  return out + data;
}

Header fourcc(std::string code, uint32_t w = 4, uint32_t h = 4)
{
  Header d;
  d.code = std::move(code);
  d.width = w;
  d.height = h;
  return d;
}

Header dxgi(uint32_t format, uint32_t w = 4, uint32_t h = 4)
{
  Header d;
  d.dxgi = format;
  d.width = w;
  d.height = h;
  return d;
}

QByteArray bytes(std::initializer_list<int> v)
{
  QByteArray out;
  for(int i : v)
    out.append(char(i));
  return out;
}

QImage decode(const QByteArray& file)
{
  const auto decoded = score::gfx::decodeImageFromMemory(file, "image/vnd-ms.dds");
  if(!decoded)
    return {};
  CHECK(decoded->image.format() == QImage::Format_RGBA8888);
  return decoded->image;
}

using Rgba = std::array<int, 4>;
Rgba texel(const QImage& img, int x, int y)
{
  REQUIRE(img.valid(x, y));
  const uchar* p = img.constScanLine(y) + 4 * x;
  return {p[0], p[1], p[2], p[3]};
}

bool near(const Rgba& a, const Rgba& b, int tolerance)
{
  for(int i = 0; i < 4; ++i)
    if(std::abs(a[i] - b[i]) > tolerance)
      return false;
  return true;
}

// Red and blue end points, one row for each index: red, blue, two thirds red,
// two thirds blue.
const QByteArray bc1_rows = bytes({0x00, 0xF8, 0x1F, 0x00, 0x00, 0x55, 0xAA, 0xFF});

void checkRows(const QImage& img)
{
  REQUIRE(img.size() == QSize(4, 4));
  for(int x = 0; x < 4; ++x)
  {
    CHECK(near(texel(img, x, 0), {255, 0, 0, 255}, 0));
    CHECK(near(texel(img, x, 1), {0, 0, 255, 255}, 0));
    CHECK(near(texel(img, x, 2), {170, 0, 85, 255}, 1));
    CHECK(near(texel(img, x, 3), {85, 0, 170, 255}, 1));
  }
}

// An interpolated 8-bit channel (BC3 alpha, BC4, one half of BC5): `a` above
// `b`, the texels of the first row take the indices 0, 1, 2 and 7, the others 0.
QByteArray channelBlock(int a, int b)
{
  const uint64_t indices = 0ull | 1ull << 3 | 2ull << 6 | 7ull << 9;
  QByteArray out = bytes({a, b});
  for(int i = 0; i < 6; ++i)
    out.append(char(indices >> (8 * i)));
  return out;
}

struct BitWriter
{
  QByteArray block = QByteArray(16, '\0');
  int position = 0;
  void operator()(uint32_t value, int count)
  {
    for(int i = 0; i < count; ++i, ++position)
      if(value >> i & 1)
        block[position / 8] = char(block[position / 8] | (1 << (position % 8)));
  }
};
}

TEST_CASE("DDS: BC1, legacy and DX10 headers, linear and sRGB", "[gfx][dds]")
{
  checkRows(decode(dds(fourcc("DXT1"), bc1_rows)));
  // The bytes are the same whether they are sRGB or not: the renderer decides
  // from the material channel.
  checkRows(decode(dds(dxgi(71), bc1_rows)));
  checkRows(decode(dds(dxgi(72), bc1_rows)));

  // First end point below the second one: the fourth index is transparent.
  const auto punched = decode(
      dds(fourcc("DXT1"), bytes({0x1F, 0x00, 0x00, 0xF8, 0x00, 0x55, 0xAA, 0xFF})));
  CHECK(texel(punched, 0, 0) == Rgba{0, 0, 255, 255});
  CHECK(near(texel(punched, 0, 2), {128, 0, 128, 255}, 1));
  CHECK(texel(punched, 0, 3) == Rgba{0, 0, 0, 0});
}

TEST_CASE("DDS: rows, columns and sizes that are not multiples of four", "[gfx][dds]")
{
  const auto solid = [](int rgb565) {
    return bytes({rgb565 & 0xFF, rgb565 >> 8, rgb565 & 0xFF, rgb565 >> 8, 0, 0, 0, 0});
  };
  // Red and green above blue and white
  const QByteArray data
      = solid(0xF800) + solid(0x07E0) + solid(0x001F) + solid(0xFFFF);
  for(const QSize size : {QSize(8, 8), QSize(5, 7), QSize(6, 5)})
  {
    CAPTURE(size.width(), size.height());
    const auto img = decode(dds(fourcc("DXT1", size.width(), size.height()), data));
    REQUIRE(img.size() == size);
    CHECK(texel(img, 0, 0) == Rgba{255, 0, 0, 255});
    CHECK(texel(img, 3, 3) == Rgba{255, 0, 0, 255});
    CHECK(texel(img, 4, 0) == Rgba{0, 255, 0, 255});
    CHECK(texel(img, 0, 4) == Rgba{0, 0, 255, 255});
    CHECK(texel(img, size.width() - 1, size.height() - 1) == Rgba{255, 255, 255, 255});
  }
  // As small as the last mip levels
  const auto one = decode(dds(fourcc("DXT1", 1, 1), solid(0x07E0)));
  REQUIRE(one.size() == QSize(1, 1));
  CHECK(texel(one, 0, 0) == Rgba{0, 255, 0, 255});
}

TEST_CASE("DDS: the largest mip level is the one read", "[gfx][dds]")
{
  auto h = fourcc("DXT1");
  h.flags |= 0x20000;
  h.mips = 3;
  const QByteArray other(16, '\x5A');
  checkRows(decode(dds(h, bc1_rows + other)));
  // Without the smaller ones, which are not needed.
  checkRows(decode(dds(h, bc1_rows)));
}

TEST_CASE("DDS: the alpha of BC2 and BC3", "[gfx][dds]")
{
  // 4 bits a texel: 0, 5, 10, 15 along each row
  const auto bc2 = decode(
      dds(fourcc("DXT3"), bytes({0x50, 0xFA, 0x50, 0xFA, 0x50, 0xFA, 0x50, 0xFA})
                              + bc1_rows));
  CHECK(texel(bc2, 0, 0) == Rgba{255, 0, 0, 0});
  CHECK(texel(bc2, 1, 0) == Rgba{255, 0, 0, 85});
  CHECK(texel(bc2, 2, 1) == Rgba{0, 0, 255, 170});
  CHECK(texel(bc2, 3, 1) == Rgba{0, 0, 255, 255});

  for(const auto& h : {fourcc("DXT5"), dxgi(77), dxgi(78)})
  {
    const auto bc3 = decode(dds(h, channelBlock(210, 0) + bc1_rows));
    CHECK(texel(bc3, 0, 0) == Rgba{255, 0, 0, 210});
    CHECK(texel(bc3, 1, 0) == Rgba{255, 0, 0, 0});
    CHECK(near(texel(bc3, 2, 0), {255, 0, 0, 180}, 1)); // 6/7
    CHECK(near(texel(bc3, 3, 0), {255, 0, 0, 30}, 1));  // 1/7
    CHECK(texel(bc3, 3, 1) == Rgba{0, 0, 255, 210});
  }
}

TEST_CASE("DDS: one channel is grey", "[gfx][dds]")
{
  for(const auto& h : {fourcc("ATI1"), fourcc("BC4U"), dxgi(80)})
  {
    const auto img = decode(dds(h, channelBlock(210, 70)));
    CHECK(texel(img, 0, 0) == Rgba{210, 210, 210, 255});
    CHECK(texel(img, 1, 0) == Rgba{70, 70, 70, 255});
    CHECK(near(texel(img, 2, 0), {190, 190, 190, 255}, 1));
  }
  // Signed: 127 is 1, -127 is -1, and -128 too.
  const auto img = decode(dds(fourcc("BC4S"), channelBlock(127, 0x80)));
  CHECK(texel(img, 0, 0) == Rgba{255, 255, 255, 255});
  CHECK(texel(img, 1, 0) == Rgba{0, 0, 0, 255});
  CHECK(near(texel(img, 2, 0), {219, 219, 219, 255}, 1));
}

TEST_CASE("DDS: the third component of a two-channel normal map", "[gfx][dds]")
{
  // x = 0.6, y = -0.8 is on the edge: z = 0. x = 0.6, y = 0: z = 0.8.
  const int plus = 204, minus = 26, zero = 128; // 0.6, -0.8, 0
  const auto blocks = channelBlock(plus, zero - 1) + channelBlock(zero, minus);
  for(const auto& h : {fourcc("ATI2"), fourcc("BC5U"), dxgi(83)})
  {
    const auto img = decode(dds(h, blocks));
    CHECK(near(texel(img, 0, 0), {plus, zero, 230, 255}, 1));
    CHECK(near(texel(img, 1, 0), {zero - 1, minus, 204, 255}, 1));
  }
  // The same normals, signed
  const auto img
      = decode(dds(fourcc("BC5S"), channelBlock(76, 0) + channelBlock(0, 256 - 102)));
  CHECK(near(texel(img, 0, 0), {plus, zero, 230, 255}, 1));
  CHECK(near(texel(img, 1, 0), {zero, minus, 204, 255}, 1));

  // Longer than one: flat against the surface, not a NaN.
  const auto over = decode(dds(dxgi(83), channelBlock(255, 0) + channelBlock(255, 0)));
  CHECK(near(texel(over, 0, 0), {255, 255, 128, 255}, 1));
  // A normal that points out of the surface.
  const auto flat = decode(dds(dxgi(83), channelBlock(128, 0) + channelBlock(128, 0)));
  CHECK(near(texel(flat, 0, 0), {128, 128, 255, 255}, 0));

  // Uncompressed, two bytes a texel
  auto rg = dxgi(49, 1, 1);
  CHECK(near(
      texel(decode(dds(rg, bytes({plus, zero}))), 0, 0), {plus, zero, 230, 255}, 1));
}

TEST_CASE("DDS: BC7", "[gfx][dds]")
{
  // Mode 6: one pair of RGBA end points of 7 bits and a shared low bit, and
  // 4-bit indices of which the first has 3.
  BitWriter w;
  w(1 << 6, 7);
  for(auto [e0, e1] : {std::pair{127, 0}, {32, 32}, {0, 127}, {127, 64}})
  {
    w(e0, 7);
    w(e1, 7);
  }
  w(1, 1);
  w(0, 1);
  w(0, 3);
  for(int i = 1; i < 16; ++i)
    w(i, 4);
  REQUIRE(w.position == 128);
  for(const uint32_t format : {98u, 99u})
  {
    const auto img = decode(dds(dxgi(format), w.block));
    CHECK(texel(img, 0, 0) == Rgba{255, 65, 1, 255});
    CHECK(texel(img, 3, 3) == Rgba{0, 64, 254, 128});
    // Index 1, weight 4 of 64
    CHECK(near(texel(img, 1, 0), {239, 65, 17, 247}, 1));
  }
}

TEST_CASE("DDS: BC6H is clamped and encoded as sRGB", "[gfx][dds]")
{
  // Mode 11: two end points of 10 bits, and 4-bit indices of which the first
  // has 3. 462 is one half, 1023 the largest half-float.
  BitWriter w;
  w(3, 5);
  for(int v : {462, 0, 1023})
    w(v, 10);
  for(int v : {0, 0, 0})
    w(v, 10);
  w(0, 3);
  for(int i = 1; i < 16; ++i)
    w(15, 4);
  REQUIRE(w.position == 128);
  const auto img = decode(dds(dxgi(95), w.block));
  CHECK(near(texel(img, 0, 0), {188, 0, 255, 255}, 1));
  CHECK(texel(img, 1, 0) == Rgba{0, 0, 0, 255});
}

TEST_CASE("DDS: uncompressed formats", "[gfx][dds]")
{
  const QByteArray data = bytes({10, 20, 30, 40, 50, 60, 70, 80});
  for(const uint32_t format : {28u, 29u})
  {
    const auto rgba = decode(dds(dxgi(format, 2, 1), data));
    REQUIRE(rgba.size() == QSize(2, 1));
    CHECK(texel(rgba, 0, 0) == Rgba{10, 20, 30, 40});
    CHECK(texel(rgba, 1, 0) == Rgba{50, 60, 70, 80});
  }
  CHECK(texel(decode(dds(dxgi(87, 2, 1), data)), 1, 0) == Rgba{70, 60, 50, 80});
  CHECK(texel(decode(dds(dxgi(88, 2, 1), data)), 1, 0) == Rgba{70, 60, 50, 255});
  CHECK(texel(decode(dds(dxgi(61, 2, 1), data)), 1, 0) == Rgba{20, 20, 20, 255});

  // By their masks: 24 bits with padded rows, 5-6-5, 4-4-4-4, luminance.
  Header bgr;
  bgr.pixel_flags = 0x40;
  bgr.bits = 24;
  bgr.r = 0xFF0000;
  bgr.g = 0xFF00;
  bgr.b = 0xFF;
  bgr.width = 1;
  bgr.height = 2;
  bgr.flags |= 0x8;
  bgr.pitch = 4;
  const auto padded = decode(dds(bgr, data));
  CHECK(texel(padded, 0, 0) == Rgba{30, 20, 10, 255});
  CHECK(texel(padded, 0, 1) == Rgba{70, 60, 50, 255});
  bgr.pitch = 3;
  CHECK(texel(decode(dds(bgr, data)), 0, 1) == Rgba{60, 50, 40, 255});

  Header rgb565;
  rgb565.pixel_flags = 0x40;
  rgb565.bits = 16;
  rgb565.r = 0xF800;
  rgb565.g = 0x07E0;
  rgb565.b = 0x001F;
  rgb565.width = rgb565.height = 1;
  CHECK(texel(decode(dds(rgb565, bytes({0x1F, 0xFC}))), 0, 0) == Rgba{255, 130, 255, 255});

  Header argb4 = rgb565;
  argb4.pixel_flags = 0x41;
  argb4.a = 0xF000;
  argb4.r = 0x0F00;
  argb4.g = 0x00F0;
  argb4.b = 0x000F;
  CHECK(texel(decode(dds(argb4, bytes({0x5A, 0x0F}))), 0, 0) == Rgba{255, 85, 170, 0});

  Header luminance = rgb565;
  luminance.pixel_flags = 0x20001;
  luminance.r = 0xFF;
  luminance.a = 0xFF00;
  CHECK(texel(decode(dds(luminance, bytes({77, 88}))), 0, 0) == Rgba{77, 77, 77, 88});
}

TEST_CASE("DDS: a file that lies is refused", "[gfx][dds][malformed]")
{
  const QByteArray good = dds(fourcc("DXT1", 8, 8), bc1_rows.repeated(4));
  REQUIRE(!decode(good).isNull());

  // Cut short, at every length
  int read = 0;
  for(qsizetype n = 0; n < good.size(); ++n)
    read += !decode(good.first(n)).isNull();
  CHECK(read == 0);
  const QByteArray dx10 = dds(dxgi(71), bc1_rows);
  for(qsizetype n = 0; n < dx10.size(); ++n)
    read += !decode(dx10.first(n)).isNull();
  CHECK(read == 0);

  const auto refused = [](Header h, qsizetype size = 4096) {
    return decode(dds(h, QByteArray(size, '\0'))).isNull();
  };
  // More blocks than there are
  CHECK(refused(fourcc("DXT1", 128, 128)));
  CHECK(refused(fourcc("DXT5", 65, 64)));
  CHECK(!refused(fourcc("DXT5", 64, 64)));
  CHECK(refused(fourcc("DXT1", 16384, 16384)));
  // Sizes that wrap around
  CHECK(refused(fourcc("DXT1", 0, 4)));
  CHECK(refused(fourcc("DXT1", 4, 0)));
  CHECK(refused(fourcc("DXT1", 0xFFFFFFFF, 0xFFFFFFFF)));
  CHECK(refused(fourcc("DXT1", 0x80000000, 2)));
  CHECK(refused(dxgi(28, 0x40000001, 1)));
  // What is not an image of these
  CHECK(refused(fourcc("WHAT")));
  CHECK(refused(dxgi(2)));
  CHECK(refused(dxgi(0xFFFFFFFF)));
  auto cube = fourcc("DXT1");
  cube.caps2 = 0xFE00;
  CHECK(refused(cube));
  auto volume = dxgi(71);
  volume.dimension = 4;
  CHECK(refused(volume));

  Header masks;
  masks.pixel_flags = 0x40;
  masks.bits = 24;
  masks.r = 0xFFFFFFFF;
  masks.width = masks.height = 4;
  for(const uint32_t bits : {0u, 1u, 12u, 64u, 0xFFFFFFF8u})
  {
    auto h = masks;
    h.bits = bits;
    CHECK(refused(h));
  }
  // A pitch that leads out of the file is not followed.
  masks.flags |= 0x8;
  masks.pitch = 200;
  CHECK(!refused(masks, 4 * 4 * 3));
  CHECK(refused(masks, 4 * 4 * 3 - 1));
}

TEST_CASE("DDS: damaged blocks do not crash", "[gfx][dds][malformed]")
{
  uint32_t state = 99;
  for(int round = 0; round < 300; ++round)
  {
    QByteArray data(16 * 16, '\0');
    for(auto& c : data)
      c = char((state = state * 1664525u + 1013904223u) >> 16);
    for(uint32_t format : {71, 74, 77, 80, 81, 83, 84, 95, 96, 98})
      CHECK(!decode(dds(dxgi(format, 16, 16), data)).isNull());
  }
}

TEST_CASE("DDS: the textures of a scene are decoded ahead", "[gfx][dds]")
{
  using namespace score::gfx;
  const QByteArray file = dds(fourcc("DXT1"), bc1_rows);
  const auto embedded = [](const QByteArray& b) {
    ossia::texture_source s;
    s.embedded_data = std::make_shared<std::vector<uint8_t>>(b.begin(), b.end());
    s.mime_type = "image/vnd-ms.dds";
    s.content_hash = 1;
    return s;
  };

  QTemporaryDir dir;
  const QString path = dir.filePath("a.DDS");
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(file);
  }
  ossia::texture_source from_path;
  from_path.file_path = path.toStdString();

  // Many more than there are workers, taken in both orders: some are done, some
  // are being decoded, some are waiting.
  for(const bool backwards : {false, true})
  {
    std::vector<std::shared_ptr<const ossia::texture_source>> sources;
    for(int i = 0; i < 200; ++i)
      sources.push_back(decodeTextureAhead(i % 2 ? embedded(file) : from_path));
    for(int i = 0; i < 200; i += 3)
      sources[i].reset(); // Dropped with its scene
    for(int k = 0; k < 200; ++k)
    {
      const auto& s = sources[backwards ? 199 - k : k];
      if(!s)
        continue;
      auto image = takeDecodedTexture(*s);
      REQUIRE(image);
      checkRows(*image);
      CHECK(!takeDecodedTexture(*s)); // Once
    }
  }

  // Not readable: said once, and not tried again.
  from_path.file_path = dir.filePath("missing.dds").toStdString();
  for(const auto& s :
      {decodeTextureAhead(embedded(file.first(130))), decodeTextureAhead(from_path)})
  {
    auto image = takeDecodedTexture(*s);
    REQUIRE(image);
    CHECK(image->isNull());
  }

  // The other formats are the renderer's.
  from_path.file_path = "a.png";
  CHECK(!takeDecodedTexture(*decodeTextureAhead(from_path)));
}

TEST_CASE("DDS: which alpha cuts an image out", "[gfx][dds]")
{
  using score::gfx::ddsIsCutOut;
  const auto cutOut = [](const QByteArray& b) {
    return ddsIsCutOut(reinterpret_cast<const uint8_t*>(b.constData()), b.size());
  };
  // Both ends the same: one value everywhere
  const auto uniform
      = [](int a) -> QByteArray { return bytes({a, a, 0, 0, 0, 0, 0, 0}) + bc1_rows; };
  const QByteArray leaf = channelBlock(255, 0) + bc1_rows;
  CHECK(cutOut(dds(fourcc("DXT5"), leaf)));
  CHECK(!cutOut(dds(fourcc("DXT5"), uniform(255))));
  CHECK(!cutOut(dds(fourcc("DXT5"), uniform(0))));
  CHECK(!cutOut(dds(fourcc("DXT5"), uniform(90))));
  CHECK(!cutOut(dds(fourcc("DXT1"), bc1_rows)));
  CHECK(!cutOut(dds(fourcc("DXT5"), leaf.first(8))));
  CHECK(!cutOut(QByteArray("DDS ")));

  // In a mip level when the image is large, else in the image
  Header h = dxgi(77, 1024, 1024);
  const qsizetype blocks = 256 * 256;
  h.mips = 11;
  CHECK(!cutOut(dds(h, uniform(255).repeated(blocks) + uniform(255).repeated(blocks))));
  CHECK(cutOut(dds(h, uniform(255).repeated(blocks) + leaf.repeated(blocks))));
  CHECK(cutOut(dds(h, leaf.repeated(blocks))));
}

TEST_CASE("DDS: the holes of BC1, and its black", "[gfx][dds]")
{
  const auto cutOut = [](Header h, const QByteArray& b) {
    const auto file = dds(h, b);
    return score::gfx::ddsIsCutOut(
        reinterpret_cast<const uint8_t*>(file.constData()), file.size());
  };
  // Red and blue in the order of three colours: the fourth index is transparent.
  const auto three = [](std::initializer_list<int> rows) -> QByteArray {
    return bytes({0x1F, 0x00, 0x00, 0xF8}) + bytes(rows);
  };
  const QByteArray full = three({0x00, 0x55, 0xAA, 0x00});
  const QByteArray edge = three({0x00, 0x55, 0xFF, 0xFF});
  const QByteArray hole = three({0xFF, 0xFF, 0xFF, 0xFF});
  // Some texels of a picture that are nearly black
  const QByteArray black = three({0x03, 0x55, 0xC0, 0x0F});

  const auto h = fourcc("DXT1", 64, 64);
  const QByteArray leaf = hole.repeated(100) + edge.repeated(56) + full.repeated(100);
  const QByteArray dark = black.repeated(200) + full.repeated(56);
  CHECK(cutOut(h, leaf));
  CHECK(!cutOut(h, dark));
  CHECK(!cutOut(h, full.repeated(256)));
  CHECK(!cutOut(h, bc1_rows.repeated(256)));
  // The same indices are a colour when there are four.
  const QByteArray four = bc1_rows.first(4) + hole.last(4);
  CHECK(!cutOut(h, four.repeated(256)));
  // Nothing left to see is no cut-out.
  CHECK(!cutOut(h, hole.repeated(256)));
  CHECK(!cutOut(h, leaf.first(800)));

  // A header that says that there is alpha, or none, is believed.
  auto said = h;
  said.pixel_flags |= 0x1;
  CHECK(cutOut(said, dark));
  CHECK(!cutOut(said, full.repeated(256)));
  auto modes = dxgi(71, 64, 64);
  CHECK(cutOut(modes, leaf));
  CHECK(!cutOut(modes, dark));
  modes.alpha_mode = 1;
  CHECK(cutOut(modes, dark));
  modes.alpha_mode = 3;
  CHECK(!cutOut(modes, leaf));

  // Holes that are whole blocks in the large image only
  auto large = fourcc("DXT1", 1024, 1024);
  large.mips = 11;
  CHECK(cutOut(large, leaf.repeated(256) + edge.repeated(128 * 128)));
  CHECK(!cutOut(large, dark.repeated(256) + dark.repeated(64)));
}

TEST_CASE("DDS: the limit of what is decoded ahead", "[gfx][dds]")
{
  using namespace score::gfx;
  using namespace std::chrono_literals;
  const QByteArray file
      = dds(dxgi(71, 256, 256), bc1_rows.repeated(64 * 64));
  static constexpr std::size_t one = 256 * 256 * 4;
  const auto make = [&] {
    ossia::texture_source s;
    s.embedded_data
        = std::make_shared<std::vector<uint8_t>>(file.begin(), file.end());
    return decodeTextureAhead(std::move(s));
  };
  const auto settle = [] {
    std::size_t last = 1;
    for(int same = 0, i = 0; same < 20 && i < 1000; ++i)
    {
      const auto now = decodedTextureBytes();
      same = now == last ? same + 1 : 0;
      last = now;
      std::this_thread::sleep_for(5ms);
    }
    return last;
  };
  struct Restore
  {
    ~Restore() { setDecodedTextureLimit(std::size_t(1) << 30, 10s); }
  } restore;
  REQUIRE(settle() == 0);

  // At most one more for each of the workers
  setDecodedTextureLimit(8 * one, 1h);
  std::vector<std::shared_ptr<const ossia::texture_source>> scene;
  for(int i = 0; i < 40; ++i)
    scene.push_back(make());
  const auto held = settle();
  CHECK(held >= 8 * one);
  CHECK(held <= 12 * one);

  // Taken, and still in the hands of the renderer
  std::vector<QImage> renderer;
  for(int i = 0; i < 12; ++i)
    renderer.push_back(*takeDecodedTexture(*scene[i]));
  CHECK(settle() >= 12 * one);
  for(const auto& image : renderer)
    checkRows(image.copy(0, 0, 4, 4));
  auto copy = renderer;
  renderer.clear();
  CHECK(settle() >= 12 * one);
  copy.clear();
  CHECK(settle() <= 12 * one);

  // Another scene, while nobody takes the images of the first one
  setDecodedTextureLimit(8 * one, 0ms);
  auto other = make();
  CHECK(settle() <= 12 * one);
  for(std::size_t i = 12; i < scene.size(); ++i)
    checkRows(takeDecodedTexture(*scene[i])->copy(0, 0, 4, 4));
  checkRows(takeDecodedTexture(*other)->copy(0, 0, 4, 4));

  scene.clear();
  other.reset();
  CHECK(settle() == 0);
}
