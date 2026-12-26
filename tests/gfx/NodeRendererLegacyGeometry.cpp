// A scene published to a node also gives it the first mesh it holds, for
// renderers that only read `geometry`. Producers publish their scene every
// frame, so that mesh is found again only when the scene changed: the same
// state at the same version, published again, is not walked again.
//
// CPU only: the renderer runs on a RenderList without a device.

#include "GfxCpuRenderList.hpp"

#include <Gfx/Graph/MergeGeometriesNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace score::gfx;

namespace
{
ossia::geometry_spec makeMesh(int vertices)
{
  ossia::geometry g;
  g.vertices = vertices;
  ossia::geometry_spec spec;
  spec.meshes = std::make_shared<ossia::mesh_list>();
  spec.meshes->meshes.push_back(std::move(g));
  spec.filters = std::make_shared<ossia::geometry_filter_list>();
  return spec;
}

// root -> group -> mesh, as an importer lays a placement out.
std::shared_ptr<const std::vector<ossia::scene_node_ptr>>
makeRoots(const ossia::geometry_spec& geom)
{
  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->legacy_geometry = geom;
  auto group = std::make_shared<ossia::scene_node>();
  group->children = std::make_shared<const std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{ossia::mesh_component_ptr(std::move(mesh))});
  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::make_shared<const std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{ossia::scene_node_ptr(std::move(group))});
  return std::make_shared<const std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{std::move(root)});
}

std::shared_ptr<ossia::scene_state> makeState(const ossia::geometry_spec& geom)
{
  auto state = std::make_shared<ossia::scene_state>();
  state->roots = makeRoots(geom);
  state->version = 1;
  return state;
}

// Change an existing state in place, as halp-style producers do.
void replaceMesh(ossia::scene_state& state, const ossia::geometry_spec& geom)
{
  state.roots = makeRoots(geom);
}
}

TEST_CASE(
    "A node finds the first mesh of a scene again only when the scene changed",
    "[gfx][scene]")
{
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;
  const int key{};

  const auto a = makeMesh(3), b = makeMesh(6), c = makeMesh(9);
  auto state = makeState(a);
  r.process(0, ossia::scene_spec{state}, &key);
  CHECK(r.geometry == a);

  SECTION("a new version of the same state is walked again")
  {
    replaceMesh(*state, b);
    state->version++;
    r.process(0, ossia::scene_spec{state}, &key);
    CHECK(r.geometry == b);
  }

  SECTION("the same state at the same version is not walked again")
  {
    // A producer must bump the version when it changes its scene: without
    // it, the change is not seen.
    replaceMesh(*state, b);
    r.process(0, ossia::scene_spec{state}, &key);
    CHECK(r.geometry == a);
  }

  SECTION("a different state at the same version is walked")
  {
    auto other = makeState(c);
    r.process(0, ossia::scene_spec{other}, &key);
    CHECK(r.geometry == c);
  }

  SECTION("republishing restores this input's mesh after another input's")
  {
    const int otherKey{};
    r.process(0, ossia::scene_spec{makeState(c)}, &otherKey);
    CHECK(r.geometry == c);
    r.process(0, ossia::scene_spec{state}, &key);
    CHECK(r.geometry == a);
  }

  SECTION("an input whose scene lost its mesh does not bring it back")
  {
    // This input's scene stops holding a mesh, another input publishes one,
    // then this input publishes its unchanged scene again: the cache hit must
    // not hand back the mesh it held before.
    state->roots = std::make_shared<const std::vector<ossia::scene_node_ptr>>();
    state->version++;
    r.process(0, ossia::scene_spec{state}, &key);
    const int otherKey{};
    r.process(0, ossia::scene_spec{makeState(c)}, &otherKey);
    CHECK(r.geometry == c);
    r.process(0, ossia::scene_spec{state}, &key);
    CHECK(r.geometry == c);
  }

  SECTION("a scene without meshes leaves the geometry, every time")
  {
    auto empty = std::make_shared<ossia::scene_state>();
    empty->roots = std::make_shared<const std::vector<ossia::scene_node_ptr>>();
    empty->version = 1;
    const int emptyKey{};
    r.process(0, ossia::scene_spec{empty}, &emptyKey);
    r.process(0, ossia::scene_spec{empty}, &emptyKey);
    CHECK(r.geometry == a);
  }
}

// A geometry published to a node is wrapped into a scene for scene-aware
// consumers, which cache each input by state and version. A producer that
// keeps its mesh_list and swaps GPU handles in place (the CSF fast path)
// flags the buffers dirty: the wrapper must then be a new state, or those
// consumers keep reading the released buffer. A producer that leaves its marks
// on (the Scene Preprocessor) does not get a new wrapper in every frame.
TEST_CASE(
    "A geometry whose buffers are dirty is wrapped into a new scene state",
    "[gfx][scene]")
{
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;
  const int key{};
  const NodeRenderer::PortSourceKey port{0, &key};

  int handleA{}, handleB{};
  auto spec = makeMesh(3);
  auto& mesh = spec.meshes->meshes[0];
  mesh.buffers.push_back(
      {.data = ossia::geometry::gpu_buffer{.handle = &handleA, .byte_size = 64}});

  r.process(0, spec, &key);
  REQUIRE(r.m_portScenes.find(port) != r.m_portScenes.end());
  const auto first = r.m_portScenes[port].state;
  REQUIRE(first);

  SECTION("the same clean geometry keeps its wrapper")
  {
    r.process(0, spec, &key);
    CHECK(r.m_portScenes[port].state == first);
  }

  SECTION("a handle swapped in place gives a new wrapper")
  {
    auto& buf = mesh.buffers[0];
    ossia::get<ossia::geometry::gpu_buffer>(buf.data).handle = &handleB;
    buf.dirty = true;
    r.geometryChanged = false;
    r.process(0, spec, &key);
    const auto second = r.m_portScenes[port].state;
    CHECK(second != first);
    CHECK(r.geometryChanged);
    CHECK(ossia::extract_first_geometry(r.m_portScenes[port]) == spec);

    // The mark stays on, the buffer is the one just wrapped: the same state,
    // for as many frames as it is published.
    for(int frame = 0; frame < 3; ++frame)
    {
      r.geometryChanged = false;
      r.process(0, spec, &key);
      CHECK(r.m_portScenes[port].state == second);
      CHECK(r.geometryChanged);
    }

    // And one more swap is seen under a mark that was never taken off.
    ossia::get<ossia::geometry::gpu_buffer>(buf.data).handle = &handleA;
    r.process(0, spec, &key);
    CHECK(r.m_portScenes[port].state != second);
  }

  SECTION("another count under a marked buffer gives a new wrapper")
  {
    mesh.buffers[0].dirty = true;
    mesh.vertices = 6;
    r.process(0, spec, &key);
    CHECK(r.m_portScenes[port].state != first);
  }

  SECTION("bytes marked as changed on the CPU give a new wrapper")
  {
    mesh.buffers[0]
        = {.data = ossia::geometry::cpu_buffer{std::make_shared<int>(1), sizeof(int)},
           .dirty = true};
    r.process(0, spec, &key);
    const auto second = r.m_portScenes[port].state;
    CHECK(second != first);
    r.process(0, spec, &key);
    CHECK(r.m_portScenes[port].state != second);
  }
}
