#include <Gfx/Graph/SceneGPUState.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/ptr_set.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/math/safe_math.hpp>

#include <QDebug>
#include <QQuaternion>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string_view>

namespace score::gfx
{

static QMatrix4x4 toQMatrix(const ossia::transform3d& t)
{
  // ossia::transform3d::matrix stores column-major data.
  // QMatrix4x4(values, cols, rows) with cols=4, rows=4 reads column-major.
  return QMatrix4x4(t.matrix, 4, 4);
}

static QMatrix4x4 toQMatrix(const ossia::scene_transform& t)
{
  QMatrix4x4 mat;
  mat.translate(t.translation[0], t.translation[1], t.translation[2]);
  mat.rotate(QQuaternion(t.rotation[3], t.rotation[0], t.rotation[1], t.rotation[2]));
  mat.scale(t.scale[0], t.scale[1], t.scale[2]);
  return mat;
}

// The Light producer owns a RawLight
// arena slot and writes RawLightData directly in its own update() hook
// (see Threedim/Light.cpp). Consumer shaders compose direction / position
// on the fly from world_transforms[RawLight.transform_slot].

// ---- mesh_primitive -> ossia::geometry ------------------------------------
//
// Builds a transient ossia::geometry on the heap wrapping a mesh_primitive's
// buffers and attribute layout. The downstream preprocessor copies those
// handles into its own output, so it only needs to survive the flatten pass.
// CPU-backed buffer_data flows through as cpu_buffer and GPU handles as
// gpu_buffer.

static decltype(ossia::geometry::attribute::format)
toGeomAttrFormat(ossia::vertex_format f) noexcept
{
  using V = ossia::vertex_format;
  using A = decltype(ossia::geometry::attribute::format);
  switch(f)
  {
    case V::float1:      return ossia::geometry::attribute::float1;
    case V::float2:      return ossia::geometry::attribute::float2;
    case V::float3:      return ossia::geometry::attribute::float3;
    case V::float4:      return ossia::geometry::attribute::float4;
    case V::half1:       return ossia::geometry::attribute::half1;
    case V::half2:       return ossia::geometry::attribute::half2;
    case V::half3:       return ossia::geometry::attribute::half3;
    case V::half4:       return ossia::geometry::attribute::half4;
    case V::unorm8x1:    return ossia::geometry::attribute::unormbyte1;
    case V::unorm8x2:    return ossia::geometry::attribute::unormbyte2;
    case V::unorm8x4:    return ossia::geometry::attribute::unormbyte4;
    case V::uint16x1:    return ossia::geometry::attribute::ushort1;
    case V::uint16x2:    return ossia::geometry::attribute::ushort2;
    case V::uint16x4:    return ossia::geometry::attribute::ushort4;
    case V::sint16x1:    return ossia::geometry::attribute::sshort1;
    case V::sint16x2:    return ossia::geometry::attribute::sshort2;
    case V::sint16x4:    return ossia::geometry::attribute::sshort4;
    case V::uint32x1:    return ossia::geometry::attribute::uint1;
    case V::uint32x2:    return ossia::geometry::attribute::uint2;
    case V::uint32x3:    return ossia::geometry::attribute::uint3;
    case V::uint32x4:    return ossia::geometry::attribute::uint4;
    case V::sint32x1:    return ossia::geometry::attribute::sint1;
    case V::sint32x2:    return ossia::geometry::attribute::sint2;
    case V::sint32x3:    return ossia::geometry::attribute::sint3;
    case V::sint32x4:    return ossia::geometry::attribute::sint4;
    default:             return ossia::geometry::attribute::float3;
  }
}

static auto toGeomTopology(ossia::primitive_topology t) noexcept
{
  using P = ossia::primitive_topology;
  using G = decltype(ossia::geometry::topology);
  switch(t)
  {
    case P::points:         return G::points;
    case P::lines:          return G::lines;
    case P::line_strip:     return G::line_strip;
    case P::triangles:      return G::triangles;
    case P::triangle_strip: return G::triangle_strip;
    case P::triangle_fan:   return G::triangle_fan;
    default:                return G::triangles;
  }
}

static void appendBufferResource(
    ossia::geometry& g, const ossia::buffer_resource& br)
{
  if(auto* cpu = ossia::get_if<ossia::buffer_data>(&br.resource))
  {
    ossia::geometry::cpu_buffer cb;
    // buffer_data::data is shared_ptr<const void>; geometry::cpu_buffer::raw_data
    // is shared_ptr<void>. The contents are immutable in practice, but the types
    // differ — const_pointer_cast reuses the control block without a copy.
    cb.raw_data = std::const_pointer_cast<void>(cpu->data);
    cb.byte_size = cpu->byte_size;
    g.buffers.push_back(ossia::geometry::buffer{.data = cb, .dirty = true});
  }
  else if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&br.resource))
  {
    ossia::geometry::gpu_buffer gb;
    gb.handle = gpu->native_handle;
    gb.byte_size = gpu->byte_size;
    g.buffers.push_back(ossia::geometry::buffer{.data = gb, .dirty = true});
  }
}

std::shared_ptr<ossia::geometry>
primitiveToGeometry(const ossia::mesh_primitive& prim)
{
  auto out = std::make_shared<ossia::geometry>();

  // 1) Buffers: one entry per vertex_buffer, optionally plus the index buffer.
  out->buffers.reserve(prim.vertex_buffers.size() + (prim.index_buffer ? 1 : 0));
  for(const auto& vb : prim.vertex_buffers)
  {
    if(vb)
      appendBufferResource(*out, *vb);
    else
      out->buffers.push_back(ossia::geometry::buffer{
          .data = ossia::geometry::gpu_buffer{}, .dirty = false});
  }
  const int index_buffer_idx = prim.index_buffer ? (int)out->buffers.size() : -1;
  if(prim.index_buffer)
    appendBufferResource(*out, *prim.index_buffer);

  // 2) Bindings: one per unique (buffer_index, byte_stride, rate) tuple.
  //    Deduping by buffer_index alone is wrong for SceneFromMeshes-style
  //    primitives, which pack planar pos(12)/uv(8)/color(16) blocks all into
  //    buffer 0 with distinct strides: collapsing them to a single binding
  //    would force every attribute through the first stride (12) and produce
  //    garbage UVs/colors/tangents. The glTF path uses one buffer per
  //    attribute, so this keying leaves it unchanged.
  struct BindingInfo
  {
    uint32_t buffer_index{};
    uint32_t stride{};
    bool per_instance{};
  };
  std::vector<BindingInfo> bindings;
  auto findBinding = [&](uint32_t bi, uint32_t stride, bool per_instance) -> int {
    for(std::size_t k = 0; k < bindings.size(); ++k)
      if(bindings[k].buffer_index == bi && bindings[k].stride == stride
         && bindings[k].per_instance == per_instance)
        return (int)k;
    return -1;
  };
  auto attrBinding = [&](const ossia::vertex_attribute& a) -> int {
    return findBinding(
        a.buffer_index, a.byte_stride,
        a.rate == ossia::vertex_attribute::input_rate::per_instance);
  };
  for(const auto& a : prim.attributes)
  {
    const bool per_instance
        = (a.rate == ossia::vertex_attribute::input_rate::per_instance);
    if(findBinding(a.buffer_index, a.byte_stride, per_instance) < 0)
    {
      BindingInfo b;
      b.buffer_index = a.buffer_index;
      b.stride = a.byte_stride;
      b.per_instance = per_instance;
      bindings.push_back(b);
    }
  }
  out->bindings.reserve(bindings.size());
  for(const auto& b : bindings)
  {
    ossia::geometry::binding gb{};
    gb.byte_stride = b.stride;
    gb.classification = b.per_instance
        ? ossia::geometry::binding::per_instance
        : ossia::geometry::binding::per_vertex;
    gb.step_rate = 1;
    out->bindings.push_back(gb);
  }

  // 3) Input: one entry per binding, pointing to the corresponding buffer.
  out->input.reserve(bindings.size());
  for(const auto& b : bindings)
  {
    // `input` resolves to an ossia-level type in this scope, so reference
    // the member type explicitly via a `struct` elaborated tag.
    struct ossia::geometry::input entry{};
    entry.buffer = (int)b.buffer_index;
    entry.byte_offset = 0;
    out->input.push_back(entry);
  }

  // 4) Attributes: remap buffer_index → binding index.
  out->attributes.reserve(prim.attributes.size());
  for(const auto& a : prim.attributes)
  {
    ossia::geometry::attribute ga{};
    ga.binding = attrBinding(a);
    ga.location = 0; // resolved by the renderer's semantic remap
    ga.format = toGeomAttrFormat(a.format);
    ga.byte_offset = a.byte_offset;
    ga.semantic = a.semantic;
    out->attributes.push_back(ga);
  }

  // 5) Counts and topology.
  out->vertices = (int)prim.vertex_count;
  out->indices = (int)prim.index_count;
  out->instances = 1;
  out->topology = toGeomTopology(prim.topology);
  out->cull_mode = ossia::geometry::none;
  out->front_face = ossia::geometry::counter_clockwise;

  // 6) Index buffer reference.
  if(index_buffer_idx >= 0)
  {
    out->index.buffer = index_buffer_idx;
    // A GPU index buffer may start inside its buffer: PBR Mesh carries the
    // upstream geometry's index byte offset there.
    const auto* gpu
        = ossia::get_if<ossia::gpu_buffer_handle>(&prim.index_buffer->resource);
    out->index.byte_offset = gpu ? gpu->byte_offset : 0;
    out->index.format = (prim.index_type == ossia::index_format::uint16)
        ? decltype(out->index)::uint16
        : decltype(out->index)::uint32;
  }
  else
  {
    out->index.buffer = -1;
  }

  // 7) Bounds.
  std::memcpy(out->bounds.min, prim.bounds.min, sizeof(float) * 3);
  std::memcpy(out->bounds.max, prim.bounds.max, sizeof(float) * 3);

  return out;
}

// Pack the CPU-side material_component into the 64-byte GPU struct. Only factor
// fields are packed; textureRefs[] stay at tex_ref_none().
// ScenePreprocessorNode runs rebuildChannel(ch) per channel after the scene
// walk, which calls patchMaterialRefsFromCache to fill in the assigned
// texture-array layer per material per channel.
MaterialGPU packMaterial(const ossia::material_component& mc)
{
  MaterialGPU gpu;
  std::memcpy(gpu.baseColor, mc.base_color_factor, sizeof(float) * 4);
  gpu.metallicRoughnessOcclusionUnlit[0] = mc.metallic_factor;
  gpu.metallicRoughnessOcclusionUnlit[1] = mc.roughness_factor;
  gpu.metallicRoughnessOcclusionUnlit[2] = mc.occlusion_strength;
  gpu.metallicRoughnessOcclusionUnlit[3] = mc.unlit ? 1.f : 0.f;
  gpu.emissive_strength[0] = mc.emissive_factor[0];
  gpu.emissive_strength[1] = mc.emissive_factor[1];
  gpu.emissive_strength[2] = mc.emissive_factor[2];
  gpu.emissive_strength[3] = mc.emissive_strength;

  // Feature mask — OR in a bit for each active BRDF lobe / texture.
  // Producers can override this at authoring time; when writing from
  // a scene_state.materials entry we derive from the CPU-side fields.
  // Used as SER reorder key + shader-side specialization branch.
  uint32_t fm = 0;
  using namespace material_feature;
  if(mc.base_color_texture.valid())         fm |= has_base_color_texture;
  if(mc.metallic_roughness_texture.valid()) fm |= has_metal_rough_texture;
  if(mc.normal_texture.valid())             fm |= has_normal_texture;
  if(mc.emissive_texture.valid())           fm |= has_emissive_texture;
  if(mc.unlit)                              fm |= unlit;
  if(mc.alpha != ossia::alpha_mode::opaque_) fm |= alpha_non_opaque;
  if(mc.alpha == ossia::alpha_mode::mask)   fm |= alpha_mask;
  if(mc.alpha == ossia::alpha_mode::blend)  fm |= alpha_blend;
  if(mc.double_sided)                       fm |= double_sided;
  // Scene-filter opt-outs — "disabled" semantics keep the common case
  // (caster = true) at 0. CSF filter shaders test these bits.
  if(!mc.shadow_caster)                     fm |= shadow_caster_disabled;
  if(!mc.reflection_caster)                 fm |= reflection_caster_disabled;
  // Occlusion: set the flag whenever the material has an occlusionTexture at all.
  // The shader samples through mat.occlusion_textureRef unconditionally in the
  // "separate" branch, which covers both distinct-source and ORM packings.
  // Falling back to mr.r when there is no occlusion texture is unsafe: the glTF
  // spec leaves pbrMetallicRoughness.R undefined and most tools leave it at 0.
  if(mc.occlusion_texture.valid())
    fm |= has_separate_occlusion;

  // Per-channel texcoord_set bits (20-29). Clamp to 1 — glTF allows
  // up to TEXCOORD_7 but our MDI layout carries TEXCOORD_0/1 only.
  auto pack_tcset = [](uint32_t set_idx, uint32_t shift) -> uint32_t {
    return (set_idx > 1u ? 1u : set_idx) << shift;
  };
  fm |= pack_tcset(mc.base_color_texture.texcoord_set,         20);
  fm |= pack_tcset(mc.metallic_roughness_texture.texcoord_set, 22);
  fm |= pack_tcset(mc.normal_texture.texcoord_set,             24);
  fm |= pack_tcset(mc.emissive_texture.texcoord_set,           26);
  fm |= pack_tcset(mc.occlusion_texture.texcoord_set,          28);
  if(mc.clearcoat.factor > 0.f)             fm |= has_clearcoat;
  if(mc.sheen.color_factor[0] > 0.f
     || mc.sheen.color_factor[1] > 0.f
     || mc.sheen.color_factor[2] > 0.f)     fm |= has_sheen;
  if(mc.transmission.factor > 0.f)          fm |= has_transmission;
  if(mc.volume.thickness_factor > 0.f)      fm |= has_volume;
  if(mc.specular.factor != 1.f
     || mc.specular.color_factor[0] != 1.f
     || mc.specular.color_factor[1] != 1.f
     || mc.specular.color_factor[2] != 1.f) fm |= has_specular;
  if(mc.iridescence.factor > 0.f)           fm |= has_iridescence;
  if(mc.anisotropy.strength != 0.f)         fm |= has_anisotropy;
  if(mc.diffuse_transmission.factor > 0.f)  fm |= has_diffuse_transmission;
  // Subsurface: OpenPBR; no equivalent in ossia material today.
  // thin_walled: OpenPBR; not in ossia today either.
  gpu.feature_mask = fm;

  // hit_group_id stays at default (0 = standard lit). A future
  // pipeline-build step can map feature_mask to a dedicated hit-group
  // index when RT lands; producers with a pre-computed mapping can
  // set this directly.
  gpu.hit_group_id = 0u;

  // alpha_cutoff: glTF spec default is 0.5; only consulted by the
  // shader when feature_mask carries `alpha_mask`.
  gpu.alpha_cutoff = mc.alpha_cutoff;

  // occlusion_textureRef stays at tex_ref_none() here — the texture
  // ref needs the resolved (bucket, layer) from
  // patchMaterialRefsFromCache. ScenePreprocessor patches it in the
  // 5th-channel pass.

  return gpu;
}

// Pack the OpenPBR / KHR extension fields into MaterialExtensionsGPU (272 B).
// Field order matches the struct declaration.
//
// textureRefs[] stay at tex_ref_none() here; the encoded refs are written by
// ScenePreprocessor::patchMaterialRefsFromCache in lockstep with the base
// channels, with the kExtTextureSlots table routing each slot through one of
// the 5 existing channel pools by format expectation. There is no separate
// ext-channel pool: the same bucket samplers serve both.
MaterialExtensionsGPU packMaterialExtensions(const ossia::material_component& mc)
{
  MaterialExtensionsGPU gpu{};  // default-init = OpenPBR spec defaults

  // Coat — maps to KHR_materials_clearcoat; coat_darkening is an
  // OpenPBR extension not in glTF today (defaults to 0 → no darkening).
  gpu.coat[0] = mc.clearcoat.factor;
  gpu.coat[1] = mc.clearcoat.roughness_factor;
  gpu.coat[2] = 1.5f;      // coat_ior default (glTF doesn't expose a per-coat IOR)
  gpu.coat[3] = 0.f;       // coat_darkening
  gpu.coat_anisotropy[3] = mc.clearcoat.normal_scale;
  // Base-layer IOR — glTF's KHR_materials_ior applies here.
  // No OpenPBR field for base IOR directly; we use it in the specular lobe.

  // Fuzz / sheen
  gpu.fuzz_color[0] = mc.sheen.color_factor[0];
  gpu.fuzz_color[1] = mc.sheen.color_factor[1];
  gpu.fuzz_color[2] = mc.sheen.color_factor[2];
  gpu.fuzz_color[3] = mc.sheen.roughness_factor;

  // Transmission + volume. glTF separates thin-walled (transmission) from
  // volumetric (volume); OpenPBR folds them: transmission_weight is the
  // scalar knob, transmission_depth makes it volumetric. An infinite
  // attenuation_distance effectively means "no absorption" → depth = 0.
  gpu.transmission[0] = mc.transmission.factor;
  gpu.transmission[1] = ossia::safe_isfinite(mc.volume.attenuation_distance)
                            ? mc.volume.attenuation_distance : 0.f;
  gpu.transmission[2] = 0.f;    // dispersion_scale — not in glTF
  gpu.transmission[3] = 20.f;   // dispersion Abbe number — crown-glass default
  gpu.transmission_color[0] = mc.volume.attenuation_color[0];
  gpu.transmission_color[1] = mc.volume.attenuation_color[1];
  gpu.transmission_color[2] = mc.volume.attenuation_color[2];
  gpu.transmission_color[3] = 0.f;    // scatter_anisotropy — not in glTF
  // transmission_scatter stays at zero (no volumetric scattering in glTF).
  gpu.transmission_scatter[3] = mc.volume.thickness_factor;

  // Specular (KHR_materials_specular)
  gpu.specular_weight_color[0] = mc.specular.factor;
  gpu.specular_weight_color[1] = mc.specular.color_factor[0];
  gpu.specular_weight_color[2] = mc.specular.color_factor[1];
  gpu.specular_weight_color[3] = mc.specular.color_factor[2];
  gpu.specular_ior_anisotropy[0] = mc.ior;
  gpu.specular_ior_anisotropy[1] = mc.anisotropy.strength;
  // Anisotropy rotation comes from material_component as a scalar angle
  // in radians; OpenPBR wants it split into cos/sin to skip per-fragment
  // trig. Bake it here.
  gpu.specular_ior_anisotropy[2] = std::cos(mc.anisotropy.rotation);
  gpu.specular_ior_anisotropy[3] = std::sin(mc.anisotropy.rotation);

  // Thin-film iridescence. glTF: the thickness texture goes from the minimum
  // to the maximum, and without a texture the film has the maximum.
  gpu.thin_film[0] = mc.iridescence.factor;
  gpu.thin_film[1] = mc.iridescence.thickness_max;
  gpu.thin_film[2] = mc.iridescence.ior;
  gpu.thin_film[3] = mc.iridescence.thickness_min;

  // Diffuse transmission (KHR_materials_diffuse_transmission)
  gpu.diffuse_transmission[0] = mc.diffuse_transmission.factor;
  gpu.diffuse_transmission[1] = mc.diffuse_transmission.color_factor[0];
  gpu.diffuse_transmission[2] = mc.diffuse_transmission.color_factor[1];
  gpu.diffuse_transmission[3] = mc.diffuse_transmission.color_factor[2];

  // Subsurface — stock glTF has no SSS. FbxParser maps FBX
  // subsurface_factor / subsurface_color into
  // mc.diffuse_transmission as the nearest equivalent slot
  // (see FbxParser.cpp's KHR-extension mapping). We leave
  // subsurface_* at OpenPBR spec defaults (weight = 0) for the pure-
  // glTF case; when a loader grows a dedicated subsurface channel on
  // material_component we'll fill it here.

  // Flags: base diffuse roughness + thin-walled.
  // `thin_walled` lives in scene_property_map["thin_walled"] when
  // FbxParser sees an Arnold thin-walled feature. Presence of the key
  // alone means true — the loader inserts the entry only when the flag
  // is enabled. Application-level properties outside this hardcoded
  // list aren't consumed here.
  if(mc.properties.find("thin_walled") != mc.properties.end())
    gpu.flags[1] = 1.f;

  return gpu;
}

// Dedup key combining a payload identity pointer with the accumulated world
// transform on the walk path that reached it. Plain pointer dedup collapses
// every instance of a shared prototype into one, so an upstream SceneDuplicator
// referencing a single prototype under N transforms would lose N-1 instances.
// Keying by (pointer, world matrix) keeps genuinely distinct instances apart
// while still deduping DAG re-references reached through a bit-identical
// transform. Mesh GPU uploads are deduped downstream by DrawCall::stable_id, so
// N draws still upload the prototype's bytes once.
struct InstanceKey
{
  const void* ptr{};
  std::array<float, 16> world{};

  bool operator==(const InstanceKey& o) const noexcept
  {
    return ptr == o.ptr && world == o.world;
  }
};

struct InstanceKeyHash
{
  // No is_avalanching marker: the combined pointer+matrix mix below is not
  // guaranteed well-distributed (std::hash<void*> is often identity), so we
  // let unordered_dense apply its own final avalanche step.
  std::size_t operator()(const InstanceKey& k) const noexcept
  {
    std::size_t h = std::hash<const void*>{}(k.ptr);
    for(float f : k.world)
    {
      // Normalize -0.0f to +0.0f so the two compare/hash identically; the
      // exact float compare in operator== handles the rest.
      std::uint32_t bits;
      const float v = (f == 0.f) ? 0.f : f;
      std::memcpy(&bits, &v, sizeof(bits));
      h ^= std::size_t(bits) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    }
    return h;
  }
};

static InstanceKey makeInstanceKey(const void* p, const QMatrix4x4& m)
{
  InstanceKey k;
  k.ptr = p;
  // QMatrix4x4::constData() is column-major, 16 contiguous floats.
  std::memcpy(k.world.data(), m.constData(), sizeof(float) * 16);
  return k;
}

// Identity-based dedup for shared payload pointers reachable through several
// tree paths: the visitor's contract is one entry per unique payload object.
// merge_scenes and SceneGroup already dedup roots, so this only fires on
// genuinely shared sub-tree references.
//
// Nodes, meshes, clouds and instance groups dedup by (pointer, accumulated world
// transform) so distinct instances of a shared prototype survive -- see
// InstanceKey. Lights, cameras and scene_data keep plain pointer dedup: the
// duplicator path does not multiply them.
struct FlatSceneFragment::WalkScratch
{
  ossia::hash_set<InstanceKey, InstanceKeyHash> nodes;
  ossia::hash_set<InstanceKey, InstanceKeyHash> clouds;
  // Secondary dedup key for clouds: the raw_data pointer. FormatOverride clones
  // the primitive_cloud_component to rewrite format_id but keeps the underlying
  // raw_data shared, so two components pointing at the same raw_data are one
  // upload's worth of GPU bytes. Falls back to the component pointer when
  // raw_data is null, and is still combined with the world transform.
  ossia::hash_set<InstanceKey, InstanceKeyHash> cloudRawData;
  ossia::hash_set<InstanceKey, InstanceKeyHash> meshes;
  ossia::hash_set<InstanceKey, InstanceKeyHash> instances;
  ossia::ptr_set<const ossia::light_component*> lights;
  ossia::ptr_set<const ossia::camera_component*> cameras;
  ossia::ptr_set<const ossia::scene_data*> sceneData;

  void clear()
  {
    nodes.clear();
    clouds.clear();
    cloudRawData.clear();
    meshes.clear();
    lights.clear();
    cameras.clear();
    sceneData.clear();
    instances.clear();
  }
};

static bool sameSlot(const ossia::gpu_slot_ref& a, const ossia::gpu_slot_ref& b) noexcept
{
  return a.arena == b.arena && a.offset == b.offset && a.size == b.size
         && a.internal_index == b.internal_index && a.generation == b.generation;
}

// What a walk keeps of a payload's content, see FlatSceneFragment::drawStamps.
static void stamp(uint64_t& h, const ossia::buffer_resource* r) noexcept
{
  if(!r)
  {
    ossia::hash_combine(h, uint64_t(0));
    return;
  }
  ossia::hash_combine(h, uint64_t(r->dirty_index));
  ossia::hash_combine(h, r->content_hash);
  if(auto* gpu = ossia::get_if<ossia::gpu_buffer_handle>(&r->resource))
  {
    ossia::hash_combine(h, uint64_t(reinterpret_cast<uintptr_t>(gpu->native_handle)));
    ossia::hash_combine(h, uint64_t(gpu->byte_offset));
    ossia::hash_combine(h, uint64_t(gpu->byte_size));
  }
  else if(auto* cpu = ossia::get_if<ossia::buffer_data>(&r->resource))
  {
    ossia::hash_combine(h, uint64_t(reinterpret_cast<uintptr_t>(cpu->data.get())));
    ossia::hash_combine(h, uint64_t(cpu->byte_size));
  }
}

static uint64_t stampOf(const ossia::mesh_component& mc) noexcept
{
  uint64_t h = uint64_t(mc.dirty_index);
  for(const auto& prim : mc.primitives)
  {
    ossia::hash_combine(h, uint64_t(prim.vertex_count));
    ossia::hash_combine(h, uint64_t(prim.index_count));
    for(const auto& vb : prim.vertex_buffers)
      stamp(h, vb.get());
    stamp(h, prim.index_buffer.get());
  }
  if(const auto* meshes = mc.legacy_geometry.meshes.get())
  {
    ossia::hash_combine(h, uint64_t(meshes->dirty_index));
    for(const auto& g : meshes->meshes)
    {
      ossia::hash_combine(h, uint64_t(g.vertices));
      ossia::hash_combine(h, uint64_t(g.indices));
      for(const auto& b : g.buffers)
      {
        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&b.data))
          ossia::hash_combine(h, uint64_t(reinterpret_cast<uintptr_t>(gpu->handle)));
        else if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data))
          ossia::hash_combine(
              h, uint64_t(reinterpret_cast<uintptr_t>(cpu->raw_data.get())));
      }
    }
  }
  return h;
}

static uint64_t stampOf(const ossia::instance_component& ic) noexcept
{
  uint64_t h = uint64_t(ic.dirty_index);
  ossia::hash_combine(h, uint64_t(ic.instance_count));
  ossia::hash_combine(h, uint64_t(ic.transform_type));
  stamp(h, ic.instance_transforms.get());
  stamp(h, ic.instance_colors.get());
  stamp(h, ic.instance_custom.get());
  ossia::hash_combine(h, uint64_t(reinterpret_cast<uintptr_t>(ic.prototype.get())));
  if(ic.prototype)
    ossia::hash_combine(h, stampOf(*ic.prototype));
  return h;
}

static uint64_t stampOf(const ossia::primitive_cloud_component& pc) noexcept
{
  uint64_t h = uint64_t(pc.dirty_index);
  ossia::hash_combine(h, uint64_t(pc.primitive_count));
  ossia::hash_combine(h, uint64_t(pc.row_stride));
  stamp(h, pc.raw_data.get());
  return h;
}

// The grids of a volume: which ones, and what their producer last wrote.
static uint64_t volumeStampOf(const ossia::volume_component& vol) noexcept
{
  uint64_t h = vol.grids.size();
  for(const auto& grid : vol.grids)
  {
    ossia::hash_combine(h, uint64_t(uintptr_t(grid.data.get())));
    if(grid.data)
    {
      ossia::hash_combine(h, uint64_t(grid.data->dirty_index));
      ossia::hash_combine(h, uint64_t(grid.data->content_hash));
    }
  }
  return h;
}

static uint64_t stampOf(const ossia::scene_data& sd) noexcept
{
  uint64_t h = uint64_t(sd.dirty_index);
  stamp(h, sd.data.get());
  return h;
}

// Visitor that walks the scene_payload tree and collects draw calls, lights, cameras.
struct FlattenVisitor
{
  FlatScene& out;
  QMatrix4x4 parentWorld;
  FlatSceneFragment::WalkScratch& seen;
  ossia::scene_node_id currentNodeId{};
  // KHR_materials_variants: set from scene_state::active_variant_index
  // at flatten-start. -1 = use each primitive's default material.
  int32_t activeVariant{-1};

  // Most recently encountered producer-authored scene_transform slot on
  // the current walk path. 0xFFFFFFFF = none yet. Stamped on each
  // DrawCall so PerDrawGPU.transform_slot can point at the corresponding
  // world_transforms / world_transforms_prev entry for motion vectors.
  std::uint32_t currentTransformSlot{0xFFFFFFFFu};

  const GpuResourceRegistry* registry{};

  // Set when one input of a merged scene is walked on its own: records what
  // composing it with the other inputs needs.
  FlatSceneFragment* fragment{};

  // With `fragment`, when it holds the walk of a tree with these payloads at
  // these places: nothing is added, each entry the walk reaches is checked to
  // be the one the fragment holds there, and takes its world matrix. The
  // dedup runs as in any walk, since which entries exist depends on the
  // matrices. `diverged` at the first entry that is not the one expected.
  bool retransform{};
  bool diverged{};
  struct
  {
    std::size_t draws{}, lights{}, loaderLights{}, cameras{}, worldTransforms{},
        sceneData{}, instances{}, clouds{}, volumes{}, liveSlots{};
  } at;

  uint64_t walkedNodes{};

  bool expectLiveSlot(const ossia::gpu_slot_ref& ref) noexcept
  {
    if(!registry)
      return true;
    const auto& slots = fragment->liveSlots;
    return at.liveSlots < slots.size() && sameSlot(slots[at.liveSlots++], ref);
  }

  bool expectDraw(const ossia::mesh_component& mc, uint64_t stable_id, uint64_t stamp)
  {
    if(at.draws >= out.draws.size() || fragment->drawMeshes[at.draws] != &mc
       || fragment->drawStamps[at.draws] != stamp)
      return false;
    auto& dc = out.draws[at.draws];
    if(dc.stable_id != stable_id || dc.transform_slot != currentTransformSlot)
      return false;
    dc.worldTransform = parentWorld;
    ++at.draws;
    return true;
  }

  // The world transforms the walk has emitted so far, or reached again.
  std::size_t worldTransformsEmitted() const noexcept
  {
    return retransform ? at.worldTransforms : out.worldTransforms.size();
  }

  bool reachedEveryEntry() const noexcept
  {
    return !diverged && at.draws == out.draws.size()
           && at.lights == out.lightArenaSlots.size()
           && at.loaderLights == out.loaderLights.size()
           && at.cameras == out.cameras.size()
           && at.worldTransforms == out.worldTransforms.size()
           && at.sceneData == out.scene_data.size()
           && at.instances == out.instances.size()
           && at.clouds == out.primitive_clouds.size()
           && at.volumes == out.volumes.size()
           && (!registry || at.liveSlots == fragment->liveSlots.size());
  }

  bool stamped(
      const ossia::gpu_slot_ref& ref, GpuResourceRegistry::Arena arena) const noexcept
  {
    if(ref.size == 0)
      return false;
    return !registry || registry->isLiveIn(ref, arena);
  }

  void visitPayload(const ossia::scene_payload& payload)
  {
    if(auto* subnode = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      // Key on (node, parentWorld): the same prototype node reached under a
      // different accumulated transform (duplicator) is a distinct instance.
      if(*subnode
         && seen.nodes.insert(makeInstanceKey(subnode->get(), parentWorld)).second)
        visitNode(**subnode);
    }
    else if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      if(*mesh
         && seen.meshes.insert(makeInstanceKey(mesh->get(), parentWorld)).second)
      {
        const uint64_t content = fragment ? stampOf(**mesh) : 0;
        visitMesh(*mesh, content);
        if(fragment && !retransform)
        {
          fragment->drawMeshes.resize(out.draws.size(), mesh->get());
          fragment->drawStamps.resize(out.draws.size(), content);
          fragment->payloads.insert(mesh->get());
        }
      }
    }
    else if(auto* light = ossia::get_if<ossia::light_component_ptr>(&payload))
    {
      if(*light && seen.lights.insert(light->get()).second)
      {
        // Arena slot index for shader-side arena-direct light reads.
        // Producer-less lights (FBX/glTF-embedded) get the 0xFFFFFFFF
        // sentinel here and are recorded with their world transform, for
        // the preprocessor to give them a slot.
        const bool own
            = stamped((*light)->raw_slot, GpuResourceRegistry::Arena::RawLight);
        if(retransform)
        {
          const std::size_t i = at.lights;
          if(i >= fragment->lights.size() || fragment->lights[i] != light->get())
          {
            diverged = true;
          }
          else if(own)
          {
            diverged = out.lightArenaSlots[i] != (*light)->raw_slot.internal_index
                       || !expectLiveSlot((*light)->raw_slot);
          }
          else if(
              at.loaderLights < out.loaderLights.size()
              && out.loaderLights[at.loaderLights].index == i)
          {
            out.loaderLights[at.loaderLights++].worldTransform = parentWorld;
          }
          else
          {
            diverged = true;
          }
          ++at.lights;
        }
        else if(own)
        {
          out.lightArenaSlots.push_back((*light)->raw_slot.internal_index);
          if(fragment && registry)
            fragment->liveSlots.push_back((*light)->raw_slot);
        }
        else
        {
          out.loaderLights.push_back({*light, parentWorld, out.lightArenaSlots.size()});
          out.lightArenaSlots.push_back(0xFFFFFFFFu);
        }
        if(fragment && !retransform)
          fragment->lights.push_back(light->get());
      }
    }
    else if(auto* camera = ossia::get_if<ossia::camera_component_ptr>(&payload))
    {
      if(!*camera || !seen.cameras.insert(camera->get()).second)
      {
      }
      else if(retransform)
      {
        if(at.cameras < out.cameras.size()
           && out.cameras[at.cameras].component == *camera
           && out.cameras[at.cameras].node_id == currentNodeId)
          out.cameras[at.cameras++].worldTransform = parentWorld;
        else
          diverged = true;
      }
      else
      {
        FlatScene::CameraEntry e;
        e.component = *camera;
        e.worldTransform = parentWorld;
        e.node_id = currentNodeId;
        out.cameras.push_back(std::move(e));
      }
    }
    else if(auto* xform = ossia::get_if<ossia::scene_transform>(&payload))
    {
      // A bare transform applies to subsequent siblings — update parentWorld
      parentWorld = parentWorld * toQMatrix(*xform);
      // Emit the composed world matrix in walk order so the preprocessor
      // can upload it into its private world-transforms SSBO. Only
      // producer-authored transforms (stamped raw_slot) get an entry —
      // loader-interior transforms participate in hierarchy accumulation
      // but aren't individually addressable on GPU.
      if(stamped(xform->raw_slot, GpuResourceRegistry::Arena::RawTransform))
      {
        if(retransform)
        {
          if(at.worldTransforms < out.worldTransforms.size()
             && out.worldTransforms[at.worldTransforms].transform_slot
                    == xform->raw_slot.internal_index
             && expectLiveSlot(xform->raw_slot))
            out.worldTransforms[at.worldTransforms++].world = parentWorld;
          else
            diverged = true;
        }
        else
        {
          out.worldTransforms.push_back(
              WorldTransformEmit{parentWorld, xform->raw_slot.internal_index});
          if(fragment && registry)
            fragment->liveSlots.push_back(xform->raw_slot);
        }
        // Remember this slot as the "nearest producer transform" so
        // subsequent sibling / child draws can reference it for
        // motion-vector / TAA lookups via world_transforms_prev[slot].
        currentTransformSlot = xform->raw_slot.internal_index;
      }
    }
    else if(auto* sd = ossia::get_if<ossia::scene_data_ptr>(&payload))
    {
      // Generic escape hatch: stash it; the ScenePreprocessor forwards every entry
      // as an auxiliary_buffer on the output geometry.
      if(!*sd || !seen.sceneData.insert(sd->get()).second)
      {
      }
      else if(retransform)
      {
        if(at.sceneData < out.scene_data.size() && out.scene_data[at.sceneData] == *sd
           && fragment->dataStamps[at.sceneData] == stampOf(**sd))
          ++at.sceneData;
        else
          diverged = true;
      }
      else
      {
        out.scene_data.push_back(*sd);
        if(fragment)
        {
          fragment->payloads.insert(sd->get());
          fragment->dataStamps.push_back(stampOf(**sd));
        }
      }
    }
    else if(auto* inst = ossia::get_if<ossia::instance_component_ptr>(&payload))
    {
      // GPU-instanced mesh: collect — the ScenePreprocessor emits one DrawCall with
      // instances=instance_count and forwards the instance SSBOs.
      if(!*inst
         || !seen.instances.insert(makeInstanceKey(inst->get(), parentWorld)).second)
      {
      }
      else if(retransform)
      {
        if(at.instances < out.instances.size()
           && out.instances[at.instances].instance == *inst
           && out.instances[at.instances].transform_slot == currentTransformSlot
           && fragment->instanceStamps[at.instances] == stampOf(**inst))
          out.instances[at.instances++].worldTransform = parentWorld;
        else
          diverged = true;
      }
      else
      {
        out.instances.push_back({*inst, parentWorld, -1, currentTransformSlot});
        if(fragment)
        {
          fragment->payloads.insert(inst->get());
          fragment->instanceStamps.push_back(stampOf(**inst));
        }
      }
    }
    else if(auto* pc
            = ossia::get_if<ossia::primitive_cloud_component_ptr>(&payload))
    {
      // Format-agnostic point cloud / splat: collected here, then bucketed by
      // format_id in the ScenePreprocessor's primitive-cloud branch, which emits one
      // indirect-draw geometry per bucket alongside the mesh MDI. The data lives in
      // raw_data + format_params, forwarded to the format's CSF chain through the
      // bucket geometry's "raw_splats" auxiliary.
      //
      // Deduped by raw_data pointer rather than component pointer, so FormatOverride
      // -- which clones the component but shares the heavy raw_data -- does not
      // defeat dedup.
      if(*pc)
      {
        const ossia::buffer_resource* raw = (*pc)->raw_data.get();
        const bool unique
            = raw ? seen.cloudRawData.insert(makeInstanceKey(raw, parentWorld))
                        .second
                  : seen.clouds.insert(makeInstanceKey(pc->get(), parentWorld))
                        .second;
        if(unique && retransform)
        {
          if(at.clouds < out.primitive_clouds.size()
             && out.primitive_clouds[at.clouds].cloud == *pc
             && out.primitive_clouds[at.clouds].transform_slot
                    == currentTransformSlot
             && fragment->cloudStamps[at.clouds] == stampOf(**pc))
            out.primitive_clouds[at.clouds++].worldTransform = parentWorld;
          else
            diverged = true;
        }
        else if(unique)
        {
          FlatScene::PrimitiveCloudDraw d;
          d.cloud = *pc;
          d.worldTransform = parentWorld;
          d.transform_slot = currentTransformSlot;
          out.primitive_clouds.push_back(std::move(d));
          if(fragment)
          {
            fragment->payloads.insert(
                raw ? static_cast<const void*>(raw)
                    : static_cast<const void*>(pc->get()));
            fragment->cloudStamps.push_back(stampOf(**pc));
          }
        }
      }
    }
    else if(auto* vol = ossia::get_if<ossia::volume_component_ptr>(&payload))
    {
      if(*vol && !(*vol)->grids.empty()
         && seen.clouds.insert(makeInstanceKey(vol->get(), parentWorld)).second)
      {
        if(retransform)
        {
          if(at.volumes < out.volumes.size() && out.volumes[at.volumes].volume == *vol
             && fragment->volumeStamps[at.volumes] == volumeStampOf(**vol))
            out.volumes[at.volumes++].worldTransform = parentWorld;
          else
            diverged = true;
        }
        else
        {
          if(fragment)
          {
            fragment->payloads.insert(vol->get());
            fragment->volumeStamps.push_back(volumeStampOf(**vol));
          }
          out.volumes.push_back({*vol, parentWorld});
        }
      }
    }
    // gaussian_splat, voxel_field, point_cloud — not rendered yet,
    // but the types are transported. Renderers will handle them later.
  }

  void visitNode(const ossia::scene_node& node)
  {
    // Inactive nodes are skipped entirely — no transforms, no children,
    // no payload contributions. USD-style non-destructive prune: the
    // data stays in the scene tree so downstream toggles can
    // re-activate without re-uploading geometry.
    if(!node.active)
      return;
    ++walkedNodes;

    // scene_node has no transform of its own: transforms are scene_payload
    // children (scene_transform). Children are processed in order, and a
    // transform payload affects the siblings that follow it.
    if(!node.has_children())
      return;

    // Save current world so sibling transforms don't leak. Also remember the
    // parent node id so camera payloads can be attributed to it for
    // active_camera_id resolution. currentTransformSlot is save/restored
    // alongside parentWorld — a scene_transform encountered inside this
    // node's children scope shouldn't leak to unrelated siblings.
    QMatrix4x4 savedWorld = parentWorld;
    auto savedNodeId = currentNodeId;
    auto savedTransformSlot = currentTransformSlot;
    currentNodeId = node.id;

    // Recorded for each visit, kept when it emitted a world transform: a
    // visit that emitted none has no nested visit that did.
    const std::size_t scope = fragment ? fragment->transformScopes.size() : 0;
    if(fragment)
    {
      auto& s = fragment->transformScopes.emplace_back();
      s.node = &node;
      std::memcpy(s.world.data(), parentWorld.constData(), sizeof(float) * 16);
      s.first = uint32_t(worldTransformsEmitted());
    }

    for(auto& child : *node.children)
    {
      visitPayload(child);
      if(diverged)
        return;
    }

    if(fragment)
    {
      auto& scopes = fragment->transformScopes;
      const auto end = uint32_t(worldTransformsEmitted());
      if(end == scopes[scope].first)
        scopes.pop_back();
      else
        scopes[scope].end = end;
    }

    parentWorld = savedWorld;
    currentNodeId = savedNodeId;
    currentTransformSlot = savedTransformSlot;
  }

  void visitMesh(const ossia::mesh_component_ptr& mesh, uint64_t content)
  {
    const ossia::mesh_component& mc = *mesh;
    for(const auto& prim : mc.primitives)
    {
      if(prim.vertex_buffers.empty() || prim.vertex_count == 0)
      {
        continue;
      }
      // Prefer the producer-stamped stable_id (identity survives merge
      // reshuffles AND source-primitive pointer churn on rebuilds).
      // Fall back to the pointer bits when the producer hasn't stamped
      // one yet — legacy behaviour.
      const uint64_t stable_id
          = prim.stable_id != 0 ? prim.stable_id : reinterpret_cast<uint64_t>(&prim);
      if(retransform)
      {
        if(expectDraw(mc, stable_id, content))
          continue;
        diverged = true;
        return;
      }
      DrawCall dc;
      dc.owned_mesh = primitiveToGeometry(prim);
      dc.mesh = dc.owned_mesh.get();
      dc.stable_id = stable_id;
      // The primitive lives inside the component.
      if(prim.stable_id == 0)
        dc.id_owner = mesh;
      dc.worldTransform = parentWorld;
      // Direct pointers — identity survives merge_scenes without a bias
      // table. flattenScene dedups these into FlatScene::materials /
      // ::skins after the walk and stamps the corresponding indices.
      dc.material = prim.material;
      // KHR_materials_variants override: when the active variant has
      // a non-null mapping for this primitive, swap in the variant's
      // material. Out-of-range / null entries fall through to default.
      if(activeVariant >= 0
         && (std::size_t)activeVariant < prim.material_variants.size()
         && prim.material_variants[activeVariant])
      {
        dc.material = prim.material_variants[activeVariant];
      }
      dc.skin = mc.skin;
      dc.local_bounds = prim.bounds;
      dc.transform_slot = currentTransformSlot;
      out.draws.push_back(std::move(dc));
    }

    // Legacy geometry_spec path (backward compat for loaders that still use
    // mesh_component::legacy_geometry).
    auto& geom_spec = mc.legacy_geometry;
    if(geom_spec.meshes && !geom_spec.meshes->meshes.empty())
    {
      for(auto& geom : geom_spec.meshes->meshes)
      {
        if(retransform)
        {
          if(expectDraw(mc, reinterpret_cast<uint64_t>(&geom), content))
            continue;
          diverged = true;
          return;
        }
        DrawCall dc;
        dc.mesh = &geom;
        // Legacy geometry has no producer-stamped stable_id field;
        // fall back to its address.
        dc.stable_id = reinterpret_cast<uint64_t>(&geom);
        dc.id_owner = geom_spec.meshes;
        dc.geometry_ref = geom_spec;
        dc.worldTransform = parentWorld;
        // Material comes from the first primitive if any, else null.
        if(!mc.primitives.empty())
          dc.material = mc.primitives[0].material;
        dc.skin = mc.skin;
        // Legacy path: fall back to mesh_component bounds (primitive
        // bounds may be absent on the old path). The preprocessor
        // treats empty bounds as "never cull".
        dc.local_bounds = mc.bounds;
        dc.transform_slot = currentTransformSlot;
        out.draws.push_back(std::move(dc));
      }
    }
  }

};

// Forward kinematics through the joint hierarchy, then
// joint_matrix[i] = world_joint[i] × inverse_bind_matrix[i]. Matches the glTF
// skinning convention; consumer shaders multiply vertex position by
// Σ(w_j × joint_matrix[j]).
static SkeletonGPU packSkeleton(const ossia::skeleton_component& sk)
{
  auto jointLocal = [](const ossia::skeleton_joint& j) {
    QMatrix4x4 m;
    m.translate(j.translation[0], j.translation[1], j.translation[2]);
    m.rotate(QQuaternion(j.rotation[3], j.rotation[0], j.rotation[1], j.rotation[2]));
    m.scale(j.scale[0], j.scale[1], j.scale[2]);
    return m;
  };

  SkeletonGPU sg;
  // Multi-pass forward kinematics: resolve any joint whose parent has
  // already been resolved, looping until all are done. The glTF 2.0
  // spec does NOT guarantee topological ordering of skin.joints, so
  // we cannot assume parent_index < i. For DFS-ordered skins (the
  // common case) this converges in a single pass.
  const std::size_t N = sk.joints.size();
  std::vector<QMatrix4x4> world(N);
  std::vector<bool> resolved(N, false);
  sg.joint_matrices.resize(N);
  std::size_t resolvedCount = 0;
  int passes = 0;
  constexpr int maxPasses = 64; // covers any real skeleton depth
  while(resolvedCount < N && passes < maxPasses)
  {
    bool changed = false;
    for(std::size_t i = 0; i < N; ++i)
    {
      if(resolved[i])
        continue;
      const auto& j = sk.joints[i];
      // Root joint or invalid parent index: resolve immediately.
      if(j.parent_index < 0 || j.parent_index >= (int32_t)N)
      {
        world[i] = jointLocal(j);
        resolved[i] = true;
        ++resolvedCount;
        changed = true;
        continue;
      }
      if(!resolved[(std::size_t)j.parent_index])
        continue;
      world[i] = world[j.parent_index] * jointLocal(j);
      resolved[i] = true;
      ++resolvedCount;
      changed = true;
    }
    ++passes;
    if(!changed)
      break; // cycle or orphan: bail out instead of spinning
  }
  if(resolvedCount < N)
  {
    qWarning() << "SceneGPUState: skeleton FK did not converge —"
               << (N - resolvedCount) << "joint(s) unresolved (cycle or"
               << "orphan parent). Falling back to local matrices.";
    for(std::size_t i = 0; i < N; ++i)
    {
      if(!resolved[i])
        world[i] = jointLocal(sk.joints[i]);
    }
  }
  // Stamp joint_matrices = world × inverse_bind_matrix once FK is done.
  for(std::size_t i = 0; i < N; ++i)
  {
    const QMatrix4x4 ibm
        = QMatrix4x4(sk.joints[i].inverse_bind_matrix, 4, 4);
    sg.joint_matrices[i] = world[i] * ibm;
  }
  return sg;
}

// Alpha-blended draws go after the opaque and masked ones, back to front from
// the camera, so that in the single indirect batch the presets draw with depth
// test and write on, each blended surface composites over what is behind it.
// Opaque and masked draws keep their walk order. The distance is to the centre
// of the draw's world-space bounds (its origin when it has none): intersecting
// or nested blended surfaces, or the faces of one blended mesh, can still come
// out in the wrong order.
static bool isBlended(const DrawCall& dc) noexcept
{
  return dc.material && dc.material->alpha == ossia::alpha_mode::blend;
}

static float blendedDistance(const DrawCall& dc, QVector3D eye)
{
  const auto& b = dc.local_bounds;
  const QVector3D centre
      = b.empty() ? QVector3D{}
                  : QVector3D{
                        0.5f * (b.min[0] + b.max[0]), 0.5f * (b.min[1] + b.max[1]),
                        0.5f * (b.min[2] + b.max[2])};
  return (dc.worldTransform.map(centre) - eye).lengthSquared();
}

// `ranks`, when given, receives the position each sorted blended draw had
// among the blended draws in walk order: what blendedOrderHolds needs to tell
// whether another eye would sort them differently.
static void sortBlendedDraws(
    std::vector<DrawCall>& draws, QVector3D eye,
    std::vector<uint32_t>* ranks = nullptr)
{
  if(ranks)
    ranks->clear();
  const auto first = std::stable_partition(
      draws.begin(), draws.end(), [](const DrawCall& dc) { return !isBlended(dc); });
  if(std::distance(first, draws.end()) < 2)
    return;

  const std::size_t firstIndex = std::size_t(first - draws.begin());
  std::vector<std::pair<float, std::size_t>> order;
  order.reserve(std::size_t(std::distance(first, draws.end())));
  for(auto it = first; it != draws.end(); ++it)
    order.emplace_back(blendedDistance(*it, eye), std::size_t(it - draws.begin()));
  std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
    return a.first > b.first;
  });
  std::vector<DrawCall> sorted;
  sorted.reserve(order.size());
  for(const auto& [d, i] : order)
    sorted.push_back(std::move(draws[i]));
  std::move(sorted.begin(), sorted.end(), first);
  if(ranks)
  {
    ranks->reserve(order.size());
    for(const auto& [d, i] : order)
      ranks->push_back(uint32_t(i - firstIndex));
  }
}

// Whether sortBlendedDraws from `eye` would leave the blended draws at the
// tail of `draws` in the order they are in. `ranks` is what the sort that put
// them there returned: equal distances keep the walk order.
static bool blendedOrderHolds(
    const std::vector<DrawCall>& draws, const std::vector<uint32_t>& ranks,
    QVector3D eye)
{
  const std::size_t n = ranks.size();
  if(n < 2)
    return true;
  if(n > draws.size())
    return false;
  const auto first = draws.end() - std::ptrdiff_t(n);
  float previous = blendedDistance(first[0], eye);
  for(std::size_t i = 1; i < n; ++i)
  {
    const float d = blendedDistance(first[std::ptrdiff_t(i)], eye);
    if(!(previous > d || (previous == d && ranks[i - 1] < ranks[i])))
      return false;
    previous = d;
  }
  return true;
}

static bool isDrawablePayload(const ossia::scene_payload& p) noexcept
{
  return ossia::get_if<ossia::mesh_component_ptr>(&p)
         || ossia::get_if<ossia::instance_component_ptr>(&p)
         || ossia::get_if<ossia::primitive_cloud_component_ptr>(&p)
         || ossia::get_if<ossia::gaussian_splat_component_ptr>(&p)
         || ossia::get_if<ossia::point_cloud_component_ptr>(&p)
         || ossia::get_if<ossia::voxel_field_component_ptr>(&p)
         || ossia::get_if<ossia::volume_component_ptr>(&p);
}

// Returns `n` itself when nothing under it is hidden.
static ossia::scene_node_ptr
withoutHiddenDrawables(const ossia::scene_node_ptr& n, bool hidden)
{
  if(!n || !n->has_children())
    return n;
  hidden = hidden || !n->visible;

  std::shared_ptr<std::vector<ossia::scene_payload>> rewritten;
  const auto& children = *n->children;
  for(std::size_t i = 0; i < children.size(); ++i)
  {
    const auto& child = children[i];
    ossia::scene_payload kept;
    bool drop = false;
    bool changed = false;
    if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&child))
    {
      auto r = withoutHiddenDrawables(*sub, hidden);
      changed = (r != *sub);
      kept = std::move(r);
    }
    else if(hidden && isDrawablePayload(child))
    {
      drop = true;
    }

    if((drop || changed) && !rewritten)
    {
      rewritten = std::make_shared<std::vector<ossia::scene_payload>>();
      rewritten->reserve(children.size());
      rewritten->insert(rewritten->end(), children.begin(), children.begin() + i);
    }
    if(!rewritten || drop)
      continue;
    rewritten->push_back(changed ? std::move(kept) : child);
  }
  if(!rewritten)
    return n;
  auto copy = std::make_shared<ossia::scene_node>(*n);
  copy->children = std::move(rewritten);
  return copy;
}

ossia::scene_spec withoutHiddenDrawables(const ossia::scene_spec& in)
{
  if(!in.state || !in.state->roots)
    return in;
  std::shared_ptr<std::vector<ossia::scene_node_ptr>> roots;
  const auto& src = *in.state->roots;
  for(std::size_t i = 0; i < src.size(); ++i)
  {
    auto r = withoutHiddenDrawables(src[i], false);
    if(r != src[i] && !roots)
      roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(
          src.begin(), src.begin() + i);
    if(roots)
      roots->push_back(std::move(r));
  }
  if(!roots)
    return in;
  auto state = std::make_shared<ossia::scene_state>(*in.state);
  state->roots = std::move(roots);
  ossia::scene_spec out = in;
  out.state = std::move(state);
  return out;
}

// flattenScene runs in four steps, so that a scene merged from several inputs
// can run the walk once per input (IncrementalFlatScene) and the rest on the
// merged state: beginFlatten, walkRoots, resolveIndices, resolveCameras.

static bool hasContent(const ossia::scene_state& st) noexcept
{
  // scene_state::empty() reports on `roots` ALONE, but a scene_state also
  // carries cameras, materials and skeletons as independent vectors: a
  // camera-only scene is legitimate, as resolveCameras says in as many words
  // ("producers that don't want to embed a camera node can publish via
  // `cameras` only").
  //
  // Bailing on roots-empty would drop such a scene whole and leave the
  // consumer on the default eye, as though no camera had been published
  // at all. Bail only when there is genuinely nothing to flatten.
  const bool hasRoots = st.roots && !st.roots->empty();
  const bool hasCameras = st.cameras && !st.cameras->empty();
  const bool hasMaterials = st.materials && !st.materials->empty();
  const bool hasSkeletons = st.skeletons && !st.skeletons->empty();
  return hasRoots || hasCameras || hasMaterials || hasSkeletons;
}

// Clears `out` and packs the scene-wide material and skeleton lists. False
// when there is nothing to flatten: `out` is then left cleared.
static bool beginFlatten(const ossia::scene_state& st, FlatScene& out)
{
  out.clear();
  if(!hasContent(st))
    return false;

  // Pack materials — base + extensions in lockstep. Both vectors grow
  // together so `material_extensions[i]` always corresponds to
  // `materials[i]`. Missing extension data (no KHR_* extension on a
  // given glTF material) lands as the default-constructed struct,
  // which is the OpenPBR spec default (all lobe weights = 0, IORs at
  // 1.5, etc.) — consumer shaders can blindly read it and get
  // identity behaviour where the file didn't opt in.
  if(st.materials)
  {
    for(auto& mat : *st.materials)
    {
      if(mat)
      {
        out.materials.push_back(packMaterial(*mat));
        out.material_extensions.push_back(packMaterialExtensions(*mat));
      }
      else
      {
        out.materials.push_back(MaterialGPU{});
        out.material_extensions.push_back(MaterialExtensionsGPU{});
      }
    }
  }

  if(st.skeletons)
  {
    out.skins.reserve(st.skeletons->size());
    for(const auto& sk : *st.skeletons)
      out.skins.push_back(sk ? packSkeleton(*sk) : SkeletonGPU{});
  }
  return true;
}

static std::atomic<uint64_t> g_walkedNodes{0};

uint64_t flattenedSceneNodeCount() noexcept
{
  return g_walkedNodes.load(std::memory_order_relaxed);
}

// Walk the node tree. mesh_primitive / mesh_component carry direct shared_ptr
// references to their material and skin, so no per-root index-bias
// bookkeeping is required.
//
// With `retransform`, `fragment` holds the walk of a tree and takes the world
// matrices of this one when its payloads are those, at the same places. False
// when they are not: the fragment is then to be walked afresh.
static bool walkRoots(
    const ossia::scene_state& st, int32_t activeVariant, FlatScene& out,
    const GpuResourceRegistry* registry, FlatSceneFragment* fragment,
    bool retransform = false)
{
  // An input keeps its sets: composing it with the other inputs looks up the
  // nodes it visited, and one that moves is walked again and again.
  FlatSceneFragment::WalkScratch local;
  FlatSceneFragment::WalkScratch* seen = &local;
  if(fragment)
  {
    if(!fragment->scratch)
      fragment->scratch = std::make_shared<FlatSceneFragment::WalkScratch>();
    seen = fragment->scratch.get();
    seen->clear();
    fragment->transformScopes.clear();
    fragment->walkedRoots = st.roots;
  }
  QMatrix4x4 identity;
  FlattenVisitor vis{out, identity, *seen};
  vis.registry = registry;
  vis.fragment = fragment;
  vis.retransform = retransform;
  // KHR_materials_variants: seed the visitor from scene_state. When
  // no variants are declared (typical) this stays at -1 and the
  // per-draw override branch compiles to a cheap null-check.
  vis.activeVariant = activeVariant;
  // Null-safe: reaching here does not imply roots exist -- a camera-only
  // scene has none, and `roots` is a shared_ptr that is unset then.
  const std::vector<ossia::scene_node_ptr> no_roots;
  const auto& roots = st.roots ? *st.roots : no_roots;
  for(std::size_t ri = 0; ri < roots.size(); ++ri)
  {
    // Same dedup contract as visitPayload's scene_node_ptr branch:
    // skip roots whose (pointer, world transform) was already walked.
    // merge_scenes / SceneGroup are expected to dedup before this point,
    // but a scene_state assembled by hand could still place the same root
    // in `roots[]` more than once. Roots are walked at the visitor's
    // current world (identity here), matching the key visitPayload uses.
    if(!roots[ri]
       || !seen->nodes.insert(makeInstanceKey(roots[ri].get(), vis.parentWorld))
               .second)
      continue;
    vis.visitNode(*roots[ri]);
    if(vis.diverged)
      return false;
  }
  if(retransform && !vis.reachedEveryEntry())
    return false;
  g_walkedNodes.fetch_add(vis.walkedNodes, std::memory_order_relaxed);
  return true;
}

// Resolve DrawCall::materialIndex / ::skinIndex from the direct
// shared_ptr references stamped on each draw. materialIndex is the
// position of dc.material inside scene.state->materials (packed
// by beginFlatten into out.materials in the same order), so the shaders can
// continue to SSBO-index into scene_materials[draw.material_index].
static void resolveIndices(const ossia::scene_state& st, FlatScene& out)
{
  if(st.materials && !st.materials->empty())
  {
    ossia::hash_map<const ossia::material_component*, int> mat_index;
    mat_index.reserve(st.materials->size());
    for(std::size_t i = 0; i < st.materials->size(); ++i)
    {
      const auto& m = (*st.materials)[i];
      if(m)
        mat_index[m.get()] = (int)i;
    }
    for(auto& dc : out.draws)
    {
      if(!dc.material)
        continue;
      auto it = mat_index.find(dc.material.get());
      dc.materialIndex = (it != mat_index.end()) ? it->second : -1;
    }
    for(auto& id : out.instances)
    {
      if(!id.instance || !id.instance->prototype
         || id.instance->prototype->primitives.empty())
        continue;
      const auto& mat = id.instance->prototype->primitives[0].material;
      if(!mat)
        continue;
      auto it = mat_index.find(mat.get());
      id.materialIndex = (it != mat_index.end()) ? it->second : -1;
    }
  }
  if(st.skeletons && !st.skeletons->empty())
  {
    ossia::hash_map<const ossia::skeleton_component*, int> skin_index;
    skin_index.reserve(st.skeletons->size());
    for(std::size_t i = 0; i < st.skeletons->size(); ++i)
    {
      const auto& s = (*st.skeletons)[i];
      if(s)
        skin_index[s.get()] = (int)i;
    }
    const auto& skels = *st.skeletons;
    for(auto& dc : out.draws)
    {
      if(!dc.skin)
        continue;
      auto it = skin_index.find(dc.skin.get());
      dc.skinIndex = (it != skin_index.end()) ? it->second : -1;
      if(dc.skinIndex >= 0 || dc.skin->joint_node_ids.empty())
        continue;
      for(std::size_t i = 0; i < skels.size(); ++i)
      {
        if(skels[i] && skels[i]->joints.size() == dc.skin->joints.size()
           && std::ranges::equal(skels[i]->joint_node_ids, dc.skin->joint_node_ids))
        {
          dc.skinIndex = (int)i;
          break;
        }
      }
    }
  }
  {
    ossia::hash_map<const ossia::skeleton_component*, int> unlisted;
    for(auto& dc : out.draws)
    {
      if(!dc.skin || dc.skinIndex >= 0)
        continue;
      auto [it, inserted] = unlisted.try_emplace(dc.skin.get(), (int)out.skins.size());
      if(inserted)
        out.skins.push_back(packSkeleton(*dc.skin));
      dc.skinIndex = it->second;
    }
  }
}

// Completes out.cameras, which holds the cameras of the tree walk and `seen`
// their components, then selects the active one. Returns the eye the blended
// draws are sorted from.
static QVector3D resolveCameras(
    const ossia::scene_state& st, FlatScene& out, float aspectRatio,
    ossia::ptr_set<const ossia::camera_component*>& seen)
{
  // Also surface any cameras registered at scene_state level (producers
  // that don't want to embed a camera node can publish via `cameras` only).
  // Dedup against the set the tree walk already collected: a camera that
  // appears both as a tree payload (with worldTransform) AND in
  // scene_state.cameras would otherwise be entered twice — once with
  // its real placement, once at identity — and the active-camera resolver
  // would pick the wrong one half the time.
  if(st.cameras)
  {
    for(const auto& cam : *st.cameras)
    {
      if(!cam || !seen.insert(cam.get()).second)
        continue;
      FlatScene::CameraEntry e;
      e.component = cam;
      // No world transform context at this level — identity placement.
      e.worldTransform = QMatrix4x4{};
      out.cameras.push_back(std::move(e));
    }
  }

  // Resolve active camera: match scene_state.active_camera_id against the
  // collected camera entries; fall back to the first camera if the id is
  // unset or not found.
  bool cameraSelected = false;
  out.activeCameraIndex = -1;
  if(!out.cameras.empty())
  {
    out.activeCameraIndex = 0;
    if(st.active_camera_id.value != 0)
    {
      for(std::size_t i = 0; i < out.cameras.size(); ++i)
      {
        if(out.cameras[i].node_id == st.active_camera_id)
        {
          out.activeCameraIndex = (int)i;
          cameraSelected = true;
          break;
        }
      }
    }
  }

  // Populate legacy single-camera mirror fields so consumers that haven't
  // migrated to `cameras[activeCameraIndex]` keep working.
  if(out.activeCameraIndex >= 0)
  {
    const auto& e = out.cameras[(std::size_t)out.activeCameraIndex];
    const auto& cam = *e.component;
    out.cameraPosition = e.worldTransform.column(3).toVector3D();
    out.viewMatrix = e.worldTransform.inverted();
    out.cameraFov = cam.yfov * (180.f / float(M_PI));
    out.cameraNear = cam.znear;
    out.cameraFar = cam.zfar;
    out.projectionMatrix.setToIdentity();
    out.projectionMatrix.perspective(
        out.cameraFov, aspectRatio, out.cameraNear, out.cameraFar);
    out.hasCamera = true;
  }
  else
  {
    out.cameraPosition = QVector3D(0.f, 1.f, 3.f);
    out.viewMatrix.setToIdentity();
    out.viewMatrix.lookAt(
        out.cameraPosition, QVector3D(0.f, 0.f, 0.f), QVector3D(0.f, 1.f, 0.f));
    out.projectionMatrix.setToIdentity();
    out.projectionMatrix.perspective(60.f, aspectRatio, 0.1f, 1000.f);
    out.cameraFov = 60.f;
    out.cameraNear = 0.1f;
    out.cameraFar = 1000.f;
    out.hasCamera = false;
  }

  // Every camera of the scene is a view of the one indirect batch (MULTIVIEW
  // and PER_CUBE_FACE presets index camera.data[i]), and the batch has one
  // order for all of them: back to front from the cameras' centre, which is
  // never farther from a view than half their spread. A Camera Array's faces
  // share their position, and distance does not depend on the view direction,
  // so the order is exact for each face. A selected camera (Camera Switch,
  // Camera Array) is taken as the view.
  QVector3D sortEye = out.cameraPosition;
  if(!cameraSelected && out.cameras.size() > 1)
  {
    sortEye = {};
    for(const auto& e : out.cameras)
      sortEye += e.worldTransform.column(3).toVector3D();
    sortEye /= float(out.cameras.size());
  }
  return sortEye;
}

void flattenScene(
    const ossia::scene_spec& scene, FlatScene& out, float aspectRatio,
    const GpuResourceRegistry* registry)
{
  if(!scene.state)
  {
    out.clear();
    return;
  }
  const auto& st = *scene.state;
  if(!beginFlatten(st, out))
    return;

  walkRoots(st, st.active_variant_index, out, registry, nullptr);
  resolveIndices(st, out);

  ossia::ptr_set<const ossia::camera_component*> seenCameras;
  seenCameras.reserve(out.cameras.size());
  for(const auto& e : out.cameras)
    seenCameras.insert(e.component.get());
  const QVector3D sortEye = resolveCameras(st, out, aspectRatio, seenCameras);
  sortBlendedDraws(out.draws, sortEye);
}

// ---- A merged scene, one walk per input ------------------------------------

static void flattenFragment(
    const ossia::scene_spec& input, int32_t activeVariant, FlatSceneFragment& out,
    const GpuResourceRegistry* registry)
{
  out.clear();
  const auto& st = *input.state;
  walkRoots(st, activeVariant, out.flat, registry, &out);

  const auto& f = out.flat;
  out.lightweight
      = f.draws.empty() && f.instances.empty() && f.primitive_clouds.empty()
        && f.volumes.empty() && f.scene_data.empty() && f.loaderLights.empty()
        && !(st.materials && !st.materials->empty())
        && !(st.skeletons && !st.skeletons->empty()) && st.inject_buffers.empty()
        && st.inject_textures.empty();
}

static bool sharePayloads(std::span<const FlatSceneFragment* const> fragments) noexcept
{
  for(std::size_t i = 0; i < fragments.size(); ++i)
  {
    for(std::size_t j = i + 1; j < fragments.size(); ++j)
    {
      const auto* fewer = &fragments[i]->payloads;
      const auto* more = &fragments[j]->payloads;
      if(fewer->size() > more->size())
        std::swap(fewer, more);
      for(const void* p : *fewer)
        if(more->contains(p))
          return true;
    }
  }
  return false;
}

// The walk of the merged scene keeps one entry per payload reached under one
// world transform (meshes, clouds, instances) or at all (scene_data), also
// when two inputs reach it. An input's own walk has done so within the input.
// True when no payload is reached by two inputs: `out` then holds every entry
// of every fragment.
static bool appendDrawables(
    std::span<const FlatSceneFragment* const> fragments, FlatScene& out)
{
  std::size_t draws = 0, instances = 0, clouds = 0, volumes = 0, data = 0;
  for(const auto* frag : fragments)
  {
    draws += frag->flat.draws.size();
    instances += frag->flat.instances.size();
    clouds += frag->flat.primitive_clouds.size();
    volumes += frag->flat.volumes.size();
    data += frag->flat.scene_data.size();
  }
  out.draws.reserve(draws);
  out.instances.reserve(instances);
  out.primitive_clouds.reserve(clouds);
  out.volumes.reserve(volumes);
  out.scene_data.reserve(data);

  if(fragments.size() < 2 || !sharePayloads(fragments))
  {
    for(const auto* frag : fragments)
    {
      const auto& f = frag->flat;
      out.draws.insert(out.draws.end(), f.draws.begin(), f.draws.end());
      out.instances.insert(out.instances.end(), f.instances.begin(), f.instances.end());
      out.primitive_clouds.insert(
          out.primitive_clouds.end(), f.primitive_clouds.begin(),
          f.primitive_clouds.end());
      out.volumes.insert(out.volumes.end(), f.volumes.begin(), f.volumes.end());
      out.scene_data.insert(
          out.scene_data.end(), f.scene_data.begin(), f.scene_data.end());
    }
    return true;
  }

  const auto cloudKey = [](const FlatScene::PrimitiveCloudDraw& d) {
    const ossia::buffer_resource* raw = d.cloud->raw_data.get();
    return makeInstanceKey(
        raw ? static_cast<const void*>(raw) : static_cast<const void*>(d.cloud.get()),
        d.worldTransform);
  };
  // What the inputs before the current one reached.
  ossia::hash_set<InstanceKey, InstanceKeyHash> placed;
  ossia::hash_set<const void*> unique;
  for(const auto* frag : fragments)
  {
    const auto& f = frag->flat;
    for(std::size_t i = 0; i < f.draws.size(); ++i)
      if(!placed.contains(
             makeInstanceKey(frag->drawMeshes[i], f.draws[i].worldTransform)))
        out.draws.push_back(f.draws[i]);
    for(const auto& d : f.primitive_clouds)
      if(!placed.contains(cloudKey(d)))
        out.primitive_clouds.push_back(d);
    // As the merged walk: once per volume under one world transform.
    for(const auto& v : f.volumes)
      if(!placed.contains(makeInstanceKey(v.volume.get(), v.worldTransform)))
        out.volumes.push_back(v);
    for(const auto& id : f.instances)
      if(!placed.contains(makeInstanceKey(id.instance.get(), id.worldTransform)))
        out.instances.push_back(id);
    for(const auto& sd : f.scene_data)
      if(unique.insert(sd.get()).second)
        out.scene_data.push_back(sd);

    for(std::size_t i = 0; i < f.draws.size(); ++i)
      placed.insert(makeInstanceKey(frag->drawMeshes[i], f.draws[i].worldTransform));
    for(const auto& d : f.primitive_clouds)
      placed.insert(cloudKey(d));
    for(const auto& v : f.volumes)
      placed.insert(makeInstanceKey(v.volume.get(), v.worldTransform));
    for(const auto& id : f.instances)
      placed.insert(makeInstanceKey(id.instance.get(), id.worldTransform));
  }
  return false;
}

// Whether an input before `fragments[k]` entered the node of `scope` under
// the same world.
static bool visitedBefore(
    std::span<const FlatSceneFragment* const> fragments, std::size_t k,
    const FlatSceneFragment::TransformScope& scope)
{
  InstanceKey key;
  key.ptr = scope.node;
  key.world = scope.world;
  for(std::size_t j = 0; j < k; ++j)
    if(fragments[j]->scratch && fragments[j]->scratch->nodes.contains(key))
      return true;
  return false;
}

// Lights and cameras are one entry per component across the whole scene.
// World transforms are the merged walk's, write for write, since a slot
// written twice keeps the last matrix: that walk does not enter a node again
// under the same world, so what an input emitted in a visit an earlier input
// made is left out. Such a visit emitted the same matrices into the same
// slots; dropping it keeps a later, different write to one of them the last.
static void appendLightweight(
    std::span<const FlatSceneFragment* const> fragments, FlatScene& out,
    ossia::ptr_set<const ossia::light_component*>& seenLights,
    ossia::ptr_set<const ossia::camera_component*>& seenCameras)
{
  out.lightArenaSlots.clear();
  out.loaderLights.clear();
  out.cameras.clear();
  out.worldTransforms.clear();
  seenLights.clear();
  seenCameras.clear();

  for(std::size_t k = 0; k < fragments.size(); ++k)
  {
    const auto* frag = fragments[k];
    const auto& f = frag->flat;
    // f.loaderLights is in increasing index order.
    std::size_t loader = 0;
    for(std::size_t i = 0; i < f.lightArenaSlots.size(); ++i)
    {
      const bool isLoader
          = loader < f.loaderLights.size() && f.loaderLights[loader].index == i;
      if(seenLights.insert(frag->lights[i]).second)
      {
        if(isLoader)
        {
          out.loaderLights.push_back(f.loaderLights[loader]);
          out.loaderLights.back().index = out.lightArenaSlots.size();
        }
        out.lightArenaSlots.push_back(f.lightArenaSlots[i]);
      }
      if(isLoader)
        ++loader;
    }

    for(const auto& cam : f.cameras)
      if(seenCameras.insert(cam.component.get()).second)
        out.cameras.push_back(cam);

    // Scopes are in walk order, a nested one inside its parent's range: the
    // first one visited before skips its range and the scopes nested in it.
    const auto& wt = f.worldTransforms;
    std::size_t next = 0;
    if(k > 0)
    {
      for(const auto& scope : frag->transformScopes)
      {
        if(scope.first < next || scope.end <= scope.first || scope.end > wt.size()
           || !visitedBefore(fragments, k, scope))
          continue;
        out.worldTransforms.insert(
            out.worldTransforms.end(), wt.begin() + next, wt.begin() + scope.first);
        next = scope.end;
      }
    }
    out.worldTransforms.insert(out.worldTransforms.end(), wt.begin() + next, wt.end());
  }
}

bool IncrementalFlatScene::upToDate(
    const Input& in, int32_t variant,
    const GpuResourceRegistry* registry) const noexcept
{
  if(!in.walked || in.version != in.state->version || in.variant != variant
     || in.registry != registry)
    return false;
  // A slot is freed without the scene that names it changing, and is never
  // live again once freed.
  if(registry)
    for(const auto& ref : in.fragment.liveSlots)
      if(!registry->isLive(ref))
        return false;
  return true;
}

void IncrementalFlatScene::composeFull(const ossia::scene_state& merged)
{
  m_composed = true;
  m_blendedRanks.clear();
  m_concatenated = false;
  if(!beginFlatten(merged, m_flat))
    return;

  m_concatenated = appendDrawables(m_fragments, m_flat);
  if(m_concatenated)
  {
    std::size_t draws = 0, blended = 0, instances = 0, clouds = 0, volumes = 0;
    for(auto& in : m_inputs)
    {
      in.firstVolume = volumes;
      volumes += in.fragment.flat.volumes.size();
      const auto& f = in.fragment.flat;
      const auto b = std::size_t(std::ranges::count_if(f.draws, isBlended));
      in.firstDraw = draws;
      in.firstBlended = blended;
      in.firstInstance = instances;
      in.firstCloud = clouds;
      draws += f.draws.size() - b;
      blended += b;
      instances += f.instances.size();
      clouds += f.primitive_clouds.size();
    }
    m_firstBlended = draws;
  }
  appendLightweight(m_fragments, m_flat, m_seenLights, m_seenCameras);
  resolveIndices(merged, m_flat);
  // The Scene Preprocessor's cameras are packed against the render size
  // later on: the mirror fields take a square aspect.
  const QVector3D sortEye = resolveCameras(merged, m_flat, 1.f, m_seenCameras);
  sortBlendedDraws(m_flat.draws, sortEye, &m_blendedRanks);
}

bool IncrementalFlatScene::composeLightweight(const ossia::scene_state& merged)
{
  appendLightweight(m_fragments, m_flat, m_seenLights, m_seenCameras);
  const QVector3D sortEye = resolveCameras(merged, m_flat, 1.f, m_seenCameras);
  // The camera the blended draws are sorted from moved: their order is part
  // of the draws.
  return blendedOrderHolds(m_flat.draws, m_blendedRanks, sortEye);
}

// The world matrices of the inputs that moved, written over those m_flat
// holds: sortBlendedDraws left the draws that are not blended in fragment
// order, and m_blendedRanks tells where each blended one went.
bool IncrementalFlatScene::composeTransforms(const ossia::scene_state& merged)
{
  if(!m_concatenated)
    return false;
  auto& draws = m_flat.draws;
  const std::size_t blendedCount = draws.size() - m_firstBlended;
  if(!m_blendedRanks.empty() && m_blendedRanks.size() != blendedCount)
    return false;
  m_blendedPlaces.resize(m_blendedRanks.size());
  for(std::size_t i = 0; i < m_blendedRanks.size(); ++i)
  {
    if(m_blendedRanks[i] >= blendedCount)
      return false;
    m_blendedPlaces[m_blendedRanks[i]] = uint32_t(i);
  }
  const auto blendedPlace = [&](std::size_t rank) {
    return m_firstBlended
           + (rank < m_blendedPlaces.size() ? m_blendedPlaces[rank] : rank);
  };

  for(const auto& in : m_inputs)
  {
    if(!in.moved)
      continue;
    const auto& f = in.fragment.flat;
    std::size_t opaque = in.firstDraw, blended = in.firstBlended;
    for(const auto& dc : f.draws)
    {
      const std::size_t i = isBlended(dc) ? blendedPlace(blended++) : opaque++;
      if(i >= draws.size())
        return false;
      draws[i].worldTransform = dc.worldTransform;
    }
    if(in.firstInstance + f.instances.size() > m_flat.instances.size()
       || in.firstCloud + f.primitive_clouds.size() > m_flat.primitive_clouds.size()
       || in.firstVolume + f.volumes.size() > m_flat.volumes.size())
      return false;
    for(std::size_t k = 0; k < f.volumes.size(); ++k)
      m_flat.volumes[in.firstVolume + k].worldTransform = f.volumes[k].worldTransform;
    for(std::size_t k = 0; k < f.instances.size(); ++k)
      m_flat.instances[in.firstInstance + k].worldTransform
          = f.instances[k].worldTransform;
    for(std::size_t k = 0; k < f.primitive_clouds.size(); ++k)
      m_flat.primitive_clouds[in.firstCloud + k].worldTransform
          = f.primitive_clouds[k].worldTransform;
  }
  return composeLightweight(merged);
}

bool IncrementalFlatScene::sameSources(
    const Input& in, const ossia::scene_state& st) const noexcept
{
  return in.materials == st.materials && in.skeletons == st.skeletons && !in.injects
         && st.inject_buffers.empty() && st.inject_textures.empty();
}

auto IncrementalFlatScene::update(
    std::span<const ossia::scene_spec* const> inputs,
    const ossia::scene_spec& merged, const GpuResourceRegistry* registry) -> Change
{
  if(!merged.state)
  {
    const bool had = m_composed;
    clear();
    return had ? Change::Full : Change::None;
  }
  const auto& st = *merged.state;
  const int32_t variant = st.active_variant_index;
  const ossia::scene_spec* const whole[1]{&merged};
  if(inputs.empty())
    inputs = whole;

  // Keep the walk of each input that is still there, whatever its position.
  std::swap(m_inputs, m_previous);
  m_inputs.clear();
  m_inputs.reserve(inputs.size());
  bool structural = !m_composed || inputs.size() != m_previous.size();
  ossia::small_vector<int, 8> match(inputs.size(), -1);
  ossia::small_vector<bool, 8> claimed(m_previous.size(), false);
  for(std::size_t i = 0; i < inputs.size(); ++i)
  {
    const auto it
        = std::ranges::find(m_previous, inputs[i]->state, &Input::state);
    if(!inputs[i]->state || it == m_previous.end())
      continue;
    match[i] = int(it - m_previous.begin());
    claimed[std::size_t(match[i])] = true;
    // Found once: the same state on two inputs is two walks.
    it->state.reset();
  }

  bool heavy = false;
  bool light = false;
  bool moved = false;
  for(std::size_t i = 0; i < inputs.size(); ++i)
  {
    const auto& state = inputs[i]->state;
    if(!state)
    {
      structural = true;
      continue;
    }
    // An input that publishes a new state for each change is the one at the
    // same place whose state is gone.
    const bool replaced
        = match[i] < 0 && !structural && i < m_previous.size() && !claimed[i];
    bool known = true;
    if(match[i] >= 0)
    {
      structural |= std::size_t(match[i]) != i;
      m_inputs.push_back(std::move(m_previous[std::size_t(match[i])]));
    }
    else if(replaced)
    {
      m_inputs.push_back(std::move(m_previous[i]));
      m_inputs.back().walked = false;
    }
    else
    {
      structural = true;
      known = false;
      m_inputs.emplace_back();
    }

    auto& in = m_inputs.back();
    in.state = state;
    in.moved = false;
    if(upToDate(in, variant, registry))
      continue;
    const bool wasLightweight = known && in.fragment.lightweight;
    const auto visible = withoutHiddenDrawables(*inputs[i]);
    // A lightweight input is as cheap to walk afresh.
    in.moved = in.holdsWalk && !in.fragment.lightweight && in.variant == variant
               && in.registry == registry && sameSources(in, *state)
               && walkRoots(
                   *visible.state, variant, in.fragment.flat, registry,
                   &in.fragment, true);
    if(in.moved)
    {
      moved = true;
      ++m_transformWalks;
    }
    else
    {
      flattenFragment(visible, variant, in.fragment, registry);
      (wasLightweight && in.fragment.lightweight ? light : heavy) = true;
    }
    in.version = state->version;
    in.variant = variant;
    in.registry = registry;
    in.walked = true;
    in.holdsWalk = true;
    in.materials = state->materials;
    in.skeletons = state->skeletons;
    in.injects = !state->inject_buffers.empty() || !state->inject_textures.empty();
    ++m_walks;
  }
  m_previous.clear();

  m_fragments.clear();
  m_fragments.reserve(m_inputs.size());
  for(const auto& in : m_inputs)
    m_fragments.push_back(&in.fragment);

  if(!structural && !heavy)
  {
    if(!light && !moved)
      return Change::None;
    // A scene with nothing to flatten is left cleared, default camera
    // included: composeFull does that.
    if(hasContent(st))
    {
      if(moved && composeTransforms(st))
        return Change::Transforms;
      if(!moved && composeLightweight(st))
        return Change::Lightweight;
    }
  }
  composeFull(st);
  return Change::Full;
}

void IncrementalFlatScene::clear()
{
  m_inputs.clear();
  m_previous.clear();
  m_fragments.clear();
  m_flat.clear();
  m_blendedRanks.clear();
  m_firstBlended = 0;
  m_concatenated = false;
  m_composed = false;
}

namespace
{
constexpr uint64_t alignVolume(uint64_t bytes) noexcept
{
  return (bytes + 31) & ~uint64_t(31);
}
}

void planSceneVolumes(
    const FlatScene& fs, uint64_t limit,
    const std::vector<SceneVolumePlan::Placed>& previous, SceneVolumePlan& plan)
{
  plan.clear();

  // The grids that are uploaded, in order, and the row of each.
  struct Wanted
  {
    const ossia::buffer_data* cpu{};
    uint64_t key{};
    uint32_t row{};
  };
  ossia::small_vector<Wanted, 8> wanted;

  for(const auto& vd : fs.volumes)
  {
    if(!vd.volume)
      continue;
    const ossia::volume_component& vol = *vd.volume;
    SceneVolumeGPU row{};
    row.first_grid = uint32_t(plan.grids.size());

    float lo[3]{FLT_MAX, FLT_MAX, FLT_MAX}, hi[3]{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for(const ossia::volume_grid& grid : vol.grids)
    {
      const ossia::buffer_data* cpu
          = grid.data ? ossia::get_if<ossia::buffer_data>(&grid.data->resource)
                      : nullptr;
      if(!cpu || !cpu->data || cpu->byte_size <= 0)
        continue;

      uint64_t key = grid.data->content_hash;
      if(key == 0)
      {
        // No identity from the producer: the address alone is reused by the
        // next frame of a sequence.
        key = 0x766f6c756d65ull;
        ossia::hash_combine(key, uint64_t(uintptr_t(cpu->data.get())));
        ossia::hash_combine(key, uint64_t(grid.data->dirty_index));
        ossia::hash_combine(key, uint64_t(cpu->byte_size));
        if(key == 0)
          key = 1;
      }

      SceneVolumeGridGPU g{};
      QMatrix4x4 local;
      std::copy_n(grid.index_to_local, 16, local.data());
      const QMatrix4x4 toWorld = vd.worldTransform * local;
      std::copy_n(toWorld.constData(), 16, g.index_to_world);
      std::copy_n(toWorld.inverted().constData(), 16, g.world_to_index);
      const bool empty = grid.index_max[0] < grid.index_min[0]
                         || grid.index_max[1] < grid.index_min[1]
                         || grid.index_max[2] < grid.index_min[2];
      for(int c = 0; c < 3 && !empty; c++)
      {
        g.index_min[c] = float(grid.index_min[c]);
        g.index_max[c] = float(grid.index_max[c]) + 1.f;
      }
      if(!empty)
      {
        for(int corner = 0; corner < 8; corner++)
        {
          const QVector3D w = toWorld.map(QVector3D(
              (corner & 1) ? g.index_max[0] : g.index_min[0],
              (corner & 2) ? g.index_max[1] : g.index_min[1],
              (corner & 4) ? g.index_max[2] : g.index_min[2]));
          for(int c = 0; c < 3; c++)
          {
            lo[c] = std::min(lo[c], w[c]);
            hi[c] = std::max(hi[c], w[c]);
          }
        }
      }
      const bool vector = grid.type == ossia::volume_grid::value_type::vector_float;
      g.name_hash = sceneVolumeGridNameHash(grid.name);
      g.word = 0xFFFFFFFFu;
      g.words = uint32_t((uint64_t(cpu->byte_size) + 3) / 4);
      g.value_type = vector ? 6u : 1u;
      g.components = vector ? 3u : 1u;
      g.grid_class = uint32_t(grid.cls);
      g.volume = uint32_t(plan.table.size());
      g.index = row.grid_count++;
      wanted.push_back({cpu, key, uint32_t(plan.grids.size())});
      plan.grids.push_back(g);
    }
    // Nothing to read in it: no row.
    if(row.grid_count == 0)
      continue;

    std::copy_n(vd.worldTransform.constData(), 16, row.local_to_world);
    for(int c = 0; c < 3; c++)
    {
      row.bounds_min[c] = lo[c] <= hi[c] ? lo[c] : 0.f;
      row.bounds_max[c] = lo[c] <= hi[c] ? hi[c] : 0.f;
    }
    plan.table.push_back(row);
  }

  // Each grid where the one before it was, when all of them fit.
  bool keep = previous.size() == wanted.size();
  for(std::size_t i = 0; keep && i < wanted.size(); i++)
    keep = alignVolume(uint64_t(wanted[i].cpu->byte_size)) <= previous[i].capacity;

  plan.placed.reserve(wanted.size());
  uint64_t cursor = 0;
  for(std::size_t i = 0; i < wanted.size(); i++)
  {
    const Wanted& w = wanted[i];
    const uint64_t size = alignVolume(uint64_t(w.cpu->byte_size));
    SceneVolumePlan::Placed p;
    p.cpu = w.cpu;
    p.key = w.key;
    if(keep)
    {
      p.offset = previous[i].offset;
      p.capacity = previous[i].capacity;
    }
    else
    {
      // With room to grow when there is room, without when that is what
      // makes it fit.
      const uint64_t roomy = alignVolume(size + size / 4);
      p.offset = cursor;
      p.capacity = cursor + roomy <= limit ? roomy : size;
      if(cursor + p.capacity > limit)
      {
        // Its row keeps saying that it is not in the buffer.
        plan.dropped++;
        continue;
      }
      cursor += p.capacity;
    }
    // In words: what a shader indexes the buffer with.
    plan.grids[w.row].word = uint32_t(p.offset / 4);
    plan.total = std::max(plan.total, p.offset + p.capacity);
    plan.placed.push_back(p);
  }
}

}
