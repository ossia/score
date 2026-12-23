// Wavefront OBJ files as scenes: the triangles are those of the file, whatever
// vertices they share and however their materials split them, and the materials
// and images of the .mtl files it names by relative paths are read.

#include <Gfx/Graph/TextureDecodeQueue.hpp>
#include <Threedim/MaterialConventions.hpp>
#include <Threedim/ObjScene.hpp>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using Catch::Approx;

namespace
{
struct Folder
{
  QTemporaryDir root;
  // The asset is in a sub-folder, for what lies out of it.
  QString dir = root.filePath("asset");

  Folder()
  {
    REQUIRE(root.isValid());
    REQUIRE(QDir{}.mkpath(dir + "/tex"));
  }

  void write(const QString& name, const QByteArray& bytes) const
  {
    QFile f{dir + '/' + name};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
  }

  void image(const QString& name, QColor color, QImage::Format format) const
  {
    QImage img{4, 4, format};
    img.fill(color);
    REQUIRE(img.save(dir + '/' + name));
  }

  std::shared_ptr<ossia::scene_state> load(const std::string& obj) const
  {
    return Threedim::sceneFromObj(obj, QString(dir + "/model.obj").toStdString());
  }
};

std::vector<const ossia::mesh_primitive*> primitives(const ossia::scene_state& s)
{
  std::vector<const ossia::mesh_primitive*> out;
  for(const auto& node : *s.roots)
    for(const auto& payload : *node->children)
      if(const auto* m = ossia::get_if<ossia::mesh_component_ptr>(&payload))
        for(const auto& p : (*m)->primitives)
          out.push_back(&p);
  return out;
}

const float* floats(const ossia::mesh_primitive& p, ossia::attribute_semantic semantic)
{
  for(const auto& a : p.attributes)
    if(a.semantic == semantic)
      return static_cast<const float*>(
          ossia::get_if<ossia::buffer_data>(&p.vertex_buffers[a.buffer_index]->resource)
              ->data.get());
  return nullptr;
}

std::vector<uint32_t> corners(const ossia::mesh_primitive& p)
{
  std::vector<uint32_t> out;
  if(p.index_buffer)
  {
    const auto* b = ossia::get_if<ossia::buffer_data>(&p.index_buffer->resource);
    out.resize(p.index_count);
    REQUIRE(b->byte_size == int64_t(out.size() * sizeof(uint32_t)));
    std::memcpy(out.data(), b->data.get(), out.size() * sizeof(uint32_t));
  }
  else
    for(uint32_t i = 0; i < p.vertex_count; i++)
      out.push_back(i);
  for(const uint32_t i : out)
    REQUIRE(i < p.vertex_count);
  return out;
}

// Position and texture coordinates of the corners of each triangle.
using Triangle = std::array<float, 15>;
std::vector<Triangle> triangles(const std::vector<const ossia::mesh_primitive*>& prims)
{
  std::vector<Triangle> out;
  for(const auto* p : prims)
  {
    const auto* pos = floats(*p, ossia::attribute_semantic::position);
    const auto* uv = floats(*p, ossia::attribute_semantic::texcoord0);
    REQUIRE(pos);
    const auto c = corners(*p);
    for(std::size_t t = 0; t + 2 < c.size(); t += 3)
    {
      Triangle tri{};
      for(int k = 0; k < 3; k++)
      {
        std::copy_n(pos + 3 * c[t + k], 3, tri.data() + 5 * k);
        if(uv)
          std::copy_n(uv + 2 * c[t + k], 2, tri.data() + 5 * k + 3);
      }
      out.push_back(tri);
    }
  }
  return out;
}

const ossia::material_component& material(const ossia::scene_state& s, std::string_view name)
{
  REQUIRE(s.materials);
  for(const auto& m : *s.materials)
    if(m->tag == name)
      return *m;
  FAIL("no material " << name);
  std::abort();
}

// A grid of n x n quads, the material of a quad given by `use`.
template <typename F>
std::string grid(int n, F use)
{
  std::string s;
  for(int y = 0; y <= n; y++)
    for(int x = 0; x <= n; x++)
    {
      s += "v " + std::to_string(x) + ' ' + std::to_string(y) + " 0\n";
      s += "vt " + std::to_string(double(x) / n) + ' ' + std::to_string(double(y) / n)
           + '\n';
    }
  s += "vn 0 0 1\n";
  const auto corner = [&](int x, int y) {
    const auto i = std::to_string(y * (n + 1) + x + 1);
    return ' ' + i + '/' + i + "/1";
  };
  for(int y = 0; y < n; y++)
    for(int x = 0; x < n; x++)
      s += use(x, y) + "f" + corner(x, y) + corner(x + 1, y) + corner(x + 1, y + 1)
           + corner(x, y + 1) + '\n';
  return s;
}

const std::string quad = grid(1, [](int, int) { return std::string{}; });
}

TEST_CASE("OBJ: vertices are shared, triangles stay the same", "[obj]")
{
  Folder f;
  const auto plain = f.load(grid(8, [](int, int) { return std::string{}; }));
  REQUIRE(plain);
  CHECK(!plain->materials);
  const auto whole = primitives(*plain);
  REQUIRE(whole.size() == 1);
  CHECK(whole[0]->vertex_count == 81);
  CHECK(whole[0]->index_count == 8 * 8 * 6);
  CHECK(!whole[0]->material);
  auto expected = triangles(whole);
  REQUIRE(expected.size() == 128);

  // Two materials in turn: the same triangles in two primitives, and no vertex
  // of one in the other.
  f.write("m.mtl", "newmtl a\nKd 1 0 0\nnewmtl b\nKd 0 1 0\n");
  const auto split = f.load("mtllib m.mtl\n" + grid(8, [](int x, int y) {
    return std::string((x + y) % 2 ? "usemtl a\n" : "usemtl b\n");
  }));
  REQUIRE(split);
  CHECK(split->roots->size() == 1);
  const auto parts = primitives(*split);
  REQUIRE(parts.size() == 2);
  CHECK(parts[0]->material->tag == "b"); // The first one used
  CHECK(parts[1]->material->tag == "a");
  CHECK(parts[0]->stable_id != parts[1]->stable_id);
  for(const auto* p : parts)
  {
    CHECK(p->index_count == 8 * 8 * 3);
    CHECK(floats(*p, ossia::attribute_semantic::normal));
    CHECK(floats(*p, ossia::attribute_semantic::tangent));
  }
  auto got = triangles(parts);
  std::sort(expected.begin(), expected.end());
  std::sort(got.begin(), got.end());
  CHECK(got == expected);

  // Shapes are nodes, as they were
  const auto shapes = f.load(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\no one\nf 1 2 3\no two\nf 3 2 1\nf 1 2 3\n");
  REQUIRE(shapes);
  REQUIRE(shapes->roots->size() == 2);
  CHECK((*shapes->roots)[0]->name == "model.obj#0");
  CHECK((*shapes->roots)[1]->name == "model.obj#1");
}

TEST_CASE("OBJ: triangles without normals are shaded flat", "[obj]")
{
  Folder f;
  // Two sides of a cube corner, and a triangle with no area.
  const auto s = f.load("v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
                        "f 1 2 3\nf 1 3 4\nf 1 2 2\n");
  REQUIRE(s);
  const auto prims = primitives(*s);
  REQUIRE(prims.size() == 1);
  const auto* n = floats(*prims[0], ossia::attribute_semantic::normal);
  REQUIRE(n);
  const auto c = corners(*prims[0]);
  REQUIRE(c.size() == 9);
  // The edge they share has two normals.
  CHECK(prims[0]->vertex_count == 6);
  const float expected[3][3] = {{0, 0, 1}, {1, 0, 0}, {0, 0, 1}};
  for(int i = 0; i < 9; i++)
    for(int k = 0; k < 3; k++)
      CHECK(n[3 * c[i] + k] == expected[i / 3][k]);
}

TEST_CASE("OBJ: the materials of the .mtl file", "[obj][mtl]")
{
  Folder f;
  f.image("tex/color.png", Qt::red, QImage::Format_RGB32);
  QImage shape{4, 4, QImage::Format_ARGB32};
  shape.fill(QColor(0, 255, 0, 255));
  shape.setPixelColor(0, 0, QColor(0, 0, 0, 0));
  REQUIRE(shape.save(f.dir + "/tex/leaf.png"));
  f.image("tex/bumps.png", QColor(128, 128, 255), QImage::Format_RGB32);
  f.image("tex/height.png", QColor(128, 128, 128), QImage::Format_RGB32);
  f.write("my materials.mtl", R"(# Windows paths, and a name with a space
newmtl plain
Kd 0.25 0.5 0.75
Ks 0.1 0.2 0.3
Ns 98
Ni 1.33
newmtl textured
map_Kd -s 2 3 1 -o 0.5 0.25 0 tex\color.png
map_Bump -bm 0.5 .\tex\bumps.png
Ni 1.0
newmtl leaf
Kd 1 1 1
map_Kd tex/leaf.png
map_Bump tex/height.png
newmtl glass
d 0.5
map_Kd tex/leaf.png
newmtl lamp
d 0
Ke 2 1 0
newmtl screen
map_Ke tex/color.png
newmtl pbr
Pr 0.3
Pm 0.8
norm tex/height.png
newmtl orm
map_Pr tex/color.png
map_Pm tex/color.png
newmtl rough
map_Pr -clamp on tex/color.png
newmtl metal
Pm 1
map_Pr tex/color.png
)");
  const auto s = f.load("mtllib my materials.mtl\nusemtl textured\n" + quad);
  REQUIRE(s);
  REQUIRE(s->materials);
  CHECK(s->materials->size() == 10);
  REQUIRE(primitives(*s).size() == 1);
  CHECK(primitives(*s)[0]->material.get() == &material(*s, "textured"));

  const auto& plain = material(*s, "plain");
  CHECK(plain.base_color_factor[0] == 0.25f);
  CHECK(plain.base_color_factor[2] == 0.75f);
  CHECK(plain.base_color_factor[3] == 1.f);
  CHECK(plain.metallic_factor == 0.f);
  // alpha^2 = 2 / (98 + 2)
  CHECK(plain.roughness_factor == Approx(std::sqrt(std::sqrt(0.02))));
  CHECK(plain.specular.color_factor[1] == 0.2f);
  CHECK(plain.ior == 1.33f);
  CHECK(plain.alpha == ossia::alpha_mode::opaque_);
  CHECK(!plain.base_color_texture.source);

  const auto& textured = material(*s, "textured");
  // Not given: neither black, nor without any reflection.
  CHECK(textured.base_color_factor[0] == 1.f);
  CHECK(textured.specular.color_factor[0] == 1.f);
  CHECK(textured.ior == 1.5f);
  CHECK(textured.alpha == ossia::alpha_mode::opaque_);
  REQUIRE(textured.base_color_texture.source);
  CHECK(
      QFileInfo{QString::fromStdString(textured.base_color_texture.source->file_path)}
      == QFileInfo{f.dir + "/tex/color.png"});
  // V goes up the image in an OBJ, and down it for the renderer:
  // 1 - (3 v + 0.25)
  const auto& t = textured.base_color_texture.uv_transform;
  CHECK(t.scale[0] == 2.f);
  CHECK(t.scale[1] == -3.f);
  CHECK(t.offset[0] == 0.5f);
  CHECK(t.offset[1] == 0.75f);
  REQUIRE(textured.normal_texture.source);
  CHECK(textured.normal_scale == 0.5f);

  const auto& leaf = material(*s, "leaf");
  CHECK(leaf.alpha == ossia::alpha_mode::mask);
  CHECK(!leaf.normal_texture.source); // A height
  const auto& glass = material(*s, "glass");
  CHECK(glass.alpha == ossia::alpha_mode::blend);
  CHECK(glass.base_color_factor[3] == 0.5f);
  // One image, one source
  CHECK(glass.base_color_texture.source == leaf.base_color_texture.source);

  CHECK(material(*s, "lamp").emissive_factor[0] == 2.f);
  CHECK(material(*s, "lamp").alpha == ossia::alpha_mode::opaque_);
  CHECK(material(*s, "lamp").base_color_factor[3] == 1.f);
  CHECK(material(*s, "screen").emissive_factor[0] == 1.f);
  CHECK(material(*s, "screen").emissive_texture.source);

  const auto& pbr = material(*s, "pbr");
  CHECK(pbr.roughness_factor == 0.3f);
  CHECK(pbr.metallic_factor == 0.8f);
  CHECK(pbr.normal_texture.source); // Said to be one
  CHECK(material(*s, "orm").metallic_factor == 1.f);
  CHECK(material(*s, "orm").roughness_factor == 1.f);
  CHECK(material(*s, "orm").metallic_roughness_texture.source);
  CHECK(material(*s, "rough").metallic_factor == 0.f);
  CHECK(material(*s, "rough").metallic_roughness_texture.source);
  CHECK(
      material(*s, "rough").metallic_roughness_texture.sampler.wrap_s
      == ossia::CLAMP_TO_EDGE);
  // Its blue would be read as a metalness
  CHECK(!material(*s, "metal").metallic_roughness_texture.source);
}

TEST_CASE("OBJ: missing files cost their materials only", "[obj][mtl][malformed]")
{
  Folder f;
  const auto check = [&](const std::string& head) {
    CAPTURE(head);
    const auto s = f.load(head + quad);
    REQUIRE(s);
    const auto p = primitives(*s);
    REQUIRE(p.size() == 1);
    CHECK(p[0]->index_count == 6);
    CHECK(!p[0]->material);
    CHECK(!s->materials);
  };
  check("mtllib nowhere.mtl\nusemtl a\n");
  check("mtllib\nusemtl a\n");
  check("usemtl a\n");
  check("mtllib tex\nusemtl a\n"); // A folder

  check("mtllib /nowhere/a.mtl\nusemtl a\n");
  check("mtllib C:\\nowhere\\a.mtl\nusemtl a\n");

  f.write(
      "m.mtl", "newmtl a\nmap_Kd ../nowhere.png\nmap_Bump missing.png\n");
  const auto s = f.load("mtllib m.mtl\nusemtl a\n" + quad);
  REQUIRE(s);
  CHECK(primitives(*s)[0]->material);
  CHECK(!material(*s, "a").base_color_texture.source);
  CHECK(!material(*s, "a").normal_texture.source);
}

TEST_CASE("OBJ: files out of its folder", "[obj][mtl]")
{
  Folder f;
  REQUIRE(QDir{}.mkpath(f.root.filePath("shared/images")));
  f.write(
      "../shared/a.mtl", "newmtl a\nmap_Kd ../shared/images/red.png\n"
                         "newmtl b\nmap_Kd ..\\shared\\images\\red.png\n"
                         "newmtl c\nmap_Kd "
                             + f.root.filePath("shared/images/red.png").toUtf8() + "\n"
                         "newmtl d\nmap_Kd C:\\nowhere\\near.png\n"
                         "newmtl e\nmap_Kd /nowhere/near.png\n");
  f.image("near.png", Qt::blue, QImage::Format_RGB32);
  f.image("../shared/images/red.png", Qt::red, QImage::Format_RGB32);
  const std::string absolute = f.root.filePath("shared/a.mtl").toStdString();
  for(const std::string& path :
      {std::string("../shared/a.mtl"), std::string("..\\shared\\a.mtl"), absolute})
  {
    CAPTURE(path);
    const auto s = f.load("mtllib " + path + "\nusemtl a\n" + quad);
    REQUIRE(s);
    for(const char* name : {"a", "b", "c", "d", "e"})
    {
      const auto& source = material(*s, name).base_color_texture.source;
      REQUIRE(source);
      CHECK(QFileInfo(QString::fromStdString(source->file_path))
            == QFileInfo(f.root.filePath(*name < 'd' ? "shared/images/red.png" : "asset/near.png")));
    }
  }
}

TEST_CASE("OBJ: the names that Windows accepts", "[obj][mtl]")
{
  Folder f;
  f.image("tex/Red.png", Qt::red, QImage::Format_RGB32);
  f.image("tex/red.png", Qt::blue, QImage::Format_RGB32);
  REQUIRE(QDir{}.mkpath(f.root.filePath("Shared")));
  f.image("../Shared/green.PNG", Qt::green, QImage::Format_RGB32);
  f.image(QString::fromUtf8("tex/\u00c9t\u00e9.png"), Qt::cyan, QImage::Format_RGB32);
  f.write(
      "Mats.mtl", "newmtl a\nmap_Kd TEX\\RED.PNG\nnewmtl b\nmap_Kd tex/red.png\n"
                  "newmtl c\nmap_Kd Tex/Red.png\nnewmtl d\nmap_Kd ..\\shared\\Green.png\n"
                  "newmtl e\nmap_Kd tex/\xc3\x89t\xc3\xa9.png\n");
  const auto s = f.load("mtllib mats.MTL\nusemtl a\n" + quad);
  REQUIRE(s);
  const auto color = [&](std::string_view name) {
    const auto& source = material(*s, name).base_color_texture.source;
    REQUIRE(source);
    return score::gfx::decodeTexture(*source).pixelColor(1, 1);
  };
  CHECK(color("b") == QColor(Qt::blue)); // The exact name
  CHECK(color("c") == QColor(Qt::red));
  CHECK(material(*s, "a").base_color_texture.source);
  CHECK(color("d") == QColor(Qt::green));
  CHECK(color("e") == QColor(Qt::cyan));
}

namespace
{
int warnings = 0;
void countWarnings(QtMsgType type, const QMessageLogContext&, const QString& text)
{
  warnings += type != QtInfoMsg && !text.isEmpty();
}
}

TEST_CASE("OBJ: the forms of mtllib", "[obj][mtl]")
{
  Folder f;
  f.write("my mats.mtl", "newmtl a\nKd 1 0 0\n");
  f.write("b.mtl", "newmtl b\nKd 0 1 0\n");
  const auto red = [&](const std::string& head) {
    CAPTURE(head);
    const auto s = f.load(head + "usemtl a\n" + quad);
    REQUIRE(s);
    CHECK(material(*s, "a").base_color_factor[1] == 0.f);
    CHECK(primitives(*s)[0]->material.get() == &material(*s, "a"));
    return s;
  };
  red("mtllib my mats.mtl\n");
  red("mtllib my\\ mats.mtl\n");
  red("  mtllib \t my mats.mtl  \r\n");
  red("mtllib missing.mtl\nmtllib my mats.mtl\n");
  CHECK(red("mtllib b.mtl\nmtllib my mats.mtl\nmtllib my mats.mtl\n")->materials->size() == 2);

  f.write("a.mtl", "newmtl a\rKd 1 0 0\rnewmtl c\rKd 0 0 1\r");
  const auto s = red("mtllib a.mtl b.mtl\n");
  CHECK(s->materials->size() == 3);
  CHECK(material(*s, "c").base_color_factor[2] == 1.f);

  // Said once, however many faces name it
  std::string many;
  for(int i = 0; i < 2000; i++)
    many += "mtllib missing.mtl\nusemtl a\n" + std::string("f 1 2 3\n");
  warnings = 0;
  const auto previous = qInstallMessageHandler(countWarnings);
  const auto a = f.load(quad + many);
  const int repeated = warnings;
  qInstallMessageHandler(previous);
  CHECK(a);
  CHECK(repeated <= 3);
}

TEST_CASE("OBJ: some faces without normals", "[obj]")
{
  Folder f;
  const auto s = f.load("v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nvt 0 0\nvn 0 0 -1\n"
                        "f 1/1/1 2/1/1 3/1/1\nf 1/1 3/1 4/1\nf 1/1/9 3/1/1 4/1/9\n");
  REQUIRE(s);
  const auto prims = primitives(*s);
  REQUIRE(prims.size() == 1);
  const auto* n = floats(*prims[0], ossia::attribute_semantic::normal);
  REQUIRE(n);
  const auto c = corners(*prims[0]);
  REQUIRE(c.size() == 9);
  const std::array<float, 3> given{0, 0, -1}, flat{1, 0, 0};
  const std::array<float, 3> expected[9]
      = {given, given, given, flat, flat, flat, flat, given, flat};
  for(int i = 0; i < 9; i++)
  {
    CAPTURE(i);
    CHECK(std::array<float, 3>{n[3 * c[i]], n[3 * c[i] + 1], n[3 * c[i] + 2]} == expected[i]);
  }
}

TEST_CASE("OBJ: which alpha cuts a material out", "[obj][mtl]")
{
  Folder f;
  f.image("solid.png", QColor(255, 0, 0, 255), QImage::Format_ARGB32);
  f.image("zero.png", QColor(255, 0, 0, 0), QImage::Format_ARGB32);
  QImage leaf{4, 4, QImage::Format_ARGB32};
  leaf.fill(QColor(0, 255, 0, 255));
  leaf.setPixelColor(2, 2, QColor(0, 0, 0, 0));
  REQUIRE(leaf.save(f.dir + "/leaf.png"));
  f.write(
      "m.mtl", "newmtl solid\nmap_Kd solid.png\nnewmtl zero\nmap_Kd zero.png\n"
               "newmtl leaf\nmap_Kd leaf.png\n");
  const auto s = f.load("mtllib m.mtl\nusemtl leaf\n" + quad);
  REQUIRE(s);
  CHECK(material(*s, "solid").alpha == ossia::alpha_mode::opaque_);
  CHECK(material(*s, "zero").alpha == ossia::alpha_mode::opaque_);
  CHECK(material(*s, "leaf").alpha == ossia::alpha_mode::mask);
}

TEST_CASE("Conventions of the images of an asset", "[obj][conventions]")
{
  using namespace Threedim;
  Folder f;
  f.image("orm.png", QColor(10, 20, 30), QImage::Format_RGB32);
  f.image("n.png", QColor(128, 90, 250), QImage::Format_RGB32);
  f.write(
      "m.mtl", "newmtl a\nKs 0.5 0.5 0.5\nNs 10\nmap_Ks orm.png\nnorm n.png\n"
               "newmtl b\nKs 0.5 0.5 0.5\nnorm n.png\nnewmtl c\nKd 1 0 0\n");
  const std::shared_ptr<const ossia::scene_state> s
      = f.load("mtllib m.mtl\nusemtl a\n" + quad + "usemtl b\nf 1 2 3\nusemtl c\nf 1 2 3\n");
  REQUIRE(s);
  const auto& a = material(*s, "a");
  const auto& image = a.specular.color_texture;
  REQUIRE(image.source);

  // As the file has them
  CHECK(
      applyMaterialConventions(s, SpecularTexture::Color, NormalMapConvention::OpenGL)
      == s);

  for(const auto specular :
      {SpecularTexture::RoughnessMetalness, SpecularTexture::OcclusionRoughnessMetalness})
  {
    const auto r = applyMaterialConventions(s, specular, NormalMapConvention::OpenGL);
    REQUIRE(r != s);
    const auto& m = material(*r, "a");
    CHECK(m.metallic_roughness_texture.source == image.source);
    CHECK(m.metallic_roughness_texture.uv_transform.scale[1] == -1.f);
    CHECK(m.metallic_factor == 1.f);
    CHECK(m.roughness_factor == 1.f);
    CHECK(!m.specular.color_texture.source);
    CHECK(m.specular.color_factor[0] == 1.f);
    CHECK(
        m.occlusion_texture.source
        == (specular == SpecularTexture::OcclusionRoughnessMetalness ? image.source
                                                                     : nullptr));
    CHECK(m.normal_texture.source == a.normal_texture.source);
    // Without such an image, a material is not touched.
    CHECK(&material(*r, "b") == &material(*s, "b"));
    // The meshes point to the new materials, over the same buffers.
    const auto before = primitives(*s), after = primitives(*r);
    REQUIRE(after.size() == before.size());
    for(std::size_t i = 0; i < after.size(); i++)
    {
      CHECK(after[i]->material == (*r->materials)[i]);
      CHECK(after[i]->vertex_buffers[0] == before[i]->vertex_buffers[0]);
    }
  }

  const auto r
      = applyMaterialConventions(s, SpecularTexture::Color, NormalMapConvention::DirectX);
  const auto& turned = material(*r, "a").normal_texture.source;
  REQUIRE(turned);
  CHECK(turned == material(*r, "b").normal_texture.source);
  CHECK(turned != a.normal_texture.source);
  CHECK(turned->content_hash != a.normal_texture.source->content_hash);
  CHECK(material(*r, "a").specular.color_texture.source == image.source);
  CHECK(
      score::gfx::decodeTexture(*turned).pixelColor(1, 1)
      == QColor(128, 255 - 90, 250));
  CHECK(
      score::gfx::decodeTexture(*a.normal_texture.source).pixelColor(1, 1)
      == QColor(128, 90, 250));
  CHECK(&material(*r, "c") == &material(*s, "c"));
}

TEST_CASE("OBJ: a damaged .mtl does not crash", "[obj][mtl][malformed]")
{
  Folder f;
  const QByteArray good
      = "newmtl a\nKd 1 0 0\nmap_Kd -s 1 2 3 -bm 1 x.png\nd 0.5\nPr 0.2\nTf 1 1 1\n"
        "newmtl b\nKs 0 0 0\nillum 4\nmap_d -imfchan m -clamp on y.png\n";
  const std::string obj = "mtllib m.mtl\nusemtl a\n" + quad;
  for(qsizetype n = 0; n <= good.size(); n++)
  {
    f.write("m.mtl", good.first(n));
    REQUIRE(f.load(obj));
  }
  uint32_t state = 7;
  for(int round = 0; round < 500; round++)
  {
    QByteArray bad = good;
    for(int k = 0; k < 6; k++)
    {
      state = state * 1664525u + 1013904223u;
      bad[qsizetype(state >> 8) % bad.size()] = char(state >> 24);
    }
    f.write("m.mtl", bad);
    REQUIRE(f.load(obj));
  }
  f.write(
      "m.mtl", "newmtl " + QByteArray(100000, 'x') + "\nmap_Kd " + QByteArray(100000, 'y')
                   + "\nKd 1e999 nan -5\nNs -3\nd 7\n");
  REQUIRE(f.load(obj));
}

TEST_CASE("OBJ: a damaged OBJ has no scene", "[obj][malformed]")
{
  Folder f;
  CHECK(!f.load(""));
  CHECK(!f.load("v 0 0 0\nv 1 0 0\nv 0 1 0\n"));
  CHECK(!f.load("v 0 0 0\nf 1 2 3\n"));
  for(std::size_t n = 0; n < quad.size(); n++)
    if(const auto s = f.load(quad.substr(0, n)))
      triangles(primitives(*s));
}
