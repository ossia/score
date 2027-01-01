// glTF and GLB load — CPU loader half only (the render half lives
// elsewhere). Covers glTF/GLB against a real-world asset.
//
// Entry point under test — the exact static the avnd runtime calls
// (pattern: tests/unit/ThreedimLoaderTest.cpp):
//
//   Threedim::GltfParser::ins::gltf_t::process(file_type tv)
//     GltfParser.cpp:1067-1072  empty filename / missing file -> {}
//     GltfParser.cpp:1099       fastgltf::Options::LoadExternalBuffers
//     GltfParser.cpp:1108-1109  loadGltf(gltfFile, path.parent_path(), ...)
//                               -- external .bin URIs resolve relative to the
//                               DOCUMENT, not the process CWD (case (d))
//     GltfParser.cpp:683        vertex_count = POSITION accessor count
//     GltfParser.cpp:699-720    COLOR_0: vec4 passed through, vec3 padded to
//                               RGBA with alpha = 1 (case (b))
//     GltfParser.cpp:887        colors wired as attribute_semantic::color0,
//                               vertex_format::float4
//
// Cases:
//  (a) Box.glb (Khronos glTF-Sample-Assets) yields ONE mesh with position +
//      normal streams and exactly 24 vertices / 36 indices. Closed forms and
//      provenance in the test body; the counts are cross-checked against the
//      GLB's own JSON chunk and against the parsed index stream — not blessed
//      from loader output.
//  (b) BoxVertexColors.glb additionally yields a color0 stream (float4,
//      padded from the file's VEC3 float COLOR_0 with alpha = 1).
//  (c) a truncated .glb at EVERY byte-prefix length is rejected without a
//      crash. Fork-isolated (score_test/ForkProbe.hpp) so an aborting parser
//      is one red CHECK, not a dead suite — the fork-matrix idiom of
//      tests/unit/AssetLoaderFailure.cpp and tests/threedim/VoxelAssets.cpp.
//      Runs everywhere: the fixture is a minimal valid GLB synthesized
//      byte-for-byte below; when the real Box.glb corpus is present its full
//      prefix matrix runs too.
//  (d) a .gltf with an external .bin resolves the buffer relative to the
//      document: JSON + bin pair synthesized byte-for-byte in a
//      QTemporaryDir, loaded positions compared for exact float equality
//      with the bytes we wrote.
//
// Real assets: Box.glb / BoxVertexColors.glb are fetched (pinned URL +
// sha256, licence CC0 1.0) by
//   tests/integration/threedim-render/fetch-real-assets.sh
// into ~/ossia/threedim-assets (the script's default destination). They are
// never committed; the corpus-dependent cases SKIP when they are absent.
//
// Negative controls (each makes exactly one case red):
//  (a) drop `sp.vertex_count = uint32_t(a->count)` at GltfParser.cpp:683
//      -> the 24-vertex assertion goes red.
//  (b) drop the `get_accessor("COLOR_0")` branch at GltfParser.cpp:699-720
//      -> the color0-stream assertion goes red.
//  (c) remove the accessor-range sweep at GltfParser.cpp:1122-1127
//      -> prefixes that keep the JSON but truncate the BIN chunk can OOB-read
//      under ASAN; the forked child dies non-zero -> red.
//  (d) pass `{}` instead of `path.parent_path()` at GltfParser.cpp:1109
//      -> the external .bin no longer resolves -> red.

#include <Threedim/GltfParser.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/TextureDecodeQueue.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QImage>
#include <QTemporaryDir>

#include <score_test/ForkProbe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace
{
// ---------------------------------------------------------------------------
// Temp-file plumbing (pattern: tests/unit/AssetLoaderFailure.cpp /
// tests/threedim/GeometryLoaderFormats.cpp). One tag per process so a fixture
// cannot collide with a concurrently running copy of this executable.
// ---------------------------------------------------------------------------
const std::string& uniqueTag()
{
  static const std::string tag = std::to_string(std::random_device{}());
  return tag;
}

struct TempDir
{
  fs::path dir;
  TempDir()
  {
    dir = fs::temp_directory_path() / ("score-threedim-gltf-" + uniqueTag());
    fs::create_directories(dir);
  }
  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  std::string write(const std::string& name, std::string_view bytes) const
  {
    const auto p = dir / name;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), std::streamsize(bytes.size()));
    f.close();
    return p.string();
  }
};

template <typename T>
void put(std::string& s, T v)
{
  char buf[sizeof(T)];
  std::memcpy(buf, &v, sizeof(T));
  s.append(buf, sizeof(T));
}

std::optional<std::string> read_file(const fs::path& p)
{
  std::ifstream f(p, std::ios::binary);
  if(!f)
    return std::nullopt;
  return std::string(
      (std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// The default destination of tests/integration/threedim-render/
// fetch-real-assets.sh ("${1:-$HOME/ossia/threedim-assets}").
fs::path assets_dir()
{
  // No HOME: return an empty path so the corpus cases SKIP. Never guess a
  // home directory -- a hardcoded one sends every other machine looking in
  // somebody else's tree.
  const char* home = ::getenv("HOME");
  if(!home)
    return {};
  return fs::path{home} / "ossia" / "threedim-assets";
}

constexpr const char* fetch_hint
    = "run tests/integration/threedim-render/fetch-real-assets.sh to fetch "
      "the corpus into ~/ossia/threedim-assets";

// ---------------------------------------------------------------------------
// Driving idiom of tests/unit/ThreedimLoaderTest.cpp: process() returns an
// apply-lambda (or an empty function on rejection); applying it to a fresh
// parser instance stores the scene in m_raw_state.
// ---------------------------------------------------------------------------
std::unique_ptr<Threedim::GltfParser> load_gltf(std::string_view filename)
{
  halp::text_file_view tv;
  tv.filename = filename;
  tv.bytes = std::string_view{}; // GltfParser reads from disk (FromPath)
  auto apply = Threedim::GltfParser::ins::gltf_t::process(tv);
  if(!apply)
    return nullptr;
  auto parser = std::make_unique<Threedim::GltfParser>();
  apply(*parser);
  return parser;
}

// ---------------------------------------------------------------------------
// scene_state inspection helpers (pattern: tests/unit/ThreedimLoaderTest.cpp)
// ---------------------------------------------------------------------------
const ossia::mesh_component* find_first_mesh(const ossia::scene_node& n)
{
  if(!n.children)
    return nullptr;
  for(const auto& payload : *n.children)
  {
    if(auto* mc = ossia::get_if<ossia::mesh_component_ptr>(&payload))
      return mc->get();
    if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
      if(auto* m = find_first_mesh(**child))
        return m;
  }
  return nullptr;
}

const ossia::mesh_component* find_first_mesh(const ossia::scene_state& s)
{
  if(!s.roots)
    return nullptr;
  for(const auto& r : *s.roots)
    if(auto* m = find_first_mesh(*r))
      return m;
  return nullptr;
}

int count_meshes(const ossia::scene_node& n)
{
  int count = 0;
  if(!n.children)
    return 0;
  for(const auto& payload : *n.children)
  {
    if(ossia::get_if<ossia::mesh_component_ptr>(&payload))
      count++;
    if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
      count += count_meshes(**child);
  }
  return count;
}

int count_meshes(const ossia::scene_state& s)
{
  int count = 0;
  if(!s.roots)
    return 0;
  for(const auto& r : *s.roots)
    count += count_meshes(*r);
  return count;
}

const ossia::vertex_attribute*
find_attr(const ossia::mesh_primitive& p, ossia::attribute_semantic sem)
{
  for(const auto& a : p.attributes)
    if(a.semantic == sem)
      return &a;
  return nullptr;
}

// Resolve the CPU float pointer for an attribute (non-GPU-resident buffers).
const float*
attr_floats(const ossia::mesh_primitive& p, const ossia::vertex_attribute& a)
{
  REQUIRE(a.buffer_index < p.vertex_buffers.size());
  const auto& br = p.vertex_buffers[a.buffer_index];
  REQUIRE(br);
  const auto* bd = ossia::get_if<ossia::buffer_data>(&br->resource);
  REQUIRE(bd);
  REQUIRE(bd->data);
  return reinterpret_cast<const float*>(
      reinterpret_cast<const char*>(bd->data.get()) + a.byte_offset);
}

// Extract the JSON chunk of a GLB per glTF 2.0 spec §4.4: 12-byte header
// (magic 'glTF', version, total length), then chunk 0 header (uint32 length,
// uint32 type 'JSON') at offset 12, JSON text at offset 20. Little-endian
// reads — the same host-LE assumption the make_glb writers across this test
// suite already make.
std::optional<std::string> glb_json_chunk(const std::string& bytes)
{
  if(bytes.size() < 20)
    return std::nullopt;
  auto rd32 = [&](std::size_t off) {
    uint32_t v{};
    std::memcpy(&v, bytes.data() + off, 4);
    return v;
  };
  if(rd32(0) != 0x46546C67u) // 'glTF'
    return std::nullopt;
  const uint32_t json_len = rd32(12);
  if(rd32(16) != 0x4E4F534Au) // 'JSON'
    return std::nullopt;
  if(bytes.size() < 20 + std::size_t(json_len))
    return std::nullopt;
  return bytes.substr(20, json_len);
}

} // namespace

// ===========================================================================
// (c) fixture + fork matrix helpers — unix only (ForkProbe)
// ===========================================================================

#if defined(THREEDIM_HAS_FORK)
namespace
{
// ---------------------------------------------------------------------------
// Case (c) fixture: a minimal valid GLB, synthesized byte-for-byte per the
// glTF 2.0 spec §4.4 (Binary glTF container) — the exact layout documented
// and proven in tests/unit/AssetLoaderFailure.cpp triangle_glb(). Byte map:
//
//   offset  0  uint32 magic   = 0x46546C67            'glTF'
//   offset  4  uint32 version = 2
//   offset  8  uint32 length  = 12 + (8 + jsonLen) + (8 + binLen)
//                               == the EXACT total file size, so EVERY strict
//                               byte-prefix of the file is spec-invalid
//   offset 12  uint32 chunkLength = jsonLen (JSON padded to 4B with 0x20)
//   offset 16  uint32 chunkType   = 0x4E4F534A        'JSON'
//   offset 20  jsonLen bytes of JSON
//   then       uint32 chunkLength = binLen (zero-padded to 4B)
//              uint32 chunkType   = 0x004E4942        'BIN\0'
//              binLen bytes of binary payload
//
// BIN payload: 42 real bytes padded to 44 —
//   @0  three float3 positions (0,0,0)(1,0,0)(0,1,0)  36 bytes
//   @36 three uint16 indices 0,1,2                     6 bytes
// The JSON declares buffer 0 byteLength 42 (unpadded; the spec allows the
// BIN chunk up to 3 bytes longer), a VEC3/float POSITION accessor with the
// min/max the spec requires for POSITION, and a SCALAR/u16 index accessor.
// Validity is proven at runtime: the untruncated fixture is REQUIRE'd to
// parse before any truncation is driven.
// ---------------------------------------------------------------------------
std::string triangle_glb()
{
  std::string bin;
  const float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  const uint16_t idx[3] = {0, 1, 2};
  for(float f : pos)
    put(bin, f);
  for(uint16_t i : idx)
    put(bin, i);

  // clang-format off
  std::string json = R"({"asset":{"version":"2.0"},)"
    R"("scene":0,"scenes":[{"nodes":[0]}],)"
    R"("nodes":[{"mesh":0,"name":"tri"}],)"
    R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
    R"("buffers":[{"byteLength":42}],)"
    R"("bufferViews":[)"
      R"({"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},)"
      R"({"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],)"
    R"("accessors":[)"
      R"({"bufferView":0,"byteOffset":0,"componentType":5126,"count":3,)"
        R"("type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
      R"({"bufferView":1,"byteOffset":0,"componentType":5123,"count":3,)"
        R"("type":"SCALAR"}]})";
  // clang-format on

  while(json.size() % 4)
    json.push_back(' ');
  while(bin.size() % 4)
    bin.push_back('\0');

  std::string out;
  put<uint32_t>(out, 0x46546C67); // 'glTF'
  put<uint32_t>(out, 2);
  put<uint32_t>(out, uint32_t(12 + 8 + json.size() + 8 + bin.size()));
  put<uint32_t>(out, uint32_t(json.size()));
  put<uint32_t>(out, 0x4E4F534A); // 'JSON'
  out += json;
  put<uint32_t>(out, uint32_t(bin.size()));
  put<uint32_t>(out, 0x004E4942); // 'BIN\0'
  out += bin;
  return out;
}

} // namespace
#endif

// ===========================================================================
// (a) Box.glb — one mesh, position + normal streams, 24 vertices
// ===========================================================================

TEST_CASE(
    "glTF real asset: Box.glb yields one mesh with position+normal and "
    "exactly 24 vertices",
    "[threedim][gltf][real-assets]")
{
  const auto path = assets_dir() / "Box.glb";
  const auto bytes = read_file(path);
  if(!bytes)
    SKIP("Box.glb not present — " << fetch_hint);

  // -------------------------------------------------------------------------
  // Closed forms, with provenance:
  //
  //   vertices = 6 faces x 4 corners = 24
  //
  // A glTF vertex is a (position, normal, ...) tuple. The Khronos Box is
  // flat-shaded — one normal per face — so no cube corner can be shared
  // between faces: each of the 6 faces carries its own 4 corners.
  // Equivalently: 8 geometric corners x 3 incident faces each = 24.
  //
  //   indices = 6 faces x 2 triangles x 3 = 36
  //
  // Source: Khronos glTF-Sample-Assets, Models/Box/glTF-Binary/Box.glb
  // (URL + sha256 ed52f719... pinned in tests/integration/threedim-render/
  // fetch-real-assets.sh; licence CC0 1.0). The model's own JSON chunk
  // declares accessor 0 = SCALAR u16 "count":36 (indices), accessors 1 and 2
  // = VEC3 float "count":24 (NORMAL, POSITION), POSITION min/max
  // [-0.5,-0.5,-0.5]..[0.5,0.5,0.5] — a unit cube centred on the origin.
  //
  // Both counts are cross-checked below against the file's own JSON chunk
  // (the GLB's minified JSON contains the literal accessor declarations) and
  // against the parsed index stream (max index used == vertex_count - 1) —
  // the loader's output is not blessed as its own oracle.
  // -------------------------------------------------------------------------
  constexpr uint32_t box_vertices = 6 * 4;     // 24
  constexpr uint32_t box_indices = 6 * 2 * 3;  // 36

  const auto json = glb_json_chunk(*bytes);
  REQUIRE(json);
  // The accessor declarations, straight from the file (minified JSON).
  REQUIRE(json->find("\"count\":24") != std::string::npos);
  REQUIRE(json->find("\"count\":36") != std::string::npos);
  REQUIRE(json->find("\"POSITION\"") != std::string::npos);
  REQUIRE(json->find("\"NORMAL\"") != std::string::npos);
  // Box.glb carries no texcoords and no vertex colours.
  CHECK(json->find("\"TEXCOORD_0\"") == std::string::npos);
  CHECK(json->find("\"COLOR_0\"") == std::string::npos);

  auto parser = load_gltf(path.string());
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto& state = *parser->m_raw_state;

  // ONE mesh in the whole scene (Box.glb: root node with a Z-up->Y-up
  // matrix, one child node carrying mesh 0 with one primitive).
  REQUIRE(state.roots);
  REQUIRE(state.roots->size() == 1);
  CHECK(count_meshes(state) == 1);

  const auto* mesh = find_first_mesh(state);
  REQUIRE(mesh);
  REQUIRE(mesh->primitives.size() == 1);
  const auto& prim = mesh->primitives[0];

  CHECK(prim.vertex_count == box_vertices);
  CHECK(prim.index_count == box_indices);
  // glTF u16 indices are widened to u32 by the parser.
  CHECK(prim.index_type == ossia::index_format::uint32);
  CHECK(prim.topology == ossia::primitive_topology::triangles);

  // position + normal streams; no texcoords in the file, and tangent
  // generation needs normals + uvs, so exactly these two attributes.
  const auto* pos = find_attr(prim, ossia::attribute_semantic::position);
  const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
  REQUIRE(pos);
  REQUIRE(nrm);
  CHECK(pos->format == ossia::vertex_format::float3);
  CHECK(nrm->format == ossia::vertex_format::float3);
  CHECK(find_attr(prim, ossia::attribute_semantic::texcoord0) == nullptr);
  CHECK(find_attr(prim, ossia::attribute_semantic::tangent) == nullptr);
  CHECK(find_attr(prim, ossia::attribute_semantic::color0) == nullptr);
  CHECK(prim.attributes.size() == 2);
  // Non-interleaved on our side: one buffer per attribute (the file itself
  // interleaves POSITION and NORMAL in one byteStride-12 bufferView; the
  // parser decodes to separate streams).
  CHECK(prim.vertex_buffers.size() == 2);

  // AABB from the POSITION stream: the file's declared min/max, exactly
  // (+-0.5 is exactly representable, and the parser recomputes the AABB by
  // walking the same decoded floats).
  CHECK(prim.bounds.min[0] == -0.5f);
  CHECK(prim.bounds.min[1] == -0.5f);
  CHECK(prim.bounds.min[2] == -0.5f);
  CHECK(prim.bounds.max[0] == 0.5f);
  CHECK(prim.bounds.max[1] == 0.5f);
  CHECK(prim.bounds.max[2] == 0.5f);

  // Index-stream cross-check of the vertex count: 36 u32 indices whose used
  // range is exactly [0, 23] — so 24 is what the file itself indexes, not
  // just what the loader happened to output.
  REQUIRE(prim.index_buffer);
  const auto* ibd
      = ossia::get_if<ossia::buffer_data>(&prim.index_buffer->resource);
  REQUIRE(ibd);
  REQUIRE(ibd->byte_size == int64_t(box_indices * sizeof(uint32_t)));
  const uint32_t* idx = reinterpret_cast<const uint32_t*>(ibd->data.get());
  uint32_t min_idx = idx[0], max_idx = idx[0];
  for(uint32_t i = 0; i < box_indices; i++)
  {
    min_idx = std::min(min_idx, idx[i]);
    max_idx = std::max(max_idx, idx[i]);
  }
  CHECK(min_idx == 0);
  CHECK(max_idx == box_vertices - 1);
}

// ===========================================================================
// (b) BoxVertexColors.glb — additionally a color0 stream
// ===========================================================================

TEST_CASE(
    "glTF real asset: BoxVertexColors.glb additionally yields a color0 "
    "stream",
    "[threedim][gltf][real-assets]")
{
  const auto path = assets_dir() / "BoxVertexColors.glb";
  const auto bytes = read_file(path);
  if(!bytes)
    SKIP("BoxVertexColors.glb not present — " << fetch_hint);

  // Same box topology as case (a): 6 x 4 = 24 vertices, 6 x 2 x 3 = 36
  // indices (provenance there). This model's JSON chunk declares FOUR
  // accessors: SCALAR u16 count 36 (indices) and three VEC3 float count 24 —
  // POSITION (min/max [0,0,0]..[1,1,1]), NORMAL, and COLOR_0 as VEC3 FLOAT.
  // Source: Khronos glTF-Sample-Assets, Models/BoxVertexColors/glTF-Binary/
  // BoxVertexColors.glb (sha256 9c48227f... pinned in fetch-real-assets.sh).
  //
  // COLOR_0 being VEC3 in the file pins the parser's RGBA padding path
  // (GltfParser.cpp:704-719): the stream must surface as float4 with
  // alpha == 1 for every vertex.
  constexpr uint32_t box_vertices = 6 * 4;    // 24
  constexpr uint32_t box_indices = 6 * 2 * 3; // 36

  const auto json = glb_json_chunk(*bytes);
  REQUIRE(json);
  REQUIRE(json->find("\"COLOR_0\"") != std::string::npos);
  REQUIRE(json->find("\"count\":24") != std::string::npos);
  REQUIRE(json->find("\"count\":36") != std::string::npos);

  auto parser = load_gltf(path.string());
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto& state = *parser->m_raw_state;

  CHECK(count_meshes(state) == 1);
  const auto* mesh = find_first_mesh(state);
  REQUIRE(mesh);
  REQUIRE(mesh->primitives.size() == 1);
  const auto& prim = mesh->primitives[0];

  CHECK(prim.vertex_count == box_vertices);
  CHECK(prim.index_count == box_indices);

  const auto* pos = find_attr(prim, ossia::attribute_semantic::position);
  const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
  const auto* c0 = find_attr(prim, ossia::attribute_semantic::color0);
  REQUIRE(pos);
  REQUIRE(nrm);
  REQUIRE(c0); // negative control: drop GltfParser.cpp:699-720 -> red here
  CHECK(prim.attributes.size() == 3);
  CHECK(prim.vertex_buffers.size() == 3);

  // VEC3 float colours padded to RGBA (GltfParser.cpp:709-716).
  CHECK(c0->format == ossia::vertex_format::float4);
  const float* cols = attr_floats(prim, *c0);
  for(uint32_t v = 0; v < box_vertices; v++)
  {
    INFO("vertex " << v);
    CHECK(cols[v * 4 + 3] == 1.0f); // padded alpha
    // The file declares COLOR_0 min [0,0,0] / max [1,1,1]; every decoded
    // component must sit in that range.
    for(int comp = 0; comp < 3; comp++)
    {
      CHECK(cols[v * 4 + comp] >= 0.0f);
      CHECK(cols[v * 4 + comp] <= 1.0f);
    }
  }
  // First vertex colour, exactly as stored in the BIN chunk: (0, 0, 0);
  // second vertex (1, 0, 0). Byte-verified against the shipped asset.
  CHECK(cols[0] == 0.0f);
  CHECK(cols[1] == 0.0f);
  CHECK(cols[2] == 0.0f);
  CHECK(cols[4] == 1.0f);
  CHECK(cols[5] == 0.0f);
  CHECK(cols[6] == 0.0f);

  // Position bounds: this box spans [0,1]^3 (unlike Box.glb's +-0.5).
  CHECK(prim.bounds.min[0] == 0.0f);
  CHECK(prim.bounds.min[1] == 0.0f);
  CHECK(prim.bounds.min[2] == 0.0f);
  CHECK(prim.bounds.max[0] == 1.0f);
  CHECK(prim.bounds.max[1] == 1.0f);
  CHECK(prim.bounds.max[2] == 1.0f);
}

// ===========================================================================
// (c) truncated .glb at EVERY prefix length — rejected, no crash
// ===========================================================================

#if defined(THREEDIM_HAS_FORK)
namespace
{
// Child body: a strict byte-prefix of a valid GLB must be rejected outright.
// The GLB header's `length` field declares the exact total file size, so any
// prefix is spec-invalid; and even a prefix keeping the whole JSON chunk
// leaves buffer 0 without its BIN chunk data, which fastgltf validation
// refuses. abort() on acceptance so the forked parent sees non-survival;
// crashes (signal or sanitizer exit) also read as non-survival.
void reject_or_abort(std::string_view path)
{
  halp::text_file_view tv;
  tv.filename = path;
  tv.bytes = std::string_view{};
  if(Threedim::GltfParser::ins::gltf_t::process(tv))
    std::abort();
}

void glb_truncation_matrix(const char* filename, const std::string& good)
{
  TempDir tmp;

  // The untruncated fixture must parse: otherwise the truncations prove
  // nothing.
  {
    const auto path = tmp.write(filename, good);
    auto parser = load_gltf(path);
    INFO("full fixture " << filename << " (" << good.size() << " bytes)");
    REQUIRE(parser);
    REQUIRE(parser->m_raw_state);
  }

  // Every prefix, n = 0 (empty file) .. size-1.
  threedim_test::survives_each(
      good.size(),
      [&](std::size_t n) {
        reject_or_abort(tmp.write(filename, std::string_view(good).substr(0, n)));
      },
      [&](std::size_t n, bool ok) {
        INFO(
            filename << " truncated to " << n << " of " << good.size()
                     << " bytes");
        CHECK(ok);
      });
}
} // namespace

TEST_CASE(
    "a .glb truncated at every prefix length is rejected without a crash",
    "[threedim][gltf][malformed][truncation]")
{
  SECTION("synthesized minimal GLB (runs everywhere)")
  {
    glb_truncation_matrix("tri.glb", triangle_glb());
  }
  SECTION("real Box.glb (when the corpus is fetched)")
  {
    const auto bytes = read_file(assets_dir() / "Box.glb");
    if(!bytes)
      SKIP("Box.glb not present — " << fetch_hint);
    glb_truncation_matrix("Box.glb", *bytes);
  }
}
#endif

// ===========================================================================
// (d) .gltf with an external .bin — resolved relative to the DOCUMENT
// ===========================================================================

TEST_CASE(
    "a .gltf resolves its external .bin relative to the document, not the "
    "CWD",
    "[threedim][gltf]")
{
  // GltfParser.cpp:1108-1109 hands fastgltf `path.parent_path()` as the base
  // directory, with Options::LoadExternalBuffers (GltfParser.cpp:1099). The
  // fixture puts the .bin in a subdirectory NEXT TO the document and refers
  // to it with the relative URI "data/tri.bin"; the test never chdir()s, so
  // resolution against the CWD would not find the file.
  QTemporaryDir tdir;
  REQUIRE(tdir.isValid());
  const fs::path root = fs::path(tdir.path().toStdString());
  fs::create_directories(root / "data");

  // The .bin, byte for byte: three float3 positions then three u16 indices,
  // 42 bytes. Every float below is exactly representable in binary32, and
  // the loader hands back the decoded IEEE bytes unchanged — so the
  // comparisons at the end are EXACT equality, not Approx.
  const float px[9] = {0.25f, -1.5f, 3.75f, 1.0f, 2.0f, -0.5f,
                       -2.25f, 0.125f, 8.5f};
  std::string bin;
  for(float f : px)
    put(bin, f);
  const uint16_t idx[3] = {0, 1, 2};
  for(uint16_t i : idx)
    put(bin, i);
  REQUIRE(bin.size() == 42);
  {
    std::ofstream f(root / "data" / "tri.bin", std::ios::binary);
    f.write(bin.data(), std::streamsize(bin.size()));
  }

  // min/max computed from the nine floats above, per component — glTF
  // requires them on POSITION accessors.
  // clang-format off
  const std::string json = R"({
"asset":{"version":"2.0"},
"scene":0,
"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0,"name":"tri"}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
"buffers":[{"byteLength":42,"uri":"data/tri.bin"}],
"bufferViews":[
 {"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},
 {"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],
"accessors":[
 {"bufferView":0,"byteOffset":0,"componentType":5126,"count":3,"type":"VEC3","min":[-2.25,-1.5,-0.5],"max":[1.0,2.0,8.5]},
 {"bufferView":1,"byteOffset":0,"componentType":5123,"count":3,"type":"SCALAR"}]
})";
  // clang-format on
  const fs::path doc = root / "model.gltf";
  {
    std::ofstream f(doc, std::ios::binary);
    f.write(json.data(), std::streamsize(json.size()));
  }

  SECTION("the buffer resolves and the positions are byte-exact")
  {
    auto parser = load_gltf(doc.string());
    REQUIRE(parser); // negative control: pass {} instead of
                     // path.parent_path() at GltfParser.cpp:1109 -> red
    REQUIRE(parser->m_raw_state);

    const auto* mesh = find_first_mesh(*parser->m_raw_state);
    REQUIRE(mesh);
    REQUIRE(mesh->primitives.size() == 1);
    const auto& prim = mesh->primitives[0];
    CHECK(prim.vertex_count == 3);
    CHECK(prim.index_count == 3);
    CHECK(prim.attributes.size() == 2); // POSITION, and the flat normals

    const auto* pos = find_attr(prim, ossia::attribute_semantic::position);
    REQUIRE(pos);
    const float* p = attr_floats(prim, *pos);
    for(int i = 0; i < 9; i++)
    {
      INFO("float " << i);
      CHECK(p[i] == px[i]); // exact — these are the bytes we wrote
    }

    // Indices came from the same external .bin, widened to u32.
    REQUIRE(prim.index_buffer);
    const auto* ibd
        = ossia::get_if<ossia::buffer_data>(&prim.index_buffer->resource);
    REQUIRE(ibd);
    const uint32_t* ix = reinterpret_cast<const uint32_t*>(ibd->data.get());
    CHECK(ix[0] == 0);
    CHECK(ix[1] == 1);
    CHECK(ix[2] == 2);
  }

  SECTION("control: the same document with a missing .bin is rejected")
  {
    // Proves the success half really depended on resolving OUR .bin: with
    // the target file absent the parser must reject, not zero-fill.
    auto broken = json;
    const auto at = broken.find("data/tri.bin");
    REQUIRE(at != std::string::npos);
    broken.replace(at, std::strlen("data/tri.bin"), "data/gone.bin");
    const fs::path doc2 = root / "broken.gltf";
    {
      std::ofstream f(doc2, std::ios::binary);
      f.write(broken.data(), std::streamsize(broken.size()));
    }
    CHECK_FALSE(load_gltf(doc2.string()));
  }
}

TEST_CASE(
    "a glTF whose external images are partly missing loads without them",
    "[threedim][gltf][images]")
{
  // A model with some of its textures missing still loads its geometry and
  // the textures that are there.
  QTemporaryDir tdir;
  REQUIRE(tdir.isValid());
  const fs::path root = fs::path(tdir.path().toStdString()) / "scene";
  REQUIRE(fs::create_directories(root));

  std::string bin;
  for(float f : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f})
    put(bin, f);
  {
    std::ofstream f(root / "tri.bin", std::ios::binary);
    f.write(bin.data(), std::streamsize(bin.size()));
  }
  QImage present(2, 2, QImage::Format_RGBA8888);
  present.fill(Qt::yellow);
  REQUIRE(present.save(QString::fromStdString((root / "present.png").string())));
  // Out of the folder of the glTF
  REQUIRE(present.save(tdir.filePath("textures.png")));
  {
    std::ofstream f(root / "empty.png", std::ios::binary);
  }

  // clang-format off
  const std::string json = R"({
"asset":{"version":"2.0"},
"scene":0,
"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":2}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":3}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":4}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":5}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":6}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":7}}}],
"textures":[{"source":0},{"source":1},{"source":2},{"source":3},{"source":4},{"source":5},{"source":6},{"source":7}],
"images":[{"uri":"present.png"},{"uri":"missing.png"},{"uri":"empty.png"},{"uri":"http://example.invalid/far.png"},{"uri":"../textures.png"},{"uri":")"
    + tdir.filePath("textures.png").toStdString()
    + R"("},{"uri":"/nowhere/tex/present.png"},{"uri":"C:/nowhere/present.png"}],
"buffers":[{"byteLength":36,"uri":"tri.bin"}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962}],
"accessors":[
 {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]
})";
  // clang-format on
  const fs::path doc = root / "model.gltf";
  {
    std::ofstream f(doc, std::ios::binary);
    f.write(json.data(), std::streamsize(json.size()));
  }

  auto parser = load_gltf(doc.string());
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  REQUIRE(find_first_mesh(*parser->m_raw_state));
  REQUIRE(parser->m_raw_state->materials);
  const auto& mats = *parser->m_raw_state->materials;
  REQUIRE(mats.size() == 8);

  // The images that are there are read in memory, as the whole file was.
  for(int i : {0, 4, 5, 6, 7})
  {
    const auto& found = mats[i]->base_color_texture.source;
    REQUIRE(found);
    REQUIRE(found->embedded_data);
    const QByteArray bytes(
        reinterpret_cast<const char*>(found->embedded_data->data()),
        qsizetype(found->embedded_data->size()));
    CHECK(QImage::fromData(bytes).size() == QSize(2, 2));
  }

  // The missing one has nothing to decode; neither have an empty file and
  // a remote one.
  for(int i : {1, 2, 3})
  {
    const auto& lost = mats[i]->base_color_texture.source;
    CHECK((!lost || !lost->embedded_data || lost->embedded_data->empty()));
  }
}


TEST_CASE(
    "a glTF material keeps its normal scale and occlusion strength",
    "[threedim][gltf][material]")
{
  // normalTexture.scale, occlusionTexture.strength and the clearcoat
  // extension's clearcoatNormalTexture.scale reach the material_component.
  // The second material declares none of them and keeps the spec defaults.
  QTemporaryDir tdir;
  REQUIRE(tdir.isValid());
  const fs::path root = fs::path(tdir.path().toStdString());

  std::string bin;
  for(float f : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f})
    put(bin, f);
  {
    std::ofstream f(root / "tri.bin", std::ios::binary);
    f.write(bin.data(), std::streamsize(bin.size()));
  }
  QImage img(2, 2, QImage::Format_RGBA8888);
  img.fill(QColor(128, 128, 255));
  REQUIRE(img.save(QString::fromStdString((root / "n.png").string())));

  // clang-format off
  const std::string json = R"({
"asset":{"version":"2.0"},
"extensionsUsed":["KHR_materials_clearcoat"],
"scene":0,
"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[
 {"normalTexture":{"index":0,"scale":0.625},
  "occlusionTexture":{"index":0,"strength":0.25},
  "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1.0,
    "clearcoatNormalTexture":{"index":0,"scale":0.375}}}},
 {"normalTexture":{"index":0},
  "occlusionTexture":{"index":0},
  "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1.0,
    "clearcoatNormalTexture":{"index":0}}}}],
"textures":[{"source":0}],
"images":[{"uri":"n.png"}],
"buffers":[{"byteLength":36,"uri":"tri.bin"}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962}],
"accessors":[
 {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]
})";
  // clang-format on
  const fs::path doc = root / "model.gltf";
  {
    std::ofstream f(doc, std::ios::binary);
    f.write(json.data(), std::streamsize(json.size()));
  }

  auto parser = load_gltf(doc.string());
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  REQUIRE(parser->m_raw_state->materials);
  const auto& mats = *parser->m_raw_state->materials;
  REQUIRE(mats.size() == 2);

  CHECK(mats[0]->normal_texture.valid());
  CHECK(mats[0]->normal_scale == 0.625f);
  CHECK(mats[0]->occlusion_strength == 0.25f);
  CHECK(mats[0]->clearcoat.normal_texture.valid());
  CHECK(mats[0]->clearcoat.normal_scale == 0.375f);

  CHECK(mats[1]->normal_scale == 1.f);
  CHECK(mats[1]->occlusion_strength == 1.f);
  CHECK(mats[1]->clearcoat.normal_scale == 1.f);
}

TEST_CASE(
    "glTF primitive modes become the topology every consumer draws",
    "[threedim][gltf][topology]")
{
  // Six vertices in the z = 0 plane, normals +Z, texcoords = xy; the source
  // indices permute them, and the parser numbers the vertices of a primitive
  // without indices itself. Triangle strips and fans become triangle lists
  // wound as the rasterizer winds them, a line loop the strip closed by its
  // first index; points, lines and line strips keep their topology. Indices of
  // any source width are stored as uint32. Only triangles get tangents.
  const float positions[]{0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0, 2, 1.5f, 0, 2, 0, 0};
  const std::vector<uint32_t> source{1, 2, 0, 4, 3, 5};
  struct Expect
  {
    int mode;
    ossia::primitive_topology topology;
    std::vector<uint32_t> indexed;    // from `source`
    std::vector<uint32_t> nonindexed; // from the vertices in order
  };
  using T = ossia::primitive_topology;
  const Expect expectations[]{
      {0, T::points, {1, 2, 0, 4, 3, 5}, {0, 1, 2, 3, 4, 5}},
      {1, T::lines, {1, 2, 0, 4, 3, 5}, {0, 1, 2, 3, 4, 5}},
      {2, T::line_strip, {1, 2, 0, 4, 3, 5, 1}, {0, 1, 2, 3, 4, 5, 0}},
      {3, T::line_strip, {1, 2, 0, 4, 3, 5}, {0, 1, 2, 3, 4, 5}},
      {4, T::triangles, {1, 2, 0, 4, 3, 5}, {0, 1, 2, 3, 4, 5}},
      {5, T::triangles, {1, 2, 0, 0, 2, 4, 0, 4, 3, 3, 4, 5},
       {0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5}},
      {6, T::triangles, {1, 2, 0, 1, 0, 4, 1, 4, 3, 1, 3, 5},
       {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5}},
  };
  for(const auto& e : expectations)
  {
    for(const int component : {0, 5121, 5123, 5125})
    {
      CAPTURE(e.mode, component);
      const int width = component == 5121 ? 1 : component == 5123 ? 2 : 4;
      TempDir tmp;
      std::string bin;
      for(float v : positions)
        put(bin, v);
      for(int i = 0; i < 6; ++i)
        for(float v : {0.f, 0.f, 1.f})
          put(bin, v);
      for(int i = 0; i < 6; ++i)
        for(float v : {positions[i * 3], positions[i * 3 + 1]})
          put(bin, v);
      const std::size_t index_offset = bin.size();
      if(component)
      {
        // One unused index first: the accessor's byteOffset is honoured.
        for(uint32_t v : {uint32_t(7)})
          width == 1 ? put(bin, uint8_t(v)) : width == 2 ? put(bin, uint16_t(v)) : put(bin, v);
        for(uint32_t v : source)
          width == 1 ? put(bin, uint8_t(v)) : width == 2 ? put(bin, uint16_t(v)) : put(bin, v);
        while(bin.size() % 4)
          bin.push_back('\0');
      }
      tmp.write("mesh.bin", bin);
      std::string json
          = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
            R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{)"
            R"("attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},)"
            + std::string(component ? R"("indices":3,)" : "") + R"("mode":)"
            + std::to_string(e.mode) + R"(}]}],"buffers":[{"uri":"mesh.bin","byteLength":)"
            + std::to_string(bin.size()) + R"(}],"bufferViews":[)"
            R"({"buffer":0,"byteOffset":0,"byteLength":72},)"
            R"({"buffer":0,"byteOffset":72,"byteLength":72},)"
            R"({"buffer":0,"byteOffset":144,"byteLength":48})";
      if(component)
        json += R"(,{"buffer":0,"byteOffset":)" + std::to_string(index_offset)
                + R"(,"byteLength":)" + std::to_string(bin.size() - index_offset) + "}";
      json += R"(],"accessors":[)"
              R"({"bufferView":0,"componentType":5126,"count":6,"type":"VEC3","min":[0,0,0],"max":[2,1.5,0]},)"
              R"({"bufferView":1,"componentType":5126,"count":6,"type":"VEC3"},)"
              R"({"bufferView":2,"componentType":5126,"count":6,"type":"VEC2"})";
      if(component)
        json += R"(,{"bufferView":3,"componentType":)" + std::to_string(component)
                + R"(,"byteOffset":)" + std::to_string(width) + R"(,"count":6,"type":"SCALAR"})";
      json += "]}";

      auto parser = load_gltf(tmp.write("mesh.gltf", json));
      REQUIRE(parser);
      REQUIRE(parser->m_raw_state);
      const auto* mesh = find_first_mesh(*parser->m_raw_state);
      REQUIRE(mesh);
      REQUIRE(mesh->primitives.size() == 1);
      const auto& prim = mesh->primitives.front();
      CHECK(prim.topology == e.topology);
      CHECK(prim.vertex_count == 6);

      const auto& want = component ? e.indexed : e.nonindexed;
      CHECK(prim.index_type == ossia::index_format::uint32);
      CHECK(prim.index_count == want.size());
      REQUIRE(prim.index_buffer);
      const auto* data = ossia::get_if<ossia::buffer_data>(&prim.index_buffer->resource);
      REQUIRE(data);
      REQUIRE(data->byte_size == int64_t(want.size() * sizeof(uint32_t)));
      const auto* got = static_cast<const uint32_t*>(data->data.get());
      CHECK(std::vector<uint32_t>(got, got + want.size()) == want);

      const auto* tangent = find_attr(prim, ossia::attribute_semantic::tangent);
      if(e.topology == T::triangles)
      {
        REQUIRE(tangent);
        const float* t = attr_floats(prim, *tangent);
        REQUIRE(t);
        // Along the u direction; the sign of w follows each triangle's
        // winding in texture space.
        for(int v = 0; v < 6; ++v)
        {
          CHECK(std::abs(t[v * 4]) > 0.999f);
          CHECK(std::abs(t[v * 4 + 3]) == 1.f);
        }
      }
      else
      {
        CHECK(tangent == nullptr);
      }

      auto geometry = score::gfx::primitiveToGeometry(prim);
      REQUIRE(geometry);
      CHECK(int(geometry->topology) == int(e.topology == T::points ? ossia::geometry::points
                                           : e.topology == T::lines ? ossia::geometry::lines
                                           : e.topology == T::line_strip
                                               ? ossia::geometry::line_strip
                                               : ossia::geometry::triangles));
      CHECK(geometry->indices == int(want.size()));
    }
  }
}

TEST_CASE("a glTF strip with no whole triangle is skipped", "[threedim][gltf][topology]")
{
  TempDir tmp;
  std::string bin;
  for(float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f})
    put(bin, v);
  tmp.write("mesh.bin", bin);
  const std::string json
      = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
        R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"mode":5}]}],)"
        R"("buffers":[{"uri":"mesh.bin","byteLength":24}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":24}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"VEC3","min":[0,0,0],"max":[1,0,0]}]})";
  // Nothing to draw: the scene has no primitive, if it loads at all.
  auto parser = load_gltf(tmp.write("mesh.gltf", json));
  const auto* mesh
      = parser && parser->m_raw_state ? find_first_mesh(*parser->m_raw_state) : nullptr;
  CHECK((!mesh || mesh->primitives.empty()));
}

TEST_CASE(
    "glTF tangents generated by the loader point the bitangent up the image",
    "[threedim][gltf][tangent]")
{
  // An upright quad facing +Z with its image upright: u to the right, v down
  // (glTF's texture origin is the top left). A normal map is +Y up, so the
  // bitangent cross(normal, tangent.xyz) * tangent.w has to be +Y; with the
  // sign mikktspace gives for a V axis that goes up, every bump is a dent.
  // Mirrored in u, the tangent turns and the bitangent does not.
  for(const bool mirrored : {false, true})
  {
    CAPTURE(mirrored);
    const float xy[6][2]{{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    std::string bin;
    for(auto& p : xy)
      for(float v : {p[0], p[1], 0.f})
        put(bin, v);
    for(int i = 0; i < 6; ++i)
      for(float v : {0.f, 0.f, 1.f})
        put(bin, v);
    for(auto& p : xy)
      for(float v : {mirrored ? 1.f - p[0] : p[0], 1.f - p[1]})
        put(bin, v);
    TempDir tmp;
    tmp.write("mesh.bin", bin);
    auto parser = load_gltf(tmp.write(
        "mesh.gltf",
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
        R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":)"
        R"({"POSITION":0,"NORMAL":1,"TEXCOORD_0":2}}]}],)"
        R"("buffers":[{"uri":"mesh.bin","byteLength":192}],"bufferViews":[)"
        R"({"buffer":0,"byteOffset":0,"byteLength":72},)"
        R"({"buffer":0,"byteOffset":72,"byteLength":72},)"
        R"({"buffer":0,"byteOffset":144,"byteLength":48}],"accessors":[)"
        R"({"bufferView":0,"componentType":5126,"count":6,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
        R"({"bufferView":1,"componentType":5126,"count":6,"type":"VEC3"},)"
        R"({"bufferView":2,"componentType":5126,"count":6,"type":"VEC2"}]})"));
    REQUIRE(parser);
    REQUIRE(parser->m_raw_state);
    const auto* mesh = find_first_mesh(*parser->m_raw_state);
    REQUIRE(mesh);
    REQUIRE(mesh->primitives.size() == 1);
    const auto& prim = mesh->primitives.front();
    const auto* tangent = find_attr(prim, ossia::attribute_semantic::tangent);
    REQUIRE(tangent);
    const float* t = attr_floats(prim, *tangent);
    REQUIRE(t);
    for(int v = 0; v < 6; ++v)
    {
      const float x = t[v * 4], w = t[v * 4 + 3];
      CHECK(x == (mirrored ? -1.f : 1.f));
      // cross((0, 0, 1), (x, 0, 0)) = (0, x, 0)
      CHECK(x * w == 1.f);
    }
  }
}

TEST_CASE("glTF KHR_node_visibility hides the node", "[threedim][gltf][visibility]")
{
  TempDir tmp;
  auto parser = load_gltf(tmp.write(
      "nodes.gltf",
      R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_node_visibility"],)"
      R"("scene":0,"scenes":[{"nodes":[0,1,2,3]}],"nodes":[{"name":"plain"},)"
      R"({"name":"default","extensions":{"KHR_node_visibility": { }}},)"
      R"({"name":"hidden","extensions":{"KHR_node_visibility":{"visible":false}}},)"
      R"({"name":"shown","extensions":{"KHR_node_visibility":{"visible":true}}}]})"));
  REQUIRE(parser);
  REQUIRE(parser->m_scene_nodes.size() == 4);
  for(const auto& n : parser->m_scene_nodes)
  {
    CAPTURE(n.name);
    CHECK(n.visible == (n.name != "hidden"));
  }
}

TEST_CASE("glTF triangles without normals are shaded flat", "[threedim][gltf][normal]")
{
  // Two triangles sharing an edge, folded along it: one in z = 0 facing +Z,
  // one in x = 0 facing +X. Four vertices, so the shared ones need two normals.
  const float xyz[4][3]{{0, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, 0, -1}};
  const uint32_t indices[6]{0, 1, 2, 0, 3, 1};
  const float expected[2][3]{{0, 0, 1}, {1, 0, 0}};
  std::string bin;
  for(auto& p : xyz)
    for(float v : p)
      put(bin, v);
  for(int i = 0; i < 4; ++i)
    for(float v : {float(i), 0.f, 0.f, 1.f})
      put(bin, v);
  for(uint32_t i : indices)
    put(bin, i);
  TempDir tmp;
  tmp.write("mesh.bin", bin);
  auto parser = load_gltf(tmp.write(
      "mesh.gltf",
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
      R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":)"
      R"({"POSITION":0,"COLOR_0":1},"indices":2}]}],)"
      R"("buffers":[{"uri":"mesh.bin","byteLength":136}],"bufferViews":[)"
      R"({"buffer":0,"byteOffset":0,"byteLength":48},)"
      R"({"buffer":0,"byteOffset":48,"byteLength":64},)"
      R"({"buffer":0,"byteOffset":112,"byteLength":24}],"accessors":[)"
      R"({"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,0,-1],"max":[0,1,0]},)"
      R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC4"},)"
      R"({"bufferView":2,"componentType":5125,"count":6,"type":"SCALAR"}]})"));
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto* mesh = find_first_mesh(*parser->m_raw_state);
  REQUIRE(mesh);
  REQUIRE(mesh->primitives.size() == 1);
  const auto& prim = mesh->primitives.front();
  REQUIRE(prim.vertex_count == 6);
  REQUIRE(prim.index_count == 6);
  const auto* position = find_attr(prim, ossia::attribute_semantic::position);
  const auto* normal = find_attr(prim, ossia::attribute_semantic::normal);
  const auto* color = find_attr(prim, ossia::attribute_semantic::color0);
  REQUIRE((position && normal && color));
  const float* p = attr_floats(prim, *position);
  const float* n = attr_floats(prim, *normal);
  const float* c = attr_floats(prim, *color);
  REQUIRE((p && n && c));
  for(int v = 0; v < 6; ++v)
  {
    CAPTURE(v);
    for(int k = 0; k < 3; ++k)
    {
      CHECK(p[v * 3 + k] == xyz[indices[v]][k]);
      CHECK(std::abs(n[v * 3 + k] - expected[v / 3][k]) < 1e-6f);
    }
    CHECK(c[v * 4] == float(indices[v]));
  }
}

// The count of every attribute is that of POSITION. A file that lies about it
// passes the bounds check of the accessors, each within its own view.
TEST_CASE("glTF attributes shorter than POSITION are ignored", "[threedim][gltf][hostile]")
{
  using sem = ossia::attribute_semantic;
  // 30 vertices; every other attribute has the values of one, or as many as
  // POSITION with a tail of ten more.
  constexpr int vertices = 30;
  const bool normals = GENERATE(false, true);
  const int count = GENERATE(1, 30, 40);
  CAPTURE(normals, count);

  std::string bin;
  for(int i = 0; i < vertices; ++i)
    for(float v : {float(i % 3 == 1), float(i % 3 == 2), float(i)})
      put(bin, v);
  const std::size_t values = bin.size();
  for(int i = 0; i < (vertices + 10) * 4; ++i)
    put(bin, 0.25f);
  const std::size_t joints = bin.size();
  bin.append(std::size_t(vertices + 10) * 4, '\0');
  TempDir tmp;
  tmp.write("mesh.bin", bin);

  const auto n = std::to_string(count);
  const auto accessor = [&](int view, int component, const char* type) {
    return R"({"bufferView":)" + std::to_string(view) + R"(,"componentType":)"
           + std::to_string(component) + R"(,"count":)" + n + R"(,"type":")" + type
           + R"("})";
  };
  auto parser = load_gltf(tmp.write(
      "mesh.gltf",
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
      R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,)"
      R"("TEXCOORD_0":1,"TEXCOORD_1":1,"COLOR_0":2,"WEIGHTS_0":2,"JOINTS_0":3)"
          + std::string(normals ? R"(,"NORMAL":4,"TANGENT":2)" : "")
          + R"(}}]}],"buffers":[{"uri":"mesh.bin","byteLength":)"
          + std::to_string(bin.size()) + R"(}],"bufferViews":[)"
          + R"({"buffer":0,"byteOffset":0,"byteLength":)" + std::to_string(values)
          + R"(},{"buffer":0,"byteOffset":)" + std::to_string(values)
          + R"(,"byteLength":)" + std::to_string(joints - values)
          + R"(},{"buffer":0,"byteOffset":)" + std::to_string(joints)
          + R"(,"byteLength":)" + std::to_string(bin.size() - joints)
          + R"(}],"accessors":[{"bufferView":0,"componentType":5126,"count":30,)"
          + R"("type":"VEC3","min":[0,0,0],"max":[1,1,29]},)"
          + accessor(1, 5126, "VEC2") + "," + accessor(1, 5126, "VEC4") + ","
          + accessor(2, 5121, "VEC4") + "," + accessor(1, 5126, "VEC3") + "]}"));
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto* mesh = find_first_mesh(*parser->m_raw_state);
  REQUIRE(mesh);
  REQUIRE(mesh->primitives.size() == 1);
  const auto& prim = mesh->primitives.front();
  CHECK(prim.vertex_count == vertices);

  const bool kept = count >= vertices;
  for(auto s : {sem::texcoord0, sem::texcoord1, sem::color0, sem::weights0, sem::joints0})
  {
    CAPTURE(int(s));
    CHECK(bool(find_attr(prim, s)) == kept);
  }
  // A normal that is not used is made, as if the file had none.
  CHECK(find_attr(prim, sem::normal));
  CHECK(bool(find_attr(prim, sem::tangent)) == kept);
  for(const auto& attr : prim.attributes)
  {
    CAPTURE(int(attr.semantic));
    const auto& buffer = prim.vertex_buffers.at(attr.buffer_index);
    REQUIRE(buffer);
    const auto* data = ossia::get_if<ossia::buffer_data>(&buffer->resource);
    REQUIRE(data);
    CHECK(data->byte_size == int64_t(vertices) * attr.byte_stride);
  }
}

TEST_CASE("glTF EXT_mesh_gpu_instancing", "[threedim][gltf][instancing]")
{
  // A mesh of two primitives, drawn twice: as is, and moved to (1, 2, 3),
  // turned by 90 degrees about Z and scaled by (2, 1, 1).
  const float h = std::sqrt(0.5f);
  std::string bin;
  for(float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f}) // position
    put(bin, v);
  for(int i = 0; i < 3; ++i)
    for(float v : {0.f, 0.f, 1.f})
      put(bin, v);
  for(float v : {0.f, 0.f, 0.f, 1.f, 2.f, 3.f})
    put(bin, v);
  for(float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, h, h})
    put(bin, v);
  for(float v : {1.f, 1.f, 1.f, 2.f, 1.f, 1.f})
    put(bin, v);

  for(const bool sameCounts : {true, false})
  {
    CAPTURE(sameCounts);
    TempDir tmp;
    tmp.write("mesh.bin", bin);
    auto parser = load_gltf(tmp.write(
        "mesh.gltf",
        std::string(
            R"({"asset":{"version":"2.0"},"extensionsUsed":["EXT_mesh_gpu_instancing"],)"
            R"("extensionsRequired":["EXT_mesh_gpu_instancing"],)"
            R"("scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"extensions":)"
            R"({"EXT_mesh_gpu_instancing":{"attributes":)"
            R"({"TRANSLATION":2,"ROTATION":3,"SCALE":4}}}}],)"
            R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1}},)"
            R"({"attributes":{"POSITION":0,"NORMAL":1}}]}],)"
            R"("buffers":[{"uri":"mesh.bin","byteLength":152}],"bufferViews":[)"
            R"({"buffer":0,"byteOffset":0,"byteLength":36},)"
            R"({"buffer":0,"byteOffset":36,"byteLength":36},)"
            R"({"buffer":0,"byteOffset":72,"byteLength":24},)"
            R"({"buffer":0,"byteOffset":96,"byteLength":32},)"
            R"({"buffer":0,"byteOffset":128,"byteLength":24}],"accessors":[)"
            R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
            R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
            R"({"bufferView":2,"componentType":5126,"count":2,"type":"VEC3"},)"
            R"({"bufferView":3,"componentType":5126,"count":2,"type":"VEC4"},)"
            R"({"bufferView":4,"componentType":5126,"count":)")
            + (sameCounts ? "2" : "1") + R"(,"type":"VEC3"}]})"));
    REQUIRE(parser);
    REQUIRE(parser->m_raw_state);
    REQUIRE(parser->m_raw_state->roots->size() == 1);

    std::vector<ossia::instance_component_ptr> groups;
    int meshes = 0;
    for(const auto& payload : *parser->m_raw_state->roots->front()->children)
    {
      if(auto* inst = ossia::get_if<ossia::instance_component_ptr>(&payload))
        groups.push_back(*inst);
      meshes += ossia::get_if<ossia::mesh_component_ptr>(&payload) ? 1 : 0;
    }
    if(!sameCounts)
    {
      // Not what the extension allows: the mesh is drawn once.
      CHECK(groups.empty());
      CHECK(meshes == 1);
      continue;
    }

    CHECK(meshes == 0);
    REQUIRE(groups.size() == 2);
    for(const auto& g : groups)
    {
      REQUIRE(g->prototype);
      CHECK(g->prototype->primitives.size() == 1);
      REQUIRE(g->instance_count == 2);
      REQUIRE(
          g->transform_type == ossia::instance_component::transform_format::mat4);
      // 1 and 2^(2/3)
      CHECK(std::abs(g->area_scale - (1.f + std::cbrt(4.f)) / 2.f) < 1e-5f);
      const auto* data
          = ossia::get_if<ossia::buffer_data>(&g->instance_transforms->resource);
      REQUIRE(data);
      REQUIRE(data->byte_size == 2 * 16 * int64_t(sizeof(float)));
      const float expected[32]{1, 0, 0, 0, 0,  1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
                               0, 2, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
      const auto* m = static_cast<const float*>(data->data.get());
      for(int i = 0; i < 32; ++i)
      {
        CAPTURE(i);
        CHECK(std::abs(m[i] - expected[i]) < 1e-6f);
      }
    }
  }
}

TEST_CASE("glTF MSFT_texture_dds", "[threedim][gltf][texture]")
{
  TempDir tmp;
  // 1 x 1, four bytes a pixel in the order R, G, B, A.
  std::string dds = "DDS ";
  const auto put = [&dds](std::initializer_list<uint32_t> words) {
    for(uint32_t v : words)
      dds.append(reinterpret_cast<const char*>(&v), 4);
  };
  put({124, 0x1007, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  put({32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, 0x1000, 0, 0, 0, 0});
  put({0xFF102030});
  tmp.write("a.dds", dds);
  const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  tmp.write(
      "tri.bin", std::string(reinterpret_cast<const char*>(positions), sizeof(positions)));

  // The second texture has another image too, which is the one used.
  auto parser = load_gltf(tmp.write("mesh.gltf", R"({
"asset":{"version":"2.0"},
"extensionsUsed":["MSFT_texture_dds"],
"scene":0,
"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":0},
                          "metallicRoughnessTexture":{"index":0}}},
 {"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
"textures":[{"extensions":{"MSFT_texture_dds":{"source":0}}},
            {"source":1,"extensions":{"MSFT_texture_dds":{"source":0}}}],
"images":[{"uri":"a.dds"},{"uri":"missing.png"}],
"buffers":[{"byteLength":36,"uri":"tri.bin"}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962}],
"accessors":[
 {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]
})"));
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  REQUIRE(parser->m_raw_state->materials);
  const auto& mats = *parser->m_raw_state->materials;
  REQUIRE(mats.size() == 2);
  REQUIRE(mats[0]->base_color_texture.source);
  CHECK(
      mats[0]->base_color_texture.source
      == mats[0]->metallic_roughness_texture.source);
  const auto image = score::gfx::takeDecodedTexture(*mats[0]->base_color_texture.source);
  REQUIRE(image);
  REQUIRE(image->size() == QSize(1, 1));
  CHECK(image->pixelColor(0, 0) == QColor(0x30, 0x20, 0x10));

  REQUIRE(mats[1]->base_color_texture.source);
  CHECK(
      fs::path(mats[1]->base_color_texture.source->file_path).filename()
      == "missing.png");
}
