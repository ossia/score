#pragma once
#include <Gfx/Graph/RenderState.hpp>

#include <score_plugin_gfx_export.h>

#include <private/qrhi_p.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace score::gfx
{

/**
 * @brief Skins the vertices of the skinned draws on the GPU, for ray tracing.
 *
 * The rasterizer skins in the vertex shader; the mesh arena holds the bind
 * pose. Rays need the posed triangles in a buffer: one compute dispatch reads
 * the bind-pose positions, normals and tangents of every skinned draw from
 * the arena, the joints and weights of each vertex from the skin stream and
 * the joint matrices, and writes the posed attributes into four buffers of
 * the caller, one vec4 per vertex, the draws one after the other:
 *
 *  - positions: what the bottom level structures are built from, and what a
 *    hit interpolates;
 *  - normals and tangents (w: the sign of the bitangent, unchanged), both
 *    normalized, in the space of the mesh;
 *  - previous positions: what the positions were before this dispatch.
 *
 * A vertex is posed as the rasterizer poses it (shaderlib,
 * score_classic_pbr_vertex.glsl): `M = sum(w_k * joint[skeleton + j_k]) /
 * sum(w_k)`, the identity when the weights are all zero; `M * p`,
 * `inverse(transpose(mat3(M))) * n`, `mat3(M) * t`.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtSkinDeform
{
public:
  /// A skinned draw: one row of the table the shader reads. std430.
  struct Job
  {
    uint32_t first{};    // its first vertex in the posed buffers
    uint32_t count{};    // its vertices
    uint32_t source{};   // its first vertex in the arena and in the skin stream
    uint32_t skeleton{}; // its first matrix in the joint matrices
    bool operator==(const Job&) const noexcept = default;
  };

  /// Words of a vertex of the skin stream: four joints, then four weights as
  /// half floats.
  static constexpr uint32_t SkinWords = 6;

  struct Vertex
  {
    float position[3]{};
    float normal[3]{};
    float tangent[3]{};
  };
  /// What the shader computes for a vertex: @p joints are column-major 4x4
  /// matrices, @p skeleton the first of the draw's.
  static Vertex pose(
      const Vertex& bind, const uint32_t joint[4], const float weight[4],
      std::span<const float> joints, uint32_t skeleton) noexcept;

  bool init(RenderState& state);
  void release();
  bool ready() const noexcept { return m_pipeline != nullptr; }

  /// What the dispatch reads and writes.
  struct Buffers
  {
    QRhiBuffer* positions{}; // arena: vec4 per vertex
    QRhiBuffer* normals{};
    QRhiBuffer* tangents{};
    QRhiBuffer* skin{};   // SkinWords words per vertex of the arena
    QRhiBuffer* joints{}; // mat4 each
    QRhiBuffer* outPositions{};
    QRhiBuffer* outNormals{};
    QRhiBuffer* outTangents{};
    QRhiBuffer* outPrevious{};
    // The bytes to bind of the arena's streams, and of the skin stream, when the
    // device cannot bind them whole. 0: all.
    uint32_t arenaBytes{};
    uint32_t skinBytes{};
  };

  /**
   * Queues in @p res what the dispatch reads: @p jobs, sorted by `first` and
   * covering @p total vertices without a gap.
   *
   * @param fresh the previous positions are set to the positions written,
   *        not to what the position buffer held: its content is not the
   *        last pose of these vertices (first dispatch, another table).
   * @return false when there is nothing to write or a buffer cannot be made.
   */
  bool prepare(
      QRhi& rhi, QRhiResourceUpdateBatch& res, const Buffers& buffers,
      std::span<const Job> jobs, uint32_t total, bool fresh);
  /// Inside a compute pass begun with the batch given to prepare().
  void dispatch(QRhiCommandBuffer& cb);

  static constexpr int LocalSize = 64;

private:
  QRhiComputePipeline* m_pipeline{};
  QShader m_shader;
  int m_maxWorkgroupsPerDim{65535};

  QRhiShaderResourceBindings* m_srb{};
  QRhiBuffer* m_params{};
  QRhiBuffer* m_jobs{};
  std::array<quint64, 9> m_bound{};
  bool m_srbDirty{true};
  std::vector<Job> m_uploaded;
  int m_dispatchX{}, m_dispatchY{};
};

}
