// What the Geometry viewer's renderer draws for the Scene Editor's view, read
// back from the GPU.
#include "GfxHalpNodes.hpp"
#include "IsfTestCommon.hpp"

#include <score_test/Document.hpp>

#include <Threedim/GeometryViewer/Node.hpp>
#include <Threedim/GeometryViewer/Process.hpp>
#include <Threedim/Light.hpp>
#include <Threedim/Primitive.hpp>
#include <Threedim/SceneEditor/Node.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>

using namespace score::test;
using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
struct Shot
{
  bool skipped{};
  std::string error;
  ReadbackImage img;
};

//! The brightest channel of the picture.
int brightest(const ReadbackImage& img)
{
  int res = 0;
  for(int y = 0; y < img.height; y++)
    for(int x = 0; x < img.width; x++)
    {
      const auto p = img.at(x, y);
      res = std::max({res, int(p[0]), int(p[1]), int(p[2])});
    }
  return res;
}
}

TEST_CASE(
    "Geometry viewer: a scene with nothing to draw shows the background",
    "[gfx][threedim][viewer]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  // No node at all, and a node that is hidden.
  const bool hidden = GENERATE(false, true);
  CAPTURE(backend_name(api), hidden);

  auto state = std::make_shared<ossia::scene_state>();
  std::vector<ossia::scene_node_ptr> roots;
  if(hidden)
  {
    auto n = std::make_shared<ossia::scene_node>();
    n->visible = false;
    n->active = false;
    n->children = std::make_shared<std::vector<ossia::scene_payload>>(
        std::vector<ossia::scene_payload>{ossia::scene_transform{}});
    roots.push_back(std::move(n));
  }
  state->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(std::move(roots));
  state->version = 1;
  state->dirty_index = 1;

  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    GfxPipeline p;
    auto mailbox = std::make_shared<Gfx::SceneEditor::SceneMailbox>();
    mailbox->set(state);
    auto src = std::make_unique<Gfx::SceneEditor::Node>(mailbox);
    auto* srcNode = src.get();
    auto gv = std::make_unique<Gfx::GeometryViewer::GeometryViewerNode>();
    // The background alone: no plane, no axes.
    gv->processControl(11, false);
    gv->processControl(12, false);
    auto* gvNode = gv.get();
    const int source = p.addNode(std::move(src));
    const int viewer = p.addNode(std::move(gv));
    if(source < 0 || viewer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    p.wire(srcNode->output[0], gvNode->input[1]);
    const int sink = p.addSink({96, 96});
    p.wire(p.nodeImageOut(viewer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.error);
  REQUIRE(s.error.empty());

  // The gradient of the background is dark from top to bottom; the quad a
  // renderer with no geometry draws is white.
  CHECK(brightest(s.img) < 100);
}

TEST_CASE(
    "Geometry viewer: the points of a cloud show once they are made, in a scene that does "
    "not change",
    "[gfx][threedim][viewer]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // White points, close enough to one another to cover the middle of the view.
  using C = ossia::primitive_cloud_component::column;
  auto rows = std::make_shared<std::vector<float>>();
  for(int y = 0; y < 200; y++)
    for(int x = 0; x < 200; x++)
      rows->insert(rows->end(), {x / 100.f - 1.f, y / 100.f - 1.f, 0.f, 1.f, 1.f, 1.f});
  auto buf = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(rows, rows->data());
  bd.byte_size = int64_t(rows->size() * sizeof(float));
  buf->resource = std::move(bd);
  buf->dirty_index = 1;
  auto cloud = std::make_shared<ossia::primitive_cloud_component>();
  cloud->raw_data = buf;
  cloud->row_stride = 24;
  cloud->primitive_count = rows->size() / 6;
  cloud->columns = {{"x", C::f32, 0},    {"y", C::f32, 4},      {"z", C::f32, 8},
                    {"red", C::f32, 12}, {"green", C::f32, 16}, {"blue", C::f32, 20}};
  cloud->columns_hash
      = ossia::primitive_cloud_component::column_layout_hash(cloud->columns, cloud->row_stride);
  auto node = std::make_shared<ossia::scene_node>();
  node->children = std::make_shared<std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{ossia::primitive_cloud_component_ptr(cloud)});
  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  state->version = 1;
  state->dirty_index = 1;

  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    GfxPipeline p;
    auto mailbox = std::make_shared<Gfx::SceneEditor::SceneMailbox>();
    mailbox->set(state);
    auto src = std::make_unique<Gfx::SceneEditor::Node>(mailbox);
    auto* srcNode = src.get();
    auto gv = std::make_unique<Gfx::GeometryViewer::GeometryViewerNode>();
    gv->processControl(11, false);
    gv->processControl(12, false);
    auto* gvNode = gv.get();
    const int source = p.addNode(std::move(src));
    const int viewer = p.addNode(std::move(gv));
    if(source < 0 || viewer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    p.wire(srcNode->output[0], gvNode->input[1]);
    const int sink = p.addSink({96, 96});
    p.wire(p.nodeImageOut(viewer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    // Only frames go by: the scene is the same one from the first to the last.
    using clock = std::chrono::steady_clock;
    const auto end = clock::now() + std::chrono::seconds(30);
    do
    {
      p.render(2);
      s.img = p.readback(sink);
      if(!s.img.valid())
      {
        s.error = "empty readback";
        return;
      }
      if(brightest(s.img) > 200)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while(clock::now() < end);
  });
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.error);
  REQUIRE(s.error.empty());
  // The points, over the dark gradient of the background.
  CHECK(brightest(s.img) > 200);
}

namespace
{
//! A cube, with or without a picture (red over blue) on the viewer's texture
//! inlet: one geometry, which the renderer draws on its own.
Shot cubeShot(score::gfx::GraphicsApi api, Gfx::GeometryViewer::Mode mode, bool textured)
{
  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      s.error = "no document";
      return;
    }
    HalpProcesses procs;
    GfxPipeline p;
    const int image = textured ? p.addIsf(corpus("syn-red-over-blue.fs")) : 0;
    const int cube = p.addNode(procs.make<Threedim::Cube>(doc->context()));
    auto gv = std::make_unique<Gfx::GeometryViewer::GeometryViewerNode>();
    gv->processControl(2, int(mode));
    gv->processControl(11, false);
    gv->processControl(12, false);
    auto* gvNode = gv.get();
    const int viewer = p.addNode(std::move(gv));
    if(image < 0 || cube < 0 || viewer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    if(textured)
      p.wire(p.imageOut(image, 0), gvNode->input[0]);
    p.wire(p.nodeSceneOut(cube, 0), gvNode->input[1]);
    const int sink = p.addSink({96, 96});
    p.wire(p.nodeImageOut(viewer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  return s;
}

//! Pixels that differ by more than a rounding between two pictures.
int differing(const ReadbackImage& a, const ReadbackImage& b)
{
  if(a.width != b.width || a.height != b.height)
    return a.width * a.height;
  int n = 0;
  for(int y = 0; y < a.height; y++)
    for(int x = 0; x < a.width; x++)
    {
      const auto p = a.at(x, y), q = b.at(x, y);
      for(int c = 0; c < 3; c++)
        if(std::abs(int(p[c]) - int(q[c])) > 2)
        {
          n++;
          break;
        }
    }
  return n;
}
}

TEST_CASE(
    "Geometry viewer: Solid draws a plain geometry without its texture",
    "[gfx][threedim][viewer]")
{
  using Gfx::GeometryViewer::Mode;
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Shot bare = cubeShot(api, Mode::Shaded, false);
  if(bare.skipped)
    SKIP("backend unavailable");
  const Shot shaded = cubeShot(api, Mode::Shaded, true);
  const Shot solid = cubeShot(api, Mode::Solid, true);
  INFO("errors: " << bare.error << " / " << shaded.error << " / " << solid.error);
  REQUIRE(bare.error.empty());
  REQUIRE(shaded.error.empty());
  REQUIRE(solid.error.empty());

  // Shaded shows the picture on the cube.
  CHECK(differing(shaded.img, bare.img) > 100);
  // Solid is the cube as it is with no picture at all.
  CHECK(differing(solid.img, bare.img) == 0);
}

namespace
{
//! A Scene Editor node with one Input node, moved by `x`, and a cube made by
//! another process on its inlet (or nothing): what the viewer shows of it,
//! from a camera that does not move.
Shot inputShot(score::gfx::GraphicsApi api, bool connected, float x)
{
  // The document's scene: an Input node at the root, and nothing else.
  auto node = std::make_shared<ossia::scene_node>();
  node->name = "Input";
  ossia::scene_transform xf;
  xf.translation[0] = x;
  node->children = std::make_shared<std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{xf});
  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  state->version = 1;
  state->dirty_index = 1;
  const int32_t key = 7;
  Gfx::SceneEditor::BuiltScene built{
      .state = state, .inputs = {Gfx::SceneEditor::InputSlot{.node = key, .path = {0}}}};

  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      s.error = "no document";
      return;
    }
    HalpProcesses procs;
    GfxPipeline p;
    const int cube = p.addNode(procs.make<Threedim::Cube>(doc->context()));
    auto mailbox = std::make_shared<Gfx::SceneEditor::SceneMailbox>();
    mailbox->set(built);
    auto ed = std::make_unique<Gfx::SceneEditor::Node>(mailbox, std::vector<int32_t>{key});
    auto* edNode = ed.get();
    auto gv = std::make_unique<Gfx::GeometryViewer::GeometryViewerNode>();
    gv->processControl(11, false);
    gv->processControl(12, false);
    gv->setHostView({});
    auto* gvNode = gv.get();
    const int editor = p.addNode(std::move(ed));
    const int viewer = p.addNode(std::move(gv));
    if(cube < 0 || editor < 0 || viewer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    if(connected)
      p.wire(p.nodeSceneOut(cube, 0), edNode->input[0]);
    p.wire(edNode->output[0], gvNode->input[1]);
    const int sink = p.addSink({96, 96});
    p.wire(p.nodeImageOut(viewer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  return s;
}

//! How many pixels of a picture are not those of another, and the mean of
//! their columns.
std::pair<int, double> differingColumns(const ReadbackImage& a, const ReadbackImage& b)
{
  int n = 0;
  double sum = 0.;
  if(a.width != b.width || a.height != b.height)
    return {0, 0.};
  for(int y = 0; y < a.height; y++)
    for(int x = 0; x < a.width; x++)
    {
      const auto p = a.at(x, y), q = b.at(x, y);
      for(int c = 0; c < 3; c++)
        if(std::abs(int(p[c]) - int(q[c])) > 8)
        {
          n++;
          sum += x;
          break;
        }
    }
  return {n, n ? sum / n : 0.};
}
}

TEST_CASE(
    "Scene Editor input: what its inlet receives is drawn where the Input node is",
    "[gfx][threedim][viewer][scene_editor]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Shot empty = inputShot(api, false, 0.f);
  if(empty.skipped)
    SKIP("backend unavailable");
  const Shot centre = inputShot(api, true, 0.f);
  const Shot right = inputShot(api, true, 1.5f);
  const Shot left = inputShot(api, true, -1.5f);
  INFO("errors: " << empty.error << " / " << centre.error << " / " << right.error << " / "
                  << left.error);
  REQUIRE(empty.error.empty());
  REQUIRE(centre.error.empty());
  REQUIRE(right.error.empty());
  REQUIRE(left.error.empty());

  // Nothing connected: the background.
  CHECK(brightest(empty.img) < 100);

  // The cube of the other process, in the middle; then where the node is.
  const auto [nc, xc] = differingColumns(centre.img, empty.img);
  const auto [nr, xr] = differingColumns(right.img, empty.img);
  const auto [nl, xl] = differingColumns(left.img, empty.img);
  CAPTURE(nc, xc, nr, xr, nl, xl);
  REQUIRE(nc > 100);
  REQUIRE(nr > 100);
  REQUIRE(nl > 100);
  // The faces that are lit are what stands out of the background, and which
  // ones are depends on the side the cube is seen from: the columns say
  // which side of the picture it is on, not exactly where.
  CHECK(xr > xc + 10.);
  CHECK(xl < xc - 10.);
}

namespace
{
constexpr const char* lights_vs = R"__(void main()
{
  gl_Position = vec4(sign(position.xy), 0.5, 1.0);
}
)__";

//! The x of the world position of the first light in red, of the second one
//! in green, the number of lights in blue.
constexpr const char* lights_fs = R"__(/*{
  "DESCRIPTION": "probe: where the first two lights of the scene are.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "TYPES": [
    { "NAME": "Light", "LAYOUT": [
        { "NAME": "color",           "TYPE": "vec4" },
        { "NAME": "local_direction", "TYPE": "vec4" },
        { "NAME": "range_cone",      "TYPE": "vec4" },
        { "NAME": "shadow_enabled",  "TYPE": "uint" },
        { "NAME": "decay_mode",      "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "normal_bias",     "TYPE": "float" }
    ] }
  ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": [
    { "NAME": "scene_counts", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [
        { "NAME": "light_count", "TYPE": "uint" }, { "NAME": "material_count", "TYPE": "uint" },
        { "NAME": "draw_count", "TYPE": "uint" }, { "NAME": "_pad", "TYPE": "uint" } ] },
    { "NAME": "scene_lights", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Light[]" } ] },
    { "NAME": "scene_light_indices", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "uint[]" } ] },
    { "NAME": "world_transforms", "TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment",
      "LAYOUT": [ { "NAME": "data", "TYPE": "mat4[]" } ] }
  ]
}*/

float lightX(uint i)
{
  if(i >= scene_counts.light_count)
    return 0.0;
  return world_transforms.data[scene_lights.entries[scene_light_indices.data[i]].transform_slot][3].x;
}

void main()
{
  isf_FragColor = vec4(lightX(0u), lightX(1u), 0.25 * float(scene_counts.light_count), 1.0);
}
)__";

//! One Light process on two Input nodes, at x = 0.25 and x = 0.75.
Shot twoInputsShot(score::gfx::GraphicsApi api)
{
  std::vector<ossia::scene_node_ptr> roots;
  for(float x : {0.25f, 0.75f})
  {
    auto node = std::make_shared<ossia::scene_node>();
    ossia::scene_transform xf;
    xf.translation[0] = x;
    node->children = std::make_shared<std::vector<ossia::scene_payload>>(
        std::vector<ossia::scene_payload>{xf});
    roots.push_back(std::move(node));
  }
  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(std::move(roots));
  state->version = 1;
  state->dirty_index = 1;
  using Gfx::SceneEditor::InputSlot;
  const Gfx::SceneEditor::BuiltScene built{
      .state = state,
      .inputs = {InputSlot{.node = 7, .path = {0}}, InputSlot{.node = 8, .path = {1}}}};

  Shot s;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    QTemporaryDir dir;
    if(!doc || !dir.isValid())
    {
      s.error = "no document";
      return;
    }
    const QString vs = dir.filePath("lights.vs"), fs = dir.filePath("lights.fs");
    for(auto [path, text] : {std::pair{vs, lights_vs}, std::pair{fs, lights_fs}})
    {
      QFile f{path};
      if(!f.open(QIODevice::WriteOnly) || f.write(text) <= 0)
      {
        s.error = "cannot write the shader";
        return;
      }
    }

    HalpProcesses procs;
    GfxPipeline p;
    const int cube = p.addNode(procs.make<Threedim::Cube>(doc->context()));
    const int light = p.addNode(procs.make<Threedim::Light>(doc->context()));
    auto mailbox = std::make_shared<Gfx::SceneEditor::SceneMailbox>();
    mailbox->set(built);
    auto ed = std::make_unique<Gfx::SceneEditor::Node>(mailbox, std::vector<int32_t>{7, 8});
    auto* edNode = ed.get();
    const int editor = p.addNode(std::move(ed));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(cube < 0 || light < 0 || editor < 0 || prep < 0 || raster < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(light, 0), edNode->input[0]);
    p.wire(p.nodeSceneOut(light, 0), edNode->input[1]);
    p.wire(edNode->output[0], p.nodeSceneIn(prep, 0));
    p.wire(p.nodeSceneOut(cube, 0), p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({32, 32});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    // Light ins: 13 position.
    {
      score::gfx::Message m;
      m.node_id = p.node(light)->nodeId;
      m.input.resize(14);
      m.input[13] = ossia::value{ossia::vec3f{0.f, 0.f, 0.f}};
      p.node(light)->process(std::move(m));
    }
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(6);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  return s;
}
}

TEST_CASE(
    "Scene Editor input: one Light process on two inputs is at the place of each",
    "[gfx][threedim][viewer][scene_editor]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Shot s = twoInputsShot(api);
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error: " << s.error);
  REQUIRE(s.error.empty());
  // The same colour wherever the probe drew.
  std::array<int, 3> p{};
  for(int y = 0; y < s.img.height; y++)
    for(int x = 0; x < s.img.width; x++)
      for(int c = 0; c < 3; c++)
        p[c] = std::max(p[c], int(s.img.at(x, y)[c]));
  CAPTURE(p[0], p[1], p[2]);
  CHECK(std::abs(p[2] - 128) <= 2);
  CHECK(std::abs(std::min(p[0], p[1]) - 64) <= 2);
  CHECK(std::abs(std::max(p[0], p[1]) - 191) <= 2);
}

namespace
{
//! Points in memory, three numbers of position and three of colour each, and
//! a width of their own if `width` is above 0.
ossia::mesh_component_ptr pointsOf(const std::vector<std::array<float, 6>>& points, float width)
{
  auto held = std::make_shared<std::vector<float>>();
  for(const auto& p : points)
  {
    held->insert(held->end(), p.begin(), p.end());
    held->push_back(width);
  }
  auto buf = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(held, held->data());
  bd.byte_size = int64_t(held->size() * sizeof(float));
  buf->resource = std::move(bd);
  buf->dirty_index = 1;
  ossia::mesh_primitive prim;
  prim.topology = ossia::primitive_topology::points;
  prim.vertex_count = uint32_t(points.size());
  prim.vertex_buffers.push_back(buf);
  const auto attribute = [&](auto semantic, auto format, uint32_t offset) {
    ossia::vertex_attribute a;
    a.semantic = semantic;
    a.format = format;
    a.byte_offset = offset;
    a.byte_stride = 28;
    prim.attributes.push_back(a);
  };
  attribute(ossia::attribute_semantic::position, ossia::vertex_format::float3, 0);
  attribute(ossia::attribute_semantic::color0, ossia::vertex_format::float3, 12);
  if(width > 0.f)
    attribute(ossia::attribute_semantic::width, ossia::vertex_format::float1, 24);
  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  return mesh;
}

Shot pointsShot(score::gfx::GraphicsApi api, bool quads)
{
  auto node = std::make_shared<ossia::scene_node>();
  node->children = std::make_shared<std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{
          // Splats, two of them one in front of the other
          pointsOf(
              {{-1.f, 1.f, 0.f, 1.f, 0.f, 0.f},
               {-0.6f, 0.8f, 0.5f, 0.f, 1.f, 0.f},
               {1.f, 1.f, -1.f, 0.f, 0.f, 1.f}},
              1.f),
          // And points, which take the size of the view
          pointsOf(
              {{-1.f, -1.f, 0.f, 1.f, 1.f, 0.f}, {1.f, -1.f, 0.f, 0.f, 1.f, 1.f}}, 0.f)});
  auto state = std::make_shared<ossia::scene_state>();
  state->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  state->version = 1;
  state->dirty_index = 1;

  Shot s;
  if(quads)
    qputenv("SCORE_GFX_POINT_QUADS", "1");
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto mailbox = std::make_shared<Gfx::SceneEditor::SceneMailbox>();
    mailbox->set(state);
    auto src = std::make_unique<Gfx::SceneEditor::Node>(mailbox);
    auto* srcNode = src.get();
    auto gv = std::make_unique<Gfx::GeometryViewer::GeometryViewerNode>();
    gv->processControl(11, false);
    gv->processControl(12, false);
    gv->setHostView({.eye = {0.f, 0.f, 5.f}, .fov = 50.f, .point_size = 9.f});
    auto* gvNode = gv.get();
    const int source = p.addNode(std::move(src));
    const int viewer = p.addNode(std::move(gv));
    if(source < 0 || viewer < 0)
    {
      s.error = "node build failed: " + p.error();
      return;
    }
    p.wire(srcNode->output[0], gvNode->input[1]);
    const int sink = p.addSink({200, 120});
    p.wire(p.nodeImageOut(viewer, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.error = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.error = "empty readback";
  });
  qunsetenv("SCORE_GFX_POINT_QUADS");
  return s;
}
}

TEST_CASE(
    "Geometry viewer: points drawn as quads, as on Direct3D, look like points",
    "[gfx][threedim][viewer]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const Shot points = pointsShot(api, false);
  if(points.skipped)
    SKIP("backend unavailable");
  const Shot quads = pointsShot(api, true);
  INFO("error=" << points.error << quads.error);
  REQUIRE(points.error.empty());
  REQUIRE(quads.error.empty());

  // Pixels of a pure colour: the discs, and the squares of nine pixels.
  const auto lit = [](const ReadbackImage& img) {
    std::array<int, 3> n{};
    for(int y = 0; y < img.height; y++)
      for(int x = 0; x < img.width; x++)
        for(int c = 0; c < 3; c++)
          n[c] += img.at(x, y)[c] > 150;
    return n;
  };
  const auto expected = lit(points.img);
  CAPTURE(expected[0], expected[1], expected[2]);
  for(int c = 0; c < 3; c++)
    REQUIRE(expected[c] > 200);
  const auto got = lit(quads.img);
  CAPTURE(got[0], got[1], got[2]);
  // Up to the pixels at the very edge.
  CHECK(differing(points.img, quads.img) < 40);
}

TEST_CASE(
    "Scene Editor: a node that moves uploads no mesh", "[gfx][threedim][scene_editor]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  bool skipped = false;
  std::string error;
  // Uploads so far: of the first scene, after moves, after one more shape.
  uint64_t first = 0, moved = 0, added = 0;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    const QString vs = dir.filePath("lights.vs"), fs = dir.filePath("lights.fs");
    for(auto [path, text] : {std::pair{vs, lights_vs}, std::pair{fs, lights_fs}})
    {
      QFile f{path};
      if(!f.open(QIODevice::WriteOnly) || f.write(text) <= 0)
      {
        error = "cannot write the shader";
        return;
      }
    }
    using namespace Gfx::SceneEditor;
    SceneData scene = SceneData::defaultScene();
    SceneBuilder builder;
    auto mailbox = std::make_shared<SceneMailbox>();
    mailbox->set(builder.buildWithInputs(scene));

    GfxPipeline p;
    auto ed = std::make_unique<Gfx::SceneEditor::Node>(mailbox);
    auto* edNode = ed.get();
    const int editor = p.addNode(std::move(ed));
    const int prep = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(editor < 0 || prep < 0 || raster < 0)
    {
      error = "node build failed: " + p.error();
      return;
    }
    p.wire(edNode->output[0], p.nodeSceneIn(prep, 0));
    p.wire(p.nodeGeometryOut(prep, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({32, 32});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      error = skipped ? std::string{} : p.error();
      return;
    }
    const auto uploads = [&]() -> uint64_t {
      p.render(4);
      for(auto& [rl, r] : p.node(raster)->renderedNodes)
        if(rl)
          return rl->registry().meshUploads();
      return 0;
    };
    first = uploads();
    for(int i = 0; i < 3; i++)
    {
      for(auto& n : scene.nodes)
        n.position += QVector3D{0.5f, 0.f, 0.f};
      mailbox->set(builder.buildWithInputs(scene));
      moved = uploads();
    }
    scene.add(NodeKind::Torus);
    mailbox->set(builder.buildWithInputs(scene));
    added = uploads();
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << error);
  REQUIRE(error.empty());
  REQUIRE(first > 0);
  CHECK(moved == first);
  CHECK(added > moved);
}
