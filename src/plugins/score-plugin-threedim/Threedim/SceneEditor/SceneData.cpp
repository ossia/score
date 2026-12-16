#include "SceneData.hpp"

#include <algorithm>

namespace Gfx::SceneEditor
{
QMatrix4x4 SceneNode::localMatrix() const noexcept
{
  QMatrix4x4 m;
  m.translate(position);
  m.rotate(orientation());
  m.scale(scale);
  return m;
}

const SceneNode* SceneData::find(int32_t id) const noexcept
{
  for(auto& n : nodes)
    if(n.id == id)
      return &n;
  return nullptr;
}

SceneNode* SceneData::find(int32_t id) noexcept
{
  for(auto& n : nodes)
    if(n.id == id)
      return &n;
  return nullptr;
}

std::vector<int32_t> SceneData::childrenOf(int32_t id) const
{
  std::vector<int32_t> res;
  for(auto& n : nodes)
    if(n.parent == id)
      res.push_back(n.id);
  return res;
}

QMatrix4x4 SceneData::worldMatrix(int32_t id) const
{
  QMatrix4x4 m;
  // Bounded walk: a broken document with a parent cycle must not hang the UI.
  int guard = 0;
  for(auto* n = find(id); n && guard < 256; n = find(n->parent), guard++)
    m = n->localMatrix() * m;
  return m;
}

QMatrix4x4 SceneData::parentWorldMatrix(int32_t id) const
{
  if(auto* n = find(id))
    return worldMatrix(n->parent);
  return {};
}

QString kindName(NodeKind k)
{
  switch(k)
  {
    case NodeKind::Empty: return QStringLiteral("Group");
    case NodeKind::Cube: return QStringLiteral("Cube");
    case NodeKind::Sphere: return QStringLiteral("Sphere");
    case NodeKind::Plane: return QStringLiteral("Plane");
    case NodeKind::Cylinder: return QStringLiteral("Cylinder");
    case NodeKind::Cone: return QStringLiteral("Cone");
    case NodeKind::Torus: return QStringLiteral("Torus");
    case NodeKind::Light: return QStringLiteral("Light");
    case NodeKind::Camera: return QStringLiteral("Camera");
    case NodeKind::Asset: return QStringLiteral("Asset");
    case NodeKind::Input: return QStringLiteral("Input");
    case NodeKind::Part: return QStringLiteral("Part");
  }
  return QStringLiteral("Node");
}

int32_t SceneData::add(NodeKind kind, int32_t parent)
{
  SceneNode n;
  n.id = nextId++;
  n.parent = find(parent) ? parent : -1;
  n.kind = kind;
  // A free name: paths in the scene tools are built from names.
  const QString base = kindName(kind);
  n.name = base;
  for(int k = 2; k < 10000; k++)
  {
    const bool taken = std::any_of(
        nodes.begin(), nodes.end(), [&](const SceneNode& o) { return o.name == n.name; });
    if(!taken)
      break;
    n.name = QStringLiteral("%1 %2").arg(base).arg(k);
  }
  if(kind == NodeKind::Camera)
  {
    const bool hasActive = std::any_of(
        nodes.begin(), nodes.end(), [](const SceneNode& o) { return o.activeCamera; });
    n.activeCamera = !hasActive;
  }
  nodes.push_back(n);
  return n.id;
}

std::vector<int32_t> SceneData::inputs() const
{
  std::vector<int32_t> res;
  for(auto& n : nodes)
    if(n.kind == NodeKind::Input)
      res.push_back(n.id);
  return res;
}

void SceneData::remove(int32_t id)
{
  // The node and its descendants: collect, then erase.
  std::vector<int32_t> doomed{id};
  for(std::size_t i = 0; i < doomed.size(); i++)
    for(auto& n : nodes)
      if(n.parent == doomed[i]
         && std::find(doomed.begin(), doomed.end(), n.id) == doomed.end())
        doomed.push_back(n.id);
  std::erase_if(nodes, [&](const SceneNode& n) {
    return std::find(doomed.begin(), doomed.end(), n.id) != doomed.end();
  });
}

std::vector<SceneNode> SceneData::subtree(int32_t id) const
{
  std::vector<SceneNode> res;
  const auto* root = find(id);
  if(!root)
    return res;
  // In list order, parents before their children.
  std::vector<int32_t> ids{id};
  for(std::size_t i = 0; i < ids.size(); i++)
    for(auto& n : nodes)
      if(n.parent == ids[i] && std::find(ids.begin(), ids.end(), n.id) == ids.end())
        ids.push_back(n.id);
  for(int32_t i : ids)
    res.push_back(*find(i));
  return res;
}

int32_t SceneData::paste(const std::vector<SceneNode>& copied, int32_t parent)
{
  if(copied.empty())
    return -1;
  std::vector<std::pair<int32_t, int32_t>> map;
  std::vector<SceneNode> fresh;
  for(const SceneNode& src : copied)
  {
    SceneNode c = src;
    c.id = nextId++;
    map.emplace_back(src.id, c.id);
    // The scene keeps the active camera it has.
    c.activeCamera = false;
    fresh.push_back(c);
  }
  for(std::size_t k = 1; k < fresh.size(); k++)
  {
    // Children follow their new parent; what pointed outside the copy goes
    // under its root.
    int32_t to = fresh.front().id;
    for(auto& [o, nw] : map)
      if(fresh[k].parent == o)
        to = nw;
    fresh[k].parent = to;
  }
  auto& root = fresh.front();
  root.parent = find(parent) ? parent : -1;
  const QString base = root.name;
  for(int k = 2; k < 10000; k++)
  {
    const bool taken = std::any_of(
        nodes.begin(), nodes.end(), [&](const SceneNode& o) { return o.name == root.name; });
    if(!taken)
      break;
    root.name = QStringLiteral("%1 %2").arg(base).arg(k);
  }
  const int32_t res = root.id;
  nodes.insert(nodes.end(), fresh.begin(), fresh.end());
  return res;
}

int32_t SceneData::duplicate(int32_t id)
{
  const auto* src = find(id);
  if(!src)
    return -1;
  const int32_t res = paste(subtree(id), src->parent);
  if(auto* n = find(res))
    n->position += QVector3D{0.5f, 0.f, 0.5f};
  return res;
}

bool SceneData::reparent(int32_t id, int32_t newParent)
{
  auto* n = find(id);
  if(!n || id == newParent)
    return false;
  if(newParent != -1 && !find(newParent))
    return false;
  // Not under itself.
  int guard = 0;
  for(auto* p = find(newParent); p && guard < 256; p = find(p->parent), guard++)
    if(p->id == id)
      return false;

  const QMatrix4x4 world = worldMatrix(id);
  const QMatrix4x4 local = worldMatrix(newParent).inverted() * world;
  n->parent = newParent;
  // Back to translation / rotation / scale: exact when the parents are not
  // sheared, which is all this editor can make.
  n->position = local.column(3).toVector3D();
  const QVector3D sx = local.column(0).toVector3D(), sy = local.column(1).toVector3D(),
                  sz = local.column(2).toVector3D();
  n->scale = {sx.length(), sy.length(), sz.length()};
  QMatrix3x3 r;
  const QVector3D ax = sx.normalized(), ay = sy.normalized(), az = sz.normalized();
  r(0, 0) = ax.x(); r(1, 0) = ax.y(); r(2, 0) = ax.z();
  r(0, 1) = ay.x(); r(1, 1) = ay.y(); r(2, 1) = ay.z();
  r(0, 2) = az.x(); r(1, 2) = az.y(); r(2, 2) = az.z();
  n->rotation = QQuaternion::fromRotationMatrix(r).toEulerAngles();
  return true;
}

void SceneData::setActiveCamera(int32_t id)
{
  for(auto& n : nodes)
    n.activeCamera = (n.id == id && n.kind == NodeKind::Camera);
}

SceneData SceneData::defaultScene()
{
  SceneData s;
  const int32_t cube = s.add(NodeKind::Cube);
  s.find(cube)->position = {0.f, 0.5f, 0.f};

  const int32_t floor = s.add(NodeKind::Plane);
  s.find(floor)->name = QStringLiteral("Floor");
  s.find(floor)->scale = {10.f, 1.f, 10.f};
  s.find(floor)->color = {0.5f, 0.5f, 0.5f, 1.f};

  const int32_t light = s.add(NodeKind::Light);
  s.find(light)->position = {2.5f, 4.f, 2.f};
  s.find(light)->intensity = 40.f;

  const int32_t cam = s.add(NodeKind::Camera);
  const QVector3D eye{4.f, 3.f, 6.f};
  s.find(cam)->position = eye;
  // Looking at the cube: -Z toward the target.
  s.find(cam)->rotation
      = QQuaternion::fromDirection(eye - QVector3D{0.f, 0.5f, 0.f}, {0.f, 1.f, 0.f})
            .toEulerAngles();
  return s;
}
}
