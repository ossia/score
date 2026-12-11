#pragma once
#include <Threedim/SceneEditor/SceneData.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <map>
#include <memory>

namespace Gfx::SceneEditor
{
/**
 * Turns the document of a Scene Editor into the scene the render graph
 * consumes: one scene_node per node, nested as in the document, each holding
 * its transform and its mesh, light or camera.
 *
 * It keeps what does not change between two builds: the vertex buffers of
 * each primitive shape (shared by every node of that shape), and the ids the
 * GPU side keys its storage on, so that moving a node uploads nothing but a
 * transform. Not thread-safe: build() is called from one thread, and what it
 * returns is immutable and can go anywhere.
 */
class SceneBuilder
{
public:
  SceneBuilder();
  std::shared_ptr<const ossia::scene_state> build(const SceneData& scene);

  //! Positions (3 floats), normals (3), texture coordinates (2) and triangle
  //! indices of the unit shape of a primitive kind.
  struct Shape
  {
    std::shared_ptr<std::vector<float>> positions, normals, texcoords;
    std::shared_ptr<std::vector<uint32_t>> indices;
  };
  static Shape makeShape(NodeKind kind);

private:
  struct ShapeBuffers
  {
    ossia::buffer_resource_ptr positions, normals, texcoords, indices;
    uint32_t vertexCount{}, indexCount{};
    ossia::aabb bounds;
  };
  //! What is kept for a node from one build to the next.
  struct NodeCache
  {
    NodeKind kind{NodeKind::Empty};
    uint64_t meshId{}, materialId{}, lightId{}, cameraId{}, transformId{};
    //! The material inputs the cached components were made from.
    QVector4D color;
    float metallic{}, roughness{};
    QVector3D emissive;
    float emissiveStrength{};
    ossia::mesh_component_ptr mesh;
    ossia::material_component_ptr material;
  };

  const ShapeBuffers& shape(NodeKind kind);
  ossia::scene_node_ptr buildNode(
      const SceneData& scene, const SceneNode& node,
      std::vector<ossia::material_component_ptr>& materials,
      ossia::scene_node_id& activeCamera);

  std::map<NodeKind, ShapeBuffers> m_shapes;
  std::map<int32_t, NodeCache> m_nodes;
  //! Distinguishes the node ids of two editors in one document.
  uint64_t m_seed{};
  int64_t m_version{};
};
}
