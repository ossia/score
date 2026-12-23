#include "ObjScene.hpp"

#include "AssetFolder.hpp"
#include "AssetImages.hpp"
#include "MeshBuffers.hpp"
#include "TinyObj.hpp"

#include <Gfx/Graph/TextureDecodeQueue.hpp>
#include <Gfx/Graph/TextureLoader.hpp>

#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/string_map.hpp>

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QString>

#include "../3rdparty/tiny_obj_loader.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Threedim
{
namespace
{
// What tinyobjloader cannot tell apart from a value of the file: whether the
// file gives one. Every material starts with these lines, which its own replace.
constexpr std::string_view material_defaults = "Kd 1 1 1\nKs -1 -1 -1\nPr -1\n";

// The material files that an OBJ names, all of them read when tinyobjloader asks
// for the first one. It gives their names cut at the spaces and without their
// "\\", so they are read from the text here.
class MtlReader final : public tinyobj::MaterialReader
{
public:
  MtlReader(AssetFolder& folder, std::string_view obj)
      : m_folder{folder}
      , m_obj{obj}
  {
  }

  bool operator()(
      const std::string&, std::vector<tinyobj::material_t>* materials,
      std::map<std::string, int>* names, std::string* warnings,
      std::string* errors) override
  {
    if(m_read)
      return true;
    m_read = true;

    const auto read = [&](const QString& path) {
      if(m_files.insert(path).second)
        tinyobj::LoadMtl(names, materials, text(path).get(), warnings, errors);
    };
    ossia::flat_set<std::string, std::less<>> lines;
    forEachLine(m_obj, [&](std::string_view line) {
      static constexpr std::string_view keyword = "mtllib";
      line = trimmed(line);
      if(!line.starts_with(keyword) || line.size() == keyword.size()
         || !isSpace(line[keyword.size()]))
        return;
      line = trimmed(line.substr(keyword.size()));
      if(line.empty() || !lines.emplace(line).second)
        return;
      // One name with spaces in it, some of them escaped, or several names.
      std::string unescaped{line};
      for(auto i = unescaped.find("\\ "); i != std::string::npos;
          i = unescaped.find("\\ ", i))
        unescaped.erase(i, 1);
      for(const std::string_view name : {line, std::string_view{unescaped}})
        if(const auto path = m_folder.find(name); !path.isEmpty())
          return read(path);

      bool found = false;
      while(!line.empty())
      {
        const auto end = std::min(line.find_first_of(" \t"), line.size());
        if(const auto path = m_folder.find(line.substr(0, end)); !path.isEmpty())
        {
          read(path);
          found = true;
        }
        line = trimmed(line.substr(end));
      }
      if(!found && missing++ == 0)
        example = unescaped.substr(0, 200);
    });
    return true;
  }

  int missing{};
  std::string example;

private:
  static bool isSpace(char c) noexcept { return c == ' ' || c == '\t'; }

  static std::string_view trimmed(std::string_view s) noexcept
  {
    while(!s.empty() && isSpace(s.front()))
      s.remove_prefix(1);
    while(!s.empty() && isSpace(s.back()))
      s.remove_suffix(1);
    return s;
  }

  // The lines can end with LF, CR LF, or CR alone.
  template <typename F>
  static void forEachLine(std::string_view text, F&& f)
  {
    while(!text.empty())
    {
      const auto end = std::min(text.find_first_of("\r\n"), text.size());
      f(text.substr(0, end));
      text.remove_prefix(std::min(end + 1, text.size()));
    }
  }

  static std::unique_ptr<std::istream> text(const QString& path)
  {
    QFile file{path};
    QByteArray bytes;
    if(file.open(QIODevice::ReadOnly))
      bytes = file.readAll();
    std::string out;
    out.reserve(std::size_t(bytes.size()));
    forEachLine({bytes.constData(), std::size_t(bytes.size())}, [&](auto line) {
      out.append(line);
      out += '\n';
      if(trimmed(line).starts_with("newmtl"))
        out += material_defaults;
    });
    return std::make_unique<std::istringstream>(std::move(out));
  }

  AssetFolder& m_folder;
  std::string_view m_obj;
  ossia::flat_set<QString> m_files;
  bool m_read{};
};

class MaterialBuilder
{
public:
  explicit MaterialBuilder(AssetFolder& folder)
      : m_folder{folder}
  {
  }

  std::shared_ptr<ossia::material_component> operator()(const tinyobj::material_t& m)
  {
    auto out = std::make_shared<ossia::material_component>();
    out->tag = m.name;
    out->stable_id = ossia::mint_stable_id();

    std::copy_n(m.diffuse, 3, out->base_color_factor);
    // Some versions of Blender write 0 for what is solid. Nothing would be seen of
    // a material for which it is true.
    if(m.dissolve > 0.f)
      out->base_color_factor[3] = std::min(float(m.dissolve), 1.f);
    setTexture(out->base_color_texture, m.diffuse_texname, m.diffuse_texopt);
    if(out->base_color_factor[3] < 0.999f)
      out->alpha = ossia::alpha_mode::blend;
    else if(isCutOut(out->base_color_texture))
      out->alpha = ossia::alpha_mode::mask;

    // Blinn-Phong's exponent: that of the GGX lobe is 2 / alpha^2 - 2, with
    // alpha the square of the roughness.
    out->metallic_factor = std::clamp(float(m.metallic), 0.f, 1.f);
    out->roughness_factor
        = m.roughness >= 0.f
              ? std::min(float(m.roughness), 1.f)
              : std::pow(2.f / (std::max(float(m.shininess), 0.f) + 2.f), 0.25f);
    setMetalRough(*out, m);

    if(m.specular[0] >= 0.f)
      std::copy_n(m.specular, 3, out->specular.color_factor);
    setTexture(out->specular.color_texture, m.specular_texname, m.specular_texopt);
    // 1 is what most writers put for "not set": air, without any reflection.
    if(m.ior > 1.f)
      out->ior = m.ior;

    std::copy_n(m.emission, 3, out->emissive_factor);
    setTexture(out->emissive_texture, m.emissive_texname, m.emissive_texopt);
    if(out->emissive_texture.source
       && std::all_of(m.emission, m.emission + 3, [](float v) { return v == 0.f; }))
      std::fill_n(out->emissive_factor, 3, 1.f);

    setNormalMap(*out, m);

    // Often the image that the base colour has already, for its alpha.
    if(!m.alpha_texname.empty() && m.alpha_texname != m.diffuse_texname
       && m_opacities++ == 0)
      m_opacityExample = m.alpha_texname;

    out->clearcoat.factor = m.clearcoat_thickness;
    out->clearcoat.roughness_factor = m.clearcoat_roughness;
    std::fill_n(out->sheen.color_factor, 3, float(m.sheen));
    out->anisotropy.strength = m.anisotropy;
    out->anisotropy.rotation = m.anisotropy_rotation;
    return out;
  }

  int opacities() const noexcept { return m_opacities; }
  const std::string& opacityExample() const noexcept { return m_opacityExample; }
  int missing() const noexcept { return m_missing; }
  const std::string& missingExample() const noexcept { return m_example; }

private:
  using source_ptr = std::shared_ptr<const ossia::texture_source>;

  source_ptr source(const std::string& name)
  {
    if(name.empty())
      return {};
    const auto [it, inserted] = m_sources.try_emplace(name);
    if(inserted)
    {
      ossia::texture_source src;
      src.file_path = m_folder.find(name).toStdString();
      if(src.file_path.empty())
      {
        if(m_missing++ == 0)
          m_example = name;
      }
      else
      {
        hashTextureSource(src);
        src.mime_type += v_up_parameter;
        it->second = score::gfx::decodeTextureAhead(std::move(src));
      }
    }
    return it->second;
  }

  void setTexture(
      ossia::texture_ref& ref, const std::string& name,
      const tinyobj::texture_option_t& options)
  {
    ref.source = source(name);
    if(!ref.source)
      return;
    for(int i = 0; i < 2; i++)
    {
      ref.uv_transform.offset[i] = options.origin_offset[i];
      ref.uv_transform.scale[i] = options.scale[i];
    }
    setVUp(ref);
    if(options.clamp)
      ref.sampler.wrap_s = ref.sampler.wrap_t = ossia::CLAMP_TO_EDGE;
  }

  // Decoding an image to know costs as much as the image.
  bool isCutOut(const ossia::texture_ref& ref)
  {
    if(!ref.source)
      return false;
    const auto [it, inserted] = m_cutOuts.try_emplace(ref.source->file_path, false);
    if(inserted)
      it->second
          = score::gfx::imageIsCutOut(QString::fromStdString(ref.source->file_path));
    return it->second;
  }

  // One texture holds both, the roughness in its green and the metalness in its
  // blue. An OBJ has two images: they are used when they are the same one, or
  // when there is only a roughness and the material is no metal.
  void setMetalRough(ossia::material_component& out, const tinyobj::material_t& m)
  {
    const bool rough = !m.roughness_texname.empty();
    const bool same = rough && m.roughness_texname == m.metallic_texname;
    if(!same && !(rough && m.metallic_texname.empty() && m.metallic <= 0.f))
      return;
    setTexture(out.metallic_roughness_texture, m.roughness_texname, m.roughness_texopt);
    if(!out.metallic_roughness_texture.source)
      return;
    if(m.roughness < 0.f)
      out.roughness_factor = 1.f;
    if(same && m.metallic <= 0.f)
      out.metallic_factor = 1.f;
  }

  // `norm` is a normal map. `bump` is a height, but many files have a normal
  // map there, which its colours tell. The renderers have no use for a height.
  void setNormalMap(ossia::material_component& out, const tinyobj::material_t& m)
  {
    if(!m.normal_texname.empty())
      setTexture(out.normal_texture, m.normal_texname, m.normal_texopt);
    else if(!m.bump_texname.empty() && isNormalMap(m.bump_texname))
    {
      setTexture(out.normal_texture, m.bump_texname, m.bump_texopt);
      out.normal_scale = m.bump_texopt.bump_multiplier;
    }
  }

  bool isNormalMap(const std::string& name)
  {
    const auto [it, inserted] = m_normalMaps.try_emplace(name, false);
    if(!inserted)
      return it->second;
    const auto src = source(name);
    if(!src)
      return false;

    QImageReader reader{QString::fromStdString(src->file_path)};
    reader.setScaledSize({16, 16});
    QImage image = reader.read();
    if(image.isNull())
      if(auto decoded
         = score::gfx::decodeImageFromPath(QString::fromStdString(src->file_path)))
        image = decoded->image.scaled(16, 16);
    if(image.isNull() || image.isGrayscale())
      return false;
    int64_t r = 0, g = 0, b = 0;
    for(int y = 0; y < image.height(); y++)
      for(int x = 0; x < image.width(); x++)
      {
        const QRgb c = image.pixel(x, y);
        r += qRed(c);
        g += qGreen(c);
        b += qBlue(c);
      }
    const int64_t n = int64_t(image.width()) * image.height();
    return it->second = std::abs(r / n - 128) < 40 && std::abs(g / n - 128) < 40
                        && b / n > 180;
  }

  AssetFolder& m_folder;
  ossia::string_map<source_ptr> m_sources;
  ossia::string_map<bool> m_normalMaps;
  ossia::string_map<bool> m_cutOuts;
  std::string m_example;
  std::string m_opacityExample;
  int m_missing{};
  int m_opacities{};
};

// The triangles of a shape that have the same material, in their order.
struct Part
{
  int material{-1};
  std::vector<uint32_t> triangles;
};

std::vector<Part> splitByMaterial(const std::vector<int>& materials, std::size_t count)
{
  std::vector<Part> parts;
  ossia::hash_map<int, std::size_t> part_of;
  std::size_t current = 0;
  for(std::size_t t = 0; t < count; t++)
  {
    const int material = t < materials.size() ? materials[t] : -1;
    if(parts.empty() || parts[current].material != material)
    {
      const auto [it, inserted] = part_of.try_emplace(material, parts.size());
      if(inserted)
        parts.push_back({material, {}});
      current = it->second;
    }
    parts[current].triangles.push_back(uint32_t(t));
  }
  return parts;
}

// `components` floats for each corner of these triangles.
std::shared_ptr<std::vector<float>> gather(
    const float_vec& data, int64_t offset, std::size_t components,
    const std::vector<uint32_t>& triangles)
{
  const std::size_t n = 3 * components;
  auto out = std::make_shared<std::vector<float>>(triangles.size() * n);
  float* dst = out->data();
  for(const uint32_t t : triangles)
    dst = std::copy_n(data.data() + offset + t * n, n, dst);
  return out;
}

// The corners without a normal get the one of their triangle, which faces where
// they turn around it, as for the glTF and FBX meshes that have no normals.
void addFlatNormals(const std::vector<float>& positions, std::vector<float>& normals)
{
  const auto missing = [](const float* n) {
    return n[0] == 0.f && n[1] == 0.f && n[2] == 0.f;
  };
  for(std::size_t i = 0; i + 9 <= positions.size(); i += 9)
  {
    float* const out = normals.data() + i;
    if(!missing(out) && !missing(out + 3) && !missing(out + 6))
      continue;
    const float* p = positions.data() + i;
    // In double: a map in metres has coordinates of tens of kilometres.
    const double a[3] = {double(p[3]) - p[0], double(p[4]) - p[1], double(p[5]) - p[2]};
    const double b[3] = {double(p[6]) - p[0], double(p[7]) - p[1], double(p[8]) - p[2]};
    double n[3]
        = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
           a[0] * b[1] - a[1] * b[0]};
    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for(float* corner = out; corner != out + 9; corner += 3)
      if(missing(corner))
        for(int c = 0; c < 3; c++)
          corner[c] = length > 0. ? float(n[c] / length) : (c == 2 ? 1.f : 0.f);
  }
}

ossia::mesh_primitive
toPrimitive(const mesh& m, const float_vec& data, const std::vector<uint32_t>& triangles)
{
  std::shared_ptr<std::vector<float>> normals, texcoords, tangents;
  auto positions = gather(data, m.pos_offset, 3, triangles);
  if(m.normals)
    normals = gather(data, m.normal_offset, 3, triangles);
  else
    normals = std::make_shared<std::vector<float>>(positions->size());
  addFlatNormals(*positions, *normals);
  if(m.texcoord)
    texcoords = gather(data, m.texcoord_offset, 2, triangles);
  if(m.tangents)
    tangents = gather(data, m.tangent_offset, 4, triangles);

  ossia::mesh_primitive prim;
  prim.stable_id = ossia::mint_stable_id();
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = uint32_t(triangles.size() * 3);
  auto indices
      = share_vertices(prim.vertex_count, positions, normals, texcoords, tangents);
  prim.bounds
      = ossia::compute_aabb_from_positions(positions->data(), prim.vertex_count);

  using sem = ossia::attribute_semantic;
  using fmt = ossia::vertex_format;
  add_attribute(prim, std::move(positions), sem::position, fmt::float3, 3);
  add_attribute(prim, std::move(normals), sem::normal, fmt::float3, 3);
  add_attribute(prim, std::move(texcoords), sem::texcoord0, fmt::float2, 2);
  add_attribute(prim, std::move(tangents), sem::tangent, fmt::float4, 4);
  set_indices(prim, std::move(indices));
  return prim;
}
}

std::shared_ptr<ossia::scene_state>
sceneFromObj(std::string_view bytes, std::string_view path)
{
  const QString file = QString::fromUtf8(path.data(), qsizetype(path.size()));
  AssetFolder folder{path};

  float_vec data;
  std::vector<mesh> meshes;
  std::vector<std::vector<int>> material_ids;
  std::vector<tinyobj::material_t> obj_materials;
  {
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    MtlReader mtl{folder, bytes};
    const bool ok = readObj(bytes, mtl, attrib, shapes, obj_materials);
    if(mtl.missing > 0)
      qWarning().noquote() << "OBJ:" << mtl.missing << "material files not found from"
                           << file << "(e.g." << mtl.example.c_str() << ')';
    if(!ok)
      return {};
    meshes = meshesFromObj(attrib, shapes, data);
    material_ids.reserve(shapes.size());
    for(auto& shape : shapes)
      material_ids.push_back(std::move(shape.mesh.material_ids));
  }
  if(meshes.empty())
    return {};

  auto materials = std::make_shared<std::vector<ossia::material_component_ptr>>();
  materials->reserve(obj_materials.size());
  MaterialBuilder build{folder};
  for(const auto& m : obj_materials)
    materials->push_back(build(m));
  if(build.missing() > 0)
    qWarning().noquote() << "OBJ:" << build.missing() << "images not found from"
                         << file << "(e.g." << build.missingExample().c_str()
                         << "), their textures are left out";
  if(build.opacities() > 0)
    qWarning().noquote() << "OBJ:" << build.opacities() << "materials of" << file
                         << "have their opacity in an image of its own (e.g."
                         << build.opacityExample().c_str()
                         << "), which is not used: they are opaque";

  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->reserve(meshes.size());
  const std::string name = QFileInfo{file}.fileName().toStdString();
  for(std::size_t i = 0; i < meshes.size(); i++)
  {
    if(meshes[i].vertices <= 0)
      continue;
    auto mesh = std::make_shared<ossia::mesh_component>();
    for(const auto& part :
        splitByMaterial(material_ids[i], std::size_t(meshes[i].vertices / 3)))
    {
      auto prim = toPrimitive(meshes[i], data, part.triangles);
      if(part.material >= 0 && std::size_t(part.material) < materials->size())
        prim.material = (*materials)[part.material];
      mesh->primitives.push_back(std::move(prim));
    }

    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(ossia::mesh_component_ptr{std::move(mesh)});
    auto node = std::make_shared<ossia::scene_node>();
    node->id.value = ossia::mint_stable_id();
    node->name = name;
    if(meshes.size() > 1)
      node->name += '#' + std::to_string(i);
    node->children = std::move(children);
    roots->push_back(std::move(node));
  }
  if(roots->empty())
    return {};

  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::move(roots);
  if(!materials->empty())
    state->materials = std::move(materials);
  state->version = 1;
  state->dirty_index = 1;
  return state;
}
}
