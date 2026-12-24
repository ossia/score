// EXT_meshopt_compression: a compressed glTF loads to what the same mesh does
// uncompressed, and a stream or a header that lies is refused.
//
// The fixtures are written here with meshoptimizer's own encoders. Every
// compressed file names a second buffer without data for its views, as gltfpack
// and the extension's example do, so nothing can be read without decoding.

#include <Threedim/GltfMeshopt.hpp>
#include <Threedim/GltfParser.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{
constexpr int side = 21;
constexpr int vertex_count = side * side;

struct Grid
{
  std::vector<float> positions, normals, texcoords;
  std::vector<uint32_t> indices;
};

Grid makeGrid()
{
  Grid g;
  for(int y = 0; y < side; ++y)
    for(int x = 0; x < side; ++x)
    {
      const float u = float(x) / (side - 1), v = float(y) / (side - 1);
      const float dx = std::cos(5.f * u), dy = 0.5f * std::sin(3.f * v);
      const float inv = 1.f / std::sqrt(dx * dx + dy * dy + 1.f);
      g.positions.insert(g.positions.end(), {u, v, std::sin(5.f * u) / 5.f});
      g.normals.insert(g.normals.end(), {-dx * inv, dy * inv, inv});
      g.texcoords.insert(g.texcoords.end(), {u, 1.f - v});
    }
  for(uint32_t y = 0; y + 1 < side; ++y)
    for(uint32_t x = 0; x + 1 < side; ++x)
    {
      const uint32_t a = y * side + x, b = a + 1, c = a + side, d = c + 1;
      g.indices.insert(g.indices.end(), {a, b, c, b, d, c});
    }
  return g;
}

// One buffer view of the file, before compression.
struct View
{
  std::string mode, filter, accessor;
  std::size_t count{}, stride{};
  std::vector<unsigned char> raw, packed;

  // What the extension's object says, when a test makes it lie.
  std::size_t said_count{}, said_stride{}, said_offset{}, said_length{};
  int said_buffer{0};
};

template <typename T>
std::vector<unsigned char> bytesOf(const std::vector<T>& v)
{
  std::vector<unsigned char> out(v.size() * sizeof(T));
  std::memcpy(out.data(), v.data(), out.size());
  return out;
}

View attributeView(
    std::string accessor, std::vector<unsigned char> raw, std::size_t stride,
    std::string filter = "NONE")
{
  View v{.mode = "ATTRIBUTES", .filter = std::move(filter), .accessor = std::move(accessor)};
  v.count = raw.size() / stride;
  v.stride = stride;
  v.raw = std::move(raw);
  v.packed.resize(meshopt_encodeVertexBufferBound(v.count, stride));
  v.packed.resize(meshopt_encodeVertexBuffer(
      v.packed.data(), v.packed.size(), v.raw.data(), v.count, stride));
  return v;
}

template <typename T>
View indexView(const std::vector<uint32_t>& indices, bool triangles)
{
  View v{.mode = triangles ? "TRIANGLES" : "INDICES", .filter = "NONE"};
  v.accessor = std::string(R"("componentType":)") + (sizeof(T) == 2 ? "5123" : "5125")
               + R"(,"type":"SCALAR")";
  v.count = indices.size();
  v.stride = sizeof(T);
  if(triangles)
  {
    v.packed.resize(meshopt_encodeIndexBufferBound(v.count, vertex_count));
    v.packed.resize(meshopt_encodeIndexBuffer(
        v.packed.data(), v.packed.size(), indices.data(), v.count));
    // The codec keeps the triangles but may turn them: the reference file gets
    // the same order.
    std::vector<T> turned(v.count);
    REQUIRE(
        meshopt_decodeIndexBuffer(
            turned.data(), v.count, sizeof(T), v.packed.data(), v.packed.size())
        == 0);
    v.raw = bytesOf(turned);
  }
  else
  {
    v.packed.resize(meshopt_encodeIndexSequenceBound(v.count, vertex_count));
    v.packed.resize(meshopt_encodeIndexSequence(
        v.packed.data(), v.packed.size(), indices.data(), v.count));
    v.raw = bytesOf(std::vector<T>(indices.begin(), indices.end()));
  }
  return v;
}

const std::string float3 = R"("componentType":5126,"type":"VEC3")";
const std::string position3 = float3 + R"(,"min":[0,0,-1],"max":[1,1,1])";
const std::string float2 = R"("componentType":5126,"type":"VEC2")";

// The four views: position, normal, texture coordinates, indices.
std::vector<View> floatViews(const Grid& g)
{
  return {
      attributeView(position3, bytesOf(g.positions), 12),
      attributeView(float3, bytesOf(g.normals), 12),
      attributeView(float2, bytesOf(g.texcoords), 8),
      indexView<uint16_t>(g.indices, true)};
}

void say(View& v)
{
  v.said_count = v.count;
  v.said_stride = v.stride;
  v.said_length = v.packed.size();
}

std::string write(const QTemporaryDir& dir, const std::string& name, const void* data, std::size_t size)
{
  const auto path = dir.filePath(QString::fromStdString(name)).toStdString();
  std::ofstream f{path, std::ios::binary | std::ios::trunc};
  f.write(static_cast<const char*>(data), std::streamsize(size));
  return path;
}

std::string writeGltf(
    const QTemporaryDir& dir, const std::vector<View>& views, bool compressed,
    const std::string& extension = "EXT_meshopt_compression")
{
  std::vector<unsigned char> bin;
  std::size_t fallback = 0;
  std::string buffer_views, accessors;
  for(const View& v : views)
  {
    while(bin.size() % 4)
      bin.push_back(0);
    const auto& bytes = compressed ? v.packed : v.raw;
    if(!buffer_views.empty())
    {
      buffer_views += ',';
      accessors += ',';
    }
    const auto n = [](std::size_t i) { return std::to_string(i); };
    buffer_views += R"({"buffer":)" + n(compressed ? 1 : 0) + R"(,"byteOffset":)"
                    + n(compressed ? fallback : bin.size()) + R"(,"byteLength":)"
                    + n(v.raw.size());
    if(v.mode == "ATTRIBUTES")
      buffer_views += R"(,"byteStride":)" + n(v.stride);
    if(compressed)
      buffer_views += R"(,"extensions":{")" + extension + R"(":{"buffer":)"
                      + std::to_string(v.said_buffer) + R"(,"byteOffset":)"
                      + n(bin.size() + v.said_offset) + R"(,"byteLength":)"
                      + n(v.said_length) + R"(,"byteStride":)" + n(v.said_stride)
                      + R"(,"count":)" + n(v.said_count) + R"(,"mode":")" + v.mode
                      + R"(","filter":")" + v.filter + R"("}})";
    buffer_views += '}';
    accessors += R"({"bufferView":)"
                 + n(std::size_t(&v - views.data())) + R"(,"count":)" + n(v.count) + ','
                 + v.accessor + '}';
    bin.insert(bin.end(), bytes.begin(), bytes.end());
    fallback += (v.raw.size() + 3) / 4 * 4;
  }

  const std::string name = compressed ? "compressed" : "plain";
  write(dir, name + ".bin", bin.data(), bin.size());
  std::string json = R"({"asset":{"version":"2.0"},)";
  if(compressed)
    json += R"("extensionsUsed":["KHR_mesh_quantization",")" + extension
            + R"("],"extensionsRequired":["KHR_mesh_quantization",")" + extension
            + R"("],)";
  else
    json += R"("extensionsUsed":["KHR_mesh_quantization"],)"
            R"("extensionsRequired":["KHR_mesh_quantization"],)";
  json += R"("scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
          R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,)"
          R"("TEXCOORD_0":2},"indices":3}]}],"buffers":[{"uri":")"
          + name + R"(.bin","byteLength":)" + std::to_string(bin.size()) + '}';
  if(compressed)
    json += R"(,{"byteLength":)" + std::to_string(fallback) + R"(,"extensions":{")"
            + extension + R"(":{"fallback":true}}})";
  json += R"(],"bufferViews":[)" + buffer_views + R"(],"accessors":[)" + accessors + "]}";
  return write(dir, name + ".gltf", json.data(), json.size());
}

std::shared_ptr<const ossia::scene_state> load(const std::string& path)
{
  halp::text_file_view tv;
  tv.filename = path;
  auto apply = Threedim::GltfParser::ins::gltf_t::process(tv);
  if(!apply)
    return {};
  Threedim::GltfParser parser;
  apply(parser);
  return parser.m_raw_state;
}

const ossia::mesh_primitive& onlyPrimitive(const ossia::scene_state& s)
{
  REQUIRE(s.roots);
  REQUIRE(s.roots->size() == 1);
  for(const auto& payload : *s.roots->front()->children)
    if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      REQUIRE((*mesh)->primitives.size() == 1);
      return (*mesh)->primitives.front();
    }
  FAIL("no mesh");
  std::abort();
}

std::vector<float> stream(const ossia::mesh_primitive& p, ossia::attribute_semantic s)
{
  for(const auto& a : p.attributes)
  {
    if(a.semantic != s)
      continue;
    const auto* data
        = ossia::get_if<ossia::buffer_data>(&p.vertex_buffers[a.buffer_index]->resource);
    REQUIRE(data);
    REQUIRE(a.byte_offset == 0);
    const std::size_t n = p.vertex_count * (a.byte_stride / sizeof(float));
    REQUIRE(int64_t(n * sizeof(float)) <= data->byte_size);
    const auto* f = static_cast<const float*>(data->data.get());
    return {f, f + n};
  }
  return {};
}

std::vector<uint32_t> indicesOf(const ossia::mesh_primitive& p)
{
  REQUIRE(p.index_buffer);
  REQUIRE(p.index_type == ossia::index_format::uint32);
  const auto* data = ossia::get_if<ossia::buffer_data>(&p.index_buffer->resource);
  REQUIRE(data);
  REQUIRE(int64_t(p.index_count * sizeof(uint32_t)) <= data->byte_size);
  const auto* i = static_cast<const uint32_t*>(data->data.get());
  return {i, i + p.index_count};
}

void checkSameMesh(const ossia::scene_state& a, const ossia::scene_state& b)
{
  const auto& p = onlyPrimitive(a);
  const auto& q = onlyPrimitive(b);
  CHECK(p.vertex_count == vertex_count);
  CHECK(q.vertex_count == vertex_count);
  CHECK(indicesOf(p).size() == 6 * (side - 1) * (side - 1));
  CHECK(indicesOf(p) == indicesOf(q));
  REQUIRE(p.attributes.size() == q.attributes.size());
  for(const auto& attr : p.attributes)
  {
    CAPTURE(int(attr.semantic));
    CHECK(!stream(p, attr.semantic).empty());
    CHECK(stream(p, attr.semantic) == stream(q, attr.semantic));
  }
}
}

TEST_CASE("a meshopt-compressed glTF is the mesh it was made from", "[threedim][gltf][meshopt]")
{
  const Grid grid = makeGrid();

  for(const std::string extension :
      {"EXT_meshopt_compression", "KHR_meshopt_compression"})
    for(const bool triangles : {true, false})
      for(const bool wide : {true, false})
      {
        CAPTURE(extension, triangles, wide);
        QTemporaryDir dir;
        auto views = floatViews(grid);
        views[3] = wide ? indexView<uint32_t>(grid.indices, triangles)
                        : indexView<uint16_t>(grid.indices, triangles);
        for(auto& v : views)
          say(v);

        const auto plain = load(writeGltf(dir, views, false));
        const auto compressed = load(writeGltf(dir, views, true, extension));
        REQUIRE(plain);
        REQUIRE(compressed);
        checkSameMesh(*plain, *compressed);
        CHECK(
            stream(
                onlyPrimitive(*compressed), ossia::attribute_semantic::position)
            == grid.positions);
      }
}

TEST_CASE("meshopt filters and KHR_mesh_quantization", "[threedim][gltf][meshopt]")
{
  const Grid grid = makeGrid();

  // Positions as normalized 16-bit integers (all of the grid is in [-1, 1]).
  std::vector<int16_t> positions;
  for(int i = 0; i < vertex_count; ++i)
  {
    for(int k = 0; k < 3; ++k)
      positions.push_back(int16_t(std::lround(grid.positions[3 * i + k] * 32767.f)));
    positions.push_back(0);
  }
  // Normals through the octahedral filter, 8 bits.
  std::vector<float> normals4;
  for(int i = 0; i < vertex_count; ++i)
    normals4.insert(
        normals4.end(), {grid.normals[3 * i], grid.normals[3 * i + 1],
                         grid.normals[3 * i + 2], 0.f});
  std::vector<int8_t> octahedral(vertex_count * 4);
  meshopt_encodeFilterOct(octahedral.data(), vertex_count, 4, 8, normals4.data());
  // Texture coordinates through the exponential one.
  std::vector<uint32_t> exponential(vertex_count * 2);
  meshopt_encodeFilterExp(
      exponential.data(), vertex_count, 8, 15, grid.texcoords.data(),
      meshopt_EncodeExpSeparate);

  std::vector<View> views{
      attributeView(
          R"("componentType":5122,"normalized":true,"type":"VEC3",)"
          R"("min":[0,0,-32767],"max":[32767,32767,32767])",
          bytesOf(positions), 8),
      attributeView(
          R"("componentType":5120,"normalized":true,"type":"VEC3")",
          bytesOf(octahedral), 4, "OCTAHEDRAL"),
      attributeView(float2, bytesOf(exponential), 8, "EXPONENTIAL"),
      indexView<uint16_t>(grid.indices, true)};
  for(auto& v : views)
    say(v);

  QTemporaryDir dir;
  const auto scene = load(writeGltf(dir, views, true));
  REQUIRE(scene);
  const auto& p = onlyPrimitive(*scene);
  REQUIRE(p.vertex_count == vertex_count);

  const auto furthest = [&](ossia::attribute_semantic s, const std::vector<float>& ref) {
    const auto got = stream(p, s);
    REQUIRE(got.size() == ref.size());
    float d = 0.f;
    for(std::size_t i = 0; i < ref.size(); ++i)
      d = std::max(d, std::abs(got[i] - ref[i]));
    return d;
  };
  CHECK(furthest(ossia::attribute_semantic::position, grid.positions) < 1.f / 32767.f);
  CHECK(furthest(ossia::attribute_semantic::normal, grid.normals) < 2.5f / 127.f);
  CHECK(furthest(ossia::attribute_semantic::texcoord0, grid.texcoords) < 1e-4f);
}

TEST_CASE("meshopt streams have the count of the positions", "[threedim][gltf][meshopt][malformed]")
{
  const Grid grid = makeGrid();
  using sem = ossia::attribute_semantic;
  for(const int count : {1, vertex_count - 1, vertex_count, vertex_count + 100})
  {
    CAPTURE(count);
    auto views = floatViews(grid);
    auto normals = grid.normals, texcoords = grid.texcoords;
    normals.resize(std::size_t(count) * 3, 0.5f);
    texcoords.resize(std::size_t(count) * 2, 0.5f);
    views[1] = attributeView(float3, bytesOf(normals), 12);
    views[2] = attributeView(float2, bytesOf(texcoords), 8);
    for(auto& v : views)
      say(v);

    QTemporaryDir dir;
    const auto plain = load(writeGltf(dir, views, false));
    const auto compressed = load(writeGltf(dir, views, true));
    REQUIRE(plain);
    REQUIRE(compressed);

    // Shorter normals are left out, and flat ones made in their place.
    const auto& p = onlyPrimitive(*plain);
    const auto& q = onlyPrimitive(*compressed);
    CHECK(q.vertex_count == p.vertex_count);
    CHECK(indicesOf(q) == indicesOf(p));
    REQUIRE(q.attributes.size() == p.attributes.size());
    for(const auto& attr : p.attributes)
      CHECK(stream(q, attr.semantic) == stream(p, attr.semantic));

    CHECK(stream(q, sem::normal).size() == std::size_t(q.vertex_count) * 3);
    const auto uv = std::find_if(q.attributes.begin(), q.attributes.end(), [](const auto& a) {
      return a.semantic == sem::texcoord0;
    });
    CHECK((uv != q.attributes.end()) == (count >= vertex_count));
    if(count >= vertex_count)
    {
      CHECK(q.vertex_count == vertex_count);
      CHECK(stream(q, sem::normal) == grid.normals);
      CHECK(stream(q, sem::texcoord0) == grid.texcoords);
    }
  }
}

TEST_CASE("a meshopt view that lies is refused", "[threedim][gltf][meshopt][malformed]")
{
  auto good = floatViews(makeGrid());
  for(auto& v : good)
    say(v);
  QTemporaryDir dir;
  REQUIRE(load(writeGltf(dir, good, true)));

  const auto refused = [&](int view, auto&& change) {
    auto views = good;
    change(views[view]);
    return !load(writeGltf(dir, views, true));
  };

  for(const int view : {0, 3})
  {
    CAPTURE(view);
    CHECK(refused(view, [](View& v) { v.said_count = 0; }));
    CHECK(refused(view, [](View& v) { v.said_count += 3000; }));
    CHECK(refused(view, [](View& v) { v.said_count = SIZE_MAX / 2; }));
    CHECK(refused(view, [](View& v) { v.said_count = std::size_t(3) << 40; }));
    CHECK(refused(view, [](View& v) { v.said_stride = 0; }));
    CHECK(refused(view, [](View& v) { v.said_stride = 3; }));
    CHECK(refused(view, [](View& v) { v.said_stride = 1024; }));
    CHECK(refused(view, [](View& v) { v.said_buffer = 1; })); // the one without data
    CHECK(refused(view, [](View& v) { v.said_buffer = 7; }));
    CHECK(refused(view, [](View& v) { v.said_length = 0; }));
    CHECK(refused(view, [](View& v) { v.said_length = SIZE_MAX / 4; }));
    CHECK(refused(view, [](View& v) { v.said_offset = std::size_t(1) << 40; }));
    CHECK(refused(view, [](View& v) { v.said_offset = SIZE_MAX / 4; }));
    CHECK(refused(view, [](View& v) { v.packed[0] ^= 0x55; })); // the codec's header
    // Another codec than the stream's
    CHECK(refused(view, [](View& v) {
      v.mode = v.mode == "TRIANGLES" ? "INDICES" : "TRIANGLES";
    }));
  }
  CHECK(refused(3, [](View& v) { v.said_count += 1; }));
  CHECK(refused(3, [](View& v) { v.filter = "OCTAHEDRAL"; }));
  CHECK(refused(0, [](View& v) { v.filter = "QUATERNION"; }));
  CHECK(refused(0, [](View& v) { v.filter = "OCTAHEDRAL"; }));

  // Cut short, at every length.
  for(const int view : {0, 3})
  {
    int loaded = 0;
    for(std::size_t length = 1; length < good[view].packed.size(); length += 7)
      loaded += !refused(view, [&](View& v) { v.said_length = length; });
    CHECK(loaded == 0);
  }
}

TEST_CASE("only the meshopt views that are read are decoded", "[threedim][gltf][meshopt]")
{
  static constexpr std::size_t count = 100, stride = 16, views = 5;
  const auto packed
      = attributeView({}, std::vector<unsigned char>(count * stride), stride).packed;
  const auto make = [&](std::size_t used) {
    fastgltf::Asset asset;
    fastgltf::sources::Array bytes{fastgltf::StaticVector<std::byte>(packed.size())};
    std::memcpy(bytes.bytes.data(), packed.data(), packed.size());
    asset.buffers.emplace_back();
    asset.buffers.back().byteLength = packed.size();
    asset.buffers.back().data = std::move(bytes);
    for(std::size_t i = 0; i < views; i++)
    {
      auto& view = asset.bufferViews.emplace_back();
      view.bufferIndex = 0;
      view.byteLength = count * stride;
      view.meshoptCompression = std::make_unique<fastgltf::CompressedBufferView>();
      auto& c = *view.meshoptCompression;
      c.bufferIndex = 0;
      c.byteOffset = 0;
      c.byteLength = packed.size();
      c.count = count;
      c.mode = fastgltf::MeshoptCompressionMode::Attributes;
      c.filter = fastgltf::MeshoptCompressionFilter::None;
      c.byteStride = stride;
      if(i < used)
        asset.accessors.emplace_back().bufferViewIndex = i;
    }
    return asset;
  };

  auto some = make(3);
  CHECK(Threedim::decodeMeshoptViews(some));
  CHECK(some.buffers.size() == 1 + 3);
  CHECK(!some.bufferViews[2].meshoptCompression);
  CHECK(some.bufferViews[3].meshoptCompression);
}

TEST_CASE("a damaged meshopt stream does not crash", "[threedim][gltf][meshopt][malformed]")
{
  auto good = floatViews(makeGrid());
  for(auto& v : good)
    say(v);
  QTemporaryDir dir;

  // A stream that still decodes gives other values, never another size.
  uint32_t state = 12345;
  const auto random = [&] {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
  };
  for(int round = 0; round < 400; ++round)
  {
    auto views = good;
    auto& bytes = views[round % 4].packed;
    for(int k = 0; k <= round % 5; ++k)
      bytes[random() % bytes.size()] = (unsigned char)(random());
    const auto scene = load(writeGltf(dir, views, true));
    if(!scene || !scene->roots || scene->roots->front()->children->size() < 2)
      continue;
    const auto& p = onlyPrimitive(*scene);
    CHECK(p.vertex_count == vertex_count);
  }
}
