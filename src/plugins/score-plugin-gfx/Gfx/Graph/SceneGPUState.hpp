#pragma once
#include <score_plugin_gfx_export.h>
#include <ossia/dataflow/geometry_port.hpp>

#include <ossia/detail/ptr_set.hpp>

#include <QMatrix4x4>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace score::gfx
{
class GpuResourceRegistry;

// GPU-friendly structures for packing scene data into UBOs/SSBOs. All matrices
// are column-major.
//
// Raw* structs are written by source nodes (Camera, Light, Transform3D,
// EnvironmentLoader) into their own GpuResourceRegistry arena slot at their
// operator()() time: view-independent, no aspect-ratio math or scene-graph
// composition. The cooked structs (CameraUBOData, PerDrawGPU,
// WorldTransformMat4) are produced by ScenePreprocessor from those
// arenas plus render-target state, and are what consumer shaders bind.
//
// Materials and env are composition-independent, so Raw == Cooked for them and
// MaterialGPU / EnvParamsUBO are used directly from source nodes.

#pragma pack(push, 1)

// Consumer shaders read RawLightData directly from the RawLight arena
// and compose world-space direction via world_transforms[transform_slot].

// Scene-level UBO: camera + global scene data.
struct SceneUBO
{
  float view[16]{};
  float projection[16]{};
  float viewProjection[16]{};
  float cameraPosition[4]{}; // xyz = position, w = padding
  float time{};
  int32_t lightCount{};
  int32_t materialCount{};
  float padding0{};
  float ambientColor[4]{0.03f, 0.03f, 0.03f, 1.f};
};

// Per-mesh UBO: model transform for the current draw call.
struct MeshUBO
{
  float model[16]{};
  float modelViewProjection[16]{};
  float normalMatrix[12]{}; // mat3 in std140 = 3 × vec4 (48 bytes)
  int32_t materialIndex{};
  float padding[3]{};
};

// Packed 32-bit texture reference stored in MaterialGPU::textureRefs[]:
//   bits 31..30 : source (0 = NONE, 1 = STATIC pool, 2 = DYNAMIC pool)
//   bits 29..23 : bucket index within the selected pool
//   bits 22.. 0 : layer index within the bucket's texture array
//
// 0xFFFFFFFF is the "no texture" sentinel: the shader falls back to the
// constant baseColor factor, metallic_factor, and so on.
inline constexpr uint32_t tex_ref_none() { return 0xFFFFFFFFu; }
inline constexpr uint32_t tex_ref_static(uint32_t bucket, uint32_t layer)
{
  // Packed layout: source:2 | bucket:7 | layer:23. The 7-bit bucket field gives
  // headroom for 128 buckets against a runtime cap of kMaxBuckets = 8 in
  // GpuResourceRegistry.hpp; raising the cap only needs larger shader sampler
  // arrays, not a new encoding. Shader-side decode is `(ref >> 23) & 0x7Fu` for
  // the bucket and `ref & 0x007FFFFFu` for the layer.
  return (1u << 30) | ((bucket & 0x7Fu) << 23) | (layer & 0x007FFFFFu);
}
// Dynamic texture slot: source=2, bucket unused, low 24 bits hold the
// per-channel slot index. Consumer shaders branch on the source bits and sample
// one of a fixed set of direct sampler2D uniforms named <channel>Dyn0 and so on,
// forwarding the upstream handle as-is. For large runtime textures (8K video,
// HDR shader outputs) that do not fit the scaled-and-uploaded array path.
inline constexpr uint32_t tex_ref_dynamic(uint32_t slot)
{
  return (2u << 30) | (slot & 0x00FFFFFFu);
}

// Per-material data for the material SSBO, 80 bytes (5 x vec4). The 16 B of
// runtime metadata leaves headroom for future fields (animation ID, LOD hint,
// shader permutation hash) without an ABI break.
struct MaterialGPU
{
  float baseColor[4]{1.f, 1.f, 1.f, 1.f};
  // x = metallic, y = roughness, z = occlusion, w = unlit flag
  float metallicRoughnessOcclusionUnlit[4]{0.f, 0.5f, 1.f, 0.f};
  // xyz = emissive, w = emissive strength
  float emissive_strength[4]{0.f, 0.f, 0.f, 1.f};
  // Packed texture refs: [0] = base color, [1..3] reserved for MR, normal,
  // emissive. See tex_ref_* helpers for encoding.
  uint32_t textureRefs[4]{
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};

  // --- Runtime metadata (16 B) ----------------------------------------
  // Producer-derived bitmask of "which BRDF lobes / features are active"
  // for this material. Used as:
  //   - Coherence key for NVIDIA Shader Execution Reordering
  //     (`reorderThread(feature_mask)` before closest-hit shading) so
  //     threads in the same warp converge on the same shading path.
  //   - Shader-side specialization in the main closest-hit / fragment
  //     body: `if(fm & HAS_TRANSMISSION) { ... }`.
  // Bit layout:
  //   bit 0  : has_base_color_texture
  //   bit 1  : has_metal_rough_texture
  //   bit 2  : has_normal_texture
  //   bit 3  : has_emissive_texture
  //   bit 4  : unlit
  //   bit 5  : alpha_non_opaque (mask OR blend)
  //   bit 6  : has_clearcoat  (KHR_materials_clearcoat)
  //   bit 7  : has_sheen      (KHR_materials_sheen)
  //   bit 8  : has_transmission (KHR_materials_transmission)
  //   bit 9  : has_volume     (KHR_materials_volume)
  //   bit 10 : has_specular   (KHR_materials_specular)
  //   bit 11 : has_iridescence (KHR_materials_iridescence)
  //   bit 12 : has_anisotropy
  //   bit 13 : has_diffuse_transmission
  //   bit 14 : has_subsurface
  //   bit 15 : thin_walled
  //   bit 16 : alpha_mask                  (glTF alphaMode = MASK)
  //   bit 17 : alpha_blend                 (glTF alphaMode = BLEND)
  //   bit 18 : double_sided                (glTF doubleSided)
  //   bit 19 : has_separate_occlusion      (occlusion ≠ MR source)
  //   bits 20-21 : BC       texcoord_set (0 or 1, glTF TEXCOORD_0/1)
  //   bits 22-23 : MR       texcoord_set
  //   bits 24-25 : Normal   texcoord_set
  //   bits 26-27 : Emissive texcoord_set
  //   bits 28-29 : Occlusion texcoord_set
  //   bit 30 : shadow_caster_disabled      (material.shadow_caster == false)
  //   bit 31 : reflection_caster_disabled  (material.reflection_caster == false)
  uint32_t feature_mask{0u};

  // Shader binding table hit-group index for ray tracing pipelines.
  // Producers with a pre-computed hit-group mapping stamp this at
  // material-authoring time; 0 means "default lit material" and is the
  // safe fallback for renderers that haven't computed the mapping yet.
  uint32_t hit_group_id{0u};

  // 5th texture channel (occlusion). glTF separates occlusionTexture
  // from metallicRoughnessTexture; conventionally both are sometimes
  // packed into the same image (occlusion in R, roughness in G,
  // metallic in B). When they're distinct sources, this slot points
  // at the occlusion array layer; when they're the same, this stays
  // at tex_ref_none() and the shader uses MR.r * occlusion_factor.
  uint32_t occlusion_textureRef{0xFFFFFFFFu};

  // glTF alphaMode = MASK cutoff. Shader does `if(alpha < cutoff)
  // discard;` when the `alpha_mask` feature_mask bit is set.
  // Default 0.5 matches the glTF spec default.
  float alpha_cutoff{0.5f};
};
static_assert(sizeof(MaterialGPU) == 80, "MaterialGPU layout must match shader");

// Feature-mask bit flags. Producers OR these together to derive the
// per-material feature_mask; hit-group shaders branch on them to
// select the relevant BRDF lobe code path.
namespace material_feature
{
inline constexpr uint32_t has_base_color_texture   = 1u << 0;
inline constexpr uint32_t has_metal_rough_texture  = 1u << 1;
inline constexpr uint32_t has_normal_texture       = 1u << 2;
inline constexpr uint32_t has_emissive_texture     = 1u << 3;
inline constexpr uint32_t unlit                    = 1u << 4;
inline constexpr uint32_t alpha_non_opaque         = 1u << 5;
inline constexpr uint32_t has_clearcoat            = 1u << 6;
inline constexpr uint32_t has_sheen                = 1u << 7;
inline constexpr uint32_t has_transmission         = 1u << 8;
inline constexpr uint32_t has_volume               = 1u << 9;
inline constexpr uint32_t has_specular             = 1u << 10;
inline constexpr uint32_t has_iridescence          = 1u << 11;
inline constexpr uint32_t has_anisotropy           = 1u << 12;
inline constexpr uint32_t has_diffuse_transmission = 1u << 13;
inline constexpr uint32_t has_subsurface           = 1u << 14;
inline constexpr uint32_t thin_walled              = 1u << 15;
// glTF alpha mode (parsed from material.alphaMode). MASK → shader
// discards fragments with alpha < alpha_cutoff. BLEND → shader emits
// translucent alpha (caller handles depth/sort separately).
inline constexpr uint32_t alpha_mask               = 1u << 16;
inline constexpr uint32_t alpha_blend              = 1u << 17;
// glTF doubleSided. When set, shader flips the surface normal for
// back-facing fragments (so lighting works on both sides). When unset
// AND the pipeline cull mode is `none` (MDI default), shader discards
// back-facing fragments to mimic single-sided culling.
inline constexpr uint32_t double_sided             = 1u << 18;
// Separate occlusion texture present (independent from MR texture).
// Shader samples mat.occlusion_textureRef instead of using mr.r.
inline constexpr uint32_t has_separate_occlusion   = 1u << 19;
// Scene-filter opt-outs. "Disabled" semantics (default 0 = participates
// in the pass) so the common case stays bit-clear. Packed at bits
// 30/31 — CSF filter shaders test these to drop draws from auxiliary
// passes (shadow-map, reflection capture).
inline constexpr uint32_t shadow_caster_disabled     = 1u << 30;
inline constexpr uint32_t reflection_caster_disabled = 1u << 31;
}

// Per-material EXTENSION data: a parallel SSBO indexed by the same
// material_index as MaterialGPU. Shaders needing only the 80-byte base material
// ignore it; OpenPBR-grade shaders declare `scene_materials_ext`.
//
// std430-friendly: every member starts on a 16-byte boundary. Field names track
// OpenPBR_ResolvedInputs / glTF KHR extension names so the shader-side
// translation is a 1:1 copy.
//
// textureRefs[16] uses the same tex_ref_static / tex_ref_dynamic / tex_ref_none
// encoding as MaterialGPU.textureRefs. The slot ordering documented below MUST
// match what packMaterialExtensions writes and what the consumer shader's
// Material_Ext struct reads.
struct MaterialExtensionsGPU
{
  // --- Coat / clearcoat (KHR_materials_clearcoat) ---------------------
  // x = coat_weight, y = coat_roughness, z = coat_ior, w = coat_darkening
  float coat[4]{0.f, 0.f, 1.5f, 0.f};
  // x = roughness_anisotropy, y = rotation_cos, z = rotation_sin,
  // w = clearcoatNormalTexture.scale
  float coat_anisotropy[4]{0.f, 1.f, 0.f, 1.f};

  // --- Fuzz / sheen (KHR_materials_sheen) -----------------------------
  // xyz = color, w = roughness
  float fuzz_color[4]{0.f, 0.f, 0.f, 0.f};

  // --- Transmission + volume (KHR_materials_transmission + _volume) ---
  // x = transmission_weight, y = transmission_depth,
  // z = dispersion_scale,    w = dispersion_abbe_number
  float transmission[4]{0.f, 0.f, 0.f, 20.f};
  // xyz = transmission_color, w = scatter_anisotropy
  float transmission_color[4]{1.f, 1.f, 1.f, 0.f};
  // xyz = transmission_scatter (vec3), w = KHR_materials_volume thickness
  // (in the mesh's units; 0 = thin wall)
  float transmission_scatter[4]{0.f, 0.f, 0.f, 0.f};

  // --- Specular (KHR_materials_specular) + base specular anisotropy ---
  // x = specular_weight, yzw = specular_color
  float specular_weight_color[4]{1.f, 1.f, 1.f, 1.f};
  // x = specular_ior,   y = roughness_anisotropy,
  // z = rotation_cos,   w = rotation_sin
  float specular_ior_anisotropy[4]{1.5f, 0.f, 1.f, 0.f};

  // --- Thin-film iridescence (KHR_materials_iridescence) --------------
  // x = thin_film_weight (iridescence factor),
  // y = thickness in nanometres (glTF maximum: the film without a texture),
  // z = thin_film_ior, w = thickness where the thickness texture is 0 (nm)
  float thin_film[4]{0.f, 400.f, 1.3f, 0.f};

  // --- Diffuse transmission (KHR_materials_diffuse_transmission) ------
  // x = factor, yzw = color
  float diffuse_transmission[4]{0.f, 1.f, 1.f, 1.f};

  // --- Subsurface (OpenPBR subsurface; not present in stock glTF) -----
  // x = weight, yzw = color
  float subsurface_weight_color[4]{0.f, 0.8f, 0.8f, 0.8f};
  // x = radius, yzw = radius_scale
  float subsurface_radius_scale[4]{1.f, 1.f, 0.5f, 0.25f};

  // --- Misc scalars + flags -------------------------------------------
  // x = base_diffuse_roughness (OpenPBR Oren-Nayar knob),
  // y = thin_walled (bool-as-float 0/1),
  // z = _pad, w = _pad
  float flags[4]{0.f, 0.f, 0.f, 0.f};

  // --- Texture refs ---------------------------------------------------
  // Slot layout:
  //   0  = coat factor
  //   1  = coat roughness
  //   2  = coat normal
  //   3  = fuzz color (sheen)
  //   4  = fuzz roughness
  //   5  = transmission
  //   6  = specular factor
  //   7  = specular color
  //   8  = iridescence (thin-film)
  //   9  = iridescence thickness
  //   10 = anisotropy
  //   11 = diffuse transmission
  //   12 = diffuse transmission color
  //   13 = subsurface factor
  //   14 = subsurface color
  //   15 = volume thickness
  uint32_t textureRefs[16]{
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
};

// ─── Raw layouts (source-owned arena slots) ────────────────────────────
//
// Written by source halp nodes directly into their GpuResourceRegistry arena
// slot. ScenePreprocessor reads these, applies aspect-ratio and scene-graph
// composition, and writes the cooked equivalents consumer shaders bind.

// Camera parameters before matrix composition. No aspect ratio, no
// view / projection matrices — the preprocessor builds those per render
// target.
struct RawCameraData
{
  float eye[4]{0.f, 0.f, 3.f, 0.f};      // xyz = world-space eye, w = pad
  float target[4]{0.f, 0.f, 0.f, 0.f};   // xyz = look-at target,  w = pad
  float up[4]{0.f, 1.f, 0.f, 0.f};       // xyz = up,              w = pad
  float yfov{60.f * 3.14159265f / 180.f}; // vertical FOV, radians
  float znear{0.1f};
  float zfar{1000.f};
  uint32_t projection{0};                // 0 = perspective, 1 = orthographic
};

// Light parameters in local frame. The final world-space direction
// depends on the node's world transform (composed by the preprocessor
// from its scene-node parent chain); this struct stores only what the
// node itself knows.
struct RawLightData
{
  float color[4]{1.f, 1.f, 1.f, 1.f};          // xyz = color, w = intensity
  float local_direction[4]{0.f, 0.f, -1.f, 0.f}; // xyz = dir (local),
                                                  // w = type enum:
                                                  //   0 = directional
                                                  //   1 = point
                                                  //   2 = spot
                                                  // (area / dome modes
                                                  // collapse to point /
                                                  // directional; dome
                                                  // lights are served by
                                                  // the scene-global env
                                                  // path, see EnvParamsUBO.)
  float range_cone[4]{                          // x = range (point/spot;
      0.f, 1.f, 0.7071f, 0.005f};                //     0 = infinite)
                                                  // y = inner cone cos
                                                  // z = outer cone cos
                                                  // w = shadow depth bias
  // Shadow gate: shadow-receiving shaders MUST multiply the computed shadow term
  // by `shadow_enabled != 0`. Separate from the per-material
  // shadow_caster_disabled bit, which controls whether a draw participates in the
  // depth-only cast pass.
  uint32_t shadow_enabled{0};
  uint32_t decay_mode{2};                        // 0=const 1=lin 2=quad 3=cubic
  // RawTransform arena slot index for this light's scene_transform.
  // Consumer shader reads world_transforms.data[transform_slot] to
  // get the world matrix, composes world-space direction / position
  // from local_direction on the fly.
  uint32_t transform_slot{0};
  // Receiver-plane / slope-scaled bias for shadow sampling, exposed in the UI
  // as Light::inputs.shadow_normal_bias. PCF shaders add
  // `normal_bias * (1 - max(dot(N, Ldir), 0))` to the receiver depth before the
  // comparison, to kill shadow acne on grazing surfaces.
  float normal_bias{0.01f};
};
static_assert(sizeof(RawLightData) == 64, "RawLightData must stay 64 B");

// Local TRS for a scene_transform, stamped by the producer and uploaded into a
// RawTransform arena slot. Parent-chain composition stays on the CPU inside
// ScenePreprocessor's FlattenVisitor; the composed world matrix ends up in the
// WorldTransform arena at the same offset the RawTransform slot occupies.
struct RawLocalTransform
{
  float translation[4]{0.f, 0.f, 0.f, 0.f}; // xyz + pad
  float rotation[4]{0.f, 0.f, 0.f, 1.f};    // quaternion xyzw
  float scale[4]{1.f, 1.f, 1.f, 0.f};       // xyz + pad
  float _pad[4]{};                           // std430 alignment
};

// Environment parameters (ambient, fog, exposure, gamma). Already
// view-independent — this is both Raw (source-written) and Cooked
// (shader-bound) in one struct. Published here so EnvironmentLoader
// can write its own slot bytes matching what ScenePreprocessor expects
// on the other end.
struct EnvParamsUBO
{
  float ambient[4]{0.f, 0.f, 0.f, 1.f};              // xyz = color, w = intensity
  float fog_color_density[4]{0.8f, 0.8f, 0.8f, 0.f}; // xyz = color, w = density
  float fog_range[4]{10.f, 100.f, 0.f, 0.f};         // x = start, y = end,
                                                      // z = mode, w = enabled (0/1)
  float exposure_gamma[4]{1.f, 2.2f, 0.f, 0.f};      // x = exposure (linear),
                                                      // y = gamma, zw = pad
};

// World-space mat4 emitted by ScenePreprocessor's FlattenVisitor from
// the scene_node tree (CPU walk with parent-chain accumulation). One
// entry per producer-authored scene_transform, laid out at the same
// byte offset as the producer's RawTransform slot so shaders can
// address either side by `scene_transform::raw_slot.offset`.
struct WorldTransformMat4
{
  float m[16]{1.f, 0.f, 0.f, 0.f,
              0.f, 1.f, 0.f, 0.f,
              0.f, 0.f, 1.f, 0.f,
              0.f, 0.f, 0.f, 1.f};
};

// Shadow cascades UBO, scene-wide, published by ScenePreprocessor as the
// `shadow_cascades` aux on the output geometry. Shading shaders read it to pick
// the right cascade per fragment; the depth-only pass reads light_view_proj from
// it to transform vertices into cascade clip-space, with its per-invocation
// cascade_index in a separate `shadow_draw_cfg` UBO.
//
// std140, 560 B. Fields mirror ossia::shadow_cascades_info in geometry_port.hpp:
//   light_view_proj[8]         world -> cascade clip-space per cascade
//   cascade_split_distances[8] view-space far-plane Z of cascade k; slots
//                              >= cascade_count read as 0
//   cascade_count              how many entries are live (0..8)
//   light_slot                 RawLight arena slot of the light the cascades
//                              belong to, 0xFFFFFFFF for none
struct ShadowCascadesUBO
{
  float light_view_proj[8][16]{};
  // 8 split distances symmetric with light_view_proj[8].
  // std140: two consecutive vec4 rows (32 B total).
  float cascade_split_distances[8]{};
  uint32_t cascade_count{0};
  uint32_t light_slot{0xFFFFFFFFu};
  uint32_t _pad1{};
  uint32_t _pad2{};
};
static_assert(sizeof(ShadowCascadesUBO) == 560,
              "ShadowCascadesUBO size = mat4[8] (512) + float[8] (32) + 4×uint (16) = 560 B");

#pragma pack(pop)

// CPU-side flattened scene representation.
struct DrawCall
{
  // Points at either a mesh from geometry_ref (legacy_geometry path) OR at
  // owned_mesh (mesh_primitive path). `mesh` is always non-null for a valid
  // draw; one of geometry_ref or owned_mesh keeps the target alive.
  const ossia::geometry* mesh{};
  ossia::geometry_spec geometry_ref;            // Legacy path: keeps source alive.
  std::shared_ptr<ossia::geometry> owned_mesh;  // Primitive path: built from mesh_primitive.

  // Stable cross-frame identity of the source mesh primitive: the mesh_primitive's
  // stable_id, or its raw pointer bits for a legacy producer that stamps none.
  // `mesh` cannot serve -- on the primitive path it points into a freshly
  // allocated wrapper with a different address every flatten. ScenePreprocessor
  // uses this to skip vertex/index re-uploads.
  uint64_t stable_id{};

  QMatrix4x4 worldTransform;

  // Direct shared_ptr to the material — null means "no material / use
  // the renderer's default factors". Carries the material's gpu_slot_ref
  // for GPU-side lookup without any scene-wide index array.
  ossia::material_component_ptr material;

  // Direct shared_ptr to the skin — null means "no skinning". When
  // present, the ScenePreprocessor attaches a `joint_matrices` auxiliary
  // buffer to this draw's output geometry; a downstream skinning compute
  // pass (or user shader) deforms positions/normals using
  // joints0/weights0 vertex attributes.
  ossia::skeleton_component_ptr skin;

  // Index into FlatScene::materials after the flatten pass has
  // deduplicated the material pointers into its flat materials array.
  // -1 means "material was null / default factors only". Set by
  // flattenScene after collecting all draws.
  int materialIndex{-1};

  // Index into FlatScene::skins after dedup. -1 = no skinning.
  int skinIndex{-1};

  // Local-space AABB of the source mesh_primitive. Copied by the
  // FlattenVisitor from mesh_primitive::bounds. Empty (inverted) if the
  // source didn't compute bounds — downstream per_draw_bounds emitter
  // writes an infinite AABB in that case so GPU culling shaders never
  // cull the draw.
  ossia::aabb local_bounds{};

  // RawTransform arena slot of the nearest producer-authored
  // scene_transform on this draw's walk path (0xFFFFFFFF = none). Stamped
  // into PerDrawGPU.transform_slot so shaders can look up
  // world_transforms_prev[slot] for motion vectors / TAA / reprojection.
  std::uint32_t transform_slot{0xFFFFFFFFu};

  // Set when stable_id is an address (the producer stamped none): the object
  // that owns that address. Whoever keys a cache on stable_id holds this for
  // as long as the cache entry lives, so that no other mesh can come to be
  // at the same address, and so under the same id, in the meantime.
  std::shared_ptr<const void> id_owner;
};

// Per-skeleton packed joint matrices: joint_matrix[i] = world_joint × inverse_bind.
// One std::vector<QMatrix4x4> per skeleton index (parallel to scene_state.skeletons).
struct SkeletonGPU
{
  std::vector<QMatrix4x4> joint_matrices;
};

// One entry per producer-authored scene_transform seen during the walk. The
// preprocessor's private world-transforms SSBO is a packed array indexed by the
// scene_transform's raw_slot.internal_index, and consumer shaders read
// world_transforms.data[transform_slot].
//
// Each preprocessor owns its own buffer, so two preprocessors with different
// filtered views of one scene compute different world matrices for the same
// scene_transform without stomping each other.
struct WorldTransformEmit
{
  QMatrix4x4 world;
  uint32_t transform_slot;  // RawTransform arena slot index
};

struct FlatScene
{
  std::vector<DrawCall> draws;
  // RawLight arena slot index per light the walk encountered.
  // 0xFFFFFFFF for producer-less lights until the ScenePreprocessor gives
  // them a slot (see loaderLights); still 0xFFFFFFFF entries are filtered
  // out when building scene_light_indices, the shader-facing compact list.
  std::vector<uint32_t> lightArenaSlots;

  // Lights without a RawLight slot of their own, e.g. glTF
  // KHR_lights_punctual or FBX lights: the ScenePreprocessor writes their
  // RawLightData and world matrix into slots it owns on their behalf, and
  // patches lightArenaSlots[index].
  struct LoaderLight
  {
    ossia::light_component_ptr light;
    QMatrix4x4 worldTransform;
    std::size_t index{};
  };
  std::vector<LoaderLight> loaderLights;
  std::vector<MaterialGPU> materials;
  // Parallel to `materials`: same size, same indexing, zeroed to the OpenPBR spec
  // defaults for materials that set no extension fields. Consumer shaders either
  // ignore it or bind it as `scene_materials_ext`.
  std::vector<MaterialExtensionsGPU> material_extensions;
  // scene_state.skeletons in order, then the skins meshes reference that it
  // does not list.
  std::vector<SkeletonGPU> skins;

  // World matrices to upload into the WorldTransform arena, one per
  // producer-authored scene_transform encountered in the walk whose
  // raw_slot is valid. Sparse: the arena is indexed by offset, not
  // by position in this vector.
  std::vector<WorldTransformEmit> worldTransforms;

  // Loader-emitted scene_data payloads, collected during the walk.
  // ScenePreprocessor forwards each entry as an auxiliary_buffer on every output
  // geometry (by name). Lifetime held via shared_ptr.
  std::vector<ossia::scene_data_ptr> scene_data;

  // Instance components encountered during the walk. Each pair is a
  // (worldTransform, instance_component_ptr) that the ScenePreprocessor emits as
  // a dedicated instanced DrawCall with per-instance auxiliaries.
  struct InstanceDraw
  {
    ossia::instance_component_ptr instance;
    QMatrix4x4 worldTransform;
    // Index of the prototype's material in scene_state::materials, -1 when
    // it is not there: what PerDraw.tag_hash is looked up with.
    int materialIndex{-1};
    // RawTransform arena slot of the nearest producer transform on the walk
    // path (an Instancer's own position / rotation / scale), 0xFFFFFFFFu for
    // none: as DrawCall::transform_slot, what says where the whole group was
    // one frame before.
    uint32_t transform_slot{0xFFFFFFFFu};
  };
  std::vector<InstanceDraw> instances;

  // Primitive cloud (splat / point-cloud) entries: format-agnostic payloads whose
  // schema is described by their CSF chain. ScenePreprocessor buckets them by
  // format_id, one indirect-draw geometry per bucket; an empty format_id is
  // bucketed individually on the stable id.
  struct PrimitiveCloudDraw
  {
    ossia::primitive_cloud_component_ptr cloud;
    QMatrix4x4 worldTransform;
    // RawTransform arena slot index, or 0xFFFFFFFFu if no producer
    // transform was on the walk path. Mirrors PerDrawGPU.transform_slot.
    uint32_t transform_slot{0xFFFFFFFFu};
  };
  std::vector<PrimitiveCloudDraw> primitive_clouds;

  // Volumes encountered during the walk. The ScenePreprocessor uploads their
  // NanoVDB grids into one storage buffer and describes them in a table
  // ("scene_volume_data" / "scene_volumes" auxiliaries).
  struct VolumeDraw
  {
    ossia::volume_component_ptr volume;
    QMatrix4x4 worldTransform;
  };
  std::vector<VolumeDraw> volumes;

  // Cameras collected from the scene tree. Each entry keeps its source
  // camera_component alive, its accumulated world transform (column 3 =
  // eye position, inverse = view matrix), and the scene_node_id of the
  // node it was attached to so consumers can resolve `active_camera_id`.
  struct CameraEntry
  {
    ossia::camera_component_ptr component;
    QMatrix4x4 worldTransform;
    ossia::scene_node_id node_id{};
  };
  std::vector<CameraEntry> cameras;

  // Index into `cameras` of the currently-active camera. -1 when the scene
  // has no cameras; in that case downstream falls back to a default eye
  // placement (see the legacy single-camera fields below, populated from
  // this slot if valid or from a default otherwise).
  int activeCameraIndex{-1};

  // Camera (from scene or override) — legacy mirror fields. Kept populated
  // for consumers that haven't migrated to `cameras[activeCameraIndex]`
  // yet. Resolved by flattenScene() after the tree walk:
  //   - cameras empty   → sensible default (eye at (0,1,3))
  //   - cameras nonempty → copied from cameras[activeCameraIndex]
  QMatrix4x4 viewMatrix;
  QMatrix4x4 projectionMatrix;
  QVector3D cameraPosition;
  float cameraFov{60.f};
  float cameraNear{0.1f};
  float cameraFar{1000.f};

  bool hasCamera{false};

  void clear()
  {
    draws.clear();
    lightArenaSlots.clear();
    loaderLights.clear();
    materials.clear();
    material_extensions.clear();
    skins.clear();
    scene_data.clear();
    instances.clear();
    primitive_clouds.clear();
    volumes.clear();
    cameras.clear();
    worldTransforms.clear();
    activeCameraIndex = -1;
    hasCamera = false;
    // The legacy single-camera mirror is part of the state too: leaving it
    // populated means a reused FlatScene reports the previous scene's camera
    // to any consumer that reads it without checking hasCamera.
    viewMatrix.setToIdentity();
    projectionMatrix.setToIdentity();
    cameraPosition = {};
    cameraFov = 60.f;
    cameraNear = 0.1f;
    cameraFar = 1000.f;
  }
};

// Flatten a scene_spec into a FlatScene for GPU consumption.
// With a registry, a transform or light raw_slot that is not live in its arena
// is treated as unstamped.
SCORE_PLUGIN_GFX_EXPORT
void flattenScene(
    const ossia::scene_spec& scene,
    FlatScene& out,
    float aspectRatio,
    const GpuResourceRegistry* registry = nullptr);

// Scene nodes the walks of flattenScene and IncrementalFlatScene entered since
// the process started: what a test measures a walk it expects not to happen by.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t flattenedSceneNodeCount() noexcept;

// A node with visible == false keeps its transforms, lights and cameras but
// draws nothing, and neither does its subtree. Returns `in` itself when nothing
// in it is hidden, so an all-visible scene is not copied.
SCORE_PLUGIN_GFX_TEST_EXPORT
ossia::scene_spec withoutHiddenDrawables(const ossia::scene_spec& in);

// One input of a merged scene, walked on its own: what the tree walk of
// flattenScene() collects, before anything that depends on the other inputs
// (material and skin indices, the active camera, the order of blended draws).
struct FlatSceneFragment
{
  FlatScene flat;

  // Parallel to flat.draws and flat.lightArenaSlots: the payload each entry
  // came from, which the walk deduplicates on. Two inputs can reach the same
  // payload; the merged walk keeps it once.
  std::vector<const ossia::mesh_component*> drawMeshes;
  std::vector<const ossia::light_component*> lights;

  // Parallel to flat.draws, flat.instances, flat.primitive_clouds and
  // flat.scene_data: what each payload held when it was walked that a
  // producer may replace behind the same payload, and announce with a new
  // state only (the buffers it names, their versions, its counts).
  std::vector<uint64_t> drawStamps;
  std::vector<uint64_t> instanceStamps;
  std::vector<uint64_t> cloudStamps;
  std::vector<uint64_t> dataStamps;
  // Parallel to flat.volumes: the grids each volume held.
  std::vector<uint64_t> volumeStamps;

  // The meshes, instances, clouds and scene_data payloads of this input. Two
  // inputs with none in common are composed without a per-entry lookup.
  ossia::hash_set<const void*> payloads;

  // Slot refs the walk found live in the registry. A producer freeing its
  // slot does not change the scene that still names it.
  std::vector<ossia::gpu_slot_ref> liveSlots;

  // Only cameras, lights with a slot of their own, transforms and scene-wide
  // settings: nothing the draws, instances, materials or skins are built from.
  bool lightweight{};

  // The node visits under which the walk emitted flat.worldTransforms, in
  // walk order: the node, the world it was entered under, and the entries
  // [first, end) emitted below it. The merged walk enters a node once per
  // world, so composing inputs leaves out what an input emitted in a visit an
  // earlier input made.
  struct TransformScope
  {
    const void* node{};
    std::array<float, 16> world{};
    uint32_t first{};
    uint32_t end{};
  };
  std::vector<TransformScope> transformScopes;

  // The sets the walk deduplicates on, kept between walks for their storage.
  // After a walk, `nodes` holds every (node, world) visit of this input.
  struct WalkScratch;
  std::shared_ptr<WalkScratch> scratch;

  // The roots that walk went through, which `nodes` is keyed on by address.
  // The walk may go through copies made for it (withoutHiddenDrawables), and
  // a producer may replace its roots in place: held, no node they reach is
  // freed, so no other node can take its address and match a key of `nodes`.
  std::shared_ptr<const void> walkedRoots;

  void clear()
  {
    flat.clear();
    drawMeshes.clear();
    lights.clear();
    drawStamps.clear();
    instanceStamps.clear();
    cloudStamps.clear();
    dataStamps.clear();
    volumeStamps.clear();
    payloads.clear();
    liveSlots.clear();
    transformScopes.clear();
    lightweight = false;
  }
};

// flattenScene(withoutHiddenDrawables(merged)) for a scene merged from several
// inputs, where an input that changed costs its own walk and the others are
// kept. Producers publish their scene separately (an imported asset, a camera,
// a light, an environment): moving the camera then walks the camera's scene,
// not the asset's.
class SCORE_PLUGIN_GFX_TEST_EXPORT IncrementalFlatScene
{
public:
  enum class Change : uint8_t
  {
    // flat() is what it was.
    None,
    // Only lightweight inputs changed (see FlatSceneFragment::lightweight):
    // cameras, activeCameraIndex, the camera mirror fields, lightArenaSlots,
    // loaderLights[].index and worldTransforms were composed again. Draws,
    // instances, clouds, scene_data, materials and skins are untouched, in
    // content and in order.
    Lightweight,
    // As Lightweight, and inputs that draw changed in the values of their
    // scene_transforms only: draws[], instances[] and primitive_clouds[] have
    // other worldTransforms, and loaderLights[] were composed again. Their
    // count, their order and every other field are untouched, as are
    // scene_data, materials and skins.
    Transforms,
    // Everything was composed again.
    Full
  };

  // `inputs` are the scenes `merged` is the ossia::merge_scenes of, in merge
  // order. Empty when they are not known: `merged` is then walked as a whole.
  // An input is walked again when its state, its version, the merged active
  // variant or the liveness of a slot it names changed. When the tree it then
  // publishes holds the payloads of the previous one in the same places, with
  // the buffers they had, as under a producer that moved the transform it
  // wraps its scene in, that walk only brings the world matrices up to date.
  Change update(
      std::span<const ossia::scene_spec* const> inputs,
      const ossia::scene_spec& merged, const GpuResourceRegistry* registry);

  // The consumer may write to what a Change::Lightweight update composes
  // again, and to the material texture refs.
  FlatScene& flat() noexcept { return m_flat; }
  const FlatScene& flat() const noexcept { return m_flat; }

  void clear();

  // Number of input walks done so far, and how many of them only brought
  // world matrices up to date.
  uint64_t walkCount() const noexcept { return m_walks; }
  uint64_t transformWalkCount() const noexcept { return m_transformWalks; }

private:
  struct Input
  {
    std::shared_ptr<const ossia::scene_state> state;
    int64_t version{};
    int32_t variant{-1};
    const GpuResourceRegistry* registry{};
    bool walked{};
    // What the fragment was walked from besides the tree, for a later state
    // to be compared with.
    std::shared_ptr<const void> materials;
    std::shared_ptr<const void> skeletons;
    bool injects{};
    // The fragment holds a walk, of this input or of the state it replaced.
    bool holdsWalk{};
    // Its world matrices changed in the update under way.
    bool moved{};
    // Where its entries are in m_flat: the draws that are not blended, its
    // blended draws among all of them in walk order, instances and clouds.
    std::size_t firstDraw{}, firstBlended{}, firstInstance{}, firstCloud{};
    std::size_t firstVolume{};
    FlatSceneFragment fragment;
  };

  bool upToDate(
      const Input& in, int32_t variant,
      const GpuResourceRegistry* registry) const noexcept;
  bool sameSources(const Input& in, const ossia::scene_state& st) const noexcept;
  void composeFull(const ossia::scene_state& merged);
  bool composeLightweight(const ossia::scene_state& merged);
  bool composeTransforms(const ossia::scene_state& merged);

  std::vector<Input> m_inputs;
  std::vector<Input> m_previous;
  std::vector<const FlatSceneFragment*> m_fragments;
  FlatScene m_flat;
  // Walk-order rank of each blended draw at the tail of m_flat.draws.
  std::vector<uint32_t> m_blendedRanks;
  // Its inverse: where the blended draw of each rank is.
  std::vector<uint32_t> m_blendedPlaces;
  // Index in m_flat.draws of the first blended draw.
  std::size_t m_firstBlended{};
  // m_flat holds every entry of every fragment, in fragment order: no payload
  // is reached by two inputs.
  bool m_concatenated{};
  ossia::ptr_set<const ossia::light_component*> m_seenLights;
  ossia::ptr_set<const ossia::camera_component*> m_seenCameras;
  uint64_t m_walks{};
  uint64_t m_transformWalks{};
  bool m_composed{};
};

// Build a transient ossia::geometry that wraps a mesh_primitive's buffers
// and attributes. The result is heap-allocated and owned by shared_ptr so
// callers can keep it alive beyond the flatten pass (see DrawCall::owned_mesh).
SCORE_PLUGIN_GFX_EXPORT
std::shared_ptr<ossia::geometry>
primitiveToGeometry(const ossia::mesh_primitive& prim);

SCORE_PLUGIN_GFX_EXPORT
MaterialGPU packMaterial(const ossia::material_component& mc);
SCORE_PLUGIN_GFX_TEST_EXPORT
MaterialExtensionsGPU packMaterialExtensions(const ossia::material_component& mc);

// The volumes of a scene are published as three auxiliaries, with no role
// given to any grid: every grid of every volume is there under its name, and
// a shader picks the ones it reads.
//   scene_volumes       one row per volume: where its grids are in the next
//   scene_volume_grids  one row per grid: name, type, class, transform, box,
//                       and where its NanoVDB bytes are in the next
//   scene_volume_data   the NanoVDB grids, as 32-bit words
//
// The name of a grid in a row: FNV-1a (32 bits) of its bytes. A shader holds
// the same number for the names it asks for; the names themselves stay on
// the CPU (ossia::volume_grid::name), in the order of the rows.
constexpr uint32_t sceneVolumeGridNameHash(std::string_view name) noexcept
{
  uint32_t h = 2166136261u;
  for(const char c : name)
  {
    h ^= uint32_t(uint8_t(c));
    h *= 16777619u;
  }
  return h;
}

// A row of `scene_volumes`: one volume of the scene. std430, 112 bytes.
struct SceneVolumeGPU
{
  // The node holding the volume, to world space (column-major): what the
  // values of a vector grid, which are in the space of the file, turn with.
  float local_to_world[16];
  // World-space box of the active voxels of all its grids.
  float bounds_min[4];
  float bounds_max[4];
  // Its grids: rows first_grid to first_grid + grid_count - 1 of
  // scene_volume_grids, in the order of the file.
  uint32_t first_grid;
  uint32_t grid_count;
  uint32_t padding[2];
};
static_assert(sizeof(SceneVolumeGPU) == 112);

// A row of `scene_volume_grids`: one grid of one volume. std430, 192 bytes.
struct SceneVolumeGridGPU
{
  // Of this grid: the grids of a volume do not always share a transform.
  float world_to_index[16];
  float index_to_world[16];
  // Box of the active voxels in the index space of this grid; index_max is
  // one past the last.
  float index_min[4];
  float index_max[4];
  // sceneVolumeGridNameHash of the name of the grid.
  uint32_t name_hash;
  // First 32-bit word of the grid in scene_volume_data, and how many it
  // takes. `word` is 0xFFFFFFFF for a grid the device has no room for.
  uint32_t word;
  uint32_t words;
  // What a voxel holds, as PNanoVDB names it (PNANOVDB_GRID_TYPE_*): 1 a
  // float, 6 three floats; and how many floats that is.
  uint32_t value_type;
  uint32_t components;
  // 0 unknown, 1 level set, 2 fog volume, 3 staggered.
  uint32_t grid_class;
  // Its row of scene_volumes, and which of the volume's grids it is.
  uint32_t volume;
  uint32_t index;
};
static_assert(sizeof(SceneVolumeGridGPU) == 192);

// Where the grids of the scene's volumes go in `scene_volume_data`, and the
// rows of `scene_volumes` and `scene_volume_grids`.
struct SceneVolumePlan
{
  struct Placed
  {
    const ossia::buffer_data* cpu{};
    // Byte offset of the grid in the buffer, and the bytes kept for it: a
    // quarter more than it took when it was placed, so that the next frame
    // of a sequence, a little larger or smaller, goes in the same place and
    // no other grid moves.
    uint64_t offset{};
    uint64_t capacity{};
    // What the grid is, as its producer says (buffer_resource::content_hash);
    // without that, its address, version and size.
    uint64_t key{};
  };
  // The grids that are in the buffer, in the order of `grids` (the ones the
  // device has no room for are not among them).
  std::vector<Placed> placed;
  std::vector<SceneVolumeGPU> table;
  // Every grid of every volume of `table`, volume after volume.
  std::vector<SceneVolumeGridGPU> grids;
  // Bytes of scene_volume_data the placed grids span.
  uint64_t total{};
  // Grids left out because the buffer cannot be larger.
  uint32_t dropped{};

  void clear()
  {
    placed.clear();
    table.clear();
    grids.clear();
    total = 0;
    dropped = 0;
  }
};

// Plans the volumes of @p fs into @p plan.
// @param limit the largest scene_volume_data the device binds, in bytes.
// @param previous the grids as they were last placed: when there are as many
//        and each fits where the one before it was, they keep their offsets.
//        Otherwise all of them are placed again, one after the other.
SCORE_PLUGIN_GFX_TEST_EXPORT
void planSceneVolumes(
    const FlatScene& fs, uint64_t limit,
    const std::vector<SceneVolumePlan::Placed>& previous, SceneVolumePlan& plan);
}
