// We construct the Instancer, wire a prototype mesh (so rebuild() publishes an
// instance_component) and a 100-mat4 (6400-byte) Transforms buffer, set
// Count=1,000,000, and assert the published instance_count is clamped to 100.
// Pure logic — no GPU needed; rebuild() only touches the Transforms buffer's
// byte_size, never the handle.

#include <Threedim/Instancer.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

namespace
{
const ossia::instance_component*
findInstance(const std::shared_ptr<ossia::scene_state>& st)
{
  if(!st || !st->roots || st->roots->empty())
    return nullptr;
  const auto& n0 = (*st->roots)[0];
  if(!n0 || !n0->children)
    return nullptr;
  for(const auto& p : *n0->children)
    if(const auto* inst = ossia::get_if<ossia::instance_component_ptr>(&p))
      if(*inst)
        return inst->get();
  return nullptr;
}
} // namespace

TEST_CASE(
    "Instancer clamps instance_count to the Transforms buffer capacity",
    "[threedim][instancer][f2]")
{
  Threedim::Instancer node;

  // Prototype scene: a single node carrying a mesh_component so findFirstMesh()
  // resolves a prototype and rebuild() emits an instance_component.
  {
    auto proto = std::make_shared<ossia::mesh_component>();
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(ossia::mesh_component_ptr(std::move(proto)));
    auto root = std::make_shared<ossia::scene_node>();
    root->children = std::move(children);
    auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
    roots->push_back(std::move(root));
    auto st = std::make_shared<ossia::scene_state>();
    st->roots = std::move(roots);
    node.inputs.scene_in.scene.state = std::move(st);
  }

  // Transforms buffer: 100 mat4 instances = 100 * 64 = 6400 bytes. The handle
  // just needs to be non-null; rebuild() only consults byte_size / byte_offset.
  int dummy = 0;
  node.inputs.transforms.buffer.handle = &dummy;
  node.inputs.transforms.buffer.byte_size = 6400;
  node.inputs.transforms.buffer.byte_offset = 0;

  node.inputs.format.value = Threedim::Instancer::Mat4;
  node.inputs.count.value = 1000000;

  node.rebuild();

  const ossia::instance_component* inst = findInstance(node.m_wrapped_state);
  REQUIRE(inst != nullptr);
  // 6400 bytes / 64 bytes-per-mat4 = 100 instances; NOT the raw 1,000,000.
  CHECK(inst->instance_count == 100u);
}

TEST_CASE(
    "Instancer leaves an in-capacity Count untouched",
    "[threedim][instancer][f2]")
{
  Threedim::Instancer node;
  {
    auto proto = std::make_shared<ossia::mesh_component>();
    auto children = std::make_shared<std::vector<ossia::scene_payload>>();
    children->push_back(ossia::mesh_component_ptr(std::move(proto)));
    auto root = std::make_shared<ossia::scene_node>();
    root->children = std::move(children);
    auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
    roots->push_back(std::move(root));
    auto st = std::make_shared<ossia::scene_state>();
    st->roots = std::move(roots);
    node.inputs.scene_in.scene.state = std::move(st);
  }

  int dummy = 0;
  node.inputs.transforms.buffer.handle = &dummy;
  node.inputs.transforms.buffer.byte_size = 6400; // room for 100 mat4
  node.inputs.transforms.buffer.byte_offset = 0;
  node.inputs.format.value = Threedim::Instancer::Mat4;
  node.inputs.count.value = 50; // well within capacity

  node.rebuild();

  const ossia::instance_component* inst = findInstance(node.m_wrapped_state);
  REQUIRE(inst != nullptr);
  CHECK(inst->instance_count == 50u);
}

TEST_CASE(
    "Instancer repeats all the primitives of the prototype",
    "[threedim][instancer]")
{
  Threedim::Instancer node;
  auto proto = std::make_shared<ossia::mesh_component>();
  for(int i = 0; i < 3; i++)
  {
    ossia::mesh_primitive p;
    p.stable_id = 100 + i;
    auto material = std::make_shared<ossia::material_component>();
    material->stable_id = 200 + i;
    p.material = std::move(material);
    proto->primitives.push_back(std::move(p));
  }
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::mesh_component_ptr(std::move(proto)));
  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::move(children);
  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{root});
  node.inputs.scene_in.scene.state = std::move(st);

  int dummy = 0;
  node.inputs.transforms.buffer.handle = &dummy;
  node.inputs.transforms.buffer.byte_size = 6400;
  node.inputs.format.value = Threedim::Instancer::Mat4;
  node.inputs.count.value = 50;

  std::vector<ossia::mesh_component_ptr> first;
  for(int pass = 0; pass < 2; pass++)
  {
    node.rebuild();
    std::vector<const ossia::instance_component*> found;
    for(const auto& p : *(*node.m_wrapped_state->roots)[0]->children)
      if(const auto* inst = ossia::get_if<ossia::instance_component_ptr>(&p))
        found.push_back(inst->get());
    REQUIRE(found.size() == 3u);
    for(int i = 0; i < 3; i++)
    {
      REQUIRE(found[i]->prototype->primitives.size() == 1u);
      CHECK(found[i]->prototype->primitives[0].stable_id == 100u + i);
      CHECK(found[i]->prototype->primitives[0].material->stable_id == 200u + i);
      CHECK(found[i]->instance_count == 50u);
      CHECK(found[i]->instance_transforms);
      // The renderer knows a mesh by its address
      if(pass == 0)
        first.push_back(found[i]->prototype);
      else
        CHECK(first[i] == found[i]->prototype);
    }
  }
}
