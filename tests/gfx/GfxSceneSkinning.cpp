// Pins skinning data through the Scene Preprocessor, the inputs
// classic_pbr_skinned.frag reads: a mesh carrying JOINTS_0 / WEIGHTS_0 and a
// skin reaches a raw raster as joints_0 (uvec4) / weights_0 (vec4) vertex
// attributes, with a `joint_matrices` auxiliary holding every skeleton's
// joint matrices and per_draws[].skeleton_offset pointing at the draw's first
// one. Without them the pipeline is refused for missing required inputs.
//
// Scene: two skeletons. S0 = {j0 identity, j1 child of j0 translated +1 in x};
// S1 = {j0 translated +1 in x}. Quad A (upper left) is weighted to S0.j1,
// quad B (lower left) to S1.j0, so both land on the right half; reading S0.j0
// for B (ignoring the skeleton offset) would leave B on the left.
//
// The same scene is also published with scene_state.skeletons empty (a
// producer that lists no skeletons): the skins the meshes reference are
// packed anyway. And with scene_state.skeletons holding copies of the meshes'
// skeletons, posed differently (what AnimationPlayer publishes): the copy with
// the same joint node ids is the one used.
//
// Also pins the integer fallback of an optional vertex input: a uvec4 input
// declared REQUIRED:false with a DEFAULT reads that DEFAULT when the upstream
// geometry has no such attribute.
#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <vector>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64;

QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

template <typename T>
std::shared_ptr<ossia::buffer_resource> cpuBuffer(std::vector<T> data)
{
  auto vec = std::make_shared<std::vector<T>>(std::move(data));
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(vec, vec->data());
  bd.byte_size = int64_t(vec->size() * sizeof(T));
  bd.usage_hint = ossia::buffer_data::usage::vertex_buffer;
  auto br = std::make_shared<ossia::buffer_resource>();
  br->resource = std::move(bd);
  br->dirty_index = 1;
  return br;
}

void addAttribute(
    ossia::mesh_primitive& prim, ossia::attribute_semantic sem,
    ossia::vertex_format fmt, uint32_t stride)
{
  ossia::vertex_attribute a;
  a.semantic = sem;
  a.format = fmt;
  a.buffer_index = (uint32_t)prim.attributes.size();
  a.byte_offset = 0;
  a.byte_stride = stride;
  a.rate = ossia::vertex_attribute::input_rate::per_vertex;
  prim.attributes.push_back(a);
}

// Quad over x in [-0.9, -0.1], y in [y0, y1]; every vertex fully weighted to
// `joint` when `skin` is set. After `empty` vertices that draw nothing.
ossia::mesh_component_ptr quad(
    float y0, float y1, uint64_t id, ossia::skeleton_component_ptr skin,
    uint32_t joint, uint32_t empty = 0)
{
  const float x0 = -0.9f, x1 = -0.1f;
  ossia::mesh_primitive prim;
  std::vector<float> positions(std::size_t(empty) * 3);
  positions.insert(
      positions.end(),
      {x0, y0, 0, x1, y0, 0, x1, y1, 0, x0, y0, 0, x1, y1, 0, x0, y1, 0});
  prim.vertex_buffers.push_back(cpuBuffer(std::move(positions)));
  addAttribute(
      prim, ossia::attribute_semantic::position, ossia::vertex_format::float3, 12);
  if(skin)
  {
    std::vector<uint32_t> joints(std::size_t(empty) * 4);
    std::vector<float> weights(std::size_t(empty) * 4);
    for(int v = 0; v < 6; ++v)
    {
      joints.insert(joints.end(), {joint, 0u, 0u, 0u});
      weights.insert(weights.end(), {1.f, 0.f, 0.f, 0.f});
    }
    prim.vertex_buffers.push_back(cpuBuffer(std::move(joints)));
    addAttribute(
        prim, ossia::attribute_semantic::joints0, ossia::vertex_format::uint32x4, 16);
    prim.vertex_buffers.push_back(cpuBuffer(std::move(weights)));
    addAttribute(
        prim, ossia::attribute_semantic::weights0, ossia::vertex_format::float4, 16);
  }
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = empty + 6;
  prim.stable_id = id;
  prim.bounds = {{x0, y0, 0.f}, {x1, y1, 0.f}};

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->skin = std::move(skin);
  mesh->dirty_index = 1;
  return mesh;
}

std::shared_ptr<ossia::skeleton_component>
skeleton(std::vector<std::pair<int, float>> parentAndX, uint64_t firstNodeId)
{
  auto sk = std::make_shared<ossia::skeleton_component>();
  for(auto [parent, x] : parentAndX)
  {
    ossia::skeleton_joint j;
    j.parent_index = parent;
    j.translation[0] = x;
    sk->joints.push_back(j);
    sk->joint_node_ids.push_back(ossia::scene_node_id{firstNodeId++});
  }
  sk->dirty_index = 1;
  return sk;
}

enum class Skins
{
  None,
  Listed,
  Unlisted,
  PosedCopies
};

std::shared_ptr<ossia::scene_state> makeState(Skins mode)
{
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  auto skeletons = std::make_shared<std::vector<ossia::skeleton_component_ptr>>();
  if(mode == Skins::PosedCopies)
  {
    auto s0 = skeleton({{-1, 0.f}, {0, 0.f}}, 100);
    auto s1 = skeleton({{-1, 0.f}}, 200);
    skeletons->push_back(skeleton({{-1, 0.f}, {0, 1.f}}, 100));
    skeletons->push_back(skeleton({{-1, 1.f}}, 200));
    children->push_back(quad(0.1f, 0.9f, 0xE2A11u, s0, 1));
    children->push_back(quad(-0.9f, -0.1f, 0xE2B22u, s1, 0));
  }
  else if(mode != Skins::None)
  {
    auto s0 = skeleton({{-1, 0.f}, {0, 1.f}}, 100);
    auto s1 = skeleton({{-1, 1.f}}, 200);
    if(mode == Skins::Listed)
    {
      skeletons->push_back(s0);
      skeletons->push_back(s1);
    }
    children->push_back(quad(0.1f, 0.9f, 0xE2A11u, s0, 1));
    children->push_back(quad(-0.9f, -0.1f, 0xE2B22u, s1, 0));
  }
  else
  {
    children->push_back(quad(-0.9f, 0.9f, 0xE2C33u, nullptr, 0));
  }
  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(root));

  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  st->skeletons = std::move(skeletons);
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

struct Shot
{
  bool skipped{};
  std::string err;
  ReadbackImage img;
};

Shot render(score::gfx::GraphicsApi api, Skins skins, const char* shader)
{
  Shot s;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int source
        = p.addNode(std::make_unique<scene::StaticSceneNode>(makeState(skins)));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(
        corpus((std::string{shader} + ".vs").c_str()),
        corpus((std::string{shader} + ".fs").c_str()));
    if(source < 0 || flat < 0 || raster < 0)
    {
      s.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      s.skipped = p.skipped();
      s.err = s.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    s.img = p.readback(sink);
    if(!s.img.valid())
      s.err = "readback failed";
  });
  return s;
}

bool green(const std::array<uint8_t, 4>& px)
{
  return px[0] < 40 && px[1] > 215 && px[2] < 40;
}
bool dark(const std::array<uint8_t, 4>& px)
{
  return px[0] < 40 && px[1] < 40 && px[2] < 40;
}
}

TEST_CASE(
    "a skinned scene mesh is deformed by its skeleton through the Scene "
    "Preprocessor",
    "[gfx][scene][skinning]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto skins = GENERATE(Skins::Listed, Skins::Unlisted, Skins::PosedCopies);
  CAPTURE(backend_name(api), int(skins));

  const Shot s = render(api, skins, "rr-scene-skin");
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.err);
  REQUIRE(s.err.empty());

  const auto upLeft = s.img.at(kSize / 4, kSize / 4);
  const auto upRight = s.img.at(3 * kSize / 4, kSize / 4);
  const auto lowLeft = s.img.at(kSize / 4, 3 * kSize / 4);
  const auto lowRight = s.img.at(3 * kSize / 4, 3 * kSize / 4);
  CAPTURE(int(upLeft[1]), int(upRight[1]), int(lowLeft[1]), int(lowRight[1]));
  CHECK(dark(upLeft));
  CHECK(dark(lowLeft));
  CHECK(green(upRight));
  CHECK(green(lowRight));
}

// Two Scene Preprocessors of one output share the slabs of the meshes and have
// a stream of joints and weights each: the one that does not allocate the slab
// of a mesh writes its joints too.
TEST_CASE(
    "a skinned mesh added to a scene two Scene Preprocessors draw is deformed by both",
    "[gfx][scene][skinning]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  bool skipped = false;
  std::string err;
  ReadbackImage before, after;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const auto all = makeState(Skins::Listed);
    // The first of its two meshes.
    const auto first = [&] {
      auto st = std::make_shared<ossia::scene_state>(*all);
      auto root = std::make_shared<ossia::scene_node>(*all->roots->front());
      auto children = std::make_shared<std::vector<ossia::scene_payload>>();
      children->push_back(root->children->front());
      root->children = std::move(children);
      auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
      roots->push_back(std::move(root));
      st->roots = std::move(roots);
      return st;
    }();
    all->version = 2;
    all->dirty_index = 2;

    auto sourceNode = std::make_unique<scene::StaticSceneNode>(first);
    auto* scene = sourceNode.get();
    const int source = p.addNode(std::move(sourceNode));
    const int mix = p.addIsf(corpus("isf-mix-two.fs"));
    if(source < 0 || mix < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    for(int i = 0; i < 2; ++i)
    {
      const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
      const int raster
          = p.addRaster(corpus("rr-scene-skin.vs"), corpus("rr-scene-skin.fs"));
      if(flat < 0 || raster < 0)
      {
        err = "chain build failed: " + p.error();
        return;
      }
      p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
      p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
      p.wire(p.imageOut(raster, 0), p.imageIn(mix, i));
    }
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(mix, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    before = p.readback(sink);
    scene->state = all;
    p.render(4);
    after = p.readback(sink);
    if(!before.valid() || !after.valid())
      err = "readback failed";
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());

  // One mesh on the right half, then two, where both preprocessors put them.
  const int left = kSize / 4, right = 3 * kSize / 4;
  // Which quarter holds the first one depends on where the backend's y points.
  const bool up = green(before.at(right, left));
  CHECK(green(before.at(right, up ? left : right)));
  CHECK(dark(before.at(right, up ? right : left)));
  CHECK(green(after.at(right, left)));
  CHECK(green(after.at(right, right)));
  CHECK(dark(after.at(left, left)));
  CHECK(dark(after.at(left, right)));
}

TEST_CASE(
    "an optional integer vertex input reads its DEFAULT when the geometry lacks it",
    "[gfx][scene][vertex-fallback]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Shot s = render(api, Skins::None, "rr-scene-int-fallback");
  if(s.skipped)
    SKIP("backend unavailable");
  INFO("error=" << s.err);
  REQUIRE(s.err.empty());

  const auto left = s.img.at(kSize / 4, kSize / 2);
  const auto right = s.img.at(3 * kSize / 4, kSize / 2);
  CAPTURE(int(left[0]), int(left[1]), int(left[2]));
  CHECK(green(left));
  CHECK(dark(right));
}

// The joints and weights are in a buffer beside the mesh arena, one per vertex of
// it: a mesh that makes the arena larger takes it along.
TEST_CASE(
    "skinned meshes stay deformed when the vertices of the scene outgrow the arena",
    "[gfx][scene][skinning][mesh-growth]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  constexpr const char* kStart = "SCORE_GFX_MESH_ARENA_VERTICES";
  qputenv(kStart, "8192");
  struct Restore
  {
    ~Restore() { qunsetenv(kStart); }
  } restore;

  bool skipped = false;
  std::string err;
  std::vector<ReadbackImage> images;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const auto all = makeState(Skins::Listed);
    const auto quads = *all->roots->front()->children;
    const auto with = [&](std::vector<ossia::scene_payload> payloads, int64_t version) {
      auto st = std::make_shared<ossia::scene_state>(*all);
      auto root = std::make_shared<ossia::scene_node>();
      root->children
          = std::make_shared<std::vector<ossia::scene_payload>>(std::move(payloads));
      st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
          std::vector<ossia::scene_node_ptr>{std::move(root)});
      st->version = version;
      st->dirty_index = version;
      return st;
    };
    const auto large
        = quad(-0.9f, -0.1f, 0xE2D44u, all->skeletons->back(), 0, 9000);

    auto sourceNode = std::make_unique<scene::StaticSceneNode>(with({quads[0]}, 1));
    auto* scene = sourceNode.get();
    const int source = p.addNode(std::move(sourceNode));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster
        = p.addRaster(corpus("rr-scene-skin.vs"), corpus("rr-scene-skin.fs"));
    if(source < 0 || flat < 0 || raster < 0)
    {
      err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(source, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      skipped = p.skipped();
      err = skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    images.push_back(p.readback(sink));
    scene->state = with({quads[0], large}, 2);
    p.render(1);
    images.push_back(p.readback(sink));
    p.render(6);
    images.push_back(p.readback(sink));
    // Without the first quad, whose place the large mesh takes.
    scene->state = with({large}, 3);
    for(int i = 0; i < 310; i++)
    {
      p.render(1);
      images.push_back(p.readback(sink));
    }
  });
  if(skipped)
    SKIP("backend unavailable");
  INFO("error=" << err);
  REQUIRE(err.empty());
  REQUIRE(images.size() == 313);

  // The two halves, from the one of the quad that is there from the start.
  REQUIRE(images[0].valid());
  const int still
      = green(images[0].at(3 * kSize / 4, kSize / 4)) ? kSize / 4 : 3 * kSize / 4;
  for(std::size_t i = 0; i < images.size(); i++)
  {
    CAPTURE(i);
    REQUIRE(images[i].valid());
    CHECK(dark(images[i].at(kSize / 4, still)));
    CHECK(green(images[i].at(3 * kSize / 4, still)) == (i < 3));
    CHECK(dark(images[i].at(kSize / 4, kSize - still)));
    CHECK(green(images[i].at(3 * kSize / 4, kSize - still)) == (i > 0));
  }
}
