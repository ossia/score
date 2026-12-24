#pragma once
#include <score_plugin_gfx_export.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ossia
{
struct material_component;
}

namespace score::gfx
{
class Node;

/// What a hit group asks of the material of the surfaces that run it
/// (HIT_GROUPS "MATERIAL"): bits of sceneMaterialFeatures().
struct SceneHitGroupRule
{
  uint64_t with{0};    //!< all of these
  uint64_t without{0}; //!< none of these
  bool present{false}; //!< the group has a rule
  bool known{true};    //!< false: it names a feature there is not; never holds
};

/**
 * @brief What a node asks of the Scene Preprocessor upstream of it in order to
 * trace rays against the scene.
 *
 * The preprocessor builds nothing for ray tracing unless a node downstream of
 * its geometry output carries one of these (Node::sceneTlasRequest): the
 * acceleration structures, the per-draw table of the vertex streams
 * (`scene_rt_draws`) and the native commands that build them all exist only
 * for requesters.
 *
 * Which shader a hit runs is part of the top-level structure: each instance
 * holds an offset into the consumer's shader binding table, which is the
 * index of one of that consumer's hit groups times its number of ray types.
 * Two consumers with different hit groups therefore need two structures (over
 * the same bottom levels). The profile is what tells them apart.
 *
 * No Vulkan type here: this header is seen by every node on every backend.
 */
struct SceneTlasRequest
{
  //! The stride between the records of two hit groups (RAY_TYPES of the
  //! shader); 1 for ray queries.
  int ray_type_count{1};
  //! The consumer's hit groups, in the order of its shader binding table
  //! (HIT_GROUPS of the shader); empty for ray queries.
  std::vector<std::string> hit_group_names;
  //! Their material rules, same order; empty when no group has one.
  std::vector<SceneHitGroupRule> hit_group_rules;
  //! The pipeline stages that read the structure (VkPipelineStageFlags),
  //! for the barrier after its build.
  uint32_t reader_stages{0x00200000u /* RAY_TRACING_SHADER_BIT_KHR */};
  //! false: only the per-draw table of the vertex streams is wanted, not an
  //! acceleration structure.
  bool acceleration_structure{true};
  //! The tables of the scene's emissive geometry are wanted too
  //! (SceneEmitters.hpp).
  bool emitters{false};
};

/**
 * @brief The profile of a request: equal for requests whose instances would
 * hold the same shader binding table offsets.
 *
 * 0 for a request that works with any structure: no hit group (ray queries),
 * or a single one (every instance has offset 0 whatever the material).
 * Never 0 otherwise.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t sceneTlasProfile(const SceneTlasRequest& request) noexcept;

/// How many nodes alive in the process carry a request. While it is 0 no
/// preprocessor looks for one: the cost of the feature for a graph that does
/// not use it is reading this number once per frame.
SCORE_PLUGIN_GFX_TEST_EXPORT
int sceneTlasRequesterCount() noexcept;
/// Changes whenever a node's request is set, replaced or removed: with
/// Edge::generation, what tells a preprocessor that the requests it found
/// may no longer be the ones downstream of it.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t sceneTlasRequestGeneration() noexcept;
/// Called by Node when a request is set, replaced (0) or removed.
SCORE_PLUGIN_GFX_TEST_EXPORT
void sceneTlasRequesterCountChanged(int delta) noexcept;

/**
 * @brief The requests found downstream of a geometry producer.
 */
struct SceneTlasDemand
{
  //! One request per distinct profile, in the order the profiles were first
  //! met; `profiles[i]` is the profile of `requests[i]`. Requests that only
  //! want the per-draw table are not listed.
  std::vector<SceneTlasRequest> requests;
  std::vector<uint64_t> profiles;
  //! Union of the reader stages of every request.
  uint32_t reader_stages{};
  //! How many nodes asked, whatever they asked for.
  int requesters{};
  //! One of them asked for the tables of the emissive geometry.
  bool emitters{};
  //! Changes when the list of profiles does (0: nothing asked).
  uint64_t hash{};

  bool any() const noexcept { return requesters > 0; }
  bool accelerationStructures() const noexcept { return !requests.empty(); }
};

/**
 * @brief Walks the graph downstream of @p producer's geometry outputs and
 * collects the requests of the nodes it reaches.
 *
 * Followed: the edges that end in a Geometry input, and from the node of
 * that input its own Geometry outputs (filters, compute shaders that pass the
 * geometry on). A node reached through a texture edge does not get the
 * producer's geometry and is not a requester.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
SceneTlasDemand collectSceneTlasRequests(const Node& producer);

/**
 * @brief The features of a material a hit group rule can name.
 *
 * The low 32 bits are MaterialGPU::feature_mask (namespace material_feature,
 * under the names of its constants), with `thin_walled` set from the
 * material's property (its value: `false` or 0 is not thin-walled). Above
 * them, what the mask has no bit for: `metallic` (a metallic factor above 0,
 * or a metallic-roughness texture) and `emissive` (an emissive factor and
 * strength above 0: an emissive texture modulates the factor, and emits
 * nothing under a factor of 0; `has_emissive_texture` names the texture).
 * `emissive` is the test SceneRtMask::Emissive and the emitter tables go by.
 */
namespace scene_material_feature
{
inline constexpr uint64_t metallic = 1ull << 32;
inline constexpr uint64_t emissive = 1ull << 33;
}
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t sceneMaterialFeatures(const ossia::material_component& material) noexcept;
/// The bit of a feature name; 0 when there is no such feature.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t sceneMaterialFeatureBit(std::string_view name) noexcept;
/// The rule of a HIT_GROUPS "MATERIAL" entry.
SCORE_PLUGIN_GFX_TEST_EXPORT
SceneHitGroupRule sceneHitGroupRule(
    std::span<const std::string> with, std::span<const std::string> without) noexcept;

/**
 * @brief The hit group of @p groups a draw with @p material runs.
 *
 * The first of these that names a group:
 *  1. `material.properties["hit_group_id"]`, an integer index;
 *  2. `material.properties["hit_group"]`, a group name;
 *  3. `material.tag`, when it is a group name;
 *  4. the first group, in the order of @p groups, whose rule in @p rules
 *     holds for the material's features (sceneMaterialFeatures): a shader
 *     can so have a hit group per class of material, compiled with what that
 *     class needs, without the scene saying anything;
 *  5. the group called `alpha_mask` for a material whose alpha mode is mask,
 *     `alpha_blend` for blend;
 *  6. group 0.
 * A null material is group 0.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
int resolveSceneHitGroup(
    const ossia::material_component* material, std::span<const std::string> groups,
    std::span<const SceneHitGroupRule> rules = {}) noexcept;

/// The bits of an instance's 8-bit mask, tested against the mask a ray is
/// traced with. Emitted to shaders as ISF_RT_MASK_<NAME>.
namespace SceneRtMask
{
inline constexpr uint8_t Visible = 0x01;          //!< every instance
inline constexpr uint8_t ShadowCaster = 0x02;     //!< material.shadow_caster
inline constexpr uint8_t ReflectionCaster = 0x04; //!< material.reflection_caster
inline constexpr uint8_t AlphaBlend = 0x08;       //!< alpha mode blend
inline constexpr uint8_t Emissive = 0x10;         //!< emits light
inline constexpr uint8_t Deforming = 0x20;        //!< vertices move (GPU-sourced, skinned)
inline constexpr uint8_t User0 = 0x40;            //!< material.properties["rt_mask"]
inline constexpr uint8_t User1 = 0x80;
}

/// The mask of a draw with @p material (null: an opaque caster of
/// everything).
SCORE_PLUGIN_GFX_TEST_EXPORT
uint8_t sceneInstanceMask(
    const ossia::material_component* material, bool deforming) noexcept;

/// VkGeometryInstanceFlagBitsKHR values, without the Vulkan header.
namespace SceneRtInstanceFlag
{
inline constexpr uint32_t FacingCullDisable = 0x1;
inline constexpr uint32_t FlipFacing = 0x2;
inline constexpr uint32_t ForceOpaque = 0x4;
inline constexpr uint32_t ForceNoOpaque = 0x8;
}

/**
 * The instance flags of a draw with @p material.
 *
 * Facing: none. The preprocessor publishes its geometry with counter-clockwise
 * front faces, in a right-handed space, and that is what a ray sees as front
 * facing (gl_HitKindEXT, the ray's cull flags) without a flag.
 * Culling by facing is disabled for a double-sided material. A material whose
 * alpha mode is mask or blend runs the any-hit stage of its hit group: every
 * bottom level is built opaque, and such an instance overrides that.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
uint32_t sceneInstanceFlags(const ossia::material_component* material) noexcept;

/**
 * @brief What the scene's bottom levels may take: memory, and work per frame.
 *
 * Process-wide; read every frame by the cache of the bottom levels
 * (RtBlasCache). Without ray tracing support nothing reads it.
 */
struct RtSceneBudget
{
  //! Storage of the bottom levels of all the outputs of the process
  //! together. A mesh that does not fit is not built: its draws are not in
  //! the structure (RtPublishedTlas::overBudget). 0: what the device of the
  //! output allows (rtSceneMemoryLimit).
  uint64_t memoryBytes{0};
  //! Triangles of new bottom levels built in one frame; what is left is
  //! built in the next ones (RtPublishedTlas::pending). At least one mesh is
  //! built per frame whatever its size.
  uint64_t buildTrianglesPerFrame{4'000'000};
  //! A bottom level that is built once is compacted afterwards when it
  //! takes at least this much: under it the saving is not worth a second
  //! structure and a rebuilt top level.
  uint64_t compactionMinBytes{uint64_t(256) << 10};
  //! How many compactions are in flight at once (asked in one frame, copied
  //! a frame or two later).
  uint32_t compactionBatch{64};
};
SCORE_PLUGIN_GFX_TEST_EXPORT RtSceneBudget rtSceneBudget() noexcept;
SCORE_PLUGIN_GFX_TEST_EXPORT void setRtSceneBudget(const RtSceneBudget& budget) noexcept;

/// What the bottom levels may always take, whatever the device.
inline constexpr uint64_t kRtSceneMemoryMin = uint64_t(1) << 30;
/// What they may take at most where graphics use the memory of the computer.
inline constexpr uint64_t kRtSceneMemoryMaxShared = uint64_t(2) << 30;

/**
 * The bytes the bottom levels may take on a device: a quarter of its largest
 * device-local heap, kRtSceneMemoryMin at least.
 *
 * @param deviceLocalHeap the size of that heap.
 * @param sharedMemory the heap is the computer's normal memory (an integrated
 *        or a CPU device), which everything else runs in too:
 *        kRtSceneMemoryMaxShared at most.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t rtSceneMemoryLimit(uint64_t deviceLocalHeap, bool sharedMemory) noexcept;

/// What the driver says of a heap (VK_EXT_memory_budget): how much of it the
/// process can have, and how much it has. budget 0: it does not say.
struct RtHeapUse
{
  uint64_t budget{0};
  uint64_t usage{0};
};

/**
 * The bytes a new bottom level may take, when the bottom levels of the
 * process take @p used of @p limit.
 *
 * Past kRtSceneMemoryMin, a tenth of what the process can have of the heap
 * stays free as well: for the pictures, meshes and textures still to come.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t rtSceneMemoryRoom(uint64_t limit, uint64_t used, const RtHeapUse& heap) noexcept;

/**
 * @brief What one output's bottom levels take of the total of the process.
 *
 * Each cache of bottom levels has one. What it still has when it is destroyed
 * goes back to the total. The total is atomic; a share is used by one thread.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtSceneMemoryShare
{
public:
  RtSceneMemoryShare() = default;
  ~RtSceneMemoryShare();
  RtSceneMemoryShare(const RtSceneMemoryShare&) = delete;
  RtSceneMemoryShare& operator=(const RtSceneMemoryShare&) = delete;

  void add(uint64_t bytes) noexcept;
  void remove(uint64_t bytes) noexcept;
  uint64_t bytes() const noexcept { return m_bytes; }

  /// The shares of all the outputs.
  static uint64_t total() noexcept;

  /// Another share gave bytes back since the last call of seen().
  bool othersMadeRoom() const noexcept;
  void seen() noexcept;

private:
  uint64_t m_bytes{0};
  uint64_t m_seen{0};
};

/**
 * One row of `scene_rt_draws`, the table a shader reads to find the vertices
 * of what it hit: indexed by draw command, which is the custom index of the
 * draw's instances (gl_InstanceCustomIndexEXT). Twelve uint, std430.
 */
struct SceneRtDrawGPU
{
  uint32_t first_index{};  //!< first index of the mesh in `scene_indices`
  uint32_t base_vertex{};  //!< added to each index: first vertex in `scene_vtx_*`
  uint32_t index_count{};
  uint32_t vertex_count{};
  uint32_t material_index{}; //!< slot in `scene_materials`
  uint32_t flags{};          //!< SceneRtDrawFlag
  uint32_t deformed_vertex{0xFFFFFFFFu};      //!< reserved: deformed streams
  uint32_t deformed_vertex_prev{0xFFFFFFFFu}; //!< reserved
  uint32_t inst_slot_base{}; //!< first slot of the draw in the per-instance arrays
  //! gl_InstanceID of the draw's first instance; 0xFFFFFFFF: the draw has no
  //! instance in the acceleration structure.
  uint32_t tlas_instance_base{0xFFFFFFFFu};
  uint32_t transform_slot{0xFFFFFFFFu}; //!< = per_draws[draw].transform_slot
  //! Row of the draw in `scene_emitters`; 0xFFFFFFFF: not an emitter, or the
  //! emitter tables are not published.
  uint32_t emitter_index{0xFFFFFFFFu};
};
static_assert(sizeof(SceneRtDrawGPU) == 48);

namespace SceneRtDrawFlag
{
inline constexpr uint32_t Deformed = 1u << 0; //!< reserved
inline constexpr uint32_t InstanceGroup = 1u << 1;
inline constexpr uint32_t InstanceMatrix = 1u << 2;
inline constexpr uint32_t InstanceColor = 1u << 3;
inline constexpr uint32_t InstanceCustom = 1u << 4;
inline constexpr uint32_t DoubleSided = 1u << 5;
inline constexpr uint32_t AlphaMask = 1u << 6;
inline constexpr uint32_t AlphaBlend = 1u << 7;
//! A skinned mesh, traced as its bind pose.
inline constexpr uint32_t SkinnedBindPose = 1u << 8;
//! An instance group whose slots in the per-instance array are the wide ones
//! (96 bytes: linear columns, translation, colour, custom), not the compact
//! ones (32 bytes: translation, colour). One layout serves a whole scene.
inline constexpr uint32_t InstanceWideSlot = 1u << 9;
}

/// The material bits of SceneRtDrawGPU::flags.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint32_t sceneRtDrawMaterialFlags(const ossia::material_component* material) noexcept;

/// The luminance of what a material emits (its emissive factor times its
/// emissive strength); 0 for a material that does not emit, and for none.
/// A draw is an emitter when this is positive. Emissive textures are not
/// looked at.
SCORE_PLUGIN_GFX_TEST_EXPORT
float sceneEmittedLuminance(const ossia::material_component* material) noexcept;
}
