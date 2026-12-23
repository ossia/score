// `FBX loads` — the ufbx path yields
// position / normal / UV streams with the expected counts, plus a truncation
// matrix driven through ForkProbe.
//
// Covered here:
//   (a) an ASCII FBX 7500 scene with three meshes — triangle with normals+UVs,
//       quad (triangulation), positions-only (normal generation) — with exact
//       per-attribute counts, values and bounds;
//   (b) a byte-for-byte synthesized FBX 7400 *binary* container, asserted to
//       decode to the same streams as the equivalent ASCII document;
//   (c) a ForkProbe truncation matrix over that binary container (every prefix
//       rejected — the binary framing makes that exact) and over the full ASCII
//       scene (prefixes that ARE accepted must still publish walkable buffers);
//   (d) an optional real-asset leg, SKIPped with an exact command when absent.
//
// Entry point under test is Threedim::FbxParser::ins::fbx_t::process(), which
// AssetLoader dispatches `.fbx` to. It sets generate_missing_normals and
// normalize_normals, target axes +X/+Y/+Z with target_unit_meters = 1.0 and
// space_conversion = ADJUST_TRANSFORMS, then walks the ufbx scene. The FBX path
// shares the corners whose attributes are all the same: uint32 indices, or no
// index buffer at all when no two are;
// texcoords go through verbatim with no V flip; tangents come from mikktspace
// when normals and UVs are both present and no TANGENT channel is; the
// attribute order is position, normal, texcoord0, color0, tangent, with absent
// streams skipped. The ufbx synthetic root is skipped and its children become
// scene_state::roots, each node emitting its local transform payload before its
// mesh_component.
//
// ctest target: test_unit_threedim_fbx_loader.
//
// FIXTURES. Everything the assertions depend on is synthesized by this test —
// no download, no committed binary. The ASCII document is written out verbatim
// below and every number in it is visible in the source; the binary container
// is built record by record from the same numbers. The real-asset leg is
// optional and SKIPs with the exact command to satisfy it.
//
// Unverified: this file assumes a little-endian host when writing the binary
// FBX container. Not exercised on a big-endian target.

#include <Threedim/FbxParser.hpp>
#include <Threedim/MeshBuffers.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <Gfx/Graph/TextureDecodeQueue.hpp>

#include <score_test/ForkProbe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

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
using Catch::Approx;

namespace
{
// ---------------------------------------------------------------------------
// Temp-file plumbing — same shape as tests/unit/GltfLoaderTest.cpp:
// one tag per process so two concurrent copies of this executable cannot
// collide on a fixture path.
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
    dir = fs::temp_directory_path() / ("score-threedim-fbx-" + uniqueTag());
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
// fetch-real-assets.sh ("${1:-$HOME/ossia/threedim-assets}") — the same
// corpus directory tests/unit/GltfLoaderTest.cpp reads.
fs::path assets_dir()
{
  const char* home = ::getenv("HOME");
  return fs::path{home ? home : "."} / "ossia" / "threedim-assets";
}

// ---------------------------------------------------------------------------
// Driving idiom of tests/unit/ThreedimLoaderTest.cpp — process() returns an
// apply-lambda (empty on rejection); applying it to a fresh parser stores the
// scene in m_raw_state.
//
// FbxParser hands `tv.filename.data()` straight to `ufbx_load_file`, which
// needs NUL termination — GltfParser copies the view into a
// std::filesystem::path first. Every caller here (and AssetLoader's) backs the
// view with a std::string, so the byte after the view is the string's NUL.
// Flagged, not exercised: a caller passing a substring view would read past the
// end.
// ---------------------------------------------------------------------------
std::unique_ptr<Threedim::FbxParser> load_fbx(const std::string& filename)
{
  halp::text_file_view tv;
  tv.filename = filename; // FbxParser reads from disk; bytes stay empty
  tv.bytes = std::string_view{};
  auto apply = Threedim::FbxParser::ins::fbx_t::process(tv);
  if(!apply)
    return nullptr;
  auto parser = std::make_unique<Threedim::FbxParser>();
  apply(*parser);
  return parser;
}

// ---------------------------------------------------------------------------
// scene_state inspection helpers (pattern: tests/unit/GltfLoaderTest.cpp)
// ---------------------------------------------------------------------------
const ossia::mesh_component* mesh_of(const ossia::scene_node& n)
{
  if(!n.children)
    return nullptr;
  for(const auto& payload : *n.children)
    if(auto* mc = ossia::get_if<ossia::mesh_component_ptr>(&payload))
      return mc->get();
  return nullptr;
}

const ossia::scene_transform* transform_of(const ossia::scene_node& n)
{
  if(!n.children)
    return nullptr;
  for(const auto& payload : *n.children)
    if(auto* tr = ossia::get_if<ossia::scene_transform>(&payload))
      return tr;
  return nullptr;
}

// FbxParser emits one root scene_node per ufbx root child. Look them up by name
// so no assertion depends on the order ufbx happens to walk the Connections
// block in.
const ossia::scene_node*
root_named(const ossia::scene_state& s, std::string_view name)
{
  if(!s.roots)
    return nullptr;
  for(const auto& r : *s.roots)
    if(r && r->name == name)
      return r.get();
  return nullptr;
}

const ossia::vertex_attribute*
find_attr(const ossia::mesh_primitive& p, ossia::attribute_semantic sem)
{
  for(const auto& a : p.attributes)
    if(a.semantic == sem)
      return &a;
  return nullptr;
}

const ossia::buffer_data*
buffer_of(const ossia::mesh_primitive& p, const ossia::vertex_attribute& a)
{
  if(a.buffer_index >= p.vertex_buffers.size())
    return nullptr;
  const auto& br = p.vertex_buffers[a.buffer_index];
  if(!br)
    return nullptr;
  return ossia::get_if<ossia::buffer_data>(&br->resource);
}

const float*
attr_floats(const ossia::mesh_primitive& p, const ossia::vertex_attribute& a)
{
  const auto* bd = buffer_of(p, a);
  REQUIRE(bd);
  REQUIRE(bd->data);
  return reinterpret_cast<const float*>(
      reinterpret_cast<const char*>(bd->data.get()) + a.byte_offset);
}

// Bytes one vertex occupies in its own buffer. FbxParser gives every stream a
// dedicated, tightly-packed buffer, so this is also the buffer's byte_size
// divided by vertex_count.
std::size_t bytes_per_vertex(ossia::vertex_format f)
{
  switch(f)
  {
    case ossia::vertex_format::float2:
      return 8;
    case ossia::vertex_format::float3:
      return 12;
    case ossia::vertex_format::float4:
      return 16;
    case ossia::vertex_format::uint16x4:
      return 8;
    default:
      return 0;
  }
}

std::vector<uint32_t> indices_of(const ossia::mesh_primitive& p)
{
  REQUIRE(p.index_buffer);
  const auto* bd = ossia::get_if<ossia::buffer_data>(&p.index_buffer->resource);
  REQUIRE(bd);
  REQUIRE(bd->data);
  CHECK(bd->usage_hint == ossia::buffer_data::usage::index_buffer);
  std::vector<uint32_t> out(std::size_t(bd->byte_size) / sizeof(uint32_t));
  std::memcpy(out.data(), bd->data.get(), out.size() * sizeof(uint32_t));
  return out;
}

// ---------------------------------------------------------------------------
// Invariants every primitive the FBX path emits must satisfy, all read off
// FbxParser.cpp rather than off any particular fixture. Applied to the
// synthesized fixtures AND to whatever real asset the corpus leg finds.
// ---------------------------------------------------------------------------
void check_primitive_invariants(const ossia::mesh_primitive& prim)
{
  // Triangle list, indexed when corners share a vertex: there are then fewer
  // vertices than corners, and each vertex is used.
  CHECK(prim.topology == ossia::primitive_topology::triangles);
  REQUIRE(prim.vertex_count > 0u);
  if(prim.index_type == ossia::index_format::none)
  {
    CHECK(prim.index_count == 0u);
    CHECK_FALSE(prim.index_buffer);
    CHECK(prim.vertex_count % 3u == 0u);
  }
  else
  {
    CHECK(prim.index_type == ossia::index_format::uint32);
    CHECK(prim.index_count % 3u == 0u);
    CHECK(prim.vertex_count < prim.index_count);
    const auto indices = indices_of(prim);
    REQUIRE(indices.size() == prim.index_count);
    std::vector<bool> used(prim.vertex_count);
    for(const uint32_t i : indices)
    {
      REQUIRE(i < prim.vertex_count);
      used[i] = true;
    }
    CHECK(std::count(used.begin(), used.end(), false) == 0);
  }

  // One buffer per present attribute, appended in lockstep, byte_offset always
  // 0, buffer_index the running counter.
  REQUIRE(prim.attributes.size() == prim.vertex_buffers.size());
  for(std::size_t i = 0; i < prim.attributes.size(); i++)
  {
    INFO("attribute " << i);
    const auto& a = prim.attributes[i];
    CHECK(a.buffer_index == uint32_t(i));
    CHECK(a.byte_offset == 0u);
    CHECK(a.rate == ossia::vertex_attribute::input_rate::per_vertex);
    const std::size_t bpv = bytes_per_vertex(a.format);
    REQUIRE(bpv > 0);
    CHECK(a.byte_stride == uint32_t(bpv));
    const auto* bd = buffer_of(prim, a);
    REQUIRE(bd);
    REQUIRE(bd->data);
    // The buffer must actually hold every vertex it claims: this is the
    // "never publishes a half-stream" half of the contract.
    CHECK(bd->byte_size == int64_t(prim.vertex_count * bpv));
    CHECK(bd->usage_hint == ossia::buffer_data::usage::vertex_buffer);
  }

  // Position is unconditional (ScenePart in FbxParser.hpp: "always present").
  const auto* pos = find_attr(prim, ossia::attribute_semantic::position);
  REQUIRE(pos);
  CHECK(pos->format == ossia::vertex_format::float3);

  const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
  const auto* uv = find_attr(prim, ossia::attribute_semantic::texcoord0);
  const auto* tan = find_attr(prim, ossia::attribute_semantic::tangent);

  if(nrm)
  {
    // FbxParser divides by the length, so every emitted normal is unit — or
    // the (0,1,0) fallback, which is also unit.
    CHECK(nrm->format == ossia::vertex_format::float3);
    const float* n = attr_floats(prim, *nrm);
    for(uint32_t v = 0; v < prim.vertex_count; v++)
    {
      INFO("normal " << v);
      const float len = std::sqrt(
          n[v * 3] * n[v * 3] + n[v * 3 + 1] * n[v * 3 + 1]
          + n[v * 3 + 2] * n[v * 3 + 2]);
      CHECK(len == Approx(1.f).margin(1e-5));
    }
  }
  if(uv)
    CHECK(uv->format == ossia::vertex_format::float2);

  // Normals + UVs and no TANGENT channel in the file means mikktspace runs, so
  // a primitive that has both must have tangents.
  if(nrm && uv)
    CHECK(tan != nullptr);
  if(tan)
  {
    CHECK(tan->format == ossia::vertex_format::float4);
    const float* t = attr_floats(prim, *tan);
    for(uint32_t v = 0; v < prim.vertex_count; v++)
    {
      INFO("tangent " << v);
      const float len = std::sqrt(
          t[v * 4] * t[v * 4] + t[v * 4 + 1] * t[v * 4 + 1]
          + t[v * 4 + 2] * t[v * 4 + 2]);
      CHECK(len == Approx(1.f).margin(1e-5));
      // mikktspace writes the handedness as literally 1.0f or -1.0f
      // (m_setTSpaceBasic, wired in TangentUtils.hpp), so this is an exact
      // comparison, not a tolerance.
      CHECK((t[v * 4 + 3] == 1.0f || t[v * 4 + 3] == -1.0f));
    }
  }
}

// ===========================================================================
// Fixture 1 — an ASCII FBX 7500 scene, three meshes.
//
// Written out in full so every expected number below is visible in the same
// file as the assertion that uses it. Choices that matter:
//
//  * UnitScaleFactor 100. FBX measures in centimetres at UnitScaleFactor 1, so
//    ufbx would report scene unit_meters = 0.01 and, against
//    opts.target_unit_meters = 1.0 with
//    space_conversion = ADJUST_TRANSFORMS, fold a 0.01
//    factor into every root node's scale. UnitScaleFactor 100 makes the file's
//    unit exactly one metre, so the conversion factor is exactly 1 and the
//    node transforms come out identity — which the test asserts, pinning that
//    conversion rather than ignoring it.
//  * UpAxis / FrontAxis / CoordAxis are written to +Y / +Z / +X, matching
//    opts.target_axes, so no axis conversion is
//    applied either and mesh-local positions are exactly the file's numbers.
//  * every coordinate is a dyadic rational (0.25, 1.5, 3.75, 0.125, 8.5, ...),
//    exactly representable in binary64 AND binary32, so the double -> float
//    narrowing is lossless and the comparisons below are `==`.
//
// The three meshes:
//   TriMesh  — 1 triangular face, normals + UVs given ByPolygonVertex/Direct.
//              1 face -> 1 triangle -> 3 vertices.
//   QuadMesh — 1 quad face, normals + UVs. A convex n-gon triangulates to
//              n - 2 triangles, so 4 - 2 = 2 triangles -> 6 vertices.
//   BareMesh — 1 triangular face, positions only: no LayerElementNormal at
//              all, so the normal stream can only come from
//              opts.generate_missing_normals.
// ===========================================================================
const char* const ascii_scene_fbx = R"(; FBX 7.5.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7500
	Creator: "score test fixture"
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",1
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",2
		P: "FrontAxisSign", "int", "Integer", "",1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",100
	}
}
Objects:  {
	Geometry: 1000, "Geometry::TriMesh", "Mesh" {
		Vertices: *9 {
			a: 0.25,-1.5,3.75,1,2,-0.5,-2.25,0.125,8.5
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
		GeometryVersion: 124
		LayerElementNormal: 0 {
			Version: 101
			Name: ""
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			Normals: *9 {
				a: 0,0,1,0,0,1,0,0,1
			}
		}
		LayerElementUV: 0 {
			Version: 101
			Name: "UVMap"
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			UV: *6 {
				a: 0,0,1,0,0,1
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementNormal"
				TypedIndex: 0
			}
			LayerElement:  {
				Type: "LayerElementUV"
				TypedIndex: 0
			}
		}
	}
	Model: 2000, "Model::Tri", "Mesh" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0
		}
	}
	Geometry: 1001, "Geometry::QuadMesh", "Mesh" {
		Vertices: *12 {
			a: 0,0,0,2,0,0,2,2,0,0,2,0
		}
		PolygonVertexIndex: *4 {
			a: 0,1,2,-4
		}
		GeometryVersion: 124
		LayerElementNormal: 0 {
			Version: 101
			Name: ""
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			Normals: *12 {
				a: 0,0,1,0,0,1,0,0,1,0,0,1
			}
		}
		LayerElementUV: 0 {
			Version: 101
			Name: "UVMap"
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			UV: *8 {
				a: 0,0,1,0,1,1,0,1
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementNormal"
				TypedIndex: 0
			}
			LayerElement:  {
				Type: "LayerElementUV"
				TypedIndex: 0
			}
		}
	}
	Model: 2001, "Model::Quad", "Mesh" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0
		}
	}
	Geometry: 1002, "Geometry::BareMesh", "Mesh" {
		Vertices: *9 {
			a: 0,0,0,1,0,0,0,1,0
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
		GeometryVersion: 124
	}
	Model: 2002, "Model::Bare", "Mesh" {
		Version: 232
	}
}
Connections:  {
	C: "OO",2000,0
	C: "OO",1000,2000
	C: "OO",2001,0
	C: "OO",1001,2001
	C: "OO",2002,0
	C: "OO",1002,2002
}
)";

// The same single triangle as BareMesh, alone in its own ASCII document —
// used as the ASCII half of the container-parity case.
const char* const ascii_tri_fbx = R"(; FBX 7.5.0 project file
FBXHeaderExtension:  {
	FBXVersion: 7500
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UnitScaleFactor", "double", "Number", "",100
	}
}
Objects:  {
	Geometry: 1000, "Geometry::Tri", "Mesh" {
		Vertices: *9 {
			a: 0,0,0,1,0,0,0,1,0
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
		GeometryVersion: 124
	}
	Model: 2000, "Model::Tri", "Mesh" {
		Version: 232
	}
}
Connections:  {
	C: "OO",2000,0
	C: "OO",1000,2000
}
)";

// ===========================================================================
// Fixture 2 — the SAME triangle as a BINARY FBX 7400 container, built record
// by record.
//
// Layout, per the (community-documented, ufbx-implemented) binary FBX format:
//
//   offset  0  21 bytes "Kaydara FBX Binary  \0"
//   offset 21  0x1A 0x00
//   offset 23  uint32 version = 7400
//   offset 27  a sequence of records, then a 13-byte all-zero NULL record
//              terminating the top level.
//
//   A record, for version < 7500 (32-bit offsets; 7500 widens these three
//   fields to uint64 and the NULL record to 25 bytes):
//     uint32 EndOffset       -- absolute offset of the byte AFTER this record
//     uint32 NumProperties
//     uint32 PropertyListLen -- bytes
//     uint8  NameLen; char Name[NameLen]
//     properties...
//     nested records..., then a 13-byte NULL record IF there are any
//
//   Properties used here: 'I' int32, 'L' int64, 'D' double, 'S' uint32 len +
//   bytes, 'd'/'i' arrays as uint32 count + uint32 encoding(0 = raw) + uint32
//   byte length + raw payload.
//
//   Object names in the binary form are "<name>\0\1<class>", which is what the
//   ASCII "Class::Name" spelling encodes.
//
// Two things follow from EndOffset being ABSOLUTE and the top level being
// NULL-terminated, and they are what makes the truncation matrix exact: every
// record's EndOffset points at a byte the file must still contain, and the
// parse only completes when the terminating NULL record is reached at the end.
// A strict byte prefix therefore always breaks one or the other. That is a
// property of the container, derived here, not a number read off a run.
// ===========================================================================
struct FbxRecord
{
  std::string name;
  std::vector<std::string> props;
  std::vector<FbxRecord> children;
};

std::string prop_i32(int32_t v)
{
  std::string s = "I";
  put(s, v);
  return s;
}
std::string prop_i64(int64_t v)
{
  std::string s = "L";
  put(s, v);
  return s;
}
std::string prop_f64(double v)
{
  std::string s = "D";
  put(s, v);
  return s;
}
std::string prop_str(std::string_view v)
{
  std::string s = "S";
  put<uint32_t>(s, uint32_t(v.size()));
  s.append(v);
  return s;
}
std::string prop_f64_array(const std::vector<double>& v)
{
  std::string payload;
  for(double d : v)
    put(payload, d);
  std::string s = "d";
  put<uint32_t>(s, uint32_t(v.size()));
  put<uint32_t>(s, 0); // encoding 0 = uncompressed
  put<uint32_t>(s, uint32_t(payload.size()));
  s += payload;
  return s;
}
std::string prop_i32_array(const std::vector<int32_t>& v)
{
  std::string payload;
  for(int32_t d : v)
    put(payload, d);
  std::string s = "i";
  put<uint32_t>(s, uint32_t(v.size()));
  put<uint32_t>(s, 0);
  put<uint32_t>(s, uint32_t(payload.size()));
  s += payload;
  return s;
}

// `start` is this record's own absolute offset — EndOffset is absolute, so the
// serializer has to thread it down the tree.
std::string serialize_record(const FbxRecord& n, uint32_t start)
{
  std::string proplist;
  for(const auto& p : n.props)
    proplist += p;

  const uint32_t header = 4 + 4 + 4 + 1 + uint32_t(n.name.size());
  uint32_t off = start + header + uint32_t(proplist.size());

  std::string body;
  for(const auto& c : n.children)
  {
    auto s = serialize_record(c, off);
    body += s;
    off += uint32_t(s.size());
  }
  if(!n.children.empty())
  {
    body.append(13, '\0'); // NULL record closing the child list
    off += 13;
  }

  std::string out;
  put<uint32_t>(out, off); // EndOffset
  put<uint32_t>(out, uint32_t(n.props.size()));
  put<uint32_t>(out, uint32_t(proplist.size()));
  out.push_back(char(uint8_t(n.name.size())));
  out += n.name;
  out += proplist;
  out += body;
  return out;
}

std::string binary_tri_fbx()
{
  const std::string geom_name = std::string("Tri") + '\0' + '\1' + "Geometry";
  const std::string model_name = std::string("Tri") + '\0' + '\1' + "Model";

  const std::vector<FbxRecord> roots = {
      {"FBXHeaderExtension", {}, {{"FBXVersion", {prop_i32(7400)}, {}}}},
      {"GlobalSettings",
       {},
       {{"Version", {prop_i32(1000)}, {}},
        {"Properties70",
         {},
         {{"P",
           {prop_str("UnitScaleFactor"), prop_str("double"),
            prop_str("Number"), prop_str(""), prop_f64(100.0)},
           {}}}}}},
      {"Objects",
       {},
       {{"Geometry",
         {prop_i64(1000), prop_str(geom_name), prop_str("Mesh")},
         {{"Vertices", {prop_f64_array({0, 0, 0, 1, 0, 0, 0, 1, 0})}, {}},
          // FBX marks the last index of a polygon by bitwise NOT: ~2 == -3.
          {"PolygonVertexIndex", {prop_i32_array({0, 1, -3})}, {}},
          {"GeometryVersion", {prop_i32(124)}, {}}}},
        {"Model",
         {prop_i64(2000), prop_str(model_name), prop_str("Mesh")},
         {{"Version", {prop_i32(232)}, {}}}}}},
      {"Connections",
       {},
       {// model -> scene root, geometry -> model
        {"C", {prop_str("OO"), prop_i64(2000), prop_i64(0)}, {}},
        {"C", {prop_str("OO"), prop_i64(1000), prop_i64(2000)}, {}}}},
  };

  std::string out("Kaydara FBX Binary  ", 20);
  out.push_back('\0');
  out.push_back('\x1a');
  out.push_back('\0');
  put<uint32_t>(out, 7400);

  uint32_t off = uint32_t(out.size());
  for(const auto& r : roots)
  {
    auto s = serialize_record(r, off);
    out += s;
    off += uint32_t(s.size());
  }
  out.append(13, '\0'); // top-level terminator; nothing follows it
  return out;
}

} // namespace

// ===========================================================================
// (a) the ASCII scene: three meshes, exact counts and values
// ===========================================================================

TEST_CASE(
    "FBX ASCII: position / normal / UV streams with the derived counts",
    "[threedim][fbx][loader]")
{
  TempDir tmp;
  const auto path = tmp.write("scene.fbx", ascii_scene_fbx);

  auto parser = load_fbx(path);
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto& state = *parser->m_raw_state;

  // Three Models are connected to the scene root (id 0) in Connections, so
  // ufbx's synthetic root has three children, each becoming a root scene_node.
  REQUIRE(state.roots);
  CHECK(state.roots->size() == 3u);
  // No material is declared or connected, so register_material is only ever
  // called with nullptr and the published list is empty rather than absent.
  REQUIRE(state.materials);
  CHECK(state.materials->empty());
  // No skin deformer anywhere -> no skeleton published.
  CHECK_FALSE(state.skeletons);
  CHECK(state.version == 1);
  CHECK(state.dirty_index == 1);

  SECTION("TriMesh: one triangular face -> 3 vertices, all four streams")
  {
    const auto* node = root_named(state, "Tri");
    REQUIRE(node);

    // FbxParser pushes the local transform before the mesh. The file gives Lcl
    // Translation 0,0,0 and no rotation or scaling; UnitScaleFactor 100 makes
    // the unit conversion factor exactly 1 (see the fixture note), and the
    // target axes match the file's, so the TRS is exactly identity. This pins
    // the target_axes / target_unit_meters / space_conversion options.
    const auto* trs = transform_of(*node);
    REQUIRE(trs);
    CHECK(trs->translation[0] == 0.0f);
    CHECK(trs->translation[1] == 0.0f);
    CHECK(trs->translation[2] == 0.0f);
    CHECK(trs->rotation[0] == 0.0f);
    CHECK(trs->rotation[1] == 0.0f);
    CHECK(trs->rotation[2] == 0.0f);
    CHECK(trs->rotation[3] == 1.0f);
    CHECK(trs->scale[0] == 1.0f);
    CHECK(trs->scale[1] == 1.0f);
    CHECK(trs->scale[2] == 1.0f);

    const auto* mesh = mesh_of(*node);
    REQUIRE(mesh);
    // One ufbx material_part (no materials -> one catch-all part), so one
    // primitive.
    REQUIRE(mesh->primitives.size() == 1u);
    const auto& prim = mesh->primitives[0];
    check_primitive_invariants(prim);

    // 1 face, 3-gon -> 3 - 2 = 1 triangle -> 1 * 3 = 3 vertices.
    CHECK(prim.vertex_count == 3u);

    // position + normal + texcoord0 + tangent. Tangent is not in the file; it
    // is synthesized because normals and UVs are both present. No colours are
    // declared, so color0 is absent and the tangent lands at buffer_index 3,
    // not 4.
    REQUIRE(prim.attributes.size() == 4u);
    CHECK(prim.vertex_buffers.size() == 4u);
    CHECK(prim.attributes[0].semantic == ossia::attribute_semantic::position);
    CHECK(prim.attributes[1].semantic == ossia::attribute_semantic::normal);
    CHECK(prim.attributes[2].semantic == ossia::attribute_semantic::texcoord0);
    CHECK(prim.attributes[3].semantic == ossia::attribute_semantic::tangent);
    CHECK_FALSE(find_attr(prim, ossia::attribute_semantic::color0));
    CHECK_FALSE(find_attr(prim, ossia::attribute_semantic::joints0));
    CHECK_FALSE(find_attr(prim, ossia::attribute_semantic::weights0));

    // Triangulating a 3-gon is the identity, so the emitted order is the
    // polygon's own order 0,1,2 — i.e. the Vertices array verbatim.
    const float expected_pos[9]
        = {0.25f, -1.5f, 3.75f, 1.f, 2.f, -0.5f, -2.25f, 0.125f, 8.5f};
    const auto* apos = find_attr(prim, ossia::attribute_semantic::position);
    REQUIRE(apos);
    const float* p = attr_floats(prim, *apos);
    for(int i = 0; i < 9; i++)
    {
      INFO("position float " << i);
      CHECK(p[i] == expected_pos[i]); // exact: dyadic rationals, no scaling
    }

    // AABB over exactly those nine floats, via
    // ossia::compute_aabb_from_positions.
    CHECK(prim.bounds.min[0] == -2.25f);
    CHECK(prim.bounds.min[1] == -1.5f);
    CHECK(prim.bounds.min[2] == -0.5f);
    CHECK(prim.bounds.max[0] == 1.0f);
    CHECK(prim.bounds.max[1] == 2.0f);
    CHECK(prim.bounds.max[2] == 8.5f);

    // Normals: the file says (0,0,1) for all three; length is exactly 1 so the
    // re-normalization multiplies by exactly 1.
    const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
    REQUIRE(nrm);
    const float* n = attr_floats(prim, *nrm);
    for(int v = 0; v < 3; v++)
    {
      INFO("normal " << v);
      CHECK(n[v * 3 + 0] == 0.0f);
      CHECK(n[v * 3 + 1] == 0.0f);
      CHECK(n[v * 3 + 2] == 1.0f);
    }

    // UVs: the file's UV array verbatim, no V flip — uv.x / uv.y are copied
    // straight through.
    const auto* uv = find_attr(prim, ossia::attribute_semantic::texcoord0);
    REQUIRE(uv);
    const float* t = attr_floats(prim, *uv);
    const float expected_uv[6] = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f};
    for(int i = 0; i < 6; i++)
    {
      INFO("uv float " << i);
      CHECK(t[i] == expected_uv[i]);
    }

    // Tangent, closed form. With uv0 = (0,0), uv1 = (1,0), uv2 = (0,1) the UV
    // Jacobian is the identity, so the raw dU direction is e1 = p1 - p0 =
    // (0.75, 3.5, -4.25). mikktspace returns it Gram-Schmidt'd against the
    // normal and normalized, and N = (0,0,1) here, so the expected tangent is
    // normalize(0.75, 3.5, 0) = (0.75, 3.5, 0) / sqrt(12.8125).
    // Handedness: cross(N, T) = (-0.9778, 0.2095, 0) has a positive dot with
    // the dV direction e2 - (e2.N)N = (-2.5, 1.625, 0), so w = +1.
    const auto* tan = find_attr(prim, ossia::attribute_semantic::tangent);
    REQUIRE(tan);
    const float inv_len = 1.0f / std::sqrt(0.75f * 0.75f + 3.5f * 3.5f);
    const float tx = 0.75f * inv_len, ty = 3.5f * inv_len;
    const float* tg = attr_floats(prim, *tan);
    for(int v = 0; v < 3; v++)
    {
      INFO("tangent " << v);
      CHECK(tg[v * 4 + 0] == Approx(tx).margin(1e-6));
      CHECK(tg[v * 4 + 1] == Approx(ty).margin(1e-6));
      CHECK(tg[v * 4 + 2] == Approx(0.f).margin(1e-6));
      CHECK(tg[v * 4 + 3] == 1.0f); // exact: mikktspace writes +-1.0f
    }
  }

  SECTION("QuadMesh: one quad face triangulates to 2 triangles of 4 vertices")
  {
    const auto* node = root_named(state, "Quad");
    REQUIRE(node);
    const auto* mesh = mesh_of(*node);
    REQUIRE(mesh);
    REQUIRE(mesh->primitives.size() == 1u);
    const auto& prim = mesh->primitives[0];
    check_primitive_invariants(prim);

    // A convex n-gon triangulates to n - 2 triangles: 4 - 2 = 2, times 3
    // corners each, of which the ends of the diagonal are shared.
    CHECK(prim.vertex_count == 4u);
    CHECK(prim.index_count == 6u);
    const auto indices = indices_of(prim);
    REQUIRE(indices.size() == 6u);
    REQUIRE(prim.attributes.size() == 4u);

    // The AABB is order-independent, so it is exact regardless of which
    // diagonal ufbx_triangulate_face picks: the four declared corners are
    // (0,0,0) (2,0,0) (2,2,0) (0,2,0).
    CHECK(prim.bounds.min[0] == 0.0f);
    CHECK(prim.bounds.min[1] == 0.0f);
    CHECK(prim.bounds.min[2] == 0.0f);
    CHECK(prim.bounds.max[0] == 2.0f);
    CHECK(prim.bounds.max[1] == 2.0f);
    CHECK(prim.bounds.max[2] == 0.0f);

    const auto* apos = find_attr(prim, ossia::attribute_semantic::position);
    const auto* anrm = find_attr(prim, ossia::attribute_semantic::normal);
    const auto* auv = find_attr(prim, ossia::attribute_semantic::texcoord0);
    REQUIRE(apos);
    REQUIRE(anrm);
    REQUIRE(auv);
    const float* p = attr_floats(prim, *apos);
    const float* n = attr_floats(prim, *anrm);
    const float* uv = attr_floats(prim, *auv);

    // Corner -> multiplicity. Splitting a quad along a diagonal reuses exactly
    // the two endpoints of that diagonal, so of the six emitted vertices two
    // corners appear twice and two appear once — true for either diagonal, so
    // this does not depend on ufbx's triangulation choice.
    const float corners[4][3]
        = {{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}};
    int seen[4] = {0, 0, 0, 0};
    for(const uint32_t v : indices)
    {
      INFO("quad vertex " << v);
      int which = -1;
      for(int c = 0; c < 4; c++)
        if(p[v * 3] == corners[c][0] && p[v * 3 + 1] == corners[c][1]
           && p[v * 3 + 2] == corners[c][2])
          which = c;
      REQUIRE(which >= 0); // every emitted position is a declared corner
      seen[which]++;

      // Every normal in the file is (0,0,1).
      CHECK(n[v * 3 + 0] == 0.0f);
      CHECK(n[v * 3 + 1] == 0.0f);
      CHECK(n[v * 3 + 2] == 1.0f);

      // The file pairs corner (x, y, 0) with UV (x/2, y/2) — (0,0)->(0,0),
      // (2,0)->(1,0), (2,2)->(1,1), (0,2)->(0,1). Halving is exact in binary,
      // so this per-vertex correspondence must hold exactly whatever order
      // triangulation emits: it pins that positions and UVs are indexed
      // through the SAME triangulated index, i.e. that the two streams are not
      // desynchronized.
      CHECK(uv[v * 2 + 0] == p[v * 3 + 0] / 2.0f);
      CHECK(uv[v * 2 + 1] == p[v * 3 + 1] / 2.0f);
    }
    int twice = 0, once = 0;
    for(int c = 0; c < 4; c++)
    {
      INFO("corner " << c << " seen " << seen[c] << " times");
      CHECK(seen[c] >= 1);
      if(seen[c] == 2)
        twice++;
      else if(seen[c] == 1)
        once++;
    }
    CHECK(twice == 2);
    CHECK(once == 2);
  }

  SECTION("BareMesh: no normals in the file, so ufbx generates the face normal")
  {
    const auto* node = root_named(state, "Bare");
    REQUIRE(node);
    const auto* mesh = mesh_of(*node);
    REQUIRE(mesh);
    REQUIRE(mesh->primitives.size() == 1u);
    const auto& prim = mesh->primitives[0];
    check_primitive_invariants(prim);

    CHECK(prim.vertex_count == 3u);

    // Positions only in the file, and no UVs means the mikktspace branch
    // cannot run, so exactly two attributes.
    REQUIRE(prim.attributes.size() == 2u);
    CHECK(prim.attributes[0].semantic == ossia::attribute_semantic::position);
    CHECK(prim.attributes[1].semantic == ossia::attribute_semantic::normal);
    CHECK_FALSE(find_attr(prim, ossia::attribute_semantic::texcoord0));
    CHECK_FALSE(find_attr(prim, ossia::attribute_semantic::tangent));

    const auto* apos = find_attr(prim, ossia::attribute_semantic::position);
    REQUIRE(apos);
    const float* p = attr_floats(prim, *apos);
    const float expected_pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    for(int i = 0; i < 9; i++)
    {
      INFO("position float " << i);
      CHECK(p[i] == expected_pos[i]);
    }

    // Closed form for the generated normal: the winding is (0,0,0) ->
    // (1,0,0) -> (0,1,0), so the face normal is
    // cross((1,0,0), (0,1,0)) = (0,0,1), already unit. There is no
    // LayerElementNormal in the fixture, so this value can ONLY come from
    // opts.generate_missing_normals.
    const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
    REQUIRE(nrm);
    const float* n = attr_floats(prim, *nrm);
    for(int v = 0; v < 3; v++)
    {
      INFO("generated normal " << v);
      CHECK(n[v * 3 + 0] == 0.0f);
      CHECK(n[v * 3 + 1] == 0.0f);
      CHECK(n[v * 3 + 2] == 1.0f);
    }
  }
}

// ===========================================================================
// (b) the binary container decodes to the same streams as the ASCII one
// ===========================================================================

TEST_CASE(
    "FBX binary: a synthesized 7400 binary container decodes identically to "
    "the equivalent ASCII document",
    "[threedim][fbx][loader][binary]")
{
  TempDir tmp;
  const auto bin_bytes = binary_tri_fbx();
  const auto bin_path = tmp.write("tri_binary.fbx", bin_bytes);
  const auto ascii_path = tmp.write("tri_ascii.fbx", ascii_tri_fbx);

  // The binary magic, spelled out here so a broken writer fails on the
  // container rather than deep inside ufbx.
  REQUIRE(bin_bytes.size() > 27);
  CHECK(bin_bytes.compare(0, 20, "Kaydara FBX Binary  ") == 0);
  CHECK(bin_bytes[20] == '\0');
  CHECK(bin_bytes[21] == '\x1a');
  CHECK(bin_bytes[22] == '\0');
  uint32_t ver = 0;
  std::memcpy(&ver, bin_bytes.data() + 23, 4);
  CHECK(ver == 7400u);

  auto bin = load_fbx(bin_path);
  REQUIRE(bin); // the binary reader accepts the container at all
  REQUIRE(bin->m_raw_state);
  auto txt = load_fbx(ascii_path);
  REQUIRE(txt);
  REQUIRE(txt->m_raw_state);

  const auto* bnode = root_named(*bin->m_raw_state, "Tri");
  const auto* tnode = root_named(*txt->m_raw_state, "Tri");
  REQUIRE(bnode);
  REQUIRE(tnode);
  const auto* bmesh = mesh_of(*bnode);
  const auto* tmesh = mesh_of(*tnode);
  REQUIRE(bmesh);
  REQUIRE(tmesh);
  REQUIRE(bmesh->primitives.size() == 1u);
  REQUIRE(tmesh->primitives.size() == 1u);
  const auto& bp = bmesh->primitives[0];
  const auto& tp = tmesh->primitives[0];
  check_primitive_invariants(bp);
  check_primitive_invariants(tp);

  // Both documents declare the same 1 triangular face over the same three
  // vertices, so both must produce 3 vertices with position + generated
  // normal and nothing else. The container is the only difference.
  CHECK(bp.vertex_count == 3u);
  CHECK(tp.vertex_count == 3u);
  REQUIRE(bp.attributes.size() == 2u);
  REQUIRE(tp.attributes.size() == 2u);

  const float expected_pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  const auto* bap = find_attr(bp, ossia::attribute_semantic::position);
  const auto* tap = find_attr(tp, ossia::attribute_semantic::position);
  REQUIRE(bap);
  REQUIRE(tap);
  const float* bpos = attr_floats(bp, *bap);
  const float* tpos = attr_floats(tp, *tap);
  for(int i = 0; i < 9; i++)
  {
    INFO("position float " << i);
    // The ASCII decimal literals and the binary64 payload denote the same
    // dyadic rationals, so this is exact on both sides, and equal.
    CHECK(bpos[i] == expected_pos[i]);
    CHECK(tpos[i] == expected_pos[i]);
  }

  // Same generated face normal (0,0,1) from both containers — see the closed
  // form in the BareMesh section above.
  const auto* bn = find_attr(bp, ossia::attribute_semantic::normal);
  const auto* tn = find_attr(tp, ossia::attribute_semantic::normal);
  REQUIRE(bn);
  REQUIRE(tn);
  const float* bnf = attr_floats(bp, *bn);
  const float* tnf = attr_floats(tp, *tn);
  for(int i = 0; i < 9; i++)
  {
    INFO("normal float " << i);
    CHECK(bnf[i] == tnf[i]);
    CHECK(bnf[i] == (i % 3 == 2 ? 1.0f : 0.0f));
  }

  // Bounds: the unit right triangle in the XY plane.
  CHECK(bp.bounds.min[0] == 0.0f);
  CHECK(bp.bounds.min[1] == 0.0f);
  CHECK(bp.bounds.min[2] == 0.0f);
  CHECK(bp.bounds.max[0] == 1.0f);
  CHECK(bp.bounds.max[1] == 1.0f);
  CHECK(bp.bounds.max[2] == 0.0f);
}

// ===========================================================================
// (c) truncation matrices, fork-isolated
// ===========================================================================

#if defined(THREEDIM_HAS_FORK)
namespace
{
// Read every byte every published buffer claims to own. Under ASan this turns
// a loader that publishes a stream shorter than its own vertex_count into a
// hard failure in the child rather than a silent half-scene; without ASan it
// still catches a null or short buffer through the explicit size check.
// std::abort() is the "contract violated" signal the forked parent reads off
// waitpid().
[[nodiscard]] double walk_streams(const ossia::mesh_primitive& prim)
{
  double sink = 0;
  for(std::size_t i = 0; i < prim.attributes.size(); i++)
  {
    const auto& a = prim.attributes[i];
    const std::size_t bpv = bytes_per_vertex(a.format);
    if(bpv == 0)
      std::abort(); // unknown format published
    const auto* bd = buffer_of(prim, a);
    if(!bd || !bd->data)
      std::abort(); // attribute pointing at nothing
    if(bd->byte_size < int64_t(a.byte_offset)
                           + int64_t(prim.vertex_count) * int64_t(bpv))
      std::abort(); // shorter than the vertex_count it advertises
    const auto* base = reinterpret_cast<const unsigned char*>(bd->data.get());
    for(int64_t b = 0; b < bd->byte_size; b++)
      sink += double(base[b]);
  }
  return sink;
}

void walk_node(const ossia::scene_node& n, double& sink)
{
  if(!n.children)
    return;
  for(const auto& payload : *n.children)
  {
    if(auto* mc = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      if(*mc)
        for(const auto& prim : (*mc)->primitives)
          sink += walk_streams(prim);
    }
    else if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      if(*child)
        walk_node(**child, sink);
    }
  }
}

// Child body for the "prefixes may be accepted, but never lie" contract: load
// the truncated file; if it is rejected we are done, and if it is accepted
// every stream it published must be fully readable.
void walk_or_abort(const std::string& path)
{
  auto parser = load_fbx(path);
  if(!parser || !parser->m_raw_state)
    return; // rejected — the acceptable outcome
  const auto& st = *parser->m_raw_state;
  if(!st.roots)
    return;
  volatile double sink = 0;
  for(const auto& r : *st.roots)
  {
    if(!r)
      std::abort(); // a null root in a published scene
    double local = 0;
    walk_node(*r, local);
    sink = sink + local;
  }
}

// Child body for the binary container, where acceptance itself is the
// violation: see the derivation in the fixture comment (absolute EndOffsets +
// a terminating NULL record at exactly EOF).
void reject_or_abort(const std::string& path)
{
  if(load_fbx(path))
    std::abort();
}

void truncation_matrix(
    const char* filename, const std::string& good, bool must_reject)
{
  TempDir tmp;

  // The untruncated fixture must load, or the truncations prove nothing.
  {
    const auto path = tmp.write(filename, good);
    auto parser = load_fbx(path);
    INFO("full fixture " << filename << " (" << good.size() << " bytes)");
    REQUIRE(parser);
    REQUIRE(parser->m_raw_state);
  }

  threedim_test::survives_each(
      good.size(),
      [&](std::size_t n) {
        const auto path = tmp.write(filename, std::string_view(good).substr(0, n));
        if(must_reject)
          reject_or_abort(path);
        else
          walk_or_abort(path);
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
    "FBX: a truncated file is never a crash and never a half-scene",
    "[threedim][fbx][malformed][truncation]")
{
  // Fork-isolated (tests/fixtures/score_test/ForkProbe.hpp): an aborting or
  // segfaulting parser must be one red CHECK, not a dead suite. Same shape as
  // tests/unit/AssetLoaderFailure.cpp and GltfLoaderTest.cpp's
  // glb_truncation_matrix.
  SECTION("binary 7400 container: EVERY strict prefix is rejected")
  {
    // Exact, and derived from the container rather than measured: each
    // record's EndOffset is an absolute file offset that a prefix pushes past
    // EOF, and the top level only terminates on a 13-byte NULL record that
    // sits at the very end of the file. There is no trailing padding in this
    // fixture, so no prefix can be a complete document.
    truncation_matrix("t_bin.fbx", binary_tri_fbx(), /*must_reject=*/true);
  }
  SECTION("ASCII 7500 scene: prefixes may parse, but never publish a lie")
  {
    // A text container has no length field, so a prefix that happens to cut on
    // a token boundary after the Objects block IS a well-formed document and
    // ufbx is right to accept it. The contract asserted is therefore the honest
    // one: no crash, and any scene that does come out must have every buffer it
    // advertises. This fixture has LayerElementNormal and LayerElementUV
    // arrays, so prefixes land in the middle of the normal and UV payloads.
    truncation_matrix(
        "t_ascii.fbx", std::string(ascii_scene_fbx), /*must_reject=*/false);
  }
}
#endif

// ===========================================================================
// (d) an optional real DCC-exported asset
// ===========================================================================

TEST_CASE(
    "FBX real asset: a DCC-exported cube yields 36 triangulated vertices and "
    "six axis normals",
    "[threedim][fbx][real-assets]")
{
  // A small .fbx in the corpus would be ideal; there is none, so this
  // leg is optional and SKIPs with the exact command. The named file is a
  // Blender 2.72 export of the default cube that ships inside the vendored ufbx
  // submodule's own sample set, so satisfying this needs no network.
  const auto path = assets_dir() / "blender_272_cube_7400_binary.fbx";
  const auto bytes = read_file(path);
  if(!bytes)
    SKIP(
        "no real .fbx in the corpus - "
        "cp 3rdparty/ufbx/data/blender_272_cube_7400_binary.fbx "
        "~/ossia/threedim-assets/   (or add a pinned "
        "`fetch <url> <sha256> <name>` line for a small .fbx to "
        "tests/integration/threedim-render/fetch-real-assets.sh)");

  // Independent header check: this must be a BINARY FBX, not something else
  // renamed. Magic per the container layout documented above.
  REQUIRE(bytes->size() > 27);
  REQUIRE(bytes->compare(0, 20, "Kaydara FBX Binary  ") == 0);

  auto parser = load_fbx(path.string());
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  const auto& state = *parser->m_raw_state;
  REQUIRE(state.roots);
  REQUIRE(state.roots->size() == 1u);

  const auto* mesh = mesh_of(*(*state.roots)[0]);
  REQUIRE(mesh);
  REQUIRE(mesh->primitives.size() == 1u);
  const auto& prim = mesh->primitives[0];
  check_primitive_invariants(prim);

  // Closed forms, from "a cube is six quad faces spanning [-1,1]^3":
  //   triangles = 6 faces x (4 - 2) = 12   -> vertices = 12 x 3 = 36
  CHECK(prim.vertex_count == 36u);

  CHECK(prim.bounds.min[0] == -1.0f);
  CHECK(prim.bounds.min[1] == -1.0f);
  CHECK(prim.bounds.min[2] == -1.0f);
  CHECK(prim.bounds.max[0] == 1.0f);
  CHECK(prim.bounds.max[1] == 1.0f);
  CHECK(prim.bounds.max[2] == 1.0f);

  // Every emitted position is a cube corner: each coordinate is exactly +-1.
  const auto* apos = find_attr(prim, ossia::attribute_semantic::position);
  REQUIRE(apos);
  const float* p = attr_floats(prim, *apos);
  for(uint32_t v = 0; v < prim.vertex_count; v++)
  {
    INFO("cube vertex " << v);
    for(int c = 0; c < 3; c++)
      CHECK((p[v * 3 + c] == 1.0f || p[v * 3 + c] == -1.0f));
  }

  // Normals: a flat-shaded axis-aligned box has exactly the six unit axis
  // normals, one per face, and each face contributes 2 triangles = 6 emitted
  // vertices. So each of +-X / +-Y / +-Z must appear exactly 6 times and
  // nothing else may appear.
  const auto* nrm = find_attr(prim, ossia::attribute_semantic::normal);
  REQUIRE(nrm);
  const float* n = attr_floats(prim, *nrm);
  int axis_hits[6] = {0, 0, 0, 0, 0, 0}; // +X -X +Y -Y +Z -Z
  for(uint32_t v = 0; v < prim.vertex_count; v++)
  {
    INFO("cube normal " << v);
    const float x = n[v * 3], y = n[v * 3 + 1], z = n[v * 3 + 2];
    int which = -1;
    if(x == 1.0f && y == 0.0f && z == 0.0f)
      which = 0;
    else if(x == -1.0f && y == 0.0f && z == 0.0f)
      which = 1;
    else if(x == 0.0f && y == 1.0f && z == 0.0f)
      which = 2;
    else if(x == 0.0f && y == -1.0f && z == 0.0f)
      which = 3;
    else if(x == 0.0f && y == 0.0f && z == 1.0f)
      which = 4;
    else if(x == 0.0f && y == 0.0f && z == -1.0f)
      which = 5;
    REQUIRE(which >= 0);
    axis_hits[which]++;
  }
  for(int a = 0; a < 6; a++)
  {
    INFO("axis normal " << a);
    CHECK(axis_hits[a] == 6);
  }

  // This export carries no UV set, so the mikktspace branch does not fire:
  // position + normal only. The invariant
  // "normals + UVs implies tangents", asserted in check_primitive_invariants,
  // is the part that holds for any other .fbx someone drops in here.
  CHECK(prim.attributes.size() == 2u);
}

TEST_CASE("Corners are one vertex only when all of their attributes are the same", "[fbx]")
{
  using Threedim::share_vertices;
  const auto floats = [](std::vector<float> v) {
    return std::make_shared<std::vector<float>>(std::move(v));
  };
  // Two triangles of a quad: corners 0 / 3 and 2 / 4 are at the same place.
  const std::vector<float> positions{0, 0, 0, 1, 0, 0, 1, 1, 0,
                                     0, 0, 0, 1, 1, 0, 0, 1, 0};
  const std::vector<float> normals{0, 0, 1, 0, 0, 1, 0, 0, 1,
                                   0, 0, 1, 0, 0, 1, 0, 0, 1};
  const std::vector<float> uvs{0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
  const std::vector<float> colors(24, 0.5f);
  const std::vector<float> weights{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0,
                                   1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
  const std::vector<uint16_t> joints(24, 3);

  const auto run = [&](auto pos, auto nor, auto uv, auto col, auto wei,
                       std::vector<uint16_t> joi) {
    auto p = floats(pos), n = floats(nor), t = floats(uv), c = floats(col),
         w = floats(wei);
    auto j = std::make_shared<std::vector<uint16_t>>(joi);
    uint32_t count = 6;
    const auto indices
        = share_vertices(count, p, n, t, c, std::shared_ptr<std::vector<float>>{}, j, w);
    if(!indices)
    {
      CHECK(count == 6u);
      CHECK(*p == pos);
      return count;
    }
    REQUIRE(indices->size() == 6u);
    // Bit for bit, through the indices
    const auto same = [&](const auto& kept, const auto& given) {
      const std::size_t n = given.size() / 6;
      REQUIRE(kept.size() == count * n);
      for(std::size_t i = 0; i < 6; i++)
        CHECK(
            std::memcmp(
                kept.data() + (*indices)[i] * n, given.data() + i * n,
                n * sizeof(given[0]))
            == 0);
    };
    same(*p, pos);
    same(*n, nor);
    same(*t, uv);
    same(*c, col);
    same(*w, wei);
    same(*j, joi);
    return count;
  };

  CHECK(run(positions, normals, uvs, colors, weights, joints) == 4u);

  // A seam in any one attribute keeps the corner 3 apart from the corner 0.
  auto split = positions;
  split[9] = -0.f; // Equal to 0, but not the same bytes
  CHECK(run(split, normals, uvs, colors, weights, joints) == 5u);
  split = normals;
  split[9] = 1.f;
  CHECK(run(positions, split, uvs, colors, weights, joints) == 5u);
  split = uvs;
  split[6] = 0.25f;
  CHECK(run(positions, normals, split, colors, weights, joints) == 5u);
  split = colors;
  split[15] = 1.f;
  CHECK(run(positions, normals, uvs, split, weights, joints) == 5u);
  split = weights;
  split[13] = 0.5f;
  CHECK(run(positions, normals, uvs, colors, split, joints) == 5u);
  auto other_joint = joints;
  other_joint[12] = 4;
  CHECK(run(positions, normals, uvs, colors, weights, other_joint) == 5u);

  // Nothing to share: left as it is.
  std::vector<float> distinct(18);
  for(int i = 0; i < 18; i++)
    distinct[i] = float(i);
  CHECK(run(distinct, normals, uvs, colors, weights, joints) == 6u);
}

namespace
{
// A 4 x 4 DXT5 image: red, its alpha between these two, the second one only for
// a texel of the first row.
std::string red_dds(int alpha, int other)
{
  std::string s = "DDS ";
  for(uint32_t v : {124u, 0x1007u, 4u, 4u, 0u, 0u, 0u})
    put(s, v);
  s.append(44, '\0');
  put(s, uint32_t(32));
  put(s, uint32_t(4));
  s += "DXT5";
  s.append(20, '\0');
  put(s, uint32_t(0x1000));
  s.append(16, '\0');
  put(s, uint64_t(alpha | other << 8 | 1 << 16));
  put(s, uint32_t(0xF800F800));
  put(s, uint32_t(0));
  return s;
}
}

TEST_CASE("FBX textures: found from the folder of the file, one source each, V up", "[fbx]")
{
  TempDir tmp;
  fs::create_directories(tmp.dir / "tex");
  fs::create_directories(tmp.dir / "models");
  fs::create_directories(tmp.dir / "elsewhere");
  tmp.write("tex/Red.dds", red_dds(255, 0));
  tmp.write("tex/solid.dds", red_dds(255, 255));
  tmp.write("tex/empty.dds", red_dds(0, 0));
  tmp.write("tex/other.png", "not an image");
  tmp.write("models/near.dds", red_dds(255, 0));
  const auto elsewhere = tmp.write("elsewhere/far.dds", red_dds(255, 0));

  // Two materials with a texture of the same file, and others with their own.
  // The absolute paths are those of the machine that wrote the FBX, except for
  // the last materials: a file elsewhere, and one found next to the FBX only.
  std::string doc = ascii_tri_fbx;
  const auto insert = [&](std::string_view before, const std::string& text) {
    const auto at = doc.rfind(before);
    REQUIRE(at != std::string::npos);
    doc.insert(at, text);
  };
  std::string objects, links;
  const std::string files[] = {"red.dds", "red.dds", "other.png", "solid.dds",
                               "empty.dds", "", ""};
  for(int i = 0; i < 7; i++)
  {
    const auto n = std::to_string(i);
    const std::string& file = files[i];
    const std::string absolute
        = i == 6   ? "C:\\nowhere\\Near.dds"
          : i == 5 ? std::string(elsewhere)
                   : "C:\\nowhere\\tex\\" + file;
    const std::string relative = i == 6   ? "..\\gone\\near.dds"
                                 : i == 5 ? "..\\gone\\far.dds"
                                          : "..\\tex\\" + file;
    objects += "\tMaterial: 300" + n + ", \"Material::m" + n
               + "\", \"\" {\n\t\tVersion: 102\n\t\tShadingModel: \"phong\"\n\t}\n"
                 "\tTexture: 400" + n + ", \"Texture::t" + n
               + "\", \"\" {\n\t\tType: \"TextureVideoClip\"\n\t\tVersion: 202\n"
                 "\t\tFileName: \"" + absolute
               + "\"\n\t\tRelativeFilename: \"" + relative + "\"\n\t}\n";
    links += "\tC: \"OO\",300" + n + ",2000\n\tC: \"OP\",400" + n + ",300" + n
             + ", \"DiffuseColor\"\n";
  }
  insert("}\nConnections:", objects);
  insert("}\n", links);
  // Each material on a triangle of its own
  const auto replace = [&](std::string_view what, std::string_view with) {
    const auto at = doc.find(what);
    REQUIRE(at != std::string::npos);
    doc.replace(at, what.size(), with);
  };
  replace("PolygonVertexIndex: *3 {\n\t\t\ta: 0,1,-3", 
          "PolygonVertexIndex: *21 {\n\t\t\ta: 0,1,-3,0,1,-3,0,1,-3,0,1,-3,0,1,-3,0,1,-3,0,1,-3");
  replace("GeometryVersion: 124\n", R"(GeometryVersion: 124
		LayerElementMaterial: 0 {
			Version: 101
			Name: ""
			MappingInformationType: "ByPolygon"
			ReferenceInformationType: "IndexToDirect"
			Materials: *7 {
				a: 0,1,2,3,4,5,6
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementMaterial"
				TypedIndex: 0
			}
		}
)");

  const auto parser = load_fbx(tmp.write("models/textured.fbx", doc));
  REQUIRE(parser);
  REQUIRE(parser->m_raw_state);
  REQUIRE(parser->m_raw_state->materials);
  const auto& mats = *parser->m_raw_state->materials;
  REQUIRE(mats.size() == 7u);
  for(int i = 0; i < 5; i++)
  {
    const auto& t = mats[i]->base_color_texture;
    REQUIRE(t.source);
    CHECK(fs::exists(t.source->file_path));
    CHECK(fs::weakly_canonical(t.source->file_path).parent_path()
        == fs::weakly_canonical(tmp.dir / "tex"));
    // The first row of an image is its top one, and V = 0 its bottom.
    CHECK(t.uv_transform.offset[1] == 1.f);
    CHECK(t.uv_transform.scale[1] == -1.f);
    CHECK(t.uv_transform.scale[0] == 1.f);
  }
  CHECK(mats[0]->base_color_texture.source == mats[1]->base_color_texture.source);
  CHECK(mats[0]->base_color_texture.source != mats[2]->base_color_texture.source);
  CHECK(fs::equivalent(mats[5]->base_color_texture.source->file_path, elsewhere));
  CHECK(fs::equivalent(
      mats[6]->base_color_texture.source->file_path, tmp.dir / "models/near.dds"));
  // The alpha of a DDS base colour is a cut-out, unless it says nothing.
  CHECK(mats[0]->alpha == ossia::alpha_mode::mask);
  CHECK(mats[3]->alpha == ossia::alpha_mode::opaque_);
  CHECK(mats[4]->alpha == ossia::alpha_mode::opaque_);
  CHECK(mats[2]->alpha == ossia::alpha_mode::opaque_);

  // The DDS was given to the task pool.
  const auto image
      = score::gfx::takeDecodedTexture(*mats[0]->base_color_texture.source);
  REQUIRE(image);
  CHECK(image->pixelColor(1, 1) == QColor(255, 0, 0));
  CHECK(!score::gfx::takeDecodedTexture(*mats[2]->base_color_texture.source));
}
