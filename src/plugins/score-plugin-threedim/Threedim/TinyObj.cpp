#include "TinyObj.hpp"

#define TINYOBJLOADER_IMPLEMENTATION
// #define TINYOBJLOADER_USE_MAPBOX_EARCUT
#include "../3rdparty/tiny_obj_loader.h"

#include <ossia/detail/flat_set.hpp>

#include <mikktspace.h>

#include <QByteArray>
#include <QDebug>
#include <QElapsedTimer>

#include <algorithm>
#include <string>
#include <string_view>

namespace Threedim
{

// MikkTSpace callback data: operates on a single flat buffer
// where positions, texcoords, normals, and tangents are stored
// as separate SoA arrays for a given mesh shape.
struct MikkTSpaceUserData
{
  const float* positions; // 3 floats per vertex
  const float* texcoords; // 2 floats per vertex
  const float* normals;   // 3 floats per vertex
  float* tangents;        // 4 floats per vertex (output)
  int num_faces;
};

static int mts_getNumFaces(const SMikkTSpaceContext* ctx)
{
  auto* ud = static_cast<MikkTSpaceUserData*>(ctx->m_pUserData);
  return ud->num_faces;
}

static int mts_getNumVerticesOfFace(const SMikkTSpaceContext*, int)
{
  return 3;
}

static void mts_getPosition(const SMikkTSpaceContext* ctx, float out[], int iFace, int iVert)
{
  auto* ud = static_cast<MikkTSpaceUserData*>(ctx->m_pUserData);
  int idx = iFace * 3 + iVert;
  out[0] = ud->positions[idx * 3 + 0];
  out[1] = ud->positions[idx * 3 + 1];
  out[2] = ud->positions[idx * 3 + 2];
}

static void mts_getNormal(const SMikkTSpaceContext* ctx, float out[], int iFace, int iVert)
{
  auto* ud = static_cast<MikkTSpaceUserData*>(ctx->m_pUserData);
  int idx = iFace * 3 + iVert;
  out[0] = ud->normals[idx * 3 + 0];
  out[1] = ud->normals[idx * 3 + 1];
  out[2] = ud->normals[idx * 3 + 2];
}

static void mts_getTexCoord(const SMikkTSpaceContext* ctx, float out[], int iFace, int iVert)
{
  auto* ud = static_cast<MikkTSpaceUserData*>(ctx->m_pUserData);
  int idx = iFace * 3 + iVert;
  out[0] = ud->texcoords[idx * 2 + 0];
  out[1] = ud->texcoords[idx * 2 + 1];
}

static void mts_setTSpaceBasic(
    const SMikkTSpaceContext* ctx, const float tangent[], float fSign,
    int iFace, int iVert)
{
  auto* ud = static_cast<MikkTSpaceUserData*>(ctx->m_pUserData);
  int idx = iFace * 3 + iVert;
  ud->tangents[idx * 4 + 0] = tangent[0];
  ud->tangents[idx * 4 + 1] = tangent[1];
  ud->tangents[idx * 4 + 2] = tangent[2];
  ud->tangents[idx * 4 + 3] = fSign;
}

std::vector<mesh>
ObjFromString(std::string_view obj_data, std::string_view mtl_data, float_vec& buf)
{
  tinyobj::ObjReaderConfig reader_config;

  tinyobj::ObjReader reader;

  QElapsedTimer e;
  e.start();
  if (!reader.ParseFromString(obj_data, mtl_data, reader_config))
  {
    if (!reader.Error().empty())
    {
      qDebug() << "TinyObjReader: " << reader.Error().c_str();
    }
    return {};
  }

  if (!reader.Warning().empty())
  {
    qDebug() << "TinyObjReader: " << reader.Warning().c_str();
  }

  return meshesFromObj(reader.GetAttrib(), reader.GetShapes(), buf);
}

// A file of which something is missing has the same line for each of its faces.
static void printMessages(const std::string& messages)
{
  static constexpr std::size_t max_lines = 10;
  ossia::flat_set<std::string_view> lines;
  for (std::string_view rest = messages; !rest.empty() && lines.size() < max_lines;)
  {
    const auto end = std::min(rest.find('\n'), rest.size());
    if (const auto line = rest.substr(0, end); lines.insert(line).second)
      qDebug() << "TinyObjReader: " << QByteArray(line.data(), qsizetype(line.size()));
    rest.remove_prefix(std::min(end + 1, rest.size()));
  }
}

bool readObj(
    std::string_view obj_data, tinyobj::MaterialReader& mtl, tinyobj::attrib_t& attrib,
    std::vector<tinyobj::shape_t>& shapes, std::vector<tinyobj::material_t>& materials)
{
  std::string warnings, errors;
  tinyobj::view_istream<char> stream(obj_data);
  const bool ok = tinyobj::LoadObj(
      &attrib, &shapes, &materials, &warnings, &errors, &stream, &mtl,
      /*triangulate=*/true, /*default_vcols_fallback=*/false);
  printMessages(errors);
  printMessages(warnings);
  return ok;
}

std::vector<mesh> meshesFromObj(
    const tinyobj::attrib_t& attrib, const std::vector<tinyobj::shape_t>& shapes,
    float_vec& buf)
{
  if (shapes.empty())
    return {};

  int64_t total_vertices = 0;
  for (auto& shape : shapes)
  {
    total_vertices += shape.mesh.num_face_vertices.size() * 3;
  }

  const bool texcoords = !attrib.texcoords.empty();
  const bool normals = !attrib.normals.empty();
  const bool gen_tangents = texcoords && normals;

  // tinyobjloader does not bounds-check face indices: fixIndex() returns
  // idx-1 for any positive value with no upper bound, and a vertex triple
  // that omits a component leaves that component's index at its -1 default.
  // A malformed .obj can therefore produce vertex/texcoord/normal indices
  // that are out of range (or -1) and index far past the attrib arrays
  // below. Capture the valid element counts so every corner dereference
  // can be range-checked (mirrors the glTF guard in TangentUtils.hpp).
  const int64_t attrib_positions = int64_t(attrib.vertices.size()) / 3;
  const int64_t attrib_texcoords = int64_t(attrib.texcoords.size()) / 2;
  const int64_t attrib_normals = int64_t(attrib.normals.size()) / 3;

  std::size_t float_count = total_vertices * 3 + (normals ? total_vertices * 3 : 0)
                            + (texcoords ? total_vertices * 2 : 0)
                            + (gen_tangents ? total_vertices * 4 : 0);

  // 3 float per vertex for position, 3 per vertex for normal
  buf.clear();
  buf.resize(float_count, 0.); // boost::container::default_init);

  int64_t pos_offset = 0;
  int64_t texcoord_offset = 0;
  int64_t normal_offset = 0;
  int64_t tangent_offset = 0;
  if (texcoords)
  {
    texcoord_offset = total_vertices * 3;
    if (normals)
    {
      normal_offset = texcoord_offset + total_vertices * 2;
      tangent_offset = normal_offset + total_vertices * 3;
    }
  }
  else if (normals)
  {
    normal_offset = total_vertices * 3;
  }
  float* pos = buf.data() + pos_offset;
  float* tc = buf.data() + texcoord_offset;
  float* norm = buf.data() + normal_offset;

  std::vector<mesh> res;
  for (auto& shape : shapes)
  {
    const auto faces = shape.mesh.num_face_vertices.size();
    const auto vertices = faces * 3;

    res.push_back(
        {.vertices = int64_t(vertices),
         .pos_offset = pos_offset,
         .texcoord_offset = texcoord_offset,
         .normal_offset = normal_offset,
         .tangent_offset = tangent_offset,
         .texcoord = texcoords,
         .normals = normals,
         .tangents = gen_tangents});

    size_t index_offset = 0;

    if (texcoords && normals)
    {
      for (auto fv : shape.mesh.num_face_vertices)
      {
        if (fv != 3)
          return {};
        for (auto v = 0; v < 3; v++)
        {
          const auto idx = shape.mesh.indices[index_offset + v];
          const int vi = idx.vertex_index;
          if(vi < 0 || vi >= attrib_positions)
            return {};
          *pos++ = attrib.vertices[3 * size_t(vi) + 0];
          *pos++ = attrib.vertices[3 * size_t(vi) + 1];
          *pos++ = attrib.vertices[3 * size_t(vi) + 2];

          const int ti = idx.texcoord_index;
          if(ti >= 0 && ti < attrib_texcoords)
          {
            *tc++ = attrib.texcoords[2 * size_t(ti) + 0];
            *tc++ = attrib.texcoords[2 * size_t(ti) + 1];
          }
          else
          {
            *tc++ = 0.f;
            *tc++ = 0.f;
          }

          const int ni = idx.normal_index;
          if(ni >= 0 && ni < attrib_normals)
          {
            *norm++ = attrib.normals[3 * size_t(ni) + 0];
            *norm++ = attrib.normals[3 * size_t(ni) + 1];
            *norm++ = attrib.normals[3 * size_t(ni) + 2];
          }
          else
          {
            *norm++ = 0.f;
            *norm++ = 0.f;
            *norm++ = 0.f;
          }
        }
        index_offset += 3;
      }

      pos_offset += vertices * 3;
      texcoord_offset += vertices * 2;
      normal_offset += vertices * 3;
      tangent_offset += vertices * 4;
    }
    else if (normals)
    {
      for (size_t fv : shape.mesh.num_face_vertices)
      {
        if (fv != 3)
          return {};
        for (size_t v = 0; v < 3; v++)
        {
          const auto idx = shape.mesh.indices[index_offset + v];
          const int vi = idx.vertex_index;
          if(vi < 0 || vi >= attrib_positions)
            return {};
          *pos++ = attrib.vertices[3 * size_t(vi) + 0];
          *pos++ = attrib.vertices[3 * size_t(vi) + 1];
          *pos++ = attrib.vertices[3 * size_t(vi) + 2];

          const int ni = idx.normal_index;
          if(ni >= 0 && ni < attrib_normals)
          {
            *norm++ = attrib.normals[3 * size_t(ni) + 0];
            *norm++ = attrib.normals[3 * size_t(ni) + 1];
            *norm++ = attrib.normals[3 * size_t(ni) + 2];
          }
          else
          {
            *norm++ = 0.f;
            *norm++ = 0.f;
            *norm++ = 0.f;
          }
        }
        index_offset += 3;
      }
      pos_offset += vertices * 3;
      normal_offset += vertices * 3;
    }
    else if (texcoords)
    {
      for (size_t fv : shape.mesh.num_face_vertices)
      {
        if (fv != 3)
          return {};
        for (size_t v = 0; v < 3; v++)
        {
          const auto idx = shape.mesh.indices[index_offset + v];
          const int vi = idx.vertex_index;
          if(vi < 0 || vi >= attrib_positions)
            return {};
          *pos++ = attrib.vertices[3 * size_t(vi) + 0];
          *pos++ = attrib.vertices[3 * size_t(vi) + 1];
          *pos++ = attrib.vertices[3 * size_t(vi) + 2];

          const int ti = idx.texcoord_index;
          if(ti >= 0 && ti < attrib_texcoords)
          {
            *tc++ = attrib.texcoords[2 * size_t(ti) + 0];
            *tc++ = attrib.texcoords[2 * size_t(ti) + 1];
          }
          else
          {
            *tc++ = 0.f;
            *tc++ = 0.f;
          }
        }
        index_offset += 3;
      }
      pos_offset += vertices * 3;
      texcoord_offset += vertices * 2;
    }
    else
    {
      for (size_t fv : shape.mesh.num_face_vertices)
      {
        if (fv != 3)
          return {};
        for (size_t v = 0; v < 3; v++)
        {
          const auto idx = shape.mesh.indices[index_offset + v];
          const int vi = idx.vertex_index;
          if(vi < 0 || vi >= attrib_positions)
            return {};
          *pos++ = attrib.vertices[3 * size_t(vi) + 0];
          *pos++ = attrib.vertices[3 * size_t(vi) + 1];
          *pos++ = attrib.vertices[3 * size_t(vi) + 2];
        }
        index_offset += 3;
      }
      pos_offset += vertices * 3;
    }
  }

  // Generate tangents via MikkTSpace for shapes that have both texcoords and normals
  if (gen_tangents)
  {
    SMikkTSpaceInterface iface{};
    iface.m_getNumFaces = mts_getNumFaces;
    iface.m_getNumVerticesOfFace = mts_getNumVerticesOfFace;
    iface.m_getPosition = mts_getPosition;
    iface.m_getNormal = mts_getNormal;
    iface.m_getTexCoord = mts_getTexCoord;
    iface.m_setTSpaceBasic = mts_setTSpaceBasic;

    for (auto& m : res)
    {
      if (!m.tangents)
        continue;

      MikkTSpaceUserData ud;
      ud.positions = buf.data() + m.pos_offset;
      ud.texcoords = buf.data() + m.texcoord_offset;
      ud.normals = buf.data() + m.normal_offset;
      ud.tangents = buf.data() + m.tangent_offset;
      ud.num_faces = m.vertices / 3;

      SMikkTSpaceContext ctx;
      ctx.m_pInterface = &iface;
      ctx.m_pUserData = &ud;

      genTangSpaceDefault(&ctx);
    }
  }

  return res;
}

std::vector<mesh> ObjFromString(std::string_view obj_data, float_vec& data)
{
  std::string default_mtl = R"(newmtl default
Ka  0.1986  0.0000  0.0000
Kd  0.5922  0.0166  0.0000
Ks  0.5974  0.2084  0.2084
illum 2
Ns 100.2237
)";

  return ObjFromString(obj_data, default_mtl, data);
}

}
