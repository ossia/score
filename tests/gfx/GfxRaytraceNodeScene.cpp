// RenderedRawRaytracePipelineNode behind the Scene Preprocessor.
//
// The preprocessor publishes ONE merged geometry: shared vertex and index
// buffers on the GPU, a draw command per mesh primitive, per-draw data in GPU
// buffers, and the scene's camera as the `camera` auxiliary. For a ray tracing
// consumer it also builds and publishes the scene's acceleration structure
// (`scene_tlas`): one instance per draw, with the draw's world transform and
// the draw's index as custom index. The node traces that structure and makes
// none of its own.
//
// A scene of two squares with two materials and a camera, through the real
// ScenePreprocessorNode into rtn-camera.rt, whose hit colour is the custom
// index: where each square is in the picture checks the world transforms,
// its colour the per-draw index. Then one square moves, which the
// preprocessor handles without publishing the geometry again.
// (test_gfx_raytrace_scene_* go further into what the preprocessor builds.)
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"
#include "GfxSceneSource.hpp"

#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/generators/catch_generators.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 64;
constexpr int H = 64;

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, ReadbackImage> img;
  ossia::flat_map<std::string, Stats> stats;
  // The mesh list the node traced, for identity only.
  ossia::flat_map<std::string, const void*> meshList;
};

// A square of half side `half` in the plane z = 0 of its own space, as the
// loaders publish a mesh: CPU buffers, one primitive, its material.
ossia::mesh_component_ptr squareMesh(
    float half, uint64_t stableId, ossia::material_component_ptr material)
{
  auto positions = std::make_shared<std::vector<float>>(std::vector<float>{
      -half, -half, 0.f, half, -half, 0.f, half, half, 0.f,
      -half, -half, 0.f, half, half, 0.f, -half, half, 0.f});
  auto indices
      = std::make_shared<std::vector<uint32_t>>(std::vector<uint32_t>{0, 1, 2, 3, 4, 5});

  const auto resource = [](auto owned, int64_t bytes, ossia::buffer_data::usage usage) {
    auto res = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(owned, owned->data());
    bd.byte_size = bytes;
    bd.usage_hint = usage;
    res->resource = bd;
    res->dirty_index = 1;
    return res;
  };

  ossia::mesh_primitive prim;
  prim.vertex_buffers.push_back(resource(
      positions, int64_t(positions->size() * sizeof(float)),
      ossia::buffer_data::usage::vertex_buffer));
  prim.index_buffer = resource(
      indices, int64_t(indices->size() * sizeof(uint32_t)),
      ossia::buffer_data::usage::index_buffer);
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.buffer_index = 0;
  a.byte_offset = 0;
  a.byte_stride = 12;
  a.rate = ossia::vertex_attribute::input_rate::per_vertex;
  prim.attributes.push_back(a);
  prim.topology = ossia::primitive_topology::triangles;
  prim.index_type = ossia::index_format::uint32;
  prim.vertex_count = 6;
  prim.index_count = 6;
  prim.bounds = ossia::compute_aabb_from_positions(positions->data(), 6);
  prim.stable_id = stableId;
  prim.material = std::move(material);

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;
  return mesh;
}

ossia::scene_node_ptr
placed(uint64_t id, float x, float y, float z, ossia::scene_payload what)
{
  ossia::scene_transform tr;
  tr.translation[0] = x;
  tr.translation[1] = y;
  tr.translation[2] = z;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  children->push_back(std::move(what));
  auto node = std::make_shared<ossia::scene_node>();
  node->id = ossia::scene_node_id{id};
  node->children = std::move(children);
  return node;
}

// What stays the same from one scene state to the next: the meshes and
// their materials. Only where the second square is changes.
struct World
{
  ossia::material_component_ptr materialA, materialB;
  ossia::mesh_component_ptr meshA, meshB;
  ossia::camera_component_ptr camera;

  World()
  {
    auto a = std::make_shared<ossia::material_component>();
    a->stable_id = 0xA11CE;
    a->tag = "rtn-a";
    auto b = std::make_shared<ossia::material_component>();
    b->stable_id = 0xB0B;
    b->tag = "rtn-b";
    materialA = a;
    materialB = b;
    meshA = squareMesh(0.5f, 0x5A0001u, materialA);
    meshB = squareMesh(0.25f, 0x5A0002u, materialB);
    camera = std::make_shared<ossia::camera_component>();
  }

  // The large square at (-1, 0), the small one at (bx, by), the camera five
  // units in front of the origin.
  std::shared_ptr<ossia::scene_state> state(float bx, float by, int64_t version) const
  {
    auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
    roots->push_back(placed(0x101, -1.f, 0.f, 0.f, meshA));
    roots->push_back(placed(0x102, bx, by, 0.f, meshB));
    roots->push_back(placed(0x103, 0.f, 0.f, 5.f, camera));
    auto st = std::make_shared<ossia::scene_state>();
    st->active_camera_id = ossia::scene_node_id{0x103};
    st->roots = std::move(roots);
    st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
        std::vector<ossia::material_component_ptr>{materialA, materialB});
    st->version = version;
    st->dirty_index = version;
    return st;
  }
};

Out run()
{
  Out out;
  watchRetireQueues();
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const World world;
    auto scene = std::make_unique<scene::StaticSceneNode>(world.state(1.2f, 0.8f, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rtn-camera.rt"));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }

    const auto grab = [&](const std::string& name) {
      out.img[name] = p.readback(sink);
      out.stats[name] = rtStats(*p.isf(node));
      if(auto* r = rtRenderer(*p.isf(node)))
        out.meshList[name] = r->geometry.meshes.get();
    };

    p.render(5);
    grab("first");

    // The small square moves down: same meshes, same materials, another
    // transform.
    sceneNode->state = world.state(1.2f, -0.8f, 2);
    p.render(3);
    grab("moved");

    // And the large one, to the right of the centre.
    {
      auto st = world.state(1.2f, -0.8f, 3);
      auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(*st->roots);
      (*roots)[0] = placed(0x101, 0.25f, 0.f, 0.f, world.meshA);
      st->roots = std::move(roots);
      sceneNode->state = std::move(st);
    }
    p.render(3);
    grab("both-moved");
  });
  return out;
}

const Out& scene()
{
  static const Out out = run();
  return out;
}

const Out& required()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const Out& out = scene();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  return out;
}

const ReadbackImage& image(const Out& out, const char* name)
{
  const auto it = out.img.find(name);
  REQUIRE(it != out.img.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  INFO("refusal: " << out.stats.at(name).refusal);
  REQUIRE(out.stats.at(name).refusal.empty());
  return it->second;
}

// The 45 degree camera at (0, 0, 5) sees x and y in [-2.07, 2.07] of the
// plane z = 0: world (x, y) is pixel (32 + 15.45 x, 32 - 15.45 y).
struct Px
{
  int x, y;
};

// The colour all of `inside` share, which must be red or green.
RGBA squareColour(const ReadbackImage& img, std::initializer_list<Px> inside)
{
  const RGBA first = pixel(img, inside.begin()->x, inside.begin()->y);
  for(const auto& p : inside)
  {
    const RGBA got = pixel(img, p.x, p.y);
    INFO("pixel (" << p.x << ", " << p.y << "): got " << str(got) << ", expected "
                   << str(first));
    CHECK(close(got, first));
  }
  INFO("the square is " << str(first));
  CHECK((close(first, kRed) || close(first, kGreen)));
  return first;
}

void checkMiss(const ReadbackImage& img, std::initializer_list<Px> outside)
{
  for(const auto& p : outside)
  {
    const RGBA got = pixel(img, p.x, p.y);
    INFO("pixel (" << p.x << ", " << p.y << "): got " << str(got)
                   << ", expected the miss colour");
    CHECK(close(got, kMiss));
  }
}
}

TEST_CASE(
    "ray tracing node behind the Scene Preprocessor: one instance per draw of the "
    "published structure",
    "[gfx][rt][node][scene][vulkan]")
{
  const Out& out = required();
  const auto& img = image(out, "first");

  // The large square at (-1, 0): pixels 8.8 to 24.3 by 24.3 to 39.7.
  const RGBA a = squareColour(img, {{16, 32}, {11, 26}, {22, 38}, {11, 38}, {22, 26}});
  // The small one at (1.2, 0.8): pixels 46.7 to 54.4 by 15.8 to 23.5.
  const RGBA b = squareColour(img, {{50, 19}, {48, 17}, {52, 22}});
  // Two draws, two custom indices.
  CHECK_FALSE(close(a, b));
  // Nothing at the centre (both squares are transformed away from where
  // their vertices are), nor at the mirror images.
  checkMiss(img, {{32, 32}, {47, 32}, {50, 44}, {13, 19}, {13, 44}, {4, 4}, {60, 60},
                  {16, 20}, {16, 44}, {28, 32}});

  const Stats& st = out.stats.at("first");
  // The structure is the preprocessor's: the node copied and built nothing.
  CHECK(st.publishedStructures == 1);
  CHECK(st.blasCount == 0);
  CHECK(st.gpuCopies == 0);
  CHECK(st.cpuUploads == 0);
  CHECK(st.skippedTraces == 0);
}

TEST_CASE(
    "ray tracing node behind the Scene Preprocessor: a draw's transform changes",
    "[gfx][rt][node][scene][vulkan]")
{
  const Out& out = required();
  const auto& first = image(out, "first");
  const RGBA a = squareColour(first, {{16, 32}});
  const RGBA b = squareColour(first, {{50, 19}});

  // The small square at (1.2, -0.8): pixels 46.7 to 54.4 by 40.5 to 48.2.
  const auto& moved = image(out, "moved");
  CHECK(close(squareColour(moved, {{50, 44}, {48, 42}, {52, 47}}), b));
  CHECK(close(squareColour(moved, {{16, 32}, {11, 26}, {22, 38}}), a));
  checkMiss(moved, {{50, 19}, {48, 17}, {32, 32}, {13, 44}});

  // The large one at (0.25, 0): pixels 28.1 to 43.6 by 24.3 to 39.7.
  const auto& both = image(out, "both-moved");
  CHECK(close(squareColour(both, {{36, 32}, {30, 26}, {42, 38}}), a));
  CHECK(close(squareColour(both, {{50, 44}}), b));
  checkMiss(both, {{16, 32}, {11, 26}, {22, 38}, {50, 19}, {26, 32}, {46, 32}});

  // The preprocessor did not publish its geometry again for a transform: it
  // rebuilt the top level behind what it had published.
  INFO("mesh lists: " << out.meshList.at("first") << ", " << out.meshList.at("moved")
                      << ", " << out.meshList.at("both-moved"));
  CHECK(out.meshList.at("first") == out.meshList.at("moved"));
  CHECK(out.meshList.at("moved") == out.meshList.at("both-moved"));
  CHECK(out.stats.at("both-moved").publishedStructures == 1);
  CHECK(out.stats.at("both-moved").skippedTraces == 0);
}

TEST_CASE(
    "ray tracing node behind the Scene Preprocessor: nothing is left in a retire queue",
    "[gfx][rt][node][scene][vulkan]")
{
  required();
  CHECK(leakedObjects().load() == 0);
}
