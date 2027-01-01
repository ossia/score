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

// Frames before a size of the index stream that failed is tried again.
constexpr uint32_t kIndexRetryFrames = 300u;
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
  for(std::size_t i = 0; i < m_meshStreams.size(); ++i)
  {
    auto& s = m_meshStreams[i];
    const uint32_t bytes = kMeshCapBytes[i];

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

  // Shared vertex/index allocators. Capacity in SLOTS, not bytes.
  // For vertex slots: every vertex stream must accommodate
  // capacity_slots × its_stride bytes. The min over the four vertex
  // streams determines the safe cap.
  uint32_t vertSlotCap = 0xFFFFFFFFu;
  for(std::size_t i = 0; i < (std::size_t)MeshStream::Indices; ++i)
  {
    if(!m_meshStreams[i].buffer)
    {
      vertSlotCap = 0;
      break;
    }
    vertSlotCap = std::min(
        vertSlotCap, m_meshStreams[i].capacity_bytes / kMeshStride[i]);
  }
  m_vertexSlotsCapacity = vertSlotCap;
  if(vertSlotCap > 0)
  {
    m_vertexAllocator = std::make_unique<OffsetAllocator::Allocator>(
        vertSlotCap, kMaxMeshAllocations);
  }

  const auto& idxStream = m_meshStreams[(std::size_t)MeshStream::Indices];
  m_indexSlotsCapacity = idxStream.buffer
      ? idxStream.capacity_bytes
            / kMeshStride[(std::size_t)MeshStream::Indices]
      : 0u;
  if(m_indexSlotsCapacity > 0)
    m_indexRanges.push_back(
        {std::make_unique<OffsetAllocator::Allocator>(
             m_indexSlotsCapacity, kMaxMeshAllocations),
         0u});

  // Shaders bind the whole stream as a storage buffer, and the copies count
  // their bytes in an int.
  int64_t limit = std::min<int64_t>(
      storageBufferSizeLimit(rhi), std::numeric_limits<int>::max());
  if(const auto cap = qEnvironmentVariable("SCORE_GFX_MAX_STORAGE_BUFFER_SIZE").toLongLong();
     cap > 0)
    limit = std::min<int64_t>(limit, cap);
  m_indexSlotsLimit = std::max(
      m_indexSlotsCapacity,
      uint32_t(limit / kMeshStride[(std::size_t)MeshStream::Indices]));
  m_warnedIndexLimit = false;

  m_vertexSlotsUsed = 0;
  m_indexSlotsUsed = 0;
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
  for(const auto& g : m_indexGrowths)
    renderer.releaseBuffer(g.from);
  for(const auto& r : m_replacedIndexBuffers)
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
  m_vertexAllocator.reset();
  clearIndexStream();
  m_vertexSlotsCapacity = 0;
  m_indexSlotsCapacity = 0;
  m_vertexSlotsUsed = 0;
  m_indexSlotsUsed = 0;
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
  for(const auto& g : m_indexGrowths)
    delete g.from;
  for(const auto& r : m_replacedIndexBuffers)
    delete r.buffer;
  for(auto& s : m_meshStreams)
  {
    delete s.buffer;
    s.buffer = nullptr;
    s.capacity_bytes = 0;
  }
  m_vertexAllocator.reset();
  clearIndexStream();
  m_vertexSlotsCapacity = 0;
  m_indexSlotsCapacity = 0;
  m_vertexSlotsUsed = 0;
  m_indexSlotsUsed = 0;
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
  m_vertexAllocator.reset();
  clearIndexStream();
  m_vertexSlotsCapacity = 0;
  m_indexSlotsCapacity = 0;
  m_vertexSlotsUsed = 0;
  m_indexSlotsUsed = 0;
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
    uint32_t current_frame) noexcept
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
    if(m_vertexAllocator
       && slab.vertex_slot.metadata != OffsetAllocator::Allocation::NO_SPACE)
    {
      const auto sz = m_vertexAllocator->allocationSize(slab.vertex_slot);
      if(m_vertexSlotsUsed >= sz)
        m_vertexSlotsUsed -= sz;
    }
    releasedIndices(slab.index_slot);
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

  if(!m_vertexAllocator || m_indexRanges.empty())
    return nullptr;

  // Fresh allocation. ONE vertex slot (in vertex units) shared by
  // positions/normals/texcoords/tangents, ONE index slot.
  MeshSlab slab;
  slab.stable_id = stable_id;
  slab.vertex_count = vertex_count;
  slab.index_count = index_count;
  slab.freshly_allocated = true;
  slab.serial = ++m_lastSlabSerial;

  if(vertex_count > 0)
  {
    slab.vertex_slot = m_vertexAllocator->allocate(vertex_count);
    if(slab.vertex_slot.offset == OffsetAllocator::Allocation::NO_SPACE)
    {
      qWarning() << "GpuResourceRegistry::acquireMeshSlab: vertex pool "
                    "exhausted (requested"
                 << vertex_count << "verts; free"
                 << m_vertexAllocator->storageReport().totalFreeSpace
                 << "vertex slots). Skipping mesh stable_id="
                 << qulonglong(stable_id);
      return nullptr;
    }
    m_vertexSlotsUsed += vertex_count;
  }

  if(index_count > 0)
  {
    slab.index_slot = allocateIndices(index_count);
    if(slab.index_slot.offset == OffsetAllocator::Allocation::NO_SPACE)
    {
      // Roll back the vertex allocation we just made.
      if(vertex_count > 0
         && slab.vertex_slot.metadata != OffsetAllocator::Allocation::NO_SPACE)
      {
        m_vertexAllocator->free(slab.vertex_slot);
        if(m_vertexSlotsUsed >= vertex_count)
          m_vertexSlotsUsed -= vertex_count;
      }
      return nullptr;
    }
    m_indexSlotsUsed += index_count;
  }

  const auto [inserted_it, ok] = m_meshSlabs.emplace(stable_id, slab);
  return ok ? &inserted_it->second : nullptr;
}

OffsetAllocator::Allocation GpuResourceRegistry::allocateIndices(uint32_t count) noexcept
{
  const auto fromRanges = [&]() -> OffsetAllocator::Allocation {
    for(auto& range : m_indexRanges)
    {
      auto slot = range.allocator->allocate(count);
      if(slot.offset != OffsetAllocator::Allocation::NO_SPACE)
      {
        slot.offset += range.first;
        return slot;
      }
    }
    return {};
  };

  auto slot = fromRanges();
  if(slot.offset == OffsetAllocator::Allocation::NO_SPACE && growIndexStream(count))
    slot = fromRanges();
  return slot;
}

bool GpuResourceRegistry::growIndexStream(uint32_t count) noexcept
{
  auto& stream = m_meshStreams[(std::size_t)MeshStream::Indices];
  constexpr uint32_t stride = kMeshStride[(std::size_t)MeshStream::Indices];
  const uint64_t capacity = m_indexSlotsCapacity;
  // The allocator looks for room in size classes an eighth apart: a range is
  // sure to have it for a mesh with that much to spare.
  const uint64_t needed = uint64_t(count) + count / 8u + 8u;
  const uint64_t least = capacity + needed;

  const auto refuse = [&](const char* why) {
    if(!m_warnedIndexLimit)
    {
      m_warnedIndexLimit = true;
      qWarning() << "GpuResourceRegistry: no room for the" << count
                 << "indices of a mesh, which is not drawn, nor are the next ones"
                    " that do not fit:"
                 << why << "(" << m_indexSlotsUsed << "indices in use of"
                 << m_indexSlotsCapacity << ")";
    }
    return false;
  };
  if(!m_rhi || least > m_indexSlotsLimit)
    return refuse("the index buffer is as large as this device allows");

  // What failed is not tried again for each mesh of each rebuild, but later:
  // memory comes back.
  if(m_lastMeshFrame >= m_indexRetryFrame)
    m_indexSlotsFailed = 0xFFFFFFFFu;
  if(least >= m_indexSlotsFailed)
    return refuse("a larger index buffer could not be allocated");

  const auto allocate = [&](uint64_t slots) -> QRhiBuffer* {
    const quint64 bytes = slots * stride;
    // For the tests: more fails.
    const auto most
        = qEnvironmentVariable("SCORE_GFX_MESH_ARENA_MAX_BYTES").toULongLong();
    if(most > 0 && bytes > most)
      return nullptr;
    auto* buf = m_rhi->newBuffer(QRhiBuffer::Static, stream.usage, quint32(bytes));
    buf->setName(stream.buffer->name());
    if(buf->create())
      return buf;
    delete buf;
    return nullptr;
  };

  uint64_t slots = std::min<uint64_t>(
      {capacity + std::max(capacity, needed), m_indexSlotsLimit,
       m_indexSlotsFailed - 1u});
  QRhiBuffer* larger{};
  while(!(larger = allocate(slots)))
  {
    m_indexSlotsFailed = uint32_t(slots);
    m_indexRetryFrame = m_lastMeshFrame + kIndexRetryFrames;
    if(slots == least)
      return refuse("a larger index buffer could not be allocated");
    // Less than hoped for, down to what this mesh takes.
    slots = std::max(least, capacity + (slots - capacity) / 2u);
  }

  m_indexRanges.push_back(
      {std::make_unique<OffsetAllocator::Allocator>(
           uint32_t(slots - capacity), kMaxMeshAllocations),
       m_indexSlotsCapacity});
  m_indexGrowths.push_back(
      {.from = stream.buffer, .to = larger, .bytes = stream.capacity_bytes});
  stream.buffer = larger;
  stream.capacity_bytes = uint32_t(slots * stride);
  m_indexSlotsCapacity = uint32_t(slots);
  return true;
}

void GpuResourceRegistry::recordIndexStreamGrowth(
    RenderList& renderer, QRhiCommandBuffer& cb)
{
  // releaseBuffer() takes a buffer away from the meshes that borrow it. The
  // preprocessors that ran before the one that needed a larger buffer have
  // published this one for the present frame, and publish the next one in the
  // frame after: it is given up once that is over.
  ossia::remove_erase_if(m_replacedIndexBuffers, [&](const ReplacedIndexBuffer& r) {
    // Below: another render list, which counts from 0.
    const bool unused = renderer.frame >= r.frame + 2 || renderer.frame < r.frame;
    if(unused)
      renderer.releaseBuffer(r.buffer);
    return unused;
  });

  if(m_indexGrowths.empty())
    return;
  cb.beginExternal();
  // Oldest first, each with its barriers: a buffer is read once it has
  // received the one before it.
  for(const auto& g : m_indexGrowths)
    copyBuffer(*renderer.state.rhi, cb, g.from, g.to, int(g.bytes));
  cb.endExternal();
  for(const auto& g : m_indexGrowths)
  {
    RenderList::noteNativeBufferWrite(g.to);
    m_replacedIndexBuffers.push_back({.buffer = g.from, .frame = renderer.frame});
  }
  m_indexGrowths.clear();
}

GpuResourceRegistry::IndexRange*
GpuResourceRegistry::indexRangeOf(const OffsetAllocator::Allocation& slot) noexcept
{
  if(slot.metadata == OffsetAllocator::Allocation::NO_SPACE)
    return nullptr;
  for(auto it = m_indexRanges.rbegin(); it != m_indexRanges.rend(); ++it)
    if(slot.offset >= it->first)
      return &*it;
  return nullptr;
}

void GpuResourceRegistry::freeIndices(const OffsetAllocator::Allocation& slot) noexcept
{
  // The allocator goes by the metadata only.
  if(auto* range = indexRangeOf(slot))
    range->allocator->free(slot);
}

void GpuResourceRegistry::releasedIndices(
    const OffsetAllocator::Allocation& slot) noexcept
{
  if(const auto* range = indexRangeOf(slot))
    m_indexSlotsUsed
        -= std::min(m_indexSlotsUsed, range->allocator->allocationSize(slot));
}

uint32_t GpuResourceRegistry::freeIndexSlots() const noexcept
{
  uint32_t free = 0;
  for(const auto& range : m_indexRanges)
    free += range.allocator->storageReport().totalFreeSpace;
  return free;
}

void GpuResourceRegistry::clearIndexStream() noexcept
{
  m_indexRanges.clear();
  m_indexGrowths.clear();
  m_replacedIndexBuffers.clear();
  m_indexSlotsLimit = 0;
  m_indexSlotsFailed = 0xFFFFFFFFu;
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
}

void GpuResourceRegistry::followFrameCounter(uint32_t current_frame) noexcept
{
  if(current_frame < m_lastMeshFrame)
  {
    for(auto& pr : m_pendingReleases)
      pr.released_frame = std::min(pr.released_frame, current_frame);
    for(auto& [id, slab] : m_meshSlabs)
      slab.last_seen_frame = std::min(slab.last_seen_frame, current_frame);
  }
  m_lastMeshFrame = current_frame;
  m_indexRetryFrame = std::min(m_indexRetryFrame, current_frame + kIndexRetryFrames);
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
  for(auto it = m_pendingReleases.begin(); it != m_pendingReleases.end();)
  {
    if(current_frame >= grace
       && it->released_frame + grace <= current_frame)
    {
      if(m_vertexAllocator
         && it->vertex_slot.metadata != OffsetAllocator::Allocation::NO_SPACE)
      {
        m_vertexAllocator->free(it->vertex_slot);
      }
      freeIndices(it->index_slot);
      it = m_pendingReleases.erase(it);
    }
    else
    {
      ++it;
    }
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
      if(m_vertexAllocator
         && it->second.vertex_slot.metadata
                != OffsetAllocator::Allocation::NO_SPACE)
      {
        const auto sz
            = m_vertexAllocator->allocationSize(it->second.vertex_slot);
        if(m_vertexSlotsUsed >= sz) m_vertexSlotsUsed -= sz;
      }
      releasedIndices(it->second.index_slot);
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

  drainExpiredPendingReleases(current_frame, grace);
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
  if(m_vertexAllocator
     && it->second.vertex_slot.metadata
            != OffsetAllocator::Allocation::NO_SPACE)
  {
    const auto sz
        = m_vertexAllocator->allocationSize(it->second.vertex_slot);
    if(m_vertexSlotsUsed >= sz) m_vertexSlotsUsed -= sz;
  }
  releasedIndices(it->second.index_slot);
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
  // was uploaded there: the upload goes through it.
  QRhiBuffer* buffer = stream.buffer;
  if(s == MeshStream::Indices)
  {
    const auto growth
        = ossia::find_if(m_indexGrowths, [end = offset + size](const IndexGrowth& g) {
            return end <= g.bytes;
          });
    if(growth != m_indexGrowths.end())
      buffer = growth->from;
  }

  if(m_meshUploadBatchDepth == 0)
  {
    res.uploadStaticBuffer(buffer, offset, size, data);
    return;
  }

  auto& pending = m_pendingMeshUploads[(std::size_t)s];
  if(pending.batch != &res || pending.buffer != buffer
     || pending.offset + pending.bytes.size() != offset)
  {
    flushMeshUpload(s);
    pending.batch = &res;
    pending.buffer = buffer;
    pending.offset = offset;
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
  if(s == MeshStream::Indices)
    return m_indexSlotsUsed * kMeshStride[(std::size_t)MeshStream::Indices];
  return m_vertexSlotsUsed * kMeshStride[(std::size_t)s];
}

uint32_t GpuResourceRegistry::meshStreamFreeBytes(MeshStream s) const noexcept
{
  if(s == MeshStream::Indices)
    return freeIndexSlots() * kMeshStride[(std::size_t)MeshStream::Indices];
  if(!m_vertexAllocator) return 0u;
  return m_vertexAllocator->storageReport().totalFreeSpace
      * kMeshStride[(std::size_t)s];
}

} // namespace score::gfx
