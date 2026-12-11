// The Scene Editor outside a document: its data model (add, remove,
// duplicate, reparent), the scene it sends out as the render graph flattens
// it, and the wireframe view with its picking. No GPU.

#include <Gfx/Graph/SceneGPUState.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <QGuiApplication>
#include <QImage>
#include <QPainter>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace Gfx::SceneEditor;
using Catch::Approx;

namespace
{
score::gfx::FlatScene flatten(const std::shared_ptr<const ossia::scene_state>& s)
{
  ossia::scene_spec spec;
  spec.state = s;
  score::gfx::FlatScene flat;
  score::gfx::flattenScene(spec, flat, 1.f);
  return flat;
}

void requireNear(QVector3D a, QVector3D b, float eps = 1e-3f)
{
  INFO("(" << a.x() << ", " << a.y() << ", " << a.z() << ") vs (" << b.x() << ", "
           << b.y() << ", " << b.z() << ")");
  REQUIRE((a - b).length() < eps);
}
}

TEST_CASE("Scene Editor data: names, removal, duplication", "[scene_editor]")
{
  SceneData s;
  const int a = s.add(NodeKind::Cube), b = s.add(NodeKind::Cube);
  REQUIRE(s.find(a)->name != s.find(b)->name);

  const int group = s.add(NodeKind::Empty);
  const int child = s.add(NodeKind::Sphere, group);
  const int grandchild = s.add(NodeKind::Light, child);
  REQUIRE(s.find(child)->parent == group);

  // A copy of a group copies what is under it, under the copy.
  const int copy = s.duplicate(group);
  REQUIRE(copy >= 0);
  REQUIRE(s.nodes.size() == 8);
  const auto under = s.childrenOf(copy);
  REQUIRE(under.size() == 1);
  REQUIRE(under[0] != child);
  REQUIRE(s.childrenOf(under[0]).size() == 1);
  REQUIRE(s.find(child)->parent == group);

  // Removing a group removes what is under it, and nothing else.
  s.remove(group);
  REQUIRE(s.find(group) == nullptr);
  REQUIRE(s.find(child) == nullptr);
  REQUIRE(s.find(grandchild) == nullptr);
  REQUIRE(s.nodes.size() == 5);
  REQUIRE(s.find(a) != nullptr);
}

TEST_CASE("Scene Editor data: one active camera", "[scene_editor]")
{
  SceneData s;
  const int c1 = s.add(NodeKind::Camera), c2 = s.add(NodeKind::Camera);
  REQUIRE(s.find(c1)->activeCamera);
  REQUIRE_FALSE(s.find(c2)->activeCamera);
  s.setActiveCamera(c2);
  REQUIRE_FALSE(s.find(c1)->activeCamera);
  REQUIRE(s.find(c2)->activeCamera);
}

TEST_CASE("Scene Editor data: reparenting keeps the node where it is", "[scene_editor]")
{
  SceneData s;
  const int group = s.add(NodeKind::Empty);
  s.find(group)->position = {3.f, 1.f, -2.f};
  s.find(group)->rotation = {20.f, 65.f, -10.f};
  s.find(group)->scale = {2.f, 2.f, 2.f};
  const int cube = s.add(NodeKind::Cube);
  s.find(cube)->position = {-1.f, 4.f, 0.5f};
  s.find(cube)->rotation = {0.f, 30.f, 45.f};

  const QMatrix4x4 before = s.worldMatrix(cube);
  REQUIRE(s.reparent(cube, group));
  REQUIRE(s.find(cube)->parent == group);
  const QMatrix4x4 after = s.worldMatrix(cube);
  for(int c = 0; c < 4; c++)
    requireNear(before.column(c).toVector3D(), after.column(c).toVector3D(), 2e-3f);

  // Not under itself, nor under its own child.
  REQUIRE_FALSE(s.reparent(group, cube));
  REQUIRE_FALSE(s.reparent(group, group));
  REQUIRE(s.reparent(cube, -1));
  requireNear(before.column(3).toVector3D(), s.worldMatrix(cube).column(3).toVector3D(), 2e-3f);
}

TEST_CASE("Scene Editor shapes are closed, outward and inside the unit box", "[scene_editor]")
{
  for(auto kind : {NodeKind::Cube, NodeKind::Sphere, NodeKind::Plane, NodeKind::Cylinder,
                   NodeKind::Cone, NodeKind::Torus})
  {
    INFO("kind " << int(kind));
    const auto sh = SceneBuilder::makeShape(kind);
    const auto& p = *sh.positions;
    const auto& n = *sh.normals;
    const auto& idx = *sh.indices;
    REQUIRE(p.size() > 0);
    REQUIRE(p.size() == n.size());
    REQUIRE(sh.texcoords->size() / 2 == p.size() / 3);
    REQUIRE(idx.size() % 3 == 0);
    for(float v : p)
      REQUIRE(std::abs(v) <= 0.5f + 1e-4f);
    for(uint32_t i : idx)
      REQUIRE(i < p.size() / 3);

    // Every triangle that has an area faces the way its vertices' normals do.
    int checked = 0;
    double volume = 0.;
    for(std::size_t t = 0; t + 2 < idx.size(); t += 3)
    {
      auto pos = [&](uint32_t i) { return QVector3D{p[3 * i], p[3 * i + 1], p[3 * i + 2]}; };
      auto nrm = [&](uint32_t i) { return QVector3D{n[3 * i], n[3 * i + 1], n[3 * i + 2]}; };
      const QVector3D a = pos(idx[t]), b = pos(idx[t + 1]), c = pos(idx[t + 2]);
      const QVector3D face = QVector3D::crossProduct(b - a, c - a);
      volume += QVector3D::dotProduct(a, QVector3D::crossProduct(b, c)) / 6.;
      if(face.length() < 1e-7f)
        continue;
      const QVector3D avg = nrm(idx[t]) + nrm(idx[t + 1]) + nrm(idx[t + 2]);
      REQUIRE(QVector3D::dotProduct(face.normalized(), avg.normalized()) > 0.3f);
      checked++;
    }
    REQUIRE(checked > 0);
    // Counter-clockwise from outside: a closed shape has a positive volume.
    if(kind != NodeKind::Plane)
      REQUIRE(volume > 0.01);
  }
}

TEST_CASE("Scene Editor scene, as the render graph flattens it", "[scene_editor]")
{
  SceneData s;
  const int group = s.add(NodeKind::Empty);
  s.find(group)->position = {10.f, 0.f, 0.f};
  s.find(group)->rotation = {0.f, 90.f, 0.f};
  const int cube = s.add(NodeKind::Cube, group);
  s.find(cube)->position = {0.f, 0.f, 2.f};
  s.find(cube)->color = {1.f, 0.25f, 0.f, 1.f};
  const int sphere = s.add(NodeKind::Sphere);
  const int light = s.add(NodeKind::Light, group);
  s.find(light)->light = LightKind::Spot;
  s.find(light)->outerCone = 30.f;
  const int cam = s.add(NodeKind::Camera);
  s.find(cam)->position = {0.f, 2.f, 8.f};
  s.find(cam)->fov = 60.f;
  const int cam2 = s.add(NodeKind::Camera);
  s.setActiveCamera(cam2);

  SceneBuilder builder;
  const auto state = builder.build(s);
  REQUIRE(state);
  REQUIRE(state->roots);
  REQUIRE(state->roots->size() == 4);

  auto flat = flatten(state);
  REQUIRE(flat.draws.size() == 2);
  REQUIRE(flat.loaderLights.size() == 1);
  REQUIRE(flat.cameras.size() == 2);

  // The cube: 2 along its parent's Z, the parent turned 90 degrees about Y
  // (so its Z is the world's X) and placed at x = 10.
  bool foundCube = false;
  for(const auto& dc : flat.draws)
  {
    REQUIRE(dc.material);
    if(dc.material->base_color_factor[1] == Approx(0.25f))
    {
      foundCube = true;
      requireNear(dc.worldTransform.column(3).toVector3D(), {12.f, 0.f, 0.f});
      REQUIRE(dc.material->base_color_factor[0] == Approx(1.f));
    }
  }
  REQUIRE(foundCube);
  requireNear(flat.loaderLights[0].worldTransform.column(3).toVector3D(), {10.f, 0.f, 0.f});
  REQUIRE(flat.loaderLights[0].light->type == ossia::light_type::spot);
  REQUIRE(flat.loaderLights[0].light->outer_cone_angle == Approx(30.f * 3.14159265f / 180.f));

  // The active camera is the one the document says.
  REQUIRE(flat.activeCameraIndex >= 0);
  REQUIRE(flat.activeCameraIndex < (int)flat.cameras.size());
  const auto& active = flat.cameras[flat.activeCameraIndex];
  requireNear(active.worldTransform.column(3).toVector3D(), s.find(cam2)->position);
  s.setActiveCamera(cam);
  flat = flatten(builder.build(s));
  REQUIRE(flat.activeCameraIndex >= 0);
  requireNear(
      flat.cameras[flat.activeCameraIndex].worldTransform.column(3).toVector3D(),
      {0.f, 2.f, 8.f});
  REQUIRE(flat.cameras[flat.activeCameraIndex].component->yfov
          == Approx(60.f * 3.14159265f / 180.f));

  // A hidden group hides what is under it: the cube and the light.
  s.find(group)->visible = false;
  flat = flatten(builder.build(s));
  REQUIRE(flat.draws.size() == 1);
  REQUIRE(flat.loaderLights.empty());
  (void)sphere;
}

TEST_CASE("Scene Editor: moving a node re-uploads no mesh", "[scene_editor]")
{
  SceneData s = SceneData::defaultScene();
  SceneBuilder builder;
  const auto first = builder.build(s);
  auto f1 = flatten(first);
  REQUIRE(f1.draws.size() == 2);

  s.nodes[0].position += QVector3D{1.f, 0.f, 0.f};
  const auto second = builder.build(s);
  REQUIRE(second != first);
  REQUIRE(second->version != first->version);
  auto f2 = flatten(second);
  REQUIRE(f2.draws.size() == 2);
  // Same mesh ids and same material objects: the GPU side keeps what it has.
  for(std::size_t i = 0; i < 2; i++)
  {
    REQUIRE(f1.draws[i].stable_id == f2.draws[i].stable_id);
    REQUIRE(f1.draws[i].material == f2.draws[i].material);
  }
  REQUIRE(f1.draws[0].stable_id != f1.draws[1].stable_id);

  // A colour change is another material object, on the same id.
  s.nodes[0].color = {0.f, 1.f, 0.f, 1.f};
  auto f3 = flatten(builder.build(s));
  REQUIRE(f3.draws[0].material != f2.draws[0].material);
  REQUIRE(f3.draws[0].material->stable_id == f2.draws[0].material->stable_id);
  REQUIRE(f3.draws[1].material == f2.draws[1].material);
}

TEST_CASE("Scene Editor view: draws, picks nodes and gizmo axes", "[scene_editor]")
{
  // Text needs an application; no window is opened.
  if(!QCoreApplication::instance())
  {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "test_threedim_scene_editor";
    static char* argv[] = {name, nullptr};
    static QGuiApplication app{argc, argv};
  }
  SceneData s = SceneData::defaultScene();
  const int cube = s.nodes[0].id;

  ViewportPainter vp;
  vp.selected = cube;
  vp.frame(s);
  QImage img{640, 480, QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  {
    QPainter p{&img};
    vp.paint(p, QRectF{0, 0, 640, 480}, s);
  }
  // Something of the selection colour was drawn.
  int orange = 0;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
    {
      const QColor c = img.pixelColor(x, y);
      orange += (c.red() > 220 && c.green() > 120 && c.green() < 200 && c.blue() < 90);
    }
  REQUIRE(orange > 50);

  // A corner of the cube is on the cube; far outside the scene is on nothing.
  QPointF corner;
  REQUIRE(vp.project(s.worldMatrix(cube).map(QVector3D{0.5f, 0.5f, 0.5f}), corner));
  REQUIRE(vp.pickNode(corner) == cube);
  REQUIRE(vp.pickNode({2., 2.}) == -1);

  // The tip of each move arrow picks its axis.
  for(int a = 0; a < 3; a++)
  {
    QPointF tip;
    REQUIRE(vp.project(vp.gizmoOrigin + 0.8f * vp.gizmoLength * vp.gizmoAxis[a], tip));
    REQUIRE(vp.pickGizmo(tip) == a);
  }

  // The eye's ray through a projected point passes through that point.
  QVector3D ro, rd;
  vp.ray(corner, ro, rd);
  const QVector3D target = s.worldMatrix(cube).map(QVector3D{0.5f, 0.5f, 0.5f});
  const QVector3D closest = ro + rd * QVector3D::dotProduct(target - ro, rd);
  requireNear(closest, target, 2e-2f);

  // A camera placed as the view looks the way the view does.
  SceneNode cam;
  cam.position = vp.camera.eye();
  cam.rotation = vp.camera.eulerRotation();
  const QVector3D forward = cam.orientation().rotatedVector({0.f, 0.f, -1.f});
  requireNear(forward, (vp.camera.target - vp.camera.eye()).normalized(), 1e-3f);
}

// Not a check: with SCENE_EDITOR_TEST_IMAGE=<file.png>, writes the view of a
// scene holding every kind of node, once per gizmo, for a look at the drawing.
TEST_CASE("Scene Editor view: picture", "[scene_editor][.picture]")
{
  const QByteArray out = qgetenv("SCENE_EDITOR_TEST_IMAGE");
  if(out.isEmpty())
    return;
  if(!QCoreApplication::instance())
  {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "test_threedim_scene_editor";
    static char* argv[] = {name, nullptr};
    static QGuiApplication app{argc, argv};
  }
  SceneData s;
  const int floor = s.add(NodeKind::Plane);
  s.find(floor)->scale = {8.f, 1.f, 8.f};
  const int group = s.add(NodeKind::Empty);
  s.find(group)->rotation = {0.f, 25.f, 0.f};
  int sel = -1;
  const NodeKind kinds[] = {NodeKind::Cube, NodeKind::Sphere, NodeKind::Cylinder,
                            NodeKind::Cone, NodeKind::Torus};
  for(int i = 0; i < 5; i++)
  {
    const int id = s.add(kinds[i], group);
    const float a = 2.f * 3.14159265f * i / 5.f;
    s.find(id)->position = {2.4f * std::cos(a), 0.5f, 2.4f * std::sin(a)};
    s.find(id)->color = QVector4D{0.3f + 0.15f * i, 0.9f - 0.15f * i, 0.4f, 1.f};
    if(i == 0)
    {
      s.find(id)->rotation = {0.f, 30.f, 0.f};
      sel = id;
    }
  }
  const int point = s.add(NodeKind::Light);
  s.find(point)->position = {0.f, 3.f, 0.f};
  const int spot = s.add(NodeKind::Light);
  s.find(spot)->light = LightKind::Spot;
  s.find(spot)->position = {-3.f, 3.f, 1.f};
  s.find(spot)->rotation = {-60.f, -70.f, 0.f};
  const int sun = s.add(NodeKind::Light);
  s.find(sun)->light = LightKind::Directional;
  s.find(sun)->position = {3.f, 3.5f, -2.f};
  s.find(sun)->rotation = {-50.f, 40.f, 0.f};
  const int cam = s.add(NodeKind::Camera);
  s.find(cam)->position = {4.5f, 2.f, 4.5f};
  s.find(cam)->rotation = {-15.f, 45.f, 0.f};
  const int hidden = s.add(NodeKind::Cube);
  s.find(hidden)->position = {-3.f, 0.5f, -3.f};
  s.find(hidden)->visible = false;

  QImage img{1920, 620, QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  QPainter p{&img};
  for(int m = 0; m < 3; m++)
  {
    ViewportPainter vp;
    vp.selected = sel;
    vp.mode = GizmoMode(m);
    vp.frame(s);
    vp.paint(p, QRectF{640. * m, 0, 638, 620}, s);
  }
  p.end();
  REQUIRE(img.save(QString::fromLocal8Bit(out)));
}

TEST_CASE("Scene Editor default scene: the camera looks at the cube", "[scene_editor]")
{
  const SceneData s = SceneData::defaultScene();
  const SceneNode* cam{};
  for(auto& n : s.nodes)
    if(n.kind == NodeKind::Camera)
      cam = &n;
  REQUIRE(cam);
  REQUIRE(cam->activeCamera);
  const QVector3D forward = cam->orientation().rotatedVector({0.f, 0.f, -1.f});
  requireNear(forward, (QVector3D{0.f, 0.5f, 0.f} - cam->position).normalized());
}
