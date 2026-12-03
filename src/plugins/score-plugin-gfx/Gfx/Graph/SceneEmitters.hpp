#pragma once
#include <score_plugin_gfx_export.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ossia
{
struct buffer_resource;
}

namespace score::gfx
{
/**
 * Emissive geometry of a scene as tables a shader samples light from: which
 * draws emit, how to pick one in proportion to what it emits, and how to pick
 * a triangle of it in proportion to its area.
 *
 * The Scene Preprocessor publishes them (`scene_emitters`,
 * `scene_emitter_alias`, `scene_emitter_tri_cdf`) for the consumers whose
 * request says so (SceneTlasRequest::emitters), and libisf generates the
 * helpers that read them (`"SCENE_EMITTERS": true`). What a sample is used
 * for is the shader's business: the tables impose no estimator.
 *
 * No Vulkan type here.
 */

/// Start of `scene_emitters`, before the rows. std430, 24 bytes.
struct SceneEmitterHeaderGPU
{
  uint32_t count{};      //!< rows of `scene_emitters` and of `scene_emitter_alias`
  uint32_t cdf_count{};  //!< floats of `scene_emitter_tri_cdf`
  float total_weight{};  //!< sum of the emitters' weights (area x luminance)
  uint32_t reserved[3]{};
};
static_assert(sizeof(SceneEmitterHeaderGPU) == 24);

/// A row of `scene_emitters`: one draw whose material emits. std430, 24 bytes.
///
/// The instances of an instance group (an Instancer) are one row: the same
/// mesh `instance_count` times, each under its own transform, which exists on
/// the GPU only. The row is picked in proportion to what all of them emit
/// together (taking each for the size of the mesh under the group's
/// transform), then one of them, each as likely as another.
struct SceneEmitterGPU
{
  uint32_t draw{};      //!< the draw command: indexes per_draws and scene_rt_draws
  uint32_t tri_count{}; //!< triangles of its mesh
  //! Where the mesh's triangle table starts in `scene_emitter_tri_cdf`:
  //! tri_count floats, element k the share of the mesh's area in triangles
  //! 0..k (the last is 1). 0xFFFFFFFF: no table, every triangle is as likely.
  uint32_t cdf_offset{0xFFFFFFFFu};
  //! The probability with which the alias table picks this emitter; for an
  //! instance group, that divided by `instance_count`: the probability of
  //! one instance of it.
  float probability{};
  //! Instances of an instance group; 0 for any other draw.
  uint32_t instance_count{};
  uint32_t reserved{};
};
static_assert(sizeof(SceneEmitterGPU) == 24);

/// A row of `scene_emitter_alias`. std430, 8 bytes.
struct SceneEmitterAliasGPU
{
  float q{1.f};      //!< keep row i with this probability, else take `alias`
  uint32_t alias{};
};
static_assert(sizeof(SceneEmitterAliasGPU) == 8);

/**
 * @brief Alias table (Vose) of @p weights: picking a row i uniformly, then i
 * with probability q[i] and alias[i] otherwise, picks row k with probability
 * weights[k] / sum.
 *
 * Negative and non-finite weights count as 0. When every weight is 0 the
 * rows are equally likely.
 * @param probabilities what each row ends up being picked with.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
void buildAliasTable(
    std::span<const float> weights, std::vector<SceneEmitterAliasGPU>& table,
    std::vector<float>& probabilities);

/**
 * @brief The share of a mesh's area in its triangles 0..k, for each k.
 *
 * @param positions three floats per vertex, @p positionStride bytes apart.
 * @param indices three per triangle; an index past @p vertexCount makes its
 *        triangle count for nothing.
 * @param cdf one float per triangle, non-decreasing, the last one 1; all of
 *        them (k + 1) / n when the mesh has no area.
 * @return the area of the mesh, in its own space.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
float buildTriangleAreaCdf(
    const void* positions, std::size_t positionStride, std::size_t vertexCount,
    std::span<const uint32_t> indices, std::vector<float>& cdf);

/**
 * @brief Half the cross product of two edges of each triangle: a vector as
 * long as the triangle's area, along its normal.
 *
 * What the area of the triangle becomes under a transform follows from it
 * (buildWorldAreaCdf), without the vertices.
 *
 * @param vectors three floats per triangle; zero for a triangle with an index
 *        past @p vertexCount.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
void buildTriangleAreaVectors(
    const void* positions, std::size_t positionStride, std::size_t vertexCount,
    std::span<const uint32_t> indices, std::vector<float>& vectors);

/**
 * @brief buildTriangleAreaCdf for the mesh as the column-major 4x4 matrix
 * @p model places it: the shares of its triangles in its area in world space.
 *
 * A box scaled into a slab has nearly all of its area in two faces; its
 * triangles drawn by their shares in the mesh's own space would be the four
 * thin sides two times in three.
 *
 * @param vectors buildTriangleAreaVectors' output.
 * @return the area of the mesh in world space.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
float buildWorldAreaCdf(
    std::span<const float> vectors, const float model[16], std::vector<float>& cdf);

/// Whether the linear part of @p model scales every direction alike (within
/// 1 %): the shares of a mesh's triangles in its area are then those of its
/// own space.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool scalesUniformly(const float model[16]) noexcept;

/// By how much the linear part of the column-major 4x4 matrix @p model
/// multiplies areas, on average over orientations: |det|^(2/3).
SCORE_PLUGIN_GFX_EXPORT
float areaScaleOf(const float model[16]) noexcept;

/// What the linear part of @p model does to areas, whatever way it turns the
/// mesh: the six distinct entries of its Gram matrix (L^T L). Two transforms
/// that differ by a rotation or a translation have the same one, and give
/// every triangle the same area.
SCORE_PLUGIN_GFX_TEST_EXPORT
void areaShapeOf(const float model[16], float shape[6]) noexcept;

/// Whether two areaShapeOf() results are the same up to the rounding a
/// rotation leaves (1e-5 of the largest entry).
SCORE_PLUGIN_GFX_TEST_EXPORT
bool sameAreaShape(const float a[6], const float b[6]) noexcept;

/// What picking a triangle of a mesh takes, made once from its vertices
/// (buildTriangleAreaCdf, buildTriangleAreaVectors).
struct SceneEmitterMesh
{
  uint32_t vertex_count{}, index_count{};
  float area{};            //!< in the mesh's own space
  std::vector<float> cdf;  //!< empty: every triangle is as likely
  //! buildTriangleAreaVectors' output; empty when the vertices are not known.
  std::vector<float> area_vectors;
  bool seen{};             //!< by the rebuild in progress
};

/// One draw that emits, as SceneEmitterTables takes it.
struct SceneEmitterInput
{
  uint32_t draw{};           //!< the draw command
  uint32_t tri_count{};      //!< triangles of its mesh
  uint32_t instance_count{}; //!< of an instance group; 0 for any other draw
  uint64_t mesh_id{};        //!< draws of one mesh without tables of their own share its table
  const SceneEmitterMesh* mesh{}; //!< null: unit area, no triangle table
  const float* model{};      //!< column-major 4x4, 16 floats
  float luminance{};         //!< what its material emits; 0 keeps the row, never picked
  //! For an instance group: its instance count times what its instances'
  //! transforms have in common. 1 for any other draw.
  float group_scale{1.f};
  //! Rays can meet it. A draw that is in no acceleration structure keeps its
  //! row with no weight: light that no ray can hit is not sampled.
  bool traceable{true};
};

/**
 * @brief The three emitter tables, kept between frames.
 *
 * rebuild() makes them for a list of emitting draws. refresh() brings them up
 * to date for the same draws under other transforms, materials or
 * traceability, and does only what the change asks for:
 *  - nothing for a draw whose linear part, luminance, group scale and
 *    traceability are what they were (a draw that only moved);
 *  - the row weights and the alias table (in the number of emitters) when a
 *    weight changed;
 *  - the triangles of one draw (in its triangle count) when that draw's
 *    transform starts, stops or changes scaling its directions unevenly.
 *
 * The sizes and offsets of the tables only change in rebuild().
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT SceneEmitterTables
{
public:
  struct Range
  {
    uint32_t first{}, count{};
  };

  //! `scene_emitters`: element 0 is the header (it has the size of a row).
  std::vector<SceneEmitterGPU> emitters;
  //! `scene_emitter_alias`, at least one row.
  std::vector<SceneEmitterAliasGPU> alias;
  //! `scene_emitter_tri_cdf`, at least one float.
  std::vector<float> cdf;

  void rebuild(std::span<const SceneEmitterInput> inputs);

  /// @param inputs the draws of the last rebuild(), in the same order.
  /// @param cdfChanged the ranges of `cdf` that were rewritten, appended.
  /// @return whether `emitters` and `alias` changed. Nothing is done, and
  ///         false returned, when @p inputs are not those draws.
  bool refresh(std::span<const SceneEmitterInput> inputs, std::vector<Range>& cdfChanged);

  void clear();

  /// Number of draws the tables were last rebuilt for.
  std::size_t size() const noexcept { return m_rows.size(); }
  /// Triangles whose area was computed by rebuild() and refresh() so far.
  uint64_t trianglesWalked() const noexcept { return m_trianglesWalked; }
  /// Times the alias table was made.
  uint64_t aliasBuilds() const noexcept { return m_aliasBuilds; }

private:
  struct Row
  {
    uint32_t draw{}, tri_count{};
    float linear[9]{};
    float shape[6]{};
    float luminance{};
    float group_scale{1.f};
    float world_area{};
    bool traceable{true};
    bool own_table{};  // a block of `cdf` only this draw uses
    bool world{};      // the block holds the shares in world space, for `shape`
  };
  float weightOf(const Row& row, const SceneEmitterInput& in) const noexcept;
  void finish();

  std::vector<Row> m_rows;
  std::vector<float> m_weights;
  std::vector<float> m_probabilities;
  std::vector<float> m_scratchCdf;
  std::vector<double> m_aliasScaled;
  std::vector<uint32_t> m_aliasSmall, m_aliasLarge;
  uint64_t m_trianglesWalked{};
  uint64_t m_aliasBuilds{};
};

/// buildAliasTable with its working memory kept by the caller.
SCORE_PLUGIN_GFX_TEST_EXPORT
void buildAliasTable(
    std::span<const float> weights, std::vector<SceneEmitterAliasGPU>& table,
    std::vector<float>& probabilities, std::vector<double>& scaled,
    std::vector<uint32_t>& under, std::vector<uint32_t>& over);
}
