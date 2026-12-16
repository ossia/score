#pragma once
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/SceneGraft.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <array>
#include <functional>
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
 *
 * Asset nodes take their content from AssetCache: a file that is still
 * loading contributes nothing yet, and AssetCache::changed says when to
 * build again.
 */
class SceneBuilder
{
public:
  SceneBuilder();
  std::shared_ptr<const ossia::scene_state> build(const SceneData& scene);
  //! Where the Input nodes are in the scene build() returned last: what
  //! graft() needs to put under them what their inlets receive.
  const std::vector<InputSlot>& inputs() const noexcept { return m_inputs; }
  //! The scene and the places of its inputs, together.
  BuiltScene buildWithInputs(const SceneData& scene)
  {
    auto state = build(scene);
    return BuiltScene{.state = std::move(state), .inputs = m_inputs};
  }

  //! The file of an Asset node, from the path the node stores: whoever has
  //! the document resolves the paths relative to it. Unset: the path as it is.
  std::function<QString(const QString&)> locate;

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
    //! The nodes of an asset as this node holds them, and the file they
    //! were made from.
    std::shared_ptr<const ossia::scene_state> assetState;
    std::vector<ossia::scene_node_ptr> assetRoots;
  };

  const ShapeBuffers& shape(NodeKind kind);
  //! What the nodes add to the scene besides themselves.
  struct Collected
  {
    std::vector<ossia::material_component_ptr> materials;
    std::vector<ossia::animation_component_ptr> animations;
    std::vector<ossia::skeleton_component_ptr> skeletons;
    //! Those of the files: two nodes of one file have the same.
    ossia::hash_set<const void*> fromAssets;
    ossia::scene_node_id activeCamera{};
  };
  //! at: the node, as m_index counts them; path: where it is, from the roots
  //! (see InputSlot).
  ossia::scene_node_ptr buildNode(
      const SceneData& scene, int32_t at, Collected& collected,
      std::vector<uint32_t>& path);

  //! By kind; made when first used.
  std::array<ShapeBuffers, nodeKindCount> m_shapes;
  ossia::hash_map<int32_t, NodeCache> m_nodes;
  //! Of the scene being built.
  SceneIndex m_index;
  std::vector<InputSlot> m_inputs;
  //! Distinguishes the node ids of two editors in one document.
  uint64_t m_seed{};
  int64_t m_version{};
};
}
