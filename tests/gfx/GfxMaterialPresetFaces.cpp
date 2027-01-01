// Which faces the shipped material presets draw, and how they place a texture.
//
// glTF: a single-sided material shows its front faces only, a double-sided one
// both; a node that mirrors (negative determinant) turns the winding of what it
// holds around, so its fronts stay fronts; KHR_texture_transform turns a
// texture counter-clockwise. The presets cull and flip in the fragment stage,
// each with its own code: every rasterizer tier is driven here through the real
// chain (scene, ScenePreprocessor, preset) with one unlit quad per rule.
//
// The presets live in the user library; without SCORE_TEST_LIBRARY_ROOT the
// test skips.
#include "GfxSceneSource.hpp"
#include "GfxUserLibrary.hpp"

#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/Gfx.hpp>

#include <QMatrix4x4>
#include <QtMath>

#include <numbers>

using namespace score::test::gfx;
using scene::cpu_buffer;
using scene::rgba_string;

namespace
{
constexpr int kSize = 96;
constexpr float kHalf = 0.25f;

struct Quad
{
  const char* what;
  float x, y; // its centre, in the z = 0 plane
  bool back{}, double_sided{}, mirrored{}, turned{};
};
constexpr Quad kQuads[]{
    {.what = "front", .x = -0.6f, .y = -0.5f},
    {.what = "back", .x = 0.f, .y = -0.5f, .back = true},
    {.what = "back, double-sided", .x = 0.6f, .y = -0.5f, .back = true, .double_sided = true},
    {.what = "front, mirrored", .x = -0.6f, .y = 0.5f, .mirrored = true},
    {.what = "back, mirrored", .x = 0.f, .y = 0.5f, .back = true, .mirrored = true},
    {.what = "turned texture", .x = 0.6f, .y = 0.5f, .turned = true},
};

// Left half red, right half blue.
ossia::material_component_ptr material(const Quad& q, uint32_t id)
{
  QImage img(64, 64, QImage::Format_RGBA8888);
  img.fill(QColor(255, 0, 0, 255));
  for(int y = 0; y < img.height(); ++y)
    for(int x = img.width() / 2; x < img.width(); ++x)
      img.setPixelColor(x, y, QColor(0, 0, 255, 255));
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = 0x3A7F0000u + id;
  m->unlit = true;
  m->double_sided = q.double_sided;
  m->base_color_texture.source = scene::png_source(img);
  if(q.turned)
    m->base_color_texture.uv_transform.rotation = std::numbers::pi_v<float> / 2.f;
  return m;
}

ossia::scene_node_ptr node(const Quad& q, ossia::material_component_ptr mat, uint32_t id)
{
  const float cx = q.mirrored ? -q.x : q.x;
  const float l = cx - kHalf, r = cx + kHalf, b = q.y - kHalf, t = q.y + kHalf;
  // Counter-clockwise from +Z, where the camera is: a front.
  auto pos = q.back
                 ? cpu_buffer(
                       {l, b, 0, r, t, 0, r, b, 0, l, b, 0, l, t, 0, r, t, 0},
                       ossia::buffer_data::usage::vertex_buffer)
                 : cpu_buffer(
                       {l, b, 0, r, b, 0, r, t, 0, l, b, 0, r, t, 0, l, t, 0},
                       ossia::buffer_data::usage::vertex_buffer);
  auto uv = q.back ? cpu_buffer(
                         {0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1},
                         ossia::buffer_data::usage::vertex_buffer)
                   : cpu_buffer(
                         {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1},
                         ossia::buffer_data::usage::vertex_buffer);

  ossia::mesh_primitive prim;
  prim.vertex_buffers = {pos, uv};
  ossia::vertex_attribute p;
  p.semantic = ossia::attribute_semantic::position;
  p.format = ossia::vertex_format::float3;
  p.buffer_index = 0;
  p.byte_stride = 12;
  prim.attributes.push_back(p);
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::texcoord0;
  a.format = ossia::vertex_format::float2;
  a.buffer_index = 1;
  a.byte_stride = 8;
  prim.attributes.push_back(a);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = 6;
  prim.stable_id = 0x3A7F0100u + id;
  prim.bounds = {{l, b, 0.f}, {r, t, 0.f}};
  prim.material = std::move(mat);

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  if(q.mirrored)
  {
    ossia::scene_transform tr;
    tr.scale[0] = -1.f;
    children->push_back(tr);
  }
  children->push_back(ossia::mesh_component_ptr(std::move(mesh)));
  auto n = std::make_shared<ossia::scene_node>();
  n->children = std::move(children);
  return n;
}

std::shared_ptr<ossia::scene_state> makeState()
{
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  auto mats = std::make_shared<std::vector<ossia::material_component_ptr>>();
  for(const auto& q : kQuads)
  {
    const auto id = uint32_t(mats->size()) + 1;
    mats->push_back(material(q, id));
    roots->push_back(node(q, mats->back(), id));
  }
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  st->materials = std::move(mats);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

struct Probe
{
  bool skipped = false;
  std::string err;
  // Of each quad: a quarter of its size left / right of its centre, then
  // below / above it.
  std::array<std::array<std::array<uint8_t, 4>, 4>, std::size(kQuads)> px{};
};

Probe render(score::gfx::GraphicsApi api, const QString& fs, const QString& vs)
{
  Probe out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    library::RootGuard root{ctx};

    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<scene::StaticSceneNode>(makeState()));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    const auto img = p.readback(sink);
    if(!img.valid())
    {
      out.err = "readback failed";
      return;
    }
    // The camera the Scene Preprocessor takes for a scene without one.
    const ossia::camera_component cam;
    QMatrix4x4 m;
    m.perspective(qRadiansToDegrees(cam.yfov), 1.f, cam.znear, cam.zfar);
    m.lookAt({0.f, 1.f, 3.f}, {0.f, 0.f, 0.f}, {0.f, 1.f, 0.f});
    const auto at = [&](float x, float y) {
      const QVector3D ndc = m.map(QVector3D{x, y, 0.f});
      return img.at(
          int((ndc.x() * 0.5f + 0.5f) * kSize), int((0.5f - ndc.y() * 0.5f) * kSize));
    };
    for(std::size_t i = 0; i < std::size(kQuads); ++i)
    {
      const auto& q = kQuads[i];
      const float d = kHalf / 2;
      out.px[i]
          = {at(q.x - d, q.y), at(q.x + d, q.y), at(q.x, q.y - d), at(q.x, q.y + d)};
    }
  });
  return out;
}
}

TEST_CASE(
    "the material presets draw the faces and place the textures glTF asks for",
    "[gfx][presets][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const QString name = GENERATE(
      as<QString>{}, "unlit", "blinn_phong", "clustered_lambert", "pbr_fast",
      "classic_pbr", "classic_pbr_openpbr");
  CAPTURE(backend_name(api), name.toStdString());
  const QString frag = QStringLiteral("presets/rasterizers/%1.frag").arg(name);
  if(library::root().isEmpty())
    SKIP(library::skip_reason(frag));
  INFO(library::skip_reason(frag));
  const QString fs = library::find(frag);
  REQUIRE(!fs.isEmpty());

  const auto got = render(api, fs, fs.chopped(4) + QStringLiteral("vert"));
  if(got.skipped)
    SKIP("backend unavailable");
  REQUIRE(got.err.empty());

  const auto red = [](auto c) { return c[0] > 150 && c[2] < 60; };
  const auto blue = [](auto c) { return c[2] > 150 && c[0] < 60; };
  const auto none = [](auto c) { return c[0] < 60 && c[2] < 60; };
  for(std::size_t i = 0; i < std::size(kQuads); ++i)
  {
    const auto& q = kQuads[i];
    const auto& [left, right, below, above] = got.px[i];
    INFO(
        q.what << ": left " << rgba_string(left) << " right " << rgba_string(right)
               << " below " << rgba_string(below) << " above " << rgba_string(above));
    if(q.back && !q.double_sided)
    {
      CHECK(none(left));
      CHECK(none(right));
    }
    else if(q.turned)
    {
      // u' = cos r u + sin r v = v: the split goes across.
      CHECK(red(below));
      CHECK(blue(above));
    }
    else
    {
      CHECK((q.mirrored ? blue(left) : red(left)));
      CHECK((q.mirrored ? red(right) : blue(right)));
    }
  }
}
