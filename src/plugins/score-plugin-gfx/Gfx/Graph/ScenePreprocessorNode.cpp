#include "Gfx/Graph/GpuResourceRegistry.hpp"
#include <Gfx/Graph/MipGeneration.hpp>

#include <Gfx/AssetTable.hpp>
#include <Gfx/Graph/CameraMath.hpp>
#include <Gfx/Graph/CustomMesh.hpp>
#include <Gfx/Graph/GPUIndexWiden.hpp>
#include <Gfx/Graph/GPUStridedCopy.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/RhiComputeBarrier.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>
#include <Gfx/Graph/TextureLoader.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QByteArray>
#include <QImage>
#include <QFloat16>
#include <QQuaternion>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <numeric>

namespace score::gfx
{

namespace
{
std::atomic<uint64_t> g_mdiRebuilds{0};
std::atomic<uint64_t> g_transformUpdates{0};
std::atomic<uint64_t> g_vertexBytesRead{0};
std::atomic<uint64_t> g_onceCopies{0};

// std430 layout matching the `per_draws` AUXILIARY block in the preset
// rasterizer shaders. tag_hash is rapidhash(material.tag) truncated to 32 bits.
// transform_slot indexes world_transforms / world_transforms_prev;
// skeleton_offset indexes joint_matrices. 0xFFFFFFFF means "none" for both.
struct PerDrawGPU
{
  float model[16]{};
  float normal[16]{};   // mat3 padded as mat4 to keep std430 alignment trivial
  uint32_t material_index{};
  uint32_t tag_hash{};
  uint32_t transform_slot{0xFFFFFFFFu};
  uint32_t skeleton_offset{0xFFFFFFFFu};
};
static_assert(sizeof(PerDrawGPU) == 144, "PerDrawGPU layout must match shader");

// The matrices of a draw placed at `world`. The last column of `normal` is
// left as it is: an instance group's cmd keeps flags there.
inline void packDrawMatrices(PerDrawGPU& pd, const QMatrix4x4& world) noexcept
{
  const float flags[3]{pd.normal[12], pd.normal[13], pd.normal[14]};
  writeMat4(pd.model, world);
  QMatrix4x4 nm = world.inverted().transposed();
  nm.setColumn(3, QVector4D(0, 0, 0, 1));
  nm.setRow(3, QVector4D(0, 0, 0, 1));
  writeMat4(pd.normal, nm);
  std::copy_n(flags, 3, pd.normal + 12);
}

// Local-space AABB per draw, emitted as the `per_draw_bounds` SSBO alongside
// `per_draws` and indexed the same way. A mesh without bounds gets an infinite
// AABB so culling shaders leave the draw alone.
struct PerDrawBoundsGPU
{
  float aabb_min[4]{};  // xyz = local-space min, w = unused (padding)
  float aabb_max[4]{};  // xyz = local-space max, w = unused (padding)
};
static_assert(sizeof(PerDrawBoundsGPU) == 32,
              "PerDrawBoundsGPU layout must match shader (2 × vec4)");

// RawLightData of a loader light, in the encoding the Light process writes:
// local -Z is the light's direction, area lights collapse to point and dome
// to directional. Shadows follow the light's own flag, as Cast shadow does.
inline RawLightData
rawLightData(const ossia::light_component& lc, uint32_t transform_slot) noexcept
{
  RawLightData raw{};
  raw.color[0] = lc.color[0];
  raw.color[1] = lc.color[1];
  raw.color[2] = lc.color[2];
  raw.color[3] = lc.intensity;
  switch(lc.type)
  {
    case ossia::light_type::directional:
    case ossia::light_type::dome:
      raw.local_direction[3] = 0.f;
      break;
    case ossia::light_type::spot:
      raw.local_direction[3] = 2.f;
      break;
    default:
      raw.local_direction[3] = 1.f;
      break;
  }
  raw.range_cone[0] = lc.range;
  raw.range_cone[1] = std::cos(lc.inner_cone_angle);
  raw.range_cone[2] = std::cos(lc.outer_cone_angle);
  raw.range_cone[3] = lc.shadow.bias;
  raw.shadow_enabled = lc.shadow.enabled ? 1u : 0u;
  raw.decay_mode = uint32_t(lc.decay);
  raw.transform_slot = transform_slot;
  raw.normal_bias = lc.shadow.normal_bias;
  return raw;
}

// Pack an ossia::aabb into PerDrawBoundsGPU. Empty (inverted) input means
// the source mesh didn't compute bounds — emit a ±FLT_MAX "infinite" box
// so culling shaders never cull the draw. This keeps sources that can't
// easily supply bounds (GPU-resident procedural meshes like PBRMesh)
// rendering correctly through a cull pass.
inline PerDrawBoundsGPU packBounds(const ossia::aabb& b) noexcept
{
  PerDrawBoundsGPU g{};
  if(b.empty())
  {
    constexpr float kPos = std::numeric_limits<float>::max();
    constexpr float kNeg = -std::numeric_limits<float>::max();
    g.aabb_min[0] = kNeg; g.aabb_min[1] = kNeg; g.aabb_min[2] = kNeg;
    g.aabb_max[0] = kPos; g.aabb_max[1] = kPos; g.aabb_max[2] = kPos;
  }
  else
  {
    g.aabb_min[0] = b.min[0]; g.aabb_min[1] = b.min[1]; g.aabb_min[2] = b.min[2];
    g.aabb_max[0] = b.max[0]; g.aabb_max[1] = b.max[1]; g.aabb_max[2] = b.max[2];
  }
  return g;
}

// MaterialGPU = 4 × vec4 in the shader (baseColor, MR-occlusion-unlit,
// emissive_strength, textureRefs). Layout drift here silently corrupts
// every textured draw — keep the size check.
static_assert(sizeof(MaterialGPU) == 80, "MaterialGPU layout must match shader");

// Per-material per-channel UV transforms (KHR_texture_transform): 5 channels
// x (offset.xy + scale.xy) + rotations packed in 2 vec4 = 7 vec4 = 112 B.
// Channels match MaterialChannel: 0=BC, 1=MR, 2=Normal, 3=Em, 4=Occlusion.
// rotations1.y carries the normal map's normalTexture.scale.
struct MaterialUVTransformGPU
{
  float bc_offset_scale[4]{0.f, 0.f, 1.f, 1.f};      // ox, oy, sx, sy
  float mr_offset_scale[4]{0.f, 0.f, 1.f, 1.f};
  float normal_offset_scale[4]{0.f, 0.f, 1.f, 1.f};
  float em_offset_scale[4]{0.f, 0.f, 1.f, 1.f};
  float occ_offset_scale[4]{0.f, 0.f, 1.f, 1.f};
  float rotations0[4]{0.f, 0.f, 0.f, 0.f};           // bc, mr, nrm, em (radians)
  float rotations1[4]{0.f, 1.f, 0.f, 0.f};           // occ, normal scale, _pad×2
};
static_assert(sizeof(MaterialUVTransformGPU) == 112,
              "MaterialUVTransformGPU layout must match shader (7 × vec4)");

// Per-material texture wrap modes, one uvec4 per material arena slot, parallel
// to scene_material_uv_xforms. Four bits per texture ref: wrap_s in the low
// two, wrap_t in the high two, 0 = repeat, 1 = clamp to edge, 2 = mirror.
//   x : main refs, base colour, metal-rough, normal, emissive, occlusion
//   y : MaterialExtensionsGPU::textureRefs[0..7]
//   z : MaterialExtensionsGPU::textureRefs[8..15]
//   w : 0, or the row of this same table where the placements of the material's
//       extension textures start, for a material that has any
//       (KHR_texture_transform, TEXCOORD_1). Two rows per slot, floats as bits:
//       offset.xy scale.xy, then rotation, texcoord set (an integer), 0, 0.
//       These rows come after the materials' own.
// Every pool array is sampled through one repeat sampler, so a shader that
// wants a texture's own wrap mode applies it to the UV from this table.
struct MaterialWrapGPU
{
  uint32_t words[4]{0u, 0u, 0u, 0u};
};
static_assert(sizeof(MaterialWrapGPU) == 16, "MaterialWrapGPU is one uvec4");

inline uint32_t wrapBits(const ossia::texture_ref& tr) noexcept
{
  return (uint32_t(tr.sampler.wrap_s) & 3u)
         | ((uint32_t(tr.sampler.wrap_t) & 3u) << 2);
}

// Material texture channels. Each channel has its own QRhiTextureArray with
// the appropriate pixel format (sRGB vs linear) and dedup map. Index into
// MaterialGPU::textureRefs[].
enum MaterialChannel : int
{
  ChannelBaseColor = 0,
  ChannelMetalRough = 1,
  ChannelNormal = 2,
  ChannelEmissive = 3,
  ChannelOcclusion = 4,  // Separate glTF occlusionTexture (when distinct from MR).
  ChannelCount = 5
};

// Whole texture_ref for a given channel, or nullptr for out-of-range.
// Used by both the static path (reads .source) and the dynamic path
// (reads .texture.native_handle).
inline const ossia::texture_ref*
channelRef(MaterialChannel ch, const ossia::material_component& m) noexcept
{
  switch(ch)
  {
    case ChannelBaseColor:  return &m.base_color_texture;
    case ChannelMetalRough: return &m.metallic_roughness_texture;
    case ChannelNormal:     return &m.normal_texture;
    case ChannelEmissive:   return &m.emissive_texture;
    case ChannelOcclusion:  return &m.occlusion_texture;
    default:                return nullptr;
  }
}

// Shader-visible name for each channel — matches the INPUT entries consuming
// shaders declare (sampler2DArray baseColorArray; etc). Names follow the
// existing classic_pbr_textured convention (camelCase) so the aux-texture
// auto-resolve path slots in without shader edits.
inline const char* channelName(MaterialChannel ch) noexcept
{
  switch(ch)
  {
    case ChannelBaseColor:  return "baseColorArray";
    case ChannelMetalRough: return "metalRoughArray";
    case ChannelNormal:     return "normalArray";
    case ChannelEmissive:   return "emissiveArray";
    case ChannelOcclusion:  return "occlusionArray";
    default:                return "";
  }
}

// Dynamic-slot aux-texture name base. The full name is
// `<base><slot_index>` (e.g., "baseColorDyn0"), matching the uniform
// names consumer shaders declare for the dynamic branch.
inline const char* channelDynBaseName(MaterialChannel ch) noexcept
{
  switch(ch)
  {
    case ChannelBaseColor:  return "baseColorDyn";
    case ChannelMetalRough: return "metalRoughDyn";
    case ChannelNormal:     return "normalDyn";
    case ChannelEmissive:   return "emissiveDyn";
    case ChannelOcclusion:  return "occlusionDyn";
    default:                return "";
  }
}

// The dynamic-slot cap is GpuResourceRegistry::kMaxDynamicSlots; that value
// is what resolveDynamicSlot gates on, so no local copy is kept here.

// sRGB channels (base color, emissive) get hardware sRGB→linear on sample.
// Metallic-roughness and normal are data, not color — must stay linear.
// Flags every shared-pool array is allocated with. Kept out of channelFlags()
// -- that is the bucket key, and is shared with multisample texture paths
// where QRhi rejects MipMapped -- but both allocation sites must agree, or a
// bucket seeded by one and reused by the other has no chain while its sampler
// still asks for one, and generateMips runs on a texture that never declared
// UsedWithGenerateMips.
inline QRhiTexture::Flags poolArrayFlags(QRhiTexture::Flags base) noexcept
{
  return base | QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
}

inline QRhiTexture::Flags channelFlags(MaterialChannel ch) noexcept
{
  switch(ch)
  {
    case ChannelBaseColor:
    case ChannelEmissive:
      return QRhiTexture::sRGB;
    default:
      return {};
  }
}

// =============================================================================
// Ext-texture slot routing (KHR_materials_*)
// =============================================================================
//
// Slot numbering must stay in sync with MaterialExtensionsGPU::textureRefs[] in
// SceneGPUState.hpp and the shader-side switch in classic_pbr_openpbr.frag.
// Pool choice follows the format the texture carries: ChannelBaseColor for sRGB
// colour, ChannelMetalRough for linear scalars, ChannelNormal for tangent space.
struct ExtTextureSlot
{
  int slot;                 // 0..15 in MaterialExtensionsGPU::textureRefs
  MaterialChannel channel;  // which existing pool this texture lands in
  // Accessor returns a reference into `m`'s ext struct; the caller does
  // its `valid()` / `source.get()` test on the resulting texture_ref.
  // Returning by reference avoids dangling on temporary structs the
  // accessor would have to construct otherwise.
  const ossia::texture_ref& (*accessor)(const ossia::material_component& m);
};

inline constexpr ExtTextureSlot kExtTextureSlots[] = {
    // KHR_materials_clearcoat — slots 0..2.
    { 0,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.clearcoat.texture; } },
    { 1,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.clearcoat.roughness_texture; } },
    { 2,  ChannelNormal,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.clearcoat.normal_texture; } },

    // KHR_materials_sheen — slots 3..4.
    { 3,  ChannelBaseColor,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.sheen.color_texture; } },
    { 4,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.sheen.roughness_texture; } },

    // KHR_materials_transmission — slot 5.
    { 5,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.transmission.texture; } },

    // KHR_materials_specular — slots 6..7.
    { 6,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.specular.texture; } },
    { 7,  ChannelBaseColor,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.specular.color_texture; } },

    // KHR_materials_iridescence — slots 8..9.
    { 8,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.iridescence.texture; } },
    { 9,  ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.iridescence.thickness_texture; } },

    // KHR_materials_anisotropy — slot 10.
    { 10, ChannelNormal,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.anisotropy.texture; } },

    // KHR_materials_diffuse_transmission — slots 11..12.
    { 11, ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.diffuse_transmission.texture; } },
    { 12, ChannelBaseColor,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.diffuse_transmission.color_texture; } },

    // KHR_materials_volume — slot 15.
    { 15, ChannelMetalRough,
      +[](const ossia::material_component& m) -> const ossia::texture_ref& {
          return m.volume.thickness_texture; } },
};

// Whether an extension texture is placed otherwise than by TEXCOORD_0 as it is.
inline bool isPlaced(const ossia::texture_ref& tr) noexcept
{
  const auto& x = tr.uv_transform;
  return tr.valid()
         && (tr.texcoord_set != 0 || x.offset[0] != 0.f || x.offset[1] != 0.f
             || x.scale[0] != 1.f || x.scale[1] != 1.f || x.rotation != 0.f);
}

inline bool hasPlacedExtTexture(const ossia::material_component& m) noexcept
{
  return std::any_of(
      std::begin(kExtTextureSlots), std::end(kExtTextureSlots),
      [&](const auto& ext) { return isPlaced(ext.accessor(m)); });
}

// Rows of scene_material_wrap that hold the placement of a material's
// extension textures: two per MaterialExtensionsGPU::textureRefs slot.
inline constexpr std::size_t kExtPlacementRows = 2 * 16;

QMatrix4x4 transformToMatrix(const ossia::scene_transform& t)
{
  QMatrix4x4 mat;
  mat.translate(t.translation[0], t.translation[1], t.translation[2]);
  mat.rotate(QQuaternion(t.rotation[3], t.rotation[0], t.rotation[1], t.rotation[2]));
  mat.scale(t.scale[0], t.scale[1], t.scale[2]);
  return mat;
}

// writeMat4 comes from Gfx/Graph/CameraMath.hpp (included above) — same
// signature, column-major memcpy. Keeping a local copy would create an
// ambiguous overload at every call site.

}

struct RenderedScenePreprocessorNode final : NodeRenderer
{
  // Texture arrays are owned by GpuResourceRegistry, not by this node.

  const ScenePreprocessorNode& m_node;

  // Output owned GPU buffers (one set per flatten cycle). Sized to scene needs.
  // scene_light_indices SSBO: compact list of RawLight arena slot
  // indices for the current scene's live lights. Shader iterates
  // 0..scene_counts.light_count and reads
  // scene_lights.entries[scene_light_indices.data[i]].
  QRhiBuffer* m_lightIndicesBuffer{};
  int64_t m_lightIndicesCap{};
  std::vector<uint32_t> m_cachedLightIndices;
  // scene_materials is served by the Material arena directly
  // (registry.buffer(Arena::Material)) — no preprocessor-owned mirror.
  // MaterialExtensions is preprocessor-owned.
  QRhiBuffer* m_materialsExtBuffer{};  // MaterialExtensionsGPU[]
  // KHR_texture_transform: per-material per-channel UV offset/scale/
  // rotation. Parallel to scene_materials, indexed by material_index.
  // Identity for materials without the extension (zero shader cost).
  QRhiBuffer* m_materialUVTransformsBuffer{};
  int64_t m_materialUVTransformsCap{};
  std::vector<MaterialUVTransformGPU> m_cachedMaterialUVTransforms;

  QRhiBuffer* m_materialWrapBuffer{};
  int64_t m_materialWrapCap{};
  std::vector<MaterialWrapGPU> m_cachedMaterialWraps;

  // One QRhiBuffer per forwarded scene_data entry — allocated when the
  // scene_data carries CPU-side `buffer_data`, borrowed from the upstream
  // when it already holds a `gpu_buffer_handle`. Parallel to fs.scene_data.
  struct SceneDataBinding
  {
    QRhiBuffer* buffer{};
    std::string name;
    int64_t byte_offset{};
    int64_t byte_size{};
    bool owned{false};
    bool uniform{false};
  };
  std::vector<SceneDataBinding> m_sceneDataBuffers;

  QRhiBuffer* m_jointMatricesBuffer{};
  int64_t m_jointMatricesCap{};
  std::vector<WorldTransformMat4> m_cachedJointMatrices;

  static constexpr uint32_t kSkinStride = 24;
  QRhiBuffer* m_skinStream{};

  static uint32_t skinStreamCapacity() noexcept
  {
    constexpr int positions = (int)GpuResourceRegistry::MeshStream::Positions;
    return GpuResourceRegistry::kMeshCapBytes[positions]
           / GpuResourceRegistry::kMeshStride[positions] * kSkinStride;
  }

  // std140 counts UBO: shaders read scene_counts.* rather than SSBO .length(),
  // so growth-only capacity does not force them to iterate dead tail slots.
  struct SceneCountsUBO
  {
    uint32_t light_count{};
    uint32_t material_count{};
    uint32_t draw_count{};
    uint32_t _pad0{};
  };
  static_assert(sizeof(SceneCountsUBO) == 16, "scene_counts UBO layout");
  QRhiBuffer* m_sceneCountsBuffer{};
  SceneCountsUBO m_cachedSceneCounts{~0u, ~0u, ~0u, 0u};

  // `shadow_cascades` aux UBO: light_view_proj[8], split distances and
  // cascade_count, authored upstream by ShadowCascadeSetup, diff-uploaded.
  // shadow_cascades.vert reads light_view_proj; its per-invocation
  // cascade_index lives in the separate `shadow_draw_cfg` UBO that the
  // depth-pass pipeline binds locally.
  QRhiBuffer* m_shadowCascadesBuffer{};
  ShadowCascadesUBO m_cachedShadowCascades{};
  bool m_shadowCascadesSeeded{false};

  // Per-camera std140 UBO array, first entry always the active camera. A scene
  // with no cameras publishes one default entry so the binding is never null.
  QRhiBuffer* m_camerasBuffer{};
  int64_t m_camerasCap{};
  std::vector<CameraUBOData> m_cachedCameras;

  // One-frame history for motion-vector reprojection, bound as `camera_prev`.
  // Seeded to the current camera on the first frame. Filled from
  // m_cachedCameras before m_camerasBuffer is overwritten.
  QRhiBuffer* m_camerasPrevBuffer{};

  // packAndUploadCameras must run once per frame, not once per outgoing edge:
  // the camera-prev semantics only hold on the first call. -1 = not yet run.
  int64_t m_lastCameraUploadFrame{-1};

  // The flattened scene, brought up to date when the merged scene changes
  // rather than every frame, under the same pointer + version content test as
  // the mesh rebuild. Each input is walked on its own and only when it
  // changed: a walk is O(nodes), which a large static asset paid in full
  // every time the camera next to it moved.
  IncrementalFlatScene m_flatScene;
  std::shared_ptr<const ossia::scene_state> m_flatSceneState;
  int64_t m_flatSceneVersion{-1};
  // What m_flatScene changed since the last rebuild consumed it.
  IncrementalFlatScene::Change m_flatSceneChange{IncrementalFlatScene::Change::Full};
  // The last full rebuild still stands for the draws, instances, clouds,
  // scene_data, materials and skins: a change of lightweight inputs only
  // (camera, light, environment) then goes through updateLightweight().
  bool m_meshSideValid{false};
  // A mesh the arena had no room for is left out of the draws. The room the
  // previous scene took comes back a few frames after the rebuild that dropped
  // it, when nothing else asks for one: the frame to rebuild again in, or -1.
  // Tried a bounded number of times after a change, so that a scene that does
  // not fit is not rebuilt for ever.
  static constexpr int kMaxMeshRoomRetries = 2;
  int64_t m_meshRoomRetryFrame{-1};
  // globalResourceId() of the index buffer the published geometry names.
  quint64 m_publishedIndexBuffer{};
  int m_meshRoomRetries{0};
  bool m_meshRoomMissing{false};
  std::vector<uint32_t> m_freshLightIndices;

  // Per-preprocessor world-transforms SSBO, one WorldTransformMat4 per
  // producer-authored scene_transform in walk order. Not a shared arena:
  // different filtered views of one scene yield different world matrices.
  QRhiBuffer* m_worldTransformsBuffer{};
  int64_t m_worldTransformsCap{0};

  // Previous-frame snapshot of m_worldTransformsBuffer, bound as
  // `world_transforms_prev`. update() stashes this frame's writes into
  // m_pendingWorldXformWrites; runInitialPasses then copies current -> prev on
  // the command buffer, where current still holds frame N-1, and only
  // afterwards drains the pending writes into the resource-update batch.
  // Static + StorageBuffer because QRhi forbids Dynamic + StorageBuffer.
  QRhiBuffer* m_worldTransformsPrevBuffer{};

  // Per-slot world-transform writes deferred from update() to
  // runInitialPasses so that the prev-snapshot copy captures frame
  // N-1 data before frame N's writes overwrite current. Drained once
  // per frame, gated by m_lastSnapshotFrame.
  std::vector<std::pair<uint32_t, WorldTransformMat4>>
      m_pendingWorldXformWrites;
  // Gates the prev-snapshot and pending-writes drain to once per frame;
  // runInitialPasses fires once per outgoing edge. Discriminated on
  // renderer.frame: a QRhiCommandBuffer pointer cannot serve here, since every
  // backend returns the address of one by-value member. Cleared on teardown.
  int64_t m_lastSnapshotFrame{-1};

  // Gates issuePendingGpuCopies to once per frame. Separate from
  // m_lastSnapshotFrame, which is only set when the world-transforms buffer
  // exists; this token gates the copies unconditionally. Cleared on teardown.
  int64_t m_lastGpuCopiesFrame{-1};

  // Environment params UBO holding the MERGED env: merge_scenes composes the
  // per-producer scene_environment contributions field by field, and consumers
  // binding `env` must see that result, not any one producer's slot. Owned by
  // this preprocessor: consumers bind an aux buffer from offset 0, so a slot in
  // the shared Env arena would hand every preprocessor the same bytes.
  QRhiBuffer* m_envBuffer{};
  // Cache the last uploaded EnvParamsUBO bytes so we can skip re-upload
  // when the merged environment content doesn't change frame-to-frame.
  EnvParamsUBO m_lastEnvUpload{};
  bool m_envSlotSeeded{false};

  // ─── MDI state ───────────────────────────────────────────────────────
  // Vertex/index streams live in the registry's MeshArenaManager. per_draws
  // and indirect_draw_cmds stay preprocessor-owned: they are tied to this
  // preprocessor's filtered view of the scene and are not shareable.
  struct MDIState
  {
    QRhiBuffer* per_draws{};
    QRhiBuffer* indirect_draw_cmds{};
    // Sidecar bounds SSBO parallel to per_draws. Same draw indexing
    // (baseInstance / gl_BaseInstance), read by GPU culling shaders to
    // transform local-space AABBs to world space and test against the
    // camera frustum.
    QRhiBuffer* per_draw_bounds{};
    int64_t perDrawsCap{};
    int64_t indirectCap{};
    int64_t perDrawBoundsCap{};
    uint32_t totalVertices{};
    uint32_t totalIndices{};
    uint32_t drawCount{};
    // How many of them are instance groups: the last ones.
    uint32_t instanceCmdCount{};
    // The alpha-blended draws' cmds in indirect_draw_cmds.
    uint32_t blendCmdFirst{};
    uint32_t blendCmdCount{};
  };
  MDIState m_mdi;

  // ─── Primitive cloud (splat) bucket resources ───────────────────────
  // One entry per primitiveCloudBucketKey: format_id and column layout, or
  // the cloud's address when format_id is empty so each unformatted cloud
  // gets its own bucket. A
  // bucket holds raw_splats (concatenated raw_data), cloud_meta
  // (CloudMetaGPU[]), cloud_id_lookup (uint per primitive -> cloud_meta
  // index) and one IndirectCmd {total_primitives, 1, 0, 0, 0}.
  //
  // Buffers are growBuf-managed so downstream SRBs see pointer-stable
  // handles; a key that disappears is dropBuf'd in releaseStaleClouds().
  // CloudMetaGPU mirrors PerDrawGPU (model[16] + transform_slot) so a splat
  // CSF reads per-cloud TRS exactly as mesh shaders read per_draws[gl_DrawID].
  // bounds_min/max are the per-cloud world AABB, from walking the 8 corners
  // of cloud->bounds through worldTransform, for per-cloud frustum culling.
  struct CloudMetaGPU
  {
    float model[16];                 // 64
    float bounds_min[4];             // 80   xyz + pad
    float bounds_max[4];             // 96   xyz + pad
    uint32_t primitive_offset;       // 100
    uint32_t primitive_count;        // 104
    uint32_t transform_slot;         // 108
    uint32_t format_param_index;     // 112
    uint32_t _pad[4];                // 128 — 16-byte align
  };
  static_assert(sizeof(CloudMetaGPU) == 128, "CloudMetaGPU std430 layout");

  struct PrimitiveCloudBucketBuffers
  {
    QRhiBuffer* raw_splats{};        int64_t rawSplatsCap{};
    QRhiBuffer* cloud_meta{};        int64_t cloudMetaCap{};
    QRhiBuffer* cloud_id_lookup{};   int64_t cloudIdLookupCap{};
    QRhiBuffer* indirect{};          int64_t indirectCap{};
    uint32_t row_stride{};           // cached from cloud->row_stride
    uint64_t last_seen_frame{};      // for stale-bucket eviction
    // Fingerprint of what raw_splats, cloud_id_lookup and the indirect cmd
    // hold: per cloud in bucket order, raw_data identity + content version +
    // primitive_count. 0 forces the upload.
    uint64_t raw_fingerprint{};
    // Fingerprint of the cloud_meta contents (world matrices, transform
    // slots, primitive ranges). A moving cloud only changes this one, so its
    // rows are not re-uploaded.
    uint64_t meta_fingerprint{};
    // Index of the bucket geometry in m_outputSpec.meshes->meshes.
    std::size_t mesh_index{};
  };
  ossia::flat_map<uint64_t, PrimitiveCloudBucketBuffers> m_primitiveCloudBuckets;
  uint64_t m_primitiveCloudFrame{0};

  struct PrimitiveCloudBucket
  {
    ossia::small_vector<const FlatScene::PrimitiveCloudDraw*, 4> draws;
    uint64_t total_primitives{};
    uint32_t row_stride{};
  };

  // ─── Unified-MDI per-instance concat buffers ────────────────────────
  // Two arrays sized to K = (Σ regular_cmd_count + Σ instance_group_count),
  // one slot per (cmd, instance) pair, contiguous within a cmd. Each indirect
  // cmd sets firstInstance to its first slot, so per-instance VERTEX_INPUTs
  // step at the right offset on both the indirect and the CPU-fallback path
  // (every QRhi backend honours firstInstance).
  //
  // m_instAttribs is INTERLEAVED, 32 bytes a slot: a vec4-padded translation
  // at offset 0 (identity for regular meshes) then a vec4 color at offset 16
  // (identity (1,1,1,1) for regular meshes). Both are per-instance vec4s
  // written by the same GPU copy pass, so one binding carries both; on two
  // bindings the geometry would need a ninth, one past what Qt's D3D11
  // command buffer records.
  //
  // m_instDrawIds stays on its own: cmd-index of the owning draw, standing in
  // for gl_DrawID, which the CPU fallback does not provide, and for
  // gl_BaseInstance, which stops equalling drawID once instanceCount > 1. It
  // is a 4-byte uint diff-uploaded from a CPU mirror as one contiguous range,
  // which interleaving would turn into a per-slot scatter.
  // Compact slot: translation, colour. Full slot, used as soon as one
  // instance group carries matrices: the three linear columns, translation,
  // colour, custom. Per-draw flags in per_draws.normal[3] tell the shader
  // which of them a draw's group provides.
  struct InstSlotLayout
  {
    int stride{32};
    int matrix{0};
    int translation{0};
    int color{16};
    int custom{16};
  };
  static constexpr InstSlotLayout kCompactInstSlot{32, 0, 0, 16, 16};
  static constexpr InstSlotLayout kFullInstSlot{96, 0, 48, 64, 80};
  InstSlotLayout m_instSlot{kCompactInstSlot};
  QRhiBuffer* m_instAttribs{};
  QRhiBuffer* m_instDrawIds{};
  int64_t m_instAttribsCap{};
  int64_t m_instDrawIdsCap{};
  uint32_t m_instSlotsUsed{};

  // CPU-resident per-instance streams (instance_component transforms, colors
  // or custom data held as buffer_data, as scene importers produce them),
  // uploaded once into a buffer the instance copies below read like an
  // upstream Instancer's. Keyed by the source resource, which the entry keeps
  // alive so its address cannot be reused while cached; re-uploaded when the
  // resource's data, byte size, content_hash or dirty_index changes, or when
  // a group reads past what the upload covers; swept after each rebuild.
  // One upload per packing: the same resource read as a vec3 translation
  // stream (widened to vec4) and as anything else (bytes as they are) needs
  // both, whether its format changes or two groups read it differently.
  struct CpuInstanceStream
  {
    ossia::buffer_resource_ptr source;
    QRhiBuffer* buffer{};
    const void* data{};
    int64_t size{};
    int64_t dirty{};
    uint64_t hash{};
    int64_t span{};
    bool seen{};
  };
  struct CpuInstanceStreams
  {
    CpuInstanceStream packing[2]; // [0] as is, [1] vec3 widened to vec4
  };
  ossia::hash_map<const ossia::buffer_resource*, CpuInstanceStreams>
      m_cpuInstanceStreams;

  // The GPU buffer holding `src`'s bytes: `src` itself when it is GPU-resident,
  // else its cached upload. `pad_vec3` widens tight vec3 elements to the vec4
  // slots the instance copies read (a CPU `translation` stream is vec3 per
  // instance_component's layout; GPU emitters write vec4). Null when there is
  // nothing usable yet.
  QRhiBuffer* instanceSource(
      RenderList& renderer, QRhiResourceUpdateBatch& res,
      const ossia::buffer_resource_ptr& src, uint32_t& offset, bool pad_vec3,
      bool& fromCpu, int64_t span)
  {
    offset = 0;
    fromCpu = false;
    if(!src)
      return nullptr;
    if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&src->resource))
    {
      offset = (uint32_t)gpu->byte_offset;
      return static_cast<QRhiBuffer*>(gpu->native_handle);
    }
    auto* cpu = ossia::get_if<ossia::buffer_data>(&src->resource);
    if(!cpu || !cpu->data || cpu->byte_size <= 0)
      return nullptr;

    fromCpu = true;
    auto& e = m_cpuInstanceStreams[src.get()].packing[pad_vec3 ? 1 : 0];
    e.seen = true;
    if(e.buffer && e.data == cpu->data.get() && e.size == cpu->byte_size
       && e.dirty == src->dirty_index && e.hash == src->content_hash
       && e.span >= span)
      return e.buffer;

    const auto* bytes = static_cast<const char*>(cpu->data.get());
    std::vector<float> padded;
    int64_t size = cpu->byte_size;
    if(pad_vec3)
    {
      const std::size_t n = std::size_t(cpu->byte_size) / 12;
      padded.assign(n * 4, 0.f);
      const auto* f = reinterpret_cast<const float*>(bytes);
      for(std::size_t i = 0; i < n; ++i)
        std::copy_n(f + i * 3, 3, padded.data() + i * 4);
      bytes = reinterpret_cast<const char*>(padded.data());
      size = int64_t(padded.size() * sizeof(float));
    }
    if(size <= 0)
      return nullptr;
    // The copies read `span` bytes, sized from the group's instance_count: a
    // stream holding fewer elements than that is zero-filled past its end
    // (those instances sit at the origin, black) rather than read from past
    // the upload.
    const int64_t bufferSize = std::max(size, span);
    if(!e.buffer || e.buffer->size() < (quint32)bufferSize)
    {
      if(e.buffer)
        renderer.releaseBuffer(e.buffer);
      auto* rhi = renderer.state.rhi;
      e.buffer = rhi->newBuffer(
          QRhiBuffer::Static,
          QRhiBuffer::UsageFlags(score::gfx::compatibleBufferUsage(
              *rhi, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer)),
          (quint32)bufferSize);
      e.buffer->setName("ScenePreprocessor::inst.cpu_source");
      if(!e.buffer->create())
      {
        delete e.buffer;
        e.buffer = nullptr;
        return nullptr;
      }
    }
    res.uploadStaticBuffer(e.buffer, 0, (quint32)size, bytes);
    if(span > size)
    {
      const std::vector<char> zeros(std::size_t(span - size), 0);
      res.uploadStaticBuffer(
          e.buffer, (quint32)size, (quint32)zeros.size(), zeros.data());
    }
    e.source = src;
    e.data = cpu->data.get();
    e.size = cpu->byte_size;
    e.dirty = src->dirty_index;
    e.hash = src->content_hash;
    e.span = span;
    return e.buffer;
  }

  // CPU mirror of the draw_ids stream so we can diff-upload + cheaply
  // pre-fill identity values for regular cmds. Translations / colors
  // are GPU-resident sources for instance groups (no CPU mirror —
  // copies are GPU→GPU); we pre-fill identity for regular slots
  // straight into the GPU buffer via uploadStaticBuffer.
  std::vector<uint32_t> m_cachedInstDrawIds;

  // Prototype stable-id fallback. Producers going through halp::geometry ->
  // legacy_geometry do not stamp mesh_primitive::stable_id, and without one
  // the slab arena allocates a fresh slab per frame until the OffsetAllocator
  // is exhausted. Mint an id keyed on the prototype's mesh_component pointer,
  // which is stable while the producer re-emits the same shared_ptr; a GC pass
  // at the end of update() evicts entries whose pointer no longer appears.
  ossia::hash_map<const ossia::mesh_component*, uint64_t> m_protoStableIds;

  // GPU->GPU copy ops collected during update()'s accumulator loop and issued
  // in runInitialPasses, the only place with a live command buffer. One op per
  // attribute of one draw whose source buffer is GPU-resident; the CPU
  // accumulator is zero-filled in its place to keep the MDI layout tight.
  enum class MdiAttr : uint8_t
  {
    Positions,
    Normals,
    Texcoords,
    Tangents,
    Colors,
    Texcoords1,
    Indices
  };
  struct PendingGpuCopy
  {
    QRhiBuffer* src{};
    QRhiBuffer* dst{};   // explicit destination — when null, attr names
                         // a mesh-stream slot resolved via mdiBufferFor()
    int src_offset{};
    int dst_offset{};
    int size{};          // bytes if tight-copy, else element_size
    int vertex_count{};
    int src_stride{};    // 0 or element_size → tight; else strided
    int dst_stride{};    // 0 or element_size → tight; else the destination
                         // slot is wider than the element, as it is for the
                         // interleaved per-instance array where translation
                         // and color share a 32-byte slot
    int element_size{};  // BytesPerVertex for this attribute
    MdiAttr attr{};
    bool widen{};        // uint16 indices widened by m_indexWiden, not copied
    bool on_compute{};   // this frame: gathered by m_stridedCopy, not copied
    bool once{};         // src is a static upload of this node (a CPU instance
                         // stream): its bytes only change in a rebuild, which
                         // queues the list again, so one copy is enough
  };
  std::vector<PendingGpuCopy> m_pendingGpuCopies;
  // The `once` copies of the current list ran.
  bool m_onceCopiesIssued{false};

  // Capacity in bytes of m_materialsExtBuffer — growth-only.
  int64_t m_materialsExtCap{};

  // Per-channel material texture arrays are owned by GpuResourceRegistry and
  // shared across every preprocessor in the RenderList: layer assignment is
  // driven by asset identity (texture_source pointer), which is
  // view-independent, so every preprocessor computes the same mapping.
  //
  // Stashed at init() rather than fetched from renderer.registry() per call:
  // this is on the hot rebuild path.
  GpuResourceRegistry* m_registry{};

  // Snapshot of m_registry taken at release(), so a following init() can tell
  // "same registry" (relink, viewport resize: keep the caches) from a new one
  // (first init, OutputNode-replaced QRhi: wipe). Only read from init().
  GpuResourceRegistry* m_lastRegistry{};

  // Material arena slot 0 re-written through this renderer's first update
  // batch: the RenderList's seed rides its initial batch, which a rebuild can
  // drop before it is ever submitted.
  bool m_defaultMaterialUploaded{false};

  // A mesh with uint16 GPU indices was skipped: neither copied
  // (copiesGpuIndices) nor widened in a compute pass; warned once.
  bool m_warnedUint16GpuIndices{false};

  // Compute pass widening the `widen` entries of m_pendingGpuCopies, one
  // prepared op each, in queue order.
  score::gfx::GPUIndexWiden m_indexWiden;
  bool m_indexWidenTried{false};
  bool m_indexWidenReady{false};
  std::vector<score::gfx::GPUIndexWiden::PreparedOp> m_widenOps;

  // Strided entries of m_pendingGpuCopies run as compute gathers in that same
  // pass when the buffers allow it (see GPUStridedCopy::eligible): one
  // dispatch instead of one copy region per vertex. PendingGpuCopy::on_compute
  // marks, for this frame, the ops the pass took, so issuePendingGpuCopies
  // skips them.
  score::gfx::GPUStridedCopy m_stridedCopy;
  bool m_stridedCopyTried{false};
  bool m_stridedCopyReady{false};
  ossia::small_vector<score::gfx::GPUStridedCopy::PreparedOp, 8> m_stridedOps;

  // Texture pool generation this preprocessor last published against. The
  // pool is shared, so another preprocessor growing a bucket replaces arrays
  // this one's consumers still bind.
  uint64_t m_seenPoolGeneration{~0ull};

  using TexChannel = GpuResourceRegistry::TextureChannel;
  static TexChannel toTexChannel(MaterialChannel ch) noexcept
  {
    return static_cast<TexChannel>(ch);
  }
  auto& texChannel(MaterialChannel ch) noexcept
  {
    return m_registry->textureChannel(toTexChannel(ch));
  }
  const auto& texChannel(MaterialChannel ch) const noexcept
  {
    return m_registry->textureChannel(toTexChannel(ch));
  }

  // Uniform layer size — matching across channels keeps the samplers
  // interchangeable in shaders and simplifies sampler state.
  static constexpr int kChannelLayerSize
      = GpuResourceRegistry::kTextureLayerSize;

  // Content fingerprint of the last decoded materials list: the raw
  // material_component pointers. merge_scenes concatenates those elements
  // without deep-copying, so they stay stable across frames even though the
  // enclosing shared_ptr<vector<>> is reallocated on every multi-producer
  // merge. Comparing by element identity keeps the texture cache warm across
  // multi-glTF scenes.
  std::vector<uint64_t> m_cachedMaterialsFingerprint;

  // Value computeDynamicSlotFingerprint() returned at the last full rebuild,
  // i.e. the dynamic-slot table the currently-published m_outputSpec.meshes'
  // auxiliary_textures and the currently-uploaded MaterialGPU::textureRefs
  // were built from. Compared against the fresh value every frame so a live
  // texture-handle reroute republishes on its own account instead of riding
  // on whatever unrelated buffer happened to grow in the same frame.
  uint64_t m_cachedDynamicSlotFingerprint{};

  // The dynamic slots this scene's materials resolved in the current update,
  // one bit per slot index. Only these are published: another slot may hold
  // a texture its producer has freed, which the registry cannot know.
  uint64_t m_claimedDynamicSlots{};

  // Value computeSceneTextureFingerprint() returned at the last full rebuild:
  // the environment and shadow textures the published geometry names.
  uint64_t m_cachedSceneTextureFingerprint{};

  // -- Granular invalidation state ------------------------------------------
  //
  // CPU mirrors of what is currently on the GPU for each small SSBO, plus a
  // fingerprint of the concatenated mesh list. Per frame: if the fingerprint
  // is unchanged, skip the vertex/index upload and keep m_outputSpec.meshes as
  // the same shared_ptr so downstream sees a stable geometry_spec; then diff
  // the mirrors and uploadStaticBuffer only the contiguous changed ranges.
  // Moving a light costs one 64-byte partial upload, moving an object one
  // PerDrawGPU (144 bytes). CPU cost ~sizeof(T) x count, tens of KB typically.
  //
  // m_cachedMeshFingerprint stores DrawCall::stable_id, the address of the
  // source mesh_primitive inside the stable mesh_component shared_ptr -- not
  // DrawCall::mesh, which points at a primitiveToGeometry() wrapper freshly
  // allocated on every flattenScene() call.
  std::vector<uint64_t> m_cachedMeshFingerprint;
  // Fingerprint of the primitive_cloud set. Clouds are not covered by
  // m_cachedMeshFingerprint, so they get their own gate on the fast path.
  // Covers what the published bucket geometries depend on -- raw_data
  // identity and content, primitive count, transform slot -- plus the bucket
  // key so additions and removals are detected. World matrices are not in it:
  // a moving cloud stays on the fast path, which only re-uploads cloud_meta.
  uint64_t m_cachedCloudFingerprint{};
  uint64_t m_cachedCloudTransformFingerprint{};
  // Fingerprint of the scene_data payloads: they are published (uploaded or
  // borrowed) only by rebuildMDI, so a new payload behind the same mesh tree
  // has to leave the fast path (review F-08).
  uint64_t m_cachedSceneDataFingerprint{};
  // Fingerprint of the InjectBuffer / InjectTexture entries rebuildMDI
  // published: their name, handle and size. The published geometry names the
  // handles, which their producer replaces when it reallocates.
  uint64_t m_cachedInjectFingerprint{};
  // The camera count the published `camera` / `camera_prev` extents were
  // computed for: consumers bind that range (U42), so a count change must
  // republish them, which only rebuildMDI does.
  std::size_t m_publishedCameraCount{};
  std::vector<MaterialExtensionsGPU> m_cachedMaterialExt;
  // Mirror of the whole per_draws SSBO: the draws' cmds, then those of the
  // instance groups.
  std::vector<PerDrawGPU> m_cachedPerDraws;
  // The cmd the last rebuild gave each of FlatScene::draws and ::instances,
  // kCmdSkipped for those it did not emit: where updateTransforms() writes
  // the matrices of a draw that moved.
  static constexpr uint32_t kCmdSkipped = 0xFFFFFFFFu;
  std::vector<uint32_t> m_drawCmds;
  std::vector<uint32_t> m_instanceCmds;
  // Mirror of the per_draw_bounds SSBO for diff-upload on the fast-path
  // (transforms/materials change but topology doesn't → tiny range
  // upload instead of full rewrite). Grow-only; same indexing as
  // m_cachedPerDraws.
  std::vector<PerDrawBoundsGPU> m_cachedPerDrawBounds;

  // Arena slots this preprocessor allocated for loader materials, i.e. those
  // entering scene_state.materials with raw_slot.size == 0. It acts as a
  // producer on their behalf: one Material slot each, MaterialGPU bytes
  // written, freed at release. Producer-authored materials keep their own.
  ossia::hash_map<
      const ossia::material_component*, GpuResourceRegistry::Slot>
      m_loaderMaterialSlots;

  // Arena slots this preprocessor allocated for loader lights, i.e. lights
  // without a RawLight slot of their own (glTF, FBX): a RawLight slot holding
  // their RawLightData and a RawTransform slot naming their world matrix in
  // world_transforms. Freed at release, as m_loaderMaterialSlots.
  struct LoaderLightSlots
  {
    GpuResourceRegistry::Slot light;
    GpuResourceRegistry::Slot transform;
  };
  ossia::hash_map<const ossia::light_component*, LoaderLightSlots>
      m_loaderLightSlots;

  // Accumulator sizes from the last full rebuildMDI, used to pre-reserve the
  // temporary vector capacity. Grow-only. Vertex/index stream sizes are the
  // arena OffsetAllocator's business; m_lastDrawCount pre-reserves
  // acc.perDraws and acc.indirectCmds.
  std::size_t m_lastDrawCount{};

  // Diff two CPU mirrors and partial-upload only the contiguous ranges where
  // fresh != cached, growing or shrinking the mirror to match. Returns true if
  // anything was uploaded. A shrunk tail is zero-filled on the GPU so stale
  // content cannot contribute.
  template <typename T>
  static bool diffUpload(
      QRhiResourceUpdateBatch& res, QRhiBuffer* buf, std::vector<T>& cached,
      const std::vector<T>& fresh)
  {
    if(!buf)
      return false;
    bool changed = false;

    const std::size_t common = std::min(cached.size(), fresh.size());
    for(std::size_t i = 0; i < common;)
    {
      // Skip equal runs.
      if(std::memcmp(&cached[i], &fresh[i], sizeof(T)) == 0)
      {
        ++i;
        continue;
      }
      // Coalesce contiguous differing slots into one upload.
      std::size_t start = i;
      while(i < common
            && std::memcmp(&cached[i], &fresh[i], sizeof(T)) != 0)
      {
        cached[i] = fresh[i];
        ++i;
      }
      res.uploadStaticBuffer(
          buf, quint32(start * sizeof(T)),
          quint32((i - start) * sizeof(T)),
          reinterpret_cast<const char*>(&fresh[start]));
      changed = true;
    }

    if(fresh.size() > cached.size())
    {
      const std::size_t start = cached.size();
      cached.insert(cached.end(), fresh.begin() + start, fresh.end());
      res.uploadStaticBuffer(
          buf, quint32(start * sizeof(T)),
          quint32((fresh.size() - start) * sizeof(T)),
          reinterpret_cast<const char*>(&fresh[start]));
      changed = true;
    }
    else if(fresh.size() < cached.size())
    {
      // Zero the stale tail on GPU so shaders iterating the buffer's
      // capacity don't see ghost entries.
      std::vector<T> zeros(cached.size() - fresh.size());
      res.uploadStaticBuffer(
          buf, quint32(fresh.size() * sizeof(T)),
          quint32(zeros.size() * sizeof(T)),
          reinterpret_cast<const char*>(zeros.data()));
      cached.resize(fresh.size());
      changed = true;
    }
    return changed;
  }

  // Last-published geometry_spec; kept alive so downstream shared_ptr equality
  // sees stable identity across frames when the scene is unchanged.
  ossia::geometry_spec m_outputSpec;

  // Cache: identity of the last scene rebuilt from (state + version). Held, so
  // that a new state cannot take the address of the one this compares against.
  std::shared_ptr<const ossia::scene_state> m_cachedSceneState;
  int64_t m_cachedVersion{-1};

  RenderedScenePreprocessorNode(const ScenePreprocessorNode& n)
      : NodeRenderer{n}
      , m_node{n}
  {
  }

  // Graph::incrementalEdgeUpdate creates fresh renderers and calls initState()
  // rather than init(). This preprocessor has no per-edge state, so both entry
  // points run the same setup.
  void initState(RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    init(renderer, res);
  }

  void removeInputEdge(RenderList& renderer, Edge& edge) override
  {
    NodeRenderer::removeInputEdge(renderer, edge);
    // m_pendingGpuCopies holds raw QRhiBuffer* of the upstream renderers, and
    // is re-issued every frame. The upstream side of this edge is about to be
    // released (a live graph edit, outside a frame: its buffers are freed at
    // once), and no new scene arrives to change the mesh fingerprint, so the
    // queue would copy from freed buffers next frame (Instancer → scene
    // preprocessor, examples/3d/instancing-full.score). Drop it and force the
    // next update to rebuild.
    m_pendingGpuCopies.clear();
    m_onceCopiesIssued = false;
    m_lastGpuCopiesFrame = -1;
    m_cachedMeshFingerprint.clear();
    // The walks hold what the departing producer published, and the rebuild
    // has to republish what is stripped below.
    resetFlatScene();

    // The published geometry also carries textures the departing producer
    // owns: dynamic material textures (an upstream node's render target,
    // custom-pbr.score's PBR Mesh) and scene-injected ones are passed through
    // by handle, not copied into the registry's arrays. The rebuild that drops
    // them only reaches the consumers in the next frame's runInitialPasses,
    // after their update() already bound this frame's SRBs: they would draw
    // once with the freed texture. Republish now, keeping only the textures
    // the registry owns; consumers fall back to their empty texture until the
    // rebuild.
    stripBorrowedTexturesAndRepublish(renderer);
  }

  void resetFlatScene()
  {
    m_flatScene.clear();
    m_flatSceneState.reset();
    m_flatSceneVersion = -1;
    m_flatSceneChange = IncrementalFlatScene::Change::Full;
    m_meshSideValid = false;
  }

  void stripBorrowedTexturesAndRepublish(RenderList& renderer)
  {
    if(!m_outputSpec.meshes)
      return;
    ossia::small_vector<void*, 8> owned;
    if(m_registry)
      for(const auto& b : m_registry->texturePool().buckets)
        if(b.array)
          owned.push_back(b.array);

    auto fresh = std::make_shared<ossia::mesh_list>(*m_outputSpec.meshes);
    bool changed = false;
    for(auto& g : fresh->meshes)
    {
      const auto n = g.auxiliary_textures.size();
      g.auxiliary_textures.erase(
          std::remove_if(
              g.auxiliary_textures.begin(), g.auxiliary_textures.end(),
              [&](const ossia::geometry::auxiliary_texture& t) {
                return !ossia::contains(owned, t.native_handle);
              }),
          g.auxiliary_textures.end());
      changed |= g.auxiliary_textures.size() != n;
    }
    if(!changed)
      return;
    fresh->dirty_index = m_outputSpec.meshes->dirty_index + 1;
    m_outputSpec.meshes = std::move(fresh);

    for(auto* out : m_node.output)
      for(auto* e : out->edges)
        if(e)
          publishTo(renderer, *e);
  }

  // Hands m_outputSpec to the renderer of the edge's sink port.
  void publishTo(RenderList& renderer, Edge& edge)
  {
    auto* src = edge.source;
    const int src_port_idx = src && src->node
        ? int(std::find(src->node->output.begin(), src->node->output.end(), src)
              - src->node->output.begin())
        : -1;

    // Only the Geometry output (port 0) pushes a geometry_spec. It is the
    // only output port; the guard keeps that true if more are added.
    if(src_port_idx != 0)
      return;
    if(!m_outputSpec.meshes)
      return;

    auto* sink = edge.sink;
    if(!sink || !sink->node)
      return;

    auto rn_it = sink->node->renderedNodes.find(&renderer);
    if(rn_it == sink->node->renderedNodes.end())
      return;

    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;

    int port_idx = (int)(it - sink->node->input.begin());
    rn_it->second->process(port_idx, m_outputSpec, edge.source);
  }

  void releaseState(RenderList& renderer) override
  {
    release(renderer);
  }

  // Reset every per-RenderList / per-registry cache field. Registry-allocated
  // slots (loader-material, env) are freed when freeRegistryResources is true:
  // pass true from release(), where m_registry is still valid, and false from
  // init(), where the prior registry may already be torn down and can only be
  // forgotten, not freed.
  //
  // QRhiBuffer-backed fields and their paired *Cap counters are not touched
  // here; they go through dropBuf / renderer.releaseBuffer in release().
  void clearAllCaches(bool freeRegistryResources, uint32_t current_frame = 0u)
  {
    if(freeRegistryResources && m_registry)
    {
      m_registry->texturePool().claims.erase(this);
      for(auto& [mat, slot] : m_loaderMaterialSlots)
        if(slot.valid())
          m_registry->free(slot);
      for(auto& [light, slots] : m_loaderLightSlots)
      {
        m_registry->free(slots.light);
        m_registry->free(slots.transform);
      }
      // Release the slabs keyed by the ids minted in resolvePrototypeStableId
      // before dropping m_protoStableIds: mints are globally unique, so the
      // next renderer misses the cache and allocates fresh slabs while these
      // sit orphaned until sweepMeshSlabs ages them out. Routed through the
      // grace queue so an in-flight command buffer stays safe.
      for(auto& [mc, id] : m_protoStableIds)
        if(id != 0)
          m_registry->releaseMeshSlab(id, current_frame);
    }
    m_loaderMaterialSlots.clear();
    m_loaderLightSlots.clear();
    m_envSlotSeeded = false;
    m_seenPoolGeneration = ~0ull;
    m_protoStableIds.clear();
    m_meshRoomRetryFrame = -1;
    m_meshRoomRetries = 0;

    m_cachedSceneState = nullptr;
    m_cachedVersion = -1;
    m_cachedMaterialsFingerprint.clear();
    m_cachedDynamicSlotFingerprint = 0;
    m_claimedDynamicSlots = 0;
    m_cachedSceneTextureFingerprint = 0;
    m_cachedMeshFingerprint.clear();
    m_cachedCloudFingerprint = 0;
    m_cachedCloudTransformFingerprint = 0;
    m_cachedSceneDataFingerprint = 0;
    m_cachedInjectFingerprint = 0;
    m_cachedMaterialExt.clear();
    m_cachedPerDraws.clear();
    m_cachedPerDrawBounds.clear();
    m_drawCmds.clear();
    m_instanceCmds.clear();
    m_cachedShadowCascades = {};
    m_shadowCascadesSeeded = false;
    m_cachedSceneCounts = {~0u, ~0u, ~0u, 0u};
    m_cachedMaterialUVTransforms.clear();
    m_cachedMaterialWraps.clear();
    m_cachedCameras.clear();
    m_lastCameraUploadFrame = -1;
    resetFlatScene();
    m_cachedInstDrawIds.clear();
    m_cachedLightIndices.clear();
    m_lastEnvUpload = {};
    m_outputSpec = {};
    m_lastDrawCount = 0;
  }

  void init(RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    m_initialized = true;

    // Persist-across-rebuild contract: when the OutputNode-owned registry is
    // the same pointer as in the previous init()/release() cycle, every slot
    // index and texture-array channel is still alive, so skip the cache wipe
    // -- re-allocating on a viewport resize or relink would re-upload the
    // decoded textures. The fingerprint / per-draw / cascade caches then match
    // the unchanged scene state on the first frame and short-circuit the
    // rebuild.
    //
    // m_registry is null between release() and init(), so a stray
    // rebuildChannel hits its guarded early-out; m_lastRegistry holds the
    // pre-release pointer. Null means first ever init; different means the
    // OutputNode built a fresh registry and every slot index is stale.
    auto* new_registry = &renderer.registry();
    const bool registry_changed = (m_lastRegistry != new_registry);
    if(registry_changed)
    {
      // Drop every per-registry cache before swapping m_registry: state left
      // by a previous RenderList (incremental edge rebuild with no
      // intervening release) holds slot indices the new registry never
      // allocated. freeRegistryResources=false because the old registry may
      // already be torn down -- forget the bookkeeping, do not free against it.
      clearAllCaches(/*freeRegistryResources=*/false);
    }
    // else: registry survived (resize fast path / relinkGraph reuse).
    // Keep m_loaderMaterialSlots / fingerprints / per-draw
    // caches — they all reference live state in the persistent registry.
    m_registry = new_registry;
    m_lastRegistry = new_registry;
    m_defaultMaterialUploaded = false;

    // Pre-allocate a 1-layer BaseColor array with a white fallback so
    // consumers building samplers in their own init() get a real texture
    // pointer from textureForOutput. update() reallocates with the real layer
    // count once the scene is flattened. Registry state is shared, so only the
    // first preprocessor to reach init() does this.
    auto& rhi = *renderer.state.rhi;
    auto& bc = texChannel(ChannelBaseColor);
    if(!bc.primaryArray())
    {
      // Seeded sRGB, and the flag is stamped on the bucket rather than passed
      // separately: it is part of the bucket key, so a mismatch here would
      // stop the first real base-colour texture from landing in bucket 0 and
      // spend a bucket on a placeholder nothing samples.
      auto& b = bc.ensurePrimary(
          QRhiTexture::RGBA8,
          QSize(kChannelLayerSize, kChannelLayerSize),
          GpuResourceRegistry::textureChannelFlags(toTexChannel(ChannelBaseColor)));
      b.array = rhi.newTextureArray(
          b.format, 1, b.pixelSize, /*sampleCount=*/1, poolArrayFlags(b.flags));
      if(b.array)
      {
        b.array->setName("GpuResourceRegistry::base_color_array (init fallback)");
        if(!b.array->create())
        {
          delete b.array;
          b.array = nullptr;
        }
      }
      if(b.array)
      {
        b.layers = 1;
        ++bc.generation;
        QImage w(1, 1, QImage::Format_RGBA8888);
        w.fill(Qt::white);
        w = w.scaled(
            kChannelLayerSize, kChannelLayerSize,
            Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QRhiTextureSubresourceUploadDescription sub(w);
        QRhiTextureUploadEntry entry(0, 0, sub);
        res.uploadTexture(
            b.array, QRhiTextureUploadDescription({entry}));
        ++bc.layerUploads;
        b.mipsDirty = true;
      }
      else
      {
        // Allocation failed — drop the empty bucket so primaryArray()
        // stays null and callers hit the "no array" fallback path.
        bc.buckets.clear();
      }
    }
  }

  void release(RenderList& renderer) override
  {
    // QRhiBuffer invariant: release through RenderList::releaseBuffer, which
    // skips deleteLater for a buffer still referenced by a mesh's MeshBuffers
    // -- RenderList::release destroys those itself.
    auto dropBuf = [&](QRhiBuffer*& b) {
      if(b) { renderer.releaseBuffer(b); b = nullptr; }
    };
    dropBuf(m_lightIndicesBuffer);
    // scene_materials and scene_lights bind the registry arenas directly.
    dropBuf(m_materialsExtBuffer);
    dropBuf(m_materialUVTransformsBuffer);
    m_materialUVTransformsCap = 0;
    dropBuf(m_materialWrapBuffer);
    m_materialWrapCap = 0;
    for(auto& sd : m_sceneDataBuffers)
      if(sd.owned && sd.buffer) renderer.releaseBuffer(sd.buffer);
    m_sceneDataBuffers.clear();
    dropBuf(m_jointMatricesBuffer);
    m_jointMatricesCap = 0;
    m_cachedJointMatrices.clear();
    dropBuf(m_skinStream);
    // Vertex/index streams are registry-owned; only the
    // preprocessor-owned per_draws + indirect_draw_cmds + per_draw_bounds
    // drop here.
    dropBuf(m_mdi.per_draws);
    dropBuf(m_mdi.indirect_draw_cmds);
    dropBuf(m_mdi.per_draw_bounds);
    m_mdi = {};
    // Per-bucket primitive cloud resources.
    for(auto& [k, bb] : m_primitiveCloudBuckets)
    {
      dropBuf(bb.raw_splats);
      dropBuf(bb.cloud_meta);
      dropBuf(bb.cloud_id_lookup);
      dropBuf(bb.indirect);
    }
    m_primitiveCloudBuckets.clear();
    dropBuf(m_instAttribs);
    dropBuf(m_instDrawIds);
    for(auto& [k, streams] : m_cpuInstanceStreams)
      for(auto& e : streams.packing)
        dropBuf(e.buffer);
    m_cpuInstanceStreams.clear();
    m_instAttribsCap = 0;
    m_instDrawIdsCap = 0;
    m_instSlotsUsed = 0;
    m_lightIndicesCap = 0;
    m_materialsExtCap = 0;
    // Texture channel arrays are owned by GpuResourceRegistry — no
    // per-preprocessor cleanup needed. They get destroyed when the
    // RenderList tears down (registry.destroy()).
    dropBuf(m_sceneCountsBuffer);
    dropBuf(m_envBuffer);
    m_envSlotSeeded = false;
    dropBuf(m_shadowCascadesBuffer);
    dropBuf(m_camerasBuffer);
    dropBuf(m_camerasPrevBuffer);
    m_camerasCap = 0;
    dropBuf(m_worldTransformsBuffer);
    dropBuf(m_worldTransformsPrevBuffer);
    m_worldTransformsCap = 0;
    m_pendingWorldXformWrites.clear();
    m_pendingWorldXformWrites.shrink_to_fit();
    m_lastSnapshotFrame = -1;
    // Symmetric clear for m_pendingGpuCopies: its ops hold raw QRhiBuffer* for
    // buffers dropBuf just released.
    m_pendingGpuCopies.clear();
    m_pendingGpuCopies.shrink_to_fit();
    m_onceCopiesIssued = false;
    m_lastGpuCopiesFrame = -1;
    for(auto& op : m_widenOps)
      score::gfx::GPUIndexWiden::releaseOp(op);
    m_widenOps.clear();
    m_indexWiden.release();
    m_indexWidenTried = false;
    m_indexWidenReady = false;
    for(auto& op : m_stridedOps)
      score::gfx::GPUStridedCopy::releaseOp(op);
    m_stridedOps.clear();
    m_stridedCopy.release();
    m_stridedCopyTried = false;
    m_stridedCopyReady = false;
    // Free per-registry resources on every release(), whether the renderer is
    // about to be destroyed (recreateOutputRenderList) or reused
    // (relinkGraph). Skipping the free on a registry-pointer match would only
    // help relinkGraph, and would leak the loader-material slots across
    // resizes. relinkGraph pays a re-allocation instead; it is rare, while
    // drag-resize fires continuously.
    clearAllCaches(/*freeRegistryResources=*/true, (uint32_t)renderer.frame);

    // Clear the registry pointer so a post-release rebuildChannel call
    // hits its guarded early-out rather than dereferencing the
    // pre-release pointer. m_lastRegistry stays populated for any
    // future re-init wanting to detect "same registry as before".
    m_lastRegistry = m_registry;
    m_registry = nullptr;
    m_initialized = false;
  }

  // Source byte size of one element of an ossia::geometry attribute format.
  // Used to bound CPU attribute reads so an attribute authored in a smaller
  // format than the consumer expects (e.g. an unorm-byte4 color, 4 B,
  // read as float4, 16 B) doesn't over-read the source buffer.
  static int geomAttrFormatByteSize(int format) noexcept
  {
    using A = ossia::geometry::attribute;
    switch(format)
    {
      case A::float4:                            return 16;
      case A::float3:                            return 12;
      case A::float2:                            return 8;
      case A::float1:                            return 4;
      case A::unormbyte4:                        return 4;
      case A::unormbyte2:                        return 2;
      case A::unormbyte1:                        return 1;
      case A::uint4: case A::sint4:              return 16;
      case A::uint3: case A::sint3:              return 12;
      case A::uint2: case A::sint2:              return 8;
      case A::uint1: case A::sint1:              return 4;
      case A::half4:                             return 8;
      case A::half3:                             return 6;
      case A::half2:                             return 4;
      case A::half1:                             return 2;
      case A::ushort4: case A::sshort4:          return 8;
      case A::ushort3: case A::sshort3:          return 6;
      case A::ushort2: case A::sshort2:          return 4;
      case A::ushort1: case A::sshort1:          return 2;
      case A::ubyte1: case A::sbyte1:            return 1;
      case A::double1:                           return 8;
      default:                                   return 0; // user_struct / unknown
    }
  }

  // Where a vertex attribute of a CPU-backed source geometry is. `base` is
  // null if the source uses a GPU handle, is missing, or starts past the end
  // of its buffer.
  struct CpuAttrView
  {
    const std::byte* base{};
    // Of `base` in the buffer, and the buffer's size (0 when it states none).
    int64_t offset{};
    int64_t bytes{};
    // Of its binding; negative without one: the elements are then tight.
    int stride{-1};
    // Byte size of one element in the source format, 0 when unknown.
    int elem{};

    explicit operator bool() const noexcept { return base; }
    int strideFor(int bytesPerVertex) const noexcept
    {
      return stride >= 0 ? stride : bytesPerVertex;
    }
  };
  static CpuAttrView
  cpuAttribute(const ossia::geometry& g, ossia::attribute_semantic sem) noexcept
  {
    const auto* a = g.find(sem);
    if(!a)
      return {};
    if(a->binding < 0 || a->binding >= (int)g.input.size())
      return {};
    const auto& in = g.input[a->binding];
    if(in.buffer < 0 || in.buffer >= (int)g.buffers.size())
      return {};
    const auto& b = g.buffers[in.buffer];
    const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data);
    if(!cpu || !cpu->raw_data)
      return {};

    // Bound every read against the source buffer's actual byte_size:
    // an inconsistent producer (short buffer, wrong vertex_count) must not
    // over-read off the end of the heap allocation.
    const int64_t baseOff = (int64_t)in.byte_offset + (int64_t)a->byte_offset;
    const int64_t srcBytes = cpu->byte_size;
    if(baseOff < 0 || (srcBytes > 0 && baseOff >= srcBytes))
      return {};

    CpuAttrView v;
    v.base = reinterpret_cast<const std::byte*>(cpu->raw_data.get()) + baseOff;
    v.offset = baseOff;
    v.bytes = srcBytes;
    if(a->binding < (int)g.bindings.size())
      v.stride = (int)g.bindings[a->binding].byte_stride;
    v.elem = geomAttrFormatByteSize(a->format);
    return v;
  }

  // How many bytes of each source element go into a `bytesPerVertex` one: an
  // attribute whose source format is narrower (e.g. unorm-byte4 color, 4 B,
  // consumed as float4, 16 B) must not pull 12 stray bytes per vertex.
  static int copiedBytes(const CpuAttrView& v, int bytesPerVertex) noexcept
  {
    return v.elem > 0 ? std::min(bytesPerVertex, v.elem) : bytesPerVertex;
  }

  // Whether the attribute's `vertices` elements are `bytesPerVertex` bytes
  // each, one after the other and all inside the buffer: they can then be
  // read where they are.
  static bool
  contiguous(const CpuAttrView& v, int bytesPerVertex, int vertices) noexcept
  {
    return v.strideFor(bytesPerVertex) == bytesPerVertex
           && copiedBytes(v, bytesPerVertex) == bytesPerVertex
           && (v.bytes <= 0
               || v.offset + (int64_t)vertices * bytesPerVertex <= v.bytes);
  }

  // Write a vertex attribute's full range into `out` as `g.vertices` elements
  // of `dstStride` bytes, of which the first `bytesPerVertex` are the
  // consumer's element; what the source does not provide stays zero.
  static void packCpuAttribute(
      const ossia::geometry& g, const CpuAttrView& v, int bytesPerVertex,
      int dstStride, std::vector<std::byte>& out)
  {
    out.assign(std::size_t(g.vertices) * dstStride, std::byte{});
    const int stride = v.strideFor(bytesPerVertex);
    const int copyPerVertex = copiedBytes(v, bytesPerVertex);
    g_vertexBytesRead.fetch_add(
        uint64_t(g.vertices) * copyPerVertex, std::memory_order_relaxed);
    if(g.vertices <= 0)
      return;

    auto* dst = out.data();
    const int64_t last = v.offset + (int64_t)(g.vertices - 1) * stride;
    if(v.bytes <= 0 || last + copyPerVertex <= v.bytes)
    {
      if(stride == dstStride && copyPerVertex == dstStride)
      {
        std::memcpy(dst, v.base, out.size());
        return;
      }
      for(int i = 0; i < g.vertices; ++i)
        std::memcpy(
            dst + std::size_t(i) * dstStride, v.base + (int64_t)i * stride,
            copyPerVertex);
      return;
    }
    for(int i = 0; i < g.vertices; ++i)
    {
      // Clamp this element's copy so it never reads past byte_size.
      const int64_t avail = v.bytes - (v.offset + (int64_t)i * stride);
      if(avail <= 0)
        break; // remaining vertices stay zero-filled
      std::memcpy(
          dst + std::size_t(i) * dstStride, v.base + (int64_t)i * stride,
          std::min<int64_t>(copyPerVertex, avail));
    }
  }

  // Read a single vertex attribute's full range from a CPU-backed source
  // geometry into a freshly-allocated contiguous byte buffer. Returns empty
  // if the source uses a GPU handle, is missing, or has an unsupported
  // format. `BytesPerVertex` is the consumer's expected element size.
  template <int BytesPerVertex>
  static std::vector<std::byte> extractCpuAttribute(
      const ossia::geometry& g, ossia::attribute_semantic sem)
  {
    std::vector<std::byte> out;
    if(const auto v = cpuAttribute(g, sem))
      packCpuAttribute(g, v, BytesPerVertex, BytesPerVertex, out);
    return out;
  }

  static void packSkinStream(
      const ossia::geometry& g, bool skinned, std::vector<std::byte>& out)
  {
    using A = ossia::geometry::attribute;
    out.assign(std::size_t(g.vertices) * kSkinStride, std::byte{});
    const auto* ja = g.find(ossia::attribute_semantic::joints0);
    const auto* wa = g.find(ossia::attribute_semantic::weights0);
    if(!skinned || !ja || !wa)
      return;
    const auto joints = extractCpuAttribute<16>(g, ossia::attribute_semantic::joints0);
    const auto weights = extractCpuAttribute<16>(g, ossia::attribute_semantic::weights0);
    if(joints.empty() || weights.empty())
      return;
    for(int v = 0; v < g.vertices; ++v)
    {
      const std::byte* js = joints.data() + std::size_t(v) * 16;
      const std::byte* ws = weights.data() + std::size_t(v) * 16;
      uint32_t j[4]{};
      qfloat16 w[4]{};
      for(int c = 0; c < 4; ++c)
      {
        switch(ja->format)
        {
          case A::uint4:
          case A::sint4: {
            std::memcpy(&j[c], js + c * 4, 4);
            break;
          }
          case A::ushort4:
          case A::sshort4: {
            uint16_t x;
            std::memcpy(&x, js + c * 2, 2);
            j[c] = x;
            break;
          }
          default:
            break;
        }
        switch(wa->format)
        {
          case A::float4: {
            float x;
            std::memcpy(&x, ws + c * 4, 4);
            w[c] = qfloat16(x);
            break;
          }
          case A::half4:
            std::memcpy(&w[c], ws + c * 2, 2);
            break;
          case A::unormbyte4:
            w[c] = qfloat16(float(uint8_t(ws[c])) / 255.f);
            break;
          default:
            break;
        }
      }
      std::memcpy(out.data() + std::size_t(v) * kSkinStride, j, 16);
      std::memcpy(out.data() + std::size_t(v) * kSkinStride + 16, w, 8);
    }
  }

  // GPU-backed counterpart of extractCpuAttribute. Returns the backing
  // QRhiBuffer* + source byte offset + stride for the requested semantic
  // when the mesh's buffer is a gpu_buffer variant (upstream compute
  // shader output, etc). Empty when the attribute is missing or the
  // buffer is CPU-resident.
  struct GpuAttrView
  {
    QRhiBuffer* buf{};
    int src_offset{};
    int byte_stride{};
  };
  static GpuAttrView
  extractGpuAttribute(const ossia::geometry& g, ossia::attribute_semantic sem)
  {
    const auto* a = g.find(sem);
    if(!a)
      return {};
    if(a->binding < 0 || a->binding >= (int)g.input.size())
      return {};
    const auto& in = g.input[a->binding];
    if(in.buffer < 0 || in.buffer >= (int)g.buffers.size())
      return {};
    const auto& b = g.buffers[in.buffer];
    const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&b.data);
    if(!gpu || !gpu->handle)
      return {};
    GpuAttrView v;
    v.buf = static_cast<QRhiBuffer*>(gpu->handle);
    v.src_offset = int(in.byte_offset + a->byte_offset);
    v.byte_stride = (a->binding < (int)g.bindings.size())
                        ? (int)g.bindings[a->binding].byte_stride
                        : 0;
    return v;
  }

  // The CPU-resident index buffer of `g`, null when its indices are in a GPU
  // buffer, missing, or start past the end of their buffer.
  static const ossia::geometry::cpu_buffer* cpuIndices(const ossia::geometry& g) noexcept
  {
    if(g.indices <= 0 || g.index.buffer < 0
       || g.index.buffer >= (int)g.buffers.size())
      return nullptr;
    const auto& b = g.buffers[g.index.buffer];
    const auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data);
    if(!cpu || !cpu->raw_data)
      return nullptr;
    const int64_t baseOff = (int64_t)g.index.byte_offset;
    if(baseOff < 0 || (cpu->byte_size > 0 && baseOff >= cpu->byte_size))
      return nullptr;
    return cpu;
  }

  // The indices of `g` as uint32, `cpu` being its cpuIndices().
  static void packCpuIndices(
      const ossia::geometry& g, const ossia::geometry::cpu_buffer& cpu,
      std::vector<uint32_t>& out)
  {
    // Bound the index read against the source byte_size: a
    // short / inconsistent index buffer must not over-read the heap. Clamp
    // the readable index count to what fits past byte_offset.
    const int idxBytes
        = (g.index.format == decltype(g.index)::uint16) ? 2 : 4;
    const int64_t baseOff = (int64_t)g.index.byte_offset;
    const int64_t srcBytes = cpu.byte_size;
    int readable = g.indices;
    if(srcBytes > 0)
    {
      const int64_t avail = (srcBytes - baseOff) / idxBytes;
      if(avail < readable)
        readable = (int)std::max<int64_t>(avail, 0);
    }

    out.assign(std::size_t(g.indices), 0u); // tail (if clamped) stays 0
    g_vertexBytesRead.fetch_add(
        uint64_t(readable) * idxBytes, std::memory_order_relaxed);
    const auto* base = reinterpret_cast<const std::byte*>(cpu.raw_data.get())
                       + baseOff;
    if(g.index.format == decltype(g.index)::uint16)
    {
      const auto* src = reinterpret_cast<const uint16_t*>(base);
      for(int i = 0; i < readable; ++i)
        out[i] = src[i];
    }
    else
    {
      std::memcpy(out.data(), base, std::size_t(readable) * 4);
    }
  }

  // GPU-backed counterpart of cpuIndices: the index buffer, the byte
  // offset of the first index and the index size (2 or 4) as the stride. Empty
  // when the indices are CPU-resident or missing, or would read past the
  // buffer. The arena holds uint32 indices, so uint16 ones are widened, by
  // copying each into the low half of a zeroed slot or, where that copy is
  // refused, by a compute pass that reads the buffer as storage.
  struct GpuIndexRules
  {
    bool uint16{true};
    bool uint16AsStorage{false};
  };
  static GpuAttrView
  extractGpuIndices(const ossia::geometry& g, GpuIndexRules rules)
  {
    if(g.indices <= 0 || g.index.buffer < 0
       || g.index.buffer >= (int)g.buffers.size())
      return {};
    const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
        &g.buffers[g.index.buffer].data);
    if(!gpu || !gpu->handle)
      return {};
    const bool u16 = g.index.format == decltype(g.index)::uint16;
    if(u16 && !rules.uint16)
      return {};
    if(u16 && rules.uint16AsStorage
       && !static_cast<QRhiBuffer*>(gpu->handle)->usage().testFlag(
           QRhiBuffer::StorageBuffer))
      return {};
    const int idxBytes = u16 ? 2 : 4;
    const int64_t end
        = (int64_t)g.index.byte_offset + (int64_t)g.indices * idxBytes;
    if(g.index.byte_offset < 0 || (gpu->byte_size > 0 && end > gpu->byte_size))
      return {};
    GpuAttrView v;
    v.buf = static_cast<QRhiBuffer*>(gpu->handle);
    v.src_offset = (int)g.index.byte_offset;
    v.byte_stride = idxBytes;
    return v;
  }

  static GpuIndexRules gpuIndexRules(const QRhi& rhi) noexcept
  {
    const bool widen = widensGpuIndices(rhi.backend(), ossia::index_format::uint16);
    return {!widen || rhi.isFeatureSupported(QRhi::Compute), widen};
  }

  // Mesh-deterministic subset of emitDraw's skip predicate: a draw is dropped
  // when the mesh has no usable positions, or has indices that can be neither
  // read on the CPU nor copied on the GPU.
  // Both depend only on the mesh's buffers, which are invariant while the mesh
  // fingerprint matches, so the fast path can replicate them to keep its
  // freshPerDraws mirror in lock-step with what emitDraw packed. The other
  // emitDraw skips are handled at the call site or cannot occur once a slab is
  // resident.
  static bool meshEmitsDraw(const ossia::geometry& mesh, GpuIndexRules indexRules)
  {
    if(!cpuAttribute(mesh, ossia::attribute_semantic::position))
    {
      const auto gpu_pos
          = extractGpuAttribute(mesh, ossia::attribute_semantic::position);
      if(!gpu_pos.buf)
        return false; // no positions → emitDraw skips
    }
    if(mesh.indices > 0 && !cpuIndices(mesh)
       && !extractGpuIndices(mesh, indexRules).buf)
      return false; // no usable indices → emitDraw skips
    return true;
  }

  // Grow-only allocate / reuse a single QRhiBuffer, releasing the old handle
  // through RenderList::releaseBuffer (see the dropBuf note in release()).
  //
  // Returns true when the buffer was (re)allocated. A caller pairing the
  // buffer with a diffUpload-managed CPU mirror MUST clear that mirror on
  // true: diffUpload's equal-prefix short-circuit would otherwise leave the
  // prefix of the new, uninitialised allocation unwritten whenever the fresh
  // values happen to match the previous frame's.
  static bool growBuf(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      QRhiBuffer*& buf, int64_t& cap,
      int64_t need, QRhiBuffer::UsageFlags flags, const char* name,
      bool exact = false)
  {
    if(buf && (exact ? cap == need : cap >= need))
      return false;
    // Power-of-two doubling overshoots for large buffers: a 1.08 GB request
    // lands on 2 GB, which QRhi backends commonly reject (maxStorageBufferRange
    // caps at 2GB-4, or the backend uses a signed 32-bit size). Below a 256 MB
    // knee, double; above it, grow 25 % over need. Aligned to 16 B so std430
    // structures land on natural strides.
    constexpr int64_t kKnee = 256ll * 1024 * 1024; // 256 MB
    int64_t newCap = exact ? need : (cap > 0 ? cap : 16);
    while(newCap < need)
    {
      if(newCap < kKnee)
        newCap *= 2;
      else
        newCap = (need * 5 / 4 + 15) & ~int64_t{15};
    }
    if(buf)
      renderer.releaseBuffer(buf);
    buf = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static,
        score::gfx::compatibleBufferUsage(*renderer.state.rhi, flags), newCap);
    buf->setName(name);
    // create() returns false on driver-level allocation failure: out of VRAM,
    // over maxBufferSize, signed-32-bit overflow in the backend. A zombie
    // wrapper would turn uploadStaticBuffer into a silent no-op and every
    // shader read into zeroes, so surface it loudly.
    const bool ok = buf->create();
    if(!ok)
    {
      qWarning() << "ScenePreprocessor::growBuf:" << name
                 << "create() FAILED at cap=" << (qint64)newCap
                 << "(need=" << (qint64)need
                 << "). Driver likely refused the allocation —"
                    " too large, OOM, or hit a backend size limit."
                    " Downstream reads will return zeros.";
    }
    else
    {
      // Vulkan does not zero-initialise a new VkBuffer. Sparse-uploaded SSBOs
      // (per_draws past drawCount, unused world_transforms slots) would
      // otherwise feed whatever the device-memory page last held into the
      // shaders. RhiClearBuffer takes its zero bytes from a thread-local pool.
      RhiClearBuffer::clearBuffer(
          *renderer.state.rhi, res, buf, 0, (quint32)newCap);
    }
    cap = newCap;
    return true;
  }

  // Resolve a material_component to its Material-arena slot index.
  // Producer-authored materials carry a live raw_slot; loader materials get one
  // in m_loaderMaterialSlots. Returns 0 when none is found, which is an unused
  // arena entry, so shaders read a default MaterialGPU rather than garbage.
  //
  // This is the value stamped into PerDrawGPU.material_index, not the
  // scene.state->materials index. Both the fast-path pack and rebuildMDI must
  // go through here so the two agree.
  uint32_t arenaSlotForMaterial(const ossia::material_component* mat) const noexcept
  {
    if(!mat || !m_registry)
      return 0u;
    // isLiveIn, not isLive: this index is stamped into
    // PerDrawGPU.material_index and the shader reads scene_materials,
    // scene_materials_ext and scene_material_uv_xforms with it. isLive()
    // validates against whichever arena the ref names, so a raw_slot crossed
    // in from another arena -- RawTransform has 16384 slots against the ext
    // buffers' handful -- would pass and index far outside them, which faults
    // rather than merely producing wrong pixels.
    if(m_registry->isLiveIn(mat->raw_slot, GpuResourceRegistry::Arena::Material))
      return mat->raw_slot.internal_index;
    auto it = m_loaderMaterialSlots.find(mat);
    if(it != m_loaderMaterialSlots.end() && it->second.valid())
      return it->second.slot_index;
    return 0u;
  }

  // Resolve a stable id for an instance prototype. Producers should stamp
  // mesh_primitive::stable_id at construction; when one does not -- notably
  // Threedim::Primitive, routed through halp::geometry ->
  // mesh_component::legacy_geometry, which carries no primitive list -- mint an
  // id keyed on the mesh_component pointer, stable while the producer re-emits
  // the same shared_ptr.
  uint64_t resolvePrototypeStableId(
      const ossia::mesh_component* mc,
      const ossia::mesh_primitive& prim) noexcept
  {
    if(prim.stable_id != 0)
      return prim.stable_id;
    if(!mc)
      return reinterpret_cast<uint64_t>(&prim);
    auto [it, inserted] = m_protoStableIds.emplace(mc, 0u);
    if(inserted)
      it->second = ossia::mint_stable_id();
    return it->second;
  }

  // Bucket key of a cloud: its format_id and column layout, or the cloud's
  // address when format_id is empty. A bucket publishes one set of column
  // attributes, so a family tag ("3dgs") covering several layouts gives each
  // layout its own bucket and draw. The key is not the filter_tag a
  // FlattenedSceneFilterNode routes on: that stays hash(format_id), the same
  // for every layout of a format.
  static uint64_t primitiveCloudBucketKey(
      const ossia::primitive_cloud_component& cloud) noexcept
  {
    if(cloud.format_id.empty())
      return (uint64_t)(uintptr_t)&cloud;
    uint64_t key = (uint32_t)ossia::hash_string(cloud.format_id);
    if(cloud.columns_hash != 0)
      ossia::hash_combine(key, cloud.columns_hash);
    return key;
  }

  static ossia::flat_map<uint64_t, PrimitiveCloudBucket>
  bucketPrimitiveClouds(const FlatScene& fs)
  {
    ossia::flat_map<uint64_t, PrimitiveCloudBucket> buckets;
    for(const auto& d : fs.primitive_clouds)
    {
      if(!d.cloud || d.cloud->primitive_count == 0)
        continue;

      auto& b = buckets[primitiveCloudBucketKey(*d.cloud)];
      if(b.draws.empty())
      {
        b.row_stride = d.cloud->row_stride;
      }
      else if(b.row_stride != d.cloud->row_stride)
      {
        // Row-stride mismatch in a same-key bucket: skip the
        // mismatched cloud rather than corrupt the concat. Indicates
        // a tagging error in the producer.
        qWarning() << "ScenePreprocessor::rebuildPrimitiveClouds: "
                      "row_stride mismatch within bucket"
                   << QString::fromStdString(d.cloud->format_id)
                   << " expected" << b.row_stride
                   << "got" << d.cloud->row_stride;
        continue;
      }
      b.draws.push_back(&d);
      b.total_primitives += d.cloud->primitive_count;
    }
    return buckets;
  }

  // Packs one CloudMetaGPU per cloud of the bucket, returns the fingerprint of
  // the packed bytes and the union of the clouds' world AABBs.
  static uint64_t packCloudMeta(
      const PrimitiveCloudBucket& b, std::vector<CloudMetaGPU>& out,
      ossia::aabb& worldBounds)
  {
    out.resize(b.draws.size());
    worldBounds = {};
    worldBounds.min[0] = worldBounds.min[1] = worldBounds.min[2] = 1.f;
    worldBounds.max[0] = worldBounds.max[1] = worldBounds.max[2] = -1.f;

    uint32_t prim_offset = 0;
    for(std::size_t ci = 0; ci < b.draws.size(); ++ci)
    {
      const auto* d = b.draws[ci];
      CloudMetaGPU& gm = out[ci];

      // QMatrix4x4::constData() is column-major, as the shaders expect.
      std::memcpy(gm.model, d->worldTransform.constData(), sizeof(gm.model));

      // Per-cloud world-space AABB: 8-corner walk of the local bounds through
      // worldTransform, so format CSFs can frustum-cull individual clouds
      // inside a bucket. Empty local bounds give an inverted AABB, which a
      // frustum test in the shader treats as visible.
      const auto& lb = d->cloud->bounds;
      if(lb.empty())
      {
        gm.bounds_min[0] = gm.bounds_min[1] = gm.bounds_min[2] = 1.f;
        gm.bounds_max[0] = gm.bounds_max[1] = gm.bounds_max[2] = -1.f;
      }
      else
      {
        const QMatrix4x4& W = d->worldTransform;
        float minx = std::numeric_limits<float>::infinity();
        float miny = minx, minz = minx;
        float maxx = -minx, maxy = -minx, maxz = -minx;
        for(int corner = 0; corner < 8; ++corner)
        {
          const float x = (corner & 1) ? lb.max[0] : lb.min[0];
          const float y = (corner & 2) ? lb.max[1] : lb.min[1];
          const float z = (corner & 4) ? lb.max[2] : lb.min[2];
          const QVector3D p = W.map(QVector3D(x, y, z));
          minx = std::min(minx, p.x()); maxx = std::max(maxx, p.x());
          miny = std::min(miny, p.y()); maxy = std::max(maxy, p.y());
          minz = std::min(minz, p.z()); maxz = std::max(maxz, p.z());
          worldBounds.expand(p.x(), p.y(), p.z());
        }
        gm.bounds_min[0] = minx; gm.bounds_min[1] = miny; gm.bounds_min[2] = minz;
        gm.bounds_max[0] = maxx; gm.bounds_max[1] = maxy; gm.bounds_max[2] = maxz;
      }
      gm.bounds_min[3] = 0.f;
      gm.bounds_max[3] = 0.f;

      gm.primitive_offset    = prim_offset;
      gm.primitive_count     = (uint32_t)d->cloud->primitive_count;
      gm.transform_slot      = d->transform_slot; // 0xFFFFFFFFu = none
      gm.format_param_index  = 0; // unused for v1
      gm._pad[0] = gm._pad[1] = gm._pad[2] = gm._pad[3] = 0;
      prim_offset += gm.primitive_count;
    }
    return ossia::hash_bytes(out.data(), out.size() * sizeof(CloudMetaGPU));
  }

  static void setGeometryBounds(ossia::geometry& g, const ossia::aabb& worldBounds)
  {
    if(worldBounds.empty())
      return;
    std::copy_n(worldBounds.min, 3, g.bounds.min);
    std::copy_n(worldBounds.max, 3, g.bounds.max);
  }

  // Transform-only change of the cloud set: the published bucket geometries
  // and their row buffers stay as they are, only cloud_meta is re-uploaded and
  // the geometries' world bounds follow. Downstream nodes keep the same
  // mesh_list, so nothing is rebuilt there.
  void refreshPrimitiveCloudMeta(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const FlatScene& fs)
  {
    const auto buckets = bucketPrimitiveClouds(fs);
    std::vector<CloudMetaGPU> cmData;
    ossia::aabb worldBounds;
    for(const auto& [key, b] : buckets)
    {
      // Same skip as rebuildPrimitiveClouds: such a bucket published no geometry.
      if(b.total_primitives == 0 || b.row_stride == 0)
        continue;
      auto it = m_primitiveCloudBuckets.find(key);
      if(it == m_primitiveCloudBuckets.end() || !it->second.cloud_meta)
        continue;
      auto& bb = it->second;
      const uint64_t fp = packCloudMeta(b, cmData, worldBounds);
      if(fp == bb.meta_fingerprint)
        continue;
      res.uploadStaticBuffer(
          bb.cloud_meta, 0, cmData.size() * sizeof(CloudMetaGPU), cmData.data());
      bb.meta_fingerprint = fp;
      ++renderer.registry().primitiveCloudUploads.meta;
      if(m_outputSpec.meshes && bb.mesh_index < m_outputSpec.meshes->meshes.size())
        setGeometryBounds(m_outputSpec.meshes->meshes[bb.mesh_index], worldBounds);
    }
  }

  // Bucket fs.primitive_clouds by format_id and column layout and emit one indirect-draw
  // geometry per bucket, appended to m_outputSpec.meshes after the mesh MDI
  // entry. Per bucket: `raw_splats`, `cloud_meta` and `cloud_id_lookup`
  // auxiliary SSBOs plus one indirect cmd
  // {vertex_count=Σ primitive_counts, instance_count=1}. The format's first
  // CSF stage reads raw_splats through AUXILIARY LAYOUT, keeping the
  // descriptor budget tight on integrated Metal.
  void rebuildPrimitiveClouds(
      RenderList& renderer, QRhiResourceUpdateBatch& res,
      const FlatScene& fs)
  {
    ++m_primitiveCloudFrame;
    if(fs.primitive_clouds.empty())
    {
      // No clouds this frame: keep the buckets in case the scene briefly goes
      // empty during a graph rebuild. Stale eviction only fires when the
      // primitive_clouds list is non-empty (below); release() drops the
      // buffers for good.
      return;
    }

    const auto buckets = bucketPrimitiveClouds(fs);

    // Drop buckets whose key did not appear this frame.
    for(auto it = m_primitiveCloudBuckets.begin();
        it != m_primitiveCloudBuckets.end();)
    {
      if(buckets.find(it->first) == buckets.end())
      {
        auto& bb = it->second;
        if(bb.raw_splats)       renderer.releaseBuffer(bb.raw_splats);
        if(bb.cloud_meta)       renderer.releaseBuffer(bb.cloud_meta);
        if(bb.cloud_id_lookup)  renderer.releaseBuffer(bb.cloud_id_lookup);
        if(bb.indirect)         renderer.releaseBuffer(bb.indirect);
        it = m_primitiveCloudBuckets.erase(it);
      }
      else
      {
        ++it;
      }
    }

    using UF = QRhiBuffer::UsageFlags;

    if(!m_outputSpec.meshes)
      m_outputSpec.meshes = std::make_shared<ossia::mesh_list>();
    if(!m_outputSpec.filters)
      m_outputSpec.filters = std::make_shared<ossia::geometry_filter_list>();

    // Cow if shared with downstream — the mesh MDI rebuilds via
    // make_shared<mesh_list>() so the typical state is non-shared
    // here. If a downstream reader is holding the previous list, we
    // need a fresh one to avoid mutating it.
    if(m_outputSpec.meshes.use_count() > 1)
    {
      auto fresh = std::make_shared<ossia::mesh_list>();
      fresh->meshes = m_outputSpec.meshes->meshes;
      fresh->dirty_index = m_outputSpec.meshes->dirty_index;
      m_outputSpec.meshes = std::move(fresh);
    }

    auto wrapGpu = [](QRhiBuffer* b, int64_t size) {
      ossia::geometry::gpu_buffer gb;
      gb.handle = b;
      gb.byte_size = size;
      return ossia::geometry::buffer{.data = gb, .dirty = true};
    };

    bool any_emitted = false;
    std::vector<CloudMetaGPU> cmData;
    ossia::aabb worldBounds;
    for(const auto& [key, b] : buckets)
    {
      if(b.draws.empty() || b.total_primitives == 0 || b.row_stride == 0)
        continue;

      auto& bb = m_primitiveCloudBuckets[key];
      bb.row_stride = b.row_stride;
      bb.last_seen_frame = m_primitiveCloudFrame;

      // ── Indirect-draw command shape (used both for size accounting
      // upfront and for the CPU build inside the upload guard).
      // NON-INDEXED record layout: words 0..3 are a native
      // QRhiDrawIndirectCommand { vertexCount, instanceCount, firstVertex,
      // firstInstance }, so drawIndirect() reads firstInstance from word 3.
      // The trailing baseVertex word is meaningless for a non-indexed draw and
      // ignored by the GPU; it only keeps the 20-byte stride shared with the
      // indexed shape (which is { indexCount, instanceCount, firstIndex,
      // baseVertex, firstInstance } -- see the MDI Acc::IndirectCmd below).
      struct IndirectCmd
      {
        uint32_t vertexCount;
        uint32_t instanceCount;
        uint32_t firstVertex;
        uint32_t baseInstance;
        int32_t  baseVertex; // unused on the vertex_count path
      };

      // Upfront sizing, also used by the per-bucket geometry construction
      // below. raw_splats needs VertexBuffer alongside StorageBuffer: the
      // bucket exposes it both as an AUXILIARY SSBO and as a per-vertex
      // ATTRIBUTE, and Vulkan requires VK_BUFFER_USAGE_VERTEX_BUFFER_BIT for
      // vertex bindings.
      const int64_t rawBytes
          = (int64_t)b.total_primitives * (int64_t)b.row_stride;
      const uint32_t bucketCloudCount = (uint32_t)b.draws.size();
      const int64_t cmBytes
          = (int64_t)bucketCloudCount * (int64_t)sizeof(CloudMetaGPU);
      const int64_t lookupBytes
          = (int64_t)b.total_primitives * (int64_t)sizeof(uint32_t);
      const int64_t icBytes = (int64_t)sizeof(IndirectCmd);

      // Rows read as 32-bit words (CSF COLUMNS) need the last row's bytes in
      // a whole word: the buffer is padded to one, the padding never read as
      // a value.
      const int64_t rawBufBytes = (rawBytes + 3) & ~int64_t(3);

      // Exact sizes: a consumer binds these whole, so the buffer size is
      // what a shader's .length() reports.
      growBuf(renderer, res,bb.raw_splats, bb.rawSplatsCap, rawBufBytes,
              UF(QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer),
              "ScenePreprocessor::cloud.raw_splats", /*exact=*/true);
      growBuf(renderer, res,bb.cloud_meta, bb.cloudMetaCap, cmBytes,
              UF(QRhiBuffer::StorageBuffer),
              "ScenePreprocessor::cloud.cloud_meta", /*exact=*/true);
      growBuf(renderer, res,bb.cloud_id_lookup, bb.cloudIdLookupCap, lookupBytes,
              UF(QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer),
              "ScenePreprocessor::cloud.cloud_id_lookup", /*exact=*/true);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      growBuf(renderer, res,bb.indirect, bb.indirectCap, icBytes,
              UF(QRhiBuffer::StorageBuffer | QRhiBuffer::IndirectBuffer),
              "ScenePreprocessor::cloud.indirect");
#else
      growBuf(renderer, res,bb.indirect, bb.indirectCap, icBytes,
              UF(QRhiBuffer::StorageBuffer),
              "ScenePreprocessor::cloud.indirect");
#endif

      // Rows, lookup and indirect cmd depend on the clouds' data and ranges
      // only: a transform change leaves them as they are.
      uint64_t rawFp = 0;
      ossia::hash_combine(rawFp, (uint64_t)bucketCloudCount);
      ossia::hash_combine(rawFp, (uint64_t)b.row_stride);
      ossia::hash_combine(rawFp, (uint64_t)b.total_primitives);
      for(const auto* d : b.draws)
      {
        const auto* raw = d->cloud->raw_data.get();
        ossia::hash_combine(rawFp, (uint64_t)(uintptr_t)raw);
        // content_hash when the producer stamps one (PlyParser does, from the
        // storage pointer), else dirty_index.
        const uint64_t content_id
            = raw ? (raw->content_hash != 0
                         ? raw->content_hash
                         : (uint64_t)raw->dirty_index)
                  : 0u;
        ossia::hash_combine(rawFp, content_id);
        ossia::hash_combine(rawFp, (uint64_t)d->cloud->primitive_count);
        if(raw)
          if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&raw->resource))
            ossia::hash_combine(rawFp, (uint64_t)(uintptr_t)gpu->native_handle);
      }

      // GPU-resident rows: a GPU-to-GPU copy into this cloud's range of
      // raw_splats, queued on every rebuild (rebuildMDI clears the queue) and
      // re-issued every frame, since the producer may rewrite its buffer on
      // the GPU at any frame. They were left zero (shader board P12).
      {
        int64_t rowOffset = 0;
        for(const auto* d : b.draws)
        {
          const int64_t bytes
              = (int64_t)d->cloud->primitive_count * (int64_t)b.row_stride;
          const auto& br = d->cloud->raw_data;
          if(br)
            if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&br->resource);
               gpu && gpu->valid() && gpu->byte_size >= bytes && bytes > 0
               && rowOffset + bytes <= std::numeric_limits<int>::max())
            {
              PendingGpuCopy op;
              op.src = static_cast<QRhiBuffer*>(gpu->native_handle);
              op.dst = bb.raw_splats;
              op.src_offset = (int)gpu->byte_offset;
              op.dst_offset = (int)rowOffset;
              op.vertex_count = 1;
              op.element_size = (int)bytes;
              op.size = (int)bytes;
              m_pendingGpuCopies.push_back(op);
            }
          rowOffset += bytes;
        }
      }

      // 0 forces the first upload. A buffer growBuf just reallocated comes
      // with a changed total_primitives or row_stride, so rawFp differs too.
      if(bb.raw_fingerprint == 0 || bb.raw_fingerprint != rawFp)
      {
        // raw_splats: the clouds' rows back to back (same row_stride, checked
        // when bucketing). One CPU cloud is uploaded from its own storage:
        // the update batch copies it anyway.
        const auto cpuRows = [&](const FlatScene::PrimitiveCloudDraw& d,
                                 int64_t bytes) -> const uint8_t* {
          const auto& br = d.cloud->raw_data;
          if(!br)
            return nullptr;
          // GPU-resident rows are copied on the GPU (queued below); their
          // range is zero here.
          auto* cpu = ossia::get_if<ossia::buffer_data>(&br->resource);
          return cpu && cpu->data && cpu->byte_size >= bytes
                     ? static_cast<const uint8_t*>(cpu->data.get())
                     : nullptr;
        };
        const uint8_t* single
            = b.draws.size() == 1 ? cpuRows(*b.draws[0], rawBytes) : nullptr;
        if(single)
        {
          res.uploadStaticBuffer(bb.raw_splats, 0, rawBytes, single);
        }
        else
        {
          std::vector<uint8_t> concat((std::size_t)rawBytes);
          uint8_t* dst = concat.data();
          for(const auto* d : b.draws)
          {
            const int64_t bytes
                = (int64_t)d->cloud->primitive_count * (int64_t)b.row_stride;
            if(const auto* src = cpuRows(*d, bytes))
              std::memcpy(dst, src, (std::size_t)bytes);
            dst += bytes;
          }
          res.uploadStaticBuffer(bb.raw_splats, 0, rawBytes, concat.data());
        }

        // cloud_id_lookup: primitive -> cloud_meta index
        std::vector<uint32_t> lookup((std::size_t)b.total_primitives);
        auto it = lookup.begin();
        for(uint32_t ci = 0; ci < bucketCloudCount; ++ci)
          it = std::fill_n(it, b.draws[ci]->cloud->primitive_count, ci);
        res.uploadStaticBuffer(bb.cloud_id_lookup, 0, lookupBytes, lookup.data());

        // One cmd, vertex_count = one slot per primitive. The bucket geometry
        // is a flat point cloud; the downstream CSF stage reads
        // $VERTEX_COUNT_geoIn = N and emits the instanced 6xN quad topology.
        // A format chain may rewrite this cmd post-cull; the unculled total is
        // the safe default.
        const IndirectCmd cmd{
            /*vertexCount*/   (uint32_t)b.total_primitives,
            /*instanceCount*/ 1u,
            /*firstVertex*/   0u,
            /*baseInstance*/  0u,
            /*baseVertex*/    0};
        res.uploadStaticBuffer(bb.indirect, 0, icBytes, &cmd);

        bb.raw_fingerprint = rawFp;
        bb.meta_fingerprint = 0;
        ++renderer.registry().primitiveCloudUploads.rows;
        renderer.registry().primitiveCloudUploads.rowBytes += (uint64_t)rawBytes;
      }

      const uint64_t metaFp = packCloudMeta(b, cmData, worldBounds);
      if(bb.meta_fingerprint == 0 || bb.meta_fingerprint != metaFp)
      {
        res.uploadStaticBuffer(bb.cloud_meta, 0, cmBytes, cmData.data());
        bb.meta_fingerprint = metaFp;
        ++renderer.registry().primitiveCloudUploads.meta;
      }

      // ── Build the bucket geometry ─────────────────────────────────
      ossia::geometry g;
      const int rawSplatsBufIdx     = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(bb.raw_splats, rawBufBytes));
      const int cloudMetaBufIdx     = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(bb.cloud_meta, cmBytes));
      const int cloudLookupBufIdx   = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(bb.cloud_id_lookup, lookupBytes));
      const int indirectBufIdx      = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(bb.indirect, icBytes));

      g.auxiliary.push_back({
          .name = "raw_splats",
          .buffer = rawSplatsBufIdx,
          .byte_offset = 0, .byte_size = rawBytes});
      g.auxiliary.push_back({
          .name = "cloud_meta",
          .buffer = cloudMetaBufIdx,
          .byte_offset = 0, .byte_size = cmBytes});

      // Expose the cloud->primitive mapping as a per-vertex ATTRIBUTE, not as
      // AUXILIARY: the CSF binder turns ATTRIBUTES into named SSBOs reachable
      // as geo_cloud_id_in[idx], and a read_only ATTRIBUTE on the input
      // geometry is what makes the CSF node create an input port at all.
      ossia::geometry::binding cidBinding{};
      cidBinding.byte_stride    = 4;
      cidBinding.classification = ossia::geometry::binding::per_vertex;
      const int cidBindingIdx = (int)g.bindings.size();
      g.bindings.push_back(cidBinding);

      struct ossia::geometry::input cidInput{};
      cidInput.buffer      = cloudLookupBufIdx;
      cidInput.byte_offset = 0;
      g.input.push_back(cidInput);

      ossia::geometry::attribute cidAttr{};
      cidAttr.binding     = cidBindingIdx;
      cidAttr.location    = 0;
      cidAttr.format      = ossia::geometry::attribute::uint1;
      cidAttr.byte_offset = 0;
      cidAttr.semantic    = ossia::attribute_semantic::custom;
      cidAttr.name        = "cloud_id";
      g.attributes.push_back(cidAttr);

      // When the producer named a struct type for the per-row payload, expose
      // raw_splats also as a user_struct ATTRIBUTE: the CSF binder then emits a
      // `Splat3DGS geo_splat_in[]` declaration matching the consumer's TYPES
      // block, so shaders read rows as ISF_READ(geoIn, splat)[idx].field. The
      // AUXILIARY entry above stays for presets that predate TYPES.
      const auto* rep = b.draws[0]->cloud.get();
      int rowBindingIdx = -1;
      if(rep && !rep->struct_type_name.empty())
      {
        ossia::geometry::binding splatBinding{};
        splatBinding.byte_stride    = (uint32_t)b.row_stride;
        splatBinding.classification = ossia::geometry::binding::per_vertex;
        const int splatBindingIdx = (int)g.bindings.size();
        g.bindings.push_back(splatBinding);

        struct ossia::geometry::input splatInput{};
        splatInput.buffer      = rawSplatsBufIdx;
        splatInput.byte_offset = 0;
        g.input.push_back(splatInput);

        ossia::geometry::attribute splatAttr{};
        splatAttr.binding           = splatBindingIdx;
        splatAttr.location          = 1;
        splatAttr.format            = ossia::geometry::attribute::user_struct;
        splatAttr.element_byte_size = (uint32_t)b.row_stride;
        splatAttr.user_type_name    = rep->struct_type_name;
        splatAttr.byte_offset       = 0;
        splatAttr.semantic          = ossia::attribute_semantic::custom;
        splatAttr.name              = "splat";
        g.attributes.push_back(splatAttr);
        rowBindingIdx = splatBindingIdx;
      }

      // Every column of the row as its own named per-vertex attribute: a view
      // into raw_splats (stride row_stride, offset the column's), so a CSF
      // reads columns by name (COLUMNS) whatever their order, type or count.
      // Nothing is copied or allocated per column. A column whose name is
      // already taken (cloud_id, splat, or an earlier column) is published as
      // <name>_2, <name>_3, ...: the first free suffix, in row order.
      if(rep && !rep->columns.empty())
      {
        if(rowBindingIdx < 0)
        {
          ossia::geometry::binding rowBinding{};
          rowBinding.byte_stride    = (uint32_t)b.row_stride;
          rowBinding.classification = ossia::geometry::binding::per_vertex;
          rowBindingIdx = (int)g.bindings.size();
          g.bindings.push_back(rowBinding);

          struct ossia::geometry::input rowInput{};
          rowInput.buffer      = rawSplatsBufIdx;
          rowInput.byte_offset = 0;
          g.input.push_back(rowInput);
        }

        using A = ossia::geometry::attribute;
        using C = ossia::primitive_cloud_component::column;
        const auto formatOf = [](C::scalar_type t) {
          switch(t)
          {
            case C::f64: return A::double1;
            case C::f16: return A::half1;
            case C::i8:  return A::sbyte1;
            case C::u8:  return A::ubyte1;
            case C::i16: return A::sshort1;
            case C::u16: return A::ushort1;
            case C::i32: return A::sint1;
            case C::u32: return A::uint1;
            default:     return A::float1;
          }
        };
        const auto taken = [&g](std::string_view n) {
          for(const auto& a : g.attributes)
            if(a.name == n)
              return true;
          return false;
        };

        g.attributes.reserve(g.attributes.size() + rep->columns.size());
        int location = (int)g.attributes.size();
        for(const auto& col : rep->columns)
        {
          if(col.byte_offset + C::byte_size(col.type) > b.row_stride)
            continue;
          A a{};
          a.binding     = rowBindingIdx;
          a.location    = location++;
          a.format      = formatOf(col.type);
          a.byte_offset = col.byte_offset;
          a.semantic    = ossia::attribute_semantic::custom;
          a.name        = col.name;
          for(int k = 2; taken(a.name); ++k)
            a.name = col.name + "_" + std::to_string(k);
          g.attributes.push_back(std::move(a));
        }
      }

      // Forward the camera UBO (uploaded earlier in update() before
      // rebuildMDI) so cloud-format CSF stages can read view /
      // projection / cameraPosition / renderSize without manual
      // wiring. Same name ("camera") that mesh shaders use, so a
      // single GLSL UBO declaration works for both paths.
      if(m_camerasBuffer)
      {
        const int camBufIdx = (int)g.buffers.size();
        g.buffers.push_back(
            wrapGpu(m_camerasBuffer, (int64_t)sizeof(CameraUBOData)));
        g.auxiliary.push_back({
            .name = "camera",
            .buffer = camBufIdx,
            .byte_offset = 0,
            .byte_size = cameraAuxByteSize(m_cachedCameras.size())});
        m_publishedCameraCount = m_cachedCameras.size();
      }
      if(m_sceneCountsBuffer)
      {
        const int countsBufIdx = (int)g.buffers.size();
        g.buffers.push_back(
            wrapGpu(m_sceneCountsBuffer, (int64_t)sizeof(SceneCountsUBO)));
        g.auxiliary.push_back({
            .name = "scene_counts",
            .buffer = countsBufIdx,
            .byte_offset = 0,
            .byte_size = (int64_t)sizeof(SceneCountsUBO)});
      }

      // Indirect draw shape: vertex_count=N points, instance_count=1.
      // The bucket is a flat point cloud — instancing is introduced by
      // the format's CSF preprocessor (which converts each input
      // "vertex" into a 6-vertex×N-instance quad topology its raster
      // stage consumes).
      ossia::geometry::gpu_buffer ic_gpu;
      ic_gpu.handle = bb.indirect;
      ic_gpu.byte_size = icBytes;
      g.indirect_count = ic_gpu;

      // Mirror the IndirectCmd shape uploaded inside the !unchanged guard
      // (or kept stable from a previous frame). Values are derived directly
      // from b.total_primitives + the bucket's "one cmd, instance=1" shape;
      // re-deriving here avoids hoisting `cmd` itself out of the upload
      // guard just to read its fields.
      g.cpu_draw_commands.push_back({
          .index_or_vertex_count = (uint32_t)b.total_primitives,
          .instance_count        = 1u,
          .first_index_or_vertex = 0u,
          .base_vertex           = 0,
          .first_instance        = 0u});

      g.vertices  = (int)b.total_primitives;
      g.instances = 1;
      g.topology  = ossia::geometry::points;
      g.cull_mode = ossia::geometry::none;
      g.front_face = ossia::geometry::counter_clockwise;
      // Splats need alpha-blend; tag the geometry so a downstream
      // RawRaster picks the right pipeline state. The format's actual
      // PIPELINE_STATE in its .frag overrides this if more specific.
      g.blend = ossia::geometry::blend_premultiplied_alpha;
      g.depth_write = false;

      // Surface format_id as filter_tag (rapidhash truncated to 32 bits) so a
      // downstream FlattenedSceneFilterNode in "format_id == match_str" mode
      // routes this bucket to its format-specific chain. Every layout of a
      // format has its own bucket and the same tag, so one route reaches them
      // all. Empty format_id leaves filter_tag at the 0 "untagged" sentinel.
      if(rep && !rep->format_id.empty())
        g.filter_tag = (uint32_t)ossia::hash_string(rep->format_id);

      // Bounds: union of the clouds' world-space AABBs (packCloudMeta).
      setGeometryBounds(g, worldBounds);

      bb.mesh_index = m_outputSpec.meshes->meshes.size();
      m_outputSpec.meshes->meshes.push_back(std::move(g));
      any_emitted = true;
    }

    if(any_emitted)
    {
      m_outputSpec.meshes->dirty_index += 1;
    }
  }

  void rebuildMDI(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const FlatScene& fs,
      const std::vector<uint32_t>& materialTagHashes)
  {
    g_mdiRebuilds.fetch_add(1, std::memory_order_relaxed);
    // Merges the slab uploads below; they reach `res` when this returns.
    GpuResourceRegistry::MeshUploadBatch meshUploads{m_registry};

    // Per-mesh slab allocation. Per draw: acquireMeshSlab(stable_id, vc, ic)
    // against the per-stream OffsetAllocators in GpuResourceRegistry;
    // on freshly_allocated, extract CPU bytes (or queue a GPU copy for
    // GPU-backed sources) and uploadMeshStream into the slab's byte offset;
    // indirect_draw_cmds baseVertex / firstIndex come from those offsets
    // divided by stream stride; markMeshSlabSeen keeps the per-frame sweep off
    // it. The grace queue holds a reclaimed offset for 2 frames so an in-flight
    // draw cannot see it reused.
    //
    // Output layout is six vertex bindings (pos/nrm/uv0/tan/col/uv1), one index
    // buffer and the scene auxiliaries. Vertex/index buffers are
    // registry-owned, so nothing here grows or bulk-uploads them (the registry
    // replaces the index buffer when acquireMeshSlab needs a larger one); this
    // function owns only the per_draws + indirect_draw_cmds upload, the per-draw
    // metadata pack and the output geometry construction.
    auto& rhi = *renderer.state.rhi;
    const uint32_t current_frame = (uint32_t)renderer.frame;
    constexpr uint32_t kMeshSlabGrace = 2;
    m_meshRoomMissing = false;

    struct Acc
    {
      std::vector<PerDrawGPU> perDraws;
      std::vector<PerDrawBoundsGPU> perDrawBounds;
      struct IndirectCmd
      {
        uint32_t indexCount, instanceCount, firstIndex;
        int32_t baseVertex;
        uint32_t baseInstance;
      };
      std::vector<IndirectCmd> indirectCmds;
    } acc;

    acc.perDraws.reserve(std::max(m_lastDrawCount, fs.draws.size()));
    acc.perDrawBounds.reserve(std::max(m_lastDrawCount, fs.draws.size()));
    acc.indirectCmds.reserve(std::max(m_lastDrawCount, fs.draws.size()));

    // Concat offsets for joint matrices across every skeleton in this flatten:
    // skinJointOffsets[k] = sum of joint counts for skins < k. Stamped into
    // PerDrawGPU.skeleton_offset, with 0xFFFFFFFF for unskinned draws. No
    // joint_matrices buffer is published yet: scene skinning is not wired.
    std::vector<uint32_t> skinJointOffsets;
    skinJointOffsets.reserve(fs.skins.size());
    {
      uint32_t running = 0;
      for(const auto& sk : fs.skins)
      {
        skinJointOffsets.push_back(running);
        running += (uint32_t)sk.joint_matrices.size();
      }
    }

    bool skinStreamCreated = false;
    if(!m_skinStream && m_registry)
    {
      const bool anySkinned = std::any_of(
          fs.draws.begin(), fs.draws.end(), [](const DrawCall& dc) {
        return dc.mesh && dc.skinIndex >= 0
               && dc.mesh->find(ossia::attribute_semantic::joints0)
               && dc.mesh->find(ossia::attribute_semantic::weights0);
      });
      if(anySkinned)
      {
        auto& rhi = *renderer.state.rhi;
        m_skinStream = rhi.newBuffer(
            QRhiBuffer::Static, QRhiBuffer::VertexBuffer, skinStreamCapacity());
        m_skinStream->setName("ScenePreprocessor::skin");
        if(m_skinStream->create())
        {
          skinStreamCreated = true;
        }
        else
        {
          delete m_skinStream;
          m_skinStream = nullptr;
        }
      }
    }

    // Reset pending GPU copies for this frame — populated below when a
    // draw's attributes are GPU-resident; issued in runInitialPasses.
    m_pendingGpuCopies.clear();
    m_onceCopiesIssued = false;

    // Queue one copy op targeting a slab's byte offset in the arena
    // stream. No accumulator pre-reservation here: dst_offset is the
    // slab's allocator-assigned offset, not an accumulator-relative
    // position.
    auto queueSlabCopy = [&](MdiAttr attr, const GpuAttrView& view,
                             int elem_size, int vertex_count,
                             uint32_t dst_slab_offset) {
      PendingGpuCopy op;
      op.attr = attr;
      op.src = view.buf;
      op.src_offset = view.src_offset;
      op.dst_offset = (int)dst_slab_offset;
      op.vertex_count = vertex_count;
      op.src_stride = view.byte_stride;
      op.element_size = elem_size;
      op.size = (op.src_stride == 0 || op.src_stride == elem_size)
                    ? vertex_count * elem_size
                    : elem_size; // per-vertex path computes size each iter
      m_pendingGpuCopies.push_back(op);
    };

    // Scratch CPU buffers reused across draws to hold the padded
    // vec3→vec4 conversions for positions / normals and the fallback
    // (1,0,0,1) tangents. Grow-only; never shrinks. Avoids re-allocating
    // for each per-draw upload.
    std::vector<std::byte> scratch;
    std::vector<uint32_t> indexScratch;

    uint32_t totalVertices = 0;
    uint32_t totalIndices = 0;
    bool warned_missing_stable_id = false;

    using Stream = GpuResourceRegistry::MeshStream;

    // Running cursor into the unified per-instance concat space. Each emitted
    // cmd consumes instanceCount contiguous slots and writes its own cmd-index
    // into draw_ids[slot..]. For instance groups cmd_index != slot index, so
    // the shader reads the per-instance draw_id attribute this cursor
    // populates rather than gl_BaseInstance or gl_DrawID.
    uint32_t slot_cursor = 0;

    // Records of instance-group slot ranges so the post-loop CPU
    // bookkeeping can pre-fill draw_ids and queue the GPU copies for
    // upstream translation / color buffers into the right concat
    // offsets without a second pass over fs.instances.
    struct InstanceSlotRecord
    {
      uint32_t slot_base;
      uint32_t count;
      uint32_t cmd_index;
      QRhiBuffer* src_translations;
      uint32_t src_translation_offset;
      uint32_t src_translation_stride;
      QRhiBuffer* src_colors;
      uint32_t src_color_offset;
      QRhiBuffer* src_matrices;
      uint32_t src_matrix_offset;
      QRhiBuffer* src_custom;
      uint32_t src_custom_offset;
      bool translations_cpu, colors_cpu, custom_cpu;
    };
    std::vector<InstanceSlotRecord> instanceRecords;

    // Shared per-cmd processor for the fs.draws and fs.instances loops:
    // attribute extraction, slab acquire and per-stream upload, per_draws and
    // per_draw_bounds push, indirect cmd push with firstInstance = slot_cursor,
    // then slot_cursor += instanceCount. Returns the emitted cmd_index, or
    // kCmdSkipped.
    auto emitDraw = [&](
        const ossia::geometry* mesh, uint64_t stable_id,
        const QMatrix4x4& worldTransform,
        const ossia::material_component* materialPtr,
        int materialIndex, uint32_t transform_slot,
        int skinIndex, const ossia::aabb& local_bounds,
        uint32_t instanceCount) -> uint32_t
    {
      if(!mesh || mesh->vertices <= 0 || !m_registry || instanceCount == 0)
      {
        return kCmdSkipped;
      }
      if(stable_id == 0)
      {
        if(!warned_missing_stable_id)
        {
          qWarning() << "ScenePreprocessor::rebuildMDI: draw has no "
                        "stable_id — synthesising from mesh pointer. "
                        "Producer should stamp mesh_primitive::stable_id "
                        "for cache stability.";
          warned_missing_stable_id = true;
        }
        stable_id = (uint64_t)((uintptr_t)mesh)
                    ^ ((uint64_t)mesh->vertices << 32)
                    ^ (uint64_t)mesh->indices;
        if(stable_id == 0)
          stable_id = 1;
      }

      // CPU sources, the hot path for loaded glTF/FBX scenes: located here,
      // read only when their slab is uploaded.
      const auto pos = cpuAttribute(*mesh, ossia::attribute_semantic::position);
      const auto nrm = cpuAttribute(*mesh, ossia::attribute_semantic::normal);
      const auto uv = cpuAttribute(*mesh, ossia::attribute_semantic::texcoord0);
      const auto uv1 = cpuAttribute(*mesh, ossia::attribute_semantic::texcoord1);
      const auto col = cpuAttribute(*mesh, ossia::attribute_semantic::color0);
      const auto tan = cpuAttribute(*mesh, ossia::attribute_semantic::tangent);

      GpuAttrView gpu_pos, gpu_nrm, gpu_uv, gpu_tan, gpu_col, gpu_uv1;
      if(!pos)
        gpu_pos = extractGpuAttribute(*mesh, ossia::attribute_semantic::position);
      if(!nrm)
        gpu_nrm = extractGpuAttribute(*mesh, ossia::attribute_semantic::normal);
      if(!uv)
        gpu_uv = extractGpuAttribute(*mesh, ossia::attribute_semantic::texcoord0);
      if(!tan)
        gpu_tan = extractGpuAttribute(*mesh, ossia::attribute_semantic::tangent);
      if(!uv1)
        gpu_uv1 = extractGpuAttribute(*mesh, ossia::attribute_semantic::texcoord1);
      if(!col)
      {
        // Only float colours can be copied as-is into the float4 stream; a
        // float3 one leaves the alpha of the (1,1,1,1) fallback in place.
        const auto* a = mesh->find(ossia::attribute_semantic::color0);
        using F = ossia::geometry::attribute;
        if(a && (a->format == F::float4 || a->format == F::float3))
        {
          gpu_col = extractGpuAttribute(*mesh, ossia::attribute_semantic::color0);
          if(gpu_col.byte_stride == 0 && a->format == F::float3)
            gpu_col.byte_stride = 12;
        }
      }

      if(!pos && !gpu_pos.buf)
      {
        return kCmdSkipped;
      }

      const auto* cpu_idx = cpuIndices(*mesh);
      GpuAttrView gpu_idx;
      if(mesh->indices > 0)
      {
        if(!cpu_idx)
        {
          const auto indexRules = gpuIndexRules(rhi);
          gpu_idx = extractGpuIndices(*mesh, indexRules);
          if(!gpu_idx.buf)
          {
            if(!m_warnedUint16GpuIndices && extractGpuIndices(*mesh, {}).buf)
            {
              m_warnedUint16GpuIndices = true;
              qWarning() << "Scene Preprocessor: a mesh whose 16-bit indices are in "
                            "a GPU buffer is not drawn on"
                         << rhi.backendName()
                         << "(buffer copies must be 4-byte aligned, and the buffer "
                            "cannot be read by a compute pass); give it 32-bit "
                            "indices";
            }
            return kCmdSkipped;
          }
        }
      }

      const uint32_t drawIndexCount
          = mesh->indices > 0 ? (uint32_t)mesh->indices : (uint32_t)mesh->vertices;
      const int vc = mesh->vertices;

      auto* slab = m_registry->acquireMeshSlab(
          stable_id, (uint32_t)vc, drawIndexCount, current_frame);
      if(!slab)
      {
        m_meshRoomMissing = true;
        return kCmdSkipped;
      }

      m_registry->markMeshSlabSeen(stable_id, current_frame);

      if(slab->freshly_allocated)
      {
        // A CPU source laid out as its stream is uploaded from where it is.
        const auto uploadCpu = [&](Stream stream, const CpuAttrView& src,
                                   int bytesPerVertex, int stride) {
          if(stride == bytesPerVertex && contiguous(src, bytesPerVertex, vc))
          {
            g_vertexBytesRead.fetch_add(
                uint64_t(vc) * stride, std::memory_order_relaxed);
            m_registry->uploadMeshStream(
                res, *slab, stream, src.base, uint32_t(vc) * uint32_t(stride));
            return;
          }
          packCpuAttribute(*mesh, src, bytesPerVertex, stride, scratch);
          m_registry->uploadMeshStream(
              res, *slab, stream, scratch.data(), (uint32_t)scratch.size());
        };
        const auto uploadFill = [&](Stream stream, int stride, const float* value) {
          scratch.assign(std::size_t(vc) * stride, std::byte{});
          if(value)
            for(int v = 0; v < vc; ++v)
              std::memcpy(scratch.data() + std::size_t(v) * stride, value, stride);
          m_registry->uploadMeshStream(
              res, *slab, stream, scratch.data(), (uint32_t)scratch.size());
        };

        // ── Position ── vec3→vec4 padding when CPU-sourced.
        if(pos)
          uploadCpu(Stream::Positions, pos, 12, 16);
        else
          queueSlabCopy(
              MdiAttr::Positions, gpu_pos, 16, vc,
              m_registry->meshSlabOffsetBytes(*slab, Stream::Positions));

        // ── Normals ── vec3→vec4 padding; zero fallback when missing.
        if(nrm)
          uploadCpu(Stream::Normals, nrm, 12, 16);
        else if(gpu_nrm.buf)
          queueSlabCopy(
              MdiAttr::Normals, gpu_nrm, 16, vc,
              m_registry->meshSlabOffsetBytes(*slab, Stream::Normals));
        else
          uploadFill(Stream::Normals, 16, nullptr);

        // ── Texcoords ── vec2; zero fallback when missing.
        if(uv)
          uploadCpu(Stream::Texcoords, uv, 8, 8);
        else if(gpu_uv.buf)
          queueSlabCopy(
              MdiAttr::Texcoords, gpu_uv, 8, vc,
              m_registry->meshSlabOffsetBytes(*slab, Stream::Texcoords));
        else
          uploadFill(Stream::Texcoords, 8, nullptr);

        // ── Tangents ── vec4; (1,0,0,1) fallback.
        if(tan)
          uploadCpu(Stream::Tangents, tan, 16, 16);
        else if(gpu_tan.buf)
          queueSlabCopy(
              MdiAttr::Tangents, gpu_tan, 16, vc,
              m_registry->meshSlabOffsetBytes(*slab, Stream::Tangents));
        else
        {
          const float fb[4] = {1.f, 0.f, 0.f, 1.f};
          uploadFill(Stream::Tangents, 16, fb);
        }

        // ── Colors ── vec4; (1,1,1,1) fallback, which a GPU copy then
        // overwrites.
        if(col)
        {
          uploadCpu(Stream::Colors, col, 16, 16);
        }
        else
        {
          const float fb[4] = {1.f, 1.f, 1.f, 1.f};
          uploadFill(Stream::Colors, 16, fb);
          if(gpu_col.buf)
            queueSlabCopy(
                MdiAttr::Colors, gpu_col, 16, vc,
                m_registry->meshSlabOffsetBytes(*slab, Stream::Colors));
        }

        // ── Texcoords1 ── vec2; zero fallback.
        if(uv1)
          uploadCpu(Stream::Texcoords1, uv1, 8, 8);
        else if(gpu_uv1.buf)
          queueSlabCopy(
              MdiAttr::Texcoords1, gpu_uv1, 8, vc,
              m_registry->meshSlabOffsetBytes(*slab, Stream::Texcoords1));
        else
          uploadFill(Stream::Texcoords1, 8, nullptr);

        // ── Indices ──
        if(cpu_idx)
        {
          packCpuIndices(*mesh, *cpu_idx, indexScratch);
          m_registry->uploadMeshStream(
              res, *slab, Stream::Indices, indexScratch.data(),
              (uint32_t)(indexScratch.size() * 4));
        }
        else if(!gpu_idx.buf)
        {
          indexScratch.resize(std::size_t(vc));
          std::iota(indexScratch.begin(), indexScratch.end(), 0u);
          m_registry->uploadMeshStream(
              res, *slab, Stream::Indices, indexScratch.data(),
              (uint32_t)(indexScratch.size() * 4));
        }
      }
      else
      {
        // A reused slab keeps its CPU-sourced streams, which stable_id pins.
        // A GPU-sourced stream is copied every frame instead, and a rebuild
        // has just emptied the queue, so it has to be queued again from the
        // buffer the mesh names now.
        const auto requeue = [&](MdiAttr attr, Stream stream,
                                 const GpuAttrView& view, int elem_size) {
          if(view.buf)
            queueSlabCopy(
                attr, view, elem_size, vc,
                m_registry->meshSlabOffsetBytes(*slab, stream));
        };
        requeue(MdiAttr::Positions, Stream::Positions, gpu_pos, 16);
        requeue(MdiAttr::Normals, Stream::Normals, gpu_nrm, 16);
        requeue(MdiAttr::Texcoords, Stream::Texcoords, gpu_uv, 8);
        requeue(MdiAttr::Tangents, Stream::Tangents, gpu_tan, 16);
        requeue(MdiAttr::Colors, Stream::Colors, gpu_col, 16);
        requeue(MdiAttr::Texcoords1, Stream::Texcoords1, gpu_uv1, 8);
      }

      // Indices are copied with drawIndexCount, not the vertex count. A uint16
      // source only writes the low half of each uint32 slot, so the slot is
      // zeroed first, on a reused slab too since it may hold a CPU index.
      if(gpu_idx.buf)
      {
        if(gpu_idx.byte_stride == 2)
        {
          scratch.assign(std::size_t(drawIndexCount) * 4, std::byte{});
          m_registry->uploadMeshStream(
              res, *slab, Stream::Indices,
              scratch.data(), (uint32_t)scratch.size());
        }
        queueSlabCopy(
            MdiAttr::Indices, gpu_idx, 4, (int)drawIndexCount,
            m_registry->meshSlabOffsetBytes(*slab, Stream::Indices));
        m_pendingGpuCopies.back().widen
            = gpu_idx.byte_stride == 2
              && widensGpuIndices(rhi.backend(), ossia::index_format::uint16);
      }

      if(m_skinStream && (slab->freshly_allocated || skinStreamCreated))
      {
        packSkinStream(*mesh, skinIndex >= 0, scratch);
        const uint32_t vertexSlot
            = m_registry->meshSlabOffsetBytes(*slab, Stream::Positions)
              / GpuResourceRegistry::kMeshStride[(int)Stream::Positions];
        res.uploadStaticBuffer(
            m_skinStream, vertexSlot * kSkinStride, (quint32)scratch.size(),
            scratch.data());
      }

      // Per-draw GPU record.
      PerDrawGPU pd{};
      packDrawMatrices(pd, worldTransform);
      pd.material_index = arenaSlotForMaterial(materialPtr);
      pd.tag_hash
          = (materialIndex >= 0
             && (std::size_t)materialIndex < materialTagHashes.size())
              ? materialTagHashes[(std::size_t)materialIndex]
              : 0u;
      pd.transform_slot = transform_slot;
      pd.skeleton_offset
          = (skinIndex >= 0
             && (std::size_t)skinIndex < skinJointOffsets.size())
                ? skinJointOffsets[(std::size_t)skinIndex]
                : 0xFFFFFFFFu;
      acc.perDraws.push_back(pd);
      acc.perDrawBounds.push_back(packBounds(local_bounds));

      const uint32_t cmd_index = (uint32_t)acc.indirectCmds.size();
      Acc::IndirectCmd cmd{
          drawIndexCount,
          instanceCount,
          slab->index_slot.offset,
          (int32_t)slab->vertex_slot.offset,
          slot_cursor};
      acc.indirectCmds.push_back(cmd);
      slot_cursor += instanceCount;

      totalVertices += (uint32_t)vc;
      totalIndices += drawIndexCount;
      return cmd_index;
    };

    // flattenScene puts the alpha-blended draws last, so their cmds are one
    // run, published as _blend_draw_cmds for rasters to draw in a pass of
    // their own.
    uint32_t blendCmdFirst = kCmdSkipped;
    uint32_t blendCmdEnd = 0;
    m_drawCmds.assign(fs.draws.size(), kCmdSkipped);
    m_instanceCmds.assign(fs.instances.size(), kCmdSkipped);
    for(std::size_t i = 0; i < fs.draws.size(); ++i)
    {
      const auto& dc = fs.draws[i];
      const uint32_t cmd = emitDraw(
          dc.mesh, dc.stable_id, dc.worldTransform, dc.material.get(),
          dc.materialIndex, dc.transform_slot, dc.skinIndex, dc.local_bounds,
          /*instanceCount=*/1u);
      m_drawCmds[i] = cmd;
      if(cmd != kCmdSkipped && dc.material
         && dc.material->alpha == ossia::alpha_mode::blend)
      {
        blendCmdFirst = std::min(blendCmdFirst, cmd);
        blendCmdEnd = cmd + 1;
      }
    }
    m_mdi.blendCmdFirst = blendCmdFirst == kCmdSkipped ? 0 : blendCmdFirst;
    m_mdi.blendCmdCount
        = blendCmdFirst == kCmdSkipped ? 0 : blendCmdEnd - blendCmdFirst;

    // Number of per_draws entries that the fs.draws loop actually emitted
    // (i.e. after emitDraw's skip predicate). The fast path's diff-upload
    // mirror must be seeded from exactly this prefix — emitDraw can skip
    // draws (slab exhaustion, GPU-backed indices, missing positions) that a
    // naive `vertices > 0` filter would wrongly keep, which would desync the
    // mirror from the GPU per_draws layout.
    const std::size_t meshDrawCount = acc.perDraws.size();

    // fs.instances: one cmd per instance_component, instanceCount = the group's
    // instance count, firstInstance = slot_cursor. Per-instance translations
    // and colors are GPU-copied from the upstream Instancer's buffers at
    // slot_base * stride; draw_ids[slot..] are filled after both loops, once
    // slot_cursor has stopped moving.
    //
    // A group whose buffer handles are still null is skipped for the frame:
    // the upstream Instancer may be mid-rebuild and will be ready next frame.
    for(std::size_t k = 0; k < fs.instances.size(); ++k)
    {
      const auto& inst_draw = fs.instances[k];
      if(!inst_draw.instance)
      {
      }
      const auto& inst = *inst_draw.instance;
      if(!inst.prototype || inst.prototype->primitives.empty())
      {
        continue;
      }
      if(inst.instance_count == 0)
      {
        continue;
      }

      const auto& prim = inst.prototype->primitives[0];
      if(prim.vertex_count == 0)
      {
        continue;
      }

      // Defensive null-handle skip on prototype buffers — happens during
      // model swaps when the new prototype's data hasn't been uploaded
      // yet. The next frame retries.
      bool prototype_buffers_ready = true;
      for(const auto& vb : prim.vertex_buffers)
      {
        if(!vb)
          continue;
        if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&vb->resource))
        {
          if(!gpu->native_handle)
          { prototype_buffers_ready = false; break; }
        }
        else if(auto* cpu = ossia::get_if<ossia::buffer_data>(&vb->resource))
        {
          if(!cpu->data || cpu->byte_size == 0)
          { prototype_buffers_ready = false; break; }
        }
        else
        { prototype_buffers_ready = false; break; }
      }
      if(prim.index_buffer && prototype_buffers_ready)
      {
        const auto& ib = *prim.index_buffer;
        if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&ib.resource))
        {
          if(!gpu->native_handle) prototype_buffers_ready = false;
        }
        else if(auto* cpu = ossia::get_if<ossia::buffer_data>(&ib.resource))
        {
          if(!cpu->data || cpu->byte_size == 0) prototype_buffers_ready = false;
        }
      }
      if(!prototype_buffers_ready)
      {
        continue;
      }

      // Per-instance source buffers — translations may carry vec3 / trs /
      // mat4 layouts; we currently only support `translation` (the
      // shader's per-instance VERTEX_INPUT is vec3). trs / mat4 support
      // is a follow-up.
      QRhiBuffer* srcTranslations = nullptr;
      uint32_t srcTranslationOffset = 0;
      bool translationsCpu = false, colorsCpu = false, customCpu = false;
      uint32_t srcTranslationStride = 16; // CSF emitters pad to vec4.
      // Per-format byte offset of the translation within the source
      // element. For column-major mat4 (64 B), the translation is
      // column 3 at offset 48; vec4 / trs put translation at offset 0.
      uint32_t srcTranslationColumnOffset = 0;
      using TF = ossia::instance_component::transform_format;
      // The bytes the instance copies read from a CPU stream, once packed
      // (vec3 translations are widened to vec4).
      const int64_t count = std::max<int64_t>(inst.instance_count, 0);
      const int64_t transformSpan
          = count
            * (inst.transform_type == TF::trs    ? 40
               : inst.transform_type == TF::mat4 ? 64
                                                 : 16);
      if(inst.instance_transforms)
      {
        // A GPU source whose handle is not there yet: the upstream
        // Instancer is mid-rebuild, retry next frame.
        srcTranslations = instanceSource(
            renderer, res, inst.instance_transforms, srcTranslationOffset,
            inst.transform_type == TF::translation, translationsCpu,
            transformSpan);
        if(!srcTranslations)
          continue;
        switch(inst.transform_type)
        {
          case TF::translation: srcTranslationStride = 16; break;
          case TF::trs:         srcTranslationStride = 40; break;
          case TF::mat4:
            srcTranslationStride = 64;
            srcTranslationColumnOffset = 48;
            break;
        }
      }
      QRhiBuffer* srcMatrices = nullptr;
      uint32_t srcMatrixOffset = 0;
      if(srcTranslations
         && inst.transform_type == ossia::instance_component::transform_format::mat4)
      {
        srcMatrices = srcTranslations;
        srcMatrixOffset = srcTranslationOffset;
      }
      QRhiBuffer* srcCustom = nullptr;
      uint32_t srcCustomOffset = 0;
      if(inst.instance_custom)
        srcCustom = instanceSource(
            renderer, res, inst.instance_custom, srcCustomOffset, false, customCpu,
            count * 16);
      QRhiBuffer* srcColors = nullptr;
      uint32_t srcColorOffset = 0;
      if(inst.instance_colors)
      {
        srcColors = instanceSource(
            renderer, res, inst.instance_colors, srcColorOffset, false, colorsCpu,
            count * 16);
        if(!srcColors)
          continue;
      }

      // Build a transient ossia::geometry from the prototype primitive
      // and feed it into the shared emitDraw closure.
      auto proto_geom = primitiveToGeometry(prim);
      if(!proto_geom)
        continue;

      const uint32_t slot_base = slot_cursor;
      const uint64_t prim_id = resolvePrototypeStableId(
          inst.prototype.get(), prim);

      const uint32_t cmd_index = emitDraw(
          proto_geom.get(), prim_id, inst_draw.worldTransform,
          prim.material.get(), inst_draw.materialIndex,
          inst.raw_slot.size != 0 ? inst.raw_slot.internal_index
                                  : 0xFFFFFFFFu,
          /*skinIndex=*/-1, ossia::aabb{{1.f, 1.f, 1.f}, {-1.f, -1.f, -1.f}},
          inst.instance_count);
      if(cmd_index == kCmdSkipped)
        continue;
      m_instanceCmds[k] = cmd_index;
      {
        auto& flags = acc.perDraws[cmd_index].normal;
        flags[12] = srcMatrices ? 1.f : 0.f;
        flags[13] = srcColors ? 1.f : 0.f;
        flags[14] = srcCustom ? 1.f : 0.f;
      }

      InstanceSlotRecord rec{};
      rec.slot_base = slot_base;
      rec.count = inst.instance_count;
      rec.cmd_index = cmd_index;
      rec.src_translations = srcTranslations;
      rec.src_translation_offset = srcTranslationOffset + srcTranslationColumnOffset;
      rec.src_translation_stride = srcTranslationStride;
      rec.src_colors = srcColors;
      rec.src_color_offset = srcColorOffset;
      rec.src_matrices = srcMatrices;
      rec.src_matrix_offset = srcMatrixOffset;
      rec.src_custom = srcCustom;
      rec.src_custom_offset = srcCustomOffset;
      rec.translations_cpu = translationsCpu;
      rec.colors_cpu = colorsCpu;
      rec.custom_cpu = customCpu;
      instanceRecords.push_back(rec);
    }

    // CPU instance streams no instance group used in this rebuild. The copies
    // queued above only read streams seen here.
    {
      ossia::small_vector<const ossia::buffer_resource*, 8> stale;
      for(auto& [key, streams] : m_cpuInstanceStreams)
      {
        bool any = false;
        for(auto& e : streams.packing)
        {
          if(!e.seen && e.buffer)
          {
            renderer.releaseBuffer(e.buffer);
            e = {};
          }
          any = any || e.buffer;
          e.seen = false;
        }
        if(!any)
          stale.push_back(key);
      }
      for(auto* key : stale)
        m_cpuInstanceStreams.erase(key);
    }

    // GC slabs not seen this frame. Grace = 2 protects against the CB
    // still referencing a culled slab's offset through its indirect-
    // draw-cmds entry from frame N-1.
    m_registry->sweepMeshSlabs(current_frame, kMeshSlabGrace);
    // What this sweep released can be allocated once the grace is over; what
    // was drawn too recently to be released goes in the sweep of that retry.
    if(m_meshRoomMissing && m_meshRoomRetries < kMaxMeshRoomRetries
       && m_registry->expectsMeshRoom(current_frame))
    {
      m_meshRoomRetries++;
      m_meshRoomRetryFrame = renderer.frame + kMeshSlabGrace;
    }

    // Garbage-collect prototype-id map entries that no longer appear in
    // the live scene. Keeps the map bounded across long sessions where
    // Instancer prototypes get swapped (Box.gltf → Duck.gltf etc).
    {
      ossia::hash_set<const ossia::mesh_component*> live_protos;
      live_protos.reserve(fs.instances.size());
      for(const auto& id : fs.instances)
      {
        if(id.instance && id.instance->prototype)
          live_protos.insert(id.instance->prototype.get());
      }
      for(auto it = m_protoStableIds.begin(); it != m_protoStableIds.end();)
      {
        if(live_protos.find(it->first) == live_protos.end())
          it = m_protoStableIds.erase(it);
        else
          ++it;
      }
    }

    m_mdi.totalVertices = totalVertices;
    m_mdi.totalIndices = totalIndices;
    m_mdi.drawCount = (uint32_t)acc.indirectCmds.size();
    m_mdi.instanceCmdCount = (uint32_t)instanceRecords.size();
    m_lastDrawCount = std::max(m_lastDrawCount, acc.indirectCmds.size());
    m_instSlotsUsed = slot_cursor;

    // drawCount == 0: procedural-only consumers (skybox, fullscreen-triangle
    // effects) still need the scene-wide aux table, and `camera` rides on the
    // geometry, so build a 0-vertex carrier mesh exposing the full auxiliary
    // list. Mesh-consuming nodes see vertices == 0 and skip their draw. The
    // uploads below are gated on non-empty sources; binding extents fall back
    // to one element so RHI accepts them.

    const int64_t pdBytes = std::max<int64_t>(
        sizeof(PerDrawGPU),
        (int64_t)acc.perDraws.size() * sizeof(PerDrawGPU));
    const int64_t icBytes = std::max<int64_t>(
        sizeof(Acc::IndirectCmd),
        (int64_t)acc.indirectCmds.size() * sizeof(Acc::IndirectCmd));
    const int64_t pdbBytes
        = (int64_t)acc.perDrawBounds.size() * sizeof(PerDrawBoundsGPU);

    // Grow-only for the preprocessor-owned small SSBOs; the arena streams are
    // the registry's to size. On realloc, drop the
    // diff-upload mirror so the next diffUpload treats the new buffer as empty
    // -- see growBuf's prefix-staleness note.
    using UF = QRhiBuffer::UsageFlags;
    if(growBuf(renderer, res,m_mdi.per_draws, m_mdi.perDrawsCap, pdBytes,
               QRhiBuffer::StorageBuffer,
               "ScenePreprocessor::mdi.per_draws"))
      m_cachedPerDraws.clear();
    if(growBuf(renderer, res,m_mdi.per_draw_bounds, m_mdi.perDrawBoundsCap, pdbBytes,
               QRhiBuffer::StorageBuffer,
               "ScenePreprocessor::mdi.per_draw_bounds"))
      m_cachedPerDrawBounds.clear();
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    growBuf(renderer, res,m_mdi.indirect_draw_cmds, m_mdi.indirectCap, icBytes,
            UF(QRhiBuffer::StorageBuffer | QRhiBuffer::IndirectBuffer),
            "ScenePreprocessor::mdi.indirect_draw_cmds");
#else
    growBuf(renderer, res,m_mdi.indirect_draw_cmds, m_mdi.indirectCap, icBytes,
            QRhiBuffer::StorageBuffer,
            "ScenePreprocessor::mdi.indirect_draw_cmds");
#endif

    // Gate uploads on non-empty sources: when drawCount==0 the carrier
    // mesh path keeps the buffers at their element-size minimums (already
    // grown by growBuf above) and skips the upload. Procedural consumers
    // never read these slots; mesh consumers don't draw, so contents are
    // irrelevant.
    if(!acc.perDraws.empty())
      res.uploadStaticBuffer(
          m_mdi.per_draws, 0,
          (int64_t)acc.perDraws.size() * sizeof(PerDrawGPU),
          acc.perDraws.data());
    if(!acc.indirectCmds.empty())
      res.uploadStaticBuffer(
          m_mdi.indirect_draw_cmds, 0,
          (int64_t)acc.indirectCmds.size() * sizeof(Acc::IndirectCmd),
          acc.indirectCmds.data());
    if(pdbBytes > 0)
      res.uploadStaticBuffer(
          m_mdi.per_draw_bounds, 0, pdbBytes, acc.perDrawBounds.data());

    // Seed the diff-upload mirrors from the ACTUALLY-EMITTED set
    // (acc.perDraws / acc.perDrawBounds). Seeding from `freshPerDraws` (filtered
    // only by vertices>0) would diverge whenever emitDraw skipped a draw,
    // making diffUpload write a neighbour's model matrix into the wrong slot.
    // The fast path compares the fs.draws prefix, and is not taken while
    // instance-group cmds follow it: per_draw_bounds is mirrored for it alone.
    m_cachedPerDraws.assign(acc.perDraws.begin(), acc.perDraws.end());
    m_cachedPerDrawBounds.assign(
        acc.perDrawBounds.begin(),
        acc.perDrawBounds.begin() + (std::ptrdiff_t)meshDrawCount);

    // ── Per-instance concat buffers (unified MDI) ───────────────────────
    //
    // Two arrays sized to slot_cursor: draw_ids[k] is the cmd index owning
    // slot k; attribs[k] is a 32-byte slot holding the vec4 translation then
    // the vec4 color, identity for regular cmd slots and GPU-copied
    // per-particle values for instance-group slots.
    //
    // Layout invariant: a regular fs.draws cmd at acc index i lands at slot i
    // (instanceCount == 1); instance groups follow contiguously, with the
    // per-group bookkeeping in instanceRecords. The shader reads draw_id as a
    // per-instance VERTEX_INPUT and indexes per_draws[draw_id], which works on
    // both the indirect and the CPU-fallback path because firstInstance is the
    // only state involved.
    m_instSlot = kCompactInstSlot;
    for(const auto& rec : instanceRecords)
      if(rec.src_matrices || rec.src_custom)
        m_instSlot = kFullInstSlot;
    const int kInstSlotStride = m_instSlot.stride;

    if(slot_cursor > 0)
    {
      const int64_t drawIdsBytes = (int64_t)slot_cursor * 4;
      const int64_t attribsBytes = (int64_t)slot_cursor * kInstSlotStride;

      // m_instDrawIds is diff-uploaded against m_cachedInstDrawIds, so the
      // mirror MUST be cleared on realloc: an Instancer with one prototype
      // writes the same draw_id into every slot, cached and fresh match for the
      // whole prefix, and diffUpload's equal-runs branch would leave the new
      // buffer's prefix as uninitialised driver memory. Translations and colors
      // are fully GPU-copied and do not need it.
      if(growBuf(renderer, res,m_instDrawIds, m_instDrawIdsCap, drawIdsBytes,
                 UF(QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer),
                 "ScenePreprocessor::inst.draw_ids"))
        m_cachedInstDrawIds.clear();
      growBuf(renderer, res,m_instAttribs, m_instAttribsCap, attribsBytes,
              UF(QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer),
              "ScenePreprocessor::inst.attribs");

      // Build the full draw_ids vector. For a regular fs.draws cmd at
      // acc index i: draw_ids[i] = i. For instance group records: the
      // group's slot range gets cmd_index repeated `count` times.
      // Diff-uploaded via the m_cachedInstDrawIds mirror so steady-state
      // frames touch zero bytes when the topology is unchanged.
      std::vector<uint32_t> fresh_draw_ids(slot_cursor, 0u);
      // Regular cmds: each occupies one slot at acc index = slot index.
      const std::size_t n_regular_cmds
          = acc.indirectCmds.size() - instanceRecords.size();
      for(std::size_t i = 0; i < n_regular_cmds; ++i)
        fresh_draw_ids[i] = (uint32_t)i;
      for(const auto& rec : instanceRecords)
      {
        for(uint32_t k = 0; k < rec.count; ++k)
          fresh_draw_ids[rec.slot_base + k] = rec.cmd_index;
      }
      diffUpload(res, m_instDrawIds, m_cachedInstDrawIds, fresh_draw_ids);

      // Regular-slot identity values for translations + colors, written as
      // whole interleaved slots: zero translation then white color. Instance
      // group slots (offset >= n_regular_cmds * kInstSlotStride) are filled by
      // the GPU copies below — uploadStaticBuffer here covers ONLY the
      // regular range so we don't stomp the GPU-copied data. Instance
      // group slot ranges that overlap stale content from a previous
      // frame are overwritten by the per-frame GPU copy.
      //
      // The growBuf above is the one write in this batch that DOES overlap
      // the GPU-copied ranges: on a (re)allocation it zero-clears the whole
      // new capacity, which is necessary (Vulkan hands back uninitialised
      // device memory) and cannot be narrowed here, since only the copies
      // that follow know which slots they will cover. That overlap is a
      // transfer-after-transfer hazard, resolved by the source scope of
      // issuePendingGpuCopies' batch barrier, not by dropping a write.
      if(n_regular_cmds > 0)
      {
        const std::size_t slotFloats = (std::size_t)kInstSlotStride / 4;
        const std::size_t colorFloat = (std::size_t)m_instSlot.color / 4;
        std::vector<float> regular_slots(n_regular_cmds * slotFloats, 0.f);
        for(std::size_t i = 0; i < n_regular_cmds; ++i)
          for(std::size_t c = 0; c < 4; ++c)
            regular_slots[i * slotFloats + colorFloat + c] = 1.f;
        res.uploadStaticBuffer(
            m_instAttribs, 0,
            (quint32)(n_regular_cmds * kInstSlotStride),
            regular_slots.data());
      }

      // Queue GPU copies for instance groups: `count` instances from the
      // upstream Instancer's source buffer into the concat array at
      // slot_base * stride. src_translation_offset is biased per source format
      // so each strided slice lands on the translation bytes:
      //  - translation (vec4): bytes [0..15].
      //  - trs (vec3 T + ...): bytes [0..15]; the shader binds vec3 from
      //    offset 0, so the stray R bytes are never sampled.
      //  - mat4 (col-major):   bytes [48..63], column 3.
      //
      // The destination slot is 32 bytes wide and the element is 16, so both
      // of these are strided writes even when the source is tight: every copy
      // lands on its half of the interleaved slot and must step over the
      // other half.
      auto queueInstanceCopy = [&](
          QRhiBuffer* src, uint32_t srcOffset, uint32_t srcStride,
          QRhiBuffer* dst, uint32_t dstOffset, uint32_t dstStride,
          uint32_t count, uint32_t elemSize, bool once)
      {
        if(!src || !dst || count == 0)
          return;
        PendingGpuCopy op;
        op.attr = MdiAttr::Positions;  // unused when dst is set explicitly
        op.src = src;
        op.dst = dst;
        op.src_offset = (int)srcOffset;
        op.dst_offset = (int)dstOffset;
        op.vertex_count = (int)count;
        op.src_stride = (int)srcStride;
        op.dst_stride = (int)dstStride;
        op.element_size = (int)elemSize;
        const bool tight
            = (op.src_stride == 0 || op.src_stride == op.element_size)
              && (op.dst_stride == 0 || op.dst_stride == op.element_size);
        op.size = tight ? op.vertex_count * op.element_size : op.element_size;
        op.once = once;
        m_pendingGpuCopies.push_back(op);
      };
      for(const auto& rec : instanceRecords)
      {
        // Translation: copy 12 bytes per instance into the leading
        // bytes of each slot's translation half. The half's trailing 4 bytes
        // remain garbage / leftover (identity uploads only cover the
        // regular range above) — the shader binds vec3 from offset 0
        // so the trailing pad is never sampled.
        if(rec.src_translations)
        {
          queueInstanceCopy(
              rec.src_translations, rec.src_translation_offset,
              rec.src_translation_stride,
              m_instAttribs,
              rec.slot_base * kInstSlotStride + m_instSlot.translation,
              kInstSlotStride, rec.count,
              /*elemSize=*/16, rec.translations_cpu);
        }
        if(rec.src_colors)
        {
          queueInstanceCopy(
              rec.src_colors, rec.src_color_offset, /*srcStride=*/16,
              m_instAttribs,
              rec.slot_base * kInstSlotStride + m_instSlot.color,
              kInstSlotStride, rec.count,
              /*elemSize=*/16, rec.colors_cpu);
        }
        if(rec.src_matrices && kInstSlotStride == kFullInstSlot.stride)
        {
          for(int col = 0; col < 3; ++col)
            queueInstanceCopy(
                rec.src_matrices, rec.src_matrix_offset + col * 16, /*srcStride=*/64,
                m_instAttribs,
                rec.slot_base * kInstSlotStride + m_instSlot.matrix + col * 16,
                kInstSlotStride, rec.count,
                /*elemSize=*/16, rec.translations_cpu);
        }
        if(rec.src_custom && kInstSlotStride == kFullInstSlot.stride)
        {
          queueInstanceCopy(
              rec.src_custom, rec.src_custom_offset, /*srcStride=*/16,
              m_instAttribs,
              rec.slot_base * kInstSlotStride + m_instSlot.custom,
              kInstSlotStride, rec.count,
              /*elemSize=*/16, rec.custom_cpu);
        }
      }
    }

    // Build the output geometry referencing the arena stream buffers
    // (pointer-stable across frames and scene churn).
    ossia::geometry g;
    auto wrapGpu = [](QRhiBuffer* b, int64_t size) {
      ossia::geometry::gpu_buffer gb;
      gb.handle = b;
      gb.byte_size = size;
      return ossia::geometry::buffer{.data = gb, .dirty = true};
    };

    // The "byte_size" on each gpu_buffer is the binding extent
    // downstream consumers use when constructing their MeshBuffer
    // BufferViews. Using the arena's full capacity (stable across
    // frames) keeps downstream pointer identity + extent identical
    // frame-over-frame — the per-draw `baseVertex` in
    // indirect_draw_cmds addresses into this range.
    const int64_t posCapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Positions];
    const int64_t nrmCapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Normals];
    const int64_t uvCapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Texcoords];
    const int64_t tanCapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Tangents];
    const int64_t colCapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Colors];
    const int64_t uv1CapBytes
        = (int64_t)GpuResourceRegistry::kMeshCapBytes[(int)Stream::Texcoords1];
    // The indices' buffer is replaced when the meshes need a larger one:
    // update() publishes again when it is not this one any more.
    const int64_t idxCapBytes = m_registry->meshStreamCapacityBytes(Stream::Indices);
    m_publishedIndexBuffer = indexStreamId();

    // Buffer slot order is wired through to the index-buffer slot
    // below — keep buffers 0..5 as the six vertex streams, slot 6 as
    // the index buffer. Adding/reordering here REQUIRES updating
    // g.index.buffer at the end of this block.
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Positions), posCapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Normals), nrmCapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Texcoords), uvCapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Tangents), tanCapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Colors), colCapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Texcoords1), uv1CapBytes));
    g.buffers.push_back(wrapGpu(
        m_registry->meshStreamBuffer(Stream::Indices), idxCapBytes));

    // MDI uses a 16-byte stride for position and normal even though the shader
    // binding format is float3: GPU-resident vertex sources emit vec3 inside a
    // 16-byte-aligned slot under std430/std140, so matching the stride turns a
    // per-vertex strided copy loop into a single blit. Costs 33 % extra memory
    // on pos/nrm only.
    ossia::geometry::binding bPos{}; bPos.byte_stride = 16; bPos.classification = ossia::geometry::binding::per_vertex;
    ossia::geometry::binding bNrm{}; bNrm.byte_stride = 16; bNrm.classification = ossia::geometry::binding::per_vertex;
    ossia::geometry::binding bUv{};  bUv.byte_stride  = 8;  bUv.classification  = ossia::geometry::binding::per_vertex;
    ossia::geometry::binding bTan{}; bTan.byte_stride = 16; bTan.classification = ossia::geometry::binding::per_vertex;
    ossia::geometry::binding bCol{}; bCol.byte_stride = 16; bCol.classification = ossia::geometry::binding::per_vertex;
    ossia::geometry::binding bUv1{}; bUv1.byte_stride = 8;  bUv1.classification = ossia::geometry::binding::per_vertex;
    g.bindings.push_back(bPos);
    g.bindings.push_back(bNrm);
    g.bindings.push_back(bUv);
    g.bindings.push_back(bTan);
    g.bindings.push_back(bCol);
    g.bindings.push_back(bUv1);

    // `input` is both the type and the vector member on geometry; use the
    // elaborated `struct` tag to disambiguate in this scope.
    using GeomInput = struct ossia::geometry::input;
    g.input.push_back(GeomInput{.buffer = 0, .byte_offset = 0});
    g.input.push_back(GeomInput{.buffer = 1, .byte_offset = 0});
    g.input.push_back(GeomInput{.buffer = 2, .byte_offset = 0});
    g.input.push_back(GeomInput{.buffer = 3, .byte_offset = 0});
    g.input.push_back(GeomInput{.buffer = 4, .byte_offset = 0});
    g.input.push_back(GeomInput{.buffer = 5, .byte_offset = 0});

    auto pushAttr = [&](ossia::attribute_semantic sem, int binding,
                        decltype(ossia::geometry::attribute::format) fmt,
                        int byte_offset = 0) {
      ossia::geometry::attribute a{};
      a.binding = binding;
      a.byte_offset = byte_offset;
      a.format = fmt;
      a.semantic = sem;
      g.attributes.push_back(a);
    };
    pushAttr(ossia::attribute_semantic::position,  0, ossia::geometry::attribute::float3);
    pushAttr(ossia::attribute_semantic::normal,    1, ossia::geometry::attribute::float3);
    pushAttr(ossia::attribute_semantic::texcoord0, 2, ossia::geometry::attribute::float2);
    pushAttr(ossia::attribute_semantic::tangent,   3, ossia::geometry::attribute::float4);
    pushAttr(ossia::attribute_semantic::color0,    4, ossia::geometry::attribute::float4);
    pushAttr(ossia::attribute_semantic::texcoord1, 5, ossia::geometry::attribute::float2);

    // ── Per-instance vertex bindings (unified MDI) ──────────────────────
    //
    // Two PerInstance step_rate=1 bindings. Each indirect cmd sets
    // firstInstance to its own slot offset, so they address the right slice of
    // each concat buffer on both the indirect and the CPU-fallback path.
    //
    // Translation and color share the first of them: they are both
    // per-instance vec4s stepping at the same rate, and the six bindings
    // above plus three of their own would be nine — one more than
    // QD3D11CommandBuffer::MAX_VERTEX_BUFFER_BINDING_COUNT, which Qt's D3D11
    // backend silently clamps to (qrhid3d11.cpp, "Too many vertex buffer
    // bindings"). Interleaved they are eight, and a shader reading every
    // stream this geometry publishes fits.
    //
    // Buffer slot order in g.buffers: 0..5 per-vertex streams
    // (pos/nrm/uv0/tan/col/uv1), 6 index, 7 inst_attribs, 8 inst_draw_ids.
    // Inserting a slot here shifts every subsequent aux index; the auxiliary
    // section computes its own base from g.buffers.size().
    if(slot_cursor > 0 && m_instAttribs && m_instDrawIds)
    {
      // Index buffer must come before per-instance buffers since
      // g.index.buffer is hard-coded to slot 6 below; per-instance
      // buffers occupy slots 7 and 8.
      g.buffers.push_back(wrapGpu(
          m_instAttribs, (int64_t)slot_cursor * kInstSlotStride));
      g.buffers.push_back(wrapGpu(
          m_instDrawIds, (int64_t)slot_cursor * 4));

      ossia::geometry::binding bInst{};
      bInst.byte_stride = kInstSlotStride;
      bInst.classification = ossia::geometry::binding::per_instance;
      bInst.step_rate = 1;
      const int instBindIdx = (int)g.bindings.size();
      g.bindings.push_back(bInst);

      ossia::geometry::binding bInstD{};
      bInstD.byte_stride = 4;
      bInstD.classification = ossia::geometry::binding::per_instance;
      bInstD.step_rate = 1;
      const int instDBindIdx = (int)g.bindings.size();
      g.bindings.push_back(bInstD);

      g.input.push_back(GeomInput{.buffer = 7, .byte_offset = 0});
      g.input.push_back(GeomInput{.buffer = 8, .byte_offset = 0});

      // Translation reuses the `translation` semantic; no per-vertex
      // translation exists, so there is no collision. Color uses the
      // `instance_color0` semantic, added to libossia to avoid colliding with
      // per-vertex `color0` in findGeometryAttribute. draw_id uses the
      // uint-typed `instance_draw_id`.
      pushAttr(ossia::attribute_semantic::translation,
               instBindIdx, ossia::geometry::attribute::float3,
               m_instSlot.translation);
      pushAttr(ossia::attribute_semantic::instance_color0,
               instBindIdx, ossia::geometry::attribute::float4,
               m_instSlot.color);
      pushAttr(ossia::attribute_semantic::instance_custom0,
               instBindIdx, ossia::geometry::attribute::float4,
               m_instSlot.custom);
      for(int col = 0; col < 3; ++col)
      {
        ossia::geometry::attribute a{};
        a.binding = instBindIdx;
        a.byte_offset = m_instSlot.matrix + (m_instSlot.stride == kFullInstSlot.stride ? col * 16 : 0);
        a.format = ossia::geometry::attribute::float4;
        a.semantic = ossia::attribute_semantic::custom;
        a.name = "inst_matrix" + std::to_string(col);
        g.attributes.push_back(a);
      }
      pushAttr(ossia::attribute_semantic::instance_draw_id,
               instDBindIdx, ossia::geometry::attribute::uint1);
    }

    if(m_skinStream)
    {
      const int skinBuf = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(m_skinStream, skinStreamCapacity()));
      ossia::geometry::binding bSkin{};
      bSkin.byte_stride = kSkinStride;
      bSkin.classification = ossia::geometry::binding::per_vertex;
      const int skinBindIdx = (int)g.bindings.size();
      g.bindings.push_back(bSkin);
      g.input.push_back(GeomInput{.buffer = skinBuf, .byte_offset = 0});
      pushAttr(
          ossia::attribute_semantic::joints0, skinBindIdx,
          ossia::geometry::attribute::uint4, 0);
      pushAttr(
          ossia::attribute_semantic::weights0, skinBindIdx,
          ossia::geometry::attribute::half4, 16);
    }

    g.vertices  = (int)m_mdi.totalVertices;
    g.indices   = (int)m_mdi.totalIndices;
    g.instances = 1;
    g.topology  = ossia::geometry::triangles;
    // glTF doubleSided: pipeline culling is off for the MDI batch and culling
    // is per-fragment, driven by each material's feature_mask. Single-sided
    // materials discard !gl_FrontFacing fragments (equivalent to CULL_BACK);
    // double-sided ones keep both and flip the normal on back faces. Splitting
    // the batch by cull mode would multiply the draw count and lose most of the
    // indirect-draw benefit.
    g.cull_mode = ossia::geometry::none;
    g.front_face = ossia::geometry::counter_clockwise;

    g.index.buffer = 6;  // Slot order: pos=0, nrm=1, uv=2, tan=3, col=4, uv1=5, idx=6.
    g.index.byte_offset = 0;
    g.index.format = decltype(g.index)::uint32;

    // filter_tag / filter_material_index are per-geometry metadata for
    // mesh-level filters. One geometry spans many materials here, so no single
    // value is meaningful: stamp 0 and let those filters keep or drop the whole
    // batch. Per-draw filtering belongs to a CSF filter consuming
    // indirect_draw_cmds + per_draws.
    g.filter_tag = 0;
    g.filter_material_index = 0;

    // Attach scene-wide auxiliaries. Shaders pick these up by NAME via
    // try_bind_from_geometry, so there's no need for downstream nodes to
    // wire every SSBO/UBO manually — the geometry cable already carries
    // scene lights / materials / per-draws / indirect / counts / camera
    // / env. The names here MUST match the shader's `INPUTS[].NAME`.
    const int baseBuf = (int)g.buffers.size();
    // scene_lights → RawLight arena directly. Every classic_pbr_*.frag's
    // Light struct matches the arena layout and the light loop reads
    // scene_lights.entries[scene_light_indices.data[i]], composing
    // world-space direction from world_transforms[transform_slot].
    {
      auto* lightArena
          = renderer.registry().buffer(GpuResourceRegistry::Arena::RawLight);
      const int64_t lightArenaBytes
          = (int64_t)renderer.registry().arenaSlotStride(
                GpuResourceRegistry::Arena::RawLight)
            * (int64_t)renderer.registry().arenaSlotCount(
                GpuResourceRegistry::Arena::RawLight);
      g.buffers.push_back(wrapGpu(lightArena, lightArenaBytes));
    }
    // scene_materials binding points at the Material arena directly.
    // Shader indexes entries[material_index] where material_index is
    // the arena slot index (stamped in PerDrawGPU above) and the SSBO
    // stride matches sizeof(MaterialGPU) = 80B.
    {
      auto* matArena
          = renderer.registry().buffer(GpuResourceRegistry::Arena::Material);
      const int64_t matArenaBytes
          = (int64_t)renderer.registry().arenaSlotStride(
                GpuResourceRegistry::Arena::Material)
            * (int64_t)renderer.registry().arenaSlotCount(
                GpuResourceRegistry::Arena::Material);
      g.buffers.push_back(wrapGpu(matArena, matArenaBytes));
    }
    g.buffers.push_back(wrapGpu(m_materialsExtBuffer, m_materialsExtCap));
    g.buffers.push_back(wrapGpu(m_mdi.per_draws,          pdBytes));
    g.buffers.push_back(wrapGpu(m_mdi.indirect_draw_cmds, icBytes));
    g.buffers.push_back(wrapGpu(m_sceneCountsBuffer, sizeof(SceneCountsUBO)));
    // The wrappers name one CameraUBOData; the `camera` / `camera_prev`
    // auxiliaries below carry the extent of every packed camera
    // (cameraAuxByteSize), which consumers bind, so a multiview shader can index
    // camera.data[VIEW_INDEX]. Slot 0 is the active camera (packAndUploadCameras).
    g.buffers.push_back(wrapGpu(m_camerasBuffer, sizeof(CameraUBOData)));
    g.buffers.push_back(wrapGpu(m_camerasPrevBuffer, sizeof(CameraUBOData)));
    // Env UBO: the preprocessor-owned buffer. merge_scenes composes the
    // merged scene_environment field by field from every contributing loader,
    // so no single producer's slot holds the result.
    g.buffers.push_back(wrapGpu(m_envBuffer, sizeof(EnvParamsUBO)));
    // World transforms — arena-slot-indexed. Consumer
    // shaders read world_transforms.data[slot_index] for any light /
    // particle / compute pass that needs slot-addressable world-space
    // composition. Preprocessor-private so multi-filter pipelines don't
    // stomp each other.
    g.buffers.push_back(wrapGpu(
        m_worldTransformsBuffer, m_worldTransformsCap));
    // Previous-frame snapshot of the same layout; consumer shaders
    // declare an AUXILIARY / storage input named `world_transforms_prev`
    // to read it for motion vectors, TAA, reprojection, etc.
    g.buffers.push_back(wrapGpu(
        m_worldTransformsPrevBuffer, m_worldTransformsCap));
    // scene_light_indices — compact list of RawLight arena slot indices
    // for the scene's live lights. Shader iterates
    // 0..scene_counts.light_count, reads
    // scene_lights.entries[scene_light_indices.data[i]].
    g.buffers.push_back(wrapGpu(
        m_lightIndicesBuffer, m_lightIndicesCap));

    {
      const int64_t lightArenaBytes
          = (int64_t)renderer.registry().arenaSlotStride(
                GpuResourceRegistry::Arena::RawLight)
            * (int64_t)renderer.registry().arenaSlotCount(
                GpuResourceRegistry::Arena::RawLight);
      g.auxiliary.push_back({
          .name = "scene_lights", .buffer = baseBuf,
          .byte_offset = 0,
          .byte_size = lightArenaBytes});
    }
    {
      const int64_t matArenaBytes
          = (int64_t)renderer.registry().arenaSlotStride(
                GpuResourceRegistry::Arena::Material)
            * (int64_t)renderer.registry().arenaSlotCount(
                GpuResourceRegistry::Arena::Material);
      g.auxiliary.push_back({
          .name = "scene_materials", .buffer = baseBuf + 1,
          .byte_offset = 0,
          .byte_size = matArenaBytes});
    }
    // Parallel to scene_materials: same element count, same indexing.
    // OpenPBR-grade shaders bind this as a second SSBO and read it with the
    // same material_index. byte_size is the full buffer capacity, sized in
    // update() to (max_arena_slot + 1) * sizeof(MaterialExtensionsGPU), because
    // the shader indexes by arena slot.
    g.auxiliary.push_back({
        .name = "scene_materials_ext", .buffer = baseBuf + 2,
        .byte_offset = 0,
        .byte_size = m_materialsExtCap});
    g.auxiliary.push_back({
        .name = "per_draws", .buffer = baseBuf + 3,
        .byte_offset = 0, .byte_size = pdBytes});
    g.auxiliary.push_back({
        .name = "indirect_draw_cmds", .buffer = baseBuf + 4,
        .byte_offset = 0, .byte_size = icBytes});
    // The range of indirect_draw_cmds holding the alpha-blended draws. A
    // raster that blends and writes depth draws them last, without depth
    // write, so blended surfaces that intersect or nest show through each
    // other.
    if(m_mdi.blendCmdCount > 0)
    {
      g.auxiliary.push_back({
          .name = "_blend_draw_cmds", .buffer = baseBuf + 4,
          .byte_offset = (int64_t)m_mdi.blendCmdFirst * (int64_t)sizeof(Acc::IndirectCmd),
          .byte_size = (int64_t)m_mdi.blendCmdCount * (int64_t)sizeof(Acc::IndirectCmd)});
    }
    g.auxiliary.push_back({
        .name = "scene_counts", .buffer = baseBuf + 5,
        .byte_offset = 0, .byte_size = (int64_t)sizeof(SceneCountsUBO)});
    g.auxiliary.push_back({
        .name = "camera", .buffer = baseBuf + 6,
        .byte_offset = 0,
        .byte_size = cameraAuxByteSize(m_cachedCameras.size())});
    g.auxiliary.push_back({
        .name = "camera_prev", .buffer = baseBuf + 7,
        .byte_offset = 0,
        .byte_size = cameraAuxByteSize(m_cachedCameras.size())});
    m_publishedCameraCount = m_cachedCameras.size();
    g.auxiliary.push_back({
        .name = "env", .buffer = baseBuf + 8,
        .byte_offset = 0,
        .byte_size = (int64_t)sizeof(EnvParamsUBO)});
    g.auxiliary.push_back({
        .name = "world_transforms", .buffer = baseBuf + 9,
        .byte_offset = 0,
        .byte_size = m_worldTransformsCap});
    // Previous-frame snapshot for motion-vector / TAA / reprojection
    // shaders. Snapshot is produced in runInitialPasses via a single
    // GPU-side copyBuffer; the per-slot writes for the same frame
    // are deferred from update() into the next resource-update batch
    // so the copy reads the still-frame-N-1 contents of current.
    g.auxiliary.push_back({
        .name = "world_transforms_prev", .buffer = baseBuf + 10,
        .byte_offset = 0,
        .byte_size = m_worldTransformsCap});
    g.auxiliary.push_back({
        .name = "scene_light_indices", .buffer = baseBuf + 11,
        .byte_offset = 0,
        .byte_size = m_lightIndicesCap});

    if(m_jointMatricesBuffer)
    {
      const int buf_idx = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(m_jointMatricesBuffer, m_jointMatricesCap));
      g.auxiliary.push_back({
          .name = "joint_matrices", .buffer = buf_idx,
          .byte_offset = 0,
          .byte_size = m_jointMatricesCap});
    }

    // KHR_texture_transform: per-material per-channel UV transforms.
    // Parallel to scene_materials, indexed by material_index. Identity
    // transforms for materials without the extension — zero shader cost.
    {
      const int buf_idx = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(
          m_materialUVTransformsBuffer, m_materialUVTransformsCap));
      g.auxiliary.push_back({
          .name = "scene_material_uv_xforms", .buffer = buf_idx,
          .byte_offset = 0,
          .byte_size = m_materialUVTransformsCap});
    }
    {
      const int buf_idx = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(m_materialWrapBuffer, m_materialWrapCap));
      g.auxiliary.push_back({
          .name = "scene_material_wrap", .buffer = buf_idx,
          .byte_offset = 0,
          .byte_size = m_materialWrapCap});
    }

    // per_draw_bounds — sidecar to per_draws, one local-space AABB per
    // draw (std430 2×vec4 = 32 B). GPU culling shaders read it together with
    // per_draws[i].model to frustum-test each draw and rewrite
    // indirect_draw_cmds[i] with indexCount=0 when culled.
    {
      const int buf_idx = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(m_mdi.per_draw_bounds, pdbBytes));
      g.auxiliary.push_back({
          .name = "per_draw_bounds", .buffer = buf_idx,
          .byte_offset = 0, .byte_size = pdbBytes});
    }

    // shadow_cascades UBO, 560 B std140, populated from
    // scene_state.shadow_cascades. Always published: cascade_count == 0 tells
    // consumers to skip shadow sampling.
    if(m_shadowCascadesBuffer)
    {
      const int buf_idx = (int)g.buffers.size();
      g.buffers.push_back(wrapGpu(
          m_shadowCascadesBuffer, (int64_t)sizeof(ShadowCascadesUBO)));
      g.auxiliary.push_back({
          .name = "shadow_cascades", .buffer = buf_idx,
          .byte_offset = 0,
          .byte_size = (int64_t)sizeof(ShadowCascadesUBO)});
    }

    // Attach per-channel material texture arrays + skybox as auxiliary
    // textures. Consumer shaders (classic_pbr_textured / classic_pbr_ibl /
    // classic_pbr_full) pick them up by NAME through the same
    // try_bind_texture_from_geometry mechanism as the buffer auxes above —
    // no manual cable required. Null handles are filtered out so a shader
    // missing a given channel falls back to its own sampler (emptyTexture).
    appendTextureAuxes(g);

    // Loader-emitted scene_data: each named buffer is published as an
    // auxiliary of that name, which shaders bind by AUXILIARY / INPUTS name.
    // A GPU handle is borrowed; CPU bytes are uploaded into a buffer owned
    // here, reused across rebuilds while it is big enough. They were
    // collected by flattenScene and never published (shader board P37).
    // InjectBuffer below still wins on a name collision.
    {
      std::vector<SceneDataBinding> next;
      next.reserve(fs.scene_data.size());
      for(const auto& sd : fs.scene_data)
      {
        if(!sd || sd->name.empty() || !sd->data)
          continue;
        SceneDataBinding b;
        b.name = sd->name;
        if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&sd->data->resource))
        {
          if(!gpu->valid() || gpu->byte_size <= 0)
            continue;
          b.buffer = static_cast<QRhiBuffer*>(gpu->native_handle);
          b.byte_offset = gpu->byte_offset;
          b.byte_size = gpu->byte_size;
        }
        else if(auto* cpu = ossia::get_if<ossia::buffer_data>(&sd->data->resource))
        {
          if(!cpu->data || cpu->byte_size <= 0)
            continue;
          b.byte_size = cpu->byte_size;
          b.uniform = cpu->usage_hint == ossia::buffer_data::usage::uniform_buffer;
          b.owned = true;
          // Reuse last rebuild's buffer of that name when it is big enough.
          auto old = std::find_if(
              m_sceneDataBuffers.begin(), m_sceneDataBuffers.end(), [&](const auto& o) {
            return o.owned && o.buffer && o.name == b.name && o.uniform == b.uniform
                   && (int64_t)o.buffer->size() >= b.byte_size;
          });
          if(old != m_sceneDataBuffers.end())
          {
            b.buffer = std::exchange(old->buffer, nullptr);
          }
          else
          {
            auto& rhi = *renderer.state.rhi;
            b.buffer = b.uniform
                           ? rhi.newBuffer(
                                 QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                 (quint32)b.byte_size)
                           : rhi.newBuffer(
                                 QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                 (quint32)b.byte_size);
            b.buffer->setName(QByteArray("ScenePreprocessor::scene_data:") + b.name.c_str());
            if(!b.buffer->create())
            {
              delete b.buffer;
              continue;
            }
          }
          if(b.uniform)
            res.updateDynamicBuffer(b.buffer, 0, (quint32)b.byte_size, cpu->data.get());
          else
            res.uploadStaticBuffer(b.buffer, 0, (quint32)b.byte_size, cpu->data.get());
        }
        else
        {
          continue;
        }
        const int buf_idx = (int)g.buffers.size();
        g.buffers.push_back(wrapGpu(b.buffer, b.byte_offset + b.byte_size));
        g.auxiliary.push_back(
            {.name = b.name,
             .buffer = buf_idx,
             .byte_offset = b.byte_offset,
             .byte_size = b.byte_size});
        next.push_back(std::move(b));
      }
      for(auto& o : m_sceneDataBuffers)
        if(o.owned && o.buffer)
          renderer.releaseBuffer(o.buffer);
      m_sceneDataBuffers = std::move(next);
    }

    // Mid-pipeline aux injection from upstream InjectBuffer / InjectTexture.
    // Appended after the preprocessor's own entries; colliding earlier entries
    // are pre-removed below so find_auxiliary resolves last-wins.
    if(this->scene.state)
    {
      for(const auto& ib : this->scene.state->inject_buffers)
      {
        if(!ib.native_handle || ib.name.empty())
          continue;
        // Remove any earlier entry with the same name so the injection
        // wins (consumer find_auxiliary returns first-match; easier to
        // maintain "last-wins" semantics by purging the earlier one).
        auto& aux_list = g.auxiliary;
        aux_list.erase(
            std::remove_if(
                aux_list.begin(), aux_list.end(),
                [&](const ossia::geometry::auxiliary_buffer& a) {
                  return a.name == ib.name;
                }),
            aux_list.end());
        const int buf_idx = (int)g.buffers.size();
        g.buffers.push_back(
            wrapGpu(static_cast<QRhiBuffer*>(ib.native_handle), ib.byte_size));
        g.auxiliary.push_back(
            {.name = ib.name,
             .buffer = buf_idx,
             .byte_offset = 0,
             .byte_size = ib.byte_size});
      }
      for(const auto& it : this->scene.state->inject_textures)
      {
        if(!it.native_handle || it.name.empty())
          continue;
        auto& tex_list = g.auxiliary_textures;
        tex_list.erase(
            std::remove_if(
                tex_list.begin(), tex_list.end(),
                [&](const ossia::geometry::auxiliary_texture& a) {
                  return a.name == it.name;
                }),
            tex_list.end());
        g.auxiliary_textures.push_back(
            {.name = it.name, .native_handle = it.native_handle});
      }
    }

    // Reuse the indirect_count slot for the draw count; renderers supporting
    // drawIndexedIndirect pick it up automatically.
    //
    // On the drawCount == 0 carrier path, leave indirect_count.handle null so
    // CustomMesh::drawSingleMesh skips its indirect branch -- it would
    // otherwise draw from a buffer nothing uploaded this frame. The carrier is
    // still published for procedural-only consumers, which read the auxiliary
    // list; mesh consumers fall through to a no-op cb.draw(0, 0).
    ossia::geometry::gpu_buffer ic_count;
    if(!acc.indirectCmds.empty())
    {
      ic_count.handle = m_mdi.indirect_draw_cmds;
      ic_count.byte_size = icBytes;
    }
    g.indirect_count = ic_count;

    // CPU-side copy of indirect draw commands for the Qt < 6.12 fallback
    // path. CustomMesh::draw iterates these and issues per-command
    // drawIndexed calls with the correct firstInstance / baseVertex.
    g.cpu_draw_commands.reserve(acc.indirectCmds.size());
    for(const auto& cmd : acc.indirectCmds)
    {
      g.cpu_draw_commands.push_back({
          .index_or_vertex_count = cmd.indexCount,
          .instance_count = cmd.instanceCount,
          .first_index_or_vertex = cmd.firstIndex,
          .base_vertex = cmd.baseVertex,
          .first_instance = cmd.baseInstance});
    }

    // The per-draw filter keys, (tag_hash, material_index) per command, read
    // from the draw's PerDrawGPU: the Flattened Scene Filter selects draws in
    // this one merged geometry by them (shader board P05). CPU-only; no
    // shader declares the name. per_draws has one record per command, pushed
    // with it (emitDraw): command c's is per_draws[c]. first_instance is an
    // instance slot, past c after any group of more than one instance.
    if(!g.cpu_draw_commands.empty())
    {
      const std::size_t n = g.cpu_draw_commands.size();
      auto keys = std::shared_ptr<uint32_t[]>(new uint32_t[2 * n]);
      for(std::size_t c = 0; c < n; c++)
      {
        const bool known = c < acc.perDraws.size();
        keys[2 * c] = known ? acc.perDraws[c].tag_hash : 0u;
        keys[2 * c + 1] = known ? acc.perDraws[c].material_index : 0u;
      }
      const int64_t bytes = int64_t(2 * n * sizeof(uint32_t));
      g.auxiliary.push_back(
          {.name = "draw_filter_keys", .buffer = (int)g.buffers.size(),
           .byte_offset = 0, .byte_size = bytes});
      g.buffers.push_back(
          {.data = ossia::geometry::cpu_buffer{
               std::shared_ptr<void>(keys, keys.get()), bytes}});
    }

    auto meshes = std::make_shared<ossia::mesh_list>();
    meshes->meshes.push_back(std::move(g));
    meshes->dirty_index
        = (m_outputSpec.meshes ? m_outputSpec.meshes->dirty_index : 0) + 1;

    m_outputSpec.meshes = std::move(meshes);
    if(!m_outputSpec.filters)
      m_outputSpec.filters = std::make_shared<ossia::geometry_filter_list>();
  }


  // Decode a texture_source to an RGBA8888 QImage. Single decode point, so the
  // rebuild below can dedupe upstream of JPEG decoding. With a non-zero
  // content_hash and an AssetTable available, peek the cache first and stage on
  // miss so other RenderLists and reloads within the session hit it. Zero-hash
  // sources always decode.
  static QImage decodeTextureSource(
      const ossia::texture_source& src, Gfx::AssetTable* cache)
  {
    if(cache && src.content_hash != 0)
    {
      if(auto asset = cache->peek(src.content_hash); asset && !asset->image.isNull())
        return asset->image;
    }

    std::optional<DecodedImage> decoded;
    if(src.embedded_data && !src.embedded_data->empty())
    {
      QByteArray bytes(
          reinterpret_cast<const char*>(src.embedded_data->data()),
          (qsizetype)src.embedded_data->size());
      decoded = decodeImageFromMemory(
          bytes, QString::fromStdString(src.mime_type));
    }
    else if(!src.file_path.empty())
    {
      decoded = decodeImageFromPath(QString::fromStdString(src.file_path));
    }
    if(decoded && !decoded->image.isNull())
    {
      // Stage into the cross-output decode cache so the next
      // RenderList / reload hits without re-decoding. Stage is
      // idempotent — same hash re-staged is a no-op.
      if(cache && src.content_hash != 0)
        cache->stage(src.content_hash, decoded->image);
      return decoded->image;
    }
    // Null, not a 1x1 white stand-in: both callers already skip on isNull,
    // and a sentinel that is a valid image cannot be told apart from a real
    // 1x1 texture -- which glTF uses constantly for solid-colour channels.
    return {};
  }

  // Fingerprint of the registry's dynamic texture-slot table: for every
  // material-texture channel, the ordered (slot -> QRhiTexture identity)
  // mapping resolveDynamicSlot maintains.
  //
  // That table is the ONLY thing a live texture-handle reroute changes.
  // computeMaterialsFingerprint below is keyed on material stable_id, which is
  // deliberately preserved across such a swap (a MaterialOverride clone
  // inherits it), so sameMaterialsContent stays true and rebuildChannel takes
  // its fast path: no bucket array is reallocated, hence no channelReallocated
  // and no auxBuffersChanged. Yet the table drives two pieces of state the
  // consumer must re-read:
  //   - the "<channel>Dyn<slot>" auxiliary_textures appendTextureAuxes emits
  //     into the geometry, which name dynamicTextures[slot] by pointer and are
  //     only refreshed when rebuildMDI republishes m_outputSpec.meshes;
  //   - MaterialGPU::textureRefs[ch] = tex_ref_dynamic(slot), which only
  //     reaches the arena through the gated updateSlot pass below.
  // Both therefore need a term of their own — see the two use sites in
  // update(). Cost is bounded by ChannelCount * kMaxDynamicSlots (5 * 4), so
  // ~25 hash_combine per frame regardless of scene size.
  //
  // Keyed on globalResourceId, not the raw pointer, for the same
  // pointer-recycling reason resolveDynamicSlot keys its map on it: a freed
  // QRhiTexture's address can be handed back to a fresh one, which would make
  // a real reroute look like no change at all.
  uint64_t computeDynamicSlotFingerprint() noexcept
  {
    uint64_t fp = 0;
    if(!m_registry)
      return fp;
    ossia::hash_combine(fp, m_claimedDynamicSlots);
    for(int i = 0; i < ChannelCount; ++i)
    {
      const auto& ids
          = texChannel(static_cast<MaterialChannel>(i)).dynamicTextureIds;
      ossia::hash_combine(fp, (uint64_t)ids.size());
      for(auto id : ids)
        ossia::hash_combine(fp, (uint64_t)id);
    }
    return fp;
  }

  // Build a content fingerprint of the current materials list — keyed on
  // material_component::stable_id rather than the raw pointer. Stable
  // across producer rebuilds (the producer re-emits a fresh shared_ptr
  // with the same id) AND across merge_scenes contributor reshuffles.
  // Falls back to the pointer bits when stable_id is zero so un-stamped
  // legacy producers still work (just with less-stable semantics).
  void computeMaterialsFingerprint(std::vector<uint64_t>& out) const
  {
    out.clear();
    if(!this->scene.state || !this->scene.state->materials)
      return;
    const auto& mats = *this->scene.state->materials;
    out.reserve(mats.size());
    for(const auto& m : mats)
    {
      if(!m)
      {
        out.push_back(0);
        continue;
      }
      out.push_back(
          m->stable_id != 0
              ? m->stable_id
              : reinterpret_cast<uint64_t>(m.get()));
    }
  }

  // (Re)allocate a material-texture channel's array, deduping by
  // texture_source pointer so N materials sharing one image upload one layer.
  // Patches fs.materials[i].textureRefs[ch] with the packed layer ref.
  // `sameMaterialsContent` is the once-per-update() comparison of `fp` against
  // m_cachedMaterialsFingerprint, passed in so the per-channel calls do not
  // each re-walk the list. Returns true if the QRhiTexture* was reallocated,
  // which the caller uses to trigger downstream SRB rebinds.
  //
  // rebuildDynamicSlots assigns slot indices for texture_refs carrying a GPU
  // handle without a source. Rebuilt every frame: the upstream QRhiTexture*
  // can swap without the material_component pointer changing. O(n_mats), no
  // uploads; materials past the slot cap recycle the LRU-oldest slot.
  void rebuildDynamicSlots(MaterialChannel ch)
  {
    // Dynamic slot maps live for the registry's lifetime, cleared only in its
    // init()/destroy(). resolveDynamicSlot is idempotent on the same
    // QRhiTexture*, so this pass is a no-op for unchanged handles and only
    // refreshes the LRU stamp; producers calling it earlier agree on the same
    // slot index.
    if(!this->scene.state || !this->scene.state->materials || !m_registry)
      return;

    // Resolve a single dynamic-handle texture_ref into the channel's
    // dynamic slot map. Static refs (with a CPU-side `source`) and
    // empty refs short-circuit out — only refs carrying a runtime GPU
    // handle land here. Idempotent for repeated handle / multi-channel
    // routing.
    const auto resolve_dyn = [this, ch](const ossia::texture_ref& tref) {
      if(tref.source)
        return;
      if(!tref.texture.valid())
        return;
      const int slot
          = m_registry->resolveDynamicSlot(toTexChannel(ch), tref.texture.native_handle);
      if(slot >= 0 && slot < 64)
        m_claimedDynamicSlots |= (1ull << slot);
    };

    for(const auto& m : *this->scene.state->materials)
    {
      if(!m)
        continue;
      // Main channel ref.
      if(const auto* tref = channelRef(ch, *m); tref)
        resolve_dyn(*tref);
      // Ext-table refs whose pool matches this channel.
      for(const auto& slot : kExtTextureSlots)
        if(slot.channel == ch)
          resolve_dyn(slot.accessor(*m));
    }
  }

  //! One decoded image waiting for the pool array that will hold it. A new
  //! source has no layer until assignNewLayers gives it one (-1).
  struct PendingLayer
  {
    int bucket_idx;
    int layer_idx;
    QImage image;
    const ossia::texture_source* source{};
    std::shared_ptr<const ossia::texture_source> keep;
    // Alpha is coverage: colour-bleed before upload (bleedTransparentColor).
    bool coverage{};
  };
  using LayerMap = ossia::flat_map<const ossia::texture_source*, int>;

  //! Route one channel's material textures into the shared pool, deduping by
  //! texture_source pointer across every channel that already ran.
  //! Registration for ALL channels must finish before allocateAndUploadPool:
  //! the pool is shared, so a later channel discovering a new layer in a bucket
  //! an earlier one already sized would force that array to be reallocated and
  //! every layer in it re-uploaded.
  //!
  //! `previous` is each bucket's map from before this rebuild. A source found
  //! there keeps its bucket and layer and is neither decoded nor uploaded
  //! again; only sources new to the pool are queued.
  void registerChannelRefs(
      MaterialChannel ch, RenderList& renderer, FlatScene& fs,
      const std::vector<LayerMap>& previous,
      std::vector<PendingLayer>& pendingUploads)
  {
    if(!m_registry)
      return;
    auto& channel = texChannel(ch);
    const auto matsPtr
        = this->scene.state ? this->scene.state->materials : nullptr;


    // Base-colour sources whose alpha is coverage: the main base colour of a
    // MASK or BLEND material. Those are colour-bled before upload, so that
    // filtering and the mip chain do not pull the RGB authored under alpha 0
    // into the edge. Any other texture's alpha is data, or unused while its
    // RGB is visible everywhere, and is left exactly as decoded.
    ossia::flat_set<const ossia::texture_source*> coverageSources;
    if(matsPtr && ch == ChannelBaseColor)
    {
      const auto note = [&](const ossia::material_component& m) {
        if(m.alpha != ossia::alpha_mode::opaque_ && m.base_color_texture.source)
          coverageSources.insert(m.base_color_texture.source.get());
      };
      for(const auto& m : *matsPtr)
        if(m)
          note(*m);
      for(const auto& inst_draw : fs.instances)
      {
        const auto* inst = inst_draw.instance.get();
        if(!inst || !inst->prototype)
          continue;
        for(const auto& prim : inst->prototype->primitives)
          if(const auto* mat = prim.material.get(); mat)
            note(*mat);
      }
    }

    if(matsPtr)
    {
      // Process one static texture_ref into this channel's bucket pool. Used
      // for the main channel ref and for every ext-table ref whose channel
      // matches, so new ext slots inherit dedup, decode-fail handling and
      // bucket-cap diagnostics.
      //
      // is_main_occlusion enables the glTF MR-r packed-occlusion shortcut,
      // which applies only to the main occlusion ref; the comparison needs the
      // material's MR source, passed as mr_source_for_occ_check.
      const auto register_static_ref
          = [&](const ossia::texture_ref& tref,
                const ossia::texture_source* mr_source_for_occ_check,
                bool is_main_occlusion) {
        const auto* s = tref.source.get();
        if(!s)
          return;

        // Occlusion-from-MR shortcut: when the occlusion and
        // metallic-roughness textures share a source, the shader reads
        // occlusion from MR.r * factor per the glTF packing convention, so no
        // separate occlusion layer is needed. patchMaterialRefsFromCache emits
        // tex_ref_none() for the occlusion ref and the feature_mask bit stays
        // clear.
        if(is_main_occlusion && s == mr_source_for_occ_check)
          return;
        const bool coverage = coverageSources.count(s) != 0;

        // Skip if already mapped in any bucket this walk (same source
        // referenced by N materials, or by main + ext slots on the
        // same material — single upload shared by all).
        for(const auto& b : channel.buckets)
          if(b.layerMap.find(s) != b.layerMap.end())
            return;

        // Still in the pool from before this rebuild, in a bucket of this
        // channel's colourspace: keep its layer, no decode, no upload.
        for(std::size_t bi = 0; bi < previous.size() && bi < channel.buckets.size();
            ++bi)
        {
          const auto it = previous[bi].find(s);
          if(it == previous[bi].end())
            continue;
          auto& b = channel.buckets[bi];
          if(b.flags == channelFlags(ch) && it->second >= 0)
          {
            const int layer = it->second;
            b.layerMap[s] = layer;
            // Its role changed (a material switched to or from an alpha
            // mode that makes alpha coverage): upload it again, bled or not.
            const bool wasCoverage
                = layer < (int)b.layerCoverage.size() && b.layerCoverage[layer];
            if(wasCoverage != coverage)
            {
              QImage img = decodeTextureSource(*s, renderer.assetTable());
              if(!img.isNull())
              {
                if(img.size() != b.pixelSize)
                  img = img.scaled(
                      b.pixelSize, Qt::IgnoreAspectRatio,
                      Qt::SmoothTransformation);
                pendingUploads.push_back(
                    {(int)bi, layer, std::move(img), s, tref.source, coverage});
              }
            }
            return;
          }
          break;
        }

        // Decode now so we know the native size to pick a bucket.
        // AssetTable `peek` may return a cached QImage → zero-cost.
        QImage img = decodeTextureSource(*s, renderer.assetTable());
        if(img.isNull())
          return;

        // Route to a bucket keyed on (format, size, colourspace). The sampler
        // is not part of the key: every bucket is sampled through the same
        // repeat, trilinear sampler, and a texture's own wrap mode travels in
        // scene_material_wrap for the shader to apply.
        auto [b_idx, b_ptr] = channel.findOrCreateBucket(
            QRhiTexture::RGBA8, img.size(), channelFlags(ch));
        if(b_idx < 0)
        {
          // Out of buckets: resample into the closest bucket that agrees on
          // format and colourspace -- the smallest one at least as large, else
          // the largest -- rather than drop the texture. A small constant
          // texture survives this exactly.
          const auto flags = channelFlags(ch);
          const auto area = [](QSize sz) { return qint64(sz.width()) * sz.height(); };
          for(std::size_t i = 0; i < channel.buckets.size(); ++i)
          {
            auto& cand = channel.buckets[i];
            if(cand.format != QRhiTexture::RGBA8 || cand.flags != flags)
              continue;
            const bool fits = cand.pixelSize.width() >= img.width()
                              && cand.pixelSize.height() >= img.height();
            if(!b_ptr)
            {
              b_idx = (int)i;
              b_ptr = &cand;
              continue;
            }
            const bool bestFits = b_ptr->pixelSize.width() >= img.width()
                                  && b_ptr->pixelSize.height() >= img.height();
            if(fits != bestFits ? fits
                                : (fits ? area(cand.pixelSize) < area(b_ptr->pixelSize)
                                        : area(cand.pixelSize) > area(b_ptr->pixelSize)))
            {
              b_idx = (int)i;
              b_ptr = &cand;
            }
          }
          if(!b_ptr)
          {
            qWarning().noquote()
                << "ScenePreprocessor: shared texture pool"
                << "hit bucket cap ("
                << GpuResourceRegistry::kMaxBuckets
                << ") and no bucket shares this texture's format and"
                   " colourspace; texture_source skipped -- shader will see"
                   " tex_ref_none.";
            return;
          }
          qWarning().noquote()
              << "ScenePreprocessor: shared texture pool hit bucket cap ("
              << GpuResourceRegistry::kMaxBuckets << "); resampling a"
              << img.width() << "x" << img.height() << "texture into bucket"
              << b_idx << "(" << b_ptr->pixelSize.width() << "x"
              << b_ptr->pixelSize.height() << ").";
          img = img.scaled(
              b_ptr->pixelSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        b_ptr->layerMap[s] = -1;
        pendingUploads.push_back(
            {b_idx, -1, std::move(img), s, tref.source, coverage});
      };

      const auto register_material_refs
          = [&](const ossia::material_component& m) {
        const auto* mr_source = m.metallic_roughness_texture.source.get();
        // Main channel ref.
        if(const auto* tref = channelRef(ch, m); tref)
          register_static_ref(*tref, mr_source, ch == ChannelOcclusion);
        // Ext-table refs whose pool matches this channel.
        for(const auto& slot : kExtTextureSlots)
          if(slot.channel == ch)
            register_static_ref(slot.accessor(m), mr_source, false);
      };
      for(const auto& m : *matsPtr)
        if(m)
          register_material_refs(*m);
      // Instancer-prototype materials live outside scene_state.materials
      // (owned by the prototype mesh_component). Walk them here so their
      // textures land in the channel buckets and arenaSlotForMaterial
      // can patch resolved refs in the upload pass.
      for(const auto& inst_draw : fs.instances)
      {
        const auto* inst = inst_draw.instance.get();
        if(!inst || !inst->prototype)
          continue;
        for(const auto& prim : inst->prototype->primitives)
          if(const auto* mat = prim.material.get(); mat)
            register_material_refs(*mat);
      }
    }

  }

  //! Record the sources this preprocessor's scene maps (the layerMaps hold
  //! nothing else after registerChannelRefs), then map back the layers of the
  //! sources other preprocessors sharing the pool still claim, so
  //! assignNewLayers does not free them.
  void keepClaimedLayers(
      GpuResourceRegistry::TextureChannelState& pool,
      const std::vector<LayerMap>& previous)
  {
    std::vector<const ossia::texture_source*> own;
    for(const auto& b : pool.buckets)
      for(const auto& [src, layer] : b.layerMap)
        own.push_back(src);

    for(const auto& [owner, sources] : pool.claims)
    {
      if(owner == this)
        continue;
      for(const auto* src : sources)
      {
        const bool mapped = std::any_of(
            pool.buckets.begin(), pool.buckets.end(),
            [src](const auto& b) { return b.layerMap.find(src) != b.layerMap.end(); });
        if(mapped)
          continue;
        for(std::size_t bi = 0; bi < previous.size() && bi < pool.buckets.size(); ++bi)
        {
          const auto it = previous[bi].find(src);
          if(it == previous[bi].end())
            continue;
          if(it->second >= 0)
            pool.buckets[bi].layerMap[src] = it->second;
          break;
        }
      }
    }
    pool.claims[this] = std::move(own);
  }

  //! Give each new source a layer: the lowest one no retained source holds,
  //! else a new one at the end. A layer whose source left the scene is freed
  //! here, and its source released.
  static void assignNewLayers(
      GpuResourceRegistry::TextureChannelState& pool,
      std::vector<PendingLayer>& pendingUploads)
  {
    for(std::size_t bi = 0; bi < pool.buckets.size(); ++bi)
    {
      auto& b = pool.buckets[bi];
      std::vector<char> taken(b.layerSources.size(), 0);
      for(const auto& [src, layer] : b.layerMap)
        if(layer >= 0 && layer < (int)taken.size())
          taken[layer] = 1;
      for(std::size_t i = 0; i < b.layerSources.size(); ++i)
        if(!taken[i])
          b.layerSources[i].reset();

      std::size_t next = 0;
      for(auto& pu : pendingUploads)
      {
        if(pu.bucket_idx != (int)bi || pu.layer_idx >= 0)
          continue;
        while(next < b.layerSources.size() && b.layerSources[next])
          ++next;
        if(next == b.layerSources.size())
          b.layerSources.emplace_back();
        pu.layer_idx = (int)next;
        b.layerSources[next] = pu.keep;
        b.layerMap[pu.source] = (int)next;
        ++next;
      }
      while(!b.layerSources.empty() && !b.layerSources.back())
        b.layerSources.pop_back();
    }
  }

  //! Allocate or grow every bucket in the shared pool and issue the queued
  //! uploads. Returns true when any QRhiTexture was recreated, which the caller
  //! turns into a downstream SRB rebind.
  bool allocateAndUploadPool(
      RenderList& renderer, QRhiResourceUpdateBatch& res,
      std::vector<PendingLayer>& pendingUploads)
  {
    if(!m_registry)
      return false;
    auto& rhi = *renderer.state.rhi;
    auto& channel = m_registry->texturePool();
    ++channel.rebuilds;

    // Ensure bucket 0 exists for init-time / shader-binding stability.
    // If no material landed in it, ensurePrimary() with default size
    // gives a safe fallback target. sRGB to match the seed in init(), so the
    // first real base-colour texture reuses this bucket instead of spending
    // another one.
    if(channel.buckets.empty())
    {
      channel.ensurePrimary(
          QRhiTexture::RGBA8,
          QSize(kChannelLayerSize, kChannelLayerSize),
          GpuResourceRegistry::textureChannelFlags(toTexChannel(ChannelBaseColor)));
    }

    // Per-bucket allocate / grow. Arrays only grow: a layer freed by a
    // removed texture is reused by the next new one, not reclaimed.
    bool anyReallocated = false;
    std::vector<char> reallocated(channel.buckets.size(), 0);
    for(std::size_t bi = 0; bi < channel.buckets.size(); ++bi)
    {
      auto& b = channel.buckets[bi];
      // At least 1 layer — empty bucket gets a fallback at layer 0.
      const int wantLayers = std::max(1, (int)b.layerSources.size());
      if(!b.array || b.layers < wantLayers)
      {
        if(b.array)
          b.array->deleteLater();
        // The bucket sampler is promoted to trilinear below, so the array has
        // to carry the levels that asks for: a mipmap filter over a one-level
        // array samples level 0 everywhere and minified materials alias.
        b.array = rhi.newTextureArray(
            b.format, wantLayers, b.pixelSize, /*sampleCount=*/1,
            poolArrayFlags(b.flags));
        if(b.array)
        {
          b.array->setName(
              QByteArray("ScenePreprocessor::")
              + GpuResourceRegistry::kSharedArrayName + '['
              + QByteArray::number((int)bi) + ']');
          if(!b.array->create())
          {
            delete b.array;
            b.array = nullptr;
          }
          else
          {
            b.layers = wantLayers;
            anyReallocated = true;
            reallocated[bi] = 1;

            // The new array starts empty: every retained layer is uploaded
            // again, from the source the bucket still holds.
            std::vector<char> queued(b.layerSources.size(), 0);
            for(const auto& pu : pendingUploads)
              if(pu.bucket_idx == (int)bi && pu.layer_idx >= 0
                 && pu.layer_idx < (int)queued.size())
                queued[pu.layer_idx] = 1;
            for(std::size_t li = 0; li < b.layerSources.size(); ++li)
            {
              if(queued[li] || !b.layerSources[li])
                continue;
              QImage img = decodeTextureSource(
                  *b.layerSources[li], renderer.assetTable());
              if(img.isNull())
                continue;
              if(img.size() != b.pixelSize)
                img = img.scaled(
                    b.pixelSize, Qt::IgnoreAspectRatio,
                    Qt::SmoothTransformation);
              const bool coverage = li < b.layerCoverage.size() && b.layerCoverage[li];
              pendingUploads.push_back(
                  {(int)bi, (int)li, std::move(img), nullptr, {}, coverage});
            }
          }
        }
      }

      // Per-bucket QRhiSampler, identical for every bucket: repeat and
      // trilinear. Wrap modes are per texture and applied by the shader from
      // scene_material_wrap, since a collapsed ladder binds a single sampler
      // for all of its buckets. Created on first allocation and kept alive
      // across rebuilds.
      if(b.array && !b.sampler)
      {
        b.sampler = rhi.newSampler(
            QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
            QRhiSampler::Repeat, QRhiSampler::Repeat);
        b.sampler->setName(
            QByteArray("ScenePreprocessor::")
            + GpuResourceRegistry::kSharedArrayName + "_sampler["
            + QByteArray::number((int)bi) + ']');
        if(!b.sampler->create())
        {
          delete b.sampler;
          b.sampler = nullptr;
        }
        else
        {
          // Sampler swap forces SRB rebind on the consumer side.
          anyReallocated = true;
        }
      }
    }

    // Upload real textures into their bucket/layer slots.
    for(auto& pu : pendingUploads)
    {
      auto& b = channel.buckets[pu.bucket_idx];
      if(!b.array || pu.layer_idx < 0)
        continue;
      b.mipsDirty = true;
      QImage img = std::move(pu.image);
      if(img.format() != QImage::Format_RGBA8888)
        img.convertTo(QImage::Format_RGBA8888);
      // Bled here, after any resample to the bucket size: a smooth scale
      // averages premultiplied, which zeroes the RGB under alpha 0 again.
      if(pu.coverage)
        bleedTransparentColor(img);
      if((int)b.layerCoverage.size() <= pu.layer_idx)
        b.layerCoverage.resize(pu.layer_idx + 1, 0);
      b.layerCoverage[pu.layer_idx] = pu.coverage;
      // Sizes match by construction — no scale needed.
      QRhiTextureSubresourceUploadDescription sub(img);
      QRhiTextureUploadEntry entry(pu.layer_idx, 0, sub);
      res.uploadTexture(
          b.array, QRhiTextureUploadDescription({entry}));
      ++channel.layerUploads;
    }

    // Fallback for empty buckets (no real uploads): drop a neutral
    // 1-layer default so the shader's bucket-switch case for this
    // bucket doesn't sample undefined memory.
    for(std::size_t bi = 0; bi < channel.buckets.size(); ++bi)
    {
      auto& b = channel.buckets[bi];
      if(!b.array || !reallocated[bi] || !b.layerMap.empty())
        continue;
      b.mipsDirty = true;
      // Nothing references an empty bucket -- a material with no texture
      // carries tex_ref_none -- and there is no channel left to pick a
      // per-channel neutral from, so one white fill serves.
      QImage fallback(b.pixelSize, QImage::Format_RGBA8888);
      fallback.fill(Qt::white);
      QRhiTextureSubresourceUploadDescription sub(fallback);
      QRhiTextureUploadEntry entry(0, 0, sub);
      res.uploadTexture(
          b.array, QRhiTextureUploadDescription({entry}));
      ++channel.layerUploads;
    }

    // `arrayReallocated` is the rebuildChannel return value: when any
    // bucket's QRhiTexture* was recreated, downstream SRBs need a
    // rebind. Caller threads it through the "auxBuffersChanged"
    // flag in update().
    // Only level 0 of each layer is ever uploaded, so the rest of the chain
    // has to be derived before anything samples it minified.
    for(auto& b : channel.buckets)
    {
      if(b.array && b.mipsDirty)
      {
        generateMipsIfAny(res, b.array);
        b.mipsDirty = false;
      }
    }

    const bool arrayReallocated = anyReallocated;
    if(anyReallocated)
      ++channel.generation;

    return arrayReallocated;
  }

  // Walk fs.materials in lockstep with scene.state->materials and set
  // textureRefs[ch] from channel's layerMap. Called from both the fast
  // path (same materials list) and the rebuild path (materials list
  // changed).
  void patchMaterialRefsFromCache(MaterialChannel ch, FlatScene& fs)
  {
    if(!this->scene.state || !this->scene.state->materials || !m_registry)
      return;
    const auto& mats = *this->scene.state->materials;
    const auto& channel = texChannel(ch);
    const auto& dynMap = channel.dynamicSlotMap;
    const std::size_t n = std::min(fs.materials.size(), mats.size());
    const std::size_t n_ext = std::min(n, fs.material_extensions.size());

    // Channel 4 (Occlusion) lives in `MaterialGPU::occlusion_textureRef`,
    // a single uint32 outside the 4-element textureRefs uvec4 (which
    // holds BC/MR/Normal/Em only). Branch out the storage target so we
    // don't write OOB into textureRefs[4].
    const auto write_main_ref
        = [ch](MaterialGPU& m, uint32_t ref) noexcept {
      if(ch == ChannelOcclusion)
        m.occlusion_textureRef = ref;
      else
        m.textureRefs[ch] = ref;
    };

    // Encode a texture_ref into a packed uint per the tex_ref_static /
    // tex_ref_dynamic / tex_ref_none scheme. Dynamic handles are looked up
    // first, since a GPU handle takes precedence over a CPU source when both
    // are set; static sources are matched against the per-bucket layerMap.
    // Returns tex_ref_none() for empty refs, dynamic-slot-cap overflow, and
    // static sources that failed to map.
    const auto encode_ref = [&](const ossia::texture_ref& tref) -> uint32_t {
      // Dynamic path: GPU handle without a CPU source.
      if(!tref.source && tref.texture.valid())
      {
        // Look up by globalResourceId — see GpuResourceRegistry.cpp's
        // resolveDynamicSlot for the recycling-safety rationale.
        auto* dynTex
            = static_cast<QRhiTexture*>(tref.texture.native_handle);
        auto it
            = dynTex ? dynMap.find(dynTex->globalResourceId()) : dynMap.end();
        return (it != dynMap.end())
                   ? tex_ref_dynamic((uint32_t)it->second)
                   : tex_ref_none();
      }
      // Static path: walk this channel's buckets for the source pointer.
      if(const auto* s = tref.source.get(); s)
      {
        for(std::size_t bi = 0; bi < channel.buckets.size(); ++bi)
        {
          auto it = channel.buckets[bi].layerMap.find(s);
          if(it != channel.buckets[bi].layerMap.end())
            return tex_ref_static((uint32_t)bi, (uint32_t)it->second);
        }
      }
      return tex_ref_none();
    };

    for(std::size_t i = 0; i < n; ++i)
    {
      // Null-material clear: zero out main + all ext slots mapped to
      // this channel so a transient nullptr in mats[i] doesn't leave
      // stale refs from the previous frame.
      if(!mats[i])
      {
        write_main_ref(fs.materials[i], tex_ref_none());
        if(i < n_ext)
          for(const auto& slot : kExtTextureSlots)
            if(slot.channel == ch)
              fs.material_extensions[i].textureRefs[slot.slot]
                  = tex_ref_none();
        continue;
      }

      // ── Main channel ref ──────────────────────────────────────────
      // Occlusion-from-MR shortcut (see rebuildChannel above): when
      // the source is shared with MR, leave the ref as none so the
      // shader takes the MR.r packed-occlusion path.
      const auto* main_tref = channelRef(ch, *mats[i]);
      const bool occ_packed_in_mr
          = (ch == ChannelOcclusion
             && main_tref
             && main_tref->source
             && main_tref->source.get()
                    == mats[i]->metallic_roughness_texture.source.get());
      write_main_ref(
          fs.materials[i],
          (main_tref && !occ_packed_in_mr)
              ? encode_ref(*main_tref)
              : tex_ref_none());

      // ── Ext-slot refs ─────────────────────────────────────────────
      // For each ext slot whose pool is `ch`, encode and write to
      // MaterialExtensionsGPU::textureRefs[slot]. Slots whose pool
      // ≠ ch are written by other rebuildChannel(ch') passes — over
      // ChannelCount calls per frame, every slot mapped in
      // kExtTextureSlots gets its turn.
      if(i < n_ext)
      {
        for(const auto& slot : kExtTextureSlots)
        {
          if(slot.channel != ch)
            continue;
          fs.material_extensions[i].textureRefs[slot.slot]
              = encode_ref(slot.accessor(*mats[i]));
        }
      }
    }
  }

  // Append all non-null material-texture channels + skybox to the emitted
  // geometry as auxiliary_texture entries. Consumer shaders auto-resolve
  // by name (baseColorArray / metalRoughArray / normalArray /
  // emissiveArray / occlusionArray / skybox) via
  // try_bind_texture_from_geometry — no manual cable required. Null handles
  // are filtered out so a shader missing a given channel falls back to its
  // own sampler default.
  void appendTextureAuxes(ossia::geometry& g) const
  {
    if(!m_registry)
      return;
    // One pool for every channel, so one set of entries: `materialArray<k>`
    // per live bucket and `materialDyn<k>` per live dynamic slot. Consumer
    // shaders declare a single ladder and switch on the 7-bit bucket field of
    // MaterialGPU::textureRefs, whatever channel the ref came from -- the
    // bucket key carries the colourspace, so an sRGB ref and a linear one of
    // the same size simply land in different buckets.
    {
      const auto& pool = m_registry->texturePool();
      for(std::size_t bi = 0; bi < pool.buckets.size(); ++bi)
      {
        auto* tex = pool.buckets[bi].array;
        if(!tex)
          continue;
        // sampler_handle is null when the bucket is the init-time fallback
        // (bucket 0 with no real sources); the renderer then falls back to its
        // own shader-config sampler. Real buckets carry the per-bucket sampler
        // allocateAndUploadPool created.
        void* sampler_h = static_cast<void*>(pool.buckets[bi].sampler);
        g.auxiliary_textures.push_back(
            {.name = std::string(GpuResourceRegistry::kSharedArrayName)
                     + std::to_string((int)bi),
             .native_handle = tex,
             .sampler_handle = sampler_h});
        if(bi == 0)
        {
          g.auxiliary_textures.push_back(
              {.name = GpuResourceRegistry::kSharedArrayName,
               .native_handle = tex,
               .sampler_handle = sampler_h});
        }
      }

      const auto& dyn = pool.dynamicTextures;
      for(int s = 0; s < (int)dyn.size(); ++s)
      {
        if(s >= 64 || !(m_claimedDynamicSlots & (1ull << s)))
          continue;
        if(auto* tex = dyn[s])
        {
          g.auxiliary_textures.push_back(
              {.name = std::string(GpuResourceRegistry::kSharedDynName)
                       + std::to_string(s),
               .native_handle = tex});
        }
      }

      // Deprecated per-channel aliases onto the same buckets (P32), for
      // shaders that name baseColorArray<k> / metalRoughDyn<s> and friends as
      // INPUTS images: those are real ports, so renaming them would shift the
      // inlet indices a saved document resolves its cables against.
      //
      // The aliasing is exact: a ref's bucket field indexes the shared pool,
      // and such a shader switches on that field before sampling its
      // <channel>Array<k>. A shader declaring fewer rungs than the pool holds
      // falls through to its own fallback for the high buckets. Unreferenced
      // names cost a vector entry here and nothing in the SRB.
      for(int i = 0; i < ChannelCount; ++i)
      {
        const auto ch = static_cast<MaterialChannel>(i);
        for(std::size_t bi = 0; bi < pool.buckets.size(); ++bi)
        {
          auto* tex = pool.buckets[bi].array;
          if(!tex)
            continue;
          g.auxiliary_textures.push_back(
              {.name = std::string(channelName(ch)) + std::to_string((int)bi),
               .native_handle = tex,
               .sampler_handle = static_cast<void*>(pool.buckets[bi].sampler)});
        }
        for(int s = 0; s < (int)dyn.size(); ++s)
        {
          if(s >= 64 || !(m_claimedDynamicSlots & (1ull << s)))
            continue;
          if(auto* tex = dyn[s])
          {
            g.auxiliary_textures.push_back(
                {.name = std::string(channelDynBaseName(ch)) + std::to_string(s),
                 .native_handle = tex});
          }
        }
      }
    }
    forEachSceneTexture([&](const char* name, QRhiTexture* t) {
      if(t)
        g.auxiliary_textures.push_back({.name = name, .native_handle = t});
    });
  }

  // Scene-wide textures published under well-known aux names on the existing
  // scene cable; consumer shaders declare matching INPUTS and the aux resolver
  // picks them up. Every slot is visited in a fixed order, null or not. The
  // shadow-map array lives off scene_state rather than the environment since
  // it is tied to the shadow_cascades_info authored by ShadowCascadeSetup.
  template <typename F>
  void forEachSceneTexture(F&& f) const
  {
    if(!this->scene.state)
      return;
    const auto& env = this->scene.state->environment;
    const std::pair<const char*, void*> textures[]{
        {"skybox", env.skybox_texture.native_handle},
        {"irradiance_map", env.irradiance_map.native_handle},
        {"prefiltered_map", env.prefiltered_map.native_handle},
        {"brdf_lut", env.brdf_lut.native_handle},
        {"shadow_map_array",
         this->scene.state->shadow_cascades.shadow_map_array.native_handle}};
    for(const auto& [name, handle] : textures)
      f(name, static_cast<QRhiTexture*>(handle));
  }

  // Fingerprint of the textures forEachSceneTexture publishes. Their producers
  // replace them without touching the meshes (a Cubemap Loader resolution
  // change reallocates its cube), and the published geometry names them by
  // pointer, so a change has to republish the geometry on its own account.
  // Keyed on globalResourceId for the pointer-recycling reason given at
  // computeDynamicSlotFingerprint.
  uint64_t computeSceneTextureFingerprint() const noexcept
  {
    uint64_t fp = 0;
    forEachSceneTexture([&](const char*, QRhiTexture* t) {
      ossia::hash_combine(fp, t ? (uint64_t)t->globalResourceId() : 0ull);
    });
    return fp;
  }

  // What rebuildMDI publishes from the InjectBuffer / InjectTexture entries
  // of the scene: each one's name, handle and byte size. Entries it skips
  // are mixed in too, so one becoming publishable is seen. The handles are
  // not dereferenced: the published geometry holds them as pointers, so a
  // new resource at a freed one's address is published correctly as it is.
  uint64_t computeInjectFingerprint() const noexcept
  {
    uint64_t fp = 0;
    if(!this->scene.state)
      return fp;
    const auto& st = *this->scene.state;
    ossia::hash_combine(fp, (uint64_t)st.inject_buffers.size());
    for(const auto& ib : st.inject_buffers)
    {
      ossia::hash_combine(fp, (uint64_t)ossia::hash_string(ib.name));
      ossia::hash_combine(fp, (uint64_t)(uintptr_t)ib.native_handle);
      ossia::hash_combine(fp, (uint64_t)ib.byte_size);
    }
    ossia::hash_combine(fp, (uint64_t)st.inject_textures.size());
    for(const auto& it : st.inject_textures)
    {
      ossia::hash_combine(fp, (uint64_t)ossia::hash_string(it.name));
      ossia::hash_combine(fp, (uint64_t)(uintptr_t)it.native_handle);
    }
    return fp;
  }

  // Material-texture arrays and the skybox ride on the Geometry output as
  // auxiliary_texture entries, so this override exists only to satisfy the
  // interface: the single output port (Geometry) never takes this path.
  QRhiTexture* textureForOutput(const Port& /*output*/) override
  {
    return nullptr;
  }

  // Pack every camera collected by flattenScene into a std140 UBO array. Slot 0
  // is the active camera and the rest follow it cyclically in insertion order,
  // so a multiview raster reading camera.data[VIEW_INDEX] sees a camera
  // array's faces in order whichever face is active; a scene with no
  // cameras gets one synthesized default so the binding is always valid.
  // Diff-uploaded against m_cachedCameras.
  void packAndUploadCameras(
      RenderList& renderer, QRhiResourceUpdateBatch& res, const FlatScene& fs)
  {
    // Once per frame, not once per outgoing edge: the snapshot-before-overwrite
    // below seeds camera_prev from m_cachedCameras and then replaces it, so a
    // second call in the same frame would make camera_prev == camera and zero
    // out motion. RenderList::frame is a reliable per-frame token.
    if(m_lastCameraUploadFrame == renderer.frame)
      return;

    auto& rhi = *renderer.state.rhi;
    // Prefer the scene's explicit render target size when an upstream
    // producer (EnvironmentLoader / SetRenderTarget-style node) has
    // stamped one — that size is correct for whatever off-screen pass
    // this preprocessor drives. Fall back to the RenderList's swap-chain
    // size, which is only right for the main window pass.
    QSize rsize = renderer.state.renderSize;
    if(this->scene.state)
    {
      const auto& env = this->scene.state->environment;
      if((env.params_set & ossia::scene_environment::params_render_target_size)
         && env.render_target_size[0] > 0
         && env.render_target_size[1] > 0)
      {
        rsize = QSize(
            (int)env.render_target_size[0],
            (int)env.render_target_size[1]);
      }
    }

    std::vector<CameraUBOData> fresh;
    if(fs.cameras.empty())
    {
      // Default camera used when no camera is present in the scene.
      ossia::camera_component cam{};
      QMatrix4x4 view;
      view.lookAt(
          QVector3D(0.f, 1.f, 3.f), QVector3D(0.f, 0.f, 0.f),
          QVector3D(0.f, 1.f, 0.f));
      CameraUBOData d{};
      packCameraUBO(d, cam, view.inverted(), rsize, 0.f);
      fresh.push_back(d);
    }
    else
    {
      fresh.reserve(fs.cameras.size());
      // Put the active camera first so shaders that index by 0 pick it up
      // without knowing about activeCameraIndex.
      const int active = std::max(0, fs.activeCameraIndex);
      auto packOne = [&](const FlatScene::CameraEntry& e) {
        CameraUBOData d{};
        packCameraUBO(d, *e.component, e.worldTransform, rsize, 0.f);
        fresh.push_back(d);
      };
      const std::size_t n = fs.cameras.size();
      for(std::size_t k = 0; k < n; ++k)
        packOne(fs.cameras[cameraPackIndex(k, n, active)]);
    }

    const int64_t bytes = (int64_t)(fresh.size() * sizeof(CameraUBOData));

    // Pre-allocate a large enough capacity so the buffer pointer is stable
    // across typical scene changes — aux-buffer bindings downstream resolve
    // to this QRhiBuffer* at geometry-rebuild time, and growing invalidates
    // those bindings. 16 cameras × 240 B = 3840 B covers every realistic
    // multi-view case (cubemap = 6, stereo = 2, typical single = 1).
    constexpr int64_t kMinCap = 16 * (int64_t)sizeof(CameraUBOData);
    const int64_t wantCap = std::max(bytes, kMinCap);

    if(!m_camerasBuffer || m_camerasCap < wantCap)
    {
      if(m_camerasBuffer)
        renderer.releaseBuffer(m_camerasBuffer);
      if(m_camerasPrevBuffer)
        renderer.releaseBuffer(m_camerasPrevBuffer);
      m_camerasBuffer = rhi.newBuffer(
          QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, (quint32)wantCap);
      m_camerasBuffer->setName("ScenePreprocessor::cameras");
      m_camerasBuffer->create();
      m_camerasPrevBuffer = rhi.newBuffer(
          QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, (quint32)wantCap);
      m_camerasPrevBuffer->setName("ScenePreprocessor::cameras_prev");
      m_camerasPrevBuffer->create();
      m_camerasCap = wantCap;
      m_cachedCameras.clear();
      // Force the upload below to actually run after realloc — the
      // freshly created buffers contain garbage and must be filled.
      m_lastCameraUploadFrame = -1;
    }

    // Upload `camera_prev` from the CPU mirror of what is currently in the GPU
    // `camera` buffer, i.e. last frame's content, since `fresh` overwrites it
    // below. On the first frame m_cachedCameras is empty, so seed prev with
    // current and motion comes out zero. Same snapshot-before-overwrite pattern
    // as m_worldTransformsPrevBuffer: prev is a function of the GPU buffer's
    // last frame, not of cache-hit history. Current is uploaded unconditionally
    // -- a diff-skip would save under 4 KB of Dynamic-UBO churn per frame.
    //
    // camera_prev has as many entries as camera, which is the extent its
    // auxiliary publishes: when the camera count changes, a camera that was
    // not there last frame takes its current value (no motion), and one that
    // went away is dropped. Last frame's count left a stale tail, or a missing
    // one, behind the published extent (shader board P24).
    // Built in m_cachedCameras itself, which `fresh` replaces just below
    // (updateDynamicBuffer copies the bytes): no copy of the mirror a frame.
    const std::size_t lastCount = m_cachedCameras.size();
    m_cachedCameras.resize(fresh.size());
    for(std::size_t i = lastCount; i < fresh.size(); i++)
      m_cachedCameras[i] = fresh[i];
    const int64_t prevBytes
        = (int64_t)(m_cachedCameras.size() * sizeof(CameraUBOData));
    res.updateDynamicBuffer(
        m_camerasPrevBuffer, 0, (quint32)prevBytes, m_cachedCameras.data());

    res.updateDynamicBuffer(m_camerasBuffer, 0, (quint32)bytes, fresh.data());
    m_cachedCameras = std::move(fresh);
    m_lastCameraUploadFrame = renderer.frame;

    // The camera UBO is not exposed on an output port: it rides on the
    // geometry as the `camera` auxiliary buffer (attached in rebuildMDI), so
    // try_bind_from_geometry resolves the shader's `uniform camera` input by
    // name without a dedicated cable.
  }

  // Pack the MERGED scene_environment into the env UBO, when it changed.
  void uploadEnvironment(QRhiResourceUpdateBatch& res)
  {
    if(!m_envBuffer || !this->scene.state)
      return;
    const auto& env = this->scene.state->environment;
    EnvParamsUBO gpu{};
    gpu.ambient[0] = env.ambient_color[0];
    gpu.ambient[1] = env.ambient_color[1];
    gpu.ambient[2] = env.ambient_color[2];
    gpu.ambient[3] = env.ambient_intensity;
    gpu.fog_color_density[0] = env.fog.color[0];
    gpu.fog_color_density[1] = env.fog.color[1];
    gpu.fog_color_density[2] = env.fog.color[2];
    gpu.fog_color_density[3] = env.fog.density;
    gpu.fog_range[0] = env.fog.start;
    gpu.fog_range[1] = env.fog.end;
    gpu.fog_range[2] = float(env.fog.mode);
    gpu.fog_range[3] = env.fog.enabled ? 1.f : 0.f;
    gpu.exposure_gamma[0] = env.exposure;
    gpu.exposure_gamma[1] = env.gamma;
    gpu.exposure_gamma[2] = 0.f;
    gpu.exposure_gamma[3] = 0.f;
    if(!m_envSlotSeeded
       || std::memcmp(&gpu, &m_lastEnvUpload, sizeof(EnvParamsUBO)) != 0)
    {
      res.updateDynamicBuffer(m_envBuffer, 0, sizeof(gpu), &gpu);
      m_lastEnvUpload = gpu;
      m_envSlotSeeded = true;
    }
  }

  // Queue the world matrix of every producer transform of the walk, and of
  // the loader lights, whose transform slot this preprocessor holds.
  void stashWorldTransforms(const FlatScene& fs)
  {
    m_pendingWorldXformWrites.clear();
    m_pendingWorldXformWrites.reserve(
        fs.worldTransforms.size() + fs.loaderLights.size());
    for(const auto& wt : fs.worldTransforms)
    {
      WorldTransformMat4 m;
      writeMat4(m.m, wt.world);
      m_pendingWorldXformWrites.emplace_back(wt.transform_slot, m);
    }
    for(const auto& ll : fs.loaderLights)
    {
      const auto it = m_loaderLightSlots.find(ll.light.get());
      if(it == m_loaderLightSlots.end() || !it->second.light.valid()
         || !it->second.transform.valid())
        continue;
      WorldTransformMat4 m;
      writeMat4(m.m, ll.worldTransform);
      m_pendingWorldXformWrites.emplace_back(it->second.transform.slot_index, m);
    }
  }

  // scene_counts SSBO: the authoritative N per SSBO, so shaders do not use
  // .length(), which reports capacity and includes zeroed tail slots after
  // a shrink. Uploaded only when a count changed. light_count is the
  // arena-addressable subset and drives the shaders' index-buffer loop.
  void uploadSceneCounts(QRhiResourceUpdateBatch& res, const FlatScene& fs)
  {
    SceneCountsUBO sc{
        (uint32_t)m_cachedLightIndices.size(),
        (uint32_t)fs.materials.size(),
        (uint32_t)m_mdi.drawCount,
        0u};
    if(std::memcmp(&sc, &m_cachedSceneCounts, sizeof(sc)) != 0)
    {
      // Allocation is Static + StorageBuffer on every backend, so the
      // upload always goes through uploadStaticBuffer — at 16 bytes
      // the difference vs updateDynamicBuffer is negligible anyway.
      res.uploadStaticBuffer(m_sceneCountsBuffer, 0, sizeof(sc), &sc);
      m_cachedSceneCounts = sc;
    }
  }

  void uploadShadowCascades(QRhiResourceUpdateBatch& res)
  {
    // shadow_cascades UBO, straight struct copy from
    // scene_state.shadow_cascades: light_view_proj[8] column-major,
    // split_view_depths[9] compacted into cascade_split_distances[8],
    // cascade_count. Diff-uploaded, so frames without topology or camera
    // changes cost nothing. Published even with cascade_count == 0 so shaders
    // declaring it as INPUT have a valid binding.
    ShadowCascadesUBO sh{};
    if(this->scene.state)
    {
      const auto& src = this->scene.state->shadow_cascades;
      sh.cascade_count
          = std::min<uint32_t>(src.cascade_count,
                               ossia::shadow_cascades_info::max_cascades);
      std::memcpy(
          sh.light_view_proj, src.light_view_proj,
          sizeof(sh.light_view_proj));
      // Shaders sample cascade_split_distances[k] as the far-plane view-space
      // Z of cascade k. The CPU side stores count+1 boundaries in
      // split_view_depths[], where entry k is the NEAR plane of cascade k, so
      // slot k must take boundary k+1.
      const uint32_t kLayoutSlots = ossia::shadow_cascades_info::max_cascades; // 8
      for(uint32_t k = 0; k < kLayoutSlots; ++k)
      {
        sh.cascade_split_distances[k]
            = (k < sh.cascade_count)
                  ? src.split_view_depths[k + 1]
                  : 0.f;
      }
      // The light the cascades belong to, as recorded by Shadow Cascade
      // Setup. When its input had no directional light with a RawLight
      // slot, they go to the first directional light with Cast shadow on;
      // a loader light (glTF, FBX) has the slot this preprocessor gave it.
      if(m_registry
         && m_registry->isLiveIn(src.light_slot, GpuResourceRegistry::Arena::RawLight))
      {
        sh.light_slot = src.light_slot.internal_index;
      }
      else if(m_registry && sh.cascade_count > 0 && this->scene.state->roots)
      {
        auto find = [&](auto& self, const ossia::scene_node& n) -> bool {
          if(!n.children)
            return false;
          for(const auto& p : *n.children)
          {
            if(auto* lc = ossia::get_if<ossia::light_component_ptr>(&p))
            {
              if(*lc && (*lc)->type == ossia::light_type::directional
                 && (*lc)->shadow.enabled)
              {
                if(m_registry->isLiveIn(
                       (*lc)->raw_slot, GpuResourceRegistry::Arena::RawLight))
                {
                  sh.light_slot = (*lc)->raw_slot.internal_index;
                  return true;
                }
                auto it = m_loaderLightSlots.find(lc->get());
                if(it != m_loaderLightSlots.end() && it->second.light.valid())
                {
                  sh.light_slot = it->second.light.slot_index;
                  return true;
                }
              }
            }
            else if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&p))
            {
              if(*sub && self(self, **sub))
                return true;
            }
          }
          return false;
        };
        for(const auto& r : *this->scene.state->roots)
          if(r && find(find, *r))
            break;
      }
    }
    if(!m_shadowCascadesSeeded
       || std::memcmp(&sh, &m_cachedShadowCascades,
                      sizeof(ShadowCascadesUBO)) != 0)
    {
      res.updateDynamicBuffer(
          m_shadowCascadesBuffer, 0, sizeof(sh), &sh);
      m_cachedShadowCascades = sh;
      m_shadowCascadesSeeded = true;
    }
  }

  // What update() does when only lightweight inputs of the scene changed
  // (see IncrementalFlatScene::Change::Lightweight): a camera, a light with
  // its own slot, a transform or a scene-wide setting. The cameras are packed
  // by update() every frame. False when the change reaches something only the
  // full rebuild republishes; nothing was uploaded then.
  bool updateLightweight(QRhiResourceUpdateBatch& res)
  {
    FlatScene& fs = m_flatScene.flat();
    // The published geometry names the environment, shadow and dynamic
    // material textures by pointer.
    if(computeSceneTextureFingerprint() != m_cachedSceneTextureFingerprint
       || computeDynamicSlotFingerprint() != m_cachedDynamicSlotFingerprint)
      return false;

    // A producer material whose slot was freed since the last rebuild is
    // given a loader slot by the full path: the draws still name the freed
    // slot, which another producer may now hold. The walk does not record
    // material slots among its live ones, so this is checked here.
    if(m_registry)
    {
      const auto lostItsSlot = [&](const ossia::material_component* mat) {
        return mat && mat->raw_slot.size != 0 && !m_registry->isLive(mat->raw_slot)
               && !m_loaderMaterialSlots.contains(mat);
      };
      for(const auto& dc : fs.draws)
        if(lostItsSlot(dc.material.get()))
          return false;
      for(const auto& inst : fs.instances)
        if(inst.instance && inst.instance->prototype)
          for(const auto& prim : inst.instance->prototype->primitives)
            if(lostItsSlot(prim.material.get()))
              return false;
    }

    // Loader lights keep the slots the last rebuild gave them; their position
    // among the lights follows the other inputs.
    for(const auto& ll : fs.loaderLights)
    {
      const auto it = m_loaderLightSlots.find(ll.light.get());
      if(it == m_loaderLightSlots.end())
        return false;
      if(it->second.light.valid() && it->second.transform.valid())
        fs.lightArenaSlots[ll.index] = it->second.light.slot_index;
    }
    m_freshLightIndices.clear();
    m_freshLightIndices.reserve(fs.lightArenaSlots.size());
    for(uint32_t s : fs.lightArenaSlots)
      if(s != 0xFFFFFFFFu)
        m_freshLightIndices.push_back(s);
    // Growing scene_light_indices reallocates a buffer the geometry names.
    if(!m_lightIndicesBuffer
       || (int64_t)m_freshLightIndices.size() * 4 > m_lightIndicesCap)
      return false;

    diffUpload(res, m_lightIndicesBuffer, m_cachedLightIndices, m_freshLightIndices);
    uploadEnvironment(res);
    stashWorldTransforms(fs);
    uploadSceneCounts(res, fs);
    uploadShadowCascades(res);
    return true;
  }

  static uint64_t cloudTransformFingerprint(const FlatScene& fs) noexcept
  {
    uint64_t fp = 0;
    for(const auto& d : fs.primitive_clouds)
      if(d.cloud)
        ossia::hash_combine(fp, ossia::hash_bytes(d.worldTransform.constData(), 64));
    return fp;
  }

  // What update() does when the inputs that draw only moved (see
  // IncrementalFlatScene::Change::Transforms): besides what a lightweight
  // change uploads, the model and normal matrices of the draws and instance
  // groups that moved are written over theirs in per_draws, where the last
  // rebuild put them, and the clouds' meta follows. Nothing the published
  // geometry names is reallocated. False when the change reaches something
  // only the full rebuild republishes.
  bool updateTransforms(RenderList& renderer, QRhiResourceUpdateBatch& res)
  {
    const FlatScene& fs = m_flatScene.flat();
    if(!m_mdi.per_draws || m_drawCmds.size() != fs.draws.size()
       || m_instanceCmds.size() != fs.instances.size()
       || m_cachedPerDraws.size() != m_mdi.drawCount)
      return false;
    if(!updateLightweight(res))
      return false;

    // The cmds are visited in increasing order: each run of changed ones is
    // one upload.
    std::size_t runFirst = 0, runEnd = 0;
    const auto flush = [&] {
      if(runEnd > runFirst)
        res.uploadStaticBuffer(
            m_mdi.per_draws, quint32(runFirst * sizeof(PerDrawGPU)),
            quint32((runEnd - runFirst) * sizeof(PerDrawGPU)),
            &m_cachedPerDraws[runFirst]);
    };
    const auto place = [&](uint32_t cmd, const QMatrix4x4& world) {
      if(cmd >= m_cachedPerDraws.size())
        return;
      auto& pd = m_cachedPerDraws[cmd];
      float model[16];
      writeMat4(model, world);
      if(std::memcmp(model, pd.model, sizeof(model)) == 0)
        return;
      packDrawMatrices(pd, world);
      if(cmd != runEnd)
      {
        flush();
        runFirst = cmd;
      }
      runEnd = std::size_t(cmd) + 1;
    };
    for(std::size_t i = 0; i < fs.draws.size(); ++i)
      place(m_drawCmds[i], fs.draws[i].worldTransform);
    for(std::size_t k = 0; k < fs.instances.size(); ++k)
      place(m_instanceCmds[k], fs.instances[k].worldTransform);
    flush();

    const uint64_t cloudTransforms = cloudTransformFingerprint(fs);
    if(cloudTransforms != m_cachedCloudTransformFingerprint)
    {
      refreshPrimitiveCloudMeta(renderer, res, fs);
      m_cachedCloudTransformFingerprint = cloudTransforms;
    }
    g_transformUpdates.fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  void update(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge*) override
  {
    // Re-flatten on content change, not on "a push happened this frame":
    // producers re-push every frame so multi-source scenes stay consistent, and
    // NodeRenderer's merge cache keeps the scene_state shared_ptr stable when
    // no input changed, which makes pointer + version a reliable content test.
    if(m_registry && !m_defaultMaterialUploaded)
    {
      m_registry->uploadDefaultMaterial(res);
      m_defaultMaterialUploaded = true;
    }

    bool needsRebuild = !m_outputSpec.meshes || !m_meshSideValid;
    const bool retryMeshRoom
        = m_meshRoomRetryFrame >= 0 && renderer.frame >= m_meshRoomRetryFrame;
    if(retryMeshRoom)
      needsRebuild = true;
    const bool poolGenerationChanged
        = m_registry && m_registry->texturePool().generation != m_seenPoolGeneration;
    if(poolGenerationChanged)
      needsRebuild = true;
    if(this->scene.state != m_cachedSceneState)
      needsRebuild = true;
    if(this->scene.state && this->scene.state->version != m_cachedVersion)
      needsRebuild = true;
    // Another preprocessor of the output needed a larger index buffer.
    const bool indexStreamReplaced
        = m_publishedIndexBuffer != 0 && m_publishedIndexBuffer != indexStreamId();
    if(indexStreamReplaced)
      needsRebuild = true;

    // Bring the flattened scene up to date when the merged scene changed:
    // the inputs that changed are walked again, the others kept. A pool
    // rebuild may have freed slots an unchanged scene still names: update()
    // checks each input's live slots then, as the full walk did.
    {
      const auto& state = this->scene.state;
      if(state != m_flatSceneState
         || (state && state->version != m_flatSceneVersion) || poolGenerationChanged)
      {
        const auto inputs = this->mergedSceneInputs();
        m_flatSceneChange = std::max(
            m_flatSceneChange,
            m_flatScene.update(
                std::span<const ossia::scene_spec* const>{inputs.data(), inputs.size()},
                this->scene, m_registry));
        m_flatSceneState = state;
        m_flatSceneVersion = state ? state->version : -1;
      }
    }
    // Always refresh the camera UBOs every frame, regardless of whether
    // mesh-rebuild fires: motion-vector reprojection needs a per-frame
    // camera_prev refresh, which the rebuild gate cannot guarantee, and the
    // render size moves on. packAndUploadCameras synthesises a default camera
    // when fs.cameras is empty, so this runs unconditionally — keeps
    // m_camerasBuffer allocated and bound even when no scene producer is
    // wired yet. Once per frame: update() is dispatched once per outgoing
    // edge.
    if(m_lastCameraUploadFrame != renderer.frame)
      packAndUploadCameras(renderer, res, m_flatScene.flat());

    // A camera came or went: the published camera extents are stale.
    const bool cameraCountChanged
        = m_outputSpec.meshes && m_publishedCameraCount != m_cachedCameras.size();
    if(cameraCountChanged)
      needsRebuild = true;

    if(!needsRebuild)
    {
      this->sceneChanged = false;
      return;
    }

    // Only lightweight inputs changed since a rebuild that still stands, or
    // inputs that draw moved: the materials and the published geometry are
    // left alone, and so are the draws but for their matrices.
    const bool lightweight
        = m_meshSideValid && m_outputSpec.meshes && !cameraCountChanged
          && !retryMeshRoom && !indexStreamReplaced
          && m_flatSceneChange != IncrementalFlatScene::Change::Full && m_registry
          && m_registry->texturePool().generation == m_seenPoolGeneration
          && (m_flatSceneChange == IncrementalFlatScene::Change::Transforms
                  ? updateTransforms(renderer, res)
                  : updateLightweight(res));
    m_flatSceneChange = IncrementalFlatScene::Change::None;

    // The walks are done; the expensive work (vertex/index concat + upload)
    // is gated by the mesh fingerprint below.
    if(!lightweight)
    {
      FlatScene& fs = m_flatScene.flat();

      std::vector<uint32_t> materialTagHashes;
      if(this->scene.state && this->scene.state->materials)
      {
        const auto& mats = *this->scene.state->materials;
        materialTagHashes.reserve(mats.size());
        for(const auto& m : mats)
          materialTagHashes.push_back(
              m ? (uint32_t)ossia::hash_string(m->tag) : 0u);
      }

      // Allocate Material arena slots for every loader material (materials
      // entering the scene without a live producer's raw_slot) + upload
      // MaterialGPU bytes. Producer-authored materials already have valid
      // slots kept fresh by their own update(); we skip those here.
      // Slot allocation persists across frames via m_loaderMaterialSlots —
      // cheap cache hit for scenes that don't change. When a material
      // disappears (removed from scene_state.materials), its slot is
      // reclaimed by the garbage-collection pass below.
      // A newly seen material has an empty slot even when it carries the
      // stable_id of one it replaces (the same file parsed again): the
      // materials then count as changed.
      bool loaderSlotsAdded = false;
      if(this->scene.state && m_registry)
      {
        const std::vector<ossia::material_component_ptr> empty_mats;
        const auto& mats = this->scene.state->materials
                               ? *this->scene.state->materials
                               : empty_mats;
        ossia::hash_set<const ossia::material_component*> seen;
        seen.reserve(mats.size() + fs.instances.size());
        const auto register_loader_material
            = [&](const ossia::material_component* mat) {
          if(!mat)
            return;
          seen.insert(mat);
          // Producer-authored material: its own update() maintains the
          // slot contents every frame. Skip.
          if(m_registry->isLive(mat->raw_slot))
            return;
          // Loader material: allocate a slot on first sight, upload
          // packed MaterialGPU bytes. No per-frame re-upload: loader
          // materials are immutable between file-loads, so the slot
          // bytes we wrote on first sight are still valid.
          auto [it, inserted]
              = m_loaderMaterialSlots.emplace(mat, GpuResourceRegistry::Slot{});
          if(inserted)
          {
            loaderSlotsAdded = true;
            it->second = m_registry->allocate(
                GpuResourceRegistry::Arena::Material, sizeof(MaterialGPU));
            // No upload here — textureRefs aren't resolved yet. The
            // upload happens after the rebuildChannel loop, once the
            // per-channel layerMaps know which source lands on which
            // layer. Arena-full case: the GC pass below drops the
            // invalid entry on the next material list change.
          }
        };
        for(const auto& mat_ptr : mats)
          register_loader_material(mat_ptr.get());
        // Instancer prototypes carry their own material_component
        // pointers that aren't in scene_state.materials (they're owned
        // by the prototype mesh_component). Without registering them
        // here, arenaSlotForMaterial(prim.material) falls back to slot
        // 0 (the seedDefaults white-dielectric) and every loader-built
        // instance group renders with that default.
        for(const auto& inst_draw : fs.instances)
        {
          const auto* inst = inst_draw.instance.get();
          if(!inst || !inst->prototype)
            continue;
          for(const auto& prim : inst->prototype->primitives)
            register_loader_material(prim.material.get());
        }
        // Garbage-collect slots whose materials disappeared from the
        // scene. Scanning after the allocation pass ensures entries
        // still present are kept.
        for(auto it = m_loaderMaterialSlots.begin();
            it != m_loaderMaterialSlots.end();)
        {
          if(seen.find(it->first) == seen.end())
          {
            if(it->second.valid())
              m_registry->free(it->second);
            it = m_loaderMaterialSlots.erase(it);
          }
          else
          {
            ++it;
          }
        }
      }

      // Loader lights: the preprocessor acts as their producer, as for loader
      // materials. Their RawLightData and world matrix are written on every
      // rebuild, since the matrix follows the transforms above them.
      if(m_registry)
      {
        ossia::hash_set<const ossia::light_component*> seen;
        seen.reserve(fs.loaderLights.size());
        for(const auto& ll : fs.loaderLights)
        {
          seen.insert(ll.light.get());
          auto& slots = m_loaderLightSlots[ll.light.get()];
          if(!slots.light.valid())
            slots.light = m_registry->allocate(
                GpuResourceRegistry::Arena::RawLight, sizeof(RawLightData));
          if(!slots.transform.valid())
          {
            slots.transform = m_registry->allocate(
                GpuResourceRegistry::Arena::RawTransform, sizeof(RawLocalTransform));
            if(slots.transform.valid())
            {
              RawLocalTransform seed{};
              m_registry->updateSlot(res, slots.transform, &seed, sizeof(seed));
            }
          }
          if(!slots.light.valid() || !slots.transform.valid())
            continue;

          const auto raw = rawLightData(*ll.light, slots.transform.slot_index);
          m_registry->updateSlot(res, slots.light, &raw, sizeof(raw));
          fs.lightArenaSlots[ll.index] = slots.light.slot_index;
        }
        for(auto it = m_loaderLightSlots.begin(); it != m_loaderLightSlots.end();)
        {
          if(seen.find(it->first) == seen.end())
          {
            m_registry->free(it->second.light);
            m_registry->free(it->second.transform);
            it = m_loaderLightSlots.erase(it);
          }
          else
          {
            ++it;
          }
        }
      }

      // Build / refresh every material-texture channel and patch
      // fs.materials[i].textureRefs[ch] with the assigned layer indices, before
      // the scene_materials SSBO upload below.
      //
      // Each channel owns a QRhiTextureArray (sRGB for base color and emissive,
      // linear for MR and normal, see channelFlags). A realloc changes the
      // emitted auxiliary_texture's native_handle, which downstream only picks
      // up when geometryChanged fires, i.e. on a fresh meshes shared_ptr -- so
      // the realloc rolls into the same auxBuffersChanged flag the SSBO-grow
      // path uses, and rebuildMDI() rebuilds the meshes vector.
      //
      // The materials list is fingerprinted once and the equality result passed
      // to each channel.
      std::vector<uint64_t> fingerprint;
      computeMaterialsFingerprint(fingerprint);
      // Append prototype-material identity into the fingerprint so a
      // prototype-only change (model swap, variant select) re-triggers
      // the channel rebuild + upload below.
      for(const auto& inst_draw : fs.instances)
      {
        const auto* inst = inst_draw.instance.get();
        if(!inst || !inst->prototype)
          continue;
        for(const auto& prim : inst->prototype->primitives)
        {
          const auto* mat = prim.material.get();
          fingerprint.push_back(
              mat
                  ? (mat->stable_id != 0
                         ? mat->stable_id
                         : reinterpret_cast<uint64_t>(mat))
                  : 0u);
        }
      }
      const bool sameMaterialsContent
          = (fingerprint == m_cachedMaterialsFingerprint) && !loaderSlotsAdded;

      bool channelReallocated = false;
      if(m_registry)
      {
        // Dynamic slots refresh every frame whatever sameMaterialsContent
        // says: a runtime handle can swap without the outer material pointer
        // changing.
        m_claimedDynamicSlots = 0;
        for(int i = 0; i < ChannelCount; ++i)
          rebuildDynamicSlots(static_cast<MaterialChannel>(i));

        // One pool for every channel, so registration is a single pass over
        // all five before anything is allocated -- see registerChannelRefs.
        auto& pool = m_registry->texturePool();
        if(!sameMaterialsContent || !pool.primaryArray())
        {
          std::vector<LayerMap> previous;
          previous.reserve(pool.buckets.size());
          for(auto& b : pool.buckets)
          {
            previous.push_back(std::move(b.layerMap));
            b.layerMap.clear();
          }

          std::vector<PendingLayer> pendingUploads;
          pendingUploads.reserve(16);
          for(int i = 0; i < ChannelCount; ++i)
            registerChannelRefs(
                static_cast<MaterialChannel>(i), renderer, fs, previous,
                pendingUploads);
          keepClaimedLayers(pool, previous);
          assignNewLayers(pool, pendingUploads);

          channelReallocated
              = allocateAndUploadPool(renderer, res, pendingUploads);
        }
        if(pool.generation != m_seenPoolGeneration)
        {
          channelReallocated = true;
          m_seenPoolGeneration = pool.generation;
        }

        for(int i = 0; i < ChannelCount; ++i)
          patchMaterialRefsFromCache(static_cast<MaterialChannel>(i), fs);
      }
      if(!sameMaterialsContent)
        m_cachedMaterialsFingerprint = std::move(fingerprint);

      // The rebuildChannel loop above ran rebuildDynamicSlots for every
      // channel, so the registry's dynamic-slot table is now final for this
      // frame (sweepStaleDynamicTextureSlots only runs from rebuildMDI, on the
      // full-rebuild branch, and is accounted for when the cache is reseeded
      // there). Snapshot it: a reroute changes nothing else this node looks at.
      const uint64_t freshDynamicSlotFingerprint
          = computeDynamicSlotFingerprint();
      const bool dynamicSlotsChanged
          = (freshDynamicSlotFingerprint != m_cachedDynamicSlotFingerprint);

      // Loader-material arena slot upload: now that rebuildChannel has
      // patched fs.materials[i].textureRefs with the resolved per-channel
      // layer indices, stream each loader material's packed MaterialGPU
      // bytes into its Material arena slot. Producer-authored materials
      // (PBRMesh, MaterialOverride-if-migrated, CSF mesh producers) keep
      // their own slot fresh in their update() hooks — we skip those.
      //
      // Uploads happen only when the materials content actually changed
      // (sameMaterialsContent==false) OR when a channel reallocated and
      // shifted layer indices OR when the dynamic-slot table moved, which
      // renumbers tex_ref_dynamic(slot) without touching either of the other
      // two. Steady-state frames with an unchanged scene touch zero bytes
      // here.
      if(m_registry && this->scene.state
         && (!sameMaterialsContent || channelReallocated
             || dynamicSlotsChanged))
      {
        const std::vector<ossia::material_component_ptr> empty_mats;
        const auto& mats = this->scene.state->materials
                               ? *this->scene.state->materials
                               : empty_mats;
        const std::size_t n
            = std::min(fs.materials.size(), mats.size());
        for(std::size_t i = 0; i < n; ++i)
        {
          const auto* mat = mats[i].get();
          if(!mat)
            continue;
          if(m_registry->isLive(mat->raw_slot))
            continue;  // producer-authored — slot owned by producer
          auto it = m_loaderMaterialSlots.find(mat);
          if(it == m_loaderMaterialSlots.end() || !it->second.valid())
            continue;
          m_registry->updateSlot(
              res, it->second, &fs.materials[i], sizeof(MaterialGPU));
        }
        // Instancer-prototype materials registered above also need
        // their MaterialGPU bytes uploaded — they aren't in
        // fs.materials so we pack on the fly. textureRefs come from the
        // rebuildChannel walk, which also visits prototype materials, so
        // dedup with channel buckets is preserved.
        ossia::hash_set<const ossia::material_component*> uploaded;
        uploaded.reserve(mats.size() + fs.instances.size());
        for(const auto& mp : mats)
          if(mp)
            uploaded.insert(mp.get());
        for(const auto& inst_draw : fs.instances)
        {
          const auto* inst = inst_draw.instance.get();
          if(!inst || !inst->prototype)
            continue;
          for(const auto& prim : inst->prototype->primitives)
          {
            const auto* mat = prim.material.get();
            if(!mat)
              continue;
            if(!uploaded.insert(mat).second)
              continue; // shared with scene material or another prim
            if(m_registry->isLive(mat->raw_slot))
              continue;
            auto it = m_loaderMaterialSlots.find(mat);
            if(it == m_loaderMaterialSlots.end() || !it->second.valid())
              continue;
            MaterialGPU packed = packMaterial(*mat);
            // Patch textureRefs from the per-channel buckets. Mirrors
            // patchMaterialRefsFromCache but inline since prototype
            // materials aren't in fs.materials.
            for(int chi = 0; chi < ChannelCount; ++chi)
            {
              const auto ch = static_cast<MaterialChannel>(chi);
              const auto& channel = texChannel(ch);
              uint32_t ref = tex_ref_none();
              if(const auto* tref = channelRef(ch, *mat); tref)
              {
                if(!tref->source && tref->texture.valid())
                {
                  // Keyed on globalResourceId (see GpuResourceRegistry.cpp).
                  auto* dynTex = static_cast<QRhiTexture*>(
                      tref->texture.native_handle);
                  auto dit = dynTex
                                 ? channel.dynamicSlotMap.find(
                                       dynTex->globalResourceId())
                                 : channel.dynamicSlotMap.end();
                  if(dit != channel.dynamicSlotMap.end())
                    ref = tex_ref_dynamic((uint32_t)dit->second);
                }
                else if(const auto* s = tref->source.get(); s)
                {
                  for(std::size_t bi = 0; bi < channel.buckets.size(); ++bi)
                  {
                    auto bit = channel.buckets[bi].layerMap.find(s);
                    if(bit != channel.buckets[bi].layerMap.end())
                    {
                      ref = tex_ref_static(
                          (uint32_t)bi, (uint32_t)bit->second);
                      break;
                    }
                  }
                }
              }
              if(ch == ChannelOcclusion)
                packed.occlusion_textureRef = ref;
              else
                packed.textureRefs[chi] = ref;
            }
            m_registry->updateSlot(
                res, it->second, &packed, sizeof(MaterialGPU));
          }
        }
      }

      // Ensure the scene-wide SSBOs are large enough; a no-op unless the count
      // grew past the cap.
      //
      // scene_materials_ext and scene_material_uv_xforms are indexed in the
      // shader by Material ARENA SLOT (entries[pd.material_index], parallel to
      // scene_materials, which is the arena), so their CPU side must be sized
      // and filled by arena slot too, not by fs.materials position.
      uint32_t maxArenaSlot = 0;
      if(this->scene.state && this->scene.state->materials)
      {
        for(const auto& m : *this->scene.state->materials)
        {
          if(!m)
            continue;
          maxArenaSlot
              = std::max(maxArenaSlot, arenaSlotForMaterial(m.get()));
        }
      }
      // Instancer / loader prototype materials are not in
      // scene.state->materials but do hold an arena slot, and that slot is what
      // arenaSlotForMaterial -- hence PerDrawGPU.material_index -- resolves to
      // for their draws. Fold those slots into the extent so the aux buffers
      // cover every reachable material_index.
      for(const auto& [mat, slot] : m_loaderMaterialSlots)
      {
        if(slot.valid())
          maxArenaSlot = std::max(maxArenaSlot, slot.slot_index);
      }
      const std::size_t arenaSlotEntries
          = (std::size_t)maxArenaSlot + 1;
      const int64_t matsExtBytes
          = std::max<int64_t>(
              16,
              (int64_t)arenaSlotEntries * sizeof(MaterialExtensionsGPU));
      auto& rhi = *renderer.state.rhi;
      // Track buffer-pointer churn: when grow reallocates any aux buffer we
      // MUST republish m_outputSpec.meshes so downstream's SRB rebinds to
      // the new pointer. Otherwise the sink keeps its old aux.buffer
      // (released via RenderList::releaseBuffer) and reads undefined memory.
      // Channel-array reallocation also counts as an aux change for the
      // purposes of bumping the mesh identity downstream — see the
      // rebuildChannel call above.
      bool auxBuffersChanged = channelReallocated;
      // Returns true on (re)allocation; same prefix-staleness invariant as the
      // static growBuf above. Also zero-fills the new buffer, since Vulkan does
      // not zero a VkBuffer on creation and these SSBOs are sparsely uploaded.
      auto grow = [&](QRhiBuffer*& buf, int64_t& cap, int64_t need, const char* nm) {
        if(buf && cap >= need) return false;
        int64_t newCap = cap > 0 ? cap : 16;
        while(newCap < need) newCap *= 2;
        if(buf) renderer.releaseBuffer(buf);
        buf = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, newCap);
        buf->setName(nm);
        buf->create();
        // Zero-fill via the thread-local zero pool (see RhiClearBuffer.hpp).
        RhiClearBuffer::clearBuffer(rhi, res, buf, 0, (quint32)newCap);
        cap = newCap;
        auxBuffersChanged = true;
        return true;
      };
      // scene_lights points at the RawLight arena (fixed capacity) and
      // scene_materials at the Material arena — no grow here for either.
      // Realloc → clear the diffUpload mirror so the freshly-allocated
      // GPU buffer's prefix isn't left as garbage.
      if(grow(m_materialsExtBuffer, m_materialsExtCap, matsExtBytes,
              "ScenePreprocessor::materials_ext"))
        m_cachedMaterialExt.clear();

      // Per-material UV transforms (KHR_texture_transform). Sized by
      // arena-slot count (see comment above scene_materials_ext); the
      // freshMaterialUVTransforms vector built below uses the same
      // indexing.
      const int64_t uvXformBytes
          = std::max<int64_t>(
              16,
              (int64_t)arenaSlotEntries * sizeof(MaterialUVTransformGPU));
      if(grow(m_materialUVTransformsBuffer, m_materialUVTransformsCap, uvXformBytes,
              "ScenePreprocessor::material_uv_xforms"))
        m_cachedMaterialUVTransforms.clear();
      std::size_t placedMaterials = 0;
      if(this->scene.state && this->scene.state->materials)
        for(const auto& m : *this->scene.state->materials)
          placedMaterials += m && hasPlacedExtTexture(*m);
      const int64_t wrapBytes = std::max<int64_t>(
          16, int64_t(arenaSlotEntries + placedMaterials * kExtPlacementRows)
                  * sizeof(MaterialWrapGPU));
      if(grow(m_materialWrapBuffer, m_materialWrapCap, wrapBytes,
              "ScenePreprocessor::material_wrap"))
        m_cachedMaterialWraps.clear();
      // scene_light_indices: compact uint array of arena slot indices.
      // Count the lights with valid arena slots (filter out 0xFFFFFFFF
      // sentinels from producer-less lights).
      std::vector<uint32_t> freshLightIndices;
      freshLightIndices.reserve(fs.lightArenaSlots.size());
      for(uint32_t s : fs.lightArenaSlots)
        if(s != 0xFFFFFFFFu)
          freshLightIndices.push_back(s);
      // 16 KiB floor = 4096 light index slots, so override CSFs can publish up
      // to 4k procedural lights without clamping to the scene-graph-derived
      // size. Must stay equal to Arena::RawLight's slot count * 4 bytes: too
      // low and procedural CSFs clamp early, too high and scene_light_indices
      // names slots past the arena.
      const int64_t lightIdxBytes
          = std::max<int64_t>(16384, (int64_t)freshLightIndices.size() * 4);
      if(grow(m_lightIndicesBuffer, m_lightIndicesCap, lightIdxBytes,
              "ScenePreprocessor::light_indices"))
        m_cachedLightIndices.clear();

      std::vector<WorldTransformMat4> freshJointMatrices;
      for(const auto& sk : fs.skins)
        for(const auto& m : sk.joint_matrices)
          writeMat4(freshJointMatrices.emplace_back().m, m);
      const int64_t jointBytes = std::max<int64_t>(
          sizeof(WorldTransformMat4),
          (int64_t)freshJointMatrices.size() * sizeof(WorldTransformMat4));
      if(grow(m_jointMatricesBuffer, m_jointMatricesCap, jointBytes,
              "ScenePreprocessor::joint_matrices"))
        m_cachedJointMatrices.clear();

      // scene_counts: 16 bytes, allocated once, Static + StorageBuffer.
      //
      // SSBO only, no UBO half: QRhi forbids Dynamic + StorageBuffer, and
      // Static + UniformBuffer fails create() on D3D11 and GLES, which do not
      // support NonDynamicUniformBuffers. All bundled shaders therefore declare
      // scene_counts as a storage buffer -- rasterizers with
      // TYPE: "storage", ACCESS: "read_only"; nested AUXILIARY declarations,
      // where SSBO is the default kind, with just ACCESS: "read_only";
      // override-CSFs that write it with ACCESS: "read_write".
      //
      // scene_counts.light_count reads identically either way: std140 and
      // std430 agree on a 4-uint struct. A shader author may still declare
      // TYPE: "uniform", but then owns the backend-support question.
      if(!m_sceneCountsBuffer)
      {
        m_sceneCountsBuffer = rhi.newBuffer(
            QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
            sizeof(SceneCountsUBO));
        m_sceneCountsBuffer->setName("ScenePreprocessor::scene_counts");
        m_sceneCountsBuffer->create();
        // Zero-fill: Vulkan doesn't initialise VkBuffer memory. Until
        // the first scene_counts upload (gated below on actual count
        // changes), shaders reading scene_counts.light_count etc. would
        // see device-memory garbage — wildly different per resize as the
        // freshly allocated buffer lands on a different memory page.
        // SceneCountsUBO is a POD-of-uint32 — the all-zeros pattern
        // matches its default-constructed state.
        RhiClearBuffer::clearBuffer(
            rhi, res, m_sceneCountsBuffer, 0, sizeof(SceneCountsUBO));
      }

      // Allocate the shadow_cascades UBO once (560 B, never grows). Lazy:
      // only materialise the buffer when a scene actually authors cascades
      // — the vast majority of scenes without shadow-receiving rasterizers
      // pay zero GPU memory for this path.
      if(!m_shadowCascadesBuffer)
      {
        m_shadowCascadesBuffer = rhi.newBuffer(
            QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
            sizeof(ShadowCascadesUBO));
        m_shadowCascadesBuffer->setName("ScenePreprocessor::shadow_cascades");
        m_shadowCascadesBuffer->create();
        // Zero-fill so a no-shadow-cascade scene reads cascade_count=0
        // (the shader's "skip shadow sampling" sentinel) instead of
        // device-memory garbage on the first frame after a fresh
        // RenderList. RhiClearBuffer auto-routes Dynamic UBOs through
        // chunked updateDynamicBuffer (cap 65535 B per call); 560 B
        // here fits in a single chunk.
        RhiClearBuffer::clearBuffer(
            rhi, res, m_shadowCascadesBuffer, 0, sizeof(ShadowCascadesUBO));
      }

      // The camera QRhiBuffer is allocated at the top of update(), so by
      // the time rebuildMDI runs below, m_camerasBuffer is non-null and
      // ready to be attached as an aux on the emitted geometry.

      // Pack the MERGED scene_environment into our own Env arena slot.
      // merge_scenes composes every producer's contribution field by field via
      // the params_set bitmask, so this->scene.state->environment is the final
      // state. Producers still write their own slots for any consumer wanting
      // per-producer data, but the scene_environment binding points here.
      if(!m_envBuffer)
      {
        m_envBuffer = rhi.newBuffer(
            QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(EnvParamsUBO));
        m_envBuffer->setName("ScenePreprocessor::env");
        if(m_envBuffer->create())
        {
          RhiClearBuffer::clearBuffer(rhi, res, m_envBuffer, 0, sizeof(EnvParamsUBO));
        }
        else
        {
          qWarning("ScenePreprocessor: could not create the env uniform buffer");
          delete m_envBuffer;
          m_envBuffer = nullptr;
        }
        m_envSlotSeeded = false;
      }
      uploadEnvironment(res);

      // Upload this preprocessor's private world-transforms buffer.
      // Per-preprocessor (not a shared registry arena) because two
      // preprocessors consuming different filtered views of the same
      // source scene legitimately compute different world matrices
      // for the same scene_transform — a shared arena would have them
      // stomp. Layout: indexed by the RawTransform arena slot index
      // (not walk order). Consumer shaders / compute passes read
      // `world_transforms.data[slot_index]` for any light / particle /
      // effect that needs slot-addressable world-space composition.
      {
        auto& rhi = *renderer.state.rhi;
        // Size to the full RawTransform arena capacity — sparse, but
        // bounded (16384 slots × 64 B = 1 MiB). Slot-indexed lookup
        // gives O(1) addressing without a per-frame translation table.
        const uint32_t xform_slot_count
            = renderer.registry().arenaSlotCount(
                GpuResourceRegistry::Arena::RawTransform);
        const int64_t want_bytes
            = (int64_t)xform_slot_count * (int64_t)sizeof(WorldTransformMat4);
        if(!m_worldTransformsBuffer || m_worldTransformsCap < want_bytes)
        {
          if(m_worldTransformsBuffer)
            renderer.releaseBuffer(m_worldTransformsBuffer);
          if(m_worldTransformsPrevBuffer)
            renderer.releaseBuffer(m_worldTransformsPrevBuffer);
          // QRhi forbids Dynamic + StorageBuffer — the SSBO path is
          // host-coherent differently from a Dynamic UBO's per-frame
          // rotation. Static + uploadStaticBuffer is the correct pair.
          m_worldTransformsBuffer = rhi.newBuffer(
              QRhiBuffer::Static, QRhiBuffer::StorageBuffer, (quint32)want_bytes);
          m_worldTransformsBuffer->setName("ScenePreprocessor::world_transforms");
          m_worldTransformsBuffer->create();
          // Prev buffer: same shape as current, sampled alongside it
          // as the `world_transforms_prev` aux for motion-vector /
          // TAA / reprojection shaders. Populated each frame by a
          // single GPU-side copyBuffer in runInitialPasses — see
          // m_worldTransformsPrevBuffer doc for the deferred-write
          // ordering that keeps the copy reading frame-N-1 data.
          m_worldTransformsPrevBuffer = rhi.newBuffer(
              QRhiBuffer::Static, QRhiBuffer::StorageBuffer, (quint32)want_bytes);
          m_worldTransformsPrevBuffer->setName(
              "ScenePreprocessor::world_transforms_prev");
          m_worldTransformsPrevBuffer->create();
          // Zero-fill both buffers. world_transforms is sparse: only slots
          // used by an actual scene_transform get written, and a fresh
          // RenderList hands out a VkBuffer holding device-memory garbage, so
          // any consumer indexing world_transforms.data[L.transform_slot] for
          // an unpopulated slot reads it. _prev matters too, since the
          // copyBuffer(current -> prev) on the first frame would propagate it.
          //
          // RhiClearBuffer's batch variant pulls from the thread-local zero
          // pool, so both 1 MiB clears reuse one backing vector.
          RhiClearBuffer::clearBuffer(
              rhi, res, m_worldTransformsBuffer, 0, (quint32)want_bytes);
          RhiClearBuffer::clearBuffer(
              rhi, res, m_worldTransformsPrevBuffer, 0, (quint32)want_bytes);
          m_worldTransformsCap = want_bytes;
        }
        // Sparse upload: one small write per scene_transform. Typical
        // scene has 1-50 transforms, so this is cheaper than packing
        // into a contiguous staging buffer. The arena-slot offsets
        // naturally cluster at the low indices (free-list LIFO stack
        // pops 0, 1, 2, … first) so uploads are cache-friendly.
        //
        // The actual uploadStaticBuffer is DEFERRED to runInitialPasses
        // so the prev-snapshot copyBuffer (which runs ahead of the
        // submitted writes) reads frame N-1 contents of current. Here
        // we just stash (slot, matrix) pairs; runInitialPasses drains
        // the list into the post-snapshot resource batch.
        stashWorldTransforms(fs);
      }

      // Pack per-draw data: one struct copy plus one aabb copy per draw.
      // pd.material_index is the Material-arena slot from arenaSlotForMaterial,
      // the same helper rebuildMDI uses, so the encoding matches on both paths.
      // transform_slot, skeleton_offset and per_draw_bounds are packed in
      // lockstep so the sidecar stays in sync for downstream culling CSFs.
      std::vector<uint32_t> fastSkinJointOffsets;
      fastSkinJointOffsets.reserve(fs.skins.size());
      {
        uint32_t running = 0;
        for(const auto& sk : fs.skins)
        {
          fastSkinJointOffsets.push_back(running);
          running += (uint32_t)sk.joint_matrices.size();
        }
      }

      std::vector<PerDrawGPU> freshPerDraws;
      std::vector<PerDrawBoundsGPU> freshPerDrawBounds;
      freshPerDraws.reserve(fs.draws.size());
      freshPerDrawBounds.reserve(fs.draws.size());
      // Which cmd each draw lands in, as rebuildMDI would number them: the
      // fast path keeps m_drawCmds in step with it, so updateTransforms
      // writes a moved draw's matrices over its own cmd after draws that
      // emit nothing, which the mesh fingerprint does not see, were reordered.
      std::vector<uint32_t> freshDrawCmds(fs.draws.size(), kCmdSkipped);
      for(std::size_t di = 0; di < fs.draws.size(); ++di)
      {
        const auto& dc = fs.draws[di];
        // Mirror emitDraw's skip predicate exactly: a draw with
        // no usable positions, or with unusable indices, is dropped by
        // rebuildMDI and therefore occupies NO per_draws slot. Filtering the
        // fast-path mirror only by `vertices > 0` would keep such draws and
        // shift every following slot, so diffUpload would write a draw's
        // model matrix into its neighbour's GPU slot.
        if(!dc.mesh || dc.mesh->vertices <= 0 || !m_registry)
          continue;
        if(!meshEmitsDraw(*dc.mesh, gpuIndexRules(*renderer.state.rhi)))
          continue;
        PerDrawGPU pd{};
        packDrawMatrices(pd, dc.worldTransform);
        pd.material_index = arenaSlotForMaterial(dc.material.get());
        // tag_hash is keyed on the scene-material index (CPU-only
        // per-pass filter — not shader-visible as material identity).
        pd.tag_hash
            = (dc.materialIndex >= 0
               && (std::size_t)dc.materialIndex < materialTagHashes.size())
                ? materialTagHashes[dc.materialIndex]
                : 0u;
        pd.transform_slot = dc.transform_slot;
        pd.skeleton_offset
            = (dc.skinIndex >= 0
               && (std::size_t)dc.skinIndex < fastSkinJointOffsets.size())
                  ? fastSkinJointOffsets[dc.skinIndex]
                  : 0xFFFFFFFFu;
        freshDrawCmds[di] = uint32_t(freshPerDraws.size());
        freshPerDraws.push_back(pd);
        freshPerDrawBounds.push_back(packBounds(dc.local_bounds));
      }

      // Mesh fingerprint: the sequence of DrawCall::stable_id, i.e. the
      // addresses of the source mesh_primitives backing each draw. Those are
      // invariant while the mesh_component shared_ptrs and their primitives
      // vectors are, so walking the same tree twice gives identical
      // fingerprints. (dc.mesh is a fresh primitiveToGeometry() wrapper and
      // differs every frame.)
      //
      // The upstream GPU-resident attribute buffer handles are mixed in too:
      // m_pendingGpuCopies holds raw QRhiBuffer* captured at rebuildMDI time
      // and re-issued every frame, so an upstream buffer rebuild behind an
      // unchanged mesh_primitive address must force a full rebuild rather than
      // let the queue copy from a freed buffer.
      //
      // The counts and the source layout of those copies are mixed in as
      // well: the draw's indirect command and its slab are sized from the
      // vertex and index counts, and each queued copy reads at the offset
      // and stride it was given. A producer resizing its buffer in place, or
      // keeping its stable_id across a new vertex count, changes them alone.
      //
      // So is what rebuildMDI derives from each draw's material besides
      // per_draws, which the fast path diff-uploads: the blend bit, which
      // places the _blend_draw_cmds range, and the (tag_hash,
      // material_index) pair of draw_filter_keys. A material that keeps its
      // slot, its tag and its alpha mode, as one changing its colour does,
      // stays on the fast path.
      std::vector<uint64_t> freshMeshFingerprint;
      freshMeshFingerprint.reserve(fs.draws.size() * 11);
      for(std::size_t di = 0; di < fs.draws.size(); ++di)
      {
        const auto& dc = fs.draws[di];
        if(dc.mesh && dc.mesh->vertices > 0 && dc.stable_id)
        {
          const auto& mesh = *dc.mesh;
          const bool blend
              = dc.material && dc.material->alpha == ossia::alpha_mode::blend;
          freshMeshFingerprint.push_back(dc.stable_id);
          // The vertex count is a positive int: bit 63 is free for the
          // blend bit.
          freshMeshFingerprint.push_back(
              (uint64_t(blend) << 63)
              | (uint64_t(uint32_t(mesh.vertices)) << 32)
              | uint64_t(uint32_t(mesh.indices)));
          const uint32_t cmd = freshDrawCmds[di];
          freshMeshFingerprint.push_back(
              cmd != kCmdSkipped
                  ? (uint64_t(freshPerDraws[cmd].tag_hash) << 32)
                        | uint64_t(freshPerDraws[cmd].material_index)
                  : 0u);
          // One entry per GPU source: its QRhiBuffer*, 0 when the
          // attribute is CPU-sourced or missing, then for a buffer its
          // offset, stride and format. A swap from CPU to GPU sourcing or
          // any change of the copy's source mismatches, and rebuildMDI
          // repopulates m_pendingGpuCopies.
          const auto pushSource = [&](const GpuAttrView& v, uint32_t format) {
            freshMeshFingerprint.push_back(reinterpret_cast<uintptr_t>(v.buf));
            if(v.buf)
              freshMeshFingerprint.push_back(
                  (uint64_t(uint32_t(v.src_offset)) << 32)
                  | (uint64_t(uint16_t(v.byte_stride)) << 16)
                  | uint64_t(uint16_t(format)));
          };
          const auto pushAttribute = [&](ossia::attribute_semantic sem) {
            const auto v = extractGpuAttribute(mesh, sem);
            const auto* a = v.buf ? mesh.find(sem) : nullptr;
            pushSource(v, a ? uint32_t(a->format) : 0u);
          };
          pushAttribute(ossia::attribute_semantic::position);
          pushAttribute(ossia::attribute_semantic::normal);
          pushAttribute(ossia::attribute_semantic::texcoord0);
          pushAttribute(ossia::attribute_semantic::tangent);
          pushAttribute(ossia::attribute_semantic::color0);
          pushAttribute(ossia::attribute_semantic::texcoord1);
          pushSource(extractGpuIndices(mesh, {}), uint32_t(mesh.index.format));
        }
      }

      // Cloud fingerprint: rebuildPrimitiveClouds only runs on the full-rebuild
      // branch, so any change to the published bucket geometries must mismatch
      // this: raw_data identity and content version, primitive_count,
      // transform_slot and the format_id-derived bucket key. Count is mixed
      // first so a pure add or remove is always detected. The world matrices
      // only reach cloud_meta and the bucket bounds: they have their own
      // fingerprint, which the fast path follows.
      uint64_t freshCloudFingerprint = 0;
      const uint64_t freshCloudTransformFingerprint = cloudTransformFingerprint(fs);
      ossia::hash_combine(
          freshCloudFingerprint, (uint64_t)fs.primitive_clouds.size());
      for(const auto& d : fs.primitive_clouds)
      {
        if(!d.cloud)
        {
          ossia::hash_combine(freshCloudFingerprint, (uint64_t)0);
          continue;
        }
        ossia::hash_combine(freshCloudFingerprint, primitiveCloudBucketKey(*d.cloud));

        const auto* raw = d.cloud->raw_data.get();
        ossia::hash_combine(freshCloudFingerprint, (uint64_t)(uintptr_t)raw);
        const uint64_t content_id
            = raw ? (raw->content_hash != 0 ? raw->content_hash
                                            : (uint64_t)raw->dirty_index)
                  : 0u;
        ossia::hash_combine(freshCloudFingerprint, content_id);
        // GPU-resident rows: the copy source m_pendingGpuCopies re-issues every
        // frame. A producer reallocating it behind the same buffer_resource
        // left the queue copying from the old buffer, possibly freed.
        if(raw)
          if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&raw->resource))
          {
            ossia::hash_combine(
                freshCloudFingerprint, (uint64_t)(uintptr_t)gpu->native_handle);
            ossia::hash_combine(freshCloudFingerprint, (uint64_t)gpu->byte_offset);
            ossia::hash_combine(freshCloudFingerprint, (uint64_t)gpu->byte_size);
          }
        ossia::hash_combine(
            freshCloudFingerprint, (uint64_t)d.cloud->primitive_count);
        ossia::hash_combine(
            freshCloudFingerprint, (uint64_t)d.transform_slot);
      }

      // scene_data fingerprint: name, payload identity and version, and the
      // borrowed GPU handle and range or the CPU bytes and size, so a new
      // payload, a bumped dirty_index or a reallocated producer buffer
      // republishes (the fast path keeps the last rebuild's buffers).
      uint64_t freshSceneDataFingerprint = 0;
      ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)fs.scene_data.size());
      for(const auto& sd : fs.scene_data)
      {
        if(!sd)
        {
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)0);
          continue;
        }
        ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)ossia::hash_string(sd->name));
        ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)sd->dirty_index);
        ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)(uintptr_t)sd->data.get());
        if(!sd->data)
          continue;
        if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&sd->data->resource))
        {
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)(uintptr_t)gpu->native_handle);
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)gpu->byte_offset);
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)gpu->byte_size);
        }
        else if(auto* cpu = ossia::get_if<ossia::buffer_data>(&sd->data->resource))
        {
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)(uintptr_t)cpu->data.get());
          ossia::hash_combine(freshSceneDataFingerprint, (uint64_t)cpu->byte_size);
        }
      }

      // Pack per-material UV transforms (KHR_texture_transform) and material
      // extensions. The shader reads both as entries[pd.material_index], where
      // material_index is the Material arena slot, so these must be
      // arena-slot-indexed rather than fs.materials-indexed -- a one-material
      // scene whose loader material lands at arena slot 1 would otherwise read
      // out of bounds.
      std::vector<MaterialUVTransformGPU> freshMaterialUVTransforms(
          arenaSlotEntries);
      std::vector<MaterialExtensionsGPU> freshMaterialExtensions(
          arenaSlotEntries);
      std::vector<MaterialWrapGPU> freshMaterialWraps(arenaSlotEntries);
      if(this->scene.state && this->scene.state->materials)
      {
        const auto& mats = *this->scene.state->materials;
        auto pack_xform = [](float* dst_offset_scale, float* dst_rot,
                             const ossia::texture_ref& tr) {
          dst_offset_scale[0] = tr.uv_transform.offset[0];
          dst_offset_scale[1] = tr.uv_transform.offset[1];
          dst_offset_scale[2] = tr.uv_transform.scale[0];
          dst_offset_scale[3] = tr.uv_transform.scale[1];
          *dst_rot = tr.uv_transform.rotation;
        };
        for(std::size_t i = 0; i < mats.size(); ++i)
        {
          if(!mats[i])
            continue;
          const uint32_t slot = arenaSlotForMaterial(mats[i].get());
          if(slot >= arenaSlotEntries)
            continue;
          auto& g = freshMaterialUVTransforms[slot];
          pack_xform(g.bc_offset_scale,     &g.rotations0[0], mats[i]->base_color_texture);
          pack_xform(g.mr_offset_scale,     &g.rotations0[1], mats[i]->metallic_roughness_texture);
          pack_xform(g.normal_offset_scale, &g.rotations0[2], mats[i]->normal_texture);
          pack_xform(g.em_offset_scale,     &g.rotations0[3], mats[i]->emissive_texture);
          pack_xform(g.occ_offset_scale,    &g.rotations1[0], mats[i]->occlusion_texture);
          g.rotations1[1] = mats[i]->normal_scale;

          const auto& m = *mats[i];
          if(hasPlacedExtTexture(m) && freshMaterialWraps[slot].words[3] == 0)
          {
            const std::size_t first = freshMaterialWraps.size();
            freshMaterialWraps.resize(first + kExtPlacementRows);
            freshMaterialWraps[slot].words[3] = uint32_t(first);
            for(const auto& ext : kExtTextureSlots)
            {
              const auto& tr = ext.accessor(m);
              const auto& x = tr.uv_transform;
              const float place[4]{x.offset[0], x.offset[1], x.scale[0], x.scale[1]};
              auto* row = &freshMaterialWraps[first + 2 * ext.slot];
              std::memcpy(row[0].words, place, sizeof(place));
              std::memcpy(&row[1].words[0], &x.rotation, sizeof(float));
              row[1].words[1] = std::min<uint32_t>(tr.texcoord_set, 1u);
            }
          }

          auto& w = freshMaterialWraps[slot];
          w.words[0] = wrapBits(m.base_color_texture)
                       | (wrapBits(m.metallic_roughness_texture) << 4)
                       | (wrapBits(m.normal_texture) << 8)
                       | (wrapBits(m.emissive_texture) << 12)
                       | (wrapBits(m.occlusion_texture) << 16);
          for(const auto& ext : kExtTextureSlots)
            w.words[1 + ext.slot / 8]
                |= wrapBits(ext.accessor(m)) << (4 * (ext.slot % 8));

          // Material extensions are already packed by flattenScene at
          // fs.material_extensions[i]; copy into the arena-slot index.
          if(i < fs.material_extensions.size())
            freshMaterialExtensions[slot] = fs.material_extensions[i];
        }
      }

      const uint64_t freshSceneTextureFingerprint
          = computeSceneTextureFingerprint();
      const uint64_t freshInjectFingerprint = computeInjectFingerprint();
      const bool meshesUnchanged
          = (freshMeshFingerprint == m_cachedMeshFingerprint)
            && m_outputSpec.meshes
            // If any aux buffer was just reallocated we need to republish
            // the output geometry so downstream picks up the new pointers.
            // rebuildMDI does this cleanly by building a fresh geometry
            // with wrapGpu() wrappers over the current buffer pointers.
            && !auxBuffersChanged
            // The camera count changed: the `camera` / `camera_prev` extents
            // consumers bind are republished by rebuildMDI only.
            && m_publishedCameraCount == m_cachedCameras.size()
            // Meshes left out for want of room may fit now.
            && !retryMeshRoom
            // The published geometry names the buffer the indices were in.
            && !indexStreamReplaced
            // The dynamic texture-slot table moved: the published geometry's
            // "<channel>Dyn<slot>" auxiliary_textures name the OLD
            // QRhiTexture*s, and downstream only re-resolves them on
            // geometryChanged, which is shared_ptr identity on
            // m_outputSpec.meshes (NodeRenderer.cpp). Only rebuildMDI
            // republishes that vector, so a reroute has to leave the fast
            // path on its own account.
            && !dynamicSlotsChanged
            // An environment or shadow texture was replaced: the published
            // "skybox" / "irradiance_map" / ... auxiliary_textures name the
            // old QRhiTexture*, which its producer has released.
            && freshSceneTextureFingerprint == m_cachedSceneTextureFingerprint
            // Cloud set unchanged: rebuildPrimitiveClouds only
            // runs on the full-rebuild branch and re-appends its bucket
            // geometries onto the freshly rebuilt mesh list, so any cloud
            // add / remove / re-upload must drop us off the fast path.
            && (freshCloudFingerprint == m_cachedCloudFingerprint)
            // scene_data payloads are published by rebuildMDI only.
            && freshSceneDataFingerprint == m_cachedSceneDataFingerprint
            // InjectBuffer / InjectTexture entries are published by
            // rebuildMDI only: a producer that reallocated one would leave
            // the published geometry naming the old, released handle.
            && freshInjectFingerprint == m_cachedInjectFingerprint
            // freshPerDraws / freshMeshFingerprint cover fs.draws only;
            // fs.instances cmds are processed exclusively inside rebuildMDI(),
            // so any instance group, present now or in the cmds the last
            // rebuild emitted, forces the full rebuild.
            && fs.instances.empty() && m_mdi.instanceCmdCount == 0;

      if(meshesUnchanged)
      {
        // Fast path: diff-upload only the small scene-level SSBOs. The big
        // vertex/index/indirect buffers are untouched and m_outputSpec.meshes
        // keeps the same shared_ptr, so downstream does not even flag
        // geometryChanged. scene_lights is the RawLight arena, kept fresh by
        // producers; only the compact indices list needs uploading.
        diffUpload(res, m_lightIndicesBuffer, m_cachedLightIndices,
                   freshLightIndices);
        // scene_materials: producer + loader-material upload pass
        // above already pushed MaterialGPU bytes into the Material
        // arena. Nothing to diff-upload here.
        diffUpload(res, m_materialsExtBuffer, m_cachedMaterialExt,
                   freshMaterialExtensions);
        diffUpload(res, m_materialUVTransformsBuffer,
                   m_cachedMaterialUVTransforms, freshMaterialUVTransforms);
        diffUpload(res, m_materialWrapBuffer, m_cachedMaterialWraps,
                   freshMaterialWraps);
        diffUpload(res, m_mdi.per_draws,   m_cachedPerDraws,  freshPerDraws);
        m_drawCmds = std::move(freshDrawCmds);
        diffUpload(
            res, m_jointMatricesBuffer, m_cachedJointMatrices, freshJointMatrices);
        // per_draw_bounds is static across a frame (local-space AABB,
        // never changes per-frame for the same topology) — on the fast
        // path the mirror and fresh arrays match element-for-element and
        // diffUpload short-circuits to zero uploads. Kept in the fast path
        // so a material swap re-picking a primitive variant with different
        // bounds still uploads.
        diffUpload(res, m_mdi.per_draw_bounds, m_cachedPerDrawBounds,
                   freshPerDrawBounds);
        if(freshCloudTransformFingerprint != m_cachedCloudTransformFingerprint)
        {
          refreshPrimitiveCloudMeta(renderer, res, fs);
          m_cachedCloudTransformFingerprint = freshCloudTransformFingerprint;
        }
      }
      else
      {
        // Something structural changed (meshes added/removed/reordered).
        // Fall back to the full rebuild path. scene_lights arena bytes
        // are maintained by each Light producer's update() hook — we
        // only push the compacted indices list here.
        if(!freshLightIndices.empty())
          res.uploadStaticBuffer(
              m_lightIndicesBuffer, 0,
              freshLightIndices.size() * sizeof(uint32_t),
              freshLightIndices.data());
        // scene_materials: arena upload already happened above (see
        // the "loader-material arena slot upload" block).
        if(!freshMaterialExtensions.empty())
          res.uploadStaticBuffer(
              m_materialsExtBuffer, 0,
              freshMaterialExtensions.size() * sizeof(MaterialExtensionsGPU),
              freshMaterialExtensions.data());
        if(!freshMaterialUVTransforms.empty())
          res.uploadStaticBuffer(
              m_materialUVTransformsBuffer, 0,
              freshMaterialUVTransforms.size() * sizeof(MaterialUVTransformGPU),
              freshMaterialUVTransforms.data());
        if(!freshMaterialWraps.empty())
          res.uploadStaticBuffer(
              m_materialWrapBuffer, 0,
              freshMaterialWraps.size() * sizeof(MaterialWrapGPU),
              freshMaterialWraps.data());

        if(!freshJointMatrices.empty())
          res.uploadStaticBuffer(
              m_jointMatricesBuffer, 0,
              freshJointMatrices.size() * sizeof(WorldTransformMat4),
              freshJointMatrices.data());

        m_meshRoomRetryFrame = -1;
        if(!retryMeshRoom)
          m_meshRoomRetries = 0;
        rebuildMDI(renderer, res, fs, materialTagHashes);
        rebuildPrimitiveClouds(renderer, res, fs);

        // Seed the CPU mirrors from the fresh data so subsequent frames
        // can take the fast path via diffUpload.
        //
        // The dynamic-slot fingerprint is RE-read here rather than seeded from
        // freshDynamicSlotFingerprint: rebuildMDI runs sweepMeshSlabs, which
        // sweeps orphaned dynamic slots to null, so the table the aux entries
        // were just built from is the post-sweep one. Seeding the pre-sweep
        // value would report a phantom change on the next frame.
        m_cachedDynamicSlotFingerprint = computeDynamicSlotFingerprint();
        m_cachedSceneTextureFingerprint = freshSceneTextureFingerprint;
        m_cachedMeshFingerprint = std::move(freshMeshFingerprint);
        m_cachedCloudFingerprint = freshCloudFingerprint;
        m_cachedCloudTransformFingerprint = freshCloudTransformFingerprint;
        m_cachedSceneDataFingerprint = freshSceneDataFingerprint;
        m_cachedInjectFingerprint = freshInjectFingerprint;
        m_cachedLightIndices = std::move(freshLightIndices);
        m_cachedMaterialExt = std::move(freshMaterialExtensions);
        m_cachedMaterialUVTransforms = std::move(freshMaterialUVTransforms);
        m_cachedMaterialWraps = std::move(freshMaterialWraps);
        m_cachedJointMatrices = std::move(freshJointMatrices);
        // m_cachedPerDraws / m_cachedPerDrawBounds are NOT seeded here:
        // rebuildMDI() already assigned them from acc.perDraws (the
        // actually-emitted set, after emitDraw's skip predicate), so the
        // mirror matches the GPU per_draws layout slot-for-slot. Seeding
        // from freshPerDraws (filtered only by vertices>0) would reintroduce
        // the slot divergence whenever a draw was skipped.
      }

      // Camera + Env UBOs are packed above, before rebuildMDI, so that the
      // geometry's auxiliary entries reference valid buffer pointers. The
      // pre-sized capacity keeps those pointers stable across parameter
      // changes on the fast path (no re-rebuild needed).

      uploadSceneCounts(res, fs);
      uploadShadowCascades(res);
      m_meshSideValid = true;
    }

    m_cachedSceneState = this->scene.state;
    m_cachedVersion = this->scene.state ? this->scene.state->version : -1;
    this->sceneChanged = false;

    // Skybox + texture-channel changes propagate through the geometry's
    // auxiliary_texture entries on Geometry Out — consumer shaders
    // re-resolve pointers per frame via try_bind_texture_from_geometry.
    // This also bumps mesh identity on channel-array realloc so
    // downstream's update() reruns without missing a rebind.
  }

  quint64 indexStreamId() const noexcept
  {
    const auto* buffer
        = m_registry
              ? m_registry->meshStreamBuffer(GpuResourceRegistry::MeshStream::Indices)
              : nullptr;
    return buffer ? buffer->globalResourceId() : 0;
  }

  // Resolve an MDI attribute enum to the matching registry arena stream
  // buffer.
  QRhiBuffer* mdiBufferFor(MdiAttr a) const noexcept
  {
    if(!m_registry)
      return nullptr;
    using Stream = GpuResourceRegistry::MeshStream;
    switch(a)
    {
      case MdiAttr::Positions: return m_registry->meshStreamBuffer(Stream::Positions);
      case MdiAttr::Normals:   return m_registry->meshStreamBuffer(Stream::Normals);
      case MdiAttr::Texcoords: return m_registry->meshStreamBuffer(Stream::Texcoords);
      case MdiAttr::Tangents:  return m_registry->meshStreamBuffer(Stream::Tangents);
      case MdiAttr::Colors:    return m_registry->meshStreamBuffer(Stream::Colors);
      case MdiAttr::Texcoords1: return m_registry->meshStreamBuffer(Stream::Texcoords1);
      case MdiAttr::Indices:   return m_registry->meshStreamBuffer(Stream::Indices);
    }
    return nullptr;
  }

  // Issue every pending GPU->GPU copy queued during update(). Runs every frame
  // whether or not update() rebuilt the accumulator: upstream buffer contents
  // change every frame under CSF compute writes while the handles and MDI
  // offsets stay stable until draw topology changes, at which point the queue
  // is rebuilt.
  //
  // Stride-equal-to-element copies collapse to one copyBuffer; strided
  // vec4->vec3 copies fall back to one copyBuffer per vertex.
  // The uint16 index copies that the backend cannot blit, run as one compute
  // pass ahead of the frame's buffer copies.
  // Destination and per-element layout of a pending copy, as issued.
  struct CopyLayout
  {
    QRhiBuffer* dst{};
    int src_stride{};
    int dst_stride{};
    bool tight{};
  };
  CopyLayout layoutOf(const PendingGpuCopy& op)
  {
    CopyLayout l;
    // Explicit dst wins over the mesh-stream lookup — used by the
    // unified-MDI per-instance concat copies (the interleaved attribs
    // array) which target preprocessor-owned buffers, not arena streams.
    l.dst = op.dst ? op.dst : mdiBufferFor(op.attr);
    l.src_stride = op.src_stride == 0 ? op.element_size : op.src_stride;
    l.dst_stride = op.dst_stride == 0 ? op.element_size : op.dst_stride;
    l.tight = l.src_stride == op.element_size && l.dst_stride == op.element_size;
    return l;
  }

  // The compute pass of the pending copies: widens the 16-bit GPU indices, and
  // gathers the strided copies the buffers allow on the GPU.
  void runPendingComputeCopies(
      RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& res)
  {
    auto* rhi = renderer.state.rhi;
    for(auto& op : m_pendingGpuCopies)
      op.on_compute = false;
    if(!rhi)
      return;

    QRhiBuffer* idxDst = mdiBufferFor(MdiAttr::Indices);
    ossia::small_vector<score::gfx::GPUIndexWiden::Params, 8> params;
    for(const auto& op : m_pendingGpuCopies)
      if(op.widen && op.src && idxDst)
        params.push_back(
            {op.src, idxDst, (uint32_t)op.vertex_count, (uint32_t)op.src_offset,
             (uint32_t)op.dst_offset});

    ossia::small_vector<score::gfx::GPUStridedCopy::Params, 8> gathers;
    for(auto& op : m_pendingGpuCopies)
    {
      if(op.widen || !op.src || op.vertex_count <= 0
         || (op.once && m_onceCopiesIssued))
        continue;
      const auto l = layoutOf(op);
      if(l.tight || !l.dst)
        continue;
      score::gfx::GPUStridedCopy::Params g{
          op.src,
          l.dst,
          (uint32_t)op.vertex_count,
          (uint32_t)std::min(l.src_stride, op.element_size),
          (uint32_t)op.src_offset,
          (uint32_t)l.src_stride,
          (uint32_t)op.dst_offset,
          (uint32_t)l.dst_stride};
      if(!score::gfx::GPUStridedCopy::eligible(g))
        continue;
      if(!m_stridedCopyTried)
      {
        m_stridedCopyTried = true;
        m_stridedCopyReady = m_stridedCopy.init(renderer.state);
      }
      if(!m_stridedCopyReady)
        break;
      gathers.push_back(g);
      op.on_compute = true;
      if(op.once)
        g_onceCopies.fetch_add(1, std::memory_order_relaxed);
    }

    if(!params.empty())
    {
      if(!m_indexWidenTried)
      {
        m_indexWidenTried = true;
        m_indexWidenReady = m_indexWiden.init(renderer.state);
        if(!m_indexWidenReady)
          qWarning() << "Scene Preprocessor: 16-bit GPU indices cannot be widened on"
                     << rhi->backendName();
      }
      if(!m_indexWidenReady)
        params.clear();
    }
    if(params.empty() && gathers.empty())
      return;

    while(m_widenOps.size() > params.size())
    {
      score::gfx::GPUIndexWiden::releaseOp(m_widenOps.back());
      m_widenOps.pop_back();
    }
    while(m_widenOps.size() < params.size())
      m_widenOps.push_back(m_indexWiden.prepare(*rhi, params[m_widenOps.size()]));

    while(m_stridedOps.size() > gathers.size())
    {
      score::gfx::GPUStridedCopy::releaseOp(m_stridedOps.back());
      m_stridedOps.pop_back();
    }
    while(m_stridedOps.size() < gathers.size())
      m_stridedOps.push_back(m_stridedCopy.prepare(*rhi, gathers[m_stridedOps.size()]));

    if(!res)
      res = rhi->nextResourceUpdateBatch();
    for(std::size_t i = 0; i < params.size(); i++)
      m_indexWiden.updateParams(*res, m_widenOps[i], params[i]);
    for(std::size_t i = 0; i < gathers.size(); i++)
      m_stridedCopy.updateParams(*res, m_stridedOps[i], gathers[i]);

    cb.beginComputePass(res);
    res = nullptr;
    for(std::size_t i = 0; i < params.size(); i++)
      m_indexWiden.dispatch(cb, m_widenOps[i], params[i]);
    for(std::size_t i = 0; i < gathers.size(); i++)
      m_stridedCopy.dispatch(cb, m_stridedOps[i], gathers[i]);
    cb.endComputePass();
    // The caller queues this frame's world-transform writes into `res`.
    res = rhi->nextResourceUpdateBatch();
  }

  void issuePendingGpuCopies(RenderList& renderer, QRhiCommandBuffer& cb)
  {
    if(m_pendingGpuCopies.empty())
      return;
    auto* rhi = renderer.state.rhi;
    if(!rhi)
      return;
    cb.beginExternal();
    // One {compute,transfer}→transfer barrier for the whole batch instead of
    // one per copy call — eliminates N−1 redundant pipeline stalls on Vulkan.
    // The transfer half of its source scope is what orders these copies after
    // the QRhiResourceUpdateBatch RenderList already submitted this frame:
    // that batch's uploadStaticBuffer calls (growBuf's zero-clear of a freshly
    // allocated buffer above all) are themselves vkCmdCopyBuffer, and nothing
    // else orders them against these. Batch-wide is enough — the ops within
    // one batch write disjoint destination ranges.
    score::gfx::beginBufferCopyBarrier(*rhi, cb);
    // Scratch reused across ops — avoids reallocating for each strided op.
    std::vector<score::gfx::BufferCopyRegion> regions;
    for(std::size_t k = 0; k < m_pendingGpuCopies.size(); k++)
    {
      const auto& op = m_pendingGpuCopies[k];
      // Already gathered by the compute pass of runPendingComputeCopies.
      if(op.on_compute || (op.once && m_onceCopiesIssued))
        continue;
      const auto [dst, src_stride, dst_stride, tight] = layoutOf(op);
      if(!op.src || !dst || op.widen)
        continue;
      if(op.once)
        g_onceCopies.fetch_add(1, std::memory_order_relaxed);
      if(tight)
      {
        // Tight on both ends — one copy, no per-call barrier (batched).
        score::gfx::copyBuffer(
            *rhi, cb, op.src, dst,
            op.vertex_count * op.element_size,
            op.src_offset, op.dst_offset,
            score::gfx::BufferCopyBarrier::None);
      }
      else
      {
        // Strided on either end — the src slot size or the dst slot size
        // differs from the element size. Per-vertex copy of
        // min(src_stride, element_size) bytes: the overlap between the two
        // layouts (e.g. tight vec3 src (12 B) → padded-vec4 MDI slot (16 B)
        // → copy the 12 B of real data into each slot's low bytes;
        // zero-fill from uploadStaticBuffer covers the trailing padding).
        // A wider DESTINATION slot is what the interleaved per-instance
        // array needs: translation writes bytes [0,16) of each 32-byte slot
        // and color writes [16,32), so neither may advance by element_size.
        const int per_vertex
            = std::min(src_stride, op.element_size);
        regions.clear();
        regions.reserve(op.vertex_count);
        for(int v = 0; v < op.vertex_count; ++v)
        {
          regions.push_back(
              {op.src_offset + v * src_stride,
               op.dst_offset + v * dst_stride,
               per_vertex});
        }
        score::gfx::copyBufferRegions(
            *rhi, cb, op.src, dst, regions.data(), (int)regions.size(),
            score::gfx::BufferCopyBarrier::None);
      }
    }
    score::gfx::endBufferCopyBarrier(*rhi, cb);
    cb.endExternal();
    // Intentionally NOT clearing m_pendingGpuCopies here — the list is
    // owned by the accumulator and persists across cache-hit frames so
    // updates to upstream buffer contents keep flowing through.
  }

  // Push the produced geometry_spec to the downstream renderer's input port.
  void runInitialPasses(
      RenderList& renderer, QRhiCommandBuffer& commands,
      QRhiResourceUpdateBatch*& res, Edge& edge) override
  {
    // Debug marker for capture-tool readability.
    commands.debugMarkBegin(QByteArrayLiteral("ScenePreprocessor"));
    struct MarkEnd
    {
      QRhiCommandBuffer* c;
      ~MarkEnd() { c->debugMarkEnd(); }
    } _me{&commands};

    // The indices this frame's updates uploaded, and those of every mesh
    // before, go to the buffer that replaced theirs before anything reads it.
    if(m_registry)
      m_registry->recordIndexStreamGrowth(renderer, commands);

    // Copies run before the geometry_spec hand-off so the destination MDI
    // buffers are populated before the downstream rasterizer reads them. Gated
    // on renderer.frame: the buffers are shared, so one batch per frame serves
    // every consumer.
    if(m_lastGpuCopiesFrame != renderer.frame)
    {
      runPendingComputeCopies(renderer, commands, res);
      issuePendingGpuCopies(renderer, commands);
      m_onceCopiesIssued = true;
      m_lastGpuCopiesFrame = renderer.frame;
    }

    // Snapshot last frame's world_transforms into the prev buffer with a pure
    // GPU copy, then apply this frame's per-slot writes through the
    // post-snapshot resource-update batch: the copy reads
    // m_worldTransformsBuffer at its frame N-1 contents, and the next
    // beginPass sees current = frame N, prev = frame N-1.
    //
    // Gated on renderer.frame because runInitialPasses fires once per outgoing
    // edge. A QRhiCommandBuffer pointer cannot serve as the token: every
    // backend's currentFrameCommandBuffer returns the address of one by-value
    // member, so it is constant across frames.
    if(m_worldTransformsBuffer && m_worldTransformsPrevBuffer
       && m_worldTransformsCap > 0
       && m_lastSnapshotFrame != renderer.frame)
    {
      commands.beginExternal();
      copyBuffer(
          *renderer.state.rhi, commands,
          m_worldTransformsBuffer, m_worldTransformsPrevBuffer,
          (int)m_worldTransformsCap);
      commands.endExternal();

      // Drain deferred per-slot writes into the next resource batch
      // (`res` — distinct from the batch already submitted in
      // RenderList::renderInternal before this function ran). The
      // batch is submitted later, AFTER the copy above has executed.
      if(res && !m_pendingWorldXformWrites.empty())
      {
        for(const auto& [slot, m] : m_pendingWorldXformWrites)
        {
          const uint32_t byte_offset
              = slot * (uint32_t)sizeof(WorldTransformMat4);
          res->uploadStaticBuffer(
              m_worldTransformsBuffer, byte_offset,
              (quint32)sizeof(WorldTransformMat4), &m);
        }
        m_pendingWorldXformWrites.clear();
      }

      m_lastSnapshotFrame = renderer.frame;
    }

    publishTo(renderer, edge);
  }

  void runRenderPass(RenderList&, QRhiCommandBuffer&, Edge&) override { }

  // Data-only renderer — no per-edge GPU pass state to release. All GPU
  // resources live on the renderer itself (buffers, textures) and are
  // dropped in releaseState; nothing is keyed by output edge.
  void removeOutputPass(RenderList&, Edge&) override { }
};

bool copiesGpuIndices(QRhi::Implementation backend, ossia::index_format format) noexcept
{
  return format != ossia::index_format::uint16 || backend != QRhi::Metal;
}

static std::atomic_bool g_forceGpuIndexWidening{false};

ScenePreprocessorStats scenePreprocessorStats() noexcept
{
  return {
      g_mdiRebuilds.load(std::memory_order_relaxed),
      g_transformUpdates.load(std::memory_order_relaxed),
      g_vertexBytesRead.load(std::memory_order_relaxed),
      g_onceCopies.load(std::memory_order_relaxed)};
}

bool widensGpuIndices(QRhi::Implementation backend, ossia::index_format format) noexcept
{
  return format == ossia::index_format::uint16
         && (!copiesGpuIndices(backend, format) || g_forceGpuIndexWidening.load());
}

void forceGpuIndexWidening(bool force) noexcept
{
  g_forceGpuIndexWidening = force;
}

ScenePreprocessorNode::ScenePreprocessorNode()
{
  // Port 0: Scene input (carries scene_spec — carries EVERYTHING,
  // including the environment and its skybox/IBL textures).
  input.push_back(new Port{this, {}, Types::Scene, {}});

  // Single outlet: the concatenated MDI geometry. Scene-wide UBOs and SSBOs
  // ride along as auxiliary_buffer entries, the per-channel material texture
  // arrays and the environment skybox as auxiliary_texture entries; consumer
  // shaders bind them by name through try_bind_from_geometry and
  // try_bind_texture_from_geometry.
  output.push_back(new Port{this, {}, Types::Geometry, {}});
}

ScenePreprocessorNode::~ScenePreprocessorNode() = default;

NodeRenderer* ScenePreprocessorNode::createRenderer(RenderList& /*r*/) const noexcept
{
  return new RenderedScenePreprocessorNode{*this};
}

}
