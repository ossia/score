// The Scene Editor outside a document: its data model (add, remove,
// duplicate, reparent), the scene it sends out as the render graph flattens
// it, and the wireframe view with its picking. No GPU.

#include <Gfx/Graph/SceneGPUState.hpp>
#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Node.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QImage>
#include <QPainter>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <limits>
#include <random>
#include <thread>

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

// Text and widgets need an application; no window is shown.
void ensureApp()
{
  if(QCoreApplication::instance())
    return;
  qputenv("QT_QPA_PLATFORM", "offscreen");
  static int argc = 1;
  static char name[] = "test_threedim_scene_editor";
  static char* argv[] = {name, nullptr};
  static QApplication app{argc, argv};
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

TEST_CASE("Scene Editor data: a new node is not in another one", "[scene_editor]")
{
  SceneData s;
  const QVector3D step{0.5f, 0.f, 0.5f};
  const int first = s.add(NodeKind::Cube);
  s.find(first)->position = {1.f, 2.f, 3.f};
  const auto copied = s.subtree(first);
  // One after the other, however many.
  for(int i = 1; i <= 4; i++)
  {
    const int id = s.paste(copied);
    s.moveApart(id, step);
    requireNear(s.find(id)->position, QVector3D{1.f, 2.f, 3.f} + float(i) * step);
  }
  // A place that was left is free again.
  s.remove(first);
  const int id = s.paste(copied);
  s.moveApart(id, step);
  requireNear(s.find(id)->position, {1.f, 2.f, 3.f});
  // Under another parent it is another place.
  const int group = s.add(NodeKind::Empty);
  const int in = s.paste(copied, group);
  s.moveApart(in, step);
  requireNear(s.find(in)->position, {1.f, 2.f, 3.f});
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

TEST_CASE("Scene Editor data: a node is not put where it would be deformed", "[scene_editor]")
{
  SceneData s;
  const int floor = s.add(NodeKind::Plane);
  s.find(floor)->position = {1.f, 0.f, 0.f};
  s.find(floor)->scale = {10.f, 1.f, 10.f};
  const int cube = s.add(NodeKind::Cube);
  s.find(cube)->position = {2.f, 3.f, -1.f};
  auto same = [&](const QMatrix4x4& a, const QMatrix4x4& b) {
    for(int c = 0; c < 4; c++)
      requireNear(a.column(c).toVector3D(), b.column(c).toVector3D(), 2e-3f);
  };

  // Straight, or turned by a right angle: it keeps its shape there.
  for(const QVector3D turn : {QVector3D{}, QVector3D{90.f, 0.f, 0.f}})
  {
    s.find(cube)->rotation = turn;
    const QMatrix4x4 before = s.worldMatrix(cube);
    REQUIRE(s.reparent(cube, floor));
    same(s.worldMatrix(cube), before);
    REQUIRE(s.reparent(cube, -1));
    same(s.worldMatrix(cube), before);
  }

  // Turned to the side: no transform keeps it a cube there, and it stays.
  s.find(cube)->rotation = {30.f, 0.f, 0.f};
  const SceneData before = s;
  REQUIRE(s.wouldDeform(cube, floor));
  REQUIRE_FALSE(s.reparent(cube, floor));
  REQUIRE(s == before);

  // Turned once it is there, it is slanted, and can still be taken out: where
  // it was, straightened.
  s.find(cube)->rotation = {};
  REQUIRE(s.reparent(cube, floor));
  s.find(cube)->rotation = {30.f, 0.f, 0.f};
  const QVector3D at = s.worldMatrix(cube).column(3).toVector3D();
  REQUIRE(s.reparent(cube, -1));
  const QMatrix4x4 out = s.worldMatrix(cube);
  requireNear(out.column(3).toVector3D(), at, 2e-3f);
  for(int a = 0; a < 3; a++)
    REQUIRE(std::abs(QVector3D::dotProduct(
                out.column(a).toVector3D().normalized(),
                out.column((a + 1) % 3).toVector3D().normalized()))
            < 1e-3f);

  // A mirrored node stays mirrored.
  s.find(cube)->rotation = {20.f, 40.f, 10.f};
  s.find(cube)->scale = {1.f, -2.f, 1.f};
  const int group = s.add(NodeKind::Empty);
  s.find(group)->rotation = {0.f, 35.f, 0.f};
  s.find(group)->scale = {3.f, 3.f, 3.f};
  const QMatrix4x4 mirrored = s.worldMatrix(cube);
  REQUIRE(s.reparent(cube, group));
  same(s.worldMatrix(cube), mirrored);
}

TEST_CASE("Scene Editor data: a Part is under its Input, and nothing is under a Part", "[scene_editor]")
{
  SceneData s;
  const int input = s.add(NodeKind::Input), other = s.add(NodeKind::Input);
  const int part = s.add(NodeKind::Part, input);
  const int cube = s.add(NodeKind::Cube);
  const int group = s.add(NodeKind::Empty);

  REQUIRE_FALSE(s.reparent(cube, part));
  REQUIRE(s.paste(s.subtree(cube), part) == -1);
  for(int parent : {-1, group, cube, part})
  {
    REQUIRE_FALSE(s.reparent(part, parent));
    REQUIRE(s.paste(s.subtree(part), parent) == -1);
  }
  REQUIRE(s.find(part)->parent == input);
  REQUIRE(s.nodes.size() == 5);

  // Another Input takes it, and so does a copy of its Input.
  REQUIRE(s.reparent(part, other));
  REQUIRE(s.paste(s.subtree(part), input) >= 0);
  const int copy = s.duplicate(other);
  REQUIRE(copy >= 0);
  REQUIRE(s.childrenOf(copy).size() == 1);
}

namespace
{
//! Groups in groups and shapes, some hidden, under nodes that can be anywhere
//! in the list.
SceneData manyNodes(int count)
{
  std::mt19937 rng{42};
  auto pick = [&](int n) { return int(rng() % std::uint32_t(n)); };
  SceneData s;
  s.nodes.resize(count);
  s.nextId = count + 1;
  for(int i = 0; i < count; i++)
  {
    auto& n = s.nodes[i];
    n.id = i + 1;
    n.kind = i % 3 == 0 ? NodeKind::Empty : NodeKind::Cube;
    n.name = QStringLiteral("node %1").arg(i);
    n.position = {float(pick(9)), float(pick(9)), float(pick(9))};
    n.rotation = {0.f, float(pick(360)), 0.f};
    n.visible = pick(10) != 0;
    // A node with a lower id: never under itself.
    n.parent = i == 0 || pick(8) == 0 ? -1 : 1 + pick(i);
  }
  std::shuffle(s.nodes.begin(), s.nodes.end(), rng);
  return s;
}
}

TEST_CASE("Scene Editor index: what the scene says node by node", "[scene_editor]")
{
  SceneData s = manyNodes(500);
  // A damaged document: the parent does not exist.
  s.nodes[17].parent = 100000;
  SceneIndex index{s};
  index.place(s);
  REQUIRE(index.find(100000) == -1);
  std::size_t underSomething = 0;
  for(int32_t i = 0; i < int32_t(s.nodes.size()); i++)
  {
    const auto& n = s.nodes[i];
    REQUIRE(index.find(n.id) == i);
    std::vector<int32_t> children;
    for(int32_t c : index.children(i))
      children.push_back(s.nodes[c].id);
    REQUIRE(children == s.childrenOf(n.id));
    underSomething += children.size();

    const QMatrix4x4 world = s.worldMatrix(n.id);
    for(int c = 0; c < 4; c++)
      requireNear(
          index.world(i).column(c).toVector3D(), world.column(c).toVector3D(), 1e-2f);
    bool visible = true;
    for(auto* a = &n; a; a = s.find(a->parent))
      visible = visible && a->visible;
    REQUIRE(index.visible(i) == visible);
  }
  REQUIRE(index.children(-1).size() + underSomething == s.nodes.size());

  // Made again for another scene, and for none.
  SceneData two;
  two.add(NodeKind::Cube, two.add(NodeKind::Empty));
  index.build(two);
  REQUIRE(index.children(-1).size() == 1);
  REQUIRE(index.children(0).size() == 1);
  index.build({});
  REQUIRE(index.children(-1).empty());
  REQUIRE(index.find(1) == -1);
}

// Not run by default, as a busy machine changes the result:
// `test_threedim_scene_editor "[.bench]"`.
TEST_CASE("Scene Editor index: ten times the nodes is about ten times the work", "[.bench]")
{
  ensureApp();
  // The best of a few runs, against a bound far from both what is expected
  // (10) and what going through the list for each node costs (100).
  auto cost = [](int count) {
    const SceneData s = manyNodes(count);
    SceneBuilder b;
    b.build(s);
    ViewportPainter vp;
    vp.setViewRect({0, 0, 800, 600});
    qint64 best = std::numeric_limits<qint64>::max();
    for(int k = 0; k < 7; k++)
    {
      QElapsedTimer t;
      t.start();
      b.build(s);
      vp.castRay(s, {400, 300});
      SceneData edited = s;
      edited.remove(edited.nodes.front().id);
      best = std::min(best, t.nsecsElapsed());
    }
    return double(best);
  };
  const double few = cost(800), many = cost(8000);
  INFO(few << " ns, then " << many << " ns");
  REQUIRE(many < 40. * few);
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

// That nothing is uploaded then is in tests/gfx/GfxGeometryViewerScene.cpp.
TEST_CASE("Scene Editor: a node that moves keeps its mesh and its material", "[scene_editor]")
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
  ensureApp();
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

  // Every handle of every gizmo is found where it is drawn.
  for(auto mode : {GizmoMode::Move, GizmoMode::Rotate, GizmoMode::Scale, GizmoMode::Universal})
  {
    vp.mode = mode;
    QPainter p{&img};
    vp.paint(p, QRectF{0, 0, 640, 480}, s);
    p.end();
    for(int h = Gfx::SceneEditor::Handle::MoveX; h <= Gfx::SceneEditor::Handle::ScaleUniform; h++)
    {
      if(!vp.hasHandle(h))
        continue;
      INFO("mode " << int(mode) << " handle " << h);
      QPointF at;
      REQUIRE(vp.project(vp.handlePoint(h), at));
      REQUIRE(vp.pickGizmo(at) == h);
    }
  }
  vp.mode = GizmoMode::Move;
  {
    QPainter p{&img};
    vp.paint(p, QRectF{0, 0, 640, 480}, s);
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
  ensureApp();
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

  QImage img{1920, 1240, QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  QPainter p{&img};
  {
    ViewportPainter vp;
    vp.selected = sel;
    vp.frame(s, sel);
    vp.camera.distance *= 2.2f;
    vp.paint(p, QRectF{0, 620, 958, 620}, s);
    vp.localAxes = true;
    vp.paint(p, QRectF{960, 620, 958, 620}, s);
  }
  for(int m = 1; m < 4; m++)
  {
    ViewportPainter vp;
    vp.selected = sel;
    vp.mode = GizmoMode(m);
    vp.frame(s);
    vp.paint(p, QRectF{640. * (m - 1), 0, 638, 620}, s);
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

// ---------------------------------------------------------------------------
// The view driven with the mouse, the way the editor drives it: every edit
// comes back through setScene() and a repaint, so the gizmo follows the node
// while it is dragged.
namespace
{
struct Rig
{
  Viewport vp;
  SceneData scene;
  int edits{}, finished{}, cancelled{};
  int32_t selectedByClick{-2};

  explicit Rig(const SceneData& s, int32_t selected, GizmoMode mode)
      : scene{s}
  {
    vp.resize(800, 600);
    vp.setScene(scene);
    vp.setSelected(selected);
    vp.setMode(mode);
    vp.onEdited = [this](const SceneData& e) {
      scene = e;
      edits++;
      vp.setScene(scene);
      vp.grab();
    };
    vp.onEditFinished = [this] { finished++; };
    vp.onEditCancelled = [this] { cancelled++; };
    vp.onSelected = [this](int32_t id) { selectedByClick = id; };
    vp.grab();
  }

  void mouse(QEvent::Type t, QPointF pos, Qt::MouseButton b, Qt::MouseButtons bs,
             Qt::KeyboardModifiers m = {})
  {
    QMouseEvent ev{t, pos, vp.mapToGlobal(pos), b, bs, m};
    QCoreApplication::sendEvent(&vp, &ev);
  }
  void press(QPointF p) { mouse(QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton); }
  void move(QPointF p, Qt::KeyboardModifiers m = {})
  {
    mouse(QEvent::MouseMove, p, Qt::NoButton, Qt::LeftButton, m);
  }
  void release(QPointF p) { mouse(QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton); }
  QPointF at(QVector3D world)
  {
    QPointF s;
    REQUIRE(vp.painter().project(world, s));
    return s;
  }
};

SceneData oneCube(bool underGroup)
{
  SceneData s;
  int parent = -1;
  if(underGroup)
  {
    parent = s.add(NodeKind::Empty);
    s.find(parent)->position = {-1.f, 0.f, 1.f};
    s.find(parent)->rotation = {0.f, 40.f, 0.f};
    s.find(parent)->scale = {2.f, 2.f, 2.f};
  }
  const int cube = s.add(NodeKind::Cube, parent);
  s.find(cube)->position = {1.f, 0.5f, -1.f};
  s.find(cube)->rotation = {0.f, 20.f, 0.f};
  return s;
}
}

TEST_CASE("Scene Editor gizmo: an axis drag follows the mouse, step after step", "[scene_editor]")
{
  ensureApp();
  for(bool underGroup : {false, true})
    for(int axis = 0; axis < 3; axis++)
    {
      INFO("under a group: " << underGroup << ", axis " << axis);
      const SceneData s = oneCube(underGroup);
      const int cube = s.nodes.back().id;
      Rig rig{s, cube, GizmoMode::Move};
      const QVector3D start = s.worldMatrix(cube).column(3).toVector3D();
      const QVector3D dir = rig.vp.painter().gizmoAxis[axis];
      const QVector3D grab = rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::MoveX + axis);

      // The screen points are taken before the drag: the mouse does not know
      // that the gizmo moves.
      std::vector<QPointF> path;
      for(int k = 1; k <= 12; k++)
        path.push_back(rig.at(grab + dir * (0.15f * k)));
      rig.press(rig.at(grab));
      for(int k = 1; k <= 12; k++)
      {
        rig.move(path[k - 1]);
        const QVector3D now = rig.scene.worldMatrix(cube).column(3).toVector3D();
        requireNear(now, start + dir * (0.15f * k), 0.02f);
      }
      rig.release(path.back());
      REQUIRE(rig.edits == 12);
      REQUIRE(rig.finished == 1);
    }
}

TEST_CASE("Scene Editor gizmo: plane and free moves", "[scene_editor]")
{
  ensureApp();
  const SceneData s = oneCube(true);
  const int cube = s.nodes.back().id;
  const QVector3D start = s.worldMatrix(cube).column(3).toVector3D();
  {
    // The ground plane: normal Y.
    Rig rig{s, cube, GizmoMode::Move};
    const QVector3D grab = rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::PlaneY);
    const QVector3D delta{1.2f, 0.f, 0.7f};
    const QPointF to = rig.at(grab + delta);
    rig.press(rig.at(grab));
    rig.move(rig.at(grab + 0.5f * delta));
    rig.move(to);
    rig.release(to);
    requireNear(rig.scene.worldMatrix(cube).column(3).toVector3D(), start + delta, 0.02f);
  }
  {
    // The centre: in the plane of the screen, so the depth is kept.
    Rig rig{s, cube, GizmoMode::Move};
    const QPointF from = rig.at(start);
    rig.press(from);
    rig.move(from + QPointF{60., -40.});
    rig.release(from + QPointF{60., -40.});
    const QVector3D now = rig.scene.worldMatrix(cube).column(3).toVector3D();
    const QVector3D eye = rig.vp.camera().eye();
    const QVector3D viewDir = (eye - start).normalized();
    REQUIRE(std::abs(QVector3D::dotProduct(now - start, viewDir)) < 1e-2f);
    const QPointF where = rig.at(now);
    REQUIRE(std::abs(where.x() - (from.x() + 60.)) < 1.5);
    REQUIRE(std::abs(where.y() - (from.y() - 40.)) < 1.5);
  }
}

TEST_CASE("Scene Editor gizmo: rotation about each axis", "[scene_editor]")
{
  ensureApp();
  for(bool underGroup : {false, true})
    for(int axis = 0; axis < 3; axis++)
    {
      INFO("under a group: " << underGroup << ", axis " << axis);
      const SceneData s = oneCube(underGroup);
      const int cube = s.nodes.back().id;
      Rig rig{s, cube, GizmoMode::Rotate};
      auto& vp = rig.vp.painter();
      const QVector3D o = vp.gizmoOrigin, a = vp.gizmoAxis[axis];
      const QVector3D grab = vp.handlePoint(Gfx::SceneEditor::Handle::RotX + axis);
      const float degrees = 35.f;
      const QVector3D target
          = o + QQuaternion::fromAxisAndAngle(a, degrees).rotatedVector(grab - o);
      // Along the ring, as a hand would.
      std::vector<QPointF> path;
      for(int k = 1; k <= 7; k++)
        path.push_back(rig.at(
            o + QQuaternion::fromAxisAndAngle(a, degrees * k / 7.f).rotatedVector(grab - o)));
      (void)target;
      rig.press(rig.at(grab));
      for(auto& pt : path)
        rig.move(pt);
      rig.release(path.back());
      REQUIRE(rig.finished == 1);

      // The node turned about that world axis, the right way round, and stayed
      // where it was.
      auto worldRotation = [&](const SceneData& sc) {
        QMatrix4x4 m = sc.worldMatrix(cube);
        QMatrix3x3 r;
        for(int c = 0; c < 3; c++)
        {
          const QVector3D col = m.column(c).toVector3D().normalized();
          r(0, c) = col.x();
          r(1, c) = col.y();
          r(2, c) = col.z();
        }
        return QQuaternion::fromRotationMatrix(r);
      };
      const QQuaternion delta = worldRotation(rig.scene) * worldRotation(s).inverted();
      QVector3D gotAxis;
      float gotAngle{};
      delta.getAxisAndAngle(&gotAxis, &gotAngle);
      if(QVector3D::dotProduct(gotAxis, a) < 0.f)
      {
        gotAxis = -gotAxis;
        gotAngle = -gotAngle;
      }
      INFO("angle " << gotAngle);
      REQUIRE(QVector3D::dotProduct(gotAxis, a) > 0.999f);
      // A ring seen from its edge follows the mouse along its tangent: the
      // same way round, not to the degree.
      REQUIRE(gotAngle > 0.6f * degrees);
      REQUIRE(gotAngle < 1.4f * degrees);
      requireNear(
          rig.scene.worldMatrix(cube).column(3).toVector3D(),
          s.worldMatrix(cube).column(3).toVector3D(), 1e-3f);
    }
}

TEST_CASE("Scene Editor gizmo: rotation in the open is exact, and snaps", "[scene_editor]")
{
  ensureApp();
  // Seen from above, the ring about Y is a circle on the screen.
  const SceneData s = oneCube(false);
  const int cube = s.nodes.back().id;
  Rig rig{s, cube, GizmoMode::Rotate};
  rig.vp.painter().camera.pitch = 70.f;
  rig.vp.grab();
  auto& vp = rig.vp.painter();
  const QVector3D o = vp.gizmoOrigin, a = vp.gizmoAxis[1];
  const QVector3D grab = vp.handlePoint(Gfx::SceneEditor::Handle::RotY);
  auto turned = [&](float deg) {
    return o + QQuaternion::fromAxisAndAngle(a, deg).rotatedVector(grab - o);
  };
  const QPointF p1 = rig.at(turned(20.f)), p2 = rig.at(turned(50.f)), p3 = rig.at(turned(53.f));
  rig.press(rig.at(grab));
  rig.move(p1);
  REQUIRE(rig.scene.find(cube)->rotation.y() == Approx(40.f).margin(0.3));
  rig.move(p2);
  REQUIRE(rig.scene.find(cube)->rotation.y() == Approx(70.f).margin(0.3));
  // Ctrl: steps of 15 degrees of turn; 53 is nearest to 60.
  rig.move(p3, Qt::ControlModifier);
  REQUIRE(rig.scene.find(cube)->rotation.y() == Approx(80.f).margin(0.05));
  rig.release(p3);
}

TEST_CASE("Scene Editor gizmo: scale", "[scene_editor]")
{
  ensureApp();
  for(int axis = 0; axis < 3; axis++)
  {
    INFO("axis " << axis);
    const SceneData s = oneCube(true);
    const int cube = s.nodes.back().id;
    Rig rig{s, cube, GizmoMode::Scale};
    auto& vp = rig.vp.painter();
    const QVector3D o = vp.gizmoOrigin, a = vp.scaleAxis[axis];
    const QVector3D grab = vp.handlePoint(Gfx::SceneEditor::Handle::ScaleX + axis);
    // Twice as far from the centre: twice the size, along the node's own axis.
    const QPointF mid = rig.at(o + 1.5f * (grab - o)), to = rig.at(o + 2.f * (grab - o));
    rig.press(rig.at(grab));
    rig.move(mid);
    REQUIRE(rig.scene.find(cube)->scale[axis] == Approx(1.5f).margin(0.03));
    rig.move(to);
    rig.release(to);
    for(int k = 0; k < 3; k++)
      REQUIRE(rig.scene.find(cube)->scale[k] == Approx(k == axis ? 2.f : 1.f).margin(0.03));
    (void)a;
  }
  {
    const SceneData s = oneCube(false);
    const int cube = s.nodes.back().id;
    Rig rig{s, cube, GizmoMode::Scale};
    const QPointF c = rig.at(rig.vp.painter().gizmoOrigin);
    rig.press(c);
    rig.move(c + QPointF{125., 0.});
    rig.release(c + QPointF{125., 0.});
    for(int k = 0; k < 3; k++)
      REQUIRE(rig.scene.find(cube)->scale[k] == Approx(2.f).margin(0.01));
  }
}

TEST_CASE("Scene Editor view: Escape gives a drag up; a click selects, a drag orbits", "[scene_editor]")
{
  ensureApp();
  const SceneData s = oneCube(false);
  const int cube = s.nodes.back().id;
  {
    Rig rig{s, cube, GizmoMode::Move};
    const QVector3D grab = rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::MoveX);
    const QPointF to = rig.at(grab + QVector3D{1.f, 0.f, 0.f});
    rig.press(rig.at(grab));
    rig.move(to);
    REQUIRE(rig.scene.find(cube)->position.x() == Approx(2.f).margin(0.02));
    QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QCoreApplication::sendEvent(&rig.vp, &esc);
    REQUIRE(rig.cancelled == 1);
    REQUIRE(rig.finished == 0);
    REQUIRE(rig.vp.scene().find(cube)->position.x() == Approx(1.f));
    // The button is still down: moving does nothing more.
    rig.move(to + QPointF{30., 0.});
    REQUIRE(rig.edits == 1);
    rig.release(to);
  }
  {
    Rig rig{s, -1, GizmoMode::Move};
    const QPointF corner = rig.at(s.worldMatrix(cube).map(QVector3D{0.5f, 0.5f, 0.5f}));
    rig.press(corner);
    rig.release(corner);
    REQUIRE(rig.selectedByClick == cube);

    // A drag from the same place turns the view and leaves the selection.
    rig.selectedByClick = -2;
    const float yaw = rig.vp.camera().yaw;
    rig.press(corner);
    rig.move(corner + QPointF{50., 0.});
    rig.release(corner + QPointF{50., 0.});
    REQUIRE(rig.selectedByClick == -2);
    REQUIRE(rig.vp.camera().yaw != Approx(yaw));
    REQUIRE(rig.edits == 0);
  }
}

TEST_CASE("Scene Editor data: copy and paste of a subtree", "[scene_editor]")
{
  SceneData s;
  const int group = s.add(NodeKind::Empty);
  const int child = s.add(NodeKind::Camera, group);
  s.find(child)->activeCamera = true;
  const int leaf = s.add(NodeKind::Light, child);
  const int other = s.add(NodeKind::Cube);

  const auto copied = s.subtree(group);
  REQUIRE(copied.size() == 3);
  REQUIRE(copied[0].id == group);

  // Into another scene: ids are new, the shape of the tree is kept.
  SceneData t;
  const int cube = t.add(NodeKind::Cube);
  const int root = t.paste(copied, -1);
  REQUIRE(root >= 0);
  REQUIRE(root != cube);
  REQUIRE(t.nodes.size() == 4);
  const auto under = t.childrenOf(root);
  REQUIRE(under.size() == 1);
  REQUIRE(t.find(under[0])->kind == NodeKind::Camera);
  REQUIRE_FALSE(t.find(under[0])->activeCamera);
  REQUIRE(t.childrenOf(under[0]).size() == 1);

  // Twice in the same scene: two names, under the parent asked for.
  const int again = s.paste(copied, other);
  REQUIRE(s.find(again)->parent == other);
  REQUIRE(s.find(again)->name != s.find(group)->name);
  REQUIRE(s.find(child)->activeCamera);
  (void)leaf;
}

TEST_CASE("Scene Editor view: keys", "[scene_editor]")
{
  ensureApp();
  SceneData s = oneCube(true);
  const int cube = s.nodes.back().id;
  const int cam = s.add(NodeKind::Camera);
  s.find(cam)->position = {3.f, 2.f, 5.f};
  s.find(cam)->rotation = {-10.f, 30.f, 0.f};
  s.find(cam)->fov = 40.f;
  s.setActiveCamera(cam);
  Rig rig{s, cube, GizmoMode::Move};
  auto press = [&](int key, Qt::KeyboardModifiers m = {}) {
    QKeyEvent ev{QEvent::KeyPress, key, m};
    QCoreApplication::sendEvent(&rig.vp, &ev);
  };
  auto world = [&] { return rig.scene.worldMatrix(cube).column(3).toVector3D(); };

  // Arrows: steps of the world, though the parent is turned and twice as big.
  const QVector3D start = world();
  press(Qt::Key_Right);
  requireNear(world(), start + QVector3D{0.1f, 0.f, 0.f}, 1e-4f);
  press(Qt::Key_Up, Qt::ShiftModifier);
  requireNear(world(), start + QVector3D{0.1f, 0.f, -1.f}, 1e-4f);
  press(Qt::Key_PageUp, Qt::ControlModifier);
  requireNear(world(), start + QVector3D{0.1f, 0.01f, -1.f}, 1e-4f);
  REQUIRE(rig.finished == 3);

  // Gizmo, axes, visibility.
  press(Qt::Key_E);
  REQUIRE(rig.vp.mode() == GizmoMode::Rotate);
  press(Qt::Key_R);
  REQUIRE(rig.vp.mode() == GizmoMode::Scale);
  press(Qt::Key_T);
  REQUIRE(rig.vp.mode() == GizmoMode::Universal);
  press(Qt::Key_X);
  REQUIRE(rig.vp.localAxes());
  press(Qt::Key_H);
  REQUIRE_FALSE(rig.scene.find(cube)->visible);
  press(Qt::Key_H);
  REQUIRE(rig.scene.find(cube)->visible);

  // Views.
  press(Qt::Key_7);
  REQUIRE(rig.vp.camera().pitch == Approx(89.f));
  press(Qt::Key_3);
  REQUIRE(rig.vp.camera().yaw == Approx(90.f));
  REQUIRE(rig.vp.camera().pitch == Approx(0.f));
  press(Qt::Key_1, Qt::ControlModifier);
  REQUIRE(rig.vp.camera().yaw == Approx(180.f));
  // Through the active camera: its place, its direction, its angle.
  press(Qt::Key_0);
  requireNear(rig.vp.camera().eye(), {3.f, 2.f, 5.f}, 1e-3f);
  const QVector3D forward = s.find(cam)->orientation().rotatedVector({0.f, 0.f, -1.f});
  requireNear(
      (rig.vp.camera().target - rig.vp.camera().eye()).normalized(), forward, 1e-3f);
  REQUIRE(rig.vp.camera().fov == Approx(40.f));
  const float d = rig.vp.camera().distance;
  press(Qt::Key_Plus);
  REQUIRE(rig.vp.camera().distance < d);

  // Tab goes through the nodes and wraps; Escape selects nothing.
  rig.selectedByClick = -2;
  press(Qt::Key_Tab);
  REQUIRE(rig.selectedByClick == cam);
  press(Qt::Key_Tab);
  REQUIRE(rig.selectedByClick == rig.scene.nodes.front().id);
  press(Qt::Key_Backtab);
  REQUIRE(rig.selectedByClick == cam);
  press(Qt::Key_Escape);
  REQUIRE(rig.selectedByClick == -1);
  REQUIRE(rig.vp.selected() == -1);
  // With nothing selected the arrows do nothing.
  const int edits = rig.edits;
  press(Qt::Key_Left);
  REQUIRE(rig.edits == edits);

  // A letter with Ctrl is not the view's: the editor's shortcuts get it.
  QKeyEvent ctrlD{QEvent::KeyPress, Qt::Key_D, Qt::ControlModifier};
  REQUIRE_FALSE(rig.vp.handleKey(&ctrlD));
  QKeyEvent ctrlR{QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier};
  REQUIRE_FALSE(rig.vp.handleKey(&ctrlR));
  REQUIRE(rig.vp.mode() == GizmoMode::Universal);
  REQUIRE_FALSE(Viewport::shortcutHelp().isEmpty());
}

// ---------------------------------------------------------------------------
// Asset nodes, with a parser of our own in place of the Asset Loader's.
namespace
{
std::shared_ptr<const ossia::scene_state> fakeScene(std::string_view bytes, std::string_view name)
{
  // "volume": a file that loads, with nothing the 3D view draws.
  if(bytes == "volume")
  {
    auto node = std::make_shared<ossia::scene_node>();
    node->children = std::make_shared<std::vector<ossia::scene_payload>>(
        std::vector<ossia::scene_payload>{
            ossia::volume_component_ptr(std::make_shared<ossia::volume_component>())});
    auto st = std::make_shared<ossia::scene_state>();
    st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
        std::vector<ossia::scene_node_ptr>{node});
    return st;
  }
  // "lit": the triangle with a light and a camera next to it.
  const bool lit = bytes == "lit";
  if(bytes != "triangle" && !lit)
    return {};
  auto verts = std::make_shared<std::vector<float>>(
      std::vector<float>{0.f, 0.f, 0.f, 2.f, 0.f, 0.f, 0.f, 3.f, 0.f});
  auto res = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(verts, verts->data());
  bd.byte_size = int64_t(verts->size() * sizeof(float));
  res->resource = std::move(bd);

  auto mat = std::make_shared<ossia::material_component>();
  mat->base_color_factor[0] = 0.125f;

  ossia::mesh_primitive prim;
  prim.vertex_count = 3;
  prim.vertex_buffers.push_back(res);
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.byte_stride = 12;
  prim.attributes.push_back(a);
  prim.material = mat;
  prim.stable_id = ossia::mint_stable_id();
  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));

  // The file's own node moves its mesh by 10 along Z.
  ossia::scene_transform xf;
  xf.translation[2] = 10.f;
  auto node = std::make_shared<ossia::scene_node>();
  node->name = std::string(name);
  std::vector<ossia::scene_payload> payloads{xf, ossia::mesh_component_ptr(mesh)};
  if(lit)
  {
    payloads.push_back(ossia::light_component_ptr(std::make_shared<ossia::light_component>()));
    payloads.push_back(ossia::camera_component_ptr(std::make_shared<ossia::camera_component>()));
  }
  node->children
      = std::make_shared<std::vector<ossia::scene_payload>>(std::move(payloads));

  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{mat});
  return st;
}

//! On which kind of thread the last file was read.
std::atomic_bool readOnQtPool{}, readOnGuiThread{};

std::shared_ptr<const ossia::scene_state> fakeParser(std::string_view path)
{
  readOnQtPool = QThreadPool::globalInstance()->contains(QThread::currentThread());
  readOnGuiThread = QThread::currentThread() == qApp->thread();
  QFile f{QString::fromUtf8(path.data(), qsizetype(path.size()))};
  if(!f.open(QIODevice::ReadOnly))
    return {};
  return fakeScene(f.readAll().toStdString(), path);
}

bool waitFor(const std::function<bool()>& done)
{
  QElapsedTimer t;
  t.start();
  while(!done() && t.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  return done();
}
}

namespace
{
//! Keeps the files that are loaded, as the process does for its nodes.
struct KeepAssets
{
  QObject guard;
  std::vector<std::shared_ptr<const LoadedAsset>> assets;
  KeepAssets()
  {
    auto& cache = AssetCache::instance();
    QObject::connect(&cache, &AssetCache::changed, &guard, [this, &cache](const QString& path) {
      assets.push_back(cache.get(path));
    });
  }
};

void writeText(const QString& file, const char* text)
{
  QFile f{file};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  f.write(text);
}
}

TEST_CASE("Scene Editor assets: a file is let go with its last user", "[scene_editor]")
{
  ensureApp();
  AssetCache::setParser(&fakeParser);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString file = dir.filePath("tri.obj");
  writeText(file, "triangle");
  auto& cache = AssetCache::instance();
  std::weak_ptr<const LoadedAsset> asset;
  std::weak_ptr<const ossia::scene_state> state;
  {
    KeepAssets keep;
    REQUIRE_FALSE(cache.get(file));
    REQUIRE(waitFor([&] { return keep.assets.size() == 1; }));
    // With the other long tasks: Qt's pool is for what is over in a moment.
    CHECK_FALSE(readOnQtPool);
    CHECK_FALSE(readOnGuiThread);
    asset = keep.assets[0];
    state = keep.assets[0]->state;
    // One for everybody.
    REQUIRE(cache.get(file) == keep.assets[0]);
    // Not written since: not read again.
    cache.reloadIfChanged(file);
    REQUIRE(cache.get(file) == keep.assets[0]);

    // Written again, with another size: the two writes can be in the same
    // millisecond.
    writeText(file, "not a mesh");
    cache.reloadIfChanged(file);
    REQUIRE(waitFor([&] { return keep.assets.size() == 2; }));
    REQUIRE(cache.get(file) == keep.assets[1]);
    REQUIRE_FALSE(keep.assets[1]->ok());
    REQUIRE_FALSE(asset.expired());
  }
  REQUIRE(asset.expired());
  REQUIRE(state.expired());

  // Asked again, it is read again.
  writeText(file, "triangle");
  KeepAssets keep;
  REQUIRE_FALSE(cache.get(file));
  REQUIRE(waitFor([&] { return keep.assets.size() == 1; }));
  REQUIRE(keep.assets[0]->ok());
  AssetCache::setParser(nullptr);
}

TEST_CASE("Scene Editor assets: a node without a shape says why", "[scene_editor]")
{
  ensureApp();
  KeepAssets keep;
  AssetCache::setParser(&fakeParser);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString good = dir.filePath("tri.obj"), bad = dir.filePath("bad.obj"),
                volume = dir.filePath("fog.vdb");
  for(auto [file, text] : {std::pair{good, "triangle"}, std::pair{bad, "nonsense"},
                           std::pair{volume, "volume"}})
  {
    QFile f{file};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
  }
  auto& cache = AssetCache::instance();
  SceneNode n;
  n.kind = NodeKind::Asset;
  REQUIRE(ViewportPainter{}.assetNote(n) == " (no file)");
  n.assetPath = volume;
  REQUIRE(ViewportPainter{}.assetNote(n) == " (loading)");
  cache.get(good);
  cache.get(bad);
  REQUIRE(waitFor([&] { return cache.get(good) && cache.get(bad) && cache.get(volume); }));
  n.assetPath = bad;
  REQUIRE(ViewportPainter{}.assetNote(n) == " (cannot load)");
  n.assetPath = good;
  REQUIRE(ViewportPainter{}.assetNote(n) == "");
  // A volume loaded: it is in the scene, and says so rather than "cannot load".
  REQUIRE(cache.get(volume)->ok());
  n.assetPath = volume;
  REQUIRE(ViewportPainter{}.assetNote(n) == " (not drawn in this view)");
  n.kind = NodeKind::Cube;
  REQUIRE(ViewportPainter{}.assetNote(n) == "");
  AssetCache::setParser(nullptr);
}

TEST_CASE("Scene Editor assets: a file shown by two nodes has its lights and cameras in both", "[scene_editor]")
{
  ensureApp();
  KeepAssets keep;
  AssetCache::setParser(&fakeParser);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString file = dir.filePath("lit.obj");
  {
    QFile f{file};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("lit");
  }
  auto& cache = AssetCache::instance();
  cache.get(file);
  REQUIRE(waitFor([&] { return bool(cache.get(file)); }));
  REQUIRE(cache.get(file)->ok());

  SceneData s;
  const int a = s.add(NodeKind::Asset);
  s.find(a)->assetPath = file;
  s.find(a)->position = {-5.f, 0.f, 0.f};
  const int b = s.add(NodeKind::Asset);
  s.find(b)->assetPath = file;
  s.find(b)->position = {5.f, 0.f, 0.f};

  SceneBuilder builder;
  const auto flat = flatten(builder.build(s));
  // One light and one camera for each node, each where its node is (the
  // file's own node is 10 along Z).
  REQUIRE(flat.draws.size() == 2);
  REQUIRE(flat.loaderLights.size() == 2);
  REQUIRE(flat.cameras.size() == 2);
  std::vector<float> lightX, cameraX;
  for(const auto& l : flat.loaderLights)
    lightX.push_back(l.worldTransform.column(3).x());
  for(const auto& c : flat.cameras)
    cameraX.push_back(c.worldTransform.column(3).x());
  std::sort(lightX.begin(), lightX.end());
  std::sort(cameraX.begin(), cameraX.end());
  REQUIRE(lightX == std::vector<float>{-5.f, 5.f});
  REQUIRE(cameraX == std::vector<float>{-5.f, 5.f});
  // Still one mesh.
  REQUIRE(flat.draws[0].stable_id == flat.draws[1].stable_id);

  // The same lights from one build to the next: the GPU side keys on them.
  SceneData moved = s;
  moved.find(a)->position = {-6.f, 0.f, 0.f};
  const auto again = flatten(builder.build(moved));
  REQUIRE(again.loaderLights.size() == 2);
  for(const auto& l : again.loaderLights)
    REQUIRE(std::any_of(flat.loaderLights.begin(), flat.loaderLights.end(), [&](const auto& o) {
      return o.light == l.light;
    }));
  AssetCache::setParser(nullptr);
}

TEST_CASE("Scene Editor assets: loaded once, drawn, and part of the scene", "[scene_editor]")
{
  ensureApp();
  KeepAssets keep;
  AssetCache::setParser(&fakeParser);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString good = dir.filePath("tri.obj"), bad = dir.filePath("bad.obj"),
                missing = dir.filePath("missing.obj");
  for(auto [file, text] : {std::pair{good, "triangle"}, std::pair{bad, "nonsense"}})
  {
    QFile f{file};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
  }

  // Described on the spot: bounds and wireframe in the asset's space.
  const auto direct = AssetCache::load(good);
  REQUIRE(direct->ok());
  REQUIRE(direct->hasBounds());
  requireNear(direct->boundsMin, {0.f, 0.f, 10.f});
  requireNear(direct->boundsMax, {2.f, 3.f, 10.f});
  REQUIRE(direct->edges.size() == 6);
  REQUIRE_FALSE(AssetCache::load(bad)->ok());
  REQUIRE_FALSE(AssetCache::load(missing)->ok());

  SceneData s;
  const int asset = s.add(NodeKind::Asset);
  s.find(asset)->assetPath = good;
  s.find(asset)->position = {1.f, 0.f, 0.f};
  s.find(asset)->scale = {2.f, 2.f, 2.f};
  const int broken = s.add(NodeKind::Asset);
  s.find(broken)->assetPath = bad;
  const int cube = s.add(NodeKind::Cube);
  (void)cube;

  // Before the file is read the node is empty; the cache says when it is not.
  auto& cache = AssetCache::instance();
  int changes = 0;
  QObject guard;
  QObject::connect(&cache, &AssetCache::changed, &guard, [&] { changes++; });
  SceneBuilder builder;
  REQUIRE(flatten(builder.build(s)).draws.size() == 1);
  REQUIRE(waitFor([&] { return changes >= 2; }));
  REQUIRE(cache.get(good));
  REQUIRE(cache.get(good)->ok());
  REQUIRE(cache.get(bad));
  REQUIRE_FALSE(cache.get(bad)->ok());

  const auto state = builder.build(s);
  const auto flat = flatten(state);
  REQUIRE(flat.draws.size() == 2);
  bool found = false;
  for(const auto& dc : flat.draws)
    if(dc.material && dc.material->base_color_factor[0] == Approx(0.125f))
    {
      found = true;
      // The node's transform, then the file's own: (0, 0, 10) scaled by 2, moved by 1.
      requireNear(dc.worldTransform.column(3).toVector3D(), {1.f, 0.f, 20.f});
    }
  REQUIRE(found);
  REQUIRE(state->materials->size() == 2);

  // The same file twice is one upload: the same mesh id.
  SceneData twice = s;
  const int again = twice.add(NodeKind::Asset);
  twice.find(again)->assetPath = good;
  const auto state2 = builder.build(twice);
  const auto flat2 = flatten(state2);
  REQUIRE(flat2.draws.size() == 3);
  std::vector<uint64_t> meshIds;
  for(const auto& dc : flat2.draws)
    if(dc.material && dc.material->base_color_factor[0] == Approx(0.125f))
      meshIds.push_back(dc.stable_id);
  REQUIRE(meshIds.size() == 2);
  REQUIRE(meshIds[0] != 0);
  REQUIRE(meshIds[0] == meshIds[1]);
  // And its material is listed once.
  REQUIRE(state2->materials->size() == 2);

  // The view frames the asset by its bounds and finds it under the mouse.
  ViewportPainter vp;
  vp.frame(s, asset);
  requireNear(vp.camera.target, {1.f + 2.f, 3.f, 20.f}, 1e-2f);
  QImage img{640, 480, QImage::Format_ARGB32_Premultiplied};
  QPainter p{&img};
  vp.paint(p, QRectF{0, 0, 640, 480}, s);
  p.end();
  QPointF corner;
  REQUIRE(vp.project(s.worldMatrix(asset).map(QVector3D{2.f, 0.f, 10.f}), corner));
  REQUIRE(vp.pickNode(corner) == asset);
  AssetCache::setParser(nullptr);
}

// ---------------------------------------------------------------------------
// The view as 3D editors have it: orthographic views, picking by a ray,
// zooming towards the mouse, slow and stepped drags.

#include <Threedim/GeometryViewer/CloudPoints.hpp>
#include <Threedim/SceneEditor/ViewGeometry.hpp>

#include <QWheelEvent>

#include <random>

TEST_CASE("Scene Editor view: an orthographic view has no perspective", "[scene_editor]")
{
  ViewportPainter vp;
  vp.camera.orthographic = true;
  vp.setViewRect(QRectF{0, 0, 800, 600});
  // Two points on one line of sight land on one point of the screen.
  const QVector3D p{1.f, 0.5f, -2.f};
  QPointF a, b;
  REQUIRE(vp.project(p, a));
  REQUIRE(vp.project(p + 7.f * vp.camera.back(), b));
  REQUIRE(std::hypot(a.x() - b.x(), a.y() - b.y()) < 1e-2);
  // Also behind where the camera stands: nothing is cut.
  REQUIRE(vp.project(p + 1000.f * vp.camera.back(), b));
  // Every ray goes the same way.
  QVector3D o1, d1, o2, d2;
  vp.ray({10, 10}, o1, d1);
  vp.ray({700, 500}, o2, d2);
  requireNear(d1, -vp.camera.back(), 1e-3f);
  requireNear(d2, -vp.camera.back(), 1e-3f);
  // And a length is the same number of pixels wherever it is.
  REQUIRE(vp.unitsPerPixel(p) == Approx(vp.camera.heightAtTarget() / 600.f));
  REQUIRE(vp.unitsPerPixel(p + 30.f * vp.camera.back()) == Approx(vp.unitsPerPixel(p)));

  // In perspective, twice as far is twice as many units per pixel.
  vp.camera.orthographic = false;
  vp.setViewRect(QRectF{0, 0, 800, 600});
  const QVector3D t = vp.camera.target;
  REQUIRE(vp.unitsPerPixel(t - vp.camera.distance * vp.camera.back())
          == Approx(2.f * vp.unitsPerPixel(t)).epsilon(1e-3));
}

TEST_CASE("Scene Editor view: a ray finds the shape under the mouse", "[scene_editor]")
{
  ensureApp();
  SceneData s;
  const int front = s.add(NodeKind::Cube);
  s.find(front)->position = {0.f, 0.5f, 0.f};
  const int behind = s.add(NodeKind::Sphere);
  s.find(behind)->scale = {3.f, 3.f, 3.f};
  const int light = s.add(NodeKind::Light);
  s.find(light)->position = {4.f, 4.f, 0.f};

  ViewportPainter vp;
  vp.camera.yaw = 0.f;
  vp.camera.pitch = 0.f;
  vp.camera.target = {0.f, 0.5f, 0.f};
  vp.camera.distance = 10.f;
  s.find(behind)->position = {0.f, 0.5f, -5.f};
  for(bool ortho : {false, true})
  {
    INFO("orthographic: " << ortho);
    vp.camera.orthographic = ortho;
    vp.setViewRect(QRectF{0, 0, 800, 600});
    QPointF centre, side, nowhere;
    REQUIRE(vp.project({0.f, 0.5f, 0.f}, centre));
    float t = 0.f;
    // The cube's near face is half a unit before its centre.
    REQUIRE(vp.castRay(s, centre, &t) == front);
    QVector3D ro, rd;
    vp.ray(centre, ro, rd);
    requireNear(ro + t * rd, {0.f, 0.5f, 0.5f}, 2e-2f);
    // Beside the cube, the sphere behind it.
    REQUIRE(vp.project({1.2f, 0.5f, -5.f}, side));
    REQUIRE(vp.castRay(s, side, &t) == behind);
    // A light has no shape; the sky has none either.
    REQUIRE(vp.project({4.f, 4.f, 0.f}, nowhere));
    REQUIRE(vp.castRay(s, nowhere) == -1);
    // What is hidden is not in the way.
    SceneData hidden = s;
    hidden.find(front)->visible = false;
    REQUIRE(vp.castRay(hidden, centre) == behind);
  }
}

namespace
{
QPointF planePoint(Viewport& view, QVector3D world)
{
  QPointF s;
  REQUIRE(view.painter().project(world, s));
  return s;
}
}

TEST_CASE("Scene Editor view: the wheel zooms towards the mouse, and never stalls", "[scene_editor]")
{
  ensureApp();
  Rig rig{SceneData::defaultScene(), -1, GizmoMode::Move};
  auto& cam = rig.vp.camera();
  // A point of the plane that faces the viewer through what the view orbits.
  const QMatrix4x4 inv = cam.view().inverted();
  const QVector3D world
      = cam.target + 2.5f * inv.column(0).toVector3D() - 1.5f * inv.column(1).toVector3D();
  const QPointF at = planePoint(rig.vp, world);
  const float before = cam.distance;
  for(int k = 0; k < 5; k++)
  {
    QWheelEvent ev{at, rig.vp.mapToGlobal(at), QPoint{}, QPoint{0, 120}, Qt::NoButton,
                   Qt::NoModifier, Qt::NoScrollPhase, false};
    QCoreApplication::sendEvent(&rig.vp, &ev);
    rig.vp.grab();
    const QPointF now = planePoint(rig.vp, world);
    REQUIRE(std::hypot(now.x() - at.x(), now.y() - at.y()) < 0.5);
  }
  REQUIRE(cam.distance < before * 0.6f);

  // Wheel after wheel: the view keeps going forward once it is as near to
  // its target as it gets.
  const QPointF middle{400, 300};
  QVector3D last = cam.eye();
  for(int k = 0; k < 120; k++)
  {
    QWheelEvent ev{middle, rig.vp.mapToGlobal(middle), QPoint{}, QPoint{0, 120}, Qt::NoButton,
                   Qt::NoModifier, Qt::NoScrollPhase, false};
    QCoreApplication::sendEvent(&rig.vp, &ev);
  }
  REQUIRE(cam.distance >= 0.02f);
  const QVector3D eye = cam.eye();
  for(int k = 0; k < 10; k++)
  {
    QWheelEvent ev{middle, rig.vp.mapToGlobal(middle), QPoint{}, QPoint{0, 120}, Qt::NoButton,
                   Qt::NoModifier, Qt::NoScrollPhase, false};
    QCoreApplication::sendEvent(&rig.vp, &ev);
  }
  // Forward: against the direction that points back at the viewer.
  REQUIRE(QVector3D::dotProduct(cam.eye() - eye, cam.back()) < -1e-4f);
  (void)last;
}

TEST_CASE("Scene Editor view: looking along an axis is flat until the view is turned", "[scene_editor]")
{
  ensureApp();
  Rig rig{SceneData::defaultScene(), -1, GizmoMode::Move};
  auto& cam = rig.vp.camera();
  REQUIRE_FALSE(cam.orthographic);
  QKeyEvent top{QEvent::KeyPress, Qt::Key_7, Qt::NoModifier};
  REQUIRE(rig.vp.handleKey(&top));
  REQUIRE(cam.orthographic);
  REQUIRE(cam.pitch == Approx(89.f));
  REQUIRE(cam.axisName() == QStringLiteral("Top"));
  rig.vp.grab();
  // Orbiting brings the perspective back.
  rig.press({700, 80});
  rig.move({730, 30});
  rig.release({730, 30});
  REQUIRE_FALSE(cam.orthographic);
  REQUIRE(cam.axisName().isEmpty());

  // Asked for with its own key, it stays through an orbit.
  QKeyEvent five{QEvent::KeyPress, Qt::Key_5, Qt::NoModifier};
  REQUIRE(rig.vp.handleKey(&five));
  REQUIRE(cam.orthographic);
  rig.vp.grab();
  rig.press({700, 80});
  rig.move({730, 110});
  rig.release({730, 110});
  REQUIRE(cam.orthographic);

  // The compass in the corner: an end looks along its axis.
  rig.vp.lookAlong(0);
  REQUIRE(cam.yaw == Approx(90.f));
  REQUIRE(cam.axisName() == QStringLiteral("Right"));
  rig.vp.grab();
  REQUIRE(rig.vp.painter().pickCompass({400, 300}) == -1);
}

TEST_CASE("Scene Editor gizmo: Shift slows the drag, Ctrl+Shift takes small steps, the right button cancels", "[scene_editor]")
{
  ensureApp();
  const SceneData s = oneCube(false);
  const int cube = s.nodes.back().id;
  const QVector3D start = s.worldMatrix(cube).column(3).toVector3D();
  {
    Rig rig{s, cube, GizmoMode::Move};
    const QVector3D dir = rig.vp.painter().gizmoAxis[0];
    const QVector3D grab = rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::MoveX);
    const QPointF from = rig.at(grab), to = rig.at(grab + dir * 2.f);
    rig.press(from);
    // The node goes a tenth of the way the mouse does.
    rig.move(to, Qt::ShiftModifier);
    const float moved = QVector3D::dotProduct(
        rig.scene.worldMatrix(cube).column(3).toVector3D() - start, dir);
    REQUIRE(moved == Approx(0.2f).margin(0.04));
    rig.release(to);
    REQUIRE(rig.finished == 1);
  }
  {
    Rig rig{s, cube, GizmoMode::Move};
    const QVector3D dir = rig.vp.painter().gizmoAxis[0];
    const QVector3D grab = rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::MoveX);
    const QPointF from = rig.at(grab), to = rig.at(grab + dir * 0.33f);
    rig.press(from);
    rig.move(to, Qt::ControlModifier);
    float moved = QVector3D::dotProduct(
        rig.scene.worldMatrix(cube).column(3).toVector3D() - start, dir);
    REQUIRE(moved == Approx(0.25f).margin(1e-3));
    // A second move of nothing, with both keys: the same place, small steps.
    rig.move(to, Qt::ControlModifier | Qt::ShiftModifier);
    moved = QVector3D::dotProduct(
        rig.scene.worldMatrix(cube).column(3).toVector3D() - start, dir);
    REQUIRE(moved == Approx(0.35f).margin(1e-3));

    // The other button: as it was, and nothing to undo.
    rig.mouse(QEvent::MouseButtonPress, to, Qt::RightButton, Qt::LeftButton | Qt::RightButton);
    REQUIRE(rig.cancelled == 1);
    REQUIRE(rig.finished == 0);
    requireNear(rig.vp.scene().worldMatrix(cube).column(3).toVector3D(), start);
  }
}

TEST_CASE("Scene Editor gizmo: another button pressed during a drag does not move what it measures from", "[scene_editor]")
{
  ensureApp();
  const SceneData s = oneCube(false);
  const int cube = s.nodes.back().id;
  // The uniform scale goes by how far the mouse is from where it was pressed.
  Rig rig{s, cube, GizmoMode::Scale};
  const QPointF c = rig.at(rig.vp.painter().gizmoOrigin);
  rig.press(c);
  rig.move(c + QPointF{125., 0.});
  REQUIRE(rig.scene.find(cube)->scale.x() == Approx(2.f).margin(0.01));
  // The middle button, by accident, where the mouse is: nothing changes.
  rig.mouse(
      QEvent::MouseButtonPress, c + QPointF{125., 0.}, Qt::MiddleButton,
      Qt::LeftButton | Qt::MiddleButton);
  rig.mouse(
      QEvent::MouseButtonRelease, c + QPointF{125., 0.}, Qt::MiddleButton, Qt::LeftButton);
  rig.move(c + QPointF{250., 0.});
  REQUIRE(rig.scene.find(cube)->scale.x() == Approx(3.f).margin(0.01));
  rig.release(c + QPointF{250., 0.});
  REQUIRE(rig.finished == 1);
}

TEST_CASE("Scene Editor gizmo: a click that shakes moves nothing", "[scene_editor]")
{
  ensureApp();
  const SceneData s = oneCube(false);
  const int cube = s.nodes.back().id;
  Rig rig{s, cube, GizmoMode::Move};
  const QPointF at = rig.at(rig.vp.painter().handlePoint(Gfx::SceneEditor::Handle::MoveX));
  rig.press(at);
  rig.move(at + QPointF{1., 1.});
  rig.release(at + QPointF{1., 1.});
  REQUIRE(rig.edits == 0);
  REQUIRE(rig.finished == 0);
  // Once it is a drag, it follows the mouse back to where it started.
  rig.press(at);
  rig.move(at + QPointF{20., 0.});
  rig.move(at + QPointF{1., 0.});
  rig.release(at + QPointF{1., 0.});
  REQUIRE(rig.edits == 2);
  REQUIRE(rig.finished == 1);
}

TEST_CASE("Scene Editor view: a group is framed as what is in it", "[scene_editor]")
{
  ensureApp();
  SceneData s;
  const int group = s.add(NodeKind::Empty);
  s.find(group)->position = {5.f, 0.f, 0.f};
  const int sphere = s.add(NodeKind::Sphere, group);
  s.find(sphere)->position = {0.f, 1.f, 0.f};
  s.find(sphere)->scale = {3.f, 3.f, 3.f};
  s.add(NodeKind::Light, group);
  Rig rig{s, -1, GizmoMode::Move};
  auto& painter = rig.vp.painter();
  painter.frame(s, sphere);
  const auto alone = painter.camera;
  painter.camera = {};
  painter.frame(s, group);
  REQUIRE(painter.camera.distance == Approx(alone.distance));
  requireNear(painter.camera.target, alone.target);
}

TEST_CASE("Scene Editor view: its labels and its keys fit in a small view", "[scene_editor]")
{
  ensureApp();
  const SceneData s = SceneData::defaultScene();
  for(const QSize size : {QSize{370, 300}, QSize{240, 180}, QSize{1600, 1000}})
  {
    INFO(size.width() << " x " << size.height());
    Rig rig{s, -1, GizmoMode::Scale};
    rig.vp.resize(size);
    rig.vp.grab();
    QFont font = rig.vp.font();
    font.setPointSizeF(8);
    const auto line = rig.vp.bottomLine(font);
    const QFontMetricsF fm{font};
    REQUIRE(fm.horizontalAdvance(line.tool) <= line.toolRect.width());
    REQUIRE(fm.horizontalAdvance(line.hint) <= line.hintRect.width() + 1.);
    REQUIRE(!line.hint.isEmpty());
    REQUIRE(line.hintRect.right() < line.toolRect.left());

    // F1: all of it can be read, inside the view.
    QKeyEvent f1{QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier};
    QCoreApplication::sendEvent(&rig.vp, &f1);
    auto* help = rig.vp.findChild<QPlainTextEdit*>();
    REQUIRE(help);
    REQUIRE(!help->isHidden());
    REQUIRE(rig.vp.rect().contains(help->geometry()));
    rig.vp.grab();
    REQUIRE(help->horizontalScrollBar()->maximum() == 0);
    // Escape: gone, and the selection is not touched.
    rig.selectedByClick = -2;
    QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QCoreApplication::sendEvent(&rig.vp, &esc);
    REQUIRE(help->isHidden());
    REQUIRE(rig.selectedByClick == -2);
  }
}

#if defined(Q_OS_LINUX)
TEST_CASE("Scene Editor view: the digits go by their place", "[scene_editor]")
{
  ensureApp();
  Rig rig{oneCube(false), -1, GizmoMode::Move};
  // The keys of the row of digits on an AZERTY keyboard: & " ( e-grave a-grave.
  auto press = [&](quint32 place, Qt::Key key, Qt::KeyboardModifiers mods = {}) {
    QKeyEvent ev{QEvent::KeyPress, key, mods, place, 0, 0};
    QCoreApplication::sendEvent(&rig.vp, &ev);
  };
  press(16, Qt::Key_Egrave);
  REQUIRE(rig.vp.camera().pitch == Approx(89.f));
  press(12, Qt::Key_QuoteDbl);
  REQUIRE(rig.vp.camera().yaw == Approx(90.f));
  REQUIRE(rig.vp.camera().pitch == Approx(0.f));
  press(10, Qt::Key_Ampersand, Qt::ControlModifier);
  REQUIRE(rig.vp.camera().yaw == Approx(180.f));
  const bool ortho = rig.vp.camera().orthographic;
  press(14, Qt::Key_ParenLeft);
  REQUIRE(rig.vp.camera().orthographic != ortho);
}
#endif

TEST_CASE("Scene Editor view: through a camera, it is the picture of the camera", "[scene_editor]")
{
  struct Pose
  {
    QVector3D rotation;
    float fov;
  };
  // Tilted, upside down, straight down, and the two ends of the angle.
  const auto pose = GENERATE(
      Pose{{-20.f, 30.f, 0.f}, 60.f}, Pose{{-20.f, 30.f, 25.f}, 150.f},
      Pose{{10.f, -140.f, 180.f}, 3.f}, Pose{{-90.f, 0.f, 40.f}, 60.f});
  CAPTURE(pose.rotation.x(), pose.rotation.y(), pose.rotation.z());
  SceneData s;
  // In a group, which turns it as well.
  const int group = s.add(NodeKind::Empty);
  s.find(group)->rotation = {0.f, 15.f, 0.f};
  const int id = s.add(NodeKind::Camera, group);
  s.find(id)->position = {1.f, 2.f, 3.f};
  s.find(id)->rotation = pose.rotation;
  s.find(id)->fov = pose.fov;
  Rig rig{s, id, GizmoMode::Move};
  rig.vp.viewThrough(id);
  const auto& cam = rig.vp.camera();
  CHECK(cam.fov == Approx(pose.fov));
  const QMatrix4x4 world = s.worldMatrix(id), seen = cam.view().inverted();
  for(int c = 0; c < 4; c++)
    requireNear(seen.column(c).toVector3D(), world.column(c).toVector3D(), 2e-3f);

  // A camera made from that view looks the same way.
  const auto q = QQuaternion::fromEulerAngles(cam.eulerRotation());
  requireNear(q.rotatedVector({0.f, 1.f, 0.f}), world.column(1).toVector3D(), 2e-3f);

  // Turned by hand, it is level again.
  rig.mouse(QEvent::MouseButtonPress, {300, 500}, Qt::RightButton, Qt::RightButton);
  rig.mouse(QEvent::MouseMove, {340, 510}, Qt::NoButton, Qt::RightButton);
  rig.mouse(QEvent::MouseButtonRelease, {340, 510}, Qt::RightButton, Qt::NoButton);
  CHECK(std::abs(cam.view().inverted().column(0).y()) < 1e-4f);
}

TEST_CASE("Scene Editor view: a right click asks for the menu, a right drag looks around", "[scene_editor]")
{
  ensureApp();
  {
    // On nothing, the menu is for nothing: not for the node selected before.
    const SceneData s = oneCube(false);
    const int cube = s.nodes.back().id;
    Rig rig{s, cube, GizmoMode::Move};
    int32_t menuFor = -2;
    rig.vp.onContextMenu = [&](QPoint) { menuFor = rig.vp.selected(); };
    auto rightClick = [&](QPointF at) {
      rig.mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
      rig.mouse(QEvent::MouseButtonRelease, at, Qt::RightButton, Qt::NoButton);
    };
    rightClick({780, 580});
    REQUIRE(menuFor == -1);
    REQUIRE(rig.selectedByClick == -1);
    rightClick(rig.at(s.worldMatrix(cube).map(QVector3D{0.5f, 0.5f, 0.5f})));
    REQUIRE(menuFor == cube);
  }
  Rig rig{SceneData::defaultScene(), -1, GizmoMode::Move};
  int menus = 0;
  rig.vp.onContextMenu = [&](QPoint) { menus++; };
  auto& cam = rig.vp.camera();
  const QPointF at{300, 500};
  rig.mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
  rig.mouse(QEvent::MouseButtonRelease, at, Qt::RightButton, Qt::NoButton);
  REQUIRE(menus == 1);

  const QVector3D eye = cam.eye();
  const float yaw = cam.yaw;
  rig.mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
  rig.mouse(QEvent::MouseMove, at + QPointF{40, 10}, Qt::NoButton, Qt::RightButton);
  rig.mouse(QEvent::MouseMove, at + QPointF{80, 20}, Qt::NoButton, Qt::RightButton);
  rig.mouse(QEvent::MouseButtonRelease, at + QPointF{80, 20}, Qt::RightButton, Qt::NoButton);
  REQUIRE(menus == 1);
  // The view turned about the eye, which did not move.
  REQUIRE(std::abs(cam.yaw - yaw) > 5.f);
  requireNear(cam.eye(), eye, 1e-3f);
}

namespace
{
//! Rows of x y z, three colour terms, an opacity, three log scales: what a
//! gaussian splat file holds.
ossia::primitive_cloud_component_ptr makeSplats(int rows, std::vector<float>& data)
{
  using C = ossia::primitive_cloud_component::column;
  std::mt19937 rng{7};
  std::uniform_real_distribution<float> pos{-1.f, 1.f};
  data.resize(std::size_t(rows) * 10);
  for(int i = 0; i < rows; i++)
  {
    float* r = data.data() + i * 10;
    r[0] = pos(rng) * 4.f;
    r[1] = pos(rng);
    r[2] = pos(rng) * 2.f;
    r[3] = 1.f;  // 0.5 + 0.282 = 0.782
    r[4] = 0.f;  // 0.5
    r[5] = -1.f; // 0.218
    r[6] = 4.f;  // nearly opaque
    r[7] = std::log(0.004f);
    r[8] = std::log(0.002f);
    r[9] = std::log(0.001f);
  }
  // One of them is haze.
  data[6] = -6.f;
  auto cloud = std::make_shared<ossia::primitive_cloud_component>();
  auto buf = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  auto held = std::make_shared<std::vector<float>>(data);
  bd.data = std::shared_ptr<const void>(held, held->data());
  bd.byte_size = int64_t(held->size() * sizeof(float));
  buf->resource = std::move(bd);
  buf->dirty_index = 1;
  cloud->raw_data = buf;
  cloud->row_stride = 40;
  cloud->primitive_count = uint64_t(rows);
  const char* names[10] = {"x", "y", "z", "f_dc_0", "f_dc_1", "f_dc_2", "opacity",
                           "scale_0", "scale_1", "scale_2"};
  for(int k = 0; k < 10; k++)
    cloud->columns.push_back({names[k], C::f32, uint32_t(4 * k)});
  cloud->columns_hash
      = ossia::primitive_cloud_component::column_layout_hash(cloud->columns, cloud->row_stride);
  return cloud;
}
}

TEST_CASE("Cloud points: splats become coloured discs the viewer can draw", "[scene_editor]")
{
  std::vector<float> data;
  const auto cloud = makeSplats(5000, data);
  const auto pts = Gfx::GeometryViewer::cloudPoints(*cloud);
  REQUIRE(pts);
  REQUIRE(pts->splats);
  REQUIRE(pts->source_count == 5000);
  // The transparent one is left out.
  REQUIRE(pts->points->size() == 4999);
  const auto& p = pts->points->front();
  REQUIRE(int(p.rgba[0]) == Approx(199).margin(1));
  REQUIRE(int(p.rgba[1]) == Approx(128).margin(1));
  REQUIRE(int(p.rgba[2]) == Approx(56).margin(1));
  // The two larger axes, one standard deviation each way.
  REQUIRE(p.width == Approx(2.f * std::sqrt(0.004f * 0.002f)).epsilon(1e-3));
  // The bulk of them, not their extremes.
  REQUIRE(pts->bounds.min[0] > -4.f);
  REQUIRE(pts->bounds.min[0] < -3.8f);
  REQUIRE(pts->bounds.max[0] < 4.f);
  REQUIRE(pts->bounds.max[0] > 3.8f);

  // As a primitive: points, with a position, a colour and a width.
  REQUIRE(pts->primitive);
  REQUIRE(pts->primitive->topology == ossia::primitive_topology::points);
  REQUIRE(pts->primitive->vertex_count == 4999);
  REQUIRE(pts->primitive->attributes.size() == 3);
  REQUIRE(pts->primitive->attributes[2].semantic == ossia::attribute_semantic::width);

  // Converted once: whoever asks again gets the same object.
  REQUIRE(Gfx::GeometryViewer::cloudPoints(*cloud) == pts);

  // For the editor: bounds, and points a click can find.
  auto node = std::make_shared<ossia::scene_node>();
  ossia::scene_transform xf;
  xf.translation[1] = 10.f;
  node->children = std::make_shared<std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{xf, ossia::primitive_cloud_component_ptr(cloud)});
  ossia::scene_state st;
  st.roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  const auto view = extractViewGeometry(st);
  REQUIRE(view->splats);
  REQUIRE(view->sourcePoints == 5000);
  REQUIRE(view->points.size() == 4999);
  REQUIRE(view->hasBounds());
  REQUIRE(view->boundsMin.y() > 8.9f);
  REQUIRE(view->boundsMax.y() < 11.1f);
  // A ray straight at one of them.
  const auto& q = view->points[17];
  const QVector3D target{q.position[0], q.position[1], q.position[2]};
  const QVector3D origin = target + QVector3D{0.f, 0.f, 30.f};
  float along = 0.f;
  REQUIRE(view->nearestPoint(origin, {0.f, 0.f, -1.f}, 0.f, 1e-4f, along) >= 0.f);
  REQUIRE(along <= 30.f + 1e-3f);
  // And one that passes far from all of them.
  REQUIRE(view->nearestPoint({100.f, 100.f, 30.f}, {0.f, 0.f, -1.f}, 0.f, 1e-4f, along) < 0.f);
}

namespace
{
//! Triangles without an index, three positions each, as one primitive.
ossia::scene_state triangleSoup(std::vector<float> positions)
{
  auto held = std::make_shared<std::vector<float>>(std::move(positions));
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(held, held->data());
  bd.byte_size = int64_t(held->size() * sizeof(float));
  auto buf = std::make_shared<ossia::buffer_resource>();
  buf->resource = std::move(bd);
  ossia::mesh_primitive prim;
  prim.vertex_count = uint32_t(held->size() / 3);
  prim.vertex_buffers.push_back(buf);
  ossia::vertex_attribute a;
  a.semantic = ossia::attribute_semantic::position;
  a.format = ossia::vertex_format::float3;
  a.byte_stride = 12;
  prim.attributes.push_back(a);
  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  auto node = std::make_shared<ossia::scene_node>();
  node->children = std::make_shared<std::vector<ossia::scene_payload>>(
      std::vector<ossia::scene_payload>{ossia::mesh_component_ptr(mesh)});
  ossia::scene_state st;
  st.roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});
  return st;
}
}

TEST_CASE("View geometry: one large primitive keeps to the limit of triangles", "[scene_editor]")
{
  std::vector<float> positions;
  for(int i = 0; i < 1000; i++)
    for(float v : {float(i), 0.f, 0.f, float(i) + 1.f, 0.f, 0.f, float(i), 1.f, 0.f})
      positions.push_back(v);
  const auto scene = triangleSoup(std::move(positions));
  REQUIRE(extractViewGeometry(scene)->triangles() == 1000);

  const auto view = extractViewGeometry(scene, 100);
  CHECK(view->triangles() == 100);
  CHECK(view->vertices.size() == 300);
  // What is left out still counts for the size of the whole.
  CHECK(view->boundsMin.x() == 0.f);
  CHECK(view->boundsMax.x() == 1000.f);
}

TEST_CASE("View geometry: a click looks at few triangles of a large file", "[scene_editor]")
{
  std::mt19937 rng{7};
  std::uniform_real_distribution<float> place{-50.f, 50.f}, size{-1.f, 1.f};
  std::vector<float> positions;
  constexpr int count = 50'000;
  // A floor of its own, flat, under a cloud of triangles.
  for(int i = 0; i < count; i++)
  {
    const bool floor = i % 2;
    const float at[3] = {place(rng), floor ? -60.f : place(rng), place(rng)};
    for(int k = 0; k < 3; k++)
      for(int c = 0; c < 3; c++)
        positions.push_back(at[c] + (floor && c == 1 ? 0.f : size(rng)));
  }
  const auto view = extractViewGeometry(triangleSoup(std::move(positions)));
  REQUIRE(view->triangles() == count);

  // The same triangles without the tree: all are looked at.
  ViewGeometry plain = *view;
  plain.boxes.clear();
  std::size_t tested = 0, all = 0;
  int hits = 0;
  constexpr int rays = 200;
  for(int i = 0; i < rays; i++)
  {
    const QVector3D origin{place(rng), 80.f, place(rng)};
    // Some of them along an axis.
    const QVector3D direction
        = i % 4 ? (QVector3D{place(rng), -60.f, place(rng)} - origin).normalized()
                : QVector3D{0.f, -1.f, 0.f};
    const float expected = plain.intersect(origin, direction, &all);
    REQUIRE(view->intersect(origin, direction, &tested) == expected);
    hits += expected > 0.f;
  }
  CHECK(hits > rays / 4);
  CHECK(all == std::size_t(rays) * count);
  CAPTURE(tested / rays);
  CHECK(tested < all / 50);
}

TEST_CASE("Cloud points: a plain point cloud keeps its colours and has no width", "[scene_editor]")
{
  using C = ossia::primitive_cloud_component::column;
  struct Row
  {
    float x, y, z;
    uint8_t r, g, b, pad;
  };
  auto rows = std::make_shared<std::vector<Row>>();
  for(int i = 0; i < 100; i++)
    rows->push_back({float(i), 0.f, 0.f, uint8_t(i), 200, 10, 0});
  auto cloud = std::make_shared<ossia::primitive_cloud_component>();
  auto buf = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data bd;
  bd.data = std::shared_ptr<const void>(rows, rows->data());
  bd.byte_size = int64_t(rows->size() * sizeof(Row));
  buf->resource = std::move(bd);
  buf->dirty_index = 1;
  cloud->raw_data = buf;
  cloud->row_stride = sizeof(Row);
  cloud->primitive_count = 100;
  cloud->columns = {{"x", C::f32, 0}, {"y", C::f32, 4}, {"z", C::f32, 8},
                    {"red", C::u8, 12}, {"green", C::u8, 13}, {"blue", C::u8, 14}};
  cloud->columns_hash
      = ossia::primitive_cloud_component::column_layout_hash(cloud->columns, cloud->row_stride);
  const auto pts = Gfx::GeometryViewer::cloudPoints(*cloud);
  REQUIRE(pts);
  REQUIRE_FALSE(pts->splats);
  REQUIRE(pts->points->size() == 100);
  for(const auto& p : *pts->points)
  {
    REQUIRE(int(p.rgba[0]) == int(std::lround(p.position[0])));
    REQUIRE(int(p.rgba[1]) == 200);
    REQUIRE(p.width == 0.f);
  }
  REQUIRE(pts->primitive->attributes.size() == 2);
}

TEST_CASE("Scene Editor lights carry what the Light process has", "[scene_editor]")
{
  SceneData s;
  const int light = s.add(NodeKind::Light);
  auto* n = s.find(light);
  // The defaults of the Light process for what it adds to a plain light.
  REQUIRE(n->decay == LightDecay::Quadratic);
  REQUIRE(n->lightWidth == Approx(1.f));
  REQUIRE(n->lightRadius == Approx(0.5f));
  REQUIRE(n->shadowBias == Approx(0.001f));
  REQUIRE(n->shadowNormalBias == Approx(0.01f));

  n->light = LightKind::Rect;
  n->decay = LightDecay::Linear;
  n->lightWidth = 3.f;
  n->lightHeight = 2.f;
  n->lightRadius = 0.25f;
  n->shadowBias = 0.02f;
  n->shadowNormalBias = 0.03f;
  SceneBuilder builder;
  auto flat = flatten(builder.build(s));
  REQUIRE(flat.loaderLights.size() == 1);
  const auto& lc = *flat.loaderLights[0].light;
  REQUIRE(lc.type == ossia::light_type::rect_area);
  REQUIRE(lc.decay == ossia::light_decay::linear);
  REQUIRE(lc.width == Approx(3.f));
  REQUIRE(lc.height == Approx(2.f));
  REQUIRE(lc.radius == Approx(0.25f));
  REQUIRE(lc.shadow.bias == Approx(0.02f));
  REQUIRE(lc.shadow.normal_bias == Approx(0.03f));

  const std::pair<LightKind, ossia::light_type> kinds[] = {
      {LightKind::Disk, ossia::light_type::disk_area},
      {LightKind::Sphere, ossia::light_type::sphere_area},
      {LightKind::Dome, ossia::light_type::dome}};
  for(auto [kind, type] : kinds)
  {
    s.find(light)->light = kind;
    flat = flatten(builder.build(s));
    REQUIRE(flat.loaderLights.size() == 1);
    REQUIRE(flat.loaderLights[0].light->type == type);
  }

  // Each kind has a figure in the view.
  ensureApp();
  for(LightKind kind : {LightKind::Rect, LightKind::Disk, LightKind::Sphere, LightKind::Dome})
  {
    s.find(light)->light = kind;
    ViewportPainter vp;
    QImage img{640, 480, QImage::Format_ARGB32_Premultiplied};
    QPainter p{&img};
    vp.paint(p, QRectF{0, 0, 640, 480}, s);
    p.end();
    QPointF at;
    REQUIRE(vp.project(s.find(light)->position, at));
    REQUIRE(vp.pickNode(at + QPointF{2, 2}) == light);
  }
}

TEST_CASE("Scene Editor view: the six keys under the hand move the view, by their place", "[scene_editor]")
{
  ensureApp();
  Rig rig{SceneData::defaultScene(), -1, GizmoMode::Rotate};
  auto& cam = rig.vp.camera();
  auto key = [&](QEvent::Type t, int k, quint32 scan, const char* text) {
    QKeyEvent ev{t, k, Qt::NoModifier, scan, 0, 0, QString::fromLatin1(text)};
    QCoreApplication::sendEvent(&rig.vp, &ev);
  };
  auto wait = [](int ms) {
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < ms)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
  };
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
  // An AZERTY keyboard: the key where QWERTY has W types a Z.
  const quint32 forwardPlace = 25, leftPlace = 38;
  const int forwardLetter = Qt::Key_Z, leftLetter = Qt::Key_Q;
#else
  // No place in the event: the QWERTY letters.
  const quint32 forwardPlace = 0, leftPlace = 0;
  const int forwardLetter = Qt::Key_W, leftLetter = Qt::Key_A;
#endif

  // Nothing selected: forward, along the line of sight.
  const QVector3D eye = cam.eye(), forward = -cam.back();
  key(QEvent::KeyPress, forwardLetter, forwardPlace, "z");
  wait(150);
  key(QEvent::KeyRelease, forwardLetter, forwardPlace, "z");
  const QVector3D moved = cam.eye() - eye;
  REQUIRE(moved.length() > 0.05f);
  requireNear(moved.normalized(), forward, 1e-2f);
  // The gizmo's tool did not change: the key moved the view, nothing else.
  REQUIRE(rig.vp.mode() == GizmoMode::Rotate);
  // Released: the view stays where it is.
  wait(60);
  const QVector3D rest = cam.eye();
  wait(80);
  requireNear(cam.eye(), rest, 1e-5f);

  // To the left: across the line of sight, level.
  key(QEvent::KeyPress, leftLetter, leftPlace, "q");
  wait(120);
  key(QEvent::KeyRelease, leftLetter, leftPlace, "q");
  const QVector3D side = cam.eye() - rest;
  REQUIRE(side.length() > 0.03f);
  REQUIRE(std::abs(QVector3D::dotProduct(side.normalized(), forward)) < 1e-2f);
  REQUIRE(std::abs(side.y()) < 1e-3f);

  // With a selection the same key is a tool, and the view stays put.
  rig.vp.setSelected(rig.scene.nodes.front().id);
  wait(40);
  const QVector3D before = cam.eye();
  key(QEvent::KeyPress, Qt::Key_W, 0, "w");
  wait(80);
  key(QEvent::KeyRelease, Qt::Key_W, 0, "w");
  REQUIRE(rig.vp.mode() == GizmoMode::Move);
  requireNear(cam.eye(), before, 1e-5f);
}

TEST_CASE("Scene Editor assets: a path the document resolves", "[scene_editor]")
{
  ensureApp();
  KeepAssets keep;
  AssetCache::setParser(&fakeParser);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  {
    QFile f{dir.filePath("tri.obj")};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("triangle");
  }
  // The node stores a path relative to its document; who has the document
  // says where that is.
  SceneData s;
  const int asset = s.add(NodeKind::Asset);
  s.find(asset)->assetPath = QStringLiteral("tri.obj");
  const auto locate = [&](const QString& stored) { return dir.filePath(stored); };

  auto& cache = AssetCache::instance();
  SceneBuilder builder;
  builder.locate = locate;
  REQUIRE(flatten(builder.build(s)).draws.empty());
  REQUIRE(waitFor([&] { return bool(cache.get(dir.filePath("tri.obj"))); }));
  REQUIRE(flatten(builder.build(s)).draws.size() == 1);

  // The view: framed by the file's bounds, drawn, and nothing to say about it.
  ViewportPainter vp;
  vp.locate = locate;
  vp.frame(s, asset);
  requireNear(vp.camera.target, {1.f, 1.5f, 10.f}, 1e-2f);
  REQUIRE(vp.assetNote(*s.find(asset)) == "");
  QImage img{640, 480, QImage::Format_ARGB32_Premultiplied};
  QPainter p{&img};
  vp.paint(p, QRectF{0, 0, 640, 480}, s);
  p.end();
  vp.setViewRect(QRectF{0, 0, 640, 480});
  QPointF inside;
  REQUIRE(vp.project({0.5f, 0.5f, 10.f}, inside));
  REQUIRE(vp.castRay(s, inside) == asset);

  // Without it the stored path is read as it is: not a file here.
  ViewportPainter bare;
  REQUIRE(bare.assetNote(*s.find(asset)) != "");
  AssetCache::setParser(nullptr);
}

TEST_CASE("Scene Editor inputs: what an inlet receives goes under its node", "[scene_editor]")
{
  // The document: a group moved and turned, an Input node under it, a cube.
  SceneData s;
  const int group = s.add(NodeKind::Empty);
  s.find(group)->position = {10.f, 0.f, 0.f};
  s.find(group)->rotation = {0.f, 90.f, 0.f};
  const int cube = s.add(NodeKind::Cube);
  const int input = s.add(NodeKind::Input, group);
  s.find(input)->position = {0.f, 0.f, 2.f};
  s.find(input)->scale = {2.f, 2.f, 2.f};
  const int other = s.add(NodeKind::Input);
  REQUIRE(s.inputs() == std::vector<int32_t>{input, other});
  REQUIRE(s.find(input)->name == "Input");
  REQUIRE(s.find(other)->name == "Input 2");

  SceneBuilder builder;
  const BuiltScene built = builder.buildWithInputs(s);
  REQUIRE(built.state);
  REQUIRE(built.inputs.size() == 2);
  REQUIRE(built.inputs[0].node == input);
  REQUIRE(built.inputs[1].node == other);

  // What comes in, made elsewhere: a sphere one unit along X, and a light.
  SceneData in;
  const int sphere = in.add(NodeKind::Sphere);
  in.find(sphere)->position = {1.f, 0.f, 0.f};
  in.find(sphere)->color = {0.f, 0.5f, 1.f, 1.f};
  in.add(NodeKind::Light);
  SceneBuilder upstream;
  const auto incoming = upstream.build(in);

  // Nothing connected: the scene of the document, as it is.
  REQUIRE(graft(built, {}) == built.state);
  {
    const InputContent none{.node = input, .scenes = {}};
    REQUIRE(graft(built, std::span<const InputContent>{&none, 1}) == built.state);
  }

  const InputContent content{.node = input, .scenes = {incoming}};
  const auto out = graft(built, std::span<const InputContent>{&content, 1});
  REQUIRE(out);
  REQUIRE(out != built.state);
  REQUIRE(out->version != built.state->version);
  // The roots that hold no input are the same objects: nothing of theirs is
  // sent to the GPU again.
  REQUIRE(out->roots->size() == built.state->roots->size());
  REQUIRE((*out->roots)[1] == (*built.state->roots)[1]);
  REQUIRE((*out->roots)[2] == (*built.state->roots)[2]);
  REQUIRE((*out->roots)[0] != (*built.state->roots)[0]);

  auto flat = flatten(out);
  REQUIRE(flat.draws.size() == 2);
  REQUIRE(flat.loaderLights.size() == 1);
  bool foundSphere = false;
  for(const auto& dc : flat.draws)
  {
    REQUIRE(dc.material);
    if(dc.material->base_color_factor[1] == Approx(0.5f))
    {
      foundSphere = true;
      // In the input: (1, 0, 0). The input doubles it and puts it 2 along Z;
      // the group turns that 90 degrees about Y (its X is the world's -Z,
      // its Z the world's X) and puts it at x = 10.
      requireNear(dc.worldTransform.column(3).toVector3D(), {12.f, 0.f, -2.f});
      // Twice as large.
      REQUIRE(dc.worldTransform.column(0).toVector3D().length() == Approx(2.f));
    }
  }
  REQUIRE(foundSphere);
  // Its material is part of the scene, with the document's own.
  REQUIRE(out->materials);
  REQUIRE(out->materials->size() == 2);

  // The same scene on the two inputs: its shapes and its light once under
  // each. The renderers know a light by its identity, so the second input
  // has a light of its own, which is the same one at every frame.
  const InputContent both[2]
      = {{.node = input, .scenes = {incoming}}, {.node = other, .scenes = {incoming}}};
  flat = flatten(graft(built, both));
  REQUIRE(flat.draws.size() == 3);
  REQUIRE(flat.loaderLights.size() == 2);
  REQUIRE(flat.loaderLights[0].light->stable_id != flat.loaderLights[1].light->stable_id);
  {
    const auto again = flatten(graft(built, both));
    REQUIRE(again.loaderLights.size() == 2);
    for(int i = 0; i < 2; i++)
      REQUIRE(again.loaderLights[i].light->stable_id == flat.loaderLights[i].light->stable_id);
  }

  // An input that is not in the document any more: left out.
  const InputContent gone{.node = 9999, .scenes = {incoming}};
  flat = flatten(graft(built, std::span<const InputContent>{&gone, 1}));
  REQUIRE(flat.draws.size() == 1);

  // A hidden input shows nothing of what it receives.
  s.find(input)->visible = false;
  const BuiltScene hidden = builder.buildWithInputs(s);
  flat = flatten(graft(hidden, std::span<const InputContent>{&content, 1}));
  REQUIRE(flat.draws.size() == 1);
  REQUIRE(flat.loaderLights.empty());

  // Moving the input moves what it holds, and the incoming scene is not
  // touched: its nodes are the same objects in both.
  s.find(input)->visible = true;
  s.find(input)->position = {0.f, 0.f, 0.f};
  s.find(input)->scale = {1.f, 1.f, 1.f};
  s.find(group)->rotation = {0.f, 0.f, 0.f};
  const BuiltScene moved = builder.buildWithInputs(s);
  flat = flatten(graft(moved, std::span<const InputContent>{&content, 1}));
  REQUIRE(flat.draws.size() == 2);
  for(const auto& dc : flat.draws)
    if(dc.material->base_color_factor[1] == Approx(0.5f))
      requireNear(dc.worldTransform.column(3).toVector3D(), {11.f, 0.f, 0.f});
  (void)cube;
}

TEST_CASE("Scene Editor inputs: the document's camera is the one that counts", "[scene_editor]")
{
  SceneData s = SceneData::defaultScene();
  const int input = s.add(NodeKind::Input);
  SceneBuilder builder;
  const BuiltScene built = builder.buildWithInputs(s);
  REQUIRE(built.state->active_camera_id.value != 0);

  // What comes in has an active camera too.
  SceneBuilder upstream;
  const auto incoming = upstream.build(SceneData::defaultScene());
  REQUIRE(incoming->active_camera_id.value != 0);
  REQUIRE(incoming->active_camera_id != built.state->active_camera_id);

  const InputContent content{.node = input, .scenes = {incoming}};
  const auto out = graft(built, std::span<const InputContent>{&content, 1});
  REQUIRE(out->active_camera_id == built.state->active_camera_id);

  // Without one in the document, the input's is used.
  for(auto& n : s.nodes)
    n.activeCamera = false;
  const BuiltScene noCamera = builder.buildWithInputs(s);
  REQUIRE(noCamera.state->active_camera_id.value == 0);
  const auto out2 = graft(noCamera, std::span<const InputContent>{&content, 1});
  REQUIRE(out2->active_camera_id == incoming->active_camera_id);
}

TEST_CASE("Scene Editor inputs: a Part node moves and hides nodes of what comes in", "[scene_editor]")
{
  // What comes in: a group "Rig" at x = 1 holding a cube "Hand" at y = 2 and
  // a sphere "Head"; and a cylinder "Prop" at the root.
  SceneData in;
  const int rig = in.add(NodeKind::Empty);
  in.find(rig)->name = "Rig";
  in.find(rig)->position = {1.f, 0.f, 0.f};
  const int hand = in.add(NodeKind::Cube, rig);
  in.find(hand)->name = "Hand";
  in.find(hand)->position = {0.f, 2.f, 0.f};
  in.find(hand)->color = {0.f, 0.25f, 0.f, 1.f};
  const int head = in.add(NodeKind::Sphere, rig);
  in.find(head)->name = "Head";
  in.find(head)->color = {0.f, 0.5f, 0.f, 1.f};
  const int prop = in.add(NodeKind::Cylinder);
  in.find(prop)->name = "Prop";
  in.find(prop)->color = {0.f, 0.75f, 0.f, 1.f};
  SceneBuilder upstream;
  const auto incoming = upstream.build(in);

  // Where the draw of a given green is.
  const auto where = [](const score::gfx::FlatScene& flat, float green) -> std::optional<QVector3D> {
    for(const auto& dc : flat.draws)
      if(dc.material && dc.material->base_color_factor[1] == Approx(green))
        return dc.worldTransform.column(3).toVector3D();
    return std::nullopt;
  };

  SceneData s;
  const int input = s.add(NodeKind::Input);
  s.find(input)->position = {0.f, 0.f, 10.f};
  const int part = s.add(NodeKind::Part, input);
  REQUIRE(s.find(part)->name == "Part");
  SceneBuilder builder;
  const InputContent content{.node = input, .scenes = {incoming}};
  const auto shown = [&] {
    const BuiltScene built = builder.buildWithInputs(s);
    return flatten(graft(built, std::span<const InputContent>{&content, 1}));
  };

  // However many of them there are, each does what it says.
  {
    const SceneData before = s;
    for(int i = 0; i < 70; i++)
    {
      const int other = s.add(NodeKind::Part, input);
      s.find(other)->partPath = QStringLiteral("nothing %1").arg(i);
    }
    const int last = s.add(NodeKind::Part, input);
    s.find(last)->partPath = "Prop";
    s.find(last)->position = {0.f, 5.f, 0.f};
    requireNear(*where(shown(), 0.75f), {0.f, 5.f, 10.f});
    s = before;
  }

  // A Part node is not a node of the scene, and one that names nothing
  // changes nothing.
  {
    const BuiltScene built = builder.buildWithInputs(s);
    REQUIRE(built.inputs.size() == 1);
    REQUIRE(built.inputs[0].parts.size() == 1);
    REQUIRE(flatten(built.state).draws.empty());
    auto flat = shown();
    REQUIRE(flat.draws.size() == 3);
    requireNear(*where(flat, 0.25f), {1.f, 2.f, 10.f});
    requireNear(*where(flat, 0.5f), {1.f, 0.f, 10.f});
    requireNear(*where(flat, 0.75f), {0.f, 0.f, 10.f});
  }

  // A node under a group, by its path: moved on top of where it comes, in
  // the space of its parent. The others stay.
  s.find(part)->partPath = "Rig/Hand";
  s.find(part)->position = {0.f, 0.f, 5.f};
  {
    auto flat = shown();
    REQUIRE(flat.draws.size() == 3);
    requireNear(*where(flat, 0.25f), {1.f, 2.f, 15.f});
    requireNear(*where(flat, 0.5f), {1.f, 0.f, 10.f});
    requireNear(*where(flat, 0.75f), {0.f, 0.f, 10.f});
  }

  // Anywhere below, by its name alone.
  s.find(part)->partPath = "**/Head";
  {
    auto flat = shown();
    requireNear(*where(flat, 0.25f), {1.f, 2.f, 10.f});
    requireNear(*where(flat, 0.5f), {1.f, 0.f, 15.f});
  }

  // A root, with what is under it; scaled about the origin of the input.
  s.find(part)->partPath = "Rig";
  s.find(part)->position = {0.f, 0.f, 0.f};
  s.find(part)->scale = {2.f, 2.f, 2.f};
  {
    auto flat = shown();
    requireNear(*where(flat, 0.25f), {2.f, 4.f, 10.f});
    requireNear(*where(flat, 0.5f), {2.f, 0.f, 10.f});
    requireNear(*where(flat, 0.75f), {0.f, 0.f, 10.f});
  }

  // A path that matches at every level moves the top one only: once.
  s.find(part)->partPath = "**";
  s.find(part)->scale = {1.f, 1.f, 1.f};
  s.find(part)->position = {0.f, 1.f, 0.f};
  {
    auto flat = shown();
    requireNear(*where(flat, 0.25f), {1.f, 3.f, 10.f});
    requireNear(*where(flat, 0.5f), {1.f, 1.f, 10.f});
    requireNear(*where(flat, 0.75f), {0.f, 1.f, 10.f});
  }

  // Hidden: the nodes it names are, the others are not.
  s.find(part)->partPath = "Rig/*";
  s.find(part)->visible = false;
  {
    auto flat = shown();
    REQUIRE(flat.draws.size() == 1);
    REQUIRE(where(flat, 0.75f));
  }

  // Two parts: each its nodes; and nodes that are not there (yet) are no
  // trouble.
  s.find(part)->visible = true;
  s.find(part)->partPath = "Prop";
  s.find(part)->position = {0.f, 0.f, 1.f};
  const int part2 = s.add(NodeKind::Part, input);
  s.find(part2)->partPath = "Rig/Hand";
  s.find(part2)->position = {0.f, 0.f, 2.f};
  const int part3 = s.add(NodeKind::Part, input);
  s.find(part3)->partPath = "Nothing/Here";
  s.find(part3)->position = {9.f, 9.f, 9.f};
  {
    auto flat = shown();
    REQUIRE(flat.draws.size() == 3);
    requireNear(*where(flat, 0.75f), {0.f, 0.f, 11.f});
    requireNear(*where(flat, 0.25f), {1.f, 2.f, 12.f});
    requireNear(*where(flat, 0.5f), {1.f, 0.f, 10.f});
  }

  // The incoming scene is not touched: what no part names is the same
  // object in what goes out.
  {
    const BuiltScene built = builder.buildWithInputs(s);
    const auto out = graft(built, std::span<const InputContent>{&content, 1});
    REQUIRE(flatten(incoming).draws.size() == 3);
    requireNear(*where(flatten(incoming), 0.25f), {1.f, 2.f, 0.f});
    (void)out;
  }
  (void)prop;
}

TEST_CASE("Scene Editor inputs: a geometry without a name is a part too", "[scene_editor]")
{
  // What a geometry connected directly arrives as: one node with no name.
  auto node = std::make_shared<ossia::scene_node>();
  SceneBuilder shapes;
  SceneData one;
  one.add(NodeKind::Cube);
  const auto cube = shapes.build(one);
  node->children = (*cube->roots)[0]->children;
  auto incoming = std::make_shared<ossia::scene_state>(*cube);
  incoming->roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
      std::vector<ossia::scene_node_ptr>{node});

  SceneData s;
  const int input = s.add(NodeKind::Input);
  const int part = s.add(NodeKind::Part, input);
  s.find(part)->partPath = "*";
  s.find(part)->position = {0.f, 4.f, 0.f};
  SceneBuilder builder;
  const BuiltScene built = builder.buildWithInputs(s);
  const InputContent content{.node = input, .scenes = {incoming}};
  const auto flat = flatten(graft(built, std::span<const InputContent>{&content, 1}));
  REQUIRE(flat.draws.size() == 1);
  requireNear(flat.draws[0].worldTransform.column(3).toVector3D(), {0.f, 4.f, 0.f});
}

TEST_CASE("Scene Editor view: what is framed has room around it", "[scene_editor]")
{
  ensureApp();
  const float scale = GENERATE(0.1f, 1.f, 20.f);
  CAPTURE(scale);
  SceneData s;
  const int cube = s.add(NodeKind::Cube);
  s.find(cube)->position = {3.f, 1.f, -2.f};
  s.find(cube)->scale = {scale, scale, scale};

  ViewportPainter vp;
  vp.frame(s, cube);
  requireNear(vp.camera.target, s.find(cube)->position);
  // The sphere around the cube, of side 1, in the height of the view.
  const float radius = 0.5f * std::sqrt(3.f) * scale;
  const float filled
      = radius / (vp.camera.distance * std::tan(qDegreesToRadians(0.5f * vp.camera.fov)));
  CHECK(filled > 0.5f);
  CHECK(filled < 0.75f);
}

TEST_CASE("Scene mailbox: every reader gets the latest scene, the writer frees the old ones", "[scene_editor]")
{
  SceneMailbox box;
  REQUIRE_FALSE(box.get());
  const auto make = [] { return std::make_shared<const ossia::scene_state>(); };

  auto first = make();
  const std::weak_ptr<const ossia::scene_state> old = first;
  box.set(std::move(first));
  // Two renderers, and one that is made later on.
  auto one = box.get(), two = box.get();
  REQUIRE(one);
  CHECK(one->state == old.lock());
  CHECK(two == one);

  const auto second = make();
  box.set(make());
  box.set(second);
  one = box.get();
  two = box.get();
  CHECK(one->state == second);
  CHECK(two == one);
  CHECK(box.get() == one);
  // The render thread let go of the first scene: that did not free it.
  CHECK_FALSE(old.expired());
  box.set(make());
  CHECK(old.expired());
}

TEST_CASE("Scene mailbox: a scene is whole when it is read while others are set", "[scene_editor]")
{
  SceneMailbox box;
  constexpr int count = 20'000;
  std::thread writer{[&] {
    for(int i = 1; i <= count; i++)
    {
      auto s = std::make_shared<ossia::scene_state>();
      s->version = i;
      box.set(std::move(s));
    }
  }};
  int64_t last = 0;
  bool ordered = true;
  while(last < count)
    if(const auto built = box.get())
    {
      ordered &= built->state->version >= last;
      last = built->state->version;
    }
  writer.join();
  CHECK(ordered);
}
