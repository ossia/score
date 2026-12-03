#include <Gfx/Graph/SceneGPUState.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/ptr_set.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/hash.hpp>

#include <QDebug>
#include <QQuaternion>

#include <algorithm>
#include <array>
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
  gpu.transmission[1] = std::isfinite(mc.volume.attenuation_distance)
                            ? mc.volume.attenuation_distance : 0.f;
  gpu.transmission[2] = 0.f;    // dispersion_scale — not in glTF
  gpu.transmission[3] = 20.f;   // dispersion Abbe number — crown-glass default
  gpu.transmission_color[0] = mc.volume.attenuation_color[0];
  gpu.transmission_color[1] = mc.volume.attenuation_color[1];
  gpu.transmission_color[2] = mc.volume.attenuation_color[2];
  gpu.transmission_color[3] = 0.f;    // scatter_anisotropy — not in glTF
  // transmission_scatter stays at zero (no volumetric scattering in glTF).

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

  // Thin-film iridescence. glTF carries min/max thickness; OpenPBR
  // reference impl uses a single thickness (the film is nominally
  // uniform; spatial variation would need a texture). Average the two.
  gpu.thin_film[0] = mc.iridescence.factor;
  gpu.thin_film[1]
      = (mc.iridescence.thickness_min + mc.iridescence.thickness_max) * 0.5f;
  gpu.thin_film[2] = mc.iridescence.ior;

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

// Visitor that walks the scene_payload tree and collects draw calls, lights, cameras.
struct FlattenVisitor
{
  FlatScene& out;
  QMatrix4x4 parentWorld;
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

  bool stamped(
      const ossia::gpu_slot_ref& ref, GpuResourceRegistry::Arena arena) const noexcept
  {
    if(ref.size == 0)
      return false;
    return !registry || registry->isLiveIn(ref, arena);
  }

  // Identity-based dedup for shared payload pointers reachable through several
  // tree paths: the visitor's contract is one entry per unique payload object.
  // merge_scenes and SceneGroup already dedup roots, so this only fires on
  // genuinely shared sub-tree references.
  //
  // Nodes, meshes and clouds dedup by (pointer, accumulated world transform) so
  // distinct instances of a shared prototype survive -- see InstanceKey. Lights,
  // cameras, scene_data and instances keep plain pointer dedup: the duplicator
  // path does not multiply them.
  ossia::hash_set<InstanceKey, InstanceKeyHash> seenNodes;
  ossia::hash_set<InstanceKey, InstanceKeyHash> seenClouds;
  // Secondary dedup key for clouds: the raw_data pointer. FormatOverride clones
  // the primitive_cloud_component to rewrite format_id but keeps the underlying
  // raw_data shared, so two components pointing at the same raw_data are one
  // upload's worth of GPU bytes. Falls back to the component pointer when
  // raw_data is null, and is still combined with the world transform.
  ossia::hash_set<InstanceKey, InstanceKeyHash> seenCloudRawData;
  ossia::hash_set<InstanceKey, InstanceKeyHash> seenMeshes;
  ossia::ptr_set<const ossia::light_component*> seenLights;
  ossia::ptr_set<const ossia::camera_component*> seenCameras;
  ossia::ptr_set<const ossia::scene_data*> seenSceneData;
  ossia::ptr_set<const ossia::instance_component*> seenInstances;

  void visitPayload(const ossia::scene_payload& payload)
  {
    if(auto* subnode = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      // Key on (node, parentWorld): the same prototype node reached under a
      // different accumulated transform (duplicator) is a distinct instance.
      if(*subnode
         && seenNodes.insert(makeInstanceKey(subnode->get(), parentWorld)).second)
        visitNode(**subnode);
    }
    else if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      if(*mesh
         && seenMeshes.insert(makeInstanceKey(mesh->get(), parentWorld)).second)
        visitMesh(*mesh);
    }
    else if(auto* light = ossia::get_if<ossia::light_component_ptr>(&payload))
    {
      if(*light && seenLights.insert(light->get()).second)
      {
        // Arena slot index for shader-side arena-direct light reads.
        // Producer-less lights (FBX/glTF-embedded) get the 0xFFFFFFFF
        // sentinel here and are recorded with their world transform, for
        // the preprocessor to give them a slot.
        if(stamped((*light)->raw_slot, GpuResourceRegistry::Arena::RawLight))
        {
          out.lightArenaSlots.push_back((*light)->raw_slot.internal_index);
        }
        else
        {
          out.loaderLights.push_back({*light, parentWorld, out.lightArenaSlots.size()});
          out.lightArenaSlots.push_back(0xFFFFFFFFu);
        }
      }
    }
    else if(auto* camera = ossia::get_if<ossia::camera_component_ptr>(&payload))
    {
      if(*camera && seenCameras.insert(camera->get()).second)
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
        out.worldTransforms.push_back(
            WorldTransformEmit{parentWorld, xform->raw_slot.internal_index});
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
      if(*sd && seenSceneData.insert(sd->get()).second)
        out.scene_data.push_back(*sd);
    }
    else if(auto* inst = ossia::get_if<ossia::instance_component_ptr>(&payload))
    {
      // GPU-instanced mesh: collect — the ScenePreprocessor emits one DrawCall with
      // instances=instance_count and forwards the instance SSBOs.
      if(*inst && seenInstances.insert(inst->get()).second)
        out.instances.push_back({*inst, parentWorld, -1, currentTransformSlot});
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
            = raw ? seenCloudRawData.insert(makeInstanceKey(raw, parentWorld))
                        .second
                  : seenClouds.insert(makeInstanceKey(pc->get(), parentWorld))
                        .second;
        if(unique)
        {
          FlatScene::PrimitiveCloudDraw d;
          d.cloud = *pc;
          d.worldTransform = parentWorld;
          d.transform_slot = currentTransformSlot;
          out.primitive_clouds.push_back(std::move(d));
        }
      }
    }
    else if(auto* vol = ossia::get_if<ossia::volume_component_ptr>(&payload))
    {
      if(*vol && !(*vol)->grids.empty()
         && seenClouds.insert(makeInstanceKey(vol->get(), parentWorld)).second)
        out.volumes.push_back({*vol, parentWorld});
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

    for(auto& child : *node.children)
    {
      visitPayload(child);
    }

    parentWorld = savedWorld;
    currentNodeId = savedNodeId;
    currentTransformSlot = savedTransformSlot;
  }

  void visitMesh(const ossia::mesh_component_ptr& mesh)
  {
    const ossia::mesh_component& mc = *mesh;
    for(const auto& prim : mc.primitives)
    {
      if(prim.vertex_buffers.empty() || prim.vertex_count == 0)
      {
        continue;
      }
      DrawCall dc;
      dc.owned_mesh = primitiveToGeometry(prim);
      dc.mesh = dc.owned_mesh.get();
      // Prefer the producer-stamped stable_id (identity survives merge
      // reshuffles AND source-primitive pointer churn on rebuilds).
      // Fall back to the pointer bits when the producer hasn't stamped
      // one yet — legacy behaviour.
      dc.stable_id
          = prim.stable_id != 0
                ? prim.stable_id
                : reinterpret_cast<uint64_t>(&prim);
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
static void sortBlendedDraws(std::vector<DrawCall>& draws, QVector3D eye)
{
  const auto blended = [](const DrawCall& dc) {
    return dc.material && dc.material->alpha == ossia::alpha_mode::blend;
  };
  const auto first = std::stable_partition(
      draws.begin(), draws.end(), [&](const DrawCall& dc) { return !blended(dc); });
  if(std::distance(first, draws.end()) < 2)
    return;

  const auto distance = [&](const DrawCall& dc) {
    const auto& b = dc.local_bounds;
    const QVector3D centre
        = b.empty() ? QVector3D{}
                    : QVector3D{
                          0.5f * (b.min[0] + b.max[0]), 0.5f * (b.min[1] + b.max[1]),
                          0.5f * (b.min[2] + b.max[2])};
    return (dc.worldTransform.map(centre) - eye).lengthSquared();
  };
  std::vector<std::pair<float, std::size_t>> order;
  order.reserve(std::size_t(std::distance(first, draws.end())));
  for(auto it = first; it != draws.end(); ++it)
    order.emplace_back(distance(*it), std::size_t(it - draws.begin()));
  std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
    return a.first > b.first;
  });
  std::vector<DrawCall> sorted;
  sorted.reserve(order.size());
  for(const auto& [d, i] : order)
    sorted.push_back(std::move(draws[i]));
  std::move(sorted.begin(), sorted.end(), first);
}

void flattenScene(
    const ossia::scene_spec& scene, FlatScene& out, float aspectRatio,
    const GpuResourceRegistry* registry)
{
  struct FlatProbeSummary
  {
    FlatScene& o;
    ~FlatProbeSummary()
    {
    }
  } _flatProbeSummary{out};
  out.clear();

  if(!scene.state)
    return;

  // scene_state::empty() reports on `roots` ALONE, but a scene_state also
  // carries cameras, materials and skeletons as independent vectors: a
  // camera-only scene is legitimate, as the camera block further down says
  // in as many words ("producers that don't want to embed a camera node
  // can publish via `cameras` only").
  //
  // Bailing on roots-empty would drop such a scene whole and leave the
  // consumer on the default eye, as though no camera had been published
  // at all. Bail only when there is genuinely nothing to flatten.
  const bool hasRoots = scene.state->roots && !scene.state->roots->empty();
  const bool hasCameras = scene.state->cameras && !scene.state->cameras->empty();
  const bool hasMaterials
      = scene.state->materials && !scene.state->materials->empty();
  const bool hasSkeletons
      = scene.state->skeletons && !scene.state->skeletons->empty();
  if(!hasRoots && !hasCameras && !hasMaterials && !hasSkeletons)
    return;

  // Pack materials — base + extensions in lockstep. Both vectors grow
  // together so `material_extensions[i]` always corresponds to
  // `materials[i]`. Missing extension data (no KHR_* extension on a
  // given glTF material) lands as the default-constructed struct,
  // which is the OpenPBR spec default (all lobe weights = 0, IORs at
  // 1.5, etc.) — consumer shaders can blindly read it and get
  // identity behaviour where the file didn't opt in.
  if(scene.state->materials)
  {
    for(auto& mat : *scene.state->materials)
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

  if(scene.state->skeletons)
  {
    out.skins.reserve(scene.state->skeletons->size());
    for(const auto& sk : *scene.state->skeletons)
      out.skins.push_back(sk ? packSkeleton(*sk) : SkeletonGPU{});
  }

  // Walk the node tree. mesh_primitive / mesh_component now carry
  // direct shared_ptr references to their material and skin, so no
  // per-root index-bias bookkeeping is required.
  QMatrix4x4 identity;
  FlattenVisitor vis{out, identity};
  vis.registry = registry;
  // KHR_materials_variants: seed the visitor from scene_state. When
  // no variants are declared (typical) this stays at -1 and the
  // per-draw override branch compiles to a cheap null-check.
  vis.activeVariant = scene.state->active_variant_index;
  // Null-safe: reaching here does not imply roots exist -- a camera-only
  // scene has none, and `roots` is a shared_ptr that is unset then.
  const std::vector<ossia::scene_node_ptr> no_roots;
  const auto& roots = scene.state->roots ? *scene.state->roots : no_roots;
  for(std::size_t ri = 0; ri < roots.size(); ++ri)
  {
    // Same dedup contract as visitPayload's scene_node_ptr branch:
    // skip roots whose (pointer, world transform) was already walked.
    // merge_scenes / SceneGroup are expected to dedup before this point,
    // but a scene_state assembled by hand could still place the same root
    // in `roots[]` more than once. Roots are walked at the visitor's
    // current world (identity here), matching the key visitPayload uses.
    if(!roots[ri]
       || !vis.seenNodes.insert(makeInstanceKey(roots[ri].get(), vis.parentWorld))
               .second)
      continue;
    vis.visitNode(*roots[ri]);
  }

  // Resolve DrawCall::materialIndex / ::skinIndex from the direct
  // shared_ptr references stamped on each draw. materialIndex is the
  // position of dc.material inside scene.state->materials (packed
  // above into out.materials in the same order), so the shaders can
  // continue to SSBO-index into scene_materials[draw.material_index].
  if(scene.state->materials && !scene.state->materials->empty())
  {
    ossia::hash_map<const ossia::material_component*, int> mat_index;
    mat_index.reserve(scene.state->materials->size());
    for(std::size_t i = 0; i < scene.state->materials->size(); ++i)
    {
      const auto& m = (*scene.state->materials)[i];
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
  if(scene.state->skeletons && !scene.state->skeletons->empty())
  {
    ossia::hash_map<const ossia::skeleton_component*, int> skin_index;
    skin_index.reserve(scene.state->skeletons->size());
    for(std::size_t i = 0; i < scene.state->skeletons->size(); ++i)
    {
      const auto& s = (*scene.state->skeletons)[i];
      if(s)
        skin_index[s.get()] = (int)i;
    }
    const auto& skels = *scene.state->skeletons;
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

  // Also surface any cameras registered at scene_state level (producers
  // that don't want to embed a camera node can publish via `cameras` only).
  // Dedup against the set the tree walk already collected: a camera that
  // appears both as a tree payload (with worldTransform) AND in
  // scene_state.cameras would otherwise be entered twice — once with
  // its real placement, once at identity — and the active-camera resolver
  // would pick the wrong one half the time.
  if(scene.state->cameras)
  {
    for(const auto& cam : *scene.state->cameras)
    {
      if(!cam || !vis.seenCameras.insert(cam.get()).second)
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
  if(!out.cameras.empty())
  {
    out.activeCameraIndex = 0;
    if(scene.state->active_camera_id.value != 0)
    {
      for(std::size_t i = 0; i < out.cameras.size(); ++i)
      {
        if(out.cameras[i].node_id == scene.state->active_camera_id)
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
  sortBlendedDraws(out.draws, sortEye);
}

namespace
{
// Which slot of SceneVolumeGPU::grid a grid goes to by its name and type,
// -1 for none. `haveDensity`: the volume already has its density grid.
int volumeGridSlot(const ossia::volume_grid& grid, bool haveDensity) noexcept
{
  const bool scalar = grid.type == ossia::volume_grid::value_type::scalar_float;
  const std::string_view name = grid.name;
  if(scalar && name == "density")
    return 0;
  if(scalar && (name == "temperature" || name == "heat" || name == "flame"
                || name == "flames" || name == "emission"))
    return 1;
  if(!scalar && (name == "v" || name == "vel" || name == "velocity"))
    return 2;
  if(!scalar && (name == "Cd" || name == "color"))
    return 3;
  if(scalar && !haveDensity)
    return 0;
  return -1;
}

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

  // The grids that are uploaded, in order, and the row and slot of each.
  struct Wanted
  {
    const ossia::buffer_data* cpu{};
    uint64_t key{};
    uint32_t row{};
    int slot{};
  };
  ossia::small_vector<Wanted, 8> wanted;

  for(const auto& vd : fs.volumes)
  {
    if(!vd.volume)
      continue;
    const ossia::volume_component& vol = *vd.volume;
    SceneVolumeGPU row{};
    std::fill_n(row.grid, 4, 0xFFFFFFFFu);
    const std::size_t firstWanted = wanted.size();

    int lo[3]{INT_MAX, INT_MAX, INT_MAX}, hi[3]{INT_MIN, INT_MIN, INT_MIN};
    bool taken[4]{};
    for(const ossia::volume_grid& grid : vol.grids)
    {
      const ossia::buffer_data* cpu
          = grid.data ? ossia::get_if<ossia::buffer_data>(&grid.data->resource)
                      : nullptr;
      if(!cpu || !cpu->data || cpu->byte_size <= 0)
        continue;

      const int slot = volumeGridSlot(grid, taken[0]);
      if(slot < 0 || taken[slot])
        continue;
      // Nothing reads the velocity and colour grids yet, and they are the
      // largest ones (three values per voxel): they are not uploaded,
      // which matters for a sequence, where every frame is an upload.
      if(slot >= 2)
        continue;
      taken[slot] = true;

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
      if(slot == 0)
        row.grid_class = uint32_t(grid.cls);
      row.grid_count++;
      wanted.push_back({cpu, key, uint32_t(plan.table.size()), slot});

      for(int c = 0; c < 3; c++)
      {
        if(grid.index_max[c] < grid.index_min[c])
          continue;
        lo[c] = std::min(lo[c], grid.index_min[c]);
        hi[c] = std::max(hi[c], grid.index_max[c] + 1);
      }
    }
    // A volume is its density grid: without one it has no row, and its
    // other grids are not uploaded.
    if(row.grid_count == 0 || !taken[0])
    {
      wanted.resize(firstWanted);
      continue;
    }

    QMatrix4x4 local;
    std::copy_n(vol.index_to_local, 16, local.data());
    const QMatrix4x4 toWorld = vd.worldTransform * local;
    std::copy_n(toWorld.constData(), 16, row.index_to_world);
    std::copy_n(toWorld.inverted().constData(), 16, row.world_to_index);
    for(int c = 0; c < 3; c++)
    {
      row.index_min[c] = lo[c] <= hi[c] ? float(lo[c]) : 0.f;
      row.index_max[c] = lo[c] <= hi[c] ? float(hi[c]) : 0.f;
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
        // The row keeps saying that the volume has no such grid.
        plan.dropped++;
        SceneVolumeGPU& row = plan.table[w.row];
        if(row.grid_count > 0)
          row.grid_count--;
        continue;
      }
      cursor += p.capacity;
    }
    // In words: what a shader indexes the buffer with.
    plan.table[w.row].grid[w.slot] = uint32_t(p.offset / 4);
    plan.total = std::max(plan.total, p.offset + p.capacity);
    plan.placed.push_back(p);
  }
  // Every row has a density grid: a volume whose density did not fit has
  // none.
  if(plan.dropped > 0)
    std::erase_if(plan.table, [](const SceneVolumeGPU& row) {
      return row.grid[0] == 0xFFFFFFFFu;
    });
}

}
