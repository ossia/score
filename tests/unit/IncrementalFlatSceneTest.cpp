// UNIT — IncrementalFlatScene (Gfx/Graph/SceneGPUState.{hpp,cpp}).
//
// The Scene Preprocessor receives one scene per producer (an imported asset,
// a camera, a light, an environment) and flattens their merge. Walking the
// merge is O(nodes of every input); IncrementalFlatScene walks an input only
// when that input changed. Pinned here, on plain ossia::scene_spec data:
//  - what it composes is what flattenScene makes of the merged scene, for
//    every kind of payload and through every kind of change;
//  - an input that did not change is not walked again;
//  - a change of cameras, lights with their own slot, transforms or scene-wide
//    settings leaves the draws alone (Change::Lightweight), unless the camera
//    moved past blended draws, whose order is part of the draws.
//  - an input that draws and only moved (the transform a producer wraps its
//    scene in) keeps its draws and takes new world matrices
//    (Change::Transforms), unless which entries exist or their order follows
//    the matrices.

#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QVector3D>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

using namespace score::gfx;
using Change = IncrementalFlatScene::Change;

namespace
{
using payloads = std::vector<ossia::scene_payload>;

std::shared_ptr<ossia::scene_node> makeNode(uint64_t id, payloads children)
{
  auto n = std::make_shared<ossia::scene_node>();
  n->id.value = id;
  n->children = std::make_shared<const payloads>(std::move(children));
  return n;
}

ossia::scene_transform translation(float x, float y, float z)
{
  ossia::scene_transform t;
  t.translation[0] = x;
  t.translation[1] = y;
  t.translation[2] = z;
  return t;
}

// A transform a producer holds a RawTransform slot for.
ossia::scene_transform slotted(float x, float y, float z, uint32_t slot)
{
  auto t = translation(x, y, z);
  t.raw_slot.arena = 1;
  t.raw_slot.size = sizeof(float) * 16;
  t.raw_slot.offset = slot * t.raw_slot.size;
  t.raw_slot.internal_index = slot;
  return t;
}

ossia::mesh_primitive
triangle(uint64_t stable_id, ossia::material_component_ptr material = {})
{
  auto verts = std::make_shared<std::vector<float>>(
      std::vector<float>{0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f});
  auto br = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(verts, verts->data());
  bd.byte_size = (int64_t)(verts->size() * sizeof(float));
  br->resource = bd;

  ossia::mesh_primitive prim;
  prim.vertex_buffers.push_back(br);
  prim.vertex_count = 3;
  prim.stable_id = stable_id;
  prim.material = std::move(material);
  ossia::vertex_attribute pos;
  pos.semantic = ossia::attribute_semantic::position;
  pos.format = ossia::vertex_format::float3;
  pos.byte_stride = 12;
  prim.attributes.push_back(pos);
  return prim;
}

std::shared_ptr<ossia::mesh_component>
mesh(uint64_t stable_id, ossia::material_component_ptr material = {})
{
  auto mc = std::make_shared<ossia::mesh_component>();
  mc->primitives.push_back(triangle(stable_id, std::move(material)));
  return mc;
}

std::shared_ptr<ossia::material_component>
material(uint64_t id, ossia::alpha_mode alpha = ossia::alpha_mode::opaque_)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = id;
  m->alpha = alpha;
  return m;
}

// With a slot, a light a producer keeps in the RawLight arena; without, one
// that came with a file.
std::shared_ptr<ossia::light_component> light(int slot = -1)
{
  auto l = std::make_shared<ossia::light_component>();
  if(slot >= 0)
  {
    l->raw_slot.arena = 2;
    l->raw_slot.size = sizeof(RawLightData);
    l->raw_slot.offset = uint32_t(slot) * sizeof(RawLightData);
    l->raw_slot.internal_index = uint32_t(slot);
  }
  return l;
}

std::shared_ptr<ossia::scene_state> state(
    std::vector<ossia::scene_node_ptr> roots,
    std::vector<ossia::material_component_ptr> materials = {})
{
  auto st = std::make_shared<ossia::scene_state>();
  st->roots
      = std::make_shared<const std::vector<ossia::scene_node_ptr>>(std::move(roots));
  if(!materials.empty())
    st->materials = std::make_shared<const std::vector<ossia::material_component_ptr>>(
        std::move(materials));
  st->version = 1;
  return st;
}

void setRoots(ossia::scene_state& st, std::vector<ossia::scene_node_ptr> roots)
{
  st.roots
      = std::make_shared<const std::vector<ossia::scene_node_ptr>>(std::move(roots));
}

// A camera producer's scene: one node holding its transform and camera, which
// it names as the active one.
constexpr uint64_t kCameraNode = 900;
std::vector<ossia::scene_node_ptr>
cameraRoots(float x, float y, float z, ossia::camera_component_ptr cam)
{
  return {makeNode(
      kCameraNode,
      {ossia::scene_payload{slotted(x, y, z, 7)}, ossia::scene_payload{std::move(cam)}})};
}

std::shared_ptr<ossia::scene_state> cameraState(float x, float y, float z)
{
  auto st = state(cameraRoots(x, y, z, std::make_shared<ossia::camera_component>()));
  st->active_camera_id.value = kCameraNode;
  return st;
}

void moveCamera(ossia::scene_state& st, float x, float y, float z)
{
  auto cam = ossia::get<ossia::camera_component_ptr>((*st.roots->front()->children)[1]);
  setRoots(st, cameraRoots(x, y, z, std::move(cam)));
  st.version++;
}

// The scenes of a Scene Preprocessor's inputs, and what NodeRenderer makes of
// them: their merge.
struct Inputs
{
  std::vector<ossia::scene_spec> specs;

  explicit Inputs(std::vector<std::shared_ptr<ossia::scene_state>> states)
  {
    for(auto& st : states)
      specs.push_back(ossia::scene_spec{std::move(st)});
  }

  ossia::scene_spec merged() const
  {
    return ossia::merge_scenes(std::span<const ossia::scene_spec>{specs});
  }

  Change update(IncrementalFlatScene& inc) const
  {
    std::vector<const ossia::scene_spec*> ptrs;
    for(const auto& s : specs)
      ptrs.push_back(&s);
    return inc.update(ptrs, merged(), nullptr);
  }

  // What the preprocessor flattened before it had IncrementalFlatScene.
  FlatScene reference() const
  {
    FlatScene fs;
    flattenScene(withoutHiddenDrawables(merged()), fs, 1.f);
    return fs;
  }
};

bool sameMatrix(const QMatrix4x4& a, const QMatrix4x4& b)
{
  return std::memcmp(a.constData(), b.constData(), 16 * sizeof(float)) == 0;
}

void requireSame(const FlatScene& got, const FlatScene& want)
{
  REQUIRE(got.draws.size() == want.draws.size());
  for(std::size_t i = 0; i < got.draws.size(); ++i)
  {
    CAPTURE(i);
    const auto& a = got.draws[i];
    const auto& b = want.draws[i];
    CHECK(a.stable_id == b.stable_id);
    CHECK(sameMatrix(a.worldTransform, b.worldTransform));
    CHECK(a.material == b.material);
    CHECK(a.skin == b.skin);
    CHECK(a.materialIndex == b.materialIndex);
    CHECK(a.skinIndex == b.skinIndex);
    CHECK(a.transform_slot == b.transform_slot);
    REQUIRE(a.mesh);
    CHECK(a.mesh->vertices == b.mesh->vertices);
  }

  CHECK(got.lightArenaSlots == want.lightArenaSlots);
  REQUIRE(got.loaderLights.size() == want.loaderLights.size());
  for(std::size_t i = 0; i < got.loaderLights.size(); ++i)
  {
    CAPTURE(i);
    CHECK(got.loaderLights[i].light == want.loaderLights[i].light);
    CHECK(got.loaderLights[i].index == want.loaderLights[i].index);
    CHECK(sameMatrix(
        got.loaderLights[i].worldTransform, want.loaderLights[i].worldTransform));
  }

  REQUIRE(got.materials.size() == want.materials.size());
  REQUIRE(got.material_extensions.size() == want.material_extensions.size());
  if(!got.materials.empty())
    CHECK(
        std::memcmp(
            got.materials.data(), want.materials.data(),
            got.materials.size() * sizeof(MaterialGPU))
        == 0);

  REQUIRE(got.skins.size() == want.skins.size());
  for(std::size_t i = 0; i < got.skins.size(); ++i)
    CHECK(got.skins[i].joint_matrices == want.skins[i].joint_matrices);

  REQUIRE(got.worldTransforms.size() == want.worldTransforms.size());
  for(std::size_t i = 0; i < got.worldTransforms.size(); ++i)
  {
    CAPTURE(i);
    CHECK(got.worldTransforms[i].transform_slot == want.worldTransforms[i].transform_slot);
    CHECK(sameMatrix(got.worldTransforms[i].world, want.worldTransforms[i].world));
  }

  CHECK(got.scene_data == want.scene_data);

  REQUIRE(got.instances.size() == want.instances.size());
  for(std::size_t i = 0; i < got.instances.size(); ++i)
  {
    CAPTURE(i);
    CHECK(got.instances[i].instance == want.instances[i].instance);
    CHECK(got.instances[i].materialIndex == want.instances[i].materialIndex);
    CHECK(sameMatrix(got.instances[i].worldTransform, want.instances[i].worldTransform));
  }

  REQUIRE(got.primitive_clouds.size() == want.primitive_clouds.size());
  for(std::size_t i = 0; i < got.primitive_clouds.size(); ++i)
  {
    CAPTURE(i);
    CHECK(got.primitive_clouds[i].cloud == want.primitive_clouds[i].cloud);
    CHECK(got.primitive_clouds[i].transform_slot == want.primitive_clouds[i].transform_slot);
    CHECK(sameMatrix(
        got.primitive_clouds[i].worldTransform,
        want.primitive_clouds[i].worldTransform));
  }

  REQUIRE(got.cameras.size() == want.cameras.size());
  for(std::size_t i = 0; i < got.cameras.size(); ++i)
  {
    CAPTURE(i);
    CHECK(got.cameras[i].component == want.cameras[i].component);
    CHECK(got.cameras[i].node_id == want.cameras[i].node_id);
    CHECK(sameMatrix(got.cameras[i].worldTransform, want.cameras[i].worldTransform));
  }
  CHECK(got.activeCameraIndex == want.activeCameraIndex);
  CHECK(got.hasCamera == want.hasCamera);
  CHECK(got.cameraPosition == want.cameraPosition);
  CHECK(sameMatrix(got.viewMatrix, want.viewMatrix));
  CHECK(sameMatrix(got.projectionMatrix, want.projectionMatrix));
  CHECK(got.cameraFov == want.cameraFov);
  CHECK(got.cameraNear == want.cameraNear);
  CHECK(got.cameraFar == want.cameraFar);
}

// The wrappers flattenScene builds around the primitives: new ones mean the
// draws were composed again.
std::vector<const ossia::geometry*> drawWrappers(const FlatScene& fs)
{
  std::vector<const ossia::geometry*> out;
  for(const auto& dc : fs.draws)
    out.push_back(dc.mesh);
  return out;
}

const DrawCall* drawOf(const FlatScene& fs, uint64_t stable_id)
{
  for(const auto& dc : fs.draws)
    if(dc.stable_id == stable_id)
      return &dc;
  return nullptr;
}

// An imported asset: meshes with materials under nested transforms, a mesh
// under a hidden node, a skinned mesh, a light of the file, an instance
// group, a scene_data payload and a primitive cloud.
struct Asset
{
  std::shared_ptr<ossia::material_component> red = material(11);
  std::shared_ptr<ossia::material_component> green = material(12);
  std::shared_ptr<ossia::skeleton_component> skeleton
      = std::make_shared<ossia::skeleton_component>();
  std::shared_ptr<ossia::light_component> lamp = light();
  std::shared_ptr<ossia::instance_component> group
      = std::make_shared<ossia::instance_component>();
  std::shared_ptr<ossia::scene_data> data = std::make_shared<ossia::scene_data>();
  std::shared_ptr<ossia::primitive_cloud_component> cloud
      = std::make_shared<ossia::primitive_cloud_component>();
  // The red mesh at the root, stable_id ids + 1.
  std::shared_ptr<ossia::mesh_component> plain;
  std::shared_ptr<ossia::scene_state> st;

  explicit Asset(uint64_t ids)
  {
    plain = mesh(ids + 1, red);
    skeleton->joints.resize(2);
    skeleton->joints[1].parent_index = 0;
    skeleton->joints[1].translation[1] = 1.f;
    auto skinned = mesh(ids + 3, green);
    skinned->skin = skeleton;

    group->prototype = mesh(ids + 4, green);
    group->instance_count = 3;
    data->name = "asset_data";
    cloud->primitive_count = 5;
    cloud->stable_id = ids + 5;

    auto hidden = makeNode(
        ids + 104, {ossia::scene_payload{mesh(ids + 6, red)},
                    ossia::scene_payload{std::make_shared<ossia::camera_component>()}});
    hidden->visible = false;

    auto child = makeNode(
        ids + 102,
        {ossia::scene_payload{translation(0.f, 2.f, 0.f)},
         ossia::scene_payload{mesh(ids + 2, green)}, ossia::scene_payload{skinned},
         ossia::scene_payload{ossia::light_component_ptr{lamp}}});
    auto root = makeNode(
        ids + 101,
        {ossia::scene_payload{slotted(1.f, 0.f, 0.f, uint32_t(ids / 1000))},
         ossia::scene_payload{ossia::mesh_component_ptr{plain}},
         ossia::scene_payload{child},
         ossia::scene_payload{hidden},
         ossia::scene_payload{ossia::instance_component_ptr{group}},
         ossia::scene_payload{ossia::scene_data_ptr{data}},
         ossia::scene_payload{ossia::primitive_cloud_component_ptr{cloud}}});

    st = state({root}, {red, green});
    st->skeletons = std::make_shared<const std::vector<ossia::skeleton_component_ptr>>(
        std::vector<ossia::skeleton_component_ptr>{skeleton});
  }
};

std::shared_ptr<ossia::scene_state> lightState(float x, int lights = 1)
{
  payloads p{ossia::scene_payload{slotted(x, 5.f, 0.f, 9)}};
  for(int i = 0; i < lights; ++i)
    p.push_back(ossia::scene_payload{ossia::light_component_ptr{light(3 + i)}});
  return state({makeNode(950, std::move(p))});
}

std::shared_ptr<ossia::scene_state> environmentState(float ambient)
{
  auto st = std::make_shared<ossia::scene_state>();
  st->environment.ambient_intensity = ambient;
  st->environment.params_set = ossia::scene_environment::params_ambient;
  st->version = 1;
  return st;
}
}

TEST_CASE(
    "IncrementalFlatScene: the inputs compose into the flattened merge",
    "[scene][flatten][incremental]")
{
  Asset a{1000}, b{2000};
  Inputs in{{a.st, cameraState(0.f, 1.f, 5.f), b.st, lightState(2.f),
             environmentState(0.5f)}};

  IncrementalFlatScene inc;
  CHECK(in.update(inc) == Change::Full);
  CHECK(inc.walkCount() == 5);
  // Two assets with materials: the merged list is theirs one after the other,
  // and the second asset's draws index past the first's.
  REQUIRE(inc.flat().materials.size() == 4);
  requireSame(inc.flat(), in.reference());

  SECTION("the same scenes again change nothing and walk nothing")
  {
    CHECK(in.update(inc) == Change::None);
    CHECK(inc.walkCount() == 5);
    requireSame(inc.flat(), in.reference());
  }

  SECTION("without the list of inputs the merge is walked as a whole")
  {
    IncrementalFlatScene whole;
    CHECK(whole.update({}, in.merged(), nullptr) == Change::Full);
    CHECK(whole.walkCount() == 1);
    requireSame(whole.flat(), in.reference());
  }
}

TEST_CASE(
    "IncrementalFlatScene: moving the camera walks the camera's scene only",
    "[scene][flatten][incremental]")
{
  Asset a{1000}, b{2000};
  auto camera = cameraState(0.f, 1.f, 5.f);
  Inputs in{{a.st, camera, b.st, lightState(2.f)}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  const auto walks = inc.walkCount();
  const auto nodes = flattenedSceneNodeCount();
  const auto draws = drawWrappers(inc.flat());
  REQUIRE(!draws.empty());
  // A mark on the draws flat() holds, in a field nothing here compares (the
  // asset's draws are opaque: no blended sort reads their bounds). Composing
  // the draws again copies them from the fragments and drops it.
  ossia::aabb mark;
  mark.min[0] = mark.max[0] = 1234.5f;
  inc.flat().draws[0].local_bounds = mark;

  SECTION("a producer that changes its state in place and bumps the version")
  {
    moveCamera(*camera, 3.f, 2.f, 1.f);
  }
  SECTION("a producer that publishes a new state")
  {
    in.specs[1].state = cameraState(3.f, 2.f, 1.f);
  }

  CHECK(in.update(inc) == Change::Lightweight);
  CHECK(inc.walkCount() == walks + 1);
  // The camera's scene is one node.
  CHECK(flattenedSceneNodeCount() == nodes + 1);
  // The assets were not walked again: their fragments still hold the wrappers
  // they built. This says nothing of whether the draws were composed again,
  // which copies the same wrappers from the same fragments; the mark does.
  CHECK(drawWrappers(inc.flat()) == draws);
  CHECK(inc.flat().draws[0].local_bounds == mark);

  // Each asset holds a camera of its own; the producer's is the active one.
  REQUIRE(inc.flat().cameras.size() == 3);
  CHECK(inc.flat().cameraPosition == QVector3D(3.f, 2.f, 1.f));
  // The camera's transform has a slot: its world matrix is published.
  bool published = false;
  for(const auto& wt : inc.flat().worldTransforms)
    if(wt.transform_slot == 7)
      published = wt.world.column(3).toVector3D() == QVector3D(3.f, 2.f, 1.f);
  CHECK(published);

  // What was composed again is what a fresh flatten of the merge makes.
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: lights and scene-wide settings are lightweight",
    "[scene][flatten][incremental]")
{
  Asset a{1000};
  auto lights = lightState(2.f);
  auto env = environmentState(0.5f);
  // The light's input comes first: the asset's own light is indexed after it.
  Inputs in{{lights, a.st, cameraState(0.f, 1.f, 5.f), env}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  const auto walks = inc.walkCount();
  const auto draws = drawWrappers(inc.flat());
  REQUIRE(inc.flat().loaderLights.size() == 1);
  CHECK(inc.flat().loaderLights[0].index == 1);

  SECTION("a light moved")
  {
    in.specs[0].state = lightState(-4.f);
    CHECK(in.update(inc) == Change::Lightweight);
  }
  SECTION("a second light on the same input moves the asset's light down the list")
  {
    in.specs[0].state = lightState(2.f, 2);
    CHECK(in.update(inc) == Change::Lightweight);
    REQUIRE(inc.flat().lightArenaSlots.size() == 3);
    REQUIRE(inc.flat().loaderLights.size() == 1);
    CHECK(inc.flat().loaderLights[0].index == 2);
  }
  SECTION("the environment changed")
  {
    env->environment.ambient_intensity = 0.9f;
    env->version++;
    CHECK(in.update(inc) == Change::Lightweight);
  }

  CHECK(inc.walkCount() == walks + 1);
  CHECK(drawWrappers(inc.flat()) == draws);
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: a geometry input that changed is the one walked again",
    "[scene][flatten][incremental]")
{
  Asset a{1000}, b{2000};
  // The red mesh has a green variant: it draws red until a variant is active.
  a.plain->primitives[0].material_variants.push_back(a.green);
  auto camera = cameraState(0.f, 1.f, 5.f);
  Inputs in{{a.st, camera, b.st}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  const auto walks = inc.walkCount();
  const auto drawCount = inc.flat().draws.size();
  REQUIRE(drawOf(inc.flat(), 1001));
  CHECK(drawOf(inc.flat(), 1001)->material == a.red);

  SECTION("replaced by another state")
  {
    Asset c{3000};
    in.specs[2].state = c.st;
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 1);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("changed in place, with a new version")
  {
    setRoots(*a.st, {makeNode(1101, {ossia::scene_payload{mesh(1001, a.red)}})});
    a.st->version++;
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 1);
    CHECK(inc.flat().draws.size() < drawCount);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("changed in place without a new version: not seen")
  {
    // A producer must bump the version when it changes its scene, as for
    // every other consumer of a published scene.
    setRoots(*a.st, {makeNode(1101, {ossia::scene_payload{mesh(1001, a.red)}})});
    CHECK(in.update(inc) == Change::None);
    CHECK(inc.walkCount() == walks);
    CHECK(inc.flat().draws.size() == drawCount);
  }
  SECTION("then the camera moves")
  {
    Asset c{3000};
    in.specs[2].state = c.st;
    REQUIRE(in.update(inc) == Change::Full);
    moveCamera(*camera, -2.f, 0.f, 4.f);
    CHECK(in.update(inc) == Change::Lightweight);
    CHECK(inc.walkCount() == walks + 2);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("an input that gains materials is no longer lightweight")
  {
    camera->materials = std::make_shared<const std::vector<ossia::material_component_ptr>>(
        std::vector<ossia::material_component_ptr>{material(77)});
    camera->version++;
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 1);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("the active material variant changes what every input draws")
  {
    camera->active_variant_index = 0;
    camera->version++;
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 3);
    requireSame(inc.flat(), in.reference());
    REQUIRE(drawOf(inc.flat(), 1001));
    CHECK(drawOf(inc.flat(), 1001)->material == a.green);

    camera->active_variant_index = -1;
    camera->version++;
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 6);
    requireSame(inc.flat(), in.reference());
    REQUIRE(drawOf(inc.flat(), 1001));
    CHECK(drawOf(inc.flat(), 1001)->material == a.red);
  }
}

TEST_CASE(
    "IncrementalFlatScene: inputs removed, added and reordered are composed "
    "without walking the others",
    "[scene][flatten][incremental]")
{
  Asset a{1000}, b{2000};
  auto camera = cameraState(0.f, 1.f, 5.f);
  Inputs in{{a.st, camera, b.st}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  const auto walks = inc.walkCount();

  SECTION("an input is removed")
  {
    in.specs.erase(in.specs.begin());
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("the camera's input is removed")
  {
    in.specs.erase(in.specs.begin() + 1);
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks);
    // The cameras the assets hold are left; none is named as the active one.
    CHECK(inc.flat().cameras.size() == 2);
    CHECK(inc.flat().activeCameraIndex == 0);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("an input is added")
  {
    Asset c{3000};
    in.specs.insert(in.specs.begin() + 1, ossia::scene_spec{c.st});
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks + 1);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("the inputs change order, and the draws with them")
  {
    std::swap(in.specs[0], in.specs[2]);
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.walkCount() == walks);
    REQUIRE(!inc.flat().draws.empty());
    CHECK(inc.flat().draws[0].stable_id == 2001);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("every input goes away")
  {
    CHECK(inc.update({}, ossia::scene_spec{}, nullptr) == Change::Full);
    CHECK(inc.flat().draws.empty());
    CHECK(inc.flat().cameras.empty());
    CHECK(inc.update({}, ossia::scene_spec{}, nullptr) == Change::None);
  }
}

TEST_CASE(
    "IncrementalFlatScene: a payload two inputs reach is kept as the merged "
    "walk keeps it",
    "[scene][flatten][incremental]")
{
  auto shared = mesh(1);
  auto sharedLight = light(4);
  auto sharedCamera = std::make_shared<ossia::camera_component>();
  auto sharedGroup = std::make_shared<ossia::instance_component>();
  sharedGroup->prototype = mesh(2);
  sharedGroup->instance_count = 2;
  auto sharedData = std::make_shared<ossia::scene_data>();
  auto sharedCloud = std::make_shared<ossia::primitive_cloud_component>();
  sharedCloud->primitive_count = 3;

  const auto branch = [&](uint64_t id, float x) {
    return makeNode(
        id, {ossia::scene_payload{translation(x, 0.f, 0.f)}, ossia::scene_payload{shared},
             ossia::scene_payload{ossia::light_component_ptr{sharedLight}},
             ossia::scene_payload{ossia::camera_component_ptr{sharedCamera}},
             ossia::scene_payload{ossia::instance_component_ptr{sharedGroup}},
             ossia::scene_payload{ossia::scene_data_ptr{sharedData}},
             ossia::scene_payload{ossia::primitive_cloud_component_ptr{sharedCloud}}});
  };

  SECTION("under the same transform: once")
  {
    Inputs in{{state({branch(10, 1.f)}), state({branch(20, 1.f), branch(21, 6.f)})}};
    IncrementalFlatScene inc;
    REQUIRE(in.update(inc) == Change::Full);
    // The mesh, the cloud and the instances at x = 1 and at x = 6; the rest once.
    CHECK(inc.flat().draws.size() == 2);
    CHECK(inc.flat().primitive_clouds.size() == 2);
    REQUIRE(inc.flat().instances.size() == 2);
    CHECK(inc.flat().instances[0].worldTransform(0, 3) == 1.f);
    CHECK(inc.flat().instances[1].worldTransform(0, 3) == 6.f);
    CHECK(inc.flat().scene_data.size() == 1);
    CHECK(inc.flat().lightArenaSlots.size() == 1);
    CHECK(inc.flat().cameras.size() == 1);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("the same file on two inputs, at two places")
  {
    // Two Asset Loaders share what the file was parsed to.
    const auto file = branch(10, 0.f);
    const auto at = [&](uint64_t id, float x) {
      return state({makeNode(
          id, {ossia::scene_payload{translation(x, 0.f, 0.f)},
               ossia::scene_payload{file}})});
    };
    Inputs in{{at(30, -2.f), at(31, 2.f)}};
    IncrementalFlatScene inc;
    REQUIRE(in.update(inc) == Change::Full);
    CHECK(inc.flat().draws.size() == 2);
    REQUIRE(inc.flat().instances.size() == 2);
    CHECK(inc.flat().instances[0].worldTransform(0, 3) == -2.f);
    CHECK(inc.flat().instances[1].worldTransform(0, 3) == 2.f);
    requireSame(inc.flat(), in.reference());

    // Moved onto the first one and away again.
    for(const auto& [x, count] : {std::pair{-2.f, 1u}, std::pair{5.f, 2u}})
    {
      in.specs[1].state = at(31, x);
      in.update(inc);
      CHECK(inc.flat().instances.size() == count);
      requireSame(inc.flat(), in.reference());
    }
  }
  SECTION("the same root on two inputs")
  {
    auto root = branch(10, 1.f);
    Inputs in{{state({root}), state({root})}};
    IncrementalFlatScene inc;
    REQUIRE(in.update(inc) == Change::Full);
    CHECK(inc.flat().draws.size() == 1);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("the same state on two inputs")
  {
    auto st = state({branch(10, 1.f)});
    Inputs in{{st, st}};
    IncrementalFlatScene inc;
    REQUIRE(in.update(inc) == Change::Full);
    CHECK(inc.flat().draws.size() == 1);
    CHECK(in.update(inc) == Change::None);
    requireSame(inc.flat(), in.reference());
  }
}

TEST_CASE(
    "IncrementalFlatScene: the camera moving past blended draws reorders them",
    "[scene][flatten][incremental]")
{
  const auto glass = material(31, ossia::alpha_mode::blend);
  const auto pane = [&](uint64_t id, float z) {
    return makeNode(
        id, {ossia::scene_payload{translation(0.f, 0.f, z)},
             ossia::scene_payload{mesh(id, glass)}});
  };
  // Two panes at z = -1 and z = 1, and two at the same place.
  auto panes = state(
      {pane(1, -1.f), pane(2, 1.f), pane(3, 0.f), pane(4, 0.f),
       makeNode(5, {ossia::scene_payload{mesh(5)}})},
      {glass});
  auto camera = cameraState(0.f, 0.f, 10.f);
  Inputs in{{panes, camera}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  requireSame(inc.flat(), in.reference());
  // The opaque draw, then back to front from z = 10; equal distances in walk
  // order.
  const auto order = [&] {
    std::vector<uint64_t> ids;
    for(const auto& dc : inc.flat().draws)
      ids.push_back(dc.stable_id);
    return ids;
  };
  REQUIRE(order() == std::vector<uint64_t>{5, 1, 3, 4, 2});
  const auto walks = inc.walkCount();
  const auto draws = drawWrappers(inc.flat());

  SECTION("a move that keeps their order leaves the draws alone")
  {
    moveCamera(*camera, 3.f, 0.f, 8.f);
    CHECK(in.update(inc) == Change::Lightweight);
    CHECK(drawWrappers(inc.flat()) == draws);
    CHECK(order() == std::vector<uint64_t>{5, 1, 3, 4, 2});
  }
  SECTION("a move to the other side composes them again, without a walk")
  {
    moveCamera(*camera, 0.f, 0.f, -10.f);
    CHECK(in.update(inc) == Change::Full);
    CHECK(order() == std::vector<uint64_t>{5, 2, 3, 4, 1});
  }
  CHECK(inc.walkCount() == walks + 1);
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: scenes with nothing to draw",
    "[scene][flatten][incremental]")
{
  SECTION("an environment alone")
  {
    auto env = environmentState(0.5f);
    Inputs in{{env}};
    IncrementalFlatScene inc;
    in.update(inc);
    requireSame(inc.flat(), in.reference());
    env->environment.ambient_intensity = 0.1f;
    env->version++;
    in.update(inc);
    requireSame(inc.flat(), in.reference());
  }
  SECTION("a camera published in scene_state::cameras, without a node")
  {
    auto st = std::make_shared<ossia::scene_state>();
    st->cameras = std::make_shared<const std::vector<ossia::camera_component_ptr>>(
        std::vector<ossia::camera_component_ptr>{
            std::make_shared<ossia::camera_component>()});
    st->version = 1;
    Asset a{1000};
    Inputs in{{a.st, st}};
    IncrementalFlatScene inc;
    REQUIRE(in.update(inc) == Change::Full);
    // The hidden node's camera, then the scene-level one.
    CHECK(inc.flat().cameras.size() == 2);
    requireSame(inc.flat(), in.reference());
  }
}

namespace
{
ossia::scene_transform
placed(float x, float y, float z, float scale = 1.f, float turn = 0.f, int slot = -1)
{
  auto t = slot >= 0 ? slotted(x, y, z, uint32_t(slot)) : translation(x, y, z);
  // A turn around Y.
  t.rotation[1] = std::sin(turn * 0.5f);
  t.rotation[3] = std::cos(turn * 0.5f);
  t.scale[0] = t.scale[1] = t.scale[2] = scale;
  return t;
}

// What Threedim::wrapSceneWithTransform publishes: a new state whose one root
// holds the producer's transform, then the roots of the scene it loaded.
std::shared_ptr<ossia::scene_state>
wrapped(const ossia::scene_state& raw, ossia::scene_transform t, int64_t version)
{
  payloads children{ossia::scene_payload{t}};
  for(const auto& root : *raw.roots)
    children.push_back(ossia::scene_payload{root});
  auto st = std::make_shared<ossia::scene_state>(raw);
  setRoots(*st, {makeNode(0, std::move(children))});
  st->version = version;
  return st;
}
}

TEST_CASE(
    "IncrementalFlatScene: an asset that moves keeps its draws",
    "[scene][flatten][incremental][transform]")
{
  Asset a{1000}, b{2000};
  // A camera of the file, which follows the asset.
  auto withCamera = std::make_shared<ossia::scene_state>(*a.st);
  {
    auto roots = *a.st->roots;
    roots.push_back(makeNode(
        1200, {ossia::scene_payload{translation(0.f, 0.f, 4.f)},
               ossia::scene_payload{std::make_shared<ossia::camera_component>()}}));
    setRoots(*withCamera, std::move(roots));
  }
  int64_t version = 1;
  auto camera = cameraState(0.f, 1.f, 5.f);
  Inputs in{{wrapped(*withCamera, placed(0.f, 0.f, 0.f, 1.f, 0.f, 21), version), camera,
             b.st, lightState(2.f)}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  requireSame(inc.flat(), in.reference());
  const auto walks = inc.walkCount();
  const auto draws = drawWrappers(inc.flat());
  REQUIRE(draws.size() == 6);
  REQUIRE(inc.flat().instances.size() == 2);
  REQUIRE(inc.flat().primitive_clouds.size() == 2);
  REQUIRE(inc.flat().loaderLights.size() == 2);

  const auto move = [&](ossia::scene_transform t) {
    in.specs[0].state = wrapped(*withCamera, t, ++version);
  };

  SECTION("translated, turned and scaled")
  {
    for(const auto& t :
        {placed(3.f, -1.f, 2.f, 1.f, 0.f, 21), placed(3.f, -1.f, 2.f, 2.5f, 1.2f, 21),
         placed(0.f, 0.f, 0.f, 1.f, 0.f, 21)})
    {
      move(t);
      CHECK(in.update(inc) == Change::Transforms);
      requireSame(inc.flat(), in.reference());
      CHECK(drawWrappers(inc.flat()) == draws);
    }
    CHECK(inc.walkCount() == walks + 3);
    CHECK(inc.transformWalkCount() == 3);
  }

  SECTION("scaled to nothing and back")
  {
    move(placed(1.f, 2.f, 3.f, 0.f, 0.f, 21));
    CHECK(in.update(inc) == Change::Transforms);
    requireSame(inc.flat(), in.reference());
    move(placed(1.f, 2.f, 3.f, 1.f, 0.f, 21));
    CHECK(in.update(inc) == Change::Transforms);
    requireSame(inc.flat(), in.reference());
    CHECK(drawWrappers(inc.flat()) == draws);
  }

  SECTION("the same state, changed in place with a new version")
  {
    auto st = std::const_pointer_cast<ossia::scene_state>(in.specs[0].state);
    st->roots = wrapped(*withCamera, placed(-2.f, 0.f, 1.f, 1.f, 0.f, 21), 0)->roots;
    st->version++;
    CHECK(in.update(inc) == Change::Transforms);
    requireSame(inc.flat(), in.reference());
    CHECK(drawWrappers(inc.flat()) == draws);
  }

  SECTION("the camera moves in the same update")
  {
    move(placed(3.f, 0.f, 0.f, 1.f, 0.f, 21));
    moveCamera(*camera, 4.f, 4.f, 4.f);
    CHECK(in.update(inc) == Change::Transforms);
    CHECK(inc.walkCount() == walks + 2);
    requireSame(inc.flat(), in.reference());
    CHECK(drawWrappers(inc.flat()) == draws);
  }

  SECTION("the asset's own camera is the active one")
  {
    in.specs[1].state = environmentState(0.5f);
    in.update(inc);
    requireSame(inc.flat(), in.reference());
    const auto kept = drawWrappers(inc.flat());
    move(placed(3.f, 1.f, 0.f, 1.f, 0.7f, 21));
    CHECK(in.update(inc) == Change::Transforms);
    requireSame(inc.flat(), in.reference());
    CHECK(drawWrappers(inc.flat()) == kept);
  }

  SECTION("a transform without a slot")
  {
    move(placed(0.f, 0.f, 0.f));
    // The slot is gone from the published world transforms: not only a move.
    CHECK(in.update(inc) == Change::Full);
    requireSame(inc.flat(), in.reference());
    move(placed(5.f, 0.f, 0.f));
    CHECK(in.update(inc) == Change::Transforms);
    requireSame(inc.flat(), in.reference());
  }

  SECTION("another scene under the same transform is composed again")
  {
    Asset c{3000};
    in.specs[0].state = wrapped(*c.st, placed(3.f, 0.f, 0.f, 1.f, 0.f, 21), ++version);
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.transformWalkCount() == 0);
    requireSame(inc.flat(), in.reference());
  }

  SECTION("a payload more under the same transform is composed again")
  {
    auto more = std::make_shared<ossia::scene_state>(*withCamera);
    auto roots = *withCamera->roots;
    roots.push_back(makeNode(1300, {ossia::scene_payload{mesh(1301)}}));
    setRoots(*more, std::move(roots));
    in.specs[0].state = wrapped(*more, placed(3.f, 0.f, 0.f, 1.f, 0.f, 21), ++version);
    CHECK(in.update(inc) == Change::Full);
    requireSame(inc.flat(), in.reference());
    REQUIRE(inc.flat().draws.size() == 7);
  }

  SECTION("other materials under the same tree are composed again")
  {
    auto other = std::make_shared<ossia::scene_state>(*withCamera);
    other->materials = std::make_shared<const std::vector<ossia::material_component_ptr>>(
        std::vector<ossia::material_component_ptr>{a.green, a.red});
    in.specs[0].state = wrapped(*other, placed(3.f, 0.f, 0.f, 1.f, 0.f, 21), ++version);
    CHECK(in.update(inc) == Change::Full);
    requireSame(inc.flat(), in.reference());
  }

  SECTION("a buffer replaced behind the same payloads is composed again")
  {
    // What a producer that reallocates does: the mesh and its buffer
    // resource stay, the resource names other data, a new state says so.
    const auto& prim = ossia::get<ossia::mesh_component_ptr>(
                           (*withCamera->roots->front()->children)[1])
                           ->primitives[0];
    auto& resource = const_cast<ossia::buffer_resource&>(*prim.vertex_buffers[0]);
    auto verts = std::make_shared<std::vector<float>>(9, 2.f);
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(verts, verts->data());
    bd.byte_size = (int64_t)(verts->size() * sizeof(float));
    resource.resource = bd;
    move(placed(3.f, 0.f, 0.f, 1.f, 0.f, 21));
    CHECK(in.update(inc) == Change::Full);
    CHECK(inc.transformWalkCount() == 0);
    requireSame(inc.flat(), in.reference());
    // The draws name the buffer the mesh has now. requireSame compares the
    // wrappers' vertex counts only, which the new data keeps.
    CHECK(drawWrappers(inc.flat()) != draws);
    const auto* dc = drawOf(inc.flat(), 1001);
    REQUIRE(dc);
    REQUIRE(dc->mesh);
    REQUIRE(!dc->mesh->buffers.empty());
    const auto* cpu
        = ossia::get_if<ossia::geometry::cpu_buffer>(&dc->mesh->buffers[0].data);
    REQUIRE(cpu);
    CHECK(cpu->raw_data.get() == static_cast<const void*>(verts->data()));
    CHECK(cpu->byte_size == bd.byte_size);
    CHECK(static_cast<const float*>(cpu->raw_data.get())[0] == 2.f);
  }

  SECTION("the other asset is not walked")
  {
    const auto nodes = flattenedSceneNodeCount();
    move(placed(3.f, 0.f, 0.f, 1.f, 0.f, 21));
    REQUIRE(in.update(inc) == Change::Transforms);
    // The wrapper, the asset's root, its child, its hidden node and the
    // camera's node.
    CHECK(flattenedSceneNodeCount() == nodes + 5);
  }
}

TEST_CASE(
    "IncrementalFlatScene: a move that changes which entries exist composes "
    "them again",
    "[scene][flatten][incremental][transform]")
{
  // One prototype node placed twice: two draws, unless the placements come
  // to the same matrix, as under a scale of zero.
  auto prototype = makeNode(10, {ossia::scene_payload{mesh(11)}});
  auto raw = state(
      {makeNode(
          1, {ossia::scene_payload{translation(1.f, 0.f, 0.f)},
              ossia::scene_payload{ossia::scene_node_ptr{prototype}}}),
       makeNode(
           2, {ossia::scene_payload{translation(-1.f, 0.f, 0.f)},
               ossia::scene_payload{ossia::scene_node_ptr{prototype}}})});
  int64_t version = 1;
  Inputs in{{wrapped(*raw, placed(0.f, 0.f, 0.f), version), cameraState(0.f, 1.f, 5.f)}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 2);

  in.specs[0].state = wrapped(*raw, placed(2.f, 0.f, 0.f, 3.f), ++version);
  CHECK(in.update(inc) == Change::Transforms);
  requireSame(inc.flat(), in.reference());

  in.specs[0].state = wrapped(*raw, placed(2.f, 0.f, 0.f, 0.f), ++version);
  CHECK(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 1);
  requireSame(inc.flat(), in.reference());

  in.specs[0].state = wrapped(*raw, placed(2.f, 0.f, 0.f, 1.f), ++version);
  CHECK(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 2);
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: blended draws that move keep or change their order",
    "[scene][flatten][incremental][transform]")
{
  const auto glass = material(31, ossia::alpha_mode::blend);
  const auto pane = [&](uint64_t id, float z) {
    return makeNode(
        id, {ossia::scene_payload{translation(0.f, 0.f, z)},
             ossia::scene_payload{mesh(id, glass)}});
  };
  auto panes = state(
      {pane(1, -1.f), makeNode(5, {ossia::scene_payload{mesh(5)}}), pane(2, 1.f)},
      {glass});
  auto fixed = state({pane(3, 0.f), makeNode(6, {ossia::scene_payload{mesh(6)}})}, {glass});
  int64_t version = 1;
  Inputs in{{wrapped(*panes, placed(0.f, 0.f, 0.f), version), fixed,
             cameraState(0.f, 0.f, 10.f)}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  const auto order = [&] {
    std::vector<uint64_t> ids;
    for(const auto& dc : inc.flat().draws)
      ids.push_back(dc.stable_id);
    return ids;
  };
  REQUIRE(order() == std::vector<uint64_t>{5, 6, 1, 3, 2});
  const auto draws = drawWrappers(inc.flat());

  // Sideways: each pane is as far from the camera's plane as it was.
  in.specs[0].state = wrapped(*panes, placed(0.5f, 0.f, -0.2f), ++version);
  CHECK(in.update(inc) == Change::Transforms);
  CHECK(order() == std::vector<uint64_t>{5, 6, 1, 3, 2});
  CHECK(drawWrappers(inc.flat()) == draws);
  requireSame(inc.flat(), in.reference());

  // Half a turn: the far pane is now the near one.
  in.specs[0].state = wrapped(*panes, placed(0.f, 0.f, 0.f, 1.f, 3.14159265f), ++version);
  CHECK(in.update(inc) == Change::Full);
  CHECK(order() == std::vector<uint64_t>{5, 6, 2, 3, 1});
  requireSame(inc.flat(), in.reference());

  // Past the other input's pane.
  in.specs[0].state = wrapped(*panes, placed(0.f, 0.f, 5.f, 1.f, 3.14159265f), ++version);
  CHECK(in.update(inc) == Change::Full);
  CHECK(order() == std::vector<uint64_t>{5, 6, 3, 2, 1});
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: a moving asset that shares a payload with another "
    "input is composed again",
    "[scene][flatten][incremental][transform]")
{
  auto shared = mesh(41);
  auto raw = state({makeNode(1, {ossia::scene_payload{shared}})});
  auto other = state(
      {makeNode(
          2, {ossia::scene_payload{translation(4.f, 0.f, 0.f)},
              ossia::scene_payload{shared}})});
  int64_t version = 1;
  Inputs in{{wrapped(*raw, placed(0.f, 0.f, 0.f), version), other}};

  IncrementalFlatScene inc;
  REQUIRE(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 2);

  // Onto the other input's placement: the merged walk keeps one of the two.
  in.specs[0].state = wrapped(*raw, placed(4.f, 0.f, 0.f), ++version);
  CHECK(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 1);
  requireSame(inc.flat(), in.reference());

  in.specs[0].state = wrapped(*raw, placed(1.f, 0.f, 0.f), ++version);
  CHECK(in.update(inc) == Change::Full);
  REQUIRE(inc.flat().draws.size() == 2);
  requireSame(inc.flat(), in.reference());
}

TEST_CASE(
    "IncrementalFlatScene: one input, known as the merge only, that moves",
    "[scene][flatten][incremental][transform]")
{
  Asset a{1000};
  int64_t version = 1;
  ossia::scene_spec spec{wrapped(*a.st, placed(0.f, 0.f, 0.f, 1.f, 0.f, 21), version)};
  const auto reference = [&] {
    FlatScene fs;
    flattenScene(withoutHiddenDrawables(spec), fs, 1.f);
    return fs;
  };

  IncrementalFlatScene inc;
  REQUIRE(inc.update({}, spec, nullptr) == Change::Full);
  const auto draws = drawWrappers(inc.flat());

  spec.state = wrapped(*a.st, placed(2.f, 1.f, 0.f, 0.5f, 0.3f, 21), ++version);
  CHECK(inc.update({}, spec, nullptr) == Change::Transforms);
  CHECK(drawWrappers(inc.flat()) == draws);
  requireSame(inc.flat(), reference());
}

TEST_CASE(
    "IncrementalFlatScene: a transform two inputs reach under the same world is "
    "written as the merged walk writes it",
    "[scene][flatten][incremental][transform]")
{
  // S holds slot 5's transform. The first input reaches S as it is, then
  // translated by 3: slot 5 is written at x = 1, then at x = 4. The second
  // input reaches S again, under its own placement: at the origin the merged
  // walk does not enter S again, and slot 5 keeps x = 4.
  auto s = makeNode(500, {ossia::scene_payload{slotted(1.f, 0.f, 0.f, 5)}});
  auto first = state(
      {makeNode(501, {ossia::scene_payload{s}}),
       makeNode(
           502, {ossia::scene_payload{translation(3.f, 0.f, 0.f)},
                 ossia::scene_payload{s}})});
  // A draw of its own, so that moving it re-walks it in place.
  auto second
      = state({makeNode(503, {ossia::scene_payload{s}, ossia::scene_payload{mesh(61)}})});
  int64_t version = 1;
  Inputs in{{first, wrapped(*second, placed(0.f, 0.f, 0.f), version)}};

  IncrementalFlatScene inc;
  const auto slot5 = [&] {
    float x = -1.f;
    for(const auto& wt : inc.flat().worldTransforms)
      if(wt.transform_slot == 5)
        x = wt.world.column(3).x();
    return x;
  };

  REQUIRE(in.update(inc) == Change::Full);
  requireSame(inc.flat(), in.reference());
  CHECK(slot5() == 4.f);

  // Placed elsewhere, the second input's S is a visit of its own, the last.
  in.specs[1].state = wrapped(*second, placed(2.f, 0.f, 0.f), ++version);
  CHECK(in.update(inc) == Change::Transforms);
  requireSame(inc.flat(), in.reference());
  CHECK(slot5() == 3.f);

  // Back at the origin, moved in place again: left out again.
  in.specs[1].state = wrapped(*second, placed(0.f, 0.f, 0.f), ++version);
  CHECK(in.update(inc) == Change::Transforms);
  requireSame(inc.flat(), in.reference());
  CHECK(slot5() == 4.f);
}
