// FBX: nodes that instance one geometry share its primitive identity, and FBX
// node TRS animation reaches AnimationPlayer.
//
// fbx-shared-mesh.fbx: models "Left" and "Right" both connect to one
// triangle geometry; both nodes must carry the same mesh_primitive stable_id
// so that the scene preprocessor uploads it once.
//
// fbx-anim-node.fbx: model "Mover", one take of 2 s, LINEAR keys on
// Lcl Translation X (0 -> 4) and Lcl Rotation Y (0 -> 90 degrees). Sampled at
// t = 0 and t = 1 the node must sit at x = 0 / x = 2, turned 0 / 45 degrees
// about Y.
//
// fbx-light-camera.fbx: an FBX light shines along the -Y axis of its node and
// a camera looks along +X; in a scene both face -Z. "Sun" and "Cam" are not
// turned, "Tilted" is by 90 degrees about X, and the mesh "Lamp" is under
// "Sun", at (1, 2, 3). "Swinger" has the animation of "Mover" above; under it are
// the light "Swinging", itself turned by 90 degrees about X, and the camera
// "SwingingCam".
#include <Threedim/AnimationPlayer.hpp>
#include <Threedim/FbxParser.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QMatrix4x4>
#include <QQuaternion>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace
{
std::shared_ptr<const ossia::scene_state> load(const std::string& path)
{
  using fbx_port = Threedim::FbxParser::ins::fbx_t;
  fbx_port::file_type file{};
  file.filename = path;
  auto apply = fbx_port::process(file);
  if(!apply)
    return {};
  Threedim::FbxParser parser;
  apply(parser);
  return parser.m_raw_state;
}

void collect(const ossia::scene_node& n, std::vector<const ossia::mesh_primitive*>& out)
{
  if(!n.children)
    return;
  for(const auto& p : *n.children)
  {
    if(auto* mc = ossia::get_if<ossia::mesh_component_ptr>(&p); mc && *mc)
      for(const auto& prim : (*mc)->primitives)
        out.push_back(&prim);
    if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&p); sub && *sub)
      collect(**sub, out);
  }
}

const ossia::scene_node* findByName(const ossia::scene_node& n, const std::string& name)
{
  if(n.name == name)
    return &n;
  if(!n.children)
    return nullptr;
  for(const auto& p : *n.children)
    if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&p); sub && *sub)
      if(auto* found = findByName(**sub, name))
        return found;
  return nullptr;
}

const ossia::scene_transform*
nodeTransform(const std::shared_ptr<const ossia::scene_state>& st, const std::string& name)
{
  if(!st || !st->roots)
    return nullptr;
  for(const auto& r : *st->roots)
  {
    if(!r)
      continue;
    if(auto* n = findByName(*r, name); n && n->children)
      for(const auto& p : *n->children)
        if(auto* xf = ossia::get_if<ossia::scene_transform>(&p))
          return xf;
  }
  return nullptr;
}
}

TEST_CASE("FBX nodes instancing one geometry share its primitive id", "[threedim][fbx]")
{
  const auto scene = load(THREEDIM_TEST_DIR "/fbx-shared-mesh.fbx");
  REQUIRE(scene);
  REQUIRE(scene->roots);

  std::vector<const ossia::mesh_primitive*> prims;
  for(const auto& r : *scene->roots)
    if(r)
      collect(*r, prims);

  REQUIRE(prims.size() == 2);
  CHECK(prims[0]->stable_id != 0);
  CHECK(prims[0]->stable_id == prims[1]->stable_id);
  CHECK(prims[0]->vertex_count == 3);
  CHECK(prims[1]->vertex_count == 3);
}

TEST_CASE("FBX node animation drives AnimationPlayer", "[threedim][fbx][animation]")
{
  const auto scene = load(THREEDIM_TEST_DIR "/fbx-anim-node.fbx");
  REQUIRE(scene);
  REQUIRE(scene->animations);
  REQUIRE(scene->animations->size() == 1);
  CHECK((*scene->animations)[0]->duration == Catch::Approx(2.f));

  Threedim::AnimationPlayer player;
  player.inputs.scene_in.scene.state = scene;
  player.inputs.speed.value = 0.f;
  player.inputs.loop.value = false;
  player.inputs.clip_index.value = 0;

  player.inputs.time.value = 0.f;
  player();
  const auto at0 = player.outputs.scene_out.scene.state;
  const auto* xf0 = nodeTransform(at0, "Mover");
  REQUIRE(xf0);
  CHECK(xf0->translation[0] == Catch::Approx(0.f).margin(1e-4));
  CHECK(xf0->rotation[1] == Catch::Approx(0.f).margin(1e-4));
  CHECK(std::abs(xf0->rotation[3]) == Catch::Approx(1.f).margin(1e-4));

  player.inputs.time.value = 1.f;
  player();
  const auto at1 = player.outputs.scene_out.scene.state;
  const auto* xf1 = nodeTransform(at1, "Mover");
  REQUIRE(xf1);
  const float half = 22.5f * float(M_PI) / 180.f;
  CHECK(xf1->translation[0] == Catch::Approx(2.f).margin(1e-3));
  CHECK(xf1->translation[1] == Catch::Approx(0.f).margin(1e-4));
  CHECK(xf1->translation[2] == Catch::Approx(0.f).margin(1e-4));
  CHECK(xf1->rotation[0] == Catch::Approx(0.f).margin(1e-4));
  CHECK(xf1->rotation[1] == Catch::Approx(std::sin(half)).margin(1e-3));
  CHECK(xf1->rotation[2] == Catch::Approx(0.f).margin(1e-4));
  CHECK(xf1->rotation[3] == Catch::Approx(std::cos(half)).margin(1e-3));
}

namespace
{
// Calls f(world matrix, node, payload) for all that is in a scene.
template <typename F>
void visit(const ossia::scene_node& n, QMatrix4x4 world, const F& f)
{
  if(!n.children)
    return;
  for(const auto& p : *n.children)
  {
    if(auto* t = ossia::get_if<ossia::scene_transform>(&p))
    {
      world.translate(t->translation[0], t->translation[1], t->translation[2]);
      world.rotate(QQuaternion(t->rotation[3], t->rotation[0], t->rotation[1], t->rotation[2]));
      world.scale(t->scale[0], t->scale[1], t->scale[2]);
    }
    else if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&p); sub && *sub)
      visit(**sub, world, f);
    else
      f(world, n, p);
  }
}
}

TEST_CASE("FBX lights and cameras face the way the file says", "[threedim][fbx][light]")
{
  const auto scene = load(THREEDIM_TEST_DIR "/fbx-light-camera.fbx");
  REQUIRE(scene);
  REQUIRE(scene->roots);
  const auto same = [](QVector3D a, QVector3D b) {
    INFO(a.x() << " " << a.y() << " " << a.z());
    CHECK((a - b).length() < 1e-4f);
  };
  const QVector3D forward{0, 0, -1};
  int lights = 0, cameras = 0, meshes = 0;
  for(const auto& r : *scene->roots)
  {
    REQUIRE(r);
    visit(*r, {}, [&](const QMatrix4x4& world, const ossia::scene_node& n, const auto& p) {
      INFO(n.name);
      if(n.name.starts_with("Swinging"))
        return;
      if(ossia::get_if<ossia::light_component_ptr>(&p))
      {
        lights++;
        same(world.mapVector(forward), n.name == "Tilted" ? forward : QVector3D{0, -1, 0});
      }
      else if(ossia::get_if<ossia::camera_component_ptr>(&p))
      {
        cameras++;
        same(world.mapVector(forward), {1, 0, 0});
        same(world.mapVector({0, 1, 0}), {0, 1, 0});
      }
      else if(ossia::get_if<ossia::mesh_component_ptr>(&p))
      {
        // Under a light: it stays where it is.
        meshes++;
        same(world.map(QVector3D{0, 0, 0}), {1, 2, 3});
        same(world.mapVector({1, 0, 0}), {1, 0, 0});
        same(world.mapVector({0, 1, 0}), {0, 1, 0});
      }
    });
  }
  CHECK(lights == 2);
  CHECK(cameras == 1);
  CHECK(meshes == 1);
}

TEST_CASE(
    "FBX lights and cameras follow the animated node they are under",
    "[threedim][fbx][light][animation]")
{
  const auto scene = load(THREEDIM_TEST_DIR "/fbx-light-camera.fbx");
  REQUIRE(scene);
  REQUIRE(scene->animations);

  Threedim::AnimationPlayer player;
  player.inputs.scene_in.scene.state = scene;
  player.inputs.speed.value = 0.f;
  player.inputs.loop.value = false;
  player.inputs.clip_index.value = 0;

  // At t seconds the node above is at x = 2 t, turned by 45 t degrees about Y.
  for(const float t : {0.f, 1.f, 1.5f})
  {
    player.inputs.time.value = t;
    player();
    const auto state = player.outputs.scene_out.scene.state;
    REQUIRE(state);
    REQUIRE(state->roots);
    QMatrix4x4 parent;
    parent.translate(2.f * t, 0.f, 0.f);
    parent.rotate(45.f * t, 0.f, 1.f, 0.f);
    int lights = 0, cameras = 0;
    for(const auto& r : *state->roots)
      visit(*r, {}, [&](const QMatrix4x4& world, const ossia::scene_node& n, const auto& p) {
        const bool light = ossia::get_if<ossia::light_component_ptr>(&p);
        const bool camera = ossia::get_if<ossia::camera_component_ptr>(&p);
        if(!n.name.starts_with("Swinging") || !(light || camera))
          return;
        (light ? lights : cameras)++;
        INFO(n.name << " at " << t);
        // -Y turned by 90 degrees about X is -Z.
        const QVector3D local = light ? QVector3D{0, 0, -1} : QVector3D{1, 0, 0};
        CHECK((world.mapVector({0, 0, -1}) - parent.mapVector(local)).length() < 1e-3f);
        CHECK((world.map(QVector3D{}) - parent.map(QVector3D{})).length() < 1e-3f);
      });
    CHECK(lights == 1);
    CHECK(cameras == 1);
  }
}
