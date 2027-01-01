// ScenePreprocessorNode regressions, each driven through the real node into a
// RAW_RASTER_PIPELINE or CSF consumer and read back as pixels:
//  - Material arena slot 0 (the default material of a mesh without one) is
//    white even when the RenderList's initial batch, which carries the
//    registry seed, is dropped by a resize before the first frame.
//  - Two preprocessors feeding one output each bind their own merged
//    environment (consumers bind an aux UBO from offset 0).
//  - A scene_node with visible == false draws nothing.
//  - A primitive-cloud bucket's buffers are sized to the primitive count, so
//    a CSF's .length() over a bucket attribute is the primitive count.
//  - Moving a primitive cloud re-uploads its cloud_meta only: its rows (a
//    whole splat file) stay where they are, and the consumer sees the new
//    model matrix.
//  - Two preprocessors share the registry's texture pool: when the second one
//    adds a texture, the first one's layer is kept, and when that grows a
//    bucket (a new QRhiTexture array) the first one republishes, so its
//    classic_pbr consumer keeps sampling its own texture from a live
//    array instead of the deleted one.
//  - A scene without an environment has no ambient light.
//  - Alpha-blended draws are drawn after the opaque ones, back to front, so
//    they composite over what is behind them.
//  - A blending raster draws the alpha-blended draws without depth write, so
//    intersecting blended surfaces show through each other; one that does not
//    blend, such as a shadow caster, keeps writing depth for them.
//  - What only a full rebuild publishes follows a change behind an unchanged
//    mesh tree: an InjectBuffer / InjectTexture handle, and a draw's blend
//    mode or material tag (the _blend_draw_cmds range, draw_filter_keys). A
//    material changing its colour only keeps the published geometry. These
//    read the published geometry through a pass-through spy, not pixels.

#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"
#include "GfxUserLibrary.hpp"

#include <Gfx/Graph/FlattenedSceneFilterNode.hpp>
#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QImage>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <array>
#include <atomic>
#include <cstring>
#include <vector>

using namespace score::test::gfx;
using scene::StaticSceneNode;

namespace
{
constexpr int kSize = 64;

QString writeText(const QTemporaryDir& dir, const char* name, const char* text)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f(path);
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return {};
  f.write(text);
  return path;
}

constexpr const char* kVert = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

#define SCENE_RASTER_HEADER                                                         \
  R"("ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },)"

constexpr const char* kMaterialFrag = "/*{" SCENE_RASTER_HEADER R"(
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex+fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "scene_materials", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "normal", "TYPE": "mat4" },
        { "NAME": "material_index", "TYPE": "uint" }, { "NAME": "tag_hash", "TYPE": "uint" },
        { "NAME": "transform_slot", "TYPE": "uint" }, { "NAME": "skeleton_offset", "TYPE": "uint" } ] },
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor", "TYPE": "vec4" }, { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength", "TYPE": "vec4" }, { "NAME": "textureRefs", "TYPE": "uvec4" },
        { "NAME": "feature_mask", "TYPE": "uint" }, { "NAME": "hit_group_id", "TYPE": "uint" },
        { "NAME": "occlusion_textureRef", "TYPE": "uint" }, { "NAME": "alpha_cutoff", "TYPE": "float" } ] }
  ]
}*/
void main()
{
  uint mi = per_draws.data[v_drawID].material_index;
  isf_FragColor = vec4(scene_materials.entries[mi].baseColor.rgb, 1.0);
}
)";

constexpr const char* kEnvFrag = "/*{" SCENE_RASTER_HEADER R"(
  "INPUTS": [
    { "NAME": "env", "TYPE": "uniform", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "ambient", "TYPE": "vec4" }, { "NAME": "fog_color_density", "TYPE": "vec4" },
                  { "NAME": "fog_range", "TYPE": "vec4" }, { "NAME": "exposure_gamma", "TYPE": "vec4" } ] }
  ]
}*/
void main()
{
  isf_FragColor = vec4(env.ambient.rgb * env.ambient.w, 1.0);
}
)";

// Scales the ambient term so that the 0.03 grey once used as the default
// saturates the readback.
constexpr const char* kEnvAmbientScaledFrag = "/*{" SCENE_RASTER_HEADER R"(
  "INPUTS": [
    { "NAME": "env", "TYPE": "uniform", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "ambient", "TYPE": "vec4" }, { "NAME": "fog_color_density", "TYPE": "vec4" },
                  { "NAME": "fog_range", "TYPE": "vec4" }, { "NAME": "exposure_gamma", "TYPE": "vec4" } ] }
  ]
}*/
void main()
{
  isf_FragColor = vec4(env.ambient.rgb * env.ambient.w * 100.0, 1.0);
}
)";

constexpr const char* kDepthVert = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy, position.z, 1.0);
  isf_vertShaderFinish();
}
)";

// Draws each material's base colour with its alpha, blended over, with depth
// test and write on as the scene presets do.
constexpr const char* kBlendFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": true, "DEPTH_WRITE": true, "CULL_MODE": "none",
    "BLEND": {
      "ENABLE": true,
      "SRC_COLOR": "src_alpha", "DST_COLOR": "one_minus_src_alpha", "OP_COLOR": "add",
      "SRC_ALPHA": "one", "DST_ALPHA": "one_minus_src_alpha", "OP_ALPHA": "add"
    }
  },
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex+fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "scene_materials", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "normal", "TYPE": "mat4" },
        { "NAME": "material_index", "TYPE": "uint" }, { "NAME": "tag_hash", "TYPE": "uint" },
        { "NAME": "transform_slot", "TYPE": "uint" }, { "NAME": "skeleton_offset", "TYPE": "uint" } ] },
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor", "TYPE": "vec4" }, { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength", "TYPE": "vec4" }, { "NAME": "textureRefs", "TYPE": "uvec4" },
        { "NAME": "feature_mask", "TYPE": "uint" }, { "NAME": "hit_group_id", "TYPE": "uint" },
        { "NAME": "occlusion_textureRef", "TYPE": "uint" }, { "NAME": "alpha_cutoff", "TYPE": "float" } ] }
  ]
}*/
void main()
{
  uint mi = per_draws.data[v_drawID].material_index;
  isf_FragColor = scene_materials.entries[mi].baseColor;
}
)";

constexpr const char* kSolidFrag = "/*{" SCENE_RASTER_HEADER R"(
  "INPUTS": []
}*/
void main()
{
  isf_FragColor = vec4(1.0);
}
)";

constexpr const char* kSideBySide = R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "imgA", "TYPE": "image" }, { "NAME": "imgB", "TYPE": "image" } ]
}*/
void main()
{
  vec2 uv = isf_FragNormCoord;
  gl_FragColor = uv.x < 0.5 ? IMG_NORM_PIXEL(imgA, uv) : IMG_NORM_PIXEL(imgB, uv);
}
)";

constexpr const char* kLengthCsf = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "WIDTH": "64", "HEIGHT": "64" },
    {
      "NAME": "geoOut", "TYPE": "geometry", "VERTEX_COUNT": "$VERTEX_COUNT_geoIn",
      "ATTRIBUTES": [ { "NAME": "dummy", "SEMANTIC": "dummy", "TYPE": "float", "ACCESS": "write_only" } ],
      "AUXILIARY": [ { "NAME": "sized", "ACCESS": "read_write", "SIZE": "$VERTEX_COUNT_geoIn", "LAYOUT": [ { "NAME": "values", "TYPE": "uint[]" } ] } ]
    },
    {
      "NAME": "geoIn", "TYPE": "geometry",
      "ATTRIBUTES": [ { "NAME": "cloud_id", "SEMANTIC": "custom", "TYPE": "uint", "ACCESS": "read_only" } ]
    }
  ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } } ]
}*/
void main()
{
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if (p.x >= imageSize(outputImage).x || p.y >= imageSize(outputImage).y) return;
  float n_len  = float(ISF_READ(geoIn, cloud_id).length());
  IMG_STORE(outputImage, p, vec4(n_len / 255.0, float(sized.values.length() > 0), 0.0, 1.0));
}
)";

constexpr const char* kCloudMetaCsf = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "TYPES": [
    { "NAME": "CloudMeta", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "bounds_min", "TYPE": "vec4" },
        { "NAME": "bounds_max", "TYPE": "vec4" }, { "NAME": "primitive_offset", "TYPE": "uint" },
        { "NAME": "primitive_count", "TYPE": "uint" }, { "NAME": "transform_slot", "TYPE": "uint" },
        { "NAME": "format_param_index", "TYPE": "uint" }, { "NAME": "_pad0", "TYPE": "uvec4" } ] }
  ],
  "RESOURCES": [
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "WIDTH": "64", "HEIGHT": "64" },
    {
      "NAME": "geoIn", "TYPE": "geometry",
      "ATTRIBUTES": [ { "NAME": "cloud_id", "SEMANTIC": "custom", "TYPE": "uint", "ACCESS": "read_only" } ],
      "AUXILIARY": [
        { "NAME": "cloud_meta", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "entries", "TYPE": "CloudMeta[]" } ] },
        { "NAME": "raw_splats", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "values", "TYPE": "float[]" } ] }
      ]
    }
  ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } } ]
}*/
void main()
{
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if (p.x >= imageSize(outputImage).x || p.y >= imageSize(outputImage).y) return;
  uint cid = ISF_READ(geoIn, cloud_id)[0];
  float tx = cloud_meta.entries[cid].model[3].x;
  IMG_STORE(outputImage, p, vec4(tx, raw_splats.values[4] / 255.0, 0.0, 1.0));
}
)";

std::shared_ptr<ossia::buffer_resource>
cpuBuffer(std::vector<float> data, ossia::buffer_data::usage usage)
{
  auto owned = std::make_shared<std::vector<float>>(std::move(data));
  auto res = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(owned, owned->data());
  bd.byte_size = int64_t(owned->size() * sizeof(float));
  bd.usage_hint = usage;
  res->resource = bd;
  res->dirty_index = 1;
  res->content_hash = (uint64_t)(uintptr_t)owned->data();
  return res;
}

// Axis-aligned quad in NDC, x in [x0, x1], full height, no material.
ossia::mesh_component_ptr quad(float x0, float x1, uint64_t id)
{
  auto pos = cpuBuffer(
      {x0, -1, 0, x1, -1, 0, x1, 1, 0, x0, -1, 0, x1, 1, 0, x0, 1, 0},
      ossia::buffer_data::usage::vertex_buffer);
  ossia::mesh_primitive prim;
  prim.vertex_buffers = {pos};
  ossia::vertex_attribute p;
  p.semantic = ossia::attribute_semantic::position;
  p.format = ossia::vertex_format::float3;
  p.buffer_index = 0;
  p.byte_stride = 12;
  prim.attributes.push_back(p);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = 6;
  prim.stable_id = id;
  prim.bounds = {{x0, -1.f, 0.f}, {x1, 1.f, 0.f}};

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;
  return mesh;
}

ossia::scene_node_ptr nodeWith(ossia::scene_payload payload, uint64_t id, bool visible = true)
{
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(std::move(payload));
  auto n = std::make_shared<ossia::scene_node>();
  n->id.value = id;
  n->visible = visible;
  n->children = std::move(children);
  return n;
}

std::shared_ptr<ossia::scene_state> stateWith(std::vector<ossia::scene_node_ptr> roots)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(std::move(roots));
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

struct Result
{
  bool skipped = false;
  std::string err;
  ReadbackImage img;
  ReadbackImage after; // a second readback, when a case takes one
};

// scene -> ScenePreprocessor -> raster; returns the raster node index.
int sceneChain(
    GfxPipeline& p, std::shared_ptr<ossia::scene_state> st, const QString& vs,
    const QString& fs)
{
  const int hn = p.addNode(std::make_unique<StaticSceneNode>(std::move(st)));
  const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
  const int raster = p.addRaster(vs, fs);
  if(hn < 0 || flat < 0 || raster < 0)
    return -1;
  p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
  p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
  return raster;
}

ossia::material_component_ptr solidTextured(QColor color, uint64_t id)
{
  QImage img(64, 64, QImage::Format_RGBA8888);
  img.fill(color);
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  m->unlit = true;
  m->base_color_texture.source = scene::png_source(img);
  return m;
}

std::shared_ptr<ossia::scene_state>
texturedQuad(
    ossia::material_component_ptr mat, uint64_t id, int64_t version, float e = 0.8f)
{
  auto pos = cpuBuffer(
      {-e, -e, 0, e, -e, 0, e, e, 0, -e, -e, 0, e, e, 0, -e, e, 0},
      ossia::buffer_data::usage::vertex_buffer);
  auto uv = cpuBuffer(
      {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1}, ossia::buffer_data::usage::vertex_buffer);

  ossia::mesh_primitive prim;
  prim.vertex_buffers = {pos, uv};
  ossia::vertex_attribute p;
  p.semantic = ossia::attribute_semantic::position;
  p.format = ossia::vertex_format::float3;
  p.buffer_index = 0;
  p.byte_stride = 12;
  prim.attributes.push_back(p);
  ossia::vertex_attribute t;
  t.semantic = ossia::attribute_semantic::texcoord0;
  t.format = ossia::vertex_format::float2;
  t.buffer_index = 1;
  t.byte_stride = 8;
  prim.attributes.push_back(t);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = 6;
  prim.stable_id = id;
  prim.bounds = {{-e, -e, 0.f}, {e, e, 0.f}};
  prim.material = mat;

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;

  auto st = stateWith({nodeWith(ossia::mesh_component_ptr(std::move(mesh)), id)});
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{mat});
  st->version = version;
  return st;
}

}

TEST_CASE(
    "a mesh without a material reads the white default material after a "
    "RenderList rebuild before the first frame",
    "[gfx][scene][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_material.frag", kMaterialFrag);

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, stateWith({nodeWith(quad(-1, 1, 0xF1A0001u), 11)}), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    // The resize tears the first RenderList down before it has rendered.
    p.resizeSink(sink, {kSize, kSize + 8});
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto c = r.img.center();
  INFO("center " << scene::rgba_string(c));
  CHECK(c[0] > 240);
  CHECK(c[1] > 240);
  CHECK(c[2] > 240);
}

TEST_CASE(
    "two scene preprocessors on one output each bind their own environment",
    "[gfx][scene][environment]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_env.frag", kEnvFrag);
  const QString combine = writeText(dir, "scenepp_side.fs", kSideBySide);

  const auto withAmbient = [](float r, float g, float b, uint64_t id) {
    auto st = stateWith({nodeWith(quad(-1, 1, id), id)});
    st->environment.ambient_color[0] = r;
    st->environment.ambient_color[1] = g;
    st->environment.ambient_color[2] = b;
    st->environment.ambient_intensity = 1.f;
    st->environment.params_set |= ossia::scene_environment::params_ambient;
    return st;
  };

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = sceneChain(p, withAmbient(1, 0, 0, 0xF1A0011u), vs, fs);
    const int b = sceneChain(p, withAmbient(0, 0, 1, 0xF1A0012u), vs, fs);
    const int side = p.addIsf(combine);
    if(a < 0 || b < 0 || side < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.imageOut(a, 0), p.imageIn(side, 0));
    p.wire(p.imageOut(b, 0), p.imageIn(side, 1));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(side, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO(
      "left " << scene::rgba_string(left) << " right "
              << scene::rgba_string(right));
  CHECK(left[0] > 200);
  CHECK(left[2] < 50);
  CHECK(right[0] < 50);
  CHECK(right[2] > 200);
}

TEST_CASE(
    "a scene without an environment has no ambient light",
    "[gfx][scene][environment]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_env_scaled.frag", kEnvAmbientScaledFrag);

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster
        = sceneChain(p, stateWith({nodeWith(quad(-1, 1, 0xF1A0021u), 21)}), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto c = r.img.center();
  INFO("center " << scene::rgba_string(c));
  CHECK(int(c[0]) == 0);
  CHECK(int(c[1]) == 0);
  CHECK(int(c[2]) == 0);
  CHECK(int(c[3]) == 255);
}

TEST_CASE(
    "alpha-blended draws composite over the opaque and blended draws behind them",
    "[gfx][scene][blend]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_depth.vert", kDepthVert);
  const QString fs = writeText(dir, "scenepp_blend.frag", kBlendFrag);

  // Quad over x in [x0, x1] at world depth z; the default camera looks down
  // -Z from z = 3, and the vertex shader writes z as reverse-Z depth, so a
  // larger z is nearer in both.
  auto mats = std::make_shared<std::vector<ossia::material_component_ptr>>();
  const auto quadAt = [&](float x0, float x1, float z, uint64_t id,
                          std::array<float, 4> color, bool blend) {
    auto pos = cpuBuffer(
        {x0, -1, z, x1, -1, z, x1, 1, z, x0, -1, z, x1, 1, z, x0, 1, z},
        ossia::buffer_data::usage::vertex_buffer);
    auto mat = std::make_shared<ossia::material_component>();
    mat->stable_id = id + 0x100u;
    mat->unlit = true;
    std::copy(color.begin(), color.end(), mat->base_color_factor);
    mat->alpha = blend ? ossia::alpha_mode::blend : ossia::alpha_mode::opaque_;
    mats->push_back(mat);
    ossia::mesh_primitive prim;
    prim.vertex_buffers = {pos};
    ossia::vertex_attribute p;
    p.semantic = ossia::attribute_semantic::position;
    p.format = ossia::vertex_format::float3;
    p.buffer_index = 0;
    p.byte_stride = 12;
    prim.attributes.push_back(p);
    prim.topology = ossia::primitive_topology::triangles;
    prim.vertex_count = 6;
    prim.stable_id = id;
    prim.bounds = {{x0, -1.f, z}, {x1, 1.f, z}};
    prim.material = mat;
    auto mesh = std::make_shared<ossia::mesh_component>();
    mesh->primitives.push_back(std::move(prim));
    mesh->bounds = mesh->primitives[0].bounds;
    mesh->dirty_index = 1;
    return nodeWith(ossia::mesh_component_ptr(std::move(mesh)), id);
  };

  // Scene order is the worst case for drawing in order: blended before
  // opaque, and the nearer blended quad before the farther one.
  //  left:  opaque blue at z = 0.1 behind 50% red at z = 0.5
  //  right: 50% red at z = 0.6 in front of 50% green at z = 0.3
  auto st = stateWith(
      {quadAt(-1, 0, 0.5f, 0xF1A0051u, {1, 0, 0, 0.5f}, true),
       quadAt(0, 1, 0.6f, 0xF1A0052u, {1, 0, 0, 0.5f}, true),
       quadAt(0, 1, 0.3f, 0xF1A0053u, {0, 1, 0, 0.5f}, true),
       quadAt(-1, 0, 0.1f, 0xF1A0054u, {0, 0, 1, 1}, false)});
  st->materials = mats;

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, st, vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO(
      "left " << scene::rgba_string(left) << " right "
              << scene::rgba_string(right));
  // Red over blue: (0.5, 0, 0.5).
  CHECK(std::abs(int(left[0]) - 128) < 10);
  CHECK(int(left[1]) < 10);
  CHECK(std::abs(int(left[2]) - 128) < 10);
  // Red over green over the black clear: (0.5, 0.25, 0).
  CHECK(std::abs(int(right[0]) - 128) < 10);
  CHECK(std::abs(int(right[1]) - 64) < 10);
  CHECK(int(right[2]) < 10);
}

TEST_CASE(
    "intersecting alpha-blended draws show through each other",
    "[gfx][scene][blend]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_depth.vert", kDepthVert);
  const QString blendFs = writeText(dir, "scenepp_blend.frag", kBlendFrag);
  QByteArray noBlend{kBlendFrag};
  noBlend.replace("\"ENABLE\": true", "\"ENABLE\": false");
  const QString opaqueFs = writeText(dir, "scenepp_noblend.frag", noBlend.constData());

  // Full-height quad from (-1, z0) to (1, z1), the vertex shader writing z as
  // reverse-Z depth (larger is nearer).
  auto mats = std::make_shared<std::vector<ossia::material_component_ptr>>();
  const auto slanted = [&](float z0, float z1, float y0, float y1, uint64_t id,
                           std::array<float, 4> color, bool blend) {
    auto pos = cpuBuffer(
        {-1, y0, z0, 1, y0, z1, 1, y1, z1, -1, y0, z0, 1, y1, z1, -1, y1, z0},
        ossia::buffer_data::usage::vertex_buffer);
    auto mat = std::make_shared<ossia::material_component>();
    mat->stable_id = id + 0x100u;
    mat->unlit = true;
    std::copy(color.begin(), color.end(), mat->base_color_factor);
    mat->alpha = blend ? ossia::alpha_mode::blend : ossia::alpha_mode::opaque_;
    mats->push_back(mat);
    ossia::mesh_primitive prim;
    prim.vertex_buffers = {pos};
    ossia::vertex_attribute p;
    p.semantic = ossia::attribute_semantic::position;
    p.format = ossia::vertex_format::float3;
    p.buffer_index = 0;
    p.byte_stride = 12;
    prim.attributes.push_back(p);
    prim.topology = ossia::primitive_topology::triangles;
    prim.vertex_count = 6;
    prim.stable_id = id;
    prim.bounds = {{-1.f, y0, std::min(z0, z1)}, {1.f, y1, std::max(z0, z1)}};
    prim.material = mat;
    auto mesh = std::make_shared<ossia::mesh_component>();
    mesh->primitives.push_back(std::move(prim));
    mesh->bounds = mesh->primitives[0].bounds;
    mesh->dirty_index = 1;
    return nodeWith(ossia::mesh_component_ptr(std::move(mesh)), id);
  };

  // 50% red rises from z = 0.2 on the left to 0.6 on the right, 50% green
  // falls from 0.6 to 0.2: they cross at x = 0 and their bounds have the same
  // centre, so they keep this order. On the right the red one is nearer and
  // drawn first; with depth write on, it hides the green one. An opaque blue
  // band in front over y > 0.5 still hides both.
  auto st = stateWith(
      {slanted(0.2f, 0.6f, -1.f, 1.f, 0xB1E0001u, {1, 0, 0, 0.5f}, true),
       slanted(0.6f, 0.2f, -1.f, 1.f, 0xB1E0002u, {0, 1, 0, 0.5f}, true),
       slanted(0.9f, 0.9f, 0.5f, 1.f, 0xB1E0003u, {0, 0, 1, 1}, false)});
  st->materials = mats;

  const auto render = [&](const QString& fs) {
    Result r;
    score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
      GfxPipeline p;
      const int raster = sceneChain(p, st, vs, fs);
      if(raster < 0)
      {
        r.err = "chain build failed: " + p.error();
        return;
      }
      const int sink = p.addSink({kSize, kSize});
      p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
      if(!p.create(api))
      {
        r.skipped = p.skipped();
        r.err = r.skipped ? std::string{} : p.error();
        return;
      }
      p.render(5);
      r.img = p.readback(sink);
    });
    return r;
  };

  const Result blended = render(blendFs);
  if(blended.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(blended.err.empty());
  REQUIRE(blended.img.valid());
  {
    // The image's top row is y = +1 on every backend (the sink's readback is
    // normalised).
    const auto left = blended.img.at(kSize / 4, kSize / 2 + kSize / 8);
    const auto right = blended.img.at(3 * kSize / 4, kSize / 2 + kSize / 8);
    const auto band = blended.img.at(3 * kSize / 4, kSize / 16);
    INFO(
        "left " << scene::rgba_string(left) << " right " << scene::rgba_string(right)
                << " band " << scene::rgba_string(band));
    // Green over red over the black clear on both sides: (0.25, 0.5, 0).
    for(const auto& c : {left, right})
    {
      CHECK(std::abs(int(c[0]) - 64) < 10);
      CHECK(std::abs(int(c[1]) - 128) < 10);
      CHECK(int(c[2]) < 10);
    }
    CHECK(int(band[0]) < 10);
    CHECK(int(band[1]) < 10);
    CHECK(int(band[2]) > 245);
  }

  // Without blending the raster keeps depth write for every draw: on the
  // right the nearer red quad, drawn first, hides the green one.
  const Result opaque = render(opaqueFs);
  REQUIRE(opaque.err.empty());
  REQUIRE(opaque.img.valid());
  {
    const auto right = opaque.img.at(3 * kSize / 4, kSize / 2 + kSize / 8);
    INFO("right " << scene::rgba_string(right));
    CHECK(int(right[0]) > 245);
    CHECK(int(right[1]) < 10);
  }
}

TEST_CASE("a scene node with visible == false is not drawn", "[gfx][scene][visibility]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_solid.frag", kSolidFrag);

  auto root = std::make_shared<ossia::scene_node>();
  root->id.value = 30;
  {
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(nodeWith(quad(-1, 0, 0xF1A0031u), 31, true));
    children->push_back(nodeWith(quad(0, 1, 0xF1A0032u), 32, false));
    root->children = std::move(children);
  }

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, stateWith({root}), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto shown = r.img.at(kSize / 4, kSize / 2);
  const auto hidden = r.img.at(3 * kSize / 4, kSize / 2);
  INFO(
      "visible half " << scene::rgba_string(shown) << " hidden half "
                      << scene::rgba_string(hidden));
  CHECK(shown[0] > 240);
  CHECK(hidden[0] < 20);
  CHECK(hidden[1] < 20);
  CHECK(hidden[2] < 20);
}

TEST_CASE(
    "a primitive-cloud bucket attribute's length() is the primitive count",
    "[gfx][scene][primitivecloud]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString csf = writeText(dir, "scenepp_length.cs", kLengthCsf);

  constexpr int kRows = 5;
  auto cloud = std::make_shared<ossia::primitive_cloud_component>();
  {
    std::vector<float> rows(kRows * 4);
    for(int i = 0; i < kRows; ++i)
      rows[i * 4] = float(i);
    cloud->raw_data = cpuBuffer(std::move(rows), ossia::buffer_data::usage::storage_buffer);
  }
  cloud->row_stride = 16;
  cloud->primitive_count = kRows;
  cloud->format_id = "scenepp.cloud";
  cloud->bounds = {{0.f, 0.f, 0.f}, {4.f, 0.f, 0.f}};
  cloud->stable_id = 0xF1A0041u;

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(
        stateWith({nodeWith(ossia::primitive_cloud_component_ptr{cloud}, 41)})));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    auto filterNode = std::make_unique<score::gfx::FlattenedSceneFilterNode>();
    filterNode->m_mode = 12;
    filterNode->m_match = 0;
    filterNode->m_match_str = "scenepp.cloud";
    const int filter = p.addNode(std::move(filterNode));
    const int c = p.addCsf(csf);
    if(hn < 0 || flat < 0 || filter < 0 || c < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(filter, 0));
    p.wire(p.nodeGeometryOut(filter, 0), p.geometryIn(c, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(c, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  // Needs the GL context the render created: never before it.
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto px = r.img.center();
  INFO("cloud_id.length() " << int(px[0]));
  CHECK(int(px[0]) == kRows);
}

TEST_CASE(
    "moving a primitive cloud re-uploads its cloud_meta, not its rows",
    "[gfx][scene][primitivecloud]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString csf = writeText(dir, "scenepp_cloud_meta.cs", kCloudMetaCsf);

  constexpr int kRows = 1000;
  auto cloud = std::make_shared<ossia::primitive_cloud_component>();
  {
    std::vector<float> rows(kRows * 4);
    for(int i = 0; i < kRows; ++i)
      rows[i * 4] = float(i + 3); // row 1 starts at float 4: 4.0
    cloud->raw_data = cpuBuffer(std::move(rows), ossia::buffer_data::usage::storage_buffer);
  }
  cloud->row_stride = 16;
  cloud->primitive_count = kRows;
  cloud->format_id = "scenepp.moving";
  cloud->bounds = {{0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}};
  cloud->stable_id = 0xF1A0061u;

  const auto placed = [&](float x, int64_t version) {
    ossia::scene_transform t;
    t.translation[0] = x;
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(t);
    children->push_back(ossia::primitive_cloud_component_ptr{cloud});
    auto n = std::make_shared<ossia::scene_node>();
    n->id.value = 61;
    n->children = std::move(children);
    auto st = stateWith({n});
    st->version = version;
    st->dirty_index = version;
    return st;
  };

  struct Uploads
  {
    uint64_t rows{}, meta{};
  };
  const auto uploads = [](GfxPipeline& p) {
    Uploads u;
    for(const auto& rl : p.graph().renderLists())
    {
      u.rows += rl->registry().primitiveCloudUploads.rows;
      u.meta += rl->registry().primitiveCloudUploads.meta;
    }
    return u;
  };

  Result before, after;
  Uploads u0, u1, u2;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto sceneNode = std::make_unique<StaticSceneNode>(placed(0.25f, 1));
    auto* scene = sceneNode.get();
    const int hn = p.addNode(std::move(sceneNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    auto filterNode = std::make_unique<score::gfx::FlattenedSceneFilterNode>();
    filterNode->m_mode = 12;
    filterNode->m_match = 0;
    filterNode->m_match_str = "scenepp.moving";
    const int filter = p.addNode(std::move(filterNode));
    const int c = p.addCsf(csf);
    if(hn < 0 || flat < 0 || filter < 0 || c < 0)
    {
      before.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(filter, 0));
    p.wire(p.nodeGeometryOut(filter, 0), p.geometryIn(c, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(c, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      before.skipped = p.skipped();
      before.err = before.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    before.img = p.readback(sink);
    u0 = uploads(p);

    // The cloud moves, a frame at a time, as when a position is automated.
    for(int step = 1; step <= 4; ++step)
    {
      scene->state = placed(0.25f + 0.125f * step, 1 + step);
      p.render(2);
    }
    u1 = uploads(p);
    after.img = p.readback(sink);
    p.render(3);
    u2 = uploads(p);
  });
  if(before.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(before.err.empty());
  REQUIRE(before.img.valid());
  REQUIRE(after.img.valid());

  const auto px0 = before.img.center();
  const auto px1 = after.img.center();
  INFO("before " << scene::rgba_string(px0) << " after " << scene::rgba_string(px1));
  INFO("row uploads " << u0.rows << " -> " << u1.rows << " -> " << u2.rows
                      << ", meta uploads " << u0.meta << " -> " << u1.meta << " -> "
                      << u2.meta);
  // The consumer reads the rows and the current model matrix.
  CHECK(std::abs(int(px0[0]) - 64) <= 1);  // 0.25
  CHECK(std::abs(int(px1[0]) - 191) <= 1); // 0.75
  CHECK(int(px0[1]) == 4);
  CHECK(int(px1[1]) == 4);
  // The rows went up once; each move re-uploaded cloud_meta, nothing when still.
  CHECK(u0.rows >= 1);
  CHECK(u1.rows == u0.rows);
  CHECK(u1.meta >= u0.meta + 4);
  CHECK(u2.rows == u1.rows);
  CHECK(u2.meta == u1.meta);
}

// A draw command's baseInstance is its first instance slot, not its draw
// index: they part ways after an instanced draw. The library's scene filters
// read per_draws[baseInstance], so every draw after an instanced one was
// judged on another draw's record (shader board P09). Library
// scene_filter_transform keeps draws whose world origin is 500..5000 from the
// camera, on [an instanced quad at the origin, drawn on the left, three
// instances; an instanced quad 1000 away, drawn on the right, one instance]:
// only the right half may be drawn. The second draw's baseInstance is 3, past
// the end of per_draws.
TEST_CASE(
    "a library scene filter judges each draw on its own per_draws record",
    "[gfx][scene][scene-filter][P09]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString rel = QStringLiteral("presets/filters/scene_filter_transform.csf");
  const QString filterPath = library::find(rel);
  if(filterPath.isEmpty())
    SKIP(library::skip_reason(rel));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_p09.vert", kVert);
  const QString fs = writeText(dir, "scenepp_p09.frag", kSolidFrag);

  auto instanced = [](ossia::mesh_component_ptr proto, uint32_t count) {
    auto inst = std::make_shared<ossia::instance_component>();
    inst->prototype = std::move(proto);
    inst->instance_count = count;
    inst->transform_type = ossia::instance_component::transform_format::translation;
    inst->instance_transforms = cpuBuffer(
        std::vector<float>(3 * count, 0.f), ossia::buffer_data::usage::storage_buffer);
    inst->dirty_index = 1;
    return ossia::instance_component_ptr{inst};
  };
  auto placed = [](ossia::scene_payload payload, float x, uint64_t id) {
    ossia::scene_transform t;
    t.translation[0] = x;
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(t);
    children->push_back(std::move(payload));
    auto n = std::make_shared<ossia::scene_node>();
    n->id.value = id;
    n->children = std::move(children);
    return ossia::scene_node_ptr{n};
  };
  auto st = stateWith(
      {placed(instanced(quad(-1.f, 0.f, 0xF1A0091u), 3), 0.f, 91),
       placed(instanced(quad(0.f, 1.f, 0xF1A0092u), 1), 1000.f, 92)});

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    library::RootGuard root{ctx};
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(st));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int filter = p.addCsf(filterPath);
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(filter, 0));
    p.wire(p.geometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    auto& f = *p.isf(filter);
    setControl(f, nth_control_input(f, 0), ossia::value{0});      // mode: distance band
    setControl(f, nth_control_input(f, 1), ossia::value{500.f});  // nearDistance
    setControl(f, nth_control_input(f, 2), ossia::value{5000.f}); // farDistance
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO("left " << scene::rgba_string(left) << " right " << scene::rgba_string(right));
  CHECK(right[0] > 200);
  CHECK(left[0] < 32);
}

// An instance group's PerDraw.tag_hash is its prototype material's tag. It
// was always 0 (the instanced draws were emitted without a material index),
// so a tag filter could not tell instance groups apart. Library
// scene_filter_by_tag_hash keeping tag "b" on [instances tagged "a", left;
// instances tagged "b", right]: only the right half may be drawn.
TEST_CASE(
    "a tag filter selects instance groups by their prototype material's tag",
    "[gfx][scene][scene-filter][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString rel = QStringLiteral("presets/filters/scene_filter_by_tag_hash.csf");
  const QString filterPath = library::find(rel);
  if(filterPath.isEmpty())
    SKIP(library::skip_reason(rel));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_tags.vert", kVert);
  const QString fs = writeText(dir, "scenepp_tags.frag", kSolidFrag);

  auto tagged = [](const char* tag, uint64_t id) {
    auto m = std::make_shared<ossia::material_component>();
    m->stable_id = id;
    m->unlit = true;
    m->tag = tag;
    return ossia::material_component_ptr{m};
  };
  auto instanced = [](ossia::mesh_component_ptr mesh, ossia::material_component_ptr mat,
                      uint32_t count) {
    auto proto = std::make_shared<ossia::mesh_component>(*mesh);
    proto->primitives[0].material = std::move(mat);
    auto inst = std::make_shared<ossia::instance_component>();
    inst->prototype = std::move(proto);
    inst->instance_count = count;
    inst->transform_type = ossia::instance_component::transform_format::translation;
    inst->instance_transforms = cpuBuffer(
        std::vector<float>(3 * count, 0.f), ossia::buffer_data::usage::storage_buffer);
    inst->dirty_index = 1;
    return ossia::instance_component_ptr{inst};
  };
  const auto matA = tagged("a", 0xA0911u);
  const auto matB = tagged("b", 0xA0912u);
  auto st = stateWith(
      {nodeWith(instanced(quad(-1.f, 0.f, 0xF1A0093u), matA, 3), 93),
       nodeWith(instanced(quad(0.f, 1.f, 0xF1A0094u), matB, 2), 94)});
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{matA, matB});

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    library::RootGuard root{ctx};
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(st));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int filter = p.addCsf(filterPath);
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(filter, 0));
    p.wire(p.geometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    // hash = FNV-1a-32("b"), as the preprocessor stamps PerDraw.tag_hash.
    const auto hash = (uint32_t)ossia::hash_string(std::string{"b"});
    auto& f = *p.isf(filter);
    setControl(f, nth_control_input(f, 0), ossia::value{(int)hash});
    setControl(f, nth_control_input(f, 1), ossia::value{0});
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO("left " << scene::rgba_string(left) << " right " << scene::rgba_string(right));
  CHECK(right[0] > 200);
  CHECK(left[0] < 32);
}

// The Flattened Scene Filter selects draws in the merged batch by the
// per-draw keys the preprocessor publishes (P05). The key of command c was
// read from per_draws[first_instance of c], an instance slot, where per_draws
// has one record per command: every command after an instance group of more
// than one instance read another draw's key or none. [3 instances tagged "a",
// left; 2 instances tagged "b", right], keeping tag "b": the right half is
// drawn, the left is not.
TEST_CASE(
    "the flattened filter keys each instance group by its own draw",
    "[gfx][scene][scene-filter][instancing][P05]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_flatkeys.vert", kVert);
  const QString fs = writeText(dir, "scenepp_flatkeys.frag", kSolidFrag);

  auto tagged = [](const char* tag, uint64_t id) {
    auto m = std::make_shared<ossia::material_component>();
    m->stable_id = id;
    m->unlit = true;
    m->tag = tag;
    return ossia::material_component_ptr{m};
  };
  auto instanced = [](ossia::mesh_component_ptr mesh, ossia::material_component_ptr mat,
                      uint32_t count) {
    auto proto = std::make_shared<ossia::mesh_component>(*mesh);
    proto->primitives[0].material = std::move(mat);
    auto inst = std::make_shared<ossia::instance_component>();
    inst->prototype = std::move(proto);
    inst->instance_count = count;
    inst->transform_type = ossia::instance_component::transform_format::translation;
    inst->instance_transforms = cpuBuffer(
        std::vector<float>(3 * count, 0.f), ossia::buffer_data::usage::storage_buffer);
    inst->dirty_index = 1;
    return ossia::instance_component_ptr{inst};
  };
  const auto matA = tagged("a", 0xA0921u);
  const auto matB = tagged("b", 0xA0922u);
  auto st = stateWith(
      {nodeWith(instanced(quad(-1.f, 0.f, 0xF1A00A3u), matA, 3), 95),
       nodeWith(instanced(quad(0.f, 1.f, 0xF1A00A4u), matB, 2), 96)});
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{matA, matB});

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(st));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    auto filterNode = std::make_unique<score::gfx::FlattenedSceneFilterNode>();
    filterNode->m_mode = 12; // tag == match_str
    filterNode->m_match = 0;
    filterNode->m_match_str = "b";
    const int filter = p.addNode(std::move(filterNode));
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || filter < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(filter, 0));
    p.wire(p.nodeGeometryOut(filter, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO("left " << scene::rgba_string(left) << " right " << scene::rgba_string(right));
  CHECK(right[0] > 200);
  CHECK(left[0] < 32);
}

// The Scene Preprocessor's texture pool is materialArray<k> / materialDyn<s>
// (P32). The per-channel aliases baseColorArray<k>, metalRoughDyn<s>, ...
// that saved shaders declare still name the same textures, and are said to
// be deprecated, once, naming the input and its replacement.
namespace
{
QStringList g_p32Warnings;
void captureP32(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
  if(type == QtWarningMsg)
    g_p32Warnings.push_back(msg);
}
}

TEST_CASE(
    "a shader input naming a deprecated scene texture alias is warned about",
    "[gfx][scene][P32]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_alias.vert", kVert);
  const QString fs = writeText(dir, "scenepp_alias.frag", "/*{" SCENE_RASTER_HEADER R"(
  "INPUTS": [ { "NAME": "baseColorArray0", "TYPE": "image", "IS_ARRAY": true },
              { "NAME": "materialArray0", "TYPE": "image", "IS_ARRAY": true } ]
}*/
void main()
{
  isf_FragColor = texture(baseColorArray0, vec3(0.5, 0.5, 0.0)) + texture(materialArray0, vec3(0.5, 0.5, 0.0));
}
)");
  auto st = stateWith({nodeWith(quad(-1.f, 1.f, 0xF1A00B1u), 97)});

  Result r;
  g_p32Warnings.clear();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    // Inside the application, which installs its own handler.
    auto previous = qInstallMessageHandler(captureP32);
    struct Restore
    {
      QtMessageHandler h;
      ~Restore() { qInstallMessageHandler(h); }
    } restore{previous};
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(st));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  int aliasWarnings = 0, poolWarnings = 0;
  for(const auto& w : g_p32Warnings)
  {
    if(w.contains("baseColorArray0") && w.contains("materialArray"))
      aliasWarnings++;
    if(w.contains("\"materialArray0\""))
      poolWarnings++;
  }
  INFO(g_p32Warnings.join("\n").toStdString());
  CHECK(aliasWarnings == 1);
  CHECK(poolWarnings == 0);
}

// A primitive cloud whose rows live in a GPU buffer: its range of raw_splats
// was zero-filled instead of copied (shader board P12). The rows are copied on
// the GPU now, every frame.
TEST_CASE(
    "a GPU-resident primitive cloud's rows reach raw_splats",
    "[gfx][scene][primitivecloud][P12]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString csf = writeText(dir, "scenepp_cloud_gpu.cs", kCloudMetaCsf);

  constexpr int kRows = 64;
  std::vector<float> rows(kRows * 4);
  for(int i = 0; i < kRows; ++i)
    rows[i * 4] = float(i + 3); // raw_splats.values[4] = row 1 = 4.0

  Result r;
  std::string setupError;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto sceneNode = std::make_unique<StaticSceneNode>();
    auto* scene = sceneNode.get();
    const int hn = p.addNode(std::move(sceneNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    auto filterNode = std::make_unique<score::gfx::FlattenedSceneFilterNode>();
    filterNode->m_mode = 12;
    filterNode->m_match = 0;
    filterNode->m_match_str = "scenepp.gpucloud";
    const int filter = p.addNode(std::move(filterNode));
    const int c = p.addCsf(csf);
    if(hn < 0 || flat < 0 || filter < 0 || c < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(filter, 0));
    p.wire(p.nodeGeometryOut(filter, 0), p.geometryIn(c, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(c, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }

    // The producer's GPU buffer, on the pipeline's QRhi.
    auto rs = p.sink(sink)->renderState();
    if(!rs || !rs->rhi)
    {
      r.err = "no QRhi";
      return;
    }
    QRhi& rhi = *rs->rhi;
    const quint32 bytes = quint32(rows.size() * sizeof(float));
    std::unique_ptr<QRhiBuffer> gpuRows{rhi.newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, bytes)};
    QRhiCommandBuffer* cb{};
    if(!gpuRows->create() || rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
    {
      r.err = "cannot upload the producer's buffer";
      return;
    }
    auto* batch = rhi.nextResourceUpdateBatch();
    batch->uploadStaticBuffer(gpuRows.get(), 0, bytes, rows.data());
    cb->resourceUpdate(batch);
    rhi.endOffscreenFrame();

    auto cloud = std::make_shared<ossia::primitive_cloud_component>();
    auto res = std::make_shared<ossia::buffer_resource>();
    res->resource = ossia::gpu_buffer_handle{
        .native_handle = gpuRows.get(), .byte_size = int64_t(bytes)};
    res->dirty_index = 1;
    cloud->raw_data = res;
    cloud->row_stride = 16;
    cloud->primitive_count = kRows;
    cloud->format_id = "scenepp.gpucloud";
    cloud->bounds = {{0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}};
    cloud->stable_id = 0xF1A0071u;
    scene->state = stateWith({nodeWith(ossia::primitive_cloud_component_ptr{cloud}, 71)});

    p.render(5);
    r.img = p.readback(sink);

    // The producer reallocates: the same buffer_resource, the same
    // dirty_index, another GPU buffer (row 1 = 9). The copy source was not in
    // the cloud fingerprint, so the preprocessor kept copying from the old
    // buffer -- kept alive here, so that it reads 4 rather than freed memory.
    for(int i = 0; i < kRows; ++i)
      rows[i * 4] = float(i + 8);
    std::unique_ptr<QRhiBuffer> gpuRows2{rhi.newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, bytes)};
    if(!gpuRows2->create() || rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
    {
      r.err = "cannot upload the reallocated buffer";
      return;
    }
    batch = rhi.nextResourceUpdateBatch();
    batch->uploadStaticBuffer(gpuRows2.get(), 0, bytes, rows.data());
    cb->resourceUpdate(batch);
    rhi.endOffscreenFrame();
    res->resource = ossia::gpu_buffer_handle{
        .native_handle = gpuRows2.get(), .byte_size = int64_t(bytes)};
    scene->state = stateWith({nodeWith(ossia::primitive_cloud_component_ptr{cloud}, 71)});
    p.render(5);
    r.after = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = compute_shader_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto px = r.img.center();
  INFO("raw_splats.values[4] * 255 = " << int(px[1]));
  CHECK(int(px[1]) == 4);
  REQUIRE(r.after.valid());
  INFO("after the reallocation: " << int(r.after.center()[1]));
  CHECK(int(r.after.center()[1]) == 9);
}

TEST_CASE(
    "a preprocessor keeps its texture when another one on the same output "
    "grows the shared texture pool",
    "[gfx][scene][material][texture]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // classic_pbr, the textured tier that replaced classic_pbr_full (archived by
  // the shading-tiers rework, which left this case skipping in silence).
  const QString kFrag = QStringLiteral("presets/rasterizers/classic_pbr.frag");
  if(library::root().isEmpty())
    SKIP(library::skip_reason(kFrag));
  const QString presetDir = library::dir_of(kFrag);
  INFO(library::skip_reason(kFrag));
  REQUIRE(!presetDir.isEmpty());
  const QDir presets(presetDir);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString combine = writeText(dir, "scenepp_side.fs", kSideBySide);
  const QString vs = presets.filePath(QStringLiteral("classic_pbr.vert"));
  const QString fs = presets.filePath(QStringLiteral("classic_pbr.frag"));

  Result before, after;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const library::RootGuard libraryRoot{ctx};

    GfxPipeline p;
    auto nodeA = std::make_unique<StaticSceneNode>(
        texturedQuad(solidTextured(Qt::red, 0xF1A0051u), 0xF1A0052u, 1));
    auto nodeB = std::make_unique<StaticSceneNode>();
    auto matB = std::make_shared<ossia::material_component>();
    matB->stable_id = 0xF1A0053u;
    matB->unlit = true;
    nodeB->state = texturedQuad(matB, 0xF1A0054u, 1);
    auto* sceneB = nodeB.get();

    const int ha = p.addNode(std::move(nodeA));
    const int hb = p.addNode(std::move(nodeB));
    const int fa = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int fb = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int ra = p.addRaster(vs, fs);
    const int rb = p.addRaster(vs, fs);
    const int side = p.addIsf(combine);
    if(ha < 0 || hb < 0 || fa < 0 || fb < 0 || ra < 0 || rb < 0 || side < 0)
    {
      before.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(ha, 0), p.nodeSceneIn(fa, 0));
    p.wire(p.nodeSceneOut(hb, 0), p.nodeSceneIn(fb, 0));
    p.wire(p.nodeGeometryOut(fa, 0), p.geometryIn(ra, 0));
    p.wire(p.nodeGeometryOut(fb, 0), p.geometryIn(rb, 0));
    p.wire(p.imageOut(ra, 0), p.imageIn(side, 0));
    p.wire(p.imageOut(rb, 0), p.imageIn(side, 1));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(side, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      before.skipped = p.skipped();
      before.err = before.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    before.img = p.readback(sink);

    // B now references a texture of the same size: a second layer in the
    // bucket A's texture lives in, so the bucket's array is recreated.
    sceneB->state = texturedQuad(solidTextured(Qt::blue, 0xF1A0055u), 0xF1A0054u, 2);
    p.render(6);
    after.img = p.readback(sink);
  });
  if(before.skipped)
    SKIP("backend unavailable");
  REQUIRE(before.err.empty());
  REQUIRE(before.img.valid());
  REQUIRE(after.img.valid());

  const int y = kSize / 2;
  const auto a0 = before.img.at(20, y);
  const auto b0 = before.img.at(44, y);
  const auto a1 = after.img.at(20, y);
  const auto b1 = after.img.at(44, y);
  INFO(
      "before A " << scene::rgba_string(a0) << " B " << scene::rgba_string(b0)
                  << " | after A " << scene::rgba_string(a1) << " B "
                  << scene::rgba_string(b1));
  const auto red = [](auto c) { return c[0] > 200 && c[1] < 50 && c[2] < 50; };
  const auto blue = [](auto c) { return c[2] > 200 && c[0] < 50 && c[1] < 50; };
  const auto white = [](auto c) { return c[0] > 200 && c[1] > 200 && c[2] > 200; };
  CHECK(red(a0));
  CHECK(white(b0));
  CHECK(red(a1));
  CHECK(blue(b1));
}

TEST_CASE(
    "a preprocessor keeps its meshes when another one on the same output changes "
    "its scene",
    "[gfx][scene][slab]")
{
  // The one whose scene does not change draws from its slabs without marking
  // them. The sweep of the other freed them, and its next mesh was written
  // there (gallery-gfx/configure-primitive.score, a node deleted and undone).
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString kFrag = QStringLiteral("presets/rasterizers/classic_pbr.frag");
  if(library::root().isEmpty())
    SKIP(library::skip_reason(kFrag));
  const QString presetDir = library::dir_of(kFrag);
  INFO(library::skip_reason(kFrag));
  REQUIRE(!presetDir.isEmpty());
  const QDir presets(presetDir);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString combine = writeText(dir, "scenepp_side.fs", kSideBySide);
  const QString vs = presets.filePath(QStringLiteral("classic_pbr.vert"));
  const QString fs = presets.filePath(QStringLiteral("classic_pbr.frag"));

  constexpr uint64_t meshA = 0xF1A0062u, meshB = 0xF1A0070u;
  Result before, after;
  bool keptA = false, freedB = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const library::RootGuard libraryRoot{ctx};
    const auto unlit = [](uint64_t id) {
      auto m = std::make_shared<ossia::material_component>();
      m->stable_id = id;
      m->unlit = true;
      return m;
    };

    GfxPipeline p;
    auto nodeA = std::make_unique<StaticSceneNode>(
        texturedQuad(unlit(0xF1A0061u), meshA, 1));
    auto nodeB = std::make_unique<StaticSceneNode>();
    const auto matB = unlit(0xF1A0063u);
    nodeB->state = texturedQuad(matB, meshB, 1);
    auto* sceneB = nodeB.get();

    const int ha = p.addNode(std::move(nodeA));
    const int hb = p.addNode(std::move(nodeB));
    const int fa = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int fb = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int ra = p.addRaster(vs, fs);
    const int rb = p.addRaster(vs, fs);
    const int side = p.addIsf(combine);
    p.wire(p.nodeSceneOut(ha, 0), p.nodeSceneIn(fa, 0));
    p.wire(p.nodeSceneOut(hb, 0), p.nodeSceneIn(fb, 0));
    p.wire(p.nodeGeometryOut(fa, 0), p.geometryIn(ra, 0));
    p.wire(p.nodeGeometryOut(fb, 0), p.geometryIn(rb, 0));
    p.wire(p.imageOut(ra, 0), p.imageIn(side, 0));
    p.wire(p.imageOut(rb, 0), p.imageIn(side, 1));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(side, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      before.skipped = p.skipped();
      before.err = before.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    before.img = p.readback(sink);

    // Meshes come and go in B. They are small: written over A's, they show.
    for(int i = 1; i <= 6; i++)
    {
      sceneB->state = texturedQuad(matB, meshB + i, 1 + i, 0.1f);
      p.render(5);
    }
    after.img = p.readback(sink);
    const auto& reg = p.sink(sink)->renderer()->registry();
    keptA = reg.hasMeshSlab(meshA);
    freedB = !reg.hasMeshSlab(meshB);
  });
  if(before.skipped)
    SKIP("backend unavailable");
  REQUIRE(before.err.empty());
  REQUIRE(before.img.valid());
  REQUIRE(after.img.valid());
  CHECK(keptA);
  CHECK(freedB);

  // Left half: A, the same all along.
  int lit = 0, changed = 0;
  for(int y = 0; y < kSize; y++)
    for(int x = 0; x < kSize / 2; x++)
    {
      lit += before.img.at(x, y)[0] > 200;
      changed += !near(before.img.at(x, y), after.img.at(x, y), 4);
    }
  CHECK(lit > kSize * kSize / 8);
  CHECK(changed == 0);
}

TEST_CASE(
    "a live texture keeps its slot when another preprocessor on the same output "
    "changes its scene",
    "[gfx][scene][material][dynamic-slot]")
{
  // The material was written with the number of the slot. The sweep of the
  // other preprocessor gave the slot to another texture, and the one whose
  // scene stays the same went on publishing the former table
  // (gallery-threedim/pbr-mesh.score, nodes deleted and undone).
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString kFrag = QStringLiteral("presets/rasterizers/classic_pbr.frag");
  if(library::root().isEmpty())
    SKIP(library::skip_reason(kFrag));
  const QString presetDir = library::dir_of(kFrag);
  INFO(library::skip_reason(kFrag));
  REQUIRE(!presetDir.isEmpty());
  const QDir presets(presetDir);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString combine = writeText(dir, "scenepp_side.fs", kSideBySide);
  const QString vs = presets.filePath(QStringLiteral("classic_pbr.vert"));
  const QString fs = presets.filePath(QStringLiteral("classic_pbr.frag"));

  Result r;
  bool ran = false, resolved = false, kept = true;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const library::RootGuard libraryRoot{ctx};
    const auto live = [](uint64_t id, QRhiTexture* t) {
      auto m = std::make_shared<ossia::material_component>();
      m->stable_id = id;
      m->unlit = true;
      m->base_color_texture.texture.native_handle = t;
      return m;
    };

    GfxPipeline p;
    auto nodeA = std::make_unique<StaticSceneNode>(
        texturedQuad(live(0xF1A0081u, nullptr), 0xF1A0082u, 1));
    auto nodeB = std::make_unique<StaticSceneNode>(
        texturedQuad(live(0xF1A0083u, nullptr), 0xF1A0084u, 1));
    auto *sceneA = nodeA.get(), *sceneB = nodeB.get();

    const int ha = p.addNode(std::move(nodeA));
    const int hb = p.addNode(std::move(nodeB));
    const int fa = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int fb = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int ra = p.addRaster(vs, fs);
    const int rb = p.addRaster(vs, fs);
    const int side = p.addIsf(combine);
    p.wire(p.nodeSceneOut(ha, 0), p.nodeSceneIn(fa, 0));
    p.wire(p.nodeSceneOut(hb, 0), p.nodeSceneIn(fb, 0));
    p.wire(p.nodeGeometryOut(fa, 0), p.geometryIn(ra, 0));
    p.wire(p.nodeGeometryOut(fb, 0), p.geometryIn(rb, 0));
    p.wire(p.imageOut(ra, 0), p.imageIn(side, 0));
    p.wire(p.imageOut(rb, 0), p.imageIn(side, 1));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(side, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(2);

    auto* renderer = p.sink(sink)->renderer();
    std::vector<QRhiTexture*> textures;
    for(int i = 0; i < 3; i++)
    {
      textures.push_back(
          renderer->state.rhi->newTexture(QRhiTexture::RGBA8, QSize{16, 16}));
      textures.back()->create();
    }

    sceneA->state = texturedQuad(live(0xF1A0085u, textures[0]), 0xF1A0082u, 2);
    p.render(2);
    const auto& pool = renderer->registry().texturePool();
    const auto slotOfA = [&] {
      auto it = pool.dynamicSlotMap.find(textures[0]->globalResourceId());
      return it != pool.dynamicSlotMap.end() ? it->second : -1;
    };
    const int slot = slotOfA();
    resolved = slot >= 0;
    for(int i = 0; i < 6; i++)
    {
      sceneB->state = texturedQuad(
          live(0xF1A0090u + i, textures[1 + i % 2]), 0xF1A00A0u + i, 2 + i);
      p.render(3);
      kept &= slotOfA() == slot && pool.dynamicTextures[slot] == textures[0];
    }

    // Let go of before they are freed.
    sceneA->state = texturedQuad(live(0xF1A0086u, nullptr), 0xF1A0082u, 3);
    sceneB->state = texturedQuad(live(0xF1A0087u, nullptr), 0xF1A0084u, 20);
    p.render(6);
    for(auto* t : textures)
    {
      renderer->registry().forgetDynamicTexture(t);
      t->deleteLater();
    }
    ran = true;
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(ran);
  CHECK(resolved);
  CHECK(kept);
}

TEST_CASE(
    "a scene parsed again from the same file keeps its textures",
    "[gfx][scene][material][texture]")
{
  // An asset loaded again (the same file chosen again, or redo of a file
  // change) brings fresh material objects carrying the stable ids of the ones
  // they replace. They get fresh Material arena slots, which must be filled
  // although the materials list looks unchanged.
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // classic_pbr: the textured tier that replaced classic_pbr_full.
  const QString kFrag = QStringLiteral("presets/rasterizers/classic_pbr.frag");
  if(library::root().isEmpty())
    SKIP(library::skip_reason(kFrag));
  const QString presetDir = library::dir_of(kFrag);
  INFO(library::skip_reason(kFrag));
  REQUIRE(!presetDir.isEmpty());
  const QDir presets(presetDir);
  const QString vs = presets.filePath(QStringLiteral("classic_pbr.vert"));
  const QString fs = presets.filePath(QStringLiteral("classic_pbr.frag"));

  Result before, after;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const library::RootGuard libraryRoot{ctx};

    GfxPipeline p;
    auto node = std::make_unique<StaticSceneNode>(
        texturedQuad(solidTextured(Qt::yellow, 0xD0C0001u), 0xD0C0002u, 1));
    auto* scene = node.get();
    const int h = p.addNode(std::move(node));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(h < 0 || flat < 0 || raster < 0)
    {
      before.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(h, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      before.skipped = p.skipped();
      before.err = before.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    before.img = p.readback(sink);

    // The same file parsed again: equal ids, new objects.
    scene->state
        = texturedQuad(solidTextured(Qt::yellow, 0xD0C0001u), 0xD0C0002u, 2);
    p.render(6);
    after.img = p.readback(sink);
  });
  if(before.skipped)
    SKIP("backend unavailable");
  REQUIRE(before.err.empty());
  REQUIRE(before.img.valid());
  REQUIRE(after.img.valid());

  const auto c0 = before.img.at(kSize / 2, kSize / 2);
  const auto c1 = after.img.at(kSize / 2, kSize / 2);
  INFO("before " << scene::rgba_string(c0) << " after " << scene::rgba_string(c1));
  const auto yellow = [](auto c) { return c[0] > 200 && c[1] > 200 && c[2] < 50; };
  CHECK(yellow(c0));
  CHECK(yellow(c1));
}

// An instance_component whose per-instance transforms and colors are CPU
// buffer_data -- as scene importers (USD point instancers and instanceable
// prims) produce them -- places and tints every instance. Only GPU-resident
// streams were read: CPU ones were ignored, so every instance sat at the
// prototype's origin with the default white. A narrow quad at x = 0, two
// instances: red at x = -0.5, green at x = +0.5 (scaled 2x in x). The centre
// must stay clear.
namespace
{
constexpr const char* kInstanceVert = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  vec3 p = mat3(inst_matrix0.xyz, inst_matrix1.xyz, inst_matrix2.xyz) * position
           + inst_translation;
  v_color = inst_color0;
  gl_Position = clipSpaceCorrMatrix * vec4(p.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

// For a translation-only group: its compact slots carry no matrix.
constexpr const char* kTranslationVert = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  v_color = inst_color0;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy + inst_translation.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

constexpr const char* kInstanceFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "inst_translation", "SEMANTIC": "translation", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_color0", "SEMANTIC": "instance_color0", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix0", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix1", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix2", "REQUIRED": false },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" }, { "TYPE": "vec4", "NAME": "v_color" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" }, { "TYPE": "vec4", "NAME": "v_color" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": []
}*/
void main()
{
  isf_FragColor = vec4(v_color.rgb, 1.0);
}
)";
}

TEST_CASE(
    "CPU-resident instance transforms and colors place and tint each instance",
    "[gfx][scene][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool matrices = GENERATE(true, false);
  CAPTURE(backend_name(api), matrices);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs
      = writeText(dir, "scenepp_cpu_inst.vert", matrices ? kInstanceVert : kTranslationVert);
  const QString fs = writeText(dir, "scenepp_cpu_inst.frag", kInstanceFrag);

  auto inst = std::make_shared<ossia::instance_component>();
  inst->prototype = quad(-0.1f, 0.1f, 0xF1A00C1u);
  inst->instance_count = 2;
  using TF = ossia::instance_component::transform_format;
  if(matrices)
  {
    // Column-major: identity at x = -0.5; scale x 2 at x = +0.5.
    inst->transform_type = TF::mat4;
    inst->instance_transforms = cpuBuffer(
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0, 1,
         2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0, 1},
        ossia::buffer_data::usage::storage_buffer);
  }
  else
  {
    // instance_component's `translation` layout: a tight vec3 per instance.
    inst->transform_type = TF::translation;
    inst->instance_transforms = cpuBuffer(
        {-0.5f, 0, 0, 0.5f, 0, 0}, ossia::buffer_data::usage::storage_buffer);
  }
  inst->instance_colors = cpuBuffer(
      {1, 0, 0, 1, 0, 1, 0, 1}, ossia::buffer_data::usage::storage_buffer);
  inst->dirty_index = 1;
  auto st = stateWith({nodeWith(ossia::instance_component_ptr{inst}, 0xC1)});

  Result r;
  uint64_t copiesAfterFirst{}, copiesAfterMore{};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, st, vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
    // The streams do not change: their copies were issued by the rebuild's
    // frame, and are not issued again.
    copiesAfterFirst = score::gfx::scenePreprocessorStats().onceCopies;
    p.render(3);
    copiesAfterMore = score::gfx::scenePreprocessorStats().onceCopies;
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  CHECK(copiesAfterFirst > 0);
  CHECK(copiesAfterMore == copiesAfterFirst);
  const auto left = r.img.at(kSize / 4, kSize / 2);
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  const auto centre = r.img.center();
  INFO("left " << scene::rgba_string(left) << " right " << scene::rgba_string(right)
               << " centre " << scene::rgba_string(centre));
  CHECK(left[0] > 200);
  CHECK(left[1] < 50);
  CHECK(right[1] > 200);
  CHECK(right[0] < 50);
  CHECK(centre[0] < 50);
  CHECK(centre[1] < 50);

  // The second quad's extent tells its matrix: x 0.4..0.6 unscaled, 0.3..0.7
  // scaled 2x. Columns 43 and 52 (clip x 0.36 and 0.64) lie between the two
  // spans, columns 38 and 57 (0.20 and 0.80) outside both. The first quad,
  // unscaled at -0.5, leaves column 11 (-0.64) clear.
  const auto clipX = [](int col) { return (float(col) + 0.5f) * 2.f / kSize - 1.f; };
  const auto inner = r.img.at(43, kSize / 2);
  const auto outer = r.img.at(52, kSize / 2);
  const auto pastInner = r.img.at(38, kSize / 2);
  const auto pastOuter = r.img.at(57, kSize / 2);
  const auto pastLeft = r.img.at(11, kSize / 2);
  INFO("x " << clipX(43) << ' ' << scene::rgba_string(inner) << ", x " << clipX(52)
            << ' ' << scene::rgba_string(outer) << ", x " << clipX(38) << ' '
            << scene::rgba_string(pastInner) << ", x " << clipX(57) << ' '
            << scene::rgba_string(pastOuter) << ", x " << clipX(11) << ' '
            << scene::rgba_string(pastLeft));
  if(matrices)
  {
    CHECK(inner[1] > 200);
    CHECK(outer[1] > 200);
  }
  else
  {
    CHECK(inner[1] < 50);
    CHECK(outer[1] < 50);
  }
  CHECK(pastInner[1] < 50);
  CHECK(pastOuter[1] < 50);
  CHECK(pastLeft[0] < 50);
}

// One CPU buffer read with two packings: group A takes it as tight vec3
// translations, widened to vec4 slots on upload; group B takes the same bytes
// as vec4 colors. Each needs its own upload: sharing one handed B the widened
// bytes, so its second instance read (1, 0.5, 1, 0) instead of (0.5, 1, 0, 1).
TEST_CASE(
    "a CPU instance stream read with two packings keeps an upload for each",
    "[gfx][scene][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_cpu_shared.vert", kTranslationVert);
  const QString fs = writeText(dir, "scenepp_cpu_shared.frag", kInstanceFrag);

  using TF = ossia::instance_component::transform_format;
  // As vec3 translations: (-0.5, 0, 0) and (1, 0.5, 1).
  // As vec4 colors: (-0.5, 0, 0, 1) and (0.5, 1, 0, 1).
  const auto shared = cpuBuffer(
      {-0.5f, 0, 0, 1, 0.5f, 1, 0, 1}, ossia::buffer_data::usage::storage_buffer);

  auto a = std::make_shared<ossia::instance_component>();
  a->prototype = quad(-0.1f, 0.1f, 0xF1A00C2u);
  a->instance_count = 2;
  a->transform_type = TF::translation;
  a->instance_transforms = shared;
  a->instance_colors = cpuBuffer(
      {0, 0, 1, 1, 0, 0, 1, 1}, ossia::buffer_data::usage::storage_buffer);
  a->dirty_index = 1;

  auto b = std::make_shared<ossia::instance_component>();
  b->prototype = quad(-0.1f, 0.1f, 0xF1A00C3u);
  b->instance_count = 2;
  b->transform_type = TF::translation;
  b->instance_transforms
      = cpuBuffer({0, 0.5f, 0, 0.5f, 0, 0}, ossia::buffer_data::usage::storage_buffer);
  b->instance_colors = shared;
  b->dirty_index = 1;

  auto st = stateWith(
      {nodeWith(ossia::instance_component_ptr{a}, 0xC2),
       nodeWith(ossia::instance_component_ptr{b}, 0xC3)});

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, st, vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  // A's first instance, at x = -0.5, in A's own blue.
  const auto left = r.img.at(kSize / 4, kSize / 2);
  // B's second instance, at x = +0.5, in the second vec4 of the shared bytes.
  const auto right = r.img.at(3 * kSize / 4, kSize / 2);
  INFO("left " << scene::rgba_string(left) << " right " << scene::rgba_string(right));
  CHECK(left[2] > 200);
  CHECK(left[0] < 50);
  CHECK(right[1] > 200);
  CHECK(std::abs(int(right[0]) - 128) <= 8);
  CHECK(right[2] < 50);
}

// --- What the preprocessor published, read through a pass-through spy -------
namespace
{
constexpr std::string_view kInjectBufferName = "spy_inject";
constexpr std::string_view kInjectTextureName = "spy_inject_tex";

struct Published
{
  bool captured = false;
  const void* meshes = nullptr;
  std::vector<uint32_t> filterKeys; // (tag_hash, material_index) per cmd
  int blendFirst = -1;
  int blendCount = -1;
  void* injectBuffer = nullptr;
  int64_t injectBufferSize = -1;
  void* injectTexture = nullptr;
};

// Records the geometry the preprocessor published each frame, then forwards
// it unchanged, so the raster downstream keeps the chain rendered.
struct GeometrySpyNode final : score::gfx::ProcessNode
{
  mutable Published last;

  GeometrySpyNode()
  {
    input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct GeometrySpyRenderer final : score::gfx::NodeRenderer
{
  const GeometrySpyNode& self;
  ossia::geometry_spec m_outputSpec;

  explicit GeometrySpyRenderer(const GeometrySpyNode& n)
      : NodeRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override { }

  void update(
      score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*) override
  {
    m_outputSpec = this->geometry;
    if(!m_outputSpec.meshes || m_outputSpec.meshes->meshes.empty())
      return;
    const auto& g = m_outputSpec.meshes->meshes[0];
    Published p;
    p.captured = true;
    p.meshes = m_outputSpec.meshes.get();
    if(const auto* a = g.find_auxiliary("draw_filter_keys");
       a && a->buffer >= 0 && a->buffer < (int)g.buffers.size())
      if(const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(
             &g.buffers[a->buffer].data);
         cpu && cpu->raw_data)
      {
        const auto* keys = static_cast<const uint32_t*>(cpu->raw_data.get());
        p.filterKeys.assign(keys, keys + a->byte_size / sizeof(uint32_t));
      }
    // An IndirectCmd is five uint32.
    if(const auto* a = g.find_auxiliary("_blend_draw_cmds"))
    {
      p.blendFirst = int(a->byte_offset / 20);
      p.blendCount = int(a->byte_size / 20);
    }
    if(const auto* a = g.find_auxiliary(kInjectBufferName);
       a && a->buffer >= 0 && a->buffer < (int)g.buffers.size())
      if(const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
             &g.buffers[a->buffer].data))
      {
        p.injectBuffer = gpu->handle;
        p.injectBufferSize = a->byte_size;
      }
    if(const auto* t = g.find_auxiliary_texture(kInjectTextureName))
      p.injectTexture = t->native_handle;
    self.last = std::move(p);
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    if(!m_outputSpec.meshes || !edge.sink || !edge.sink->node)
      return;
    auto rn = edge.sink->node->renderedNodes.find(&renderer);
    if(rn == edge.sink->node->renderedNodes.end())
      return;
    auto& in = edge.sink->node->input;
    auto it = std::find(in.begin(), in.end(), edge.sink);
    if(it != in.end())
      rn->second->process(int(it - in.begin()), m_outputSpec, edge.source);
  }
  void
  runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList&) override { m_outputSpec = {}; }
};

score::gfx::NodeRenderer*
GeometrySpyNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GeometrySpyRenderer{*this};
}

// A scene with one quad that injects a buffer and a texture, as InjectBuffer
// and InjectTexture do. Each phase creates new ones, as an upstream node that
// regrows its buffer does, behind the same mesh. The earlier ones are kept
// alive until release: a stale reference reads a live resource, and the test
// fails on the handle rather than on a freed one.
struct InjectSceneNode final : score::gfx::ProcessNode
{
  std::atomic<int> requestedPhase{1};
  mutable std::atomic<int> appliedPhase{0};
  mutable void* currentBuffer = nullptr;
  mutable void* currentTexture = nullptr;

  InjectSceneNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct InjectSceneRenderer final : scene::SourceRenderer
{
  const InjectSceneNode& self;
  ossia::mesh_component_ptr m_mesh = quad(-1, 1, 0xF1A0091u);
  std::vector<QRhiBuffer*> m_buffers;
  std::vector<QRhiTexture*> m_textures;

  explicit InjectSceneRenderer(const InjectSceneNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch&, score::gfx::Edge*) override
  {
    const int want = self.requestedPhase.load();
    if(want == self.appliedPhase.load())
      return;
    auto& rhi = *r.state.rhi;
    const int64_t size = 64 * want;
    auto* buf = rhi.newBuffer(
        QRhiBuffer::Static,
        score::gfx::compatibleBufferUsage(rhi, QRhiBuffer::StorageBuffer), size);
    if(!buf->create())
      qFatal("inject buffer: create() failed");
    auto* tex = rhi.newTexture(QRhiTexture::RGBA8, QSize(4, 4));
    if(!tex->create())
      qFatal("inject texture: create() failed");
    m_buffers.push_back(buf);
    m_textures.push_back(tex);

    auto st = stateWith({nodeWith(ossia::mesh_component_ptr{m_mesh}, 91)});
    st->inject_buffers.push_back({std::string(kInjectBufferName), buf, size});
    st->inject_textures.push_back({std::string(kInjectTextureName), tex});
    st->version = want;
    st->dirty_index = want;
    m_scene.state = std::move(st);
    self.currentBuffer = buf;
    self.currentTexture = tex;
    self.appliedPhase.store(want);
  }

  void release(score::gfx::RenderList& r) override
  {
    for(auto* b : m_buffers)
      delete b;
    for(auto* t : m_textures)
      delete t;
    m_buffers.clear();
    m_textures.clear();
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
InjectSceneNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new InjectSceneRenderer{*this};
}

// scene node -> ScenePreprocessor -> spy -> raster -> sink.
bool spyChain(
    GfxPipeline& p, std::unique_ptr<score::gfx::ProcessNode> source,
    GeometrySpyNode*& spy, const QString& vs, const QString& fs)
{
  const int src = p.addNode(std::move(source));
  const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
  auto spyNode = std::make_unique<GeometrySpyNode>();
  spy = spyNode.get();
  const int sp = p.addNode(std::move(spyNode));
  const int raster = p.addRaster(vs, fs);
  if(src < 0 || flat < 0 || sp < 0 || raster < 0)
    return false;
  p.wire(p.nodeSceneOut(src, 0), p.nodeSceneIn(flat, 0));
  p.wire(p.nodeGeometryOut(flat, 0), p.nodeGeometryIn(sp, 0));
  p.wire(p.nodeGeometryOut(sp, 0), p.geometryIn(raster, 0));
  const int sink = p.addSink({kSize, kSize});
  p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
  return true;
}

std::shared_ptr<ossia::material_component> taggedMaterial(const char* tag, uint64_t id)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  m->tag = tag;
  return m;
}
}

TEST_CASE(
    "an injected buffer or texture replaced behind an unchanged mesh is published",
    "[gfx][scene][inject]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_solid.frag", kSolidFrag);

  bool skipped = false;
  std::string err;
  Published first, second;
  void *buf1 = nullptr, *tex1 = nullptr, *buf2 = nullptr, *tex2 = nullptr;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<InjectSceneNode>();
    auto* producer = node.get();
    GeometrySpyNode* spy = nullptr;
    if(!spyChain(p, std::move(node), spy, vs, fs))
    {
      err = "chain build failed: " + p.error();
      return;
    }
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    first = spy->last;
    buf1 = producer->currentBuffer;
    tex1 = producer->currentTexture;

    producer->requestedPhase.store(2);
    p.render(4);
    second = spy->last;
    buf2 = producer->currentBuffer;
    tex2 = producer->currentTexture;
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  REQUIRE(first.captured);
  REQUIRE(second.captured);
  REQUIRE(buf1 != buf2);
  REQUIRE(tex1 != tex2);

  CHECK(first.injectBuffer == buf1);
  CHECK(first.injectBufferSize == 64);
  CHECK(first.injectTexture == tex1);
  // The rebuild republishes the geometry with the new handles.
  CHECK(second.meshes != first.meshes);
  CHECK(second.injectBuffer == buf2);
  CHECK(second.injectBufferSize == 128);
  CHECK(second.injectTexture == tex2);
}

TEST_CASE(
    "a material change that keeps the draw order republishes the blend range "
    "and the filter keys, and a colour change keeps the geometry",
    "[gfx][scene][material][filter]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp.vert", kVert);
  const QString fs = writeText(dir, "scenepp_solid.frag", kSolidFrag);

  // Two quads, the right one drawn last, so that making it blended keeps the
  // order. The materials are changed in place: same pointers, same slots.
  auto matA = taggedMaterial("tag_a", 0xF1A00A1u);
  auto matB = taggedMaterial("tag_b", 0xF1A00A2u);
  auto left = std::make_shared<ossia::mesh_component>(*quad(-1, 0, 0xF1A00A3u));
  auto right = std::make_shared<ossia::mesh_component>(*quad(0, 1, 0xF1A00A4u));
  left->primitives[0].material = matA;
  right->primitives[0].material = matB;
  const auto makeState = [&](int64_t version) {
    auto st = stateWith({nodeWith(ossia::mesh_component_ptr{left}, 0xA3),
                         nodeWith(ossia::mesh_component_ptr{right}, 0xA4)});
    st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
        std::vector<ossia::material_component_ptr>{matA, matB});
    st->version = version;
    st->dirty_index = version;
    return st;
  };
  const auto tagHash = [](const char* t) { return (uint32_t)ossia::hash_string(t); };

  bool skipped = false;
  std::string err;
  Published opaque, blended, recoloured;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto node = std::make_unique<StaticSceneNode>(makeState(1));
    auto* scene = node.get();
    GeometrySpyNode* spy = nullptr;
    if(!spyChain(p, std::move(node), spy, vs, fs))
    {
      err = "chain build failed: " + p.error();
      return;
    }
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    opaque = spy->last;

    matB->alpha = ossia::alpha_mode::blend;
    matB->tag = "tag_c";
    scene->state = makeState(2);
    p.render(4);
    blended = spy->last;

    matA->base_color_factor[1] = 0.f;
    scene->state = makeState(3);
    p.render(4);
    recoloured = spy->last;
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  REQUIRE(opaque.captured);
  REQUIRE(blended.captured);
  REQUIRE(recoloured.captured);

  REQUIRE(opaque.filterKeys.size() == 4);
  CHECK(opaque.filterKeys[0] == tagHash("tag_a"));
  CHECK(opaque.filterKeys[2] == tagHash("tag_b"));
  CHECK(opaque.blendCount == -1);

  // The right quad's cmd, 1, is now the blended run, under its new tag, with
  // the same material slot.
  REQUIRE(blended.filterKeys.size() == 4);
  CHECK(blended.filterKeys[0] == tagHash("tag_a"));
  CHECK(blended.filterKeys[2] == tagHash("tag_c"));
  CHECK(blended.filterKeys[3] == opaque.filterKeys[3]);
  CHECK(blended.blendFirst == 1);
  CHECK(blended.blendCount == 1);

  // A colour is in the material arena only: the published geometry stays.
  CHECK(recoloured.meshes == blended.meshes);
  CHECK(recoloured.filterKeys == blended.filterKeys);
  CHECK(recoloured.blendFirst == 1);
  CHECK(recoloured.blendCount == 1);
}

// A draw the mesh arena has no room for gets no row, and the rows of the
// draws after it move up by one. The frames that follow rebuilt the rows from
// the scene, where that draw still is, and uploaded them over the ones in
// place: every draw after it got the row of its predecessor.
//
// The first mesh has more indices than the arena holds; the second is a
// full-view quad with a green material, the first one's is red.
TEST_CASE(
    "a draw the mesh arena refused does not shift the rows of the draws after it",
    "[gfx][scene][per-draws]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_refused.vert", kVert);
  const QString fs = writeText(dir, "scenepp_refused.frag", kMaterialFrag);

  const auto solid = [](float r, float g, float b, uint64_t id) {
    auto m = std::make_shared<ossia::material_component>();
    m->stable_id = id;
    m->unlit = true;
    m->base_color_factor[0] = r;
    m->base_color_factor[1] = g;
    m->base_color_factor[2] = b;
    m->base_color_factor[3] = 1.f;
    return m;
  };
  const auto red = solid(1.f, 0.f, 0.f, 0xF1A0A01u);
  const auto green = solid(0.f, 1.f, 0.f, 0xF1A0A02u);

  // One index more than the arena's index stream holds.
  const uint32_t tooMany
      = score::gfx::GpuResourceRegistry::kMeshCapBytes
            [(std::size_t)score::gfx::GpuResourceRegistry::MeshStream::Indices]
        / sizeof(uint32_t)
        + 1;
  auto refused = std::make_shared<ossia::mesh_component>(*quad(-1, 1, 0xF1A0A11u));
  {
    auto owned = std::make_shared<std::vector<uint32_t>>(tooMany, 0u);
    auto res = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(owned, owned->data());
    bd.byte_size = int64_t(owned->size() * sizeof(uint32_t));
    bd.usage_hint = ossia::buffer_data::usage::index_buffer;
    res->resource = bd;
    res->dirty_index = 1;
    res->content_hash = 0xF1A0A12u;
    auto& prim = refused->primitives[0];
    prim.index_buffer = res;
    prim.index_type = ossia::index_format::uint32;
    prim.index_count = tooMany;
    prim.material = red;
  }
  auto kept = std::make_shared<ossia::mesh_component>(*quad(-1, 1, 0xF1A0A21u));
  kept->primitives[0].material = green;

  auto root = std::make_shared<ossia::scene_node>();
  root->id.value = 0xF1A0A30u;
  {
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(nodeWith(ossia::mesh_component_ptr(refused), 0xF1A0A31u));
    children->push_back(nodeWith(ossia::mesh_component_ptr(kept), 0xF1A0A32u));
    root->children = std::move(children);
  }
  auto st = stateWith({root});
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{red, green});

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto source = std::make_unique<StaticSceneNode>(st);
    auto* scene = source.get();
    const int hn = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(1);
    r.img = p.readback(sink);
    // The same scene published again: its meshes are the same, the rows of
    // its draws are brought up to date without emitting the draws again.
    auto again = std::make_shared<ossia::scene_state>(*st);
    again->version = 2;
    again->dirty_index = 2;
    scene->state = again;
    p.render(4);
    r.after = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  REQUIRE(r.after.valid());
  const auto first = r.img.center();
  const auto later = r.after.center();
  INFO(
      "first frame " << scene::rgba_string(first) << ", four frames later "
                     << scene::rgba_string(later));
  // The quad that was kept is drawn with its own material, in the frame that
  // emits it and in the ones after.
  CHECK(first[0] < 20);
  CHECK(first[1] > 235);
  CHECK(later[0] < 20);
  CHECK(later[1] > 235);
}

// A primitive without a stable id is known by its address, and the Scene
// Preprocessor holds its component for as long as a slab of the mesh arena
// answers to that address. Releasing the preprocessor (its cable is removed;
// the arena, which belongs to the output, stays) let go of the components and
// left their slabs: the next mesh to come to be at that address, with the
// cable back, was drawn with the vertices of the one before.
//
// The component is held with its slab: it is let go of when the slab is, a
// few frames after nothing draws it.
//
// The two components are built in the same storage, one after the other: a
// quad on the left half, then one on the right half.
TEST_CASE(
    "a released Scene Preprocessor leaves no slab to the address of a mesh it let go of",
    "[gfx][scene][stable-id]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_address.vert", kVert);
  const QString fs = writeText(dir, "scenepp_address.frag", kSolidFrag);

  struct Storage
  {
    alignas(ossia::mesh_component) unsigned char bytes[sizeof(ossia::mesh_component)];
  };
  auto storage = std::make_unique<Storage>();
  const auto quadAt = [&](float x0, float x1) {
    // No stable id: the draw is known by the address of the primitive, which
    // is inside the component.
    auto* m = new(storage->bytes) ossia::mesh_component(*quad(x0, x1, 0));
    return std::shared_ptr<ossia::mesh_component>(
        m, [](ossia::mesh_component* p) { p->~mesh_component(); });
  };

  Result r;
  bool heldWithItsSlab = false;
  bool letGo = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    std::weak_ptr<ossia::mesh_component> first;
    std::shared_ptr<ossia::scene_state> st;
    {
      auto mesh = quadAt(-1, 0);
      first = mesh;
      st = stateWith({nodeWith(ossia::mesh_component_ptr(std::move(mesh)), 0xF1A0B01u)});
    }
    auto source = std::make_unique<StaticSceneNode>(st);
    auto* scene = source.get();
    const int hn = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    r.img = p.readback(sink);

    // The cable goes, and the preprocessor's renderer with it, then the
    // scene: nothing of the graph holds the first mesh.
    p.removeEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    scene->state = stateWith({});
    st.reset();
    heldWithItsSlab = !first.expired();

    // The cable is back. While the first mesh is held, nothing can be built
    // where it is: the frames of an empty scene let its slab go, and it with
    // the slab.
    p.addEdgeIncremental(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    for(int i = 0; i < 16 && !first.expired(); i++)
      p.render(1);
    letGo = first.expired();
    if(!letGo)
      return;

    scene->state = stateWith(
        {nodeWith(ossia::mesh_component_ptr(quadAt(0, 1)), 0xF1A0B02u)});
    p.render(3);
    r.after = p.readback(sink);
    scene->state = stateWith({});
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  {
    const auto left = r.img.at(kSize / 4, kSize / 2);
    const auto right = r.img.at(3 * kSize / 4, kSize / 2);
    INFO(
        "first mesh: left " << scene::rgba_string(left) << " right "
                            << scene::rgba_string(right));
    CHECK(left[0] > 240);
    CHECK(right[0] < 20);
  }
  // The mesh is let go of, at the latest when its slab is.
  CAPTURE(heldWithItsSlab);
  REQUIRE(letGo);
  REQUIRE(r.after.valid());
  {
    const auto left = r.after.at(r.after.width / 4, r.after.height / 2);
    const auto right = r.after.at(3 * r.after.width / 4, r.after.height / 2);
    INFO(
        "second mesh, at the address of the first: left "
        << scene::rgba_string(left) << " right " << scene::rgba_string(right));
    CHECK(left[0] < 20);
    CHECK(right[0] > 240);
  }
}

// Blender, gltfpack and most game assets keep the ambient occlusion in the red
// of the metallic-roughness image. When both refs named the same source, the
// material got no occlusion texture at all, and the shaders took it as 1.
constexpr const char* kPackedOcclusionFrag = "/*{" SCENE_RASTER_HEADER R"(
  "AUXILIARY": [ { "NAME": "materialArray1", "TYPE": "image", "ARRAY": true } ],
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "vertex+fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "scene_materials", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model", "TYPE": "mat4" }, { "NAME": "normal", "TYPE": "mat4" },
        { "NAME": "material_index", "TYPE": "uint" }, { "NAME": "tag_hash", "TYPE": "uint" },
        { "NAME": "transform_slot", "TYPE": "uint" }, { "NAME": "skeleton_offset", "TYPE": "uint" } ] },
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor", "TYPE": "vec4" }, { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength", "TYPE": "vec4" }, { "NAME": "textureRefs", "TYPE": "uvec4" },
        { "NAME": "feature_mask", "TYPE": "uint" }, { "NAME": "hit_group_id", "TYPE": "uint" },
        { "NAME": "occlusion_textureRef", "TYPE": "uint" }, { "NAME": "alpha_cutoff", "TYPE": "float" } ] }
  ]
}*/
void main()
{
  uint mi = per_draws.data[v_drawID].material_index;
  uint occ = scene_materials.entries[mi].occlusion_textureRef;
  uint mr = scene_materials.entries[mi].textureRefs.y;
  isf_FragColor = vec4(
      occ == mr && occ != 0xFFFFFFFFu ? 1.0 : 0.0,
      texture(materialArray1, vec3(0.5, 0.5, float(occ & 0x007FFFFFu))).r,
      float((occ >> 23) & 0x7Fu) / 255.0, 1.0);
}
)";

TEST_CASE(
    "an occlusion packed with the metalness and roughness is a texture of the material",
    "[gfx][scene][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "scenepp_orm.vert", kVert);
  const QString fs = writeText(dir, "scenepp_orm.frag", kPackedOcclusionFrag);

  QImage orm(64, 64, QImage::Format_RGBA8888);
  orm.fill(QColor(100, 200, 50));
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = 0xF1A0C01u;
  m->metallic_roughness_texture.source = scene::png_source(orm);
  m->occlusion_texture = m->metallic_roughness_texture;

  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int raster = sceneChain(p, texturedQuad(m, 0xF1A0C02u, 1), vs, fs);
    if(raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(5);
    r.img = p.readback(sink);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  const auto c = r.img.center();
  INFO("center " << scene::rgba_string(c));
  CHECK(c[0] > 240);
  CHECK(std::abs(int(c[1]) - 100) < 4);
  CHECK(c[2] == 1); // The first one is the sRGB default
}
