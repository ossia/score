#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/RhiComputeBarrier.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>  // MaterialGPU layout
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>

#include <score/gfx/Vulkan.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>
#include <QImage>

#if QT_CONFIG(opengl)
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#endif

#include <algorithm>
#include <limits>

namespace score::gfx
{
namespace
{
// Per-arena configuration: fixed-stride layout, buffer capacity = stride x
// slot_count, consumer shaders index arena.entries[slot_index] with std430
// stride == slot_stride. Capacities are a hard cap -- allocate() logs and
// returns an invalid Slot on overflow; growth in place is not implemented.
struct ArenaConfig
{
  uint32_t slot_stride;   // byte stride per slot
  uint32_t slot_count;    // number of slots
  QRhiBuffer::UsageFlags usage;
  QRhiBuffer::Type type;
  const char* name;
};

// Entry order MUST match the Arena enum in GpuResourceRegistry.hpp.
constexpr ArenaConfig kArenaConfigs[(std::size_t)GpuResourceRegistry::Arena::Count_]
    = {
        // RawCamera — 64 B stride × 32 slots = 2 KiB. UBO dynamic.
        {64, 32, QRhiBuffer::UniformBuffer, QRhiBuffer::Dynamic,
         "GpuResourceRegistry::raw_camera"},

        // RawLight: 64 B x 4096 = 256 KiB, SSBO static since QRhi forbids
        // StorageBuffer + Dynamic. Sized for VJ / particle workflows emitting
        // thousands of procedural lights; a typical file scene pays only for the
        // slots it uses, the rest is dormant device-local memory. Keep in sync with
        // ScenePreprocessor's lightIdxBytes floor, which must be slot_count * 4.
        {64, 4096, QRhiBuffer::StorageBuffer, QRhiBuffer::Static,
         "GpuResourceRegistry::raw_light"},

        // RawTransform — 64 B stride × 16384 slots = 1 MiB. Sized for
        //   heavy glTF / FBX scenes with 5-10k nodes.
        {64, 16384, QRhiBuffer::StorageBuffer, QRhiBuffer::Static,
         "GpuResourceRegistry::raw_transform"},

        // Material — 80 B stride × 32768 slots = 2.5 MiB. Shader indexes
        //   this arena directly as scene_materials.entries[material_index].
        //   Sized for enterprise / architectural-scale USD content (city
        //   assemblies, CAD exports, Pixar Kitchen_set-class scenes) —
        //   those routinely pack 1k–20k unique materials across all their
        //   per-prop references. Small scenes pay only for the first N
        //   used slots; the rest is dormant SSBO space.
        {80, 32768, QRhiBuffer::StorageBuffer, QRhiBuffer::Static,
         "GpuResourceRegistry::material"},

        // Env — 64 B stride × 8 slots = 512 B. UBO dynamic.
        {64, 8, QRhiBuffer::UniformBuffer, QRhiBuffer::Dynamic,
         "GpuResourceRegistry::env"},
};

// Of the vertex streams, and of each range of the index stream.
constexpr uint32_t kMaxMeshAllocations = 128u * 1024u;

// The allocator looks for room in size classes an eighth apart: a range is sure
// to have it for a mesh with that much to spare.
constexpr uint64_t withMeshRoom(uint64_t total, uint32_t largest) noexcept
{
  return total + largest / 8u + 8u;
}

// About five seconds: how long the room of the arena is kept for meshes that may
// come back, and an allocation that failed is not tried again.
constexpr uint32_t kMeshIdleFrames = 300;
} // namespace

GpuResourceRegistry::~GpuResourceRegistry()
{
  destroy();
}

void GpuResourceRegistry::init(QRhi& rhi, QRhiResourceUpdateBatch& batch)
{
  SCORE_ASSERT(!m_rhi);
  m_rhi = &rhi;

  for(std::size_t i = 0; i < m_arenas.size(); ++i)
  {
    auto& a = m_arenas[i];
    const auto& cfg = kArenaConfigs[i];
    const uint32_t bytes = cfg.slot_stride * cfg.slot_count;

    a.buffer = rhi.newBuffer(cfg.type, cfg.usage, bytes);
    a.buffer->setName(cfg.name);
    if(!a.buffer->create())
    {
      qWarning() << "GpuResourceRegistry: failed to create arena buffer"
                 << cfg.name
                 << "— falling back to null (allocations will fail)";
      delete a.buffer;
      a.buffer = nullptr;
      continue;
    }
    // Zero-fill the arena: Vulkan does not initialise VkBuffer memory, and arenas
    // are sparse-uploaded -- each Light / Material / Transform / Camera node writes
    // only its own slot -- so on a fresh RenderList every consumer indexing past
    // the populated range would read whatever the device-memory page held.
    //
    // About 4 MiB total per RenderList init across all arenas, once per resize.
    // RhiClearBuffer routes Dynamic buffers through chunked updateDynamicBuffer
    // and Static ones through uploadStaticBuffer, both fed from a thread-local
    // zero pool.
    RhiClearBuffer::clearBuffer(rhi, batch, a.buffer, 0, bytes);

    // Cleared: whatever a slot was given before this buffer is not in it.
    a.upload_epoch++;

    a.slot_stride = cfg.slot_stride;
    a.slot_count = cfg.slot_count;
    a.usage = cfg.usage;
    a.type = cfg.type;
    // Generation table sized to slot_count. Start at 1 so a freshly-
    // default gpu_slot_ref (generation=0) never matches a real slot.
    //
    // On a RE-init, resume ABOVE whatever the previous incarnation reached
    // rather than restarting at 1: a stale ref from before the teardown holds
    // one of those old values, and re-using them hands it a false "live".
    // The teardown paths bump on the way out, so this only has to not go
    // backwards. Slots beyond the retained table (a re-init that grew the
    // arena) have never been handed out and start at 1.
    {
      std::vector<uint32_t> seeded(cfg.slot_count, 1u);
      const auto carried
          = std::min<std::size_t>(cfg.slot_count, a.slot_generations.size());
      for(std::size_t i = 0; i < carried; ++i)
        seeded[i] = a.slot_generations[i] + 1u;
      a.slot_generations = std::move(seeded);
    }
    // Free-list stack: push slots in reverse order so pop yields slot
    // index 0, 1, 2, ... in allocation order. Keeps the arena buffer
    // densely packed at the front, which downstream tooling may assume.
    a.free_slots.clear();
    a.free_slots.reserve(cfg.slot_count);
    for(uint32_t s = cfg.slot_count; s-- > 0;)
      a.free_slots.push_back(s);
  }

  // Reserve Material arena slot 0 as the "default material" sentinel.
  // arenaSlotForMaterial(nullptr) returns 0; seedDefaults() writes a
  // white-dielectric MaterialGPU into that slot once a resource-update
  // batch is available. Pop from the free-list now so no producer can
  // claim it. (Other arenas keep slot 0 available — only Material has
  // the "null fallback" semantics.)
  {
    auto& mat = m_arenas[(std::size_t)Arena::Material];
    if(!mat.free_slots.empty() && mat.free_slots.back() == 0u)
      mat.free_slots.pop_back();
  }

  // Mesh arena — one QRhiBuffer per attribute stream, plus TWO shared
  // OffsetAllocators (vertex-units and index-units). See the
  // "Indirect-draw correctness invariant" block in GpuResourceRegistry.hpp
  // for why the allocators are NOT per-stream: a single baseVertex applies to all
  // vertex bindings, so per-mesh byte offsets across streams must be
  // proportional to per-stream stride. One allocator → one logical
  // vertex slot → guaranteed lockstep.
  const auto startSlots = [](const char* variable, MeshStream s) {
    const uint32_t slots = kMeshCapBytes[(std::size_t)s] / kMeshStride[(std::size_t)s];
    const qint64 asked = qEnvironmentVariable(variable).toLongLong();
    return asked > 0 ? uint32_t(std::min<qint64>(asked, slots)) : slots;
  };
  const uint32_t startVertices
      = startSlots("SCORE_GFX_MESH_ARENA_VERTICES", MeshStream::Positions);
  const uint32_t startIndices
      = startSlots("SCORE_GFX_MESH_ARENA_INDICES", MeshStream::Indices);
  m_meshMemoryLimit
      = qEnvironmentVariable("SCORE_GFX_MESH_ARENA_MAX_BYTES").toULongLong();
  for(std::size_t i = 0; i < m_meshStreams.size(); ++i)
  {
    auto& s = m_meshStreams[i];
    const uint32_t bytes
        = (i == (std::size_t)MeshStream::Indices ? startIndices : startVertices)
          * kMeshStride[i];

    using UF = QRhiBuffer::UsageFlags;
    UF usage;
    if(i == (std::size_t)MeshStream::Indices)
      // Storage too: the Scene Preprocessor widens uint16 GPU indices into it
      // with a compute pass where a buffer copy cannot (widensGpuIndices).
      usage = UF(QRhiBuffer::IndexBuffer | QRhiBuffer::StorageBuffer);
    else
      usage = UF(QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer);

    usage = compatibleBufferUsage(rhi, usage);
    s.buffer = rhi.newBuffer(QRhiBuffer::Static, usage, bytes);
    const char* names[(std::size_t)MeshStream::Count_] = {
        "MeshArena::positions", "MeshArena::normals",
        "MeshArena::texcoords", "MeshArena::tangents",
        "MeshArena::colors",    "MeshArena::texcoords1",
        "MeshArena::indices"};
    s.buffer->setName(names[i]);
    if(!s.buffer->create())
    {
      qWarning() << "GpuResourceRegistry: failed to create mesh arena stream"
                 << names[i] << "— acquireMeshSlab will return null.";
      delete s.buffer;
      s.buffer = nullptr;
      continue;
    }
    s.capacity_bytes = bytes;
    s.usage = usage;
  }

  // Every vertex stream must hold the slots of the vertices.
  uint32_t vertices = 0xFFFFFFFFu;
  for(std::size_t i = 0; i < (std::size_t)MeshStream::Indices; ++i)
    vertices = std::min(vertices, m_meshStreams[i].capacity_bytes / kMeshStride[i]);
  m_vertexSlots.addRange(vertices);
  m_vertexSlots.start = vertices;

  constexpr auto indices = (std::size_t)MeshStream::Indices;
  m_indexSlots.addRange(m_meshStreams[indices].capacity_bytes / kMeshStride[indices]);
  m_indexSlots.start = m_indexSlots.capacity;

  // The copies count their bytes in an int. The buffers can go past what shaders
  // can read, as they are drawn from vertex and index buffers.
  constexpr int64_t copied = std::numeric_limits<int>::max();
  constexpr auto positions = (std::size_t)MeshStream::Positions;
  m_vertexSlots.limit
      = std::max(m_vertexSlots.capacity, uint32_t(copied / kMeshStride[positions]));
  m_indexSlots.limit
      = std::max(m_indexSlots.capacity, uint32_t(copied / kMeshStride[indices]));

  int64_t readable = std::min(storageBufferSizeLimit(rhi), copied);
  if(const auto cap = qEnvironmentVariable("SCORE_GFX_MAX_STORAGE_BUFFER_SIZE").toLongLong();
     cap > 0)
    readable = std::min<int64_t>(readable, cap);
  m_meshStorageLimit = uint32_t(readable) & ~15u;
  ++m_meshStreamGeneration;
}

void GpuResourceRegistry::seedDefaults(QRhiResourceUpdateBatch& batch)
{
  if(m_defaults_seeded)
    return;

  // Material arena slot 0 — the default material returned by
  // arenaSlotForMaterial(nullptr). MaterialGPU's in-class initializers
  // are exactly the right defaults (white baseColor, metallic=0,
  // roughness=0.5, occlusion=1, no emissive, all texture refs null), so
  // a default-constructed instance is the byte payload we want.
  uploadDefaultMaterial(batch);

  m_defaults_seeded = true;
}

void GpuResourceRegistry::uploadDefaultMaterial(QRhiResourceUpdateBatch& batch)
{
  auto& mat = m_arenas[(std::size_t)Arena::Material];
  if(mat.buffer && mat.slot_stride >= sizeof(MaterialGPU))
  {
    MaterialGPU defaultMat{};
    batch.uploadStaticBuffer(
        mat.buffer, /*offset=*/0,
        (quint32)sizeof(MaterialGPU), &defaultMat);
  }
}

void GpuResourceRegistry::destroy(RenderList& renderer)
{
  rtDestroyBlasCache();
  // Route every arena buffer release through RenderList::releaseBuffer
  // so the RenderList's bookkeeping sees the release and the buffer is
  // destroyed through the same code path as every other QRhiBuffer in
  // the pipeline.
  for(auto& a : m_arenas)
  {
    if(a.buffer)
    {
      renderer.releaseBuffer(a.buffer);
      a.buffer = nullptr;
    }
    a.slot_stride = 0;
    a.slot_count = 0;
    // Bump and keep the table: it is the retirement record, and init() seeds
    // from it so generations never go backwards. Clearing it here would let
    // init() re-seed every slot to 1, so a gpu_slot_ref stamped before the
    // teardown would compare EQUAL to a freshly-allocated slot at the same
    // index and isLive() would call it live -- the classic ABA.
    for(auto& g : a.slot_generations)
      ++g;
    a.free_slots.clear();
  }
  m_defaults_seeded = false;
  {
    auto& ch = m_texturePool;
    for(auto& b : ch.buckets)
    {
      if(b.array)
      {
        b.array->deleteLater();
        b.array = nullptr;
      }
      if(b.sampler)
      {
        b.sampler->deleteLater();
        b.sampler = nullptr;
      }
      b.layers = 0;
      b.layerMap.clear();
      b.layerSources.clear();
      b.layerCoverage.clear();
      b.mipsDirty = false;
    }
    ch.buckets.clear();
    ch.claims.clear();
    ch.dynamicClaims.clear();
    ++ch.generation;
    ch.dynamicSlotMap.clear();
    ch.dynamicTextures.clear();
    ch.dynamicTextureIds.clear();
    ch.dynamicSlotLastUse.clear();
    ch.dynamicSlotCounter = 0;
  }
  // Mesh arena teardown. Route through releaseBuffer (same invariant
  // as the component arenas) so downstream MeshBuffers that still
  // reference one of our slab offsets don't hit use-after-free.
  for(const auto& g : m_meshStreamGrowths)
    renderer.releaseBuffer(g.from);
  for(const auto& r : m_replacedMeshBuffers)
    renderer.releaseBuffer(r.buffer);
  for(auto& s : m_meshStreams)
  {
    if(s.buffer)
    {
      renderer.releaseBuffer(s.buffer);
      s.buffer = nullptr;
    }
    s.capacity_bytes = 0;
  }
  clearMeshStreams();
  m_meshSlabs.clear();
  m_meshSlabClaims.clear();
  m_pendingReleases.clear();
  m_rhi = nullptr;
}

void GpuResourceRegistry::destroyOwned()
{
  // OutputNode-side teardown. The registry persists across RenderList rebuilds,
  // so destroy(RenderList&)'s RL-routed releaseBuffer path is bypassed on a
  // normal rebuild. When the OutputNode's QRhi is about to go away there is no
  // live RenderList to plumb through, so tear the QRhi resources down directly.
  // Callers MUST invoke this BEFORE RenderState::destroy().
  //
  // `delete` on a QRhiBuffer / QRhiTexture / QRhiSampler destroys the GPU
  // resource and frees the wrapper, mirroring RenderList::release's direct
  // deletes -- same contract, QRhi still alive.
  rtDestroyBlasCache();
  for(auto& a : m_arenas)
  {
    delete a.buffer;
    a.buffer = nullptr;
    a.slot_stride = 0;
    a.slot_count = 0;
    // Bump and keep the table: it is the retirement record, and init() seeds
    // from it so generations never go backwards. Clearing it here would let
    // init() re-seed every slot to 1, so a gpu_slot_ref stamped before the
    // teardown would compare EQUAL to a freshly-allocated slot at the same
    // index and isLive() would call it live -- the classic ABA.
    for(auto& g : a.slot_generations)
      ++g;
    a.free_slots.clear();
  }
  m_defaults_seeded = false;
  {
    auto& ch = m_texturePool;
    for(auto& b : ch.buckets)
    {
      delete b.array;
      b.array = nullptr;
      delete b.sampler;
      b.sampler = nullptr;
      b.layers = 0;
      b.layerMap.clear();
      b.layerSources.clear();
      b.layerCoverage.clear();
      b.mipsDirty = false;
    }
    ch.buckets.clear();
    ch.claims.clear();
    ch.dynamicClaims.clear();
    ++ch.generation;
    ch.dynamicSlotMap.clear();
    ch.dynamicTextures.clear();
    ch.dynamicTextureIds.clear();
    ch.dynamicSlotLastUse.clear();
    ch.dynamicSlotCounter = 0;
  }
  for(const auto& g : m_meshStreamGrowths)
    delete g.from;
  for(const auto& r : m_replacedMeshBuffers)
    delete r.buffer;
  for(auto& s : m_meshStreams)
  {
    delete s.buffer;
    s.buffer = nullptr;
    s.capacity_bytes = 0;
  }
  clearMeshStreams();
  m_meshSlabs.clear();
  m_meshSlabClaims.clear();
  m_pendingReleases.clear();
  m_rhi = nullptr;
}

void GpuResourceRegistry::destroy()
{
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  // Reached with a cache only when the QRhi went away without destroyOwned():
  // the device its structures belong to cannot be used any more.
  delete m_rtBlas;
  m_rtBlas = nullptr;
#endif
  // Destructor fallback — nulls the buffer pointers without touching
  // the QRhi. Safe when destroy(RenderList&) already ran; leaks the
  // QRhiBuffer wrapper if QRhi has been torn down without a prior
  // RenderList-routed release (deleteLater on a dangling buffer would
  // crash, and leaking the wrapper is the lesser evil).
  for(auto& a : m_arenas)
  {
    a.buffer = nullptr;
    a.slot_stride = 0;
    a.slot_count = 0;
    // Bump and keep the table: it is the retirement record, and init() seeds
    // from it so generations never go backwards. Clearing it here would let
    // init() re-seed every slot to 1, so a gpu_slot_ref stamped before the
    // teardown would compare EQUAL to a freshly-allocated slot at the same
    // index and isLive() would call it live -- the classic ABA.
    for(auto& g : a.slot_generations)
      ++g;
    a.free_slots.clear();
  }
  m_defaults_seeded = false;
  {
    auto& ch = m_texturePool;
    // Do NOT deleteLater on textures here — if QRhi has already been
    // torn down their storage is gone. Leak the wrapper, same rule
    // as arena buffers above.
    for(auto& b : ch.buckets)
    {
      b.array = nullptr;
      b.sampler = nullptr;
      b.layers = 0;
      b.layerMap.clear();
      b.layerSources.clear();
      b.layerCoverage.clear();
      b.mipsDirty = false;
    }
    ch.buckets.clear();
    ch.claims.clear();
    ch.dynamicClaims.clear();
    ++ch.generation;
    ch.dynamicSlotMap.clear();
    ch.dynamicTextures.clear();
    ch.dynamicTextureIds.clear();
    ch.dynamicSlotLastUse.clear();
    ch.dynamicSlotCounter = 0;
  }
  // Mesh arena: null the buffers (leaking the wrappers, same rule);
  // tear down allocators since those are pure CPU-side.
  for(auto& s : m_meshStreams)
  {
    s.buffer = nullptr;
    s.capacity_bytes = 0;
  }
  clearMeshStreams();
  m_meshSlabs.clear();
  m_meshSlabClaims.clear();
  m_pendingReleases.clear();
  m_rhi = nullptr;
}

const char* GpuResourceRegistry::textureChannelArrayName(TextureChannel ch) noexcept
{
  switch(ch)
  {
    case TextureChannel::BaseColor:  return "baseColorArray";
    case TextureChannel::MetalRough: return "metalRoughArray";
    case TextureChannel::Normal:     return "normalArray";
    case TextureChannel::Emissive:   return "emissiveArray";
    case TextureChannel::Occlusion:  return "occlusionArray";
    default:                         return "";
  }
}

const char* GpuResourceRegistry::textureChannelDynBaseName(TextureChannel ch) noexcept
{
  switch(ch)
  {
    case TextureChannel::BaseColor:  return "baseColorDyn";
    case TextureChannel::MetalRough: return "metalRoughDyn";
    case TextureChannel::Normal:     return "normalDyn";
    case TextureChannel::Emissive:   return "emissiveDyn";
    case TextureChannel::Occlusion:  return "occlusionDyn";
    default:                         return "";
  }
}

QRhiTexture::Flags GpuResourceRegistry::textureChannelFlags(TextureChannel ch) noexcept
{
  switch(ch)
  {
    case TextureChannel::BaseColor:
    case TextureChannel::Emissive:
      return QRhiTexture::sRGB;
    // Occlusion is a single-channel data texture (R = occlusion). Linear,
    // not sRGB. RGBA8 for now (we use only the R channel) — a future
    // optimisation could route to R8 to save VRAM.
    default:
      return {};
  }
}


int GpuResourceRegistry::resolveDynamicSlot(
    TextureChannel, void* native_handle) noexcept
{
  if(!native_handle)
    return -1;
  auto* tex = static_cast<QRhiTexture*>(native_handle);
  // Key by QRhi's monotonic globalResourceId rather than the raw
  // pointer. The pointer can be recycled by the heap allocator after
  // the previous QRhiTexture is destroyed (qrhivulkan.cpp:5909-5912
  // documents this exact hazard for QRhi's own SRB tracking, which
  // pairs the pointer with `m_id`). Using the id makes a stale entry
  // mismatch instead of aliasing onto a fresh resource.
  const quint64 key = tex->globalResourceId();
  auto& ch = m_texturePool;
  const uint64_t now = ++ch.dynamicSlotCounter;

  // Hit: refresh access stamp and return existing slot.
  auto it = ch.dynamicSlotMap.find(key);
  if(it != ch.dynamicSlotMap.end())
  {
    const int slot = it->second;
    if(slot >= 0 && slot < (int)ch.dynamicSlotLastUse.size())
      ch.dynamicSlotLastUse[slot] = now;
    return slot;
  }

  // Miss: first reuse a slot sweepStaleDynamicTextureSlots() has nulled,
  // otherwise a producer that keeps swapping its texture
  // id would grow the vector to the cap and force needless LRU eviction even
  // though dead slots are sitting free. Reusing the index keeps the slot
  // count bounded to the live set.
  for(int s = 0; s < (int)ch.dynamicTextures.size(); ++s)
  {
    if(ch.dynamicTextures[s] == nullptr)
    {
      ch.dynamicSlotMap[key] = s;
      ch.dynamicTextures[s] = tex;
      ch.dynamicSlotLastUse[s] = now;
      ch.dynamicTextureIds[s] = key;
      return s;
    }
  }

  // Miss with room: append a new slot.
  if((int)ch.dynamicTextures.size() < kMaxDynamicSlots)
  {
    const int slot = (int)ch.dynamicTextures.size();
    ch.dynamicSlotMap[key] = slot;
    ch.dynamicTextures.push_back(tex);
    ch.dynamicSlotLastUse.push_back(now);
    ch.dynamicTextureIds.push_back(key);
    return slot;
  }

  // Miss with full map: LRU-evict the slot with the oldest access stamp.
  // Without this branch a long session that swaps capture sources or resizes
  // a video texture more than kMaxDynamicSlots times would pin the map at its
  // initial entries: every subsequent texture returns -1 and dynamic-textured
  // materials blank out silently.
  // A slot a renderer still names goes last.
  const auto age = [&](int i) {
    return std::pair{ch.dynamicClaimed(ch.dynamicTextureIds[i]), ch.dynamicSlotLastUse[i]};
  };
  int victim = 0;
  for(int i = 1; i < (int)ch.dynamicSlotLastUse.size(); ++i)
    if(age(i) < age(victim))
      victim = i;
  // Drop the old key→slot mapping (linear scan since flat_map keys are
  // ids, not slot indices). N is bounded by kMaxDynamicSlots so this is
  // a few comparisons.
  for(auto it2 = ch.dynamicSlotMap.begin(); it2 != ch.dynamicSlotMap.end(); ++it2)
  {
    if(it2->second == victim)
    {
      ch.dynamicSlotMap.erase(it2);
      break;
    }
  }
  ch.dynamicSlotMap[key] = victim;
  ch.dynamicTextures[victim] = tex;
  ch.dynamicSlotLastUse[victim] = now;
  ch.dynamicTextureIds[victim] = key;
  return victim;
}

static void clearDynamicSlot(
    GpuResourceRegistry::TextureChannelState& ch, int s) noexcept
{
  ch.dynamicTextures[s] = nullptr;
  ch.dynamicTextureIds[s] = 0;
  ch.dynamicSlotLastUse[s] = 0;
  for(auto it = ch.dynamicSlotMap.begin(); it != ch.dynamicSlotMap.end(); ++it)
  {
    if(it->second == s)
    {
      ch.dynamicSlotMap.erase(it);
      break;
    }
  }
}

void GpuResourceRegistry::claimDynamicTextures(const void* claimant, uint64_t slots)
{
  auto& ch = m_texturePool;
  std::vector<quint64> ids;
  for(int s = 0; s < std::min(64, (int)ch.dynamicTextureIds.size()); ++s)
    if((slots & (1ull << s)) && ch.dynamicTextures[s])
      ids.push_back(ch.dynamicTextureIds[s]);
  if(ids.empty())
    ch.dynamicClaims.erase(claimant);
  else
    ch.dynamicClaims[claimant] = std::move(ids);
}

void GpuResourceRegistry::forgetDynamicTexture(const QRhiTexture* tex) noexcept
{
  if(!tex)
    return;
  auto& ch = m_texturePool;
  for(int s = 0; s < (int)ch.dynamicTextures.size(); ++s)
    if(ch.dynamicTextures[s] == tex)
      clearDynamicSlot(ch, s);
}

void GpuResourceRegistry::sweepStaleDynamicTextureSlots() noexcept
{
  // A dynamic slot caches a non-owning raw QRhiTexture* belonging to an upstream
  // producer. When that producer changes resolution or format it destroys the
  // texture and creates one with a fresh globalResourceId, so resolveDynamicSlot
  // returns a different slot and the old one is left holding a freed pointer.
  // There is no teardown callback, so staleness is detected structurally:
  // resolveDynamicSlot stamps every slot it resolves with a fresh
  // dynamicSlotCounter, and a slot stamped at or before the previous sweep's
  // checkpoint was not resolved by any live material since. A renderer whose
  // scene does not change resolves nothing: what it names, it claims.
  //
  // Ordering contract (see header): this runs once per frame after the resolve
  // pass and before the bind pass, so a live slot is always re-stamped first.
  {
    auto& ch = m_texturePool;
    const uint64_t checkpoint = ch.dynamicSweepCheckpoint;
    for(int s = 0; s < (int)ch.dynamicTextures.size(); ++s)
    {
      if(ch.dynamicTextures[s] == nullptr)
        continue;
      if(ch.dynamicSlotLastUse[s] <= checkpoint
         && !ch.dynamicClaimed(ch.dynamicTextureIds[s]))
      {
        // Orphaned: drop the raw pointer and its id→slot mapping. The slot
        // index stays valid (nulled) so resolveDynamicSlot can reuse it and
        // material SSBO refs computed elsewhere stay index-stable this frame.
        clearDynamicSlot(ch, s);
      }
    }
    // Capture the current counter so the next sweep clears whatever isn't
    // re-resolved before it.
    ch.dynamicSweepCheckpoint = ch.dynamicSlotCounter;
  }
}


GpuResourceRegistry::Slot GpuResourceRegistry::allocate(Arena arena, uint32_t size)
{
  Slot slot;
  slot.arena = arena;
  slot.size = size;

  auto& a = m_arenas[(std::size_t)arena];
  if(!a.buffer || a.slot_stride == 0)
  {
    qWarning() << "GpuResourceRegistry::allocate: arena"
               << (int)arena << "is not initialised";
    return slot;
  }
  if(size > a.slot_stride)
  {
    qWarning() << "GpuResourceRegistry::allocate: requested size"
               << size << "exceeds arena"
               << kArenaConfigs[(std::size_t)arena].name << "stride"
               << a.slot_stride;
    return slot;
  }
  if(a.free_slots.empty())
  {
    qWarning() << "GpuResourceRegistry::allocate: arena"
               << kArenaConfigs[(std::size_t)arena].name
               << "is full — all" << a.slot_count << "slots in use";
    return slot;
  }
  slot.slot_index = a.free_slots.back();
  a.free_slots.pop_back();
  // Bump and stamp the generation. Any gpu_slot_ref still holding the
  // previous generation for this slot index will fail isLive().
  slot.generation = ++a.slot_generations[slot.slot_index];
  return slot;
}

void GpuResourceRegistry::free(Slot& slot)
{
  if(!slot.valid())
    return;
  auto& a = m_arenas[(std::size_t)slot.arena];
  if(slot.slot_index < a.slot_generations.size())
  {
    // Bump the generation first so any dangling ref from this Slot
    // fails isLive() regardless of whether the slot gets re-allocated.
    ++a.slot_generations[slot.slot_index];
    a.free_slots.push_back(slot.slot_index);
  }
  slot.slot_index = Slot::kInvalidIndex;
  slot.generation = 0;
}

QRhiBuffer* GpuResourceRegistry::buffer(Arena arena) const noexcept
{
  return m_arenas[(std::size_t)arena].buffer;
}

uint32_t GpuResourceRegistry::slotOffset(const Slot& slot) const noexcept
{
  if(!slot.valid())
    return 0u;
  return slot.slot_index * m_arenas[(std::size_t)slot.arena].slot_stride;
}

uint32_t GpuResourceRegistry::arenaSlotStride(Arena arena) const noexcept
{
  return m_arenas[(std::size_t)arena].slot_stride;
}

uint32_t GpuResourceRegistry::arenaSlotCount(Arena arena) const noexcept
{
  return m_arenas[(std::size_t)arena].slot_count;
}

void GpuResourceRegistry::updateSlot(
    QRhiResourceUpdateBatch& res, const Slot& slot, const void* data,
    uint32_t size) noexcept
{
  if(!slot.valid() || !data || size == 0)
    return;
  auto& a = m_arenas[(std::size_t)slot.arena];
  if(!a.buffer)
    return;

  const uint32_t offset = slotOffset(slot);
  SCORE_ASSERT(offset + size <= a.slot_stride * a.slot_count);

  // A hash of the bytes and their count, eight bytes at a time (this runs for
  // every producer slot in every frame).
  uint64_t h = 0xcbf29ce484222325ull ^ size;
  const auto* p = static_cast<const unsigned char*>(data);
  uint32_t i = 0;
  for(; i + 8 <= size; i += 8)
  {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    h = (h ^ w) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
  }
  for(; i < size; i++)
    h = (h ^ p[i]) * 0x100000001b3ull;

  if(a.slot_content.size() < a.slot_count)
    a.slot_content.resize(a.slot_count, 0);
  if(a.slot_uploaded.size() < a.slot_count)
    a.slot_uploaded.resize(a.slot_count, 0);
  auto& content = a.slot_content[slot.slot_index];
  auto& uploaded = a.slot_uploaded[slot.slot_index];
  if(content == h && uploaded == a.upload_epoch)
    return;
  if(content != h && m_contentTracking)
    m_contentSerial++;
  content = h;
  uploaded = a.upload_epoch;
  m_slotUploads++;

  if(a.type == QRhiBuffer::Dynamic)
    res.updateDynamicBuffer(a.buffer, offset, size, data);
  else
    res.uploadStaticBuffer(a.buffer, offset, size, data);
}

void GpuResourceRegistry::forgetSlotUploads() noexcept
{
  for(auto& a : m_arenas)
    a.upload_epoch++;
}

void GpuResourceRegistry::forgetSlotUploads(const QRhiBuffer* buf) noexcept
{
  if(!buf)
    return;
  for(auto& a : m_arenas)
    if(a.buffer == buf)
      a.upload_epoch++;
}

void GpuResourceRegistry::forgetSlotUpload(const ossia::gpu_slot_ref& ref) noexcept
{
  if(!isLive(ref))
    return;
  auto& a = m_arenas[ref.arena];
  if(ref.internal_index < a.slot_uploaded.size())
    a.slot_uploaded[ref.internal_index] = 0;
}

// ─── Mesh arena manager ──────────────────────────────────────────

GpuResourceRegistry::MeshSlab* GpuResourceRegistry::acquireMeshSlab(
    uint64_t stable_id, uint32_t vertex_count, uint32_t index_count,
    uint32_t current_frame, const MeshDemand& demand) noexcept
{
  if(stable_id == 0)
    return nullptr;  // caller without stable_id — skip slab caching
  followFrameCounter(current_frame);

  // Fast path: existing slab, same counts.
  auto it = m_meshSlabs.find(stable_id);
  if(it != m_meshSlabs.end())
  {
    auto& slab = it->second;
    if(slab.vertex_count == vertex_count && slab.index_count == index_count)
    {
      slab.freshly_allocated = false;
      return &slab;
    }
    // Count mismatch -- the same mesh primitive re-emitting with different counts.
    // Defer the free to the grace queue so an in-flight draw referencing the old
    // offset cannot read freed-and-reused bytes.
    //
    // released_frame = current_frame so the next sweep waits `grace` frames from
    // this enqueue, matching QRhi's deferred-release contract, which keys on the
    // submission frame slot.
    //
    // The *Used trackers are decremented eagerly here so the allocation below sees
    // an accurate live-slab footprint while the old slot sits pending. The actual
    // OffsetAllocator::free runs in sweepMeshSlabs phase 2 and does not decrement
    // again: one decrement per slab, at logical-release time.
    m_vertexSlots.released(slab.vertex_slot);
    m_indexSlots.released(slab.index_slot);
    PendingRelease pr;
    pr.stable_id = stable_id;
    pr.released_frame = current_frame;
    pr.vertex_slot = slab.vertex_slot;
    pr.index_slot = slab.index_slot;
    m_pendingReleases.push_back(pr);
    m_meshSlabs.erase(it);
    rtEvictBlas(stable_id);
  }

  // Drain pending releases that have served their grace BEFORE the fresh
  // allocate. Otherwise an immediate count-mismatch plus a grace-elapsed queued
  // release would force the allocator to find space for new + old bytes, which
  // reads as a spurious "pool exhausted" under live edit on a near-capacity
  // scene. Same grace=2 invariant sweepMeshSlabs uses.
  drainExpiredPendingReleases(current_frame, /*grace=*/2u);

  if(m_vertexSlots.ranges.empty() || m_indexSlots.ranges.empty())
    return nullptr;

  // Fresh allocation. ONE vertex slot (in vertex units) shared by every
  // vertex stream, ONE index slot.
  MeshSlab slab;
  slab.stable_id = stable_id;
  slab.vertex_count = vertex_count;
  slab.index_count = index_count;
  slab.freshly_allocated = true;
  slab.serial = ++m_lastSlabSerial;

  if(vertex_count > 0)
  {
    slab.vertex_slot = allocateMeshSlots(m_vertexSlots, vertex_count, demand);
    if(slab.vertex_slot.offset == OffsetAllocator::Allocation::NO_SPACE)
      return nullptr;
    m_vertexSlots.used += vertex_count;
  }

  if(index_count > 0)
  {
    slab.index_slot = allocateMeshSlots(m_indexSlots, index_count, demand);
    if(slab.index_slot.offset == OffsetAllocator::Allocation::NO_SPACE)
    {
      // Roll back the vertex allocation we just made.
      m_vertexSlots.released(slab.vertex_slot);
      m_vertexSlots.free(slab.vertex_slot);
      return nullptr;
    }
    m_indexSlots.used += index_count;
  }

  const auto [inserted_it, ok] = m_meshSlabs.emplace(stable_id, slab);
  return ok ? &inserted_it->second : nullptr;
}

OffsetAllocator::Allocation GpuResourceRegistry::allocateMeshSlots(
    SlotPool& pool, uint32_t count, const MeshDemand& demand) noexcept
{
  auto slot = pool.allocate(count);
  if(slot.offset == OffsetAllocator::Allocation::NO_SPACE
     && growMeshStreams(pool, count, demand))
    slot = pool.allocate(count);
  return slot;
}

bool GpuResourceRegistry::growMeshStreams(
    SlotPool& pool, uint32_t count, const MeshDemand& demand) noexcept
{
  const bool indices = &pool == &m_indexSlots;
  const char* what = indices ? "indices" : "vertices";
  const auto refuse = [&](const char* why) {
    if(m_meshRefusal.isEmpty())
      QDebug{&m_meshRefusal} << "GpuResourceRegistry: no room for the" << count << what
                             << "of a mesh, which is not drawn, nor are the next ones"
                                " that do not fit:"
                             << why << "(" << pool.used << what << "in use of"
                             << pool.capacity << ")";
    return false;
  };

  const uint64_t capacity = pool.capacity;
  const uint64_t least = capacity + withMeshRoom(count, count);
  if(!m_rhi || least > pool.limit)
    return refuse("a stream has 2 GB at most");
  if(least >= pool.failed)
    return refuse("larger buffers could not be allocated");

  uint64_t slots = std::max(least, capacity + capacity / 4u);
  if(demand)
  {
    const MeshRoom room = demand();
    slots = std::max(
        slots, capacity
                   + (indices ? withMeshRoom(room.indices, room.largestIndices)
                              : withMeshRoom(room.vertices, room.largestVertices)));
  }
  slots = std::min({slots, uint64_t(pool.limit), uint64_t(pool.failed - 1u)});

  // Less than hoped for when that is too much, down to what this mesh takes.
  MeshStreamBuffers larger{};
  while(!createMeshStreams(pool, uint32_t(slots), larger))
  {
    pool.failed = uint32_t(slots);
    if(slots == least)
      return refuse("larger buffers could not be allocated");
    slots = std::max(least, capacity + (slots - capacity) / 2u);
  }

  replaceMeshStreams(pool, uint32_t(slots), larger, nullptr);
  pool.addRange(uint32_t(slots - capacity));

  const auto first = indices ? MeshStream::Indices : MeshStream::Positions;
  const uint32_t read = meshStreamStorageBytes(first) / kMeshStride[(std::size_t)first];
  if(!pool.warnedStorage && read < slots)
  {
    pool.warnedStorage = true;
    qWarning() << "GpuResourceRegistry: the shaders that read the meshes from a storage"
                  " buffer (compute, ray tracing) see the first"
               << read << "of" << slots << what << "on this device. They are all drawn.";
  }
  return true;
}

bool GpuResourceRegistry::createMeshBuffer(QRhi& rhi, QRhiBuffer& buffer)
{
#if QT_CONFIG(opengl)
  if(rhi.backend() == QRhi::OpenGLES2 && rhi.makeThreadLocalNativeContextCurrent())
  {
    auto* f = QOpenGLContext::currentContext()->functions();
    // Bounded: a lost context has errors for ever.
    for(int i = 0; i < 16 && f->glGetError() != GL_NO_ERROR; i++)
    {
    }
    return buffer.create() && f->glGetError() == GL_NO_ERROR;
  }
#endif
  return buffer.create();
}

bool GpuResourceRegistry::createMeshStreams(
    const SlotPool& pool, uint32_t slots, MeshStreamBuffers& out)
{
  const bool indices = &pool == &m_indexSlots;
  const auto first = std::size_t(indices ? MeshStream::Indices : MeshStream::Positions);
  const auto last = std::size_t(indices ? MeshStream::Count_ : MeshStream::Indices);

  if(m_meshMemoryLimit > 0)
  {
    uint64_t bytes = 0;
    for(std::size_t s = first; s < last; ++s)
      bytes += uint64_t(slots) * kMeshStride[s];
    for(const auto& s : m_meshStreams)
      bytes += s.capacity_bytes;
    for(const auto& g : m_meshStreamGrowths)
      bytes += g.from->size();
    for(const auto& r : m_replacedMeshBuffers)
      bytes += r.buffer->size();
    if(bytes > m_meshMemoryLimit)
      return false;
  }

  out = {};
  for(std::size_t s = first; s < last; ++s)
  {
    const auto& stream = m_meshStreams[s];
    out[s] = m_rhi->newBuffer(
        QRhiBuffer::Static, stream.usage, quint32(slots * kMeshStride[s]));
    out[s]->setName(stream.buffer->name());
    if(!createMeshBuffer(*m_rhi, *out[s]))
    {
      for(auto*& buffer : out)
      {
        delete buffer;
        buffer = nullptr;
      }
      return false;
    }
  }
  return true;
}

void GpuResourceRegistry::replaceMeshStreams(
    const SlotPool& pool, uint32_t slots, const MeshStreamBuffers& buffers,
    std::shared_ptr<const std::vector<MovedSlots>> moved)
{
  const bool indices = &pool == &m_indexSlots;
  const auto first = std::size_t(indices ? MeshStream::Indices : MeshStream::Positions);
  const auto last = std::size_t(indices ? MeshStream::Count_ : MeshStream::Indices);
  for(std::size_t s = first; s < last; ++s)
  {
    auto& stream = m_meshStreams[s];
    m_meshStreamGrowths.push_back(
        {.stream = MeshStream(s),
         .from = stream.buffer,
         .to = buffers[s],
         .bytes = stream.capacity_bytes,
         .moved = moved});
    stream.buffer = buffers[s];
    stream.capacity_bytes = slots * kMeshStride[s];
  }
  ++m_meshStreamGeneration;
}

void GpuResourceRegistry::reclaimMeshMemory(uint32_t current_frame)
{
  followFrameCounter(current_frame);
  for(auto* pool : {&m_vertexSlots, &m_indexSlots})
  {
    if(pool->reclaimFrame < 0 || current_frame < pool->reclaimFrame)
      continue;
    constexpr uint32_t grace = 2;
    releaseUnseenMeshSlabs(current_frame, grace);
    drainExpiredPendingReleases(current_frame, grace);
    pool->reclaimFrame
        = m_pendingReleases.empty() ? -1 : int64_t(current_frame) + kMeshIdleFrames;
    compactMeshStreams(*pool);
  }
}

void GpuResourceRegistry::compactMeshStreams(SlotPool& pool)
{
  if(pool.capacity <= pool.start || m_meshSlabs.size() + 1 >= kMaxMeshAllocations)
    return;
  const auto slot
      = &pool == &m_indexSlots ? &MeshSlab::index_slot : &MeshSlab::vertex_slot;
  const auto pending = &pool == &m_indexSlots ? &PendingRelease::index_slot
                                              : &PendingRelease::vertex_slot;

  std::vector<std::pair<MeshSlab*, uint32_t>> slabs;
  slabs.reserve(m_meshSlabs.size());
  uint64_t total = 0;
  uint32_t largest = 0;
  for(auto& [id, slab] : m_meshSlabs)
    if(const auto* range = pool.rangeOf(slab.*slot))
    {
      const uint32_t count = range->allocator->allocationSize(slab.*slot);
      slabs.emplace_back(&slab, count);
      total += count;
      largest = std::max(largest, count);
    }
  // As much is asked for again by meshes that change all the time.
  for(const auto& release : m_pendingReleases)
    if(const auto* range = pool.rangeOf(release.*pending))
      total += range->allocator->allocationSize(release.*pending);

  const uint64_t slots = std::max<uint64_t>(pool.start, withMeshRoom(total, largest));
  if(pool.capacity < slots + slots / 2u)
    return;

  std::sort(slabs.begin(), slabs.end(), [slot](const auto& a, const auto& b) {
    return (a.first->*slot).offset < (b.first->*slot).offset;
  });
  SlotPool smaller;
  smaller.addRange(uint32_t(slots));
  std::vector<OffsetAllocator::Allocation> places;
  places.reserve(slabs.size());
  auto moved = std::make_shared<std::vector<MovedSlots>>();
  for(const auto& [slab, count] : slabs)
  {
    const auto place = smaller.allocate(count);
    if(place.offset == OffsetAllocator::Allocation::NO_SPACE)
      return;
    places.push_back(place);
    const uint32_t from = (slab->*slot).offset;
    if(!moved->empty() && moved->back().from + moved->back().count == from
       && moved->back().to + moved->back().count == place.offset)
      moved->back().count += count;
    else
      moved->push_back({from, place.offset, count});
  }
  std::sort(moved->begin(), moved->end(), [](const auto& a, const auto& b) {
    return a.to < b.to;
  });

  MeshStreamBuffers buffers{};
  if(!createMeshStreams(pool, uint32_t(slots), buffers))
    return;
  replaceMeshStreams(pool, uint32_t(slots), buffers, std::move(moved));
  for(std::size_t i = 0; i < slabs.size(); i++)
    slabs[i].first->*slot = places[i];
  // The draws in flight read them in the buffers that were replaced.
  for(auto& release : m_pendingReleases)
    release.*pending = {};
  pool.ranges = std::move(smaller.ranges);
  pool.capacity = smaller.capacity;
  pool.failed = 0xFFFFFFFFu;
}

void GpuResourceRegistry::recordMeshStreamGrowth(
    RenderList& renderer, QRhiCommandBuffer& cb)
{
  // releaseBuffer() takes a buffer away from the meshes that borrow it. The
  // preprocessors that ran before the one that needed a larger buffer have
  // published this one for the present frame, and publish the next one in the
  // frame after: it is given up once that is over.
  ossia::remove_erase_if(m_replacedMeshBuffers, [&](const ReplacedMeshBuffer& r) {
    // Below: another render list, which counts from 0.
    const bool unused = renderer.frame >= r.frame + 2 || renderer.frame < r.frame;
    if(unused)
      renderer.releaseBuffer(r.buffer);
    return unused;
  });

  if(m_meshStreamGrowths.empty())
    return;
  cb.beginExternal();
  // Oldest first, each with its barriers: a buffer is read once it has
  // received the one before it.
  std::vector<BufferCopyRegion> regions;
  for(const auto& g : m_meshStreamGrowths)
  {
    if(!g.moved)
    {
      copyBuffer(*renderer.state.rhi, cb, g.from, g.to, int(g.bytes));
      continue;
    }
    const int stride = int(kMeshStride[(std::size_t)g.stream]);
    regions.clear();
    for(const auto& m : *g.moved)
      regions.push_back(
          {int(m.from) * stride, int(m.to) * stride, int(m.count) * stride});
    if(!regions.empty())
      copyBufferRegions(
          *renderer.state.rhi, cb, g.from, g.to, regions.data(), int(regions.size()));
  }
  cb.endExternal();
  for(const auto& g : m_meshStreamGrowths)
  {
    RenderList::noteNativeBufferWrite(g.to);
    m_replacedMeshBuffers.push_back({.buffer = g.from, .frame = renderer.frame});
  }
  m_meshStreamGrowths.clear();
}

void GpuResourceRegistry::clearMeshStreams() noexcept
{
  m_vertexSlots = {};
  m_indexSlots = {};
  m_meshStreamGrowths.clear();
  m_replacedMeshBuffers.clear();
  m_meshRefusal.clear();
  m_refusedClaimants.clear();
}

void GpuResourceRegistry::SlotPool::addRange(uint32_t slots)
{
  if(slots == 0)
    return;
  ranges.push_back(
      {.allocator
       = std::make_unique<OffsetAllocator::Allocator>(slots, kMaxMeshAllocations),
       .first = capacity});
  capacity += slots;
}

OffsetAllocator::Allocation
GpuResourceRegistry::SlotPool::allocate(uint32_t count) noexcept
{
  for(auto& range : ranges)
  {
    auto slot = range.allocator->allocate(count);
    if(slot.offset != OffsetAllocator::Allocation::NO_SPACE)
    {
      slot.offset += range.first;
      return slot;
    }
  }
  return {};
}

GpuResourceRegistry::SlotRange* GpuResourceRegistry::SlotPool::rangeOf(
    const OffsetAllocator::Allocation& slot) noexcept
{
  if(slot.metadata == OffsetAllocator::Allocation::NO_SPACE)
    return nullptr;
  for(auto it = ranges.rbegin(); it != ranges.rend(); ++it)
    if(slot.offset >= it->first)
      return &*it;
  return nullptr;
}

void GpuResourceRegistry::SlotPool::free(const OffsetAllocator::Allocation& slot) noexcept
{
  // The allocator goes by the metadata only.
  if(auto* range = rangeOf(slot))
    range->allocator->free(slot);
}

void GpuResourceRegistry::SlotPool::released(
    const OffsetAllocator::Allocation& slot) noexcept
{
  if(const auto* range = rangeOf(slot))
    used -= std::min(used, range->allocator->allocationSize(slot));
}

uint32_t GpuResourceRegistry::SlotPool::freeSlots() const noexcept
{
  uint32_t free = 0;
  for(const auto& range : ranges)
    free += range.allocator->storageReport().totalFreeSpace;
  return free;
}

void GpuResourceRegistry::markMeshSlabSeen(
    uint64_t stable_id, uint32_t current_frame) noexcept
{
  auto it = m_meshSlabs.find(stable_id);
  if(it != m_meshSlabs.end())
    it->second.last_seen_frame = current_frame;
}

void GpuResourceRegistry::claimMeshSlabs(const void* claimant, MeshSlabClaims claims)
{
  // A slab that was given again for the same id is another one: its claims
  // are those made since.
  const auto slabOf = [this](const std::pair<uint64_t, uint64_t>& c) -> MeshSlab* {
    auto it = m_meshSlabs.find(c.first);
    return it != m_meshSlabs.end() && it->second.serial == c.second ? &it->second
                                                                     : nullptr;
  };
  std::erase_if(claims, [&](const auto& c) {
    auto* slab = slabOf(c);
    if(slab)
      slab->claims++;
    return !slab;
  });
  if(auto it = m_meshSlabClaims.find(claimant); it != m_meshSlabClaims.end())
    for(const auto& c : it->second)
      if(auto* slab = slabOf(c))
        slab->claims--;
  if(claims.empty())
    m_meshSlabClaims.erase(claimant);
  else
    m_meshSlabClaims[claimant] = std::move(claims);

  if(m_meshRefusal.isEmpty())
    m_refusedClaimants.erase(claimant);
  else if(m_refusedClaimants.insert(claimant).second)
    qWarning().noquote() << m_meshRefusal;
  m_meshRefusal.clear();
}

void GpuResourceRegistry::followFrameCounter(uint32_t current_frame) noexcept
{
  if(current_frame < m_lastMeshFrame)
  {
    for(auto& pr : m_pendingReleases)
      pr.released_frame = std::min(pr.released_frame, current_frame);
    for(auto& [id, slab] : m_meshSlabs)
      slab.last_seen_frame = std::min(slab.last_seen_frame, current_frame);
    const int64_t latest = int64_t(current_frame) + kMeshIdleFrames;
    for(auto* pool : {&m_vertexSlots, &m_indexSlots})
    {
      pool->reclaimFrame = std::min(pool->reclaimFrame, latest);
      pool->retryFrame = std::min(pool->retryFrame, latest);
    }
  }
  m_lastMeshFrame = current_frame;
}

void GpuResourceRegistry::drainExpiredPendingReleases(
    uint32_t current_frame, uint32_t grace) noexcept
{
  followFrameCounter(current_frame);

  // Process the grace queue: any release submitted at least `grace`
  // frames ago is safe to actually free from the OffsetAllocator now.
  // The *Used trackers are NOT decremented here — the enqueue site
  // (releaseMeshSlab / sweepMeshSlabs phase-1 / acquireMeshSlab's
  // count-mismatch path) decrements eagerly so callers see "live
  // slabs" as the footprint, not "live + grace-pending".
  bool freed = false;
  for(auto it = m_pendingReleases.begin(); it != m_pendingReleases.end();)
  {
    if(current_frame >= grace
       && it->released_frame + grace <= current_frame)
    {
      m_vertexSlots.free(it->vertex_slot);
      m_indexSlots.free(it->index_slot);
      it = m_pendingReleases.erase(it);
      freed = true;
    }
    else
    {
      ++it;
    }
  }
  if(!freed)
    return;
  for(auto* pool : {&m_vertexSlots, &m_indexSlots})
  {
    if(pool->failed == 0xFFFFFFFFu || current_frame < pool->retryFrame)
      continue;
    pool->failed = 0xFFFFFFFFu;
    pool->retryFrame = int64_t(current_frame) + kMeshIdleFrames;
  }
}

bool GpuResourceRegistry::expectsMeshRoom(uint32_t current_frame) const noexcept
{
  if(!m_pendingReleases.empty())
    return true;
  for(const auto& [id, slab] : m_meshSlabs)
    if(slab.claims == 0 && slab.last_seen_frame < current_frame)
      return true;
  return false;
}

void GpuResourceRegistry::sweepMeshSlabs(
    uint32_t current_frame, uint32_t grace) noexcept
{
  // Piggyback the per-frame dynamic-texture-slot staleness sweep on this
  // per-frame reconciliation call. The consumer (ScenePreprocessor::update →
  // rebuildMDI) invokes sweepMeshSlabs after its resolveDynamicSlot pass and
  // before binding the dynamic slots, which is exactly the ordering
  // sweepStaleDynamicTextureSlots() requires to avoid clearing live slots.
  sweepStaleDynamicTextureSlots();
  followFrameCounter(current_frame);

  // Two phases: move slabs past their grace into m_pendingReleases carrying
  // their vertex and index Allocations, then free the already-pending releases
  // whose grace has elapsed from the OffsetAllocators.
  //
  // The grace period guards against use-after-free: an indirect_draw_cmds entry
  // from last frame may still reference the slab's byte offset through an
  // in-flight draw, so grace >= FramesInFlight + 1.
  releaseUnseenMeshSlabs(current_frame, grace);
  drainExpiredPendingReleases(current_frame, grace);
  // From the last time that most of the room was in use.
  for(auto* pool : {&m_vertexSlots, &m_indexSlots})
    if(pool->capacity > pool->start
       && (pool->reclaimFrame < 0 || pool->used > pool->capacity / 3u * 2u))
      pool->reclaimFrame = int64_t(current_frame) + kMeshIdleFrames;
}

void GpuResourceRegistry::releaseUnseenMeshSlabs(
    uint32_t current_frame, uint32_t grace) noexcept
{
  for(auto it = m_meshSlabs.begin(); it != m_meshSlabs.end();)
  {
    // Underflow-safe comparison: if current_frame is less than grace,
    // nothing is old enough yet.
    if(it->second.claims == 0 && current_frame >= grace
       && it->second.last_seen_frame + grace <= current_frame)
    {
      // Eagerly decrement *Used trackers at logical-release time so
      // the per-frame "live footprint" reflects active slabs only,
      // not grace-pending ones. Phase-2 (drainExpiredPendingReleases)
      // performs the OffsetAllocator::free without re-decrementing.
      m_vertexSlots.released(it->second.vertex_slot);
      m_indexSlots.released(it->second.index_slot);
      PendingRelease pr;
      pr.stable_id = it->first;
      pr.released_frame = current_frame;
      pr.vertex_slot = it->second.vertex_slot;
      pr.index_slot = it->second.index_slot;
      m_pendingReleases.push_back(pr);
      rtEvictBlas(pr.stable_id);
      it = m_meshSlabs.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

void GpuResourceRegistry::releaseMeshSlab(
    uint64_t stable_id, uint32_t current_frame) noexcept
{
  followFrameCounter(current_frame);
  auto it = m_meshSlabs.find(stable_id);
  if(it == m_meshSlabs.end() || it->second.claims > 0)
    return;
  // Route through the pending-releases grace queue rather than freeing the
  // sub-allocation at once: the backing QRhiBuffer is long-lived, but an
  // immediately freed offset could be handed out again this frame while an
  // in-flight draw still references it. sweepMeshSlabs drains the queue once
  // released_frame + grace <= current_frame.
  //
  // The *Used trackers are decremented eagerly here; the phase-2 drain does not
  // re-decrement.
  m_vertexSlots.released(it->second.vertex_slot);
  m_indexSlots.released(it->second.index_slot);
  PendingRelease pr;
  pr.stable_id = stable_id;
  pr.released_frame = current_frame;
  pr.vertex_slot = it->second.vertex_slot;
  pr.index_slot = it->second.index_slot;
  m_pendingReleases.push_back(pr);
  m_meshSlabs.erase(it);
  rtEvictBlas(stable_id);
}

// ─── Ray tracing ─────────────────────────────────────────────────

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
GpuResourceRegistry::RtSceneStats GpuResourceRegistry::rtSceneStats() const noexcept
{
  RtSceneStats out;
  if(!m_rtBlas)
    return out;
  const auto s = m_rtBlas->stats();
  out.exists = true;
  out.generation = m_rtBlasGeneration;
  out.blasBuilds = s.builds;
  out.blasRefits = s.refits;
  out.blasEvictions = s.evictions;
  out.copies = s.copies;
  out.blasCount = s.count;
  out.blasBytes = s.bytes;
  out.stagingBytes = s.stagingBytes;
  out.compactions = s.compactions;
  out.compactedFrom = s.compactedFrom;
  out.compactedTo = s.compactedTo;
  out.deferredBuilds = s.deferredBuilds;
  out.refusedForMemory = s.refusedForMemory;
  out.poolBlocks = s.pool.blocks;
  out.poolReserved = s.pool.reserved;
  out.poolBlocksOpened = s.pool.blocksOpened;
  out.poolBlocksClosed = s.pool.blocksClosed;
  return out;
}

RtBlasCache& GpuResourceRegistry::rtBlasCacheFor(const RtDevice& device)
{
  if(!m_rtBlas)
  {
    m_rtBlas = new RtBlasCache{device};
    m_rtBlasGeneration++;
  }
  return *m_rtBlas;
}

void GpuResourceRegistry::rtBlasCacheAddUser(const RtDevice& device)
{
  rtBlasCacheFor(device).users++;
}

void GpuResourceRegistry::rtBlasCacheRemoveUser(RtRetireQueue* retire)
{
  if(!m_rtBlas)
    return;
  if(m_rtBlas->users > 0)
    m_rtBlas->users--;
  // Nobody follows the content serial any more: the slot writes are not
  // hashed until a preprocessor with a ray tracing consumer asks again.
  if(m_rtBlas->users == 0)
    m_contentTracking = false;
  if(retire && m_rtBlas->users == 0)
    rtDropBlasCache(*retire);
}

void GpuResourceRegistry::rtDropBlasCache(RtRetireQueue& retire)
{
  if(!m_rtBlas)
    return;
  m_rtBlas->retireAll(retire);
  delete m_rtBlas;
  m_rtBlas = nullptr;
}

void GpuResourceRegistry::rtEvictBlas(uint64_t stable_id) noexcept
{
  if(m_rtBlas)
    m_rtBlas->evict(stable_id);
}

void GpuResourceRegistry::rtDestroyBlasCache() noexcept
{
  if(!m_rtBlas)
    return;
  // Nothing submitted may still refer to the structures.
  if(m_rhi && !m_rtBlas->empty())
    m_rhi->finish();
  m_rtBlas->destroyAll();
  delete m_rtBlas;
  m_rtBlas = nullptr;
}
#else
GpuResourceRegistry::RtSceneStats GpuResourceRegistry::rtSceneStats() const noexcept
{
  return {};
}
void GpuResourceRegistry::rtEvictBlas(uint64_t) noexcept { }
void GpuResourceRegistry::rtDestroyBlasCache() noexcept { }
#endif

uint32_t GpuResourceRegistry::meshSlabOffsetBytes(
    const MeshSlab& slab, MeshStream stream) const noexcept
{
  // Single source of truth for per-stream byte offsets:
  //   vertex streams → vertex_slot.offset (in vertex units) × stride
  //   index  stream  → index_slot.offset  (in index  units) × 4
  // Independent allocators per stream would let these diverge, which
  // would silently produce wrong attribute reads under fragmentation.
  if(stream == MeshStream::Indices)
    return slab.index_slot.offset
        * kMeshStride[(std::size_t)MeshStream::Indices];
  return slab.vertex_slot.offset * kMeshStride[(std::size_t)stream];
}

QRhiBuffer* GpuResourceRegistry::meshStreamBuffer(MeshStream s) const noexcept
{
  return m_meshStreams[(std::size_t)s].buffer;
}

uint32_t GpuResourceRegistry::meshStreamCapacityBytes(MeshStream s) const noexcept
{
  return m_meshStreams[(std::size_t)s].capacity_bytes;
}

uint32_t GpuResourceRegistry::meshStreamStorageBytes(MeshStream s) const noexcept
{
  // What the streams start with is bound whole on every device.
  return std::min(
      meshStreamCapacityBytes(s),
      std::max(
          m_meshStorageLimit,
          (s == MeshStream::Indices ? m_indexSlots : m_vertexSlots).start
              * kMeshStride[(std::size_t)s]));
}

void GpuResourceRegistry::uploadMeshStream(
    QRhiResourceUpdateBatch& res, const MeshSlab& slab,
    MeshStream s, const void* data, uint32_t size) noexcept
{
  auto& stream = m_meshStreams[(std::size_t)s];
  if(!stream.buffer || !data || size == 0)
    return;
  const uint32_t offset = meshSlabOffsetBytes(slab, s);
  // Guard against out-of-bounds writes. Slab capacity in bytes:
  //   vertex streams: vertex_count × stride
  //   index  stream:  index_count  × 4
  const uint32_t slot_capacity_bytes
      = (s == MeshStream::Indices)
          ? slab.index_count * kMeshStride[(std::size_t)MeshStream::Indices]
          : slab.vertex_count * kMeshStride[(std::size_t)s];
  if(size > slot_capacity_bytes)
  {
    qWarning() << "GpuResourceRegistry::uploadMeshStream: upload" << size
               << "bytes exceeds slab capacity" << slot_capacity_bytes
               << "(stream" << (int)s << ")";
    return;
  }
  if(offset + size > stream.capacity_bytes)
  {
    qWarning() << "GpuResourceRegistry::uploadMeshStream: upload offset+size"
               << (offset + size) << "exceeds stream capacity"
               << stream.capacity_bytes << "(stream" << (int)s << ")";
    return;
  }
  m_meshUploads++;
  // A buffer that is still to be copied into the present one overwrites what
  // was uploaded there: the upload goes through it, and through the one before.
  const uint32_t stride = kMeshStride[(std::size_t)s];
  QRhiBuffer* buffer = stream.buffer;
  uint32_t at = offset;
  for(auto g = m_meshStreamGrowths.rbegin(); g != m_meshStreamGrowths.rend(); ++g)
  {
    if(g->stream != s)
      continue;
    if(g->moved)
    {
      auto m = std::upper_bound(
          g->moved->begin(), g->moved->end(), at / stride,
          [](uint32_t slot, const MovedSlots& m) { return slot < m.to; });
      if(m == g->moved->begin() || at / stride >= (--m)->to + m->count)
        break;
      at = m->from * stride + (at - m->to * stride);
    }
    else if(at >= g->bytes)
    {
      break;
    }
    buffer = g->from;
  }

  if(m_meshUploadBatchDepth == 0)
  {
    res.uploadStaticBuffer(buffer, at, size, data);
    return;
  }

  auto& pending = m_pendingMeshUploads[(std::size_t)s];
  if(pending.batch != &res || pending.buffer != buffer
     || pending.offset + pending.bytes.size() != at)
  {
    flushMeshUpload(s);
    pending.batch = &res;
    pending.buffer = buffer;
    pending.offset = at;
  }
  const auto* bytes = static_cast<const std::byte*>(data);
  pending.bytes.insert(pending.bytes.end(), bytes, bytes + size);
}

void GpuResourceRegistry::flushMeshUpload(MeshStream s) noexcept
{
  auto& pending = m_pendingMeshUploads[(std::size_t)s];
  if(pending.batch && !pending.bytes.empty())
  {
    // uploadStaticBuffer copies the bytes, so the run can be reused at once.
    pending.batch->uploadStaticBuffer(
        pending.buffer, pending.offset, (quint32)pending.bytes.size(),
        pending.bytes.data());
  }
  pending.batch = nullptr;
  pending.buffer = nullptr;
  pending.bytes.clear();
}

void GpuResourceRegistry::flushMeshUploads() noexcept
{
  for(std::size_t s = 0; s < m_pendingMeshUploads.size(); ++s)
    flushMeshUpload((MeshStream)s);
}

uint32_t GpuResourceRegistry::meshStreamUsedBytes(MeshStream s) const noexcept
{
  const auto& pool = s == MeshStream::Indices ? m_indexSlots : m_vertexSlots;
  return pool.used * kMeshStride[(std::size_t)s];
}

uint32_t GpuResourceRegistry::meshStreamFreeBytes(MeshStream s) const noexcept
{
  const auto& pool = s == MeshStream::Indices ? m_indexSlots : m_vertexSlots;
  return pool.freeSlots() * kMeshStride[(std::size_t)s];
}

} // namespace score::gfx
