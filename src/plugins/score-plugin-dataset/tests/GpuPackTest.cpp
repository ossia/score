#include <ossia/dataflow/geometry_port.hpp>

#include <Dataset/GpuOutputs.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <chrono>
#include <cstring>
#include <limits>

using namespace Dataset;

namespace
{
std::vector<float> floats(const QByteArray& b)
{
  std::vector<float> v(std::size_t(b.size()) / 4);
  std::memcpy(v.data(), b.constData(), v.size() * 4);
  return v;
}
std::vector<uint16_t> halves(const QByteArray& b)
{
  std::vector<uint16_t> v(std::size_t(b.size()) / 2);
  std::memcpy(v.data(), b.constData(), v.size() * 2);
  return v;
}
std::vector<uint8_t> bytes(const QByteArray& b)
{
  return {b.begin(), b.end()};
}
uint32_t bits(float f)
{
  return std::bit_cast<uint32_t>(f);
}
float nan()
{
  return std::numeric_limits<float>::quiet_NaN();
}

//! a: 1, missing, 3; v: (10 20) (30 40) (50 60); rows 10 ms apart
TablePtr bufferTable()
{
  TableBuilder b{2};
  b.setName(0, "a");
  b.setName(1, "v");
  const float a[]{1.f, nan(), 3.f};
  for(int r = 0; r < 3; r++)
  {
    b.time(r * 10'000'000);
    if(r == 1)
      b.missing(0);
    else
      b.number(0, a[r], false);
    const float v[]{10.f + 20.f * r, 20.f + 20.f * r};
    b.list(1, v);
    b.endRow();
  }
  return b.finalize();
}

//! Named columns, one float each, `rows` rows 0.5 s apart: column k of row
//! r is k + r / 10, except the cells given missing.
TablePtr namedTable(
    std::initializer_list<const char*> names, int rows,
    std::vector<std::pair<int, int>> missing = {})
{
  TableBuilder b{names.size()};
  int k = 0;
  for(auto n : names)
    b.setName(k++, n);
  for(int r = 0; r < rows; r++)
  {
    b.time(int64_t(r) * 500'000'000);
    for(int c = 0; c < int(names.size()); c++)
    {
      if(std::ranges::find(missing, std::pair{r, c}) != missing.end())
        b.missing(c);
      else
        b.number(c, c + r / 10., false);
    }
    b.endRow();
  }
  return b.finalize();
}

GpuSource col(std::string name, int component = 0)
{
  return {GpuSource::Column, std::move(name), -1, component, 0.f};
}

GpuField field(
    std::string name, std::vector<GpuSource> sources, GpuScalar type = GpuScalar::F32,
    int binding = 0, GpuSemantic semantic = GpuSemantic::Custom)
{
  return {std::move(name), semantic, std::move(sources), type, binding};
}

GpuOutput bufferOf(std::vector<GpuField> fields, GpuPacking packing = GpuPacking::Std430)
{
  GpuOutput o;
  o.kind = GpuOutputKind::Buffer;
  o.name = "Buffer";
  o.packing = packing;
  o.fields = std::move(fields);
  return o;
}

PackedOutput pack(const Table& t, const GpuOutput& o)
{
  const auto rows = PackRows::of(t);
  return packOutput(rows, 0, t.rows, resolveOutput(o, rows));
}

GpuOutput pointsOf(
    std::vector<std::string> position, GpuPrimitive p = GpuPrimitive::Points)
{
  GpuOutput o;
  o.kind = GpuOutputKind::Geometry;
  o.packing = GpuPacking::Tight;
  o.primitive = p;
  GpuField a;
  a.semantic = GpuSemantic::Position;
  for(auto& n : position)
    a.sources.push_back(col(n));
  o.fields.push_back(a);
  return o;
}

//! Points at x y z coloured r g b
GpuOutput colouredPoints()
{
  auto o = pointsOf({"x", "y", "z"});
  o.fields.push_back(
      field("", {col("r"), col("g"), col("b")}, GpuScalar::F32, 0, GpuSemantic::Color));
  return o;
}

template <typename T>
std::vector<T> at(const QByteArray& b, int64_t offset, int n)
{
  std::vector<T> v(static_cast<std::size_t>(n));
  std::memcpy(v.data(), b.constData() + offset, std::size_t(n) * sizeof(T));
  return v;
}
}

TEST_CASE("Dataset GPU: half floats, rounded to nearest even", "[dataset][gpu]")
{
  CHECK(floatToHalf(0.f) == 0x0000);
  CHECK(floatToHalf(-0.f) == 0x8000);
  CHECK(floatToHalf(1.f) == 0x3c00);
  CHECK(floatToHalf(-2.f) == 0xc000);
  CHECK(floatToHalf(0.1f) == 0x2e66);
  CHECK(floatToHalf(65504.f) == 0x7bff);
  CHECK(floatToHalf(65519.f) == 0x7bff);
  CHECK(floatToHalf(65520.f) == 0x7c00);
  CHECK(floatToHalf(1e10f) == 0x7c00);
  CHECK(floatToHalf(std::numeric_limits<float>::infinity()) == 0x7c00);
  CHECK(floatToHalf(-std::numeric_limits<float>::infinity()) == 0xfc00);
  CHECK(floatToHalf(nan()) == 0x7e00);
  CHECK(floatToHalf(-nan()) == 0x7e00);
  // Normal and subnormal limits
  CHECK(floatToHalf(std::ldexp(1.f, -14)) == 0x0400);
  CHECK(floatToHalf(std::ldexp(1.f, -24)) == 0x0001);
  CHECK(floatToHalf(std::ldexp(1.f, -25)) == 0x0000);
  CHECK(floatToHalf(std::ldexp(1.5f, -25)) == 0x0001);
  CHECK(floatToHalf(std::ldexp(3.f, -25)) == 0x0002);
  // Ties go to the even mantissa
  CHECK(floatToHalf(1.f + std::ldexp(1.f, -10)) == 0x3c01);
  CHECK(floatToHalf(1.f + std::ldexp(1.f, -11)) == 0x3c00);
  CHECK(floatToHalf(1.f + 3 * std::ldexp(1.f, -11)) == 0x3c02);
  CHECK(floatToHalf(1.f + std::ldexp(1.f, -11) + std::ldexp(1.f, -20)) == 0x3c01);
}

TEST_CASE("Dataset GPU: the seconds of dates far apart", "[dataset][gpu]")
{
  // 1e19 ns between the first and the last row: not an int64
  TableBuilder b{1};
  b.setName(0, "x");
  for(int64_t t : {-5'000'000'000'000'000'000, int64_t(0), 5'000'000'000'000'000'000})
  {
    b.time(t);
    b.number(0, 1., false);
    b.endRow();
  }
  auto t = b.finalize();
  const auto rows = PackRows::of(*t);
  CHECK(rows.seconds(1) == 5e9);
  CHECK(rows.seconds(2) == 1e10);
}

TEST_CASE("Dataset GPU: bytes over a column's range", "[dataset][gpu]")
{
  CHECK(unorm8(0.f, 0.f, 1.f) == 0);
  CHECK(unorm8(1.f, 0.f, 1.f) == 255);
  CHECK(unorm8(0.5f, 0.f, 1.f) == 128);
  CHECK(unorm8(2.f, 0.f, 1.f) == 255);
  CHECK(unorm8(-1.f, 0.f, 1.f) == 0);
  CHECK(unorm8(20.f, 10.f, 60.f) == 51);
  CHECK(unorm8(nan(), 0.f, 1.f) == 0);
  CHECK(unorm8(5.f, 5.f, 5.f) == 0);
}

TEST_CASE("Dataset GPU: integers, rounded and saturated", "[dataset][gpu]")
{
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(toU32(0.f) == 0u);
  CHECK(toU32(2.5f) == 2u);
  CHECK(toU32(3.5f) == 4u);
  CHECK(toU32(2.6f) == 3u);
  CHECK(toU32(-7.f) == 0u);
  CHECK(toU32(1e10f) == 4294967295u);
  CHECK(toU32(inf) == 4294967295u);
  CHECK(toU32(-inf) == 0u);
  CHECK(toU32(nan()) == 0u);
  CHECK(toI32(-2.6f) == -3);
  CHECK(toI32(-2.5f) == -2);
  CHECK(toI32(1e10f) == 2147483647);
  CHECK(toI32(-1e10f) == -2147483647 - 1);
  CHECK(toI32(inf) == 2147483647);
  CHECK(toI32(-inf) == -2147483647 - 1);
  CHECK(toI32(nan()) == 0);
}

TEST_CASE("Dataset GPU: a buffer of fields, exact bytes", "[dataset][gpu]")
{
  const auto t = bufferTable();
  REQUIRE(t->columns[1].storage == Storage::Numeric);
  REQUIRE(t->columns[1].width == 2);
  const uint32_t missing = bits(t->numeric(0, 1)[0]);
  REQUIRE((missing & 0x7f800000u) == 0x7f800000u);
  REQUIRE((missing & 0x007fffffu) != 0);

  SECTION("tight floats: a row after the other, the missing cell kept NaN")
  {
    const auto b = pack(*t, bufferOf({field("a", {col("a")}), field("v", {col("v", 0), col("v", 1)})}, GpuPacking::Tight));
    REQUIRE(b.planes.size() == 1);
    CHECK(b.planes[0].stride == 12);
    CHECK(b.elements == 3);
    REQUIRE(b.bytes.size() == 36);
    const auto f = floats(b.bytes);
    CHECK(f[0] == 1.f);
    CHECK(f[1] == 10.f);
    CHECK(f[2] == 20.f);
    CHECK(bits(f[3]) == missing);
    CHECK(f[4] == 30.f);
    CHECK(f[5] == 40.f);
    CHECK(f[6] == 3.f);
    CHECK(f[7] == 50.f);
    CHECK(f[8] == 60.f);
  }
  SECTION("std430: a float then a vec2 aligned to 8")
  {
    const auto b = pack(*t, bufferOf({field("a", {col("a")}), field("v", {col("v", 0), col("v", 1)})}));
    CHECK(b.planes[0].stride == 16);
    REQUIRE(b.bytes.size() == 48);
    const auto f = floats(b.bytes);
    CHECK(f[0] == 1.f);
    CHECK(bits(f[1]) == 0u);
    CHECK(f[2] == 10.f);
    CHECK(f[3] == 20.f);
    CHECK(bits(f[4]) == missing);
    CHECK(f[10] == 50.f);
  }
  SECTION("a binding per field: planes, each at a multiple of 256 bytes")
  {
    const auto b = pack(
        *t, bufferOf({field("a", {col("a")}, GpuScalar::F32, 0),
                      field("v", {col("v", 0), col("v", 1)}, GpuScalar::F32, 3)}));
    REQUIRE(b.planes.size() == 2);
    CHECK(b.planes[0].offset == 0);
    CHECK(b.planes[0].stride == 4);
    CHECK(b.planes[1].offset == 256);
    CHECK(b.planes[1].stride == 8);
    REQUIRE(b.bytes.size() == 256 + 24);
    CHECK(at<float>(b.bytes, 0, 3)[2] == 3.f);
    CHECK(at<float>(b.bytes, 256, 6) == std::vector<float>{10.f, 20.f, 30.f, 40.f, 50.f, 60.f});
  }
  SECTION("half floats: NaN is 0x7e00; in std430 two to a word")
  {
    const auto tight = pack(
        *t, bufferOf({field("x", {col("a"), col("v", 0), col("v", 1)}, GpuScalar::F16)}, GpuPacking::Tight));
    CHECK(tight.planes[0].stride == 8);
    CHECK(at<uint16_t>(tight.bytes, 8, 3) == std::vector<uint16_t>{0x7e00, 0x4f80, 0x5100});
    const auto s430 = pack(
        *t, bufferOf({field("x", {col("a"), col("v", 0), col("v", 1)}, GpuScalar::F16)}));
    // Three halves: a uvec2, aligned to 8
    CHECK(s430.planes[0].stride == 8);
    CHECK(halves(s430.bytes)
          == std::vector<uint16_t>{
              0x3c00, 0x4900, 0x4d00, 0, 0x7e00, 0x4f80, 0x5100, 0, 0x4200, 0x5240, 0x5380, 0});
  }
  SECTION("bytes: each column over its own range, missing is 0; in std430 four to a word")
  {
    const auto b = pack(
        *t, bufferOf({field("x", {col("a"), col("v", 0), col("v", 1)}, GpuScalar::UNorm8)}, GpuPacking::Tight));
    CHECK(b.planes[0].stride == 4);
    CHECK(bytes(b.bytes) == std::vector<uint8_t>{0, 0, 51, 0, 0, 102, 153, 0, 255, 204, 255, 0});
    const auto s430 = pack(
        *t, bufferOf({field("x", {col("a"), col("v", 0), col("v", 1)}, GpuScalar::UNorm8)}));
    CHECK(s430.planes[0].stride == 4);
    CHECK(s430.bytes == b.bytes);
  }
  SECTION("u32 and i32, a missing cell is 0")
  {
    const auto b = pack(
        *t, bufferOf({field("u", {col("a")}, GpuScalar::U32), field("i", {col("v", 1), col("v", 0)}, GpuScalar::I32)}));
    // uint then an ivec2 aligned to 8
    CHECK(b.planes[0].stride == 16);
    CHECK(at<uint32_t>(b.bytes, 0, 1)[0] == 1u);
    CHECK(at<int32_t>(b.bytes, 8, 2) == std::vector<int32_t>{20, 10});
    CHECK(at<uint32_t>(b.bytes, 16, 1)[0] == 0u);
    CHECK(at<int32_t>(b.bytes, 40, 2) == std::vector<int32_t>{60, 50});
  }
  SECTION("rows from the middle")
  {
    const auto rows = PackRows::of(*t);
    const auto r = resolveOutput(bufferOf({field("v", {col("v", 0), col("v", 1)})}), rows);
    const auto b = packOutput(rows, 1, 5, r);
    CHECK(b.firstRow == 1);
    CHECK(b.rows == 2);
    CHECK(floats(b.bytes) == std::vector<float>{30.f, 40.f, 50.f, 60.f});
  }
}

TEST_CASE("Dataset GPU: columns 1, 2, 5 of six as one vec3, in any order", "[dataset][gpu]")
{
  // The reported case: a table of six columns, a field of three of them
  const auto t = namedTable({"a", "b", "c", "d", "e", "f"}, 4);
  const auto o = bufferOf({field("pos", {col("b"), col("c"), col("f")})});
  SECTION("std430: a vec3 takes 16 bytes, its fourth word 0")
  {
    const auto b = pack(*t, o);
    CHECK(b.planes[0].stride == 16);
    REQUIRE(b.bytes.size() == 64);
    // Row 2: b c f = 1.2 2.2 5.2
    CHECK(at<float>(b.bytes, 32, 4) == std::vector<float>{float(1.2), float(2.2), float(5.2), 0.f});
  }
  SECTION("std140: the same for a vec3")
  {
    auto o140 = o;
    o140.packing = GpuPacking::Std140;
    CHECK(pack(*t, o140).bytes == pack(*t, o).bytes);
  }
  SECTION("tight: 12 bytes")
  {
    auto tight = o;
    tight.packing = GpuPacking::Tight;
    const auto b = pack(*t, tight);
    CHECK(b.planes[0].stride == 12);
    CHECK(at<float>(b.bytes, 24, 3) == std::vector<float>{float(1.2), float(2.2), float(5.2)});
  }
  SECTION("custom: a stride of one's own, the bytes after the field 0")
  {
    auto custom = o;
    custom.packing = GpuPacking::Custom;
    custom.stride = 20;
    const auto b = pack(*t, custom);
    CHECK(b.planes[0].stride == 20);
    REQUIRE(b.bytes.size() == 80);
    CHECK(at<float>(b.bytes, 40, 5) == std::vector<float>{float(1.2), float(2.2), float(5.2), 0.f, 0.f});
    // Smaller than what it packs: raised, and said
    custom.stride = 4;
    const auto r = resolveOutput(custom, PackRows::of(*t));
    CHECK(r.strides[0] == 12);
    CHECK(r.strideRaised);
    CHECK(layoutText(r).contains("raised"));
  }
  SECTION("in another order: f, a, c for x, y, z")
  {
    const auto b = pack(*t, bufferOf({field("pos", {col("f"), col("a"), col("c")})}, GpuPacking::Tight));
    CHECK(at<float>(b.bytes, 12, 3) == std::vector<float>{float(5.1), float(0.1), float(2.1)});
  }
  SECTION("the GLSL struct to paste")
  {
    const auto r = resolveOutput(
        bufferOf({field("pos", {col("b"), col("c"), col("f")}), field("speed", {col("a")})}),
        PackRows::of(*t));
    CHECK(glslStruct(r, 0) == "struct Buffer { vec3 pos; float speed; };  // 16 bytes");
    // The readout: a binding, its fields one level in, then the struct
    CHECK(
        layoutText(r)
        == "Binding 0: 16 bytes per element\n\tpos: vec3, offset 0, 12 bytes\n"
           "\tspeed: float, offset 12, 4 bytes\n"
           "\tstruct Buffer { vec3 pos; float speed; };  // 16 bytes");
  }
}

TEST_CASE("Dataset GPU: std430 and std140 offsets", "[dataset][gpu]")
{
  const auto t = namedTable({"a", "b", "c", "d", "e", "f", "g", "h", "i"}, 2);
  const auto rows = PackRows::of(*t);
  const auto offsets = [&](const GpuOutput& o) {
    const auto r = resolveOutput(o, rows);
    std::vector<uint32_t> v;
    for(const auto& f : r.fields)
      v.push_back(f.offset);
    v.push_back(r.strides[0]);
    return v;
  };
  const auto f = [&](std::string name, int n, GpuScalar type = GpuScalar::F32) {
    std::vector<GpuSource> s;
    for(int k = 0; k < n; k++)
      s.push_back(col(std::string(1, char('a' + k))));
    return field(std::move(name), std::move(s), type);
  };
  // As a GLSL struct in a std430 / std140 block lays them: offsets, then the stride
  CHECK(offsets(bufferOf({f("p", 3), f("s", 1)})) == std::vector<uint32_t>{0, 12, 16});
  CHECK(offsets(bufferOf({f("s", 1), f("p", 3)})) == std::vector<uint32_t>{0, 16, 32});
  CHECK(offsets(bufferOf({f("a", 2), f("b", 3), f("c", 4)})) == std::vector<uint32_t>{0, 16, 32, 48});
  CHECK(offsets(bufferOf({f("a", 1), f("b", 2)})) == std::vector<uint32_t>{0, 8, 16});
  CHECK(offsets(bufferOf({f("a", 1), f("b", 1)})) == std::vector<uint32_t>{0, 4, 8});
  CHECK(offsets(bufferOf({f("a", 1), f("b", 1)}, GpuPacking::Std140)) == std::vector<uint32_t>{0, 4, 16});
  // More than four: an array, float[6]; std140 gives each element 16 bytes
  CHECK(offsets(bufferOf({f("s", 1), f("arr", 6)})) == std::vector<uint32_t>{0, 4, 28});
  CHECK(offsets(bufferOf({f("s", 1), f("arr", 6)}, GpuPacking::Std140)) == std::vector<uint32_t>{0, 16, 112});
  // Nine halves: five words, an array of uint
  CHECK(offsets(bufferOf({f("h", 9, GpuScalar::F16), f("s", 1)})) == std::vector<uint32_t>{0, 20, 24});
  const auto r = resolveOutput(bufferOf({f("arr", 6), f("h", 3, GpuScalar::F16)}), rows);
  CHECK(r.fields[0].glsl == "float[6]");
  CHECK(r.fields[1].glsl == "uvec2");
  CHECK(glslStruct(r, 0) == "struct Buffer { float arr[6]; uvec2 h; };  // 32 bytes");
}

TEST_CASE("Dataset GPU: a field of any number of columns", "[dataset][gpu]")
{
  // x y z r g b from separate columns, one field of six floats
  const auto t = namedTable({"x", "y", "z", "r", "g", "b"}, 3);
  const auto o = bufferOf(
      {field("xyzrgb", {col("x"), col("y"), col("z"), col("r"), col("g"), col("b")})});
  SECTION("std430: float[6], 24 bytes")
  {
    const auto b = pack(*t, o);
    CHECK(b.planes[0].stride == 24);
    CHECK(at<float>(b.bytes, 24, 6)
          == std::vector<float>{float(0.1), float(1.1), float(2.1), float(3.1), float(4.1), float(5.1)});
  }
  SECTION("std140: an element every 16 bytes")
  {
    auto o140 = o;
    o140.packing = GpuPacking::Std140;
    const auto b = pack(*t, o140);
    CHECK(b.planes[0].stride == 96);
    const auto row = at<float>(b.bytes, 96, 24);
    for(int k = 0; k < 6; k++)
    {
      CHECK(row[k * 4] == float(k + 0.1));
      CHECK(row[k * 4 + 1] == 0.f);
    }
  }
  SECTION("a wide column split over two fields, its floats in any order")
  {
    const auto w = bufferTable();
    const auto b = pack(
        *w, bufferOf({field("second", {col("v", 1)}), field("first", {col("v", 0)})}, GpuPacking::Tight));
    CHECK(floats(b.bytes) == std::vector<float>{20.f, 10.f, 40.f, 30.f, 60.f, 50.f});
    // As is: the floats of the column copied whole are the same bytes
    const auto whole = pack(*w, bufferOf({field("v", {col("v", 0), col("v", 1)})}, GpuPacking::Tight));
    CHECK(floats(whole.bytes) == std::vector<float>{10.f, 20.f, 30.f, 40.f, 50.f, 60.f});
  }
}

TEST_CASE("Dataset GPU: a field whose column is gone is left out", "[dataset][gpu]")
{
  const auto t = namedTable({"x", "y", "z"}, 2);
  auto o = bufferOf(
      {field("a", {col("x")}), field("gone", {col("x"), col("nope")}),
       field("b", {col("z")}), field("none", {}), field("far", {col("y", 3)})},
      GpuPacking::Tight);
  const auto r = resolveOutput(o, PackRows::of(*t));
  REQUIRE(r.fields.size() == 2);
  CHECK(r.fields[0].name == "a");
  CHECK(r.fields[1].name == "b");
  CHECK(r.fields[1].offset == 4);
  REQUIRE(r.dropped.size() == 3);
  CHECK(r.dropped[0].field == 1);
  CHECK(r.dropped[0].reason.contains("nope"));
  CHECK(r.dropped[1].field == 3);
  CHECK(r.dropped[2].field == 4);
  const auto b = packOutput(PackRows::of(*t), 0, 2, r);
  CHECK(floats(b.bytes) == std::vector<float>{0.f, 2.f, float(0.1), float(2.1)});

  // Every field gone: nothing packed, nothing published for it
  const auto none = resolveOutput(bufferOf({field("gone", {col("nope")})}), PackRows::of(*t));
  CHECK(none.empty());
  const ResolvedOutput both[]{none, r};
  const auto p = packPayload(PackRows::of(*t), {0, 2}, both);
  REQUIRE(p.outputs.size() == 2);
  CHECK(!p.outputs[0]);
  REQUIRE(p.outputs[1]);
  // And no table at all
  const auto empty = resolveOutput(o, PackRows{});
  CHECK(empty.empty());
  CHECK(packOutput(PackRows{}, 0, 10, empty).bytes.isEmpty());
}

TEST_CASE("Dataset GPU: outputs and their keys", "[dataset][gpu]")
{
  GpuOutputs outs;
  outs.push_back(newGpuOutput(GpuOutputKind::Buffer, outs));
  outs.push_back(newGpuOutput(GpuOutputKind::Geometry, outs));
  outs.push_back(newGpuOutput(GpuOutputKind::Buffer, outs));
  CHECK(outs[0].key == 0);
  CHECK(outs[1].key == 1);
  CHECK(outs[2].key == 2);
  CHECK(outs[0].name == "Buffer");
  CHECK(outs[2].name == "Buffer_2");
  // The defaults of their kind: std430 for a buffer, tight for a geometry
  CHECK(outs[0].packing == GpuPacking::Std430);
  CHECK(outs[1].packing == GpuPacking::Tight);
  REQUIRE(outs[1].fields.size() == 1);
  CHECK(outs[1].fields[0].semantic == GpuSemantic::Position);
  // A key freed is taken again, the others stay
  outs.erase(outs.begin());
  CHECK(newGpuOutput(GpuOutputKind::Buffer, outs).key == 0);

  // At most 64, keys unique, names unique
  GpuOutputs many(70);
  for(auto& o : many)
  {
    o.key = 3;
    o.name = "same name";
  }
  CHECK(normalizeGpuOutputs(many));
  REQUIRE(many.size() == std::size_t(maxGpuOutputs));
  std::vector<int> keys;
  for(const auto& o : many)
    keys.push_back(o.key);
  std::ranges::sort(keys);
  CHECK(std::ranges::adjacent_find(keys) == keys.end());
  CHECK(keys.front() == 0);
  CHECK(keys.back() == maxGpuOutputs - 1);
  CHECK(many[0].key == 3);
  CHECK(many[0].name == "same_name");
  CHECK(many[1].name == "same_name_2");
  CHECK(!normalizeGpuOutputs(many));
}

TEST_CASE("Dataset GPU: geometry attributes", "[dataset][gpu]")
{
  using A = ossia::geometry::attribute;
  SECTION("x y z, r g b: one binding, tight")
  {
    const auto t = namedTable({"time_s", "x", "y", "z", "r", "g", "b"}, 4);
    const auto g = pack(*t, colouredPoints());
    REQUIRE(g.planes.size() == 1);
    CHECK(g.planes[0].stride == 24);
    REQUIRE(g.attributes.size() == 2);
    CHECK(g.attributes[0].offset == 0);
    CHECK(g.attributes[0].format == A::float3);
    CHECK(g.attributes[1].offset == 12);
    CHECK(g.attributes[1].format == A::float3);
    CHECK(g.vertexCount() == 4);
    // Row 2: x y z = 1.2 2.2 3.2, r g b = 4.2 5.2 6.2
    const auto f = floats(g.bytes);
    REQUIRE(f.size() == 4 * 6);
    CHECK(f[12] == float(1 + 0.2));
    CHECK(f[13] == float(2 + 0.2));
    CHECK(f[14] == float(3 + 0.2));
    CHECK(f[15] == float(4 + 0.2));
    CHECK(f[17] == float(6 + 0.2));
    CHECK(g.boundsMin[0] == float(1.));
    CHECK(g.boundsMax[2] == float(3.3));
  }
  SECTION("a binding per attribute: planar")
  {
    const auto t = namedTable({"x", "y", "z", "r", "g", "b"}, 4);
    auto o = colouredPoints();
    o.fields[1].binding = 1;
    const auto g = pack(*t, o);
    REQUIRE(g.planes.size() == 2);
    CHECK(g.planes[0].stride == 12);
    CHECK(g.planes[1].stride == 12);
    CHECK(g.planes[1].offset == 256);
    CHECK(g.attributes[1].binding == 1);
    CHECK(g.attributes[1].offset == 0);
    CHECK(at<float>(g.bytes, 256 + 12, 3) == std::vector<float>{float(3.1), float(4.1), float(5.1)});
  }
  SECTION("formats: half floats, colour bytes in four with alpha opaque, integers")
  {
    const auto t = namedTable({"x", "y", "z", "r", "g", "b"}, 2);
    auto o = colouredPoints();
    o.fields[0].type = GpuScalar::F16;
    o.fields[1].type = GpuScalar::UNorm8;
    o.fields.push_back(field("id", {col("x"), col("y")}, GpuScalar::U32));
    o.fields.push_back(field("k", {col("z")}, GpuScalar::I32));
    const auto g = pack(*t, o);
    CHECK(g.attributes[0].format == A::half3);
    CHECK(g.attributes[1].format == A::unormbyte4);
    CHECK(g.attributes[1].offset == 8);
    CHECK(g.attributes[2].format == A::uint2);
    CHECK(g.attributes[2].offset == 12);
    CHECK(g.attributes[3].format == A::sint1);
    CHECK(g.planes[0].stride == 24);
    const auto b = bytes(g.bytes);
    REQUIRE(b.size() == 48);
    // x of row 0: 0 as a half; 6 and 7: padding
    CHECK(b[0] == 0);
    CHECK(b[1] == 0);
    CHECK(b[6] == 0);
    CHECK(b[7] == 0);
    // Row 0 is each colour column's minimum, row 1 its maximum
    CHECK(std::vector<uint8_t>(b.begin() + 8, b.begin() + 12)
          == std::vector<uint8_t>{0, 0, 0, 255});
    CHECK(std::vector<uint8_t>(b.begin() + 32, b.begin() + 36)
          == std::vector<uint8_t>{255, 255, 255, 255});
    // Row 1: x y = 0.1 1.1, rounded; z = 2.1
    CHECK(at<uint32_t>(g.bytes, 36, 2) == std::vector<uint32_t>{0u, 1u});
    CHECK(at<int32_t>(g.bytes, 44, 1)[0] == 2);
  }
  SECTION("1 to 4 components: a fifth leaves the attribute out")
  {
    const auto t = namedTable({"a", "b", "c", "d", "e"}, 2);
    auto o = pointsOf({"a", "b", "c", "d", "e"});
    o.fields.push_back(pointsOf({"a"}).fields[0]);
    const auto r = resolveOutput(o, PackRows::of(*t));
    REQUIRE(r.fields.size() == 1);
    REQUIRE(r.dropped.size() == 1);
    CHECK(r.dropped[0].field == 0);
  }
  SECTION("a polyline over time: x is the time in seconds")
  {
    const auto t = namedTable({"v", "w"}, 5);
    auto o = pointsOf({"v"}, GpuPrimitive::LineStrip);
    o.fields[0].sources = {
        {GpuSource::Time, {}, -1, 0, 0.f}, col("v"), {GpuSource::Constant, {}, -1, 0, 0.f}};
    const auto g = pack(*t, o);
    const auto f = floats(g.bytes);
    REQUIRE(f.size() == 15);
    CHECK(f[3 * 3 + 0] == 1.5f);
    CHECK(f[3 * 3 + 1] == float(0.3));
    CHECK(f[3 * 3 + 2] == 0.f);
    REQUIRE(g.runs.size() == 1);
    CHECK(g.runs[0] == std::pair<uint32_t, uint32_t>{0, 5});
  }
}

TEST_CASE("Dataset GPU: missing values skip vertices or break primitives", "[dataset][gpu]")
{
  SECTION("points skip the row")
  {
    const auto t = namedTable({"x", "y"}, 6, {{2, 1}});
    const auto g = pack(*t, pointsOf({"x", "y"}));
    CHECK(g.vertexCount() == 5);
    CHECK(g.rowVertex == std::vector<uint32_t>{0, 1, 2, 2, 3, 4, 5});
    const auto f = floats(g.bytes);
    // Row 3 follows row 1
    CHECK(f[4] == float(0.3));
  }
  SECTION("a line strip breaks there")
  {
    const auto t = namedTable({"x", "y"}, 6, {{2, 0}});
    const auto g = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::LineStrip));
    CHECK(g.rowVertex == std::vector<uint32_t>{0, 1, 2, 2, 3, 4, 5});
    REQUIRE(g.runs.size() == 2);
    CHECK(g.runs[0] == std::pair<uint32_t, uint32_t>{0, 2});
    CHECK(g.runs[1] == std::pair<uint32_t, uint32_t>{2, 5});
  }
  SECTION("lines drop the pair, triangles the triple, an incomplete one too")
  {
    const auto t = namedTable({"x", "y"}, 6, {{3, 1}});
    const auto l = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::Lines));
    CHECK(l.rowVertex == std::vector<uint32_t>{0, 0, 2, 2, 2, 2, 4});
    CHECK(l.vertexCount() == 4);
    const auto f = floats(l.bytes);
    // Rows 0 1 4 5
    CHECK(f[4] == float(0.4));

    const auto t7 = namedTable({"x", "y"}, 7, {{1, 0}});
    const auto tri = pack(*t7, pointsOf({"x", "y"}, GpuPrimitive::Triangles));
    CHECK(tri.rowVertex == std::vector<uint32_t>{0, 0, 0, 0, 0, 0, 3, 3});
    CHECK(tri.vertexCount() == 3);
  }
  SECTION("a missing value in the colour skips the row too")
  {
    const auto t = namedTable({"x", "y", "z", "r", "g", "b"}, 3, {{1, 4}});
    const auto g = pack(*t, colouredPoints());
    CHECK(g.vertexCount() == 2);
  }
}

TEST_CASE("Dataset GPU: what an extent draws as it plays", "[dataset][gpu]")
{
  SECTION("extents")
  {
    CHECK(extentRows(GpuExtent::All, -1, 4, 10) == RowSpan{0, 10});
    CHECK(extentRows(GpuExtent::Trail, -1, 0, 10) == RowSpan{0, 0});
    CHECK(extentRows(GpuExtent::Trail, 0, 0, 10) == RowSpan{0, 1});
    CHECK(extentRows(GpuExtent::Trail, 6, 0, 10) == RowSpan{0, 7});
    CHECK(extentRows(GpuExtent::Trail, 6, 3, 10) == RowSpan{4, 7});
    CHECK(extentRows(GpuExtent::Trail, 20, 0, 10) == RowSpan{0, 10});
    CHECK(extentRows(GpuExtent::Window, -1, 4, 10) == RowSpan{0, 4});
    CHECK(extentRows(GpuExtent::Window, 5, 4, 10) == RowSpan{3, 7});
    CHECK(extentRows(GpuExtent::Window, 9, 4, 10) == RowSpan{6, 10});
    CHECK(extentRows(GpuExtent::Window, 5, 40, 10) == RowSpan{0, 10});
  }
  SECTION("a trail of points grows with the playhead, skipping the missing row")
  {
    const auto t = namedTable({"x", "y"}, 8, {{2, 1}});
    const auto g = pack(*t, pointsOf({"x", "y"}));
    const auto at = [&](int64_t p) {
      return drawRange(g, extentRows(GpuExtent::Trail, p, 0, t->rows));
    };
    CHECK(at(-1).count == 0);
    CHECK(at(0).count == 1);
    CHECK(at(1).count == 2);
    CHECK(at(2).count == 2);
    CHECK(at(3).count == 3);
    CHECK(at(7).count == 7);
    CHECK(at(7).first == 0);
  }
  SECTION("a window slides")
  {
    const auto t = namedTable({"x", "y"}, 10);
    const auto g = pack(*t, pointsOf({"x", "y"}));
    const auto d = drawRange(g, extentRows(GpuExtent::Window, 5, 4, t->rows));
    CHECK(d.first == 3);
    CHECK(d.count == 4);
    CHECK(d.runs.empty());
  }
  SECTION("lines and triangles: whole primitives only")
  {
    const auto t = namedTable({"x", "y"}, 9);
    const auto l = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::Lines));
    // Rows 1 to 4: the pair (2, 3) only
    auto d = drawRange(l, {1, 5});
    CHECK(d.first == 2);
    CHECK(d.count == 2);
    const auto tri = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::Triangles));
    d = drawRange(tri, extentRows(GpuExtent::Trail, 7, 0, t->rows));
    CHECK(d.first == 0);
    CHECK(d.count == 6);
  }
  SECTION("a broken strip draws a run per side")
  {
    const auto t = namedTable({"x", "y"}, 8, {{2, 0}});
    const auto g = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::LineStrip));
    auto d = drawRange(g, extentRows(GpuExtent::Trail, 1, 0, t->rows));
    CHECK(d.runs.empty());
    CHECK(d.first == 0);
    CHECK(d.count == 2);
    d = drawRange(g, extentRows(GpuExtent::Trail, 4, 0, t->rows));
    REQUIRE(d.runs.size() == 2);
    CHECK(d.runs[0] == std::pair<uint32_t, uint32_t>{0, 2});
    CHECK(d.runs[1] == std::pair<uint32_t, uint32_t>{2, 2});
    d = drawRange(g, extentRows(GpuExtent::Window, 6, 3, t->rows));
    CHECK(d.runs.empty());
    CHECK(d.first == 4);
    CHECK(d.count == 3);
  }
}

TEST_CASE("Dataset GPU: a strip broken many times, drawn each frame", "[dataset][gpu]")
{
  // 600 rows, one in three missing: 200 runs of two vertices
  std::vector<std::pair<int, int>> missing;
  for(int r = 2; r < 600; r += 3)
    missing.push_back({r, 0});
  const auto t = namedTable({"x", "y"}, 600, missing);
  const auto g = pack(*t, pointsOf({"x", "y"}, GpuPrimitive::LineStrip));
  REQUIRE(g.runs.size() == 200);

  // The runs each extent sees, found one by one
  const auto expected = [&](RowSpan rows) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    const uint32_t v0 = g.rowVertex[std::size_t(std::clamp<int64_t>(rows.first, 0, 600))];
    const uint32_t v1 = g.rowVertex[std::size_t(std::clamp<int64_t>(rows.end, 0, 600))];
    for(auto [a, b] : g.runs)
      if(std::min(b, v1) > std::max(a, v0))
        out.push_back({std::max(a, v0), std::min(b, v1) - std::max(a, v0)});
    return out;
  };
  DrawRange d;
  drawRange(g, extentRows(GpuExtent::All, -1, 0, 600), d);
  REQUIRE(d.runs.size() == 200);
  const auto* storage = d.runs.data();
  bool same = true;
  for(int64_t playhead = 0; playhead < 600 && same; playhead += 7)
    for(int64_t window : {1, 2, 5, 31, 300})
    {
      const auto rows = extentRows(GpuExtent::Window, playhead, window, 600);
      drawRange(g, rows, d);
      const auto want = expected(rows);
      auto got = std::vector<std::pair<uint32_t, uint32_t>>(d.runs.begin(), d.runs.end());
      if(got.empty() && d.count > 0)
        got.push_back({d.first, d.count});
      same = same && got == want && d == drawRange(g, rows);
      // The storage of the first call is used again
      same = same && d.runs.capacity() >= 200 && (d.runs.empty() || d.runs.data() == storage);
    }
  CHECK(same);
}

TEST_CASE("Dataset GPU: a streamed table is packed around the playhead", "[dataset][gpu]")
{
  // The window and as many rows again each side, on rows of 6
  CHECK(streamCoverage(GpuExtent::Window, 5000, 1000, 100000) == RowSpan{3498, 6504});
  CHECK(streamCoverage(GpuExtent::Trail, 100, 1000, 100000) == RowSpan{0, 1104});
  CHECK(streamCoverage(GpuExtent::Window, 99990, 1000, 100000) == RowSpan{97998, 100000});
  // All is a window there
  CHECK(
      streamCoverage(GpuExtent::All, 5000, 1000, 100000)
      == streamCoverage(GpuExtent::Window, 5000, 1000, 100000));
  // Bounded however large the window asked
  const auto big = streamCoverage(GpuExtent::Window, 0, int64_t(1) << 40, int64_t(1) << 40);
  CHECK(big.end - big.first <= 3 * maxStreamWindowRows + 6);

  // A payload of the rows of a chunk: rows of the whole table
  const auto t = namedTable({"x", "y"}, 30);
  Table cells;
  cells.rows = 10;
  cells.columns = t->columns;
  for(std::size_t b = 0; b < t->numericBlocks.size(); b++)
  {
    std::vector<float> v(t->numericBlocks[b].begin() + 12, t->numericBlocks[b].begin() + 22);
    cells.numericBlocks.push_back(std::move(v));
  }
  PackRows rows{&t->columns, &cells, 12, t->time.get(), t->rate, t->rows};
  GpuOutput o = pointsOf({"x", "y"});
  o.extent = GpuExtent::Window;
  o.windowRows = 4;
  const ResolvedOutput resolved[]{resolveOutput(o, rows)};
  const auto p = packPayload(rows, {12, 22}, resolved);
  REQUIRE(p.outputs.size() == 1);
  const auto& g = p.outputs[0];
  REQUIRE(g);
  CHECK(p.tableRows == 30);
  CHECK(g->extent == GpuExtent::Window);
  CHECK(g->windowRows == 4);
  CHECK(g->firstRow == 12);
  CHECK(g->vertexCount() == 10);
  CHECK(floats(g->bytes)[0] == float(1.2));
  // The window at row 15: rows 13 to 16 of the table
  const auto d = drawRange(*g, extentRows(GpuExtent::Window, 15, 4, 30));
  CHECK(d.first == 1);
  CHECK(d.count == 4);
  // Out of the rows held: nothing
  CHECK(drawRange(*g, extentRows(GpuExtent::Window, 2, 4, 30)).count == 0);
}

TEST_CASE("Dataset GPU: the bounds are those of the vertices", "[dataset][gpu]")
{
  // x 100 to 200, y with an infinity, z beyond the range of a half
  const float inf = std::numeric_limits<float>::infinity();
  TableBuilder tb{3};
  tb.setName(0, "x");
  tb.setName(1, "y");
  tb.setName(2, "z");
  const float x[]{100.f, 150.f, 200.f};
  const float y[]{-2.f, inf, 3.f};
  const float z[]{1.f, 1e6f, 2.f};
  for(int r = 0; r < 3; r++)
  {
    tb.time(r * 10'000'000);
    tb.number(0, x[r], false);
    tb.number(1, y[r], false);
    tb.number(2, z[r], false);
    tb.endRow();
  }
  const auto t = tb.finalize();
  auto o = pointsOf({"x", "y", "z"});

  SECTION("bytes: the range of the bytes as the shader reads them")
  {
    o.fields[0].type = GpuScalar::UNorm8;
    const auto g = pack(*t, o);
    REQUIRE(g.vertexCount() == 3);
    const auto b = bytes(g.bytes);
    REQUIRE(b.size() == 12);
    // x: 0, 0.5, 1 of its range
    CHECK(b[0] == 0);
    CHECK(b[4] == 128);
    CHECK(b[8] == 255);
    CHECK(g.boundsMin[0] == 0.f);
    CHECK(g.boundsMax[0] == 1.f);
    for(int c = 0; c < 3; c++)
    {
      CHECK(g.boundsMin[c] >= 0.f);
      CHECK(g.boundsMax[c] <= 1.f);
    }
  }
  SECTION("halves: a value out of their range is not bounded")
  {
    o.fields[0].type = GpuScalar::F16;
    const auto g = pack(*t, o);
    REQUIRE(g.vertexCount() == 3);
    const auto h = halves(g.bytes);
    REQUIRE(h.size() == 12);
    // z of row 1: an infinite half; the others as they are
    CHECK(h[4 + 2] == 0x7c00);
    CHECK(g.boundsMin[0] == 100.f);
    CHECK(g.boundsMax[0] == 200.f);
    CHECK(g.boundsMin[1] == -2.f);
    CHECK(g.boundsMax[1] == 3.f);
    CHECK(g.boundsMin[2] == 1.f);
    CHECK(g.boundsMax[2] == 2.f);
  }
  SECTION("floats: an infinity is not bounded")
  {
    const auto g = pack(*t, o);
    REQUIRE(g.vertexCount() == 3);
    CHECK(floats(g.bytes)[4] == inf);
    CHECK(g.boundsMin[1] == -2.f);
    CHECK(g.boundsMax[1] == 3.f);
    CHECK(g.boundsMax[2] == 1e6f);
  }
}

// An integer column float32 does not hold, packed as I32 or U32: its exact
// values, saturated, not their floats.
TEST_CASE("Dataset GPU: integers float32 does not hold are packed exactly", "[dataset][gpu][exact]")
{
  TableBuilder b{1};
  b.setName(0, "id");
  for(double v : {1539435366., 1539435367., 4000000000., -5.})
  {
    b.number(0, v, true);
    b.endRow();
  }
  const auto t = b.finalize();
  REQUIRE(t->columns[0].exact >= 0);
  const auto i32 = pack(*t, bufferOf({field("id", {col("id")}, GpuScalar::I32)}, GpuPacking::Tight));
  REQUIRE(i32.bytes.size() == 16);
  CHECK(at<int32_t>(i32.bytes, 0, 4) == std::vector<int32_t>{1539435366, 1539435367, 2147483647, -5});
  const auto u32 = pack(*t, bufferOf({field("id", {col("id")}, GpuScalar::U32)}, GpuPacking::Tight));
  REQUIRE(u32.bytes.size() == 16);
  CHECK(at<uint32_t>(u32.bytes, 0, 4) == std::vector<uint32_t>{1539435366u, 1539435367u, 4000000000u, 0u});
}

// Rows past 2^24, which a float32 does not tell apart: an I32 or U32 field of
// the row index holds each exactly.
TEST_CASE("Dataset GPU: row indices past 2^24 are packed exactly", "[dataset][gpu][exact]")
{
  constexpr int64_t first = (int64_t(1) << 24) - 1;
  const auto t = namedTable({"x"}, 4);
  const PackRows rows{&t->columns, t.get(), first, {}, 1., first + 4};
  const GpuSource index{GpuSource::Index, {}, -1, 0, 0.f};
  for(const auto type : {GpuScalar::I32, GpuScalar::U32})
  {
    INFO(int(type));
    const auto o = bufferOf({field("i", {index}, type)}, GpuPacking::Tight);
    const auto r = resolveOutput(o, rows);
    const auto b = packOutput(rows, first, 4, r);
    REQUIRE(b.bytes.size() == 16);
    CHECK(at<uint32_t>(b.bytes, 0, 4) == std::vector<uint32_t>{16777215u, 16777216u, 16777217u, 16777218u});
  }
  // A float field: the float of the row
  const auto f = bufferOf({field("i", {index})}, GpuPacking::Tight);
  const auto b = packOutput(rows, first, 4, resolveOutput(f, rows));
  CHECK(at<float>(b.bytes, 2 * 4, 1)[0] == float(first + 2));
}

TEST_CASE("Dataset GPU: rows starting from the row playing", "[dataset][gpu]")
{
  SECTION("extents: the row playing first, fewer rows at the end")
  {
    // Nothing played yet: from the first row
    CHECK(extentRows(GpuExtent::From, -1, 4, 10) == RowSpan{0, 4});
    CHECK(extentRows(GpuExtent::From, 0, 4, 10) == RowSpan{0, 4});
    CHECK(extentRows(GpuExtent::From, 5, 4, 10) == RowSpan{5, 9});
    CHECK(extentRows(GpuExtent::From, 7, 4, 10) == RowSpan{7, 10});
    CHECK(extentRows(GpuExtent::From, 9, 4, 10) == RowSpan{9, 10});
    CHECK(extentRows(GpuExtent::From, 20, 4, 10) == RowSpan{10, 10});
    // 0 rows: up to the end
    CHECK(extentRows(GpuExtent::From, 3, 0, 10) == RowSpan{3, 10});
    CHECK(extentRows(GpuExtent::From, 5, 40, 10) == RowSpan{5, 10});
    CHECK(extentRows(GpuExtent::From, 0, 4, 0) == RowSpan{0, 0});
  }
  SECTION("a buffer holds a window of missing rows after the last one")
  {
    // a: 1, missing, 3: tight floats and halves, then u32 and unorm8
    const auto t = bufferTable();
    auto o = bufferOf(
        {field("a", {col("a")}), field("h", {col("a")}, GpuScalar::F16),
         field("u", {col("a")}, GpuScalar::U32), field("b", {col("a")}, GpuScalar::UNorm8)},
        GpuPacking::Tight);
    o.extent = GpuExtent::From;
    o.windowRows = 2;
    const auto b = pack(*t, o);
    CHECK(b.extent == GpuExtent::From);
    CHECK(b.firstRow == 0);
    CHECK(b.rows == 3);
    // 3 rows, then 2 missing: what an upload of 2 elements from row 2 reads
    REQUIRE(b.elements == 5);
    const uint32_t stride = b.planes[0].stride;
    REQUIRE(stride == 4 + 2 + 2 + 4 + 1 + 3);
    REQUIRE(b.bytes.size() == 5 * stride);
    CHECK(at<float>(b.bytes, 2 * stride, 1)[0] == 3.f);
    CHECK(at<uint32_t>(b.bytes, 2 * stride + 8, 1)[0] == 3u);
    for(int r = 3; r < 5; r++)
    {
      INFO("element " << r);
      const int64_t e = r * stride;
      CHECK(bits(at<float>(b.bytes, e, 1)[0]) == 0x7fc00000u);
      CHECK(at<uint16_t>(b.bytes, e + 4, 1)[0] == 0x7e00);
      CHECK(at<uint32_t>(b.bytes, e + 8, 1)[0] == 0u);
      CHECK(at<uint8_t>(b.bytes, e + 12, 1)[0] == 0);
    }

    // The window is never more than the rows
    o.windowRows = 40;
    CHECK(pack(*t, o).elements == 6);
    // Other extents hold the rows only
    o.extent = GpuExtent::Window;
    CHECK(pack(*t, o).elements == 3);
    o.extent = GpuExtent::All;
    CHECK(pack(*t, o).elements == 3);
  }
  SECTION("rows of a streamed chunk: the missing rows only when it ends the table")
  {
    const auto t = namedTable({"x"}, 30);
    const auto rowsOf = [&](int64_t first, int64_t count, Table& cells) {
      cells.rows = count;
      cells.columns = t->columns;
      for(const auto& block : t->numericBlocks)
        cells.numericBlocks.push_back(
            std::vector<float>(block.begin() + first, block.begin() + first + count));
      return PackRows{&t->columns, &cells, first, t->time.get(), t->rate, t->rows};
    };
    auto o = bufferOf({field("x", {col("x")})}, GpuPacking::Tight);
    o.extent = GpuExtent::From;
    o.windowRows = 4;
    Table middle, last;
    const auto rows = rowsOf(12, 10, middle);
    const auto r = resolveOutput(o, rows);
    CHECK(packOutput(rows, 12, 10, r).elements == 10);
    const auto end = packOutput(rowsOf(20, 10, last), 20, 10, r);
    CHECK(end.elements == 14);
    CHECK(at<float>(end.bytes, 9 * 4, 1)[0] == float(2.9));
    CHECK(bits(at<float>(end.bytes, 10 * 4, 1)[0]) == 0x7fc00000u);
    // Around the playhead, the window and as many rows again each side
    CHECK(streamCoverage(GpuExtent::From, 5000, 1000, 100000) == RowSpan{3996, 7002});
    CHECK(streamCoverage(GpuExtent::From, 99990, 1000, 100000) == RowSpan{98988, 100000});
  }
  SECTION("points from the row playing")
  {
    const auto t = namedTable({"x", "y"}, 8, {{5, 1}});
    auto o = pointsOf({"x", "y"});
    o.extent = GpuExtent::From;
    const auto g = pack(*t, o);
    // A geometry holds its vertices only
    CHECK(g.vertexCount() == 7);
    const auto from = [&](int64_t p, int64_t n) {
      return drawRange(g, extentRows(GpuExtent::From, p, n, t->rows));
    };
    CHECK(from(-1, 3) == DrawRange{0, 3, {}});
    CHECK(from(2, 3) == DrawRange{2, 3, {}});
    // Rows 4 to 6, row 5 missing: vertices 4 and 5
    CHECK(from(4, 3) == DrawRange{4, 2, {}});
    // Up to the end
    CHECK(from(6, 0) == DrawRange{5, 2, {}});
    CHECK(from(7, 3) == DrawRange{6, 1, {}});
    CHECK(from(8, 3).count == 0);
  }
}
