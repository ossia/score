// A Scene Preprocessor fed by several producers (an asset, a camera, ...)
// flattens each input when that input changed, not all of them whenever one
// did. Driven through the real node into a RAW_RASTER_PIPELINE consumer:
//  - Moving the camera walks the camera's scene only, and leaves the
//    published geometry alone: its consumers see the new camera in the
//    `camera` buffer, not a new mesh list.
//  - Moving an asset (the transform its producer wraps its scene in) writes
//    the matrices of its draws and instance groups in place: no rebuild of
//    the draw batch, no new mesh list, no vertex data read again.
//  - The picture follows a camera change, a geometry change in one of several
//    inputs (a new state, or the same state changed in place with a new
//    version), and an input whose edge is removed.
//
// The probe draws the scene's quads where they are in clip space and colours
// them with the active camera's position: R,G,B = (x,y,z + 4) / 8.

#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <string>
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

constexpr const char* kInstanceVert = R"(void main()
{
  isf_vertShaderInit();
  v_drawID = draw_id;
  gl_Position = clipSpaceCorrMatrix * vec4(position.xy + inst_translation.xy, 0.5, 1.0);
  isf_vertShaderFinish();
}
)";

#define CAMERA_PROBE_TAIL                                                           \
  R"(
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "uint", "NAME": "v_drawID" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": [
    { "NAME": "camera", "TYPE": "uniform",
      "LAYOUT": [
        { "NAME": "view",           "TYPE": "mat4" },
        { "NAME": "projection",     "TYPE": "mat4" },
        { "NAME": "viewProjection", "TYPE": "mat4" },
        { "NAME": "cameraPosition", "TYPE": "vec4" },
        { "NAME": "renderSize",     "TYPE": "vec4" },
        { "NAME": "params",         "TYPE": "vec4" }
      ]
    }
  ]
}*/
void main()
{
  isf_FragColor = vec4((camera.cameraPosition.xyz + 4.0) / 8.0, 1.0);
}
)"

// Left half of imgA, right half of imgB.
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

constexpr const char* kFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },)" CAMERA_PROBE_TAIL;

constexpr const char* kInstanceFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "inst_translation", "SEMANTIC": "translation", "REQUIRED": false },)" CAMERA_PROBE_TAIL;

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

// Axis-aligned quad in clip space, x in [x0, x1], full height.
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

ossia::scene_node_ptr nodeWith(std::vector<ossia::scene_payload> payloads, uint64_t id)
{
  auto n = std::make_shared<ossia::scene_node>();
  n->id.value = id;
  n->children
      = std::make_shared<std::vector<ossia::scene_payload>>(std::move(payloads));
  return n;
}

std::shared_ptr<const std::vector<ossia::scene_node_ptr>>
rootsOf(std::vector<ossia::scene_node_ptr> roots)
{
  return std::make_shared<std::vector<ossia::scene_node_ptr>>(std::move(roots));
}

std::shared_ptr<ossia::scene_state> stateWith(std::vector<ossia::scene_node_ptr> roots)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = rootsOf(std::move(roots));
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

std::shared_ptr<ossia::scene_state> quadState(float x0, float x1, uint64_t id)
{
  return stateWith({nodeWith({quad(x0, x1, id)}, id)});
}

// Two narrow quads centred on x = -0.5 and x = +0.5, as one instance group.
std::shared_ptr<ossia::scene_state> instancedState(uint64_t id)
{
  auto inst = std::make_shared<ossia::instance_component>();
  inst->prototype = quad(-0.2f, 0.2f, id);
  inst->instance_count = 2;
  inst->transform_type = ossia::instance_component::transform_format::translation;
  inst->instance_transforms = cpuBuffer(
      {-0.5f, 0, 0, 0.5f, 0, 0}, ossia::buffer_data::usage::storage_buffer);
  inst->dirty_index = 1;
  return stateWith({nodeWith({ossia::instance_component_ptr{inst}}, id)});
}

struct Eye
{
  float x, y, z;
};
constexpr Eye kEyeA{-2.f, 0.f, 2.f};
constexpr Eye kEyeB{2.f, 2.f, -2.f};
// flattenScene's eye for a scene without a camera.
constexpr Eye kDefaultEye{0.f, 1.f, 3.f};
constexpr uint64_t kCameraNode = 0xCA0001u;

std::shared_ptr<const std::vector<ossia::scene_node_ptr>>
cameraRoots(Eye eye, ossia::camera_component_ptr cam)
{
  ossia::scene_transform t;
  t.translation[0] = eye.x;
  t.translation[1] = eye.y;
  t.translation[2] = eye.z;
  return rootsOf({nodeWith({t, std::move(cam)}, kCameraNode)});
}

// What a camera producer publishes: one node with its transform and camera,
// named as the active camera.
std::shared_ptr<ossia::scene_state> cameraState(Eye eye)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = cameraRoots(eye, std::make_shared<ossia::camera_component>());
  st->active_camera_id.value = kCameraNode;
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

// `inPlace`: as Threedim::Camera does, the producer keeps its state and bumps
// the version. Otherwise it publishes a new state.
void moveCamera(StaticSceneNode& node, Eye eye, bool inPlace)
{
  if(!inPlace)
  {
    node.state = cameraState(eye);
    return;
  }
  auto cam = ossia::get<ossia::camera_component_ptr>(
      (*node.state->roots->front()->children)[1]);
  node.state->roots = cameraRoots(eye, std::move(cam));
  node.state->version++;
}

bool shows(std::array<uint8_t, 4> px, Eye eye)
{
  const auto byte = [](float v) { return 255.f * (v + 4.f) / 8.f; };
  return std::abs(float(px[0]) - byte(eye.x)) < 3.f
         && std::abs(float(px[1]) - byte(eye.y)) < 3.f
         && std::abs(float(px[2]) - byte(eye.z)) < 3.f;
}

bool empty(std::array<uint8_t, 4> px)
{
  return px[0] < 8 && px[1] < 8 && px[2] < 8;
}

// The pixel at clip-space x (-1 .. 1), mid height.
std::array<uint8_t, 4> at(const ReadbackImage& img, float x)
{
  return img.at(int((x + 1.f) * 0.5f * float(kSize)), kSize / 2);
}

using mesh_list_ptr = std::shared_ptr<const ossia::mesh_list>;

// The mesh list the raster `idx` was last handed by the preprocessor.
mesh_list_ptr publishedTo(GfxPipeline& p, int idx)
{
  for(auto& [rl, r] : p.isf(idx)->renderedNodes)
    if(const auto* spec = r->findGeometryByPort(0))
      return spec->meshes;
  return {};
}

struct Shot
{
  ReadbackImage img;
  mesh_list_ptr meshes;
  uint64_t walked{};
};

struct Run
{
  bool skipped = false;
  std::string err;
  std::map<std::string, Shot> shots;

  const Shot& operator[](const std::string& name) const
  {
    const auto it = shots.find(name);
    REQUIRE(it != shots.end());
    return it->second;
  }
};
}

TEST_CASE(
    "moving the camera next to an instanced scene leaves the published "
    "geometry alone",
    "[gfx][scene][camera][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool inPlace = GENERATE(true, false);
  CAPTURE(backend_name(api), inPlace);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "inputs_inst.vert", kInstanceVert);
  const QString fs = writeText(dir, "inputs_inst.frag", kInstanceFrag);
  const QString combine = writeText(dir, "inputs_side.fs", kSideBySide);

  // One preprocessor, two consumers: the left half of the picture is the
  // first one's, the right half the second's.
  Run r;
  mesh_list_ptr second, secondAfter;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto camNode = std::make_unique<StaticSceneNode>(cameraState(kEyeA));
    auto* cam = camNode.get();
    const int geo = p.addNode(std::make_unique<StaticSceneNode>(instancedState(0x1A01)));
    const int c = p.addNode(std::move(camNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int ra = p.addRaster(vs, fs);
    const int rb = p.addRaster(vs, fs);
    const int side = p.addIsf(combine);
    if(geo < 0 || c < 0 || flat < 0 || ra < 0 || rb < 0 || side < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(c, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(ra, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(rb, 0));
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
    p.render(4);
    r.shots["before"] = {p.readback(sink), publishedTo(p, ra), 0};
    second = publishedTo(p, rb);

    moveCamera(*cam, kEyeB, inPlace);
    p.render(3);
    r.shots["after"] = {p.readback(sink), publishedTo(p, ra), 0};
    secondAfter = publishedTo(p, rb);
  });
  if(r.skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(r.err.empty());

  const auto& before = r["before"];
  const auto& after = r["after"];
  REQUIRE(before.img.valid());
  REQUIRE(after.img.valid());
  REQUIRE(before.meshes);
  CHECK(before.meshes == second);

  // Both instances drawn, through the first camera then the second.
  CHECK(shows(at(before.img, -0.5f), kEyeA));
  CHECK(shows(at(before.img, 0.5f), kEyeA));
  CHECK(empty(at(before.img, 0.f)));
  CHECK(shows(at(after.img, -0.5f), kEyeB));
  CHECK(shows(at(after.img, 0.5f), kEyeB));
  CHECK(empty(at(after.img, 0.f)));

  // The consumers were not handed a new mesh list for it: one would have
  // them rebuild their pipelines and bindings every time the camera moves.
  CHECK(after.meshes == before.meshes);
  CHECK(secondAfter == before.meshes);
}

TEST_CASE(
    "a Scene Preprocessor walks the input that changed, not the others",
    "[gfx][scene][camera]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool inPlace = GENERATE(true, false);
  CAPTURE(backend_name(api), inPlace);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "inputs_walk.vert", kVert);
  const QString fs = writeText(dir, "inputs_walk.frag", kFrag);

  // A large asset on the left half: a root over kPlacements placement nodes.
  constexpr int kPlacements = 200;
  // `ids`: a primitive's stable_id names its content, so other geometry
  // takes other ids.
  const auto largeState = [&](float x1, uint64_t ids) {
    std::vector<ossia::scene_payload> children;
    for(int i = 0; i < kPlacements; ++i)
      children.push_back(nodeWith({quad(-1.f, x1, ids + uint64_t(i))}, 0x2B00u + i));
    return stateWith({nodeWith(std::move(children), 0x2C00u)});
  };

  Run r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto largeNode = std::make_unique<StaticSceneNode>(largeState(0.f, 0x2A0000u));
    auto smallNode = std::make_unique<StaticSceneNode>(quadState(0.f, 1.f, 0x2D00u));
    auto camNode = std::make_unique<StaticSceneNode>(cameraState(kEyeA));
    auto* large = largeNode.get();
    auto* small = smallNode.get();
    auto* cam = camNode.get();
    const int hl = p.addNode(std::move(largeNode));
    const int hs = p.addNode(std::move(smallNode));
    const int hc = p.addNode(std::move(camNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hl < 0 || hs < 0 || hc < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hl, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(hs, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(hc, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      r.shots[name]
          = {p.readback(sink), publishedTo(p, raster),
             score::gfx::flattenedSceneNodeCount()};
    };
    shot("start");

    moveCamera(*cam, kEyeB, inPlace);
    shot("camera moved");

    // The small input now covers the right quarter only.
    small->state = quadState(0.5f, 1.f, 0x2D01u);
    shot("small changed");

    // The large one, the left quarter.
    if(inPlace)
    {
      large->state->roots = largeState(-0.5f, 0x2E0000u)->roots;
      large->state->version++;
    }
    else
    {
      large->state = largeState(-0.5f, 0x2E0000u);
    }
    shot("large changed");

    moveCamera(*cam, kEyeA, inPlace);
    shot("camera moved back");
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  for(const auto& [name, s] : r.shots)
    REQUIRE(s.img.valid());

  // The camera's scene is one node, the small input's one, the large one's a
  // root and its placements: each change walks its own input, once.
  CHECK(r["camera moved"].walked - r["start"].walked == 1);
  CHECK(r["small changed"].walked - r["camera moved"].walked == 1);
  CHECK(r["large changed"].walked - r["small changed"].walked == kPlacements + 1);
  CHECK(r["camera moved back"].walked - r["large changed"].walked == 1);

  // No instance group here: the mesh list was already kept on a camera move.
  CHECK(r["camera moved"].meshes == r["start"].meshes);
  CHECK(r["camera moved back"].meshes == r["large changed"].meshes);

  CHECK(shows(at(r["start"].img, -0.5f), kEyeA));
  CHECK(shows(at(r["start"].img, 0.5f), kEyeA));

  CHECK(shows(at(r["camera moved"].img, -0.5f), kEyeB));
  CHECK(shows(at(r["camera moved"].img, 0.5f), kEyeB));

  CHECK(shows(at(r["small changed"].img, -0.5f), kEyeB));
  CHECK(empty(at(r["small changed"].img, 0.25f)));
  CHECK(shows(at(r["small changed"].img, 0.75f), kEyeB));

  CHECK(shows(at(r["large changed"].img, -0.75f), kEyeB));
  CHECK(empty(at(r["large changed"].img, -0.25f)));
  CHECK(shows(at(r["large changed"].img, 0.75f), kEyeB));

  CHECK(shows(at(r["camera moved back"].img, -0.75f), kEyeA));
  CHECK(empty(at(r["camera moved back"].img, -0.25f)));
  CHECK(empty(at(r["camera moved back"].img, 0.25f)));
  CHECK(shows(at(r["camera moved back"].img, 0.75f), kEyeA));
}

TEST_CASE(
    "removing an input of a Scene Preprocessor removes what it drew, and "
    "nothing else",
    "[gfx][scene][camera]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "inputs_remove.vert", kVert);
  const QString fs = writeText(dir, "inputs_remove.frag", kFrag);

  Run r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto camNode = std::make_unique<StaticSceneNode>(cameraState(kEyeA));
    auto* cam = camNode.get();
    const int hl = p.addNode(std::make_unique<StaticSceneNode>(quadState(-1.f, 0.f, 0x3A00u)));
    const int hr = p.addNode(std::make_unique<StaticSceneNode>(quadState(0.f, 1.f, 0x3A01u)));
    const int hc = p.addNode(std::move(camNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hl < 0 || hr < 0 || hc < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hl, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(hr, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(hc, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      r.shots[name] = {p.readback(sink), publishedTo(p, raster), 0};
    };
    shot("start");

    p.removeEdgeIncremental(p.nodeSceneOut(hr, 0), p.nodeSceneIn(flat, 0));
    shot("right removed");

    // What is left still follows its camera.
    moveCamera(*cam, kEyeB, true);
    shot("camera moved");

    p.removeEdgeIncremental(p.nodeSceneOut(hc, 0), p.nodeSceneIn(flat, 0));
    shot("camera removed");
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  for(const auto& [name, s] : r.shots)
    REQUIRE(s.img.valid());

  CHECK(shows(at(r["start"].img, -0.5f), kEyeA));
  CHECK(shows(at(r["start"].img, 0.5f), kEyeA));

  CHECK(shows(at(r["right removed"].img, -0.5f), kEyeA));
  CHECK(empty(at(r["right removed"].img, 0.5f)));

  CHECK(shows(at(r["camera moved"].img, -0.5f), kEyeB));
  CHECK(empty(at(r["camera moved"].img, 0.5f)));

  CHECK(shows(at(r["camera removed"].img, -0.5f), kDefaultEye));
  CHECK(empty(at(r["camera removed"].img, 0.5f)));
}

namespace
{
constexpr const char* kPlacedVert = R"(void main()
{
  isf_vertShaderInit();
  mat4 M = per_draws.data[draw_id].model;
  gl_Position = clipSpaceCorrMatrix * (M * vec4(position.xy + inst_translation.xy, 0.5, 1.0));
  isf_vertShaderFinish();
}
)";

constexpr const char* kPlacedFrag = R"(/*{
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "inst_translation", "SEMANTIC": "translation", "REQUIRED": false },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only",
      "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ]
    }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model",           "TYPE": "mat4" },
        { "NAME": "normal",          "TYPE": "mat4" },
        { "NAME": "material_index",  "TYPE": "uint" },
        { "NAME": "tag_hash",        "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "skeleton_offset", "TYPE": "uint" }
    ] }
  ]
}*/
void main()
{
  isf_FragColor = vec4(1.0);
}
)";

bool lit(std::array<uint8_t, 4> px)
{
  return px[0] > 200 && px[1] > 200 && px[2] > 200;
}

// What an asset producer loaded: a quad around x = 0, and a group of two
// narrower ones around x = -0.5 and x = 0.5.
struct LoadedAsset
{
  ossia::scene_node_ptr mesh = nodeWith({quad(-0.1f, 0.1f, 0x4A01)}, 0x4A10);
  ossia::scene_node_ptr group = [] {
    auto inst = std::make_shared<ossia::instance_component>();
    inst->prototype = quad(-0.05f, 0.05f, 0x4A02);
    inst->instance_count = 2;
    inst->transform_type = ossia::instance_component::transform_format::translation;
    inst->instance_transforms = cpuBuffer(
        {-0.5f, 0, 0, 0.5f, 0, 0}, ossia::buffer_data::usage::storage_buffer);
    inst->dirty_index = 1;
    return nodeWith({ossia::instance_component_ptr{inst}}, 0x4A11);
  }();

  // As Threedim::wrapSceneWithTransform: a new state for each placement, one
  // root holding the transform then the loaded roots.
  std::shared_ptr<ossia::scene_state>
  placedAt(float x, float scale, int64_t version, ossia::scene_node_ptr more = {}) const
  {
    ossia::scene_transform t;
    t.translation[0] = x;
    t.scale[0] = scale;
    std::vector<ossia::scene_payload> children{t, mesh, group};
    if(more)
      children.push_back(std::move(more));
    auto st = stateWith({nodeWith(std::move(children), 0)});
    st->version = version;
    return st;
  }
};

struct PlacedShot
{
  ReadbackImage img;
  mesh_list_ptr meshes;
  score::gfx::ScenePreprocessorStats stats;
};
}

TEST_CASE(
    "moving an asset writes its matrices in place: no rebuild of the draws, "
    "no new geometry for the consumers",
    "[gfx][scene][transform][instancing]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // Alone, the preprocessor knows its scene as the merge only.
  const bool withCamera = GENERATE(true, false);
  CAPTURE(backend_name(api), withCamera);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "placed.vert", kPlacedVert);
  const QString fs = writeText(dir, "placed.frag", kPlacedFrag);

  bool skipped = false;
  std::string err;
  std::map<std::string, PlacedShot> shots;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const LoadedAsset loaded;
    int64_t version = 1;
    auto assetNode = std::make_unique<StaticSceneNode>(loaded.placedAt(0.f, 1.f, version));
    auto* asset = assetNode.get();
    const int geo = p.addNode(std::move(assetNode));
    const int cam
        = withCamera ? p.addNode(std::make_unique<StaticSceneNode>(cameraState(kEyeA)))
                     : 0;
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(geo < 0 || cam < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    if(withCamera)
      p.wire(p.nodeSceneOut(cam, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      shots[name] = {
          p.readback(sink), publishedTo(p, raster), score::gfx::scenePreprocessorStats()};
    };
    shot("start");

    asset->state = loaded.placedAt(0.25f, 1.f, ++version);
    shot("moved");

    asset->state = loaded.placedAt(0.25f, 0.f, ++version);
    shot("scaled to nothing");

    asset->state = loaded.placedAt(-0.25f, 1.f, ++version);
    shot("moved back");

    // One more mesh, on the far right in the asset's frame.
    asset->state = loaded.placedAt(
        -0.25f, 1.f, ++version, nodeWith({quad(1.1f, 1.2f, 0x4A03)}, 0x4A12));
    shot("grown");
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(err.empty());
  for(const auto& [name, s] : shots)
    REQUIRE(s.img.valid());
  const auto at = [&](const char* name, float x) { return ::at(shots.at(name).img, x); };
  const auto& start = shots.at("start");
  const auto& moved = shots.at("moved");
  const auto& gone = shots.at("scaled to nothing");
  const auto& back = shots.at("moved back");
  const auto& grown = shots.at("grown");

  CHECK(lit(at("start", 0.f)));
  CHECK(lit(at("start", -0.5f)));
  CHECK(lit(at("start", 0.5f)));
  CHECK(empty(at("start", 0.25f)));

  // The mesh and both instances are a quarter to the right.
  CHECK(lit(at("moved", 0.25f)));
  CHECK(lit(at("moved", -0.25f)));
  CHECK(lit(at("moved", 0.75f)));
  CHECK(empty(at("moved", 0.f)));
  CHECK(empty(at("moved", -0.5f)));
  CHECK(empty(at("moved", 0.5f)));

  for(float x : {-0.75f, -0.5f, -0.25f, 0.f, 0.25f, 0.5f, 0.75f})
    CHECK(empty(at("scaled to nothing", x)));

  CHECK(lit(at("moved back", -0.25f)));
  CHECK(lit(at("moved back", -0.75f)));
  CHECK(lit(at("moved back", 0.25f)));
  CHECK(empty(at("moved back", 0.f)));
  CHECK(empty(at("moved back", 0.75f)));

  // None of the three moves rebuilt the draw batch, read a vertex or handed
  // the consumer another mesh list.
  CHECK(moved.stats.mdiRebuilds == start.stats.mdiRebuilds);
  CHECK(back.stats.mdiRebuilds == start.stats.mdiRebuilds);
  CHECK(moved.stats.transformUpdates > start.stats.transformUpdates);
  CHECK(gone.stats.transformUpdates > moved.stats.transformUpdates);
  CHECK(back.stats.transformUpdates > gone.stats.transformUpdates);
  CHECK(back.stats.vertexBytesRead == start.stats.vertexBytesRead);
  CHECK(moved.meshes == start.meshes);
  CHECK(gone.meshes == start.meshes);
  CHECK(back.meshes == start.meshes);

  // A mesh more is a rebuild, which reads that mesh only: six positions. The
  // two it already holds are not read again.
  CHECK(lit(at("grown", -0.25f)));
  CHECK(lit(at("grown", -0.75f)));
  CHECK(lit(at("grown", 0.25f)));
  CHECK(lit(at("grown", 0.9f)));
  CHECK(grown.stats.mdiRebuilds > back.stats.mdiRebuilds);
  CHECK(grown.stats.vertexBytesRead - back.stats.vertexBytesRead == 6 * 12);
}

// A draw that emits nothing (a legacy mesh without vertices) has no cmd and is
// not in the mesh fingerprint: reordering it against a mesh keeps the fast
// path, which must still say which cmd each draw now lands in. Otherwise the
// next move writes the empty draw's matrix (here far off to the right) over
// the mesh's cmd, and the mesh's own move is lost.
TEST_CASE(
    "moving an asset after reordering a draw that emits nothing moves the right "
    "draw",
    "[gfx][scene][transform]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "placed.vert", kPlacedVert);
  const QString fs = writeText(dir, "placed.frag", kPlacedFrag);

  const auto mesh = nodeWith({quad(-0.1f, 0.1f, 0x4B01)}, 0x4B10);
  const auto nothing = [] {
    ossia::scene_transform far;
    far.translation[0] = 5.f;
    auto m = std::make_shared<ossia::mesh_component>();
    m->legacy_geometry.meshes = std::make_shared<ossia::mesh_list>();
    m->legacy_geometry.meshes->meshes.emplace_back(); // no vertices
    m->legacy_geometry.filters = std::make_shared<ossia::geometry_filter_list>();
    m->dirty_index = 1;
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(far);
    children->push_back(ossia::mesh_component_ptr(std::move(m)));
    auto n = std::make_shared<ossia::scene_node>();
    n->id.value = 0x4B11;
    n->children = std::move(children);
    return ossia::scene_node_ptr(std::move(n));
  }();
  const auto placed = [&](float x, bool meshFirst, int64_t version) {
    ossia::scene_transform t;
    t.translation[0] = x;
    std::vector<ossia::scene_payload> children{t};
    if(meshFirst)
      children.insert(children.end(), {mesh, nothing});
    else
      children.insert(children.end(), {nothing, mesh});
    auto st = stateWith({nodeWith(std::move(children), 0)});
    st->version = version;
    return st;
  };

  bool skipped = false;
  std::string err;
  std::map<std::string, PlacedShot> shots;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    int64_t version = 1;
    auto assetNode = std::make_unique<StaticSceneNode>(placed(0.f, false, version));
    auto* asset = assetNode.get();
    const int geo = p.addNode(std::move(assetNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(geo < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      shots[name] = {
          p.readback(sink), publishedTo(p, raster), score::gfx::scenePreprocessorStats()};
    };
    shot("start");

    asset->state = placed(0.f, true, ++version);
    shot("reordered");

    asset->state = placed(0.5f, true, ++version);
    shot("moved");
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(err.empty());
  for(const auto& [name, s] : shots)
    REQUIRE(s.img.valid());
  const auto at = [&](const char* name, float x) { return ::at(shots.at(name).img, x); };

  CHECK(lit(at("start", 0.f)));
  CHECK(lit(at("reordered", 0.f)));
  CHECK(lit(at("moved", 0.5f)));
  CHECK(empty(at("moved", 0.f)));
  // The reorder and the move kept the draws: the case is the fast path's.
  CHECK(shots.at("moved").stats.transformUpdates
        > shots.at("reordered").stats.transformUpdates);
}

// The producer of an instance group's prototype material freed the slot the
// material names, while the scene stays as it was. The next camera move must
// not leave the group's row naming that slot, which another producer may be
// given: the material gets one of the preprocessor's own, once.
TEST_CASE(
    "an instance group whose material lost its slot is given another",
    "[gfx][scene][instancing][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "slot_inst.vert", kInstanceVert);
  const QString fs = writeText(dir, "slot_inst.frag", kInstanceFrag);

  using Reg = score::gfx::GpuResourceRegistry;
  bool skipped = false;
  std::string err;
  uint64_t start = 0, moved = 0, lost = 0, after = 0;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto material = std::make_shared<ossia::material_component>();
    auto prototype = std::make_shared<ossia::mesh_component>(*quad(-0.2f, 0.2f, 0x7A01));
    prototype->primitives[0].material = material;
    auto inst = std::make_shared<ossia::instance_component>();
    inst->prototype = prototype;
    inst->instance_count = 2;
    inst->transform_type = ossia::instance_component::transform_format::translation;
    inst->instance_transforms = cpuBuffer(
        {-0.5f, 0, 0, 0.5f, 0, 0}, ossia::buffer_data::usage::storage_buffer);
    inst->dirty_index = 1;
    const auto group = stateWith({nodeWith({ossia::instance_component_ptr{inst}}, 0x7A10)});

    auto geoNode = std::make_unique<StaticSceneNode>(quadState(-1.f, -0.9f, 0x7A02));
    auto* geometry = geoNode.get();
    auto camNode = std::make_unique<StaticSceneNode>(cameraState(kEyeA));
    auto* cam = camNode.get();
    const int geo = p.addNode(std::move(geoNode));
    const int c = p.addNode(std::move(camNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(geo < 0 || c < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(c, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(3);
    Reg* reg = nullptr;
    for(auto& [rl, r] : p.isf(raster)->renderedNodes)
      reg = &rl->registry();
    if(!reg)
    {
      err = "no registry";
      return;
    }
    auto slot = reg->allocate(Reg::Arena::Material, sizeof(score::gfx::MaterialGPU));
    material->raw_slot = reg->toOssiaRef(slot);
    geometry->state = group;
    p.render(3);
    // How many times the rows of the draws were packed.
    const auto packed
        = [&] { return reg->sceneWork().rebuilds + reg->sceneWork().fastUpdates; };
    start = packed();
    moveCamera(*cam, kEyeB, true);
    p.render(3);
    moved = packed();

    reg->free(slot);
    moveCamera(*cam, kEyeA, true);
    p.render(3);
    lost = packed();
    moveCamera(*cam, kEyeB, true);
    p.render(3);
    after = packed();
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(err.empty());

  // A camera move alone does not look at the draws; the one after the slot
  // was freed packs them again, and those after it do not.
  CHECK(moved == start);
  CHECK(lost > moved);
  CHECK(after == lost);
}

namespace
{
// A quad over [x0, x1] drawn with `indices` indices, all but the first six
// naming the same vertex: a mesh of a chosen size in the index arena.
std::shared_ptr<ossia::scene_state>
paddedQuad(float x0, float x1, uint64_t id, uint32_t indices)
{
  auto data = std::make_shared<std::vector<uint32_t>>(indices, 0u);
  for(uint32_t i = 0; i < 6; i++)
    (*data)[i] = i;
  auto res = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(data, data->data());
  bd.byte_size = int64_t(data->size() * sizeof(uint32_t));
  bd.usage_hint = ossia::buffer_data::usage::index_buffer;
  res->resource = bd;
  res->dirty_index = 1;

  auto mesh = std::make_shared<ossia::mesh_component>(*quad(x0, x1, id));
  auto& prim = mesh->primitives[0];
  prim.index_buffer = res;
  prim.index_type = ossia::index_format::uint32;
  prim.index_count = indices;
  return stateWith({nodeWith({ossia::mesh_component_ptr{mesh}}, id)});
}

constexpr uint32_t kArenaIndices
    = score::gfx::GpuResourceRegistry::kMeshCapBytes[std::size_t(
          score::gfx::GpuResourceRegistry::MeshStream::Indices)]
      / 4;
}

// Two scenes that each take more than half of the index arena do not fit in it
// together, and the first one's room comes back some frames after the second
// one asked for it: the second must be drawn then, with nothing else changing.
TEST_CASE(
    "a scene that takes the place of another large one is drawn once there is room",
    "[gfx][scene][slab]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // The first scene's draws were last built long before the switch, or in the
  // frame before it: its slabs are then too recent for the first sweep.
  const bool builtJustBefore = GENERATE(false, true);
  CAPTURE(backend_name(api), builtJustBefore);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "room.vert", kVert);
  const QString fs = writeText(dir, "room.frag", kFrag);

  Run r;
  score::gfx::ScenePreprocessorStats settled, later;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const uint32_t large = kArenaIndices / 8 * 5 / 3 * 3;
    const auto first = paddedQuad(-1.f, 0.f, 0x6A01, large);
    const auto second = paddedQuad(0.f, 1.f, 0x6A02, large);
    auto assetNode = std::make_unique<StaticSceneNode>(first);
    auto* asset = assetNode.get();
    const int geo = p.addNode(std::move(assetNode));
    const int cam = p.addNode(std::make_unique<StaticSceneNode>(cameraState(kEyeA)));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(geo < 0 || cam < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeSceneOut(cam, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    r.shots["first"] = {p.readback(sink), publishedTo(p, raster), 0};
    if(builtJustBefore)
    {
      // One more small mesh: the draws are built again.
      auto roots = *first->roots;
      roots.push_back(nodeWith({quad(-0.1f, 0.f, 0x6A04)}, 0x6A04));
      asset->state = stateWith(std::move(roots));
      p.render(1);
    }
    asset->state = second;
    p.render(8);
    r.shots["swapped"] = {p.readback(sink), publishedTo(p, raster), 0};

    // One that never fits is not built again in every frame.
    asset->state = paddedQuad(-1.f, 1.f, 0x6A03, kArenaIndices + 3);
    p.render(10);
    settled = score::gfx::scenePreprocessorStats();
    p.render(10);
    later = score::gfx::scenePreprocessorStats();
  });
  if(r.skipped)
    SKIP("backend unavailable");
  REQUIRE(r.err.empty());
  REQUIRE(r["first"].img.valid());
  REQUIRE(r["swapped"].img.valid());

  CHECK(shows(at(r["first"].img, -0.5f), kEyeA));
  CHECK(empty(at(r["first"].img, 0.5f)));
  CHECK(empty(at(r["swapped"].img, -0.5f)));
  CHECK(shows(at(r["swapped"].img, 0.5f), kEyeA));
  CHECK(settled.mdiRebuilds == later.mdiRebuilds);
}

// A pass that draws one layer per cascade takes their number from the extent
// published as shadow_cascade_matrices. A Shadow Cascade Setup whose count
// changes publishes a new state over the same roots and materials: nothing
// that is drawn changed, and the extent has to follow all the same.
TEST_CASE(
    "the published extent of the cascade matrices follows the cascade count",
    "[gfx][scene][shadow]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool withCamera = GENERATE(true, false);
  CAPTURE(backend_name(api), withCamera);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString vs = writeText(dir, "cascades.vert", kVert);
  const QString fs = writeText(dir, "cascades.frag", kFrag);

  bool skipped = false;
  std::string err;
  std::map<std::string, int64_t> layers;
  mesh_list_ptr settled, still;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const auto roots = quadState(-1.f, 1.f, 0x5A01)->roots;
    const auto cascades = [&](uint32_t count, float split, int64_t version) {
      auto st = std::make_shared<ossia::scene_state>();
      st->roots = roots;
      st->shadow_cascades.cascade_count = count;
      st->shadow_cascades.split_view_depths[1] = split;
      st->version = version;
      st->dirty_index = version;
      return st;
    };
    auto assetNode = std::make_unique<StaticSceneNode>(cascades(2, 1.f, 1));
    auto* asset = assetNode.get();
    const int geo = p.addNode(std::move(assetNode));
    const int cam
        = withCamera ? p.addNode(std::make_unique<StaticSceneNode>(cameraState(kEyeA)))
                     : 0;
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(geo < 0 || cam < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(geo, 0), p.nodeSceneIn(flat, 0));
    if(withCamera)
      p.wire(p.nodeSceneOut(cam, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    const auto shot = [&](const char* name) {
      p.render(3);
      const auto meshes = publishedTo(p, raster);
      if(!meshes || meshes->meshes.empty())
      {
        err = std::string("nothing published: ") + name;
        return;
      }
      const auto* aux = meshes->meshes[0].find_auxiliary("shadow_cascade_matrices");
      layers[name] = aux ? aux->byte_size / 64 : -1;
    };
    shot("two");
    asset->state = cascades(4, 1.f, 2);
    shot("four");
    settled = publishedTo(p, raster);
    // The cascades move, as they do with the camera: same count.
    asset->state = cascades(4, 2.f, 3);
    shot("moved");
    still = publishedTo(p, raster);
    asset->state = cascades(2, 2.f, 4);
    shot("two again");
  });
  if(skipped)
    SKIP("backend unavailable");
  if(const char* why = storage_buffer_skip_reason(api))
    SKIP(why);
  REQUIRE(err.empty());

  CHECK(layers["two"] == 2);
  CHECK(layers["four"] == 4);
  CHECK(layers["moved"] == 4);
  CHECK(layers["two again"] == 2);
  // Cascades that only moved are not a new geometry for the consumers.
  CHECK(settled == still);
}
