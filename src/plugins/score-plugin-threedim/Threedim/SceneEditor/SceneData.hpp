#pragma once
#include <QMatrix4x4>
#include <QQuaternion>
#include <QString>
#include <QVector3D>
#include <QVector4D>

#include <ossia/detail/hash_map.hpp>

#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

/**
 * The document of a Scene Editor: a flat list of nodes, each with a parent, a
 * transform and what it is (a primitive, a light, a camera, or nothing: a
 * group). This is plain data, with no engine type in it: the editor edits it,
 * SceneBuilder turns it into the scene the render graph consumes.
 */
namespace Gfx::SceneEditor
{
inline constexpr float pi = std::numbers::pi_v<float>;

enum class NodeKind : int32_t
{
  Empty,
  Cube,
  Sphere,
  Plane,
  Cylinder,
  Cone,
  Torus,
  Light,
  Camera,
  //! A file loaded by the Asset Loader's parsers (obj, gltf, glb, fbx, ply, stl, ...).
  Asset,
  //! What an inlet of the process receives while the score plays: a scene or
  //! a geometry made elsewhere (a depth camera, a generator), placed here.
  Input,
  /**
   * Some of the nodes an Input node receives, named by their path in what
   * comes in: its transform is applied to them, on top of the one they come
   * with, and hiding it hides them. Always under its Input node. It is kept
   * with the scene whether or not such nodes are there at the moment.
   */
  Part
};
inline constexpr std::size_t nodeKindCount = std::size_t(NodeKind::Part) + 1;

//! The modes of the Light process, in its order.
enum class LightKind : int32_t
{
  Directional,
  Point,
  Spot,
  Rect,
  Disk,
  Sphere,
  Dome
};

//! How a light weakens with distance: the Falloff of the Light process.
enum class LightDecay : int32_t
{
  None,
  Linear,
  //! Physically correct.
  Quadratic,
  Cubic
};

struct SceneNode
{
  int32_t id{};
  //! id of the parent node, -1 at the root.
  int32_t parent{-1};
  QString name;
  NodeKind kind{NodeKind::Empty};
  //! A hidden node hides its children too.
  bool visible{true};

  QVector3D position{0.f, 0.f, 0.f};
  //! Euler angles in degrees, applied as QQuaternion::fromEulerAngles does
  //! (the convention of the Light, Transform and primitive processes).
  QVector3D rotation{0.f, 0.f, 0.f};
  QVector3D scale{1.f, 1.f, 1.f};

  // Primitives: a PBR material. Colours are what the colour picker shows.
  QVector4D color{0.8f, 0.8f, 0.8f, 1.f};
  float metallic{0.f};
  float roughness{0.5f};
  QVector3D emissive{0.f, 0.f, 0.f};
  float emissiveStrength{1.f};

  // Lights: what the Light process has. They shine along the local -Z axis.
  LightKind light{LightKind::Point};
  QVector3D lightColor{1.f, 1.f, 1.f};
  float intensity{5.f};
  //! 0: no limit.
  float range{0.f};
  //! Degrees, for spots.
  float innerCone{20.f};
  float outerCone{35.f};
  bool castShadow{true};
  // The other parameters of the Light process, with its defaults.
  LightDecay decay{LightDecay::Quadratic};
  //! Size of an area light: width and height of a Rect, radius of a Disk or
  //! a Sphere.
  float lightWidth{1.f};
  float lightHeight{1.f};
  float lightRadius{0.5f};
  float shadowBias{0.001f};
  float shadowNormalBias{0.01f};

  // Cameras. They look along the local -Z axis, +Y up.
  //! Vertical field of view, degrees.
  float fov{50.f};
  float nearPlane{0.1f};
  float farPlane{1000.f};
  //! The camera the scene is seen through: one at most.
  bool activeCamera{false};

  // Assets: the file the node shows.
  QString assetPath;

  // Parts: which nodes of what the Input node above receives. Their names
  // from the roots down, separated by '/', with the wildcards of the scene
  // tools (Scene Graph Filter...): '*' any name or part of one, '**' any
  // number of levels, '?' one character. Empty: none.
  QString partPath;

  bool operator==(const SceneNode&) const noexcept = default;

  bool isPrimitive() const noexcept
  {
    return kind >= NodeKind::Cube && kind <= NodeKind::Torus;
  }
  QQuaternion orientation() const noexcept
  {
    return QQuaternion::fromEulerAngles(rotation);
  }
  //! Translation x rotation x scale, relative to the parent.
  QMatrix4x4 localMatrix() const noexcept;
};

struct SceneData
{
  std::vector<SceneNode> nodes;
  int32_t nextId{1};

  bool operator==(const SceneData&) const noexcept = default;

  const SceneNode* find(int32_t id) const noexcept;
  SceneNode* find(int32_t id) noexcept;
  //! Ids of the nodes whose parent is `id` (-1: the roots), in list order.
  //! For one node. For all of them, see SceneIndex.
  std::vector<int32_t> childrenOf(int32_t id) const;
  //! Local-to-world matrix of a node, through its parents.
  QMatrix4x4 worldMatrix(int32_t id) const;
  //! Local-to-world matrix of the parent of a node (identity at the root).
  QMatrix4x4 parentWorldMatrix(int32_t id) const;

  //! Adds a node of this kind with its default properties and a free name;
  //! returns its id.
  int32_t add(NodeKind kind, int32_t parent = -1);
  //! Removes a node and everything under it.
  void remove(int32_t id);
  //! A node and everything under it, the node first: what copy keeps.
  std::vector<SceneNode> subtree(int32_t id) const;
  //! Whether a node of this kind can be under that parent (-1: the root). A
  //! Part is only something under its Input node, and nothing is under a Part:
  //! it is not a node of the scene that is sent out.
  bool canHold(int32_t parent, NodeKind kind) const noexcept;
  //! Whether a node is this one, or somewhere under it.
  bool isUnder(int32_t id, int32_t ancestor) const noexcept;
  //! Adds a copied subtree (its first node is its root) under a parent, with
  //! new ids and a free name; returns the id of the new root, or -1 when the
  //! parent cannot hold it.
  int32_t paste(const std::vector<SceneNode>& nodes, int32_t parent = -1);
  //! Copies a node and everything under it next to the original; returns the
  //! id of the copy, or -1.
  int32_t duplicate(int32_t id);
  /**
   * Whether a node put under that parent could not keep its shape.
   *
   * A node has a translation, a rotation and a scale. Under a parent scaled
   * more along one axis than another, a node turned to the side is slanted,
   * whatever those three are: nothing makes it look as it did.
   *
   * A node its present parents already slant can always go where nothing does
   * (the root, an evenly scaled parent): it is straightened there.
   */
  bool wouldDeform(int32_t id, int32_t newParent) const;
  //! Moves a node under another parent (-1: the root), keeping it where it is
  //! in the world, with its shape. Refused (false) when the parent is the node
  //! or under it, cannot hold it, or would deform it.
  bool reparent(int32_t id, int32_t newParent);
  //! Moves a node by steps for as long as another one with the same parent is
  //! at the same place: two nodes there look like one.
  void moveApart(int32_t id, QVector3D step);
  //! This name, or the first of "name 2", "name 3"... that no node has.
  QString freeName(const QString& base) const;
  //! Ids of the Input nodes, in list order: one inlet of the process each.
  std::vector<int32_t> inputs() const;
  //! Makes this camera the active one and the others not.
  void setActiveCamera(int32_t id);

  //! What a new process starts with: a cube, a light and a camera.
  static SceneData defaultScene();
};

/**
 * What going through the nodes of a scene needs and their list alone does not
 * give: where a node is in the list, its children, its place in the world.
 * It is made in one pass, where asking the scene for each node goes through the
 * whole list every time. Right for the scene it was made from, as it was then.
 *
 * Nodes are named by their position in SceneData::nodes. A node whose parent is
 * not in the scene is a root. One in a cycle of parents (a damaged document) is
 * under no root.
 */
class SceneIndex
{
public:
  SceneIndex() = default;
  explicit SceneIndex(const SceneData& scene) { build(scene); }

  void build(const SceneData& scene);
  //! Position of the node with this id, or -1.
  int32_t find(int32_t id) const noexcept;
  //! The children of a node, or the roots for -1, in list order.
  std::span<const int32_t> children(int32_t node) const noexcept;
  //! A node and everything under it, parents before their children.
  std::vector<int32_t> subtree(int32_t node) const;

  //! Where the nodes are in the world, and whether they show, through their
  //! parents: for world() and visible(), after build().
  void place(const SceneData& scene);
  const QMatrix4x4& world(int32_t node) const noexcept { return m_places[node].world; }
  bool visible(int32_t node) const noexcept { return m_places[node].visible; }

private:
  struct Place
  {
    QMatrix4x4 world;
    bool visible{true};
  };
  ossia::hash_map<int32_t, int32_t> m_positions;
  std::vector<int32_t> m_parents;
  //! The children of all the nodes, one node after the other, the roots
  //! first; those of node n are from m_first[n + 1] to m_first[n + 2].
  std::vector<int32_t> m_children, m_first;
  std::vector<int32_t> m_order;
  std::vector<Place> m_places;
};

//! Whether a node of a kind can be under one of another kind: see
//! SceneData::canHold.
constexpr bool canBeUnder(NodeKind parent, NodeKind child) noexcept
{
  return child == NodeKind::Part ? parent == NodeKind::Input : parent != NodeKind::Part;
}

QString kindName(NodeKind k);
}
