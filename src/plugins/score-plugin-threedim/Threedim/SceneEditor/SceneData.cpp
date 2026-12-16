#include "SceneData.hpp"

#include <algorithm>
#include <cmath>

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

void SceneIndex::build(const SceneData& scene)
{
  const int32_t count = int32_t(scene.nodes.size());
  m_places.clear();
  m_positions.clear();
  m_positions.reserve(count);
  for(int32_t i = 0; i < count; i++)
    m_positions.emplace(scene.nodes[i].id, i);

  // How many children each has, then where they start, then the children.
  m_parents.resize(count);
  m_first.assign(count + 3, 0);
  for(int32_t i = 0; i < count; i++)
  {
    m_parents[i] = find(scene.nodes[i].parent);
    m_first[m_parents[i] + 3]++;
  }
  for(int32_t i = 3; i < count + 3; i++)
    m_first[i] += m_first[i - 1];
  m_children.resize(count);
  for(int32_t i = 0; i < count; i++)
    m_children[m_first[m_parents[i] + 2]++] = i;
}

int32_t SceneIndex::find(int32_t id) const noexcept
{
  const auto it = m_positions.find(id);
  return it != m_positions.end() ? it->second : -1;
}

std::span<const int32_t> SceneIndex::children(int32_t node) const noexcept
{
  if(m_children.empty())
    return {};
  const int32_t first = m_first[node + 1];
  return {m_children.data() + first, std::size_t(m_first[node + 2] - first)};
}

std::vector<int32_t> SceneIndex::subtree(int32_t node) const
{
  std::vector<int32_t> res{node};
  for(std::size_t i = 0; i < res.size(); i++)
    for(int32_t child : children(res[i]))
      // In a cycle of parents, back to where it started.
      if(child != node)
        res.push_back(child);
  return res;
}

void SceneIndex::place(const SceneData& scene)
{
  m_places.resize(scene.nodes.size());
  for(std::size_t i = 0; i < scene.nodes.size(); i++)
    m_places[i] = {scene.nodes[i].localMatrix(), scene.nodes[i].visible};
  // From the roots down: a parent is where it goes before its children are.
  const auto roots = children(-1);
  m_order.assign(roots.begin(), roots.end());
  for(std::size_t i = 0; i < m_order.size(); i++)
    for(int32_t child : children(m_order[i]))
    {
      const Place& parent = m_places[m_order[i]];
      Place& p = m_places[child];
      p.world = parent.world * p.world;
      p.visible = p.visible && parent.visible;
      m_order.push_back(child);
    }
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
  n.name = freeName(kindName(kind));
  if(kind == NodeKind::Camera)
  {
    const bool hasActive = std::any_of(
        nodes.begin(), nodes.end(), [](const SceneNode& o) { return o.activeCamera; });
    n.activeCamera = !hasActive;
  }
  nodes.push_back(n);
  return n.id;
}

QString SceneData::freeName(const QString& base) const
{
  ossia::hash_set<QString> taken;
  taken.reserve(nodes.size());
  for(auto& n : nodes)
    taken.insert(n.name);
  QString name = base;
  for(int k = 2; taken.contains(name); k++)
    name = QStringLiteral("%1 %2").arg(base).arg(k);
  return name;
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
  const SceneIndex index{*this};
  const int32_t at = index.find(id);
  if(at < 0)
    return;
  std::vector<bool> gone(nodes.size());
  for(int32_t n : index.subtree(at))
    gone[n] = true;
  std::vector<SceneNode> kept;
  kept.reserve(nodes.size());
  for(std::size_t i = 0; i < nodes.size(); i++)
    if(!gone[i])
      kept.push_back(std::move(nodes[i]));
  nodes = std::move(kept);
}

std::vector<SceneNode> SceneData::subtree(int32_t id) const
{
  std::vector<SceneNode> res;
  const SceneIndex index{*this};
  if(const int32_t at = index.find(id); at >= 0)
    for(int32_t n : index.subtree(at))
      res.push_back(nodes[n]);
  return res;
}

int32_t SceneData::paste(const std::vector<SceneNode>& copied, int32_t parent)
{
  if(copied.empty() || !canHold(parent, copied.front().kind))
    return -1;
  ossia::hash_map<int32_t, int32_t> map;
  std::vector<SceneNode> fresh;
  fresh.reserve(copied.size());
  for(const SceneNode& src : copied)
  {
    SceneNode c = src;
    c.id = nextId++;
    map.emplace(src.id, c.id);
    // The scene keeps the active camera it has.
    c.activeCamera = false;
    fresh.push_back(c);
  }
  for(std::size_t k = 1; k < fresh.size(); k++)
  {
    // Children follow their new parent; what pointed outside the copy goes
    // under its root.
    const auto it = map.find(fresh[k].parent);
    fresh[k].parent = it != map.end() ? it->second : fresh.front().id;
  }
  auto& root = fresh.front();
  root.parent = find(parent) ? parent : -1;
  root.name = freeName(root.name);
  const int32_t res = root.id;
  nodes.insert(nodes.end(), fresh.begin(), fresh.end());
  return res;
}

void SceneData::moveApart(int32_t id, QVector3D step)
{
  auto* node = find(id);
  if(!node)
    return;
  // Those a number of steps away, whichever: the first number none has.
  ossia::hash_set<int64_t> taken;
  const float length = step.length();
  for(const auto& n : nodes)
  {
    if(n.id == id || n.parent != node->parent)
      continue;
    const QVector3D away = n.position - node->position;
    const float steps = std::round(QVector3D::dotProduct(away, step) / (length * length));
    if(steps >= 0.f && steps <= float(nodes.size())
       && (away - steps * step).length() < 0.01f * length)
      taken.insert(int64_t(steps));
  }
  int64_t steps = 0;
  while(taken.contains(steps))
    steps++;
  node->position += float(steps) * step;
}

int32_t SceneData::duplicate(int32_t id)
{
  const auto* src = find(id);
  if(!src)
    return -1;
  const int32_t res = paste(subtree(id), src->parent);
  moveApart(res, {0.5f, 0.f, 0.5f});
  return res;
}

bool SceneData::canHold(int32_t parent, NodeKind kind) const noexcept
{
  const auto* p = find(parent);
  return p ? canBeUnder(p->kind, kind) : kind != NodeKind::Part;
}

bool SceneData::isUnder(int32_t id, int32_t ancestor) const noexcept
{
  int guard = 0;
  for(auto* p = find(id); p && guard < 256; p = find(p->parent), guard++)
    if(p->id == ancestor)
      return true;
  return false;
}

namespace
{
//! The axes of a matrix, and how long each is.
struct Axes
{
  QVector3D dir[3], size;

  explicit Axes(const QMatrix4x4& m)
  {
    for(int k = 0; k < 3; k++)
    {
      const QVector3D v = m.column(k).toVector3D();
      size[k] = v.length();
      dir[k] = v.normalized();
    }
  }
  bool flat() const noexcept { return size.x() == 0.f || size.y() == 0.f || size.z() == 0.f; }
  //! At right angles to each other: a rotation and a scale make them.
  bool straight() const noexcept
  {
    constexpr float eps = 1e-3f;
    return std::abs(QVector3D::dotProduct(dir[0], dir[1])) < eps
           && std::abs(QVector3D::dotProduct(dir[1], dir[2])) < eps
           && std::abs(QVector3D::dotProduct(dir[2], dir[0])) < eps;
  }
  //! And of one length: a node under them keeps its shape, however turned.
  bool even() const noexcept
  {
    const float eps = 1e-3f * size.x();
    return straight() && std::abs(size.y() - size.x()) < eps
           && std::abs(size.z() - size.x()) < eps;
  }
};
}

bool SceneData::wouldDeform(int32_t id, int32_t newParent) const
{
  const QMatrix4x4 parent = worldMatrix(newParent);
  bool invertible = false;
  const Axes local{parent.inverted(&invertible) * worldMatrix(id)};
  if(!invertible || local.flat())
    return true;
  return !local.straight() && !Axes{parent}.even();
}

bool SceneData::reparent(int32_t id, int32_t newParent)
{
  auto* n = find(id);
  if(!n || isUnder(newParent, id) || !canHold(newParent, n->kind))
    return false;
  if(newParent != -1 && !find(newParent))
    return false;
  if(wouldDeform(id, newParent))
    return false;

  const QMatrix4x4 world = worldMatrix(id);
  const QMatrix4x4 local = worldMatrix(newParent).inverted() * world;
  n->parent = newParent;
  // Back to translation / rotation / scale. The axes are at right angles, or
  // are put so (see wouldDeform): X as it is, Y as near as can be, Z across.
  n->position = local.column(3).toVector3D();
  Axes axes{local};
  QVector3D ax = axes.dir[0];
  // A mirrored node: one scale is negative, and the rest is a rotation.
  if(QVector3D::dotProduct(QVector3D::crossProduct(ax, axes.dir[1]), axes.dir[2]) < 0.f)
  {
    ax = -ax;
    axes.size.setX(-axes.size.x());
  }
  const QVector3D ay
      = (axes.dir[1] - QVector3D::dotProduct(axes.dir[1], ax) * ax).normalized();
  const QVector3D az = QVector3D::crossProduct(ax, ay);
  n->scale = axes.size;
  QMatrix3x3 r;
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
