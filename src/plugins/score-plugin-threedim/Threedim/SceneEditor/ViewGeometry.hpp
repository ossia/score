#pragma once
#include <Threedim/SceneEditor/SceneData.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QVector3D>

#include <cstdint>
#include <memory>
#include <vector>

namespace Gfx::SceneEditor
{
//! A vertex of what the 3D view draws: 36 bytes, as the GPU reads them.
struct ViewVertex
{
  float position[3];
  float normal[3];
  float uv[2];
  //! As shown on the screen (not linear).
  uint8_t rgba[4];
};
static_assert(sizeof(ViewVertex) == 36);

//! A point of a point cloud, or a splat shown as a disc: 20 bytes.
struct ViewPoint
{
  float position[3];
  uint8_t rgba[4];
  //! World units; 0: the view's point size.
  float radius;
};
static_assert(sizeof(ViewPoint) == 20);

//! A run of triangles of one material.
struct ViewPart
{
  uint32_t firstIndex{};
  uint32_t indexCount{};
  //! Unused: -1.
  int32_t texture{-1};
  //! Texels more transparent than this are not drawn; 0: all are.
  float alphaCutoff{0.f};
};

/**
 * The shapes of a scene on the CPU, in one plain form whatever the file it
 * came from: triangles with a normal and a colour, and a thinning of its
 * points. Everything is in the scene's own space (the transforms of its
 * nodes are applied), so that one matrix places the whole of it.
 *
 * The editing view does not draw this (the Geometry viewer's renderer draws
 * the scene itself): it is what a click is tested against, what gives a file
 * its bounds, and what the line preview thins its wireframe from.
 */
struct ViewGeometry
{
  std::vector<ViewVertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<ViewPart> parts;
  std::vector<ViewPoint> points;

  //! Points of the source, before the thinning that keeps `points` drawable.
  uint64_t sourcePoints{};
  //! Whether the points are gaussian splats (discs of their own size).
  bool splats{false};

  //! Bounds of the triangles and of the bulk of the points (a splat scene
  //! has stray points far away, which would make "frame all" useless).
  //! min > max: nothing.
  QVector3D boundsMin{1.f, 1.f, 1.f}, boundsMax{-1.f, -1.f, -1.f};

  /**
   * The triangles in a tree of boxes, for a click: a node is followed by its
   * first child and names the second one, a leaf names a run of `order`. Empty
   * for a small shape.
   */
  struct Box
  {
    float lo[3];
    //! Of a leaf: where its run starts. Of a node: its second child.
    uint32_t first;
    float hi[3];
    //! Triangles of a leaf; 0: a node.
    uint32_t count;
  };
  static_assert(sizeof(Box) == 32);
  std::vector<Box> boxes;
  //! Triangle numbers, leaf by leaf.
  std::vector<uint32_t> order;
  //! Makes the tree, once the triangles are complete.
  void buildBoxes();

  //! What the shaded view shares with this (the converted points of a
  //! cloud): held so that it is converted once.
  std::vector<std::shared_ptr<const void>> keep;

  bool hasBounds() const noexcept { return boundsMin.x() <= boundsMax.x(); }
  bool empty() const noexcept { return indices.empty() && points.empty(); }
  std::size_t triangles() const noexcept { return indices.size() / 3; }
  //! Distance along a ray to the nearest triangle, or a negative number.
  //! tested: counts the triangles that were looked at.
  float intersect(
      QVector3D origin, QVector3D direction, std::size_t* tested = nullptr) const;
  //! The nearest point (along the ray, of unit direction) that lies within
  //! `tangent` times its distance of the ray, or within `slack` of it, or
  //! inside its own disc: its distance to the ray, with `along` its distance
  //! along it; negative when there is none.
  float nearestPoint(
      QVector3D origin, QVector3D direction, float tangent, float slack, float& along) const;
};

//! Most points kept per cloud: an even thinning, enough to click on.
inline constexpr std::size_t maxViewPoints = 300'000;

//! Most triangles kept per scene: what comes after them only counts for the
//! bounds.
inline constexpr std::size_t maxViewTriangles = 40'000'000;

//! Thread-safe: reads the scene, touches nothing else.
std::shared_ptr<const ViewGeometry> extractViewGeometry(
    const ossia::scene_state& scene, std::size_t maxTriangles = maxViewTriangles);

//! The unit shape of a primitive kind; null for the kinds that have none.
//! One object per kind, made once. GUI thread.
std::shared_ptr<const ViewGeometry> shapeViewGeometry(NodeKind kind);
}
