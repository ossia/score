#pragma once

#include <score_plugin_gfx_export.h>

#include <ossia/dataflow/geometry_port.hpp>  // ossia::gpu_slot_ref
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/hash_map.hpp>

#ifndef OFFSETALLOCATOR_HPP_2026_04_24
#define OFFSETALLOCATOR_HPP_2026_04_24
#include <offsetAllocator.hpp>
#endif

#include <QtGui/private/qrhi_p.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <algorithm>
#include <vector>

namespace score::gfx
{
class RenderList;
class RtBlasCache;
struct RtDevice;
class RtRetireQueue;

/**
 * @brief Per-RenderList arena store for GPU-resident scene data.
 *
 * Owns one QRhiBuffer per well-known arena kind (camera UBO, light SSBO,
 * material SSBO, per-draw SSBO, …) and hands out offset-based slots via
 * a fixed-stride free-list. Source nodes (Camera, Light, PBRMesh, …) hold
 * a slot for their lifetime and write their packed bytes into it at
 * their own `update()`; the preprocessor binds the registry's buffers as
 * scene auxiliaries. No CPU→GPU work happens in the preprocessor's render
 * path — every upload is gated to a source-node message.
 *
 * Also owns the per-channel material texture arrays (baseColorArray,
 * metalRoughArray, …) and the mesh attribute slabs.
 *
 * Lifetime: owned by the OutputNode, init()'d once per QRhi from
 * RenderList::init and torn down with the QRhi.
 * Not thread-safe — all calls must come from the render thread.
 */
class SCORE_PLUGIN_GFX_EXPORT GpuResourceRegistry
{
public:
  // Well-known arenas. Size tables live in GpuResourceRegistry.cpp and match the
  // packed GPU layouts in SceneGPUState.hpp and CameraMath.hpp. Every entry
  // implies a QRhiBuffer allocation at init time.
  //
  // The Raw* arenas are written by source halp nodes at their own operator()()
  // time: view-independent, aspect-ratio-agnostic, pre-composition. The cooked
  // arenas are populated by ScenePreprocessor's transform passes, which combine
  // Raw inputs with the render target's aspect ratio and the scene-graph parent
  // chain, and are what consumer shaders bind. Material and Env have no
  // composition dependency, so source nodes write their cooked slot directly.
  enum class Arena : uint8_t
  {
    // ── Shared / source-authored ──────────────────────────────────
    // These arenas hold view- and filter-independent bytes: every
    // preprocessor reads the same data regardless of its camera /
    // render target / upstream scene filtering. The producer owns the
    // slot; multiple preprocessors consume via gpu_slot_ref + isLive().
    RawCamera,        // RawCameraData      — 64 B per slot, UBO
    RawLight,         // RawLightData       — 64 B per slot, SSBO
    RawTransform,     // RawLocalTransform  — 64 B per slot, SSBO
    Material,         // MaterialGPU        — 80 B per slot, SSBO
    Env,              // EnvParamsUBO       — 64 B per slot, UBO

    // Cooked outputs (camera UBOs, composed world matrices, per-draw structs) are
    // preprocessor-private: they are view- and filter-dependent, so a shared arena
    // would be wrong when two preprocessors see different filtered views.

    Count_
  };

  // Fixed-stride slot: the arena buffer is a packed array of stride-byte slots,
  // slot i at byte offset i * stride. The slot index is the arena-level identity
  // consumer shaders use, e.g. scene_materials.entries[slot_index]. Allocation is
  // O(1) through a free-list stack. Trades OffsetAllocator's variable-size
  // flexibility for a shader-indexable layout and a 1:1 mapping between
  // internal_index and byte offset, so arena reads need no translation table.
  struct Slot
  {
    static constexpr uint32_t kInvalidIndex = 0xFFFFFFFFu;

    Arena arena{Arena::RawCamera};
    uint32_t slot_index{kInvalidIndex};
    uint32_t size{0};        // requested payload size (≤ arena stride)
    uint32_t generation{};   // stamped on allocate; bumps on free

    bool valid() const noexcept { return slot_index != kInvalidIndex; }
  };

  GpuResourceRegistry() = default;
  GpuResourceRegistry(const GpuResourceRegistry&) = delete;
  GpuResourceRegistry& operator=(const GpuResourceRegistry&) = delete;
  ~GpuResourceRegistry();

  /**
   * @brief Create the arena buffers. Must be called before any allocate().
   *
   * Per-arena capacity is fixed at init time (grow-in-place reallocation
   * is a follow-up). If an arena runs out of room, allocate() returns
   * an invalid Slot and logs a warning.
   *
   * Persist-across-rebuild contract: the registry lives on the
   * OutputNode and survives RenderList rebuilds (e.g. viewport resize).
   * init() is called lazily, once per QRhi lifetime; later
   * createRenderList calls reuse the registry as-is (texture arrays,
   * mesh slabs, arena slot generations all preserved). isInitialized()
   * tells the two paths apart.
   */
  void init(QRhi& rhi, QRhiResourceUpdateBatch& batch);

  /**
   * @brief True if init() has been called and destroyOwned()/destroy()
   * has not. Used by RenderList::init to gate the (otherwise asserting)
   * init() call when the registry is being reused across an RL rebuild.
   */
  bool isInitialized() const noexcept { return m_rhi != nullptr; }

  /**
   * @brief QRhi this registry was init()'d against. Null when not
   * initialised. The owning OutputNode uses this to decide whether
   * the registry is still bound to its QRhi (vs. a fresh QRhi created
   * after a setSwapchainFormat-style teardown).
   */
  QRhi* boundRhi() const noexcept { return m_rhi; }

  /**
   * @brief Seed reserved arena slots with sensible defaults.
   *
   * Called by the owning RenderList after init(), once the initial
   * resource-update batch is ready. Writes a default white-dielectric
   * MaterialGPU into Material arena slot 0 — the slot
   * `arenaSlotForMaterial(nullptr)` returns for a draw with no
   * material assigned. Without the seed that slot holds whatever bytes
   * the last registered material left behind.
   *
   * Idempotent — second call is a no-op once @c m_defaults_seeded is
   * set.
   */
  void seedDefaults(QRhiResourceUpdateBatch& batch);

  /**
   * @brief Write the default MaterialGPU into Material arena slot 0.
   *
   * Unconditional, unlike seedDefaults(): a consumer whose own batch is
   * known to be submitted re-issues the write, since the RenderList's
   * initial batch can be dropped before it reaches the GPU.
   */
  void uploadDefaultMaterial(QRhiResourceUpdateBatch& batch);

  /**
   * @brief Destroy the arena buffers via the owning RenderList.
   *
   * Every arena QRhiBuffer is routed through @c RenderList::releaseBuffer
   * so the RenderList's bookkeeping sees the release and any other path
   * that still holds a pointer to the buffer can't accidentally double-
   * free it. Prefer this overload; call it from RenderList::release()
   * before the QRhi teardown.
   */
  void destroy(RenderList& renderer);

  /**
   * @brief Destructor fallback — buffers are nulled without touching the
   * QRhi. Only safe when @ref destroy(RenderList&) has already run (or
   * when the QRhi has already torn them down as children). Leaks the
   * QRhiBuffer wrappers otherwise; that's the lesser evil vs. a
   * use-after-free in the common "QRhi already dead" path.
   */
  void destroy();

  /**
   * @brief Tear down arena buffers + texture arrays + mesh streams
   * directly (no RenderList plumbing). Called by the owning OutputNode
   * when its QRhi is about to be destroyed (destroyOutput, ~OutputNode).
   *
   * We `delete` the QRhiBuffer / QRhiTexture / QRhiSampler wrappers
   * directly: the QRhi is still alive at this call site (callers MUST
   * invoke this BEFORE RenderState::destroy() / setSwapchainFormat-style
   * teardown), so the destructors free both the wrapper and the
   * underlying GPU resource cleanly. After this call the registry is
   * back to its pre-init() state and can be re-init()'d against a new
   * QRhi.
   */
  void destroyOwned();

  /**
   * @brief Reserve a slot in the given arena for @p size bytes.
   * @return invalid Slot on OOM. Caller must check Slot::valid().
   */
  Slot allocate(Arena arena, uint32_t size);

  /**
   * @brief Return the slot to the free list. Safe to call with invalid Slot.
   */
  void free(Slot& slot);

  /**
   * @brief Buffer underlying an arena. Null until init().
   *
   * Downstream consumers (preprocessor, rasterizer SRBs) bind this buffer
   * with the slot offset + size from Slot.
   */
  QRhiBuffer* buffer(Arena arena) const noexcept;

  /**
   * @brief Byte offset of a slot inside its arena's buffer.
   */
  uint32_t slotOffset(const Slot& slot) const noexcept;

  /**
   * @brief Byte stride of the arena — every slot is this many bytes.
   * Consumer shaders index `arena.entries[slot_index]` where entries[]
   * has std430 stride equal to this value.
   */
  uint32_t arenaSlotStride(Arena arena) const noexcept;

  /**
   * @brief Slot capacity of the arena (number of slots, not bytes).
   */
  uint32_t arenaSlotCount(Arena arena) const noexcept;

  /**
   * @brief Upload @p size bytes starting at @p data into a slot.
   *
   * Thin wrapper around `QRhiResourceUpdateBatch::updateDynamicBuffer`
   * (for Dynamic-usage arenas) or `uploadStaticBuffer` (Static).
   * Source nodes call it in every `update()`: bytes equal to those of the
   * slot's previous upload are not uploaded again (compared by hash).
   */
  void updateSlot(
      QRhiResourceUpdateBatch& res, const Slot& slot, const void* data,
      uint32_t size) noexcept;

  /**
   * @brief The slots may not hold what was last uploaded: upload them again.
   *
   * For whoever drops an update batch updateSlot() may have recorded into.
   */
  void forgetSlotUploads() noexcept;
  /// The same for the arena @p buf is the buffer of, if it is one: a shader
  /// wrote it in place.
  void forgetSlotUploads(const QRhiBuffer* buf) noexcept;
  /// The same for one slot.
  void forgetSlotUpload(const ossia::gpu_slot_ref& ref) noexcept;
  /// Slot uploads recorded so far. For tests and diagnostics.
  uint64_t slotUploads() const noexcept { return m_slotUploads; }

  /**
   * @brief Whether the bytes written into the slots are watched for change.
   *
   * Producers write their slot every frame, changed or not (a Light, a PBR
   * Mesh's material), so a write says nothing. Once this is on,
   * contentSerial() moves when a slot is given other bytes than before. A renderer that
   * accumulates over frames (a path tracer behind the Scene Preprocessor)
   * restarts on it. Off by default, until a preprocessor with a ray tracing
   * consumer turns it on.
   */
  void setContentTracking(bool on) noexcept { m_contentTracking = on; }
  bool contentTracking() const noexcept { return m_contentTracking; }
  //! Moves each time a tracked slot write carried other bytes than the last.
  uint64_t contentSerial() const noexcept { return m_contentSerial; }

  /// GPU copies of producers' buffers into mesh slabs issued so far by the
  /// preprocessors of this registry. For tests and diagnostics.
  void noteMeshGpuCopies(uint64_t n) noexcept { m_meshGpuCopies += n; }
  uint64_t meshGpuCopies() const noexcept { return m_meshGpuCopies; }
  /// The same for the copies into the per-instance array and the cloud rows.
  void noteInstanceGpuCopies(uint64_t n) noexcept { m_instanceGpuCopies += n; }
  uint64_t instanceGpuCopies() const noexcept { return m_instanceGpuCopies; }
  /// Uploads from memory into mesh slabs so far, one per stream of a mesh.
  uint64_t meshUploads() const noexcept { return m_meshUploads; }

  /// What the preprocessors of this registry did so far when their scene
  /// changed. For tests and diagnostics: a scene in which one thing moves
  /// leaves all of them but `drawRowsUploaded` where they are.
  struct SceneWorkStats
  {
    uint64_t rebuilds{};            //!< full rebuilds of the draw commands
    uint64_t fastUpdates{};         //!< scene changes followed without one
    uint64_t drawRowsUploaded{};    //!< rows of `scene_rt_draws` written by those
    uint64_t materialsResolved{};   //!< draws whose material was resolved for ray tracing
    uint64_t emitterRebuilds{};     //!< emitter tables made from scratch
    uint64_t emitterRefreshes{};    //!< emitter rows and alias table written again
    uint64_t emitterCdfFloats{};    //!< floats of the triangle tables written after a rebuild
    uint64_t emitterTriangles{};    //!< triangles whose area was computed
    uint64_t volumeBytesUploaded{}; //!< bytes of volume grids uploaded
    uint64_t cameraFlattens{};      //!< walks of the scene made for its cameras
  };
  SceneWorkStats& sceneWork() noexcept { return m_sceneWork; }
  const SceneWorkStats& sceneWork() const noexcept { return m_sceneWork; }

  /**
   * @brief Produce an ossia::gpu_slot_ref that can be stamped on a
   * scene-graph component for the downstream preprocessor to consume.
   *
   * The returned ref captures (arena tag, offset, size, internal slot
   * index, generation). The preprocessor uses isLive() to validate it
   * before reading GPU bytes.
   */
  ossia::gpu_slot_ref toOssiaRef(const Slot& slot) const noexcept
  {
    if(!slot.valid())
      return {};
    ossia::gpu_slot_ref r;
    r.arena = (uint32_t)slot.arena;
    r.offset = slotOffset(slot);
    r.size = slot.size;
    r.internal_index = slot.slot_index;
    r.generation = slot.generation;
    return r;
  }

  /**
   * @brief isLive, additionally requiring the ref to name the expected arena.
   *
   * isLive() validates internal_index against whichever arena the ref names,
   * so a ref belonging to another arena still passes: a RawTransform slot
   * (16384 of them) validates fine and yields an index up to 16383. `raw_slot`
   * is the same ossia::gpu_slot_ref field on transform, light, camera and
   * material components, so only producer discipline keeps them apart, and one
   * crossed assignment has a consumer reading far outside what was sized for
   * it.
   *
   * Use this wherever a slot index is about to be handed to a shader as an
   * index into a specific arena's mirror buffers.
   */
  bool isLiveIn(const ossia::gpu_slot_ref& r, Arena expected) const noexcept
  {
    return r.arena == (uint32_t)expected && isLive(r);
  }

  /**
   * @brief Return true if the ref still points at a live allocation.
   *
   * O(1): one array access + one uint32 compare. The generation table
   * is bumped on every allocate() and free(), so a ref from a prior
   * allocation at the same slot index fails the compare.
   */
  bool isLive(const ossia::gpu_slot_ref& r) const noexcept
  {
    if(r.arena >= (uint32_t)Arena::Count_ || r.size == 0)
      return false;
    const auto& a = m_arenas[r.arena];
    if(r.internal_index >= a.slot_generations.size())
      return false;
    return a.slot_generations[r.internal_index] == r.generation;
  }

  // ─── Material texture arrays ──────────────────────────────────────
  //
  // Per-channel static texture arrays shared across every preprocessor in this
  // RenderList. Static textures dedup by texture_source pointer, so every producer
  // referencing an asset gets the same layer; dynamic handles (video textures,
  // runtime GPU outputs) get per-slot bindings in `dynamicTextures`, named
  // <channel>Dyn<slot> in consumer shaders.
  //
  // Sharing is safe because a texture belongs to an asset or a wired GPU handle,
  // independent of which preprocessor is looking.

  enum class TextureChannel : uint8_t
  {
    BaseColor  = 0,
    MetalRough = 1,
    Normal     = 2,
    Emissive   = 3,
    Occlusion  = 4,  // Separate glTF occlusionTexture (when distinct from MR).
    Count_     = 5
  };

  // Default layer size + max dynamic slots. Matched across channels so
  // samplers are interchangeable and consumer shaders can declare a
  // fixed sampler count.
  static constexpr int kTextureLayerSize = 1024;
  // One pool shared by every channel: a handle routed to two channels
  // resolves to one slot.
  static constexpr int kMaxDynamicSlots  = 8;

  // Static buckets in ONE pool shared by every channel, each holding textures
  // of one (format, pixelSize, colourspace) tuple. baseColor and emissive are
  // sRGB, metal-rough, normal and occlusion linear, so a model's channels land
  // in a handful of shared buckets. Past the cap a texture is skipped and the
  // shader reads tex_ref_none.
  //
  // The tex_ref_static encoding reserves a 7-bit bucket field, so the cap can
  // grow to 128 without changing the packed layout or the shader decode masks,
  // but the shader's ladder must be enlarged to match and the sampler budget
  // re-checked.
  static constexpr int kMaxBuckets = 8;

  /**
   * @brief Channel texture state with multi-bucket support.
   *
   * The MaterialGPU::textureRefs[] encoding is
   * `source:2 | bucket:7 | layer:23` — the 7-bit bucket field
   * addresses up to 128 distinct bucket keys in the
   * encoding; the runtime cap is kMaxBuckets (currently 8).
   *
   * The Bucket struct holds the discriminating
   * (format, pixelSize, colourspace) tuple. Dynamic (runtime-GPU) slots stay at
   * channel scope — they carry opaque QRhiTexture*s with no
   * canonical format/size, so no sensible bucket to live in.
   */
  struct TextureChannelState
  {
    struct Bucket
    {
      QRhiTexture* array{};          // QRhiTexture::TextureArray + `flags`
      QRhiTexture::Format format{QRhiTexture::RGBA8};
      QSize pixelSize;               // all layers in a bucket share this size
      int layers{};                  // current layer count

      // Colourspace, part of the bucket key since one pool serves every
      // channel. sRGB textures (base colour, emissive) get hardware
      // sRGB->linear on sample and linear data textures (metal-rough, normal,
      // occlusion) must not, so they cannot share an array -- but two channels
      // that agree on it can, which is where the saving comes from. The shader
      // never has to know: it samples whichever bucket the ref names.
      QRhiTexture::Flags flags{};

      // The same repeat, trilinear sampler for every bucket; per-texture wrap
      // modes are applied by the shader from scene_material_wrap.
      QRhiSampler* sampler{};        // created on first allocation; owned

      // Dedup: texture_source pointer → layer index in this bucket's
      // `array`. Rebuilt on every materials change, but a source that is
      // still present keeps its layer, so only new sources are uploaded.
      ossia::flat_map<const ossia::texture_source*, int> layerMap;
      // The source occupying each layer, null for a free one. Holding it
      // keeps its address from being reused by another source while the map
      // still names it.
      std::vector<std::shared_ptr<const ossia::texture_source>> layerSources;
      // Per layer: its alpha is coverage (the base colour of a MASK or BLEND
      // material), so it was uploaded colour-bled. Kept so a re-upload after
      // reallocation bleeds it again, and so a source whose role changes is
      // uploaded again.
      std::vector<char> layerCoverage;
      // Some layer's level 0 changed since the chain was last generated.
      bool mipsDirty{false};
    };

    // One bucket per distinct (format, pixelSize, colourspace), up to
    // kMaxBuckets; more than one when its textures are more than the layers an
    // array of the backend can have.
    std::vector<Bucket> buckets;

    // Bumped whenever a bucket's array or sampler is replaced. Every
    // preprocessor sharing the pool republishes its texture auxiliaries on a
    // change, not only the one whose rebuild caused it: the others' consumers
    // still hold the replaced QRhiTexture*.
    uint64_t generation{0};

    // Monotonic counts of pool rebuilds and of layer uploads into bucket
    // arrays, re-uploads after a reallocation included. Nothing in the engine
    // reads them: they make the pool's incremental behaviour observable,
    // since an upload into an existing array changes no pointer.
    uint64_t rebuilds{0};
    uint64_t layerUploads{0};

    // The static sources each preprocessor's scene references, keyed by that
    // preprocessor. A rebuild keeps the layers the other preprocessors claim
    // instead of freeing every source its own scene lacks.
    ossia::flat_map<const void*, std::vector<const ossia::texture_source*>> claims;

    // Dynamic (runtime-GPU) slot map, keyed by QRhiResource::globalResourceId()
    // rather than the raw QRhiTexture* -- the allocator recycles freed pointer
    // values, and qrhivulkan.cpp documents the same hazard for SRB tracking, so a
    // recycled address must look like a fresh resource here too.
    //
    // Slots are recycled by LRU: when the map is full and a new id arrives, the slot
    // with the smallest dynamicSlotLastUse is evicted. lastUse is bumped on every
    // access, so the evicted slot is the one no live material references.
    ossia::flat_map<quint64, int> dynamicSlotMap;
    std::vector<QRhiTexture*>     dynamicTextures;       // slot idx → texture
    // slot idx → globalResourceId of dynamicTextures[idx], read while it was
    // live: changes are detected without touching a possibly freed texture.
    std::vector<quint64>          dynamicTextureIds;
    std::vector<uint64_t>         dynamicSlotLastUse;    // slot idx → access counter at last lookup
    uint64_t                      dynamicSlotCounter{0}; // monotonic, bumped on each resolve
    // Value of dynamicSlotCounter at the previous sweepStaleDynamicTextureSlots()
    // pass. A slot whose dynamicSlotLastUse is <= this was not re-resolved by any
    // live material since, so its stored QRhiTexture* is orphaned and must be
    // cleared before it can be bound.
    uint64_t                      dynamicSweepCheckpoint{0};
    // Per renderer, the ids of the live textures its materials name
    // (claimDynamicTextures).
    ossia::hash_map<const void*, std::vector<quint64>> dynamicClaims;
    bool dynamicClaimed(quint64 id) const noexcept
    {
      for(const auto& [who, ids] : dynamicClaims)
        if(std::find(ids.begin(), ids.end(), id) != ids.end())
          return true;
      return false;
    }

    // Single-bucket accessors for callers that do not loop over buckets[].
    // Return null / 0 when no bucket has been allocated yet.
    QRhiTexture* primaryArray() const noexcept
    {
      return buckets.empty() ? nullptr : buckets[0].array;
    }
    int primaryLayers() const noexcept
    {
      return buckets.empty() ? 0 : buckets[0].layers;
    }

    // Access or lazily create bucket 0 with an owned (format, size).
    // Kept for init-time fallback allocation only — production code
    // goes through findOrCreateBucket() which selects the right bucket
    // for the texture's actual (format, size).
    Bucket& ensurePrimary(QRhiTexture::Format fmt, QSize sz,
                          QRhiTexture::Flags flags = {})
    {
      if(buckets.empty())
        buckets.emplace_back();
      auto& b = buckets[0];
      b.format = fmt;
      b.pixelSize = sz;
      b.flags = flags;
      return b;
    }

    // Find a bucket matching (fmt, sz, flags), creating one if none matches and
    // kMaxBuckets is not reached. Returns {bucket_index, pointer}, or
    // {-1, nullptr} on overflow. Bucket identity is the exact tuple, no
    // rounding.
    std::pair<int, Bucket*>
    findOrCreateBucket(QRhiTexture::Format fmt, QSize sz, QRhiTexture::Flags flags)
    {
      for(std::size_t i = 0; i < buckets.size(); ++i)
      {
        if(buckets[i].format == fmt && buckets[i].pixelSize == sz
           && buckets[i].flags == flags)
          return {(int)i, &buckets[i]};
      }
      return createBucket(fmt, sz, flags);
    }

    // Another bucket, even if one matches already: for the textures beyond the
    // layers that its array can have. {-1, nullptr} on overflow.
    std::pair<int, Bucket*>
    createBucket(QRhiTexture::Format fmt, QSize sz, QRhiTexture::Flags flags)
    {
      if((int)buckets.size() >= kMaxBuckets)
        return {-1, nullptr};
      buckets.emplace_back();
      auto& b = buckets.back();
      b.format = fmt;
      b.pixelSize = sz;
      b.flags = flags;
      return {(int)buckets.size() - 1, &b};
    }

    // The bucket to resample a texture of this size into: the smallest one at
    // least as large, else the largest, of those of the same format and
    // colourspace that `accepts` (index) lets through. -1 if there is none.
    template <typename Accepts>
    int closestBucket(
        QRhiTexture::Format fmt, QSize sz, QRhiTexture::Flags flags,
        Accepts&& accepts) const
    {
      const auto area = [](QSize s) { return qint64(s.width()) * s.height(); };
      const auto holds = [sz](QSize s) {
        return s.width() >= sz.width() && s.height() >= sz.height();
      };
      int best = -1;
      for(std::size_t i = 0; i < buckets.size(); ++i)
      {
        const auto& cand = buckets[i];
        if(cand.format != fmt || cand.flags != flags || !accepts((int)i))
          continue;
        if(best < 0)
        {
          best = (int)i;
          continue;
        }
        const QSize a = cand.pixelSize, b = buckets[best].pixelSize;
        const bool fits = holds(a), bestFits = holds(b);
        if(fits != bestFits ? fits : (fits ? area(a) < area(b) : area(a) > area(b)))
          best = (int)i;
      }
      return best;
    }
  };

  /**
   * @brief Shared state for one of the PBR texture channels.
   * Preprocessors / producers read-modify this in place; contents are
   * view-independent (asset identity drives layer assignment) so
   * sharing across preprocessors is correct.
   */
  //! Monotonic counts of the primitive-cloud uploads of the scene
  //! preprocessors on this render list: rows (raw_splats, cloud_id_lookup and
  //! the indirect command, re-uploaded together) and cloud_meta. Nothing in the
  //! engine reads them: they make the cloud path's incremental behaviour
  //! observable, since an upload into an existing buffer changes no pointer.
  struct PrimitiveCloudUploads
  {
    uint64_t rows{0};
    uint64_t meta{0};
    //! Bytes of raw_splats uploaded from the CPU.
    uint64_t rowBytes{0};
  } primitiveCloudUploads;

  //! Monotonic counts of the COLUMNS tables the compute shaders on this render
  //! list uploaded (one per resolved layout), and their bytes: the only GPU
  //! data reading columns by name adds.
  struct ColumnTableUploads
  {
    uint64_t tables{0};
    uint64_t bytes{0};
  } columnTableUploads;

  //! Every channel resolves to the same pool. Which channel a ref belongs to
  //! still decides its colourspace: see textureChannelFlags, which the caller
  //! feeds into findOrCreateBucket.
  TextureChannelState& textureChannel(TextureChannel) noexcept
  {
    return m_texturePool;
  }
  const TextureChannelState& textureChannel(TextureChannel) const noexcept
  {
    return m_texturePool;
  }

  //! The shared pool, for call sites that are not per-channel.
  TextureChannelState& texturePool() noexcept { return m_texturePool; }
  const TextureChannelState& texturePool() const noexcept { return m_texturePool; }

  //! Shader-visible aux-texture names for the shared pool. One ladder,
  //! `materialArray0..kMaxBuckets-1`, and one dynamic run,
  //! `materialDyn0..kMaxDynamicSlots-1`.
  static constexpr const char* kSharedArrayName = "materialArray";
  static constexpr const char* kSharedDynName = "materialDyn";

  /**
   * @brief Shader-visible aux-texture name for a channel's static array
   * (`baseColorArray`, `metalRoughArray`, `normalArray`, `emissiveArray`,
   * `occlusionArray`).
   *
   * For the per-channel presets; the shared pool publishes under
   * kSharedArrayName.
   */
  static const char* textureChannelArrayName(TextureChannel ch) noexcept;

  /**
   * @brief Shader-visible aux-texture name base for a channel's dynamic
   * slots (`baseColorDyn`, `metalRoughDyn`, `normalDyn`, `emissiveDyn`,
   * `occlusionDyn`).
   * Full name is `<base><slot_index>`, slot_index < kMaxDynamicSlots.
   */
  static const char* textureChannelDynBaseName(TextureChannel ch) noexcept;

  /**
   * @brief QRhiTexture creation flags for a channel. sRGB channels
   * (base color, emissive) get hardware sRGB→linear on sample; MR and
   * normal stay linear.
   */
  static QRhiTexture::Flags textureChannelFlags(TextureChannel ch) noexcept;

  /**
   * @brief Register a runtime GPU texture handle for this channel's
   * dynamic-slot set. Returns the slot index (0 .. kMaxDynamicSlots-1)
   * or -1 if the slot cap is exhausted.
   *
   * A handle keeps its slot for as long as it stays live: every
   * resolve stamps the slot with a fresh access counter, so within one
   * frame multiple producers and the preprocessor all get the same
   * answer for the same handle. Slots freed by
   * sweepStaleDynamicTextureSlots() are reused first; once the channel
   * is at kMaxDynamicSlots the least recently used slot is evicted.
   */
  int resolveDynamicSlot(TextureChannel channel, void* native_handle) noexcept;

  /// The live textures the materials of @p claimant name, in the slots of
  /// @p slots (one bit per slot), in place of those it claimed before. Their
  /// slots are not swept: a renderer whose scene does not change goes on
  /// naming them without resolving them, while others of the same registry
  /// rebuild and sweep.
  void claimDynamicTextures(const void* claimant, uint64_t slots);

  // ─── Mesh arena manager ───────────────────────────────────────────
  //
  // Per-mesh slab allocator over the attribute streams of the MDI concatenated
  // geometry -- positions, normals, texcoords, tangents, colors, texcoords1,
  // indices -- each a single QRhiBuffer.
  //
  // Indirect-draw correctness invariant: one baseVertex is applied to ALL vertex
  // bindings (VkDrawIndexedIndirectCommand::vertexOffset), so per-mesh byte
  // offsets must satisfy pos/nrm/tan = baseVertex * 16 and uv = baseVertex * 8.
  // Independent per-stream allocators cannot guarantee that once alloc/free
  // traffic fragments the streams: they pick free blocks from different size bins
  // and the offsets diverge, so the vertex shader reads attributes from the wrong
  // slab.
  //
  // Hence TWO pools of slots: m_vertexSlots in vertex units and m_indexSlots in
  // index units, 8M slots each to start with. Each slab carries one vertex_slot
  // and one index_slot, and per-stream byte offsets derive as
  // vertex_slot.offset * stride and index_slot.offset * 4, so lockstep is
  // structural. Indirect draw takes baseVertex = vertex_slot.offset and
  // firstIndex = index_slot.offset.
  //
  // Cache: a stable_id hit reuses the slab and skips the upload; a miss allocates.
  // The sweep frees slabs unseen for `grace` frames.
  //
  // The buffers start at 128 MB each for positions, normals, tangents and colors,
  // 64 MB per texcoord stream and 32 MB for the indices. When the meshes need
  // more, larger ones replace them (growMeshStreams), all those of the vertices
  // together, and smaller ones once much less is in use (reclaimMeshMemory):
  // whoever publishes them compares meshStreamGeneration().

  enum class MeshStream : uint8_t
  {
    Positions  = 0,
    Normals    = 1,
    Texcoords  = 2,  // TEXCOORD_0 (primary UV).
    Tangents   = 3,
    Colors     = 4,  // glTF COLOR_0, vec4 (vec3 sources padded with alpha=1).
    Texcoords1 = 5,  // glTF TEXCOORD_1 (lightmap / secondary UV).
    Indices    = 6,
    Count_     = 7
  };

  // Bytes per element per stream, matching the MDI output layout the rasterizer
  // presets consume: positions and normals are vec3 padded to vec4 for std430,
  // tangents and colors vec4 (vec3 sources padded with alpha=1), texcoords vec2,
  // indices uint32.
  static constexpr uint32_t kMeshStride[(std::size_t)MeshStream::Count_]
      = {16, 16, 8, 16, 16, 8, 4};

  // Capacity reserved per stream at init: 128 MB for positions, normals, tangents
  // and colors (16 B stride, 8M verts), 64 MB for each texcoord stream (8 B),
  // 32 MB for indices (4 B). The capacity at any time is
  // meshStreamCapacityBytes(). For the tests, SCORE_GFX_MESH_ARENA_VERTICES and
  // SCORE_GFX_MESH_ARENA_INDICES start with fewer, and
  // SCORE_GFX_MESH_ARENA_MAX_BYTES makes the allocations beyond it fail.
  static constexpr uint32_t kMeshCapBytes[(std::size_t)MeshStream::Count_]
      = {
          128u * 1024u * 1024u,
          128u * 1024u * 1024u,
           64u * 1024u * 1024u,
          128u * 1024u * 1024u,
          128u * 1024u * 1024u,  // colors
           64u * 1024u * 1024u,  // texcoords1
           32u * 1024u * 1024u,
  };

  /**
   * @brief Slab handle returned by MeshArenaManager::acquire.
   *
   * One per mesh (keyed on stable_id). Holds ONE vertex-unit allocation
   * (shared across every vertex stream) and ONE index-unit allocation. Per-stream byte offsets are derived in
   * meshSlabOffsetBytes() as `vertex_slot.offset * stride` /
   * `index_slot.offset * 4`. This guarantees baseVertex consistency
   * across all vertex bindings even after fragmentation — see the
   * indirect-draw invariant above.
   *
   * `last_seen_frame` is bumped each frame the owner calls
   * markSeen(); sweep() frees slabs whose last_seen is older than
   * `current_frame - grace`. Grace = FramesInFlight + 1 is the
   * safe default (let in-flight draws finish).
   */
  struct MeshSlab
  {
    uint64_t stable_id{};
    OffsetAllocator::Allocation vertex_slot{};  // offset/size in vertex units
    OffsetAllocator::Allocation index_slot{};   // offset/size in index  units
    uint32_t vertex_count{};
    uint32_t index_count{};
    uint32_t last_seen_frame{};
    bool freshly_allocated{};  // true on the frame the slab was created
    //! Of this allocation, never given twice, kept when the slab moves
    //! (reclaimMeshMemory): tells a renderer that keeps a
    //! stream of its own next to the registry's whether it wrote this slab.
    uint64_t serial{};
    //! What keeps the mesh alive when stable_id is its address and the
    //! renderer that held it is released before the slab goes
    //! (holdMeshSlabOwner).
    std::shared_ptr<const void> owner;
    //! How many draws of the renderers sharing the registry are made from it
    //! (claimMeshSlabs).
    uint32_t claims{};
  };

  /// Meshes that have no slab yet.
  struct MeshRoom
  {
    uint64_t vertices{};
    uint64_t indices{};
    uint32_t largestVertices{};
    uint32_t largestIndices{};

    void add(uint32_t vertex_count, uint32_t index_count) noexcept
    {
      vertices += vertex_count;
      indices += index_count;
      largestVertices = std::max(largestVertices, vertex_count);
      largestIndices = std::max(largestIndices, index_count);
    }
  };
  /// Those a caller is about to acquire, the present one included. Asked only
  /// when the streams have to grow, for them to do it once: the buffers they
  /// were in stay until they are copied.
  using MeshDemand = std::function<MeshRoom()>;

  /// Acquire a slab for a mesh: an existing slab on stable_id hit, a fresh
  /// allocation on miss, nullptr when the device has no room for it.
  /// `freshly_allocated` on the returned slab means the caller must upload the
  /// bytes through uploadMeshStream().
  ///
  /// `current_frame` stamps a real release frame on the count-mismatch grace-queue
  /// enqueue; without it every deferred release would be freed on the next sweep,
  /// defeating the guard against in-flight draws.
  MeshSlab* acquireMeshSlab(
      uint64_t stable_id,
      uint32_t vertex_count,
      uint32_t index_count,
      uint32_t current_frame,
      const MeshDemand& demand = {}) noexcept;

  /// Mark a slab as seen this frame so sweep() doesn't reclaim it.
  void markMeshSlabSeen(uint64_t stable_id, uint32_t current_frame) noexcept;

  /// The slabs the draws of @p claimant are made from, by stable_id and serial,
  /// in place of those it claimed before. A claimed slab is never swept: a
  /// renderer whose scene does not change goes on drawing from its slabs
  /// without marking them, while another one of the same registry rebuilds and
  /// sweeps.
  using MeshSlabClaims = std::vector<std::pair<uint64_t, uint64_t>>;
  void claimMeshSlabs(const void* claimant, MeshSlabClaims claims);

  /// Keeps @p owner for as long as the slab of @p stable_id exists. For a
  /// stable_id that is an address: while the slab answers to it, no other
  /// mesh may come to be at that address, whoever acquires the slab next.
  void
  holdMeshSlabOwner(uint64_t stable_id, std::shared_ptr<const void> owner) noexcept
  {
    if(auto it = m_meshSlabs.find(stable_id); it != m_meshSlabs.end())
      it->second.owner = std::move(owner);
  }

  /// Whether a slab is still held for @p stable_id: the id is then not free
  /// to name another mesh.
  bool hasMeshSlab(uint64_t stable_id) const noexcept
  {
    return m_meshSlabs.find(stable_id) != m_meshSlabs.end();
  }

  /// Release slabs whose `last_seen_frame < current_frame - grace`.
  /// Grace defaults to 2 (covers FramesInFlight+1 on typical backends).
  void sweepMeshSlabs(uint32_t current_frame, uint32_t grace = 2) noexcept;

  /// Gives back the memory the streams do not need any more: when much more has
  /// been allocated than used for some seconds, the slabs move to smaller buffers.
  /// Their offsets change, and meshStreamGeneration() with them. For the
  /// start of an update, before any offset is taken in this frame.
  void reclaimMeshMemory(uint32_t current_frame);

  /// Clear dynamic texture slots not re-resolved by any live material since the
  /// previous sweep, so the consumer's "bind every non-null dynamic slot" loop can
  /// never bind a dangling pointer. Must run once per frame after the
  /// resolveDynamicSlot pass and before the slots are bound; the call site inside
  /// sweepMeshSlabs satisfies that, since ScenePreprocessor::update() runs
  /// rebuildChannel before rebuildMDI().
  void sweepStaleDynamicTextureSlots() noexcept;

  /// Nulls every dynamic slot holding @p tex (pointer comparison only), which
  /// its owner is about to free. The table change makes consumers rebind
  /// before their next draw.
  void forgetDynamicTexture(const QRhiTexture* tex) noexcept;

  /// Free pending-release slabs whose released_frame + grace <= current_frame.
  /// Called by sweepMeshSlabs and by acquireMeshSlab before its fresh allocate, so
  /// a count-mismatch whose previous slot has served its grace recycles that
  /// capacity in the same update() instead of a spurious "pool exhausted". Leaves
  /// the *SlotsUsed trackers alone: those are decremented eagerly at enqueue time.
  void drainExpiredPendingReleases(
      uint32_t current_frame, uint32_t grace = 2) noexcept;

  /// Whether the mesh arena gets room back without a scene changing: a release
  /// is waiting out its grace, or a slab was not marked seen in
  /// @p current_frame and goes in a later sweep. For a caller acquireMeshSlab()
  /// refused in this frame. Walks every slab.
  bool expectsMeshRoom(uint32_t current_frame) const noexcept;

  /// Explicit release of a slab by stable_id (used on scene teardown), unless
  /// it is claimed.
  /// The release is enqueued into the pending-releases grace queue and freed
  /// from the OffsetAllocator only after `grace` frames have elapsed, matching
  /// the same contract as sweepMeshSlabs. Pass the current render-frame counter
  /// so the sweep can determine when it is safe to reclaim the sub-allocation.
  void releaseMeshSlab(uint64_t stable_id, uint32_t current_frame) noexcept;

  /// Byte offset of a stream within its backing buffer. Use directly
  /// as `uploadStaticBuffer(buf, offset, size, data)`.
  uint32_t meshSlabOffsetBytes(
      const MeshSlab& slab, MeshStream stream) const noexcept;

  /// Backing QRhiBuffer for a stream. It is another buffer after
  /// acquireMeshSlab() had to make room, the slabs keeping their offsets, or after
  /// reclaimMeshMemory() moved them.
  QRhiBuffer* meshStreamBuffer(MeshStream s) const noexcept;

  /// Changes whenever meshStreamBuffer() does, for any stream. Never 0 once
  /// there are buffers.
  uint64_t meshStreamGeneration() const noexcept { return m_meshStreamGeneration; }

  /// Size of that buffer: the extent to bind.
  uint32_t meshStreamCapacityBytes(MeshStream s) const noexcept;

  /// The extent to bind it with as a storage buffer: the meshes, which are drawn
  /// from vertex and index buffers, can take more than shaders are able to read.
  uint32_t meshStreamStorageBytes(MeshStream s) const noexcept;
  /// What shaders can read of a buffer, for those that follow the streams.
  uint32_t meshStorageLimit() const noexcept { return m_meshStorageLimit; }

  /// QRhiBuffer::create(), false too when OpenGL had no memory for it: QRhi does
  /// not tell.
  static bool createMeshBuffer(QRhi& rhi, QRhiBuffer& buffer);

  /// Copies the streams into the buffers that replaced theirs, if there are any
  /// since the last call. To record outside of a pass, once the update batches
  /// given to uploadMeshStream() are submitted and before anything reads or
  /// writes the streams: every Scene Preprocessor does, first thing in its
  /// initial passes.
  void recordMeshStreamGrowth(RenderList& renderer, QRhiCommandBuffer& cb);

  /// Upload CPU bytes into a slab's stream. Thin wrapper around
  /// QRhiResourceUpdateBatch::uploadStaticBuffer at the slab's
  /// computed offset.
  void uploadMeshStream(
      QRhiResourceUpdateBatch& res, const MeshSlab& slab,
      MeshStream s, const void* data, uint32_t size) noexcept;

  /// While one is alive, uploadMeshStream calls that continue the previous
  /// one of the same stream are merged, and the merged runs go to the batch
  /// when it is destroyed. Every upload costs a staging allocation and a copy
  /// on every backend, and a freshly loaded scene writes its slabs back to
  /// back: Sponza is about a hundred primitives times seven streams.
  class MeshUploadBatch
  {
  public:
    //! A null registry makes this a no-op.
    explicit MeshUploadBatch(GpuResourceRegistry* r) noexcept
        : m_registry{r}
    {
      if(m_registry)
        ++m_registry->m_meshUploadBatchDepth;
    }
    ~MeshUploadBatch()
    {
      if(m_registry && --m_registry->m_meshUploadBatchDepth == 0)
        m_registry->flushMeshUploads();
    }
    MeshUploadBatch(const MeshUploadBatch&) = delete;
    MeshUploadBatch& operator=(const MeshUploadBatch&) = delete;

  private:
    GpuResourceRegistry* m_registry{};
  };

  /// Total bytes in use per stream (for the telemetry panel).
  uint32_t meshStreamUsedBytes(MeshStream s) const noexcept;
  uint32_t meshStreamFreeBytes(MeshStream s) const noexcept;

  // ─── Ray tracing: bottom-level structures of the mesh slabs ──────────
  //
  // One bottom level per slab, by stable id, made by the Scene Preprocessors
  // that have a ray tracing consumer (rt/RtSceneAccel.hpp, RtBlasCache). It
  // is here for the reason the slabs are: every preprocessor of the QRhi
  // shares it, and it survives the rebuild of a render list. It does not
  // exist until a preprocessor asks for it, and a slab that is freed takes
  // its bottom level with it.

  /// What the cache holds and has done; all zero, `exists` false, when there
  /// is none (always, without ray tracing support).
  struct RtSceneStats
  {
    bool exists{};
    //! Which cache this is: changes when the registry makes a new one.
    uint64_t generation{};
    uint64_t blasBuilds{};    //!< full builds queued so far
    uint64_t blasRefits{};    //!< refits queued so far
    uint64_t blasEvictions{}; //!< structures dropped or replaced so far
    uint64_t copies{};        //!< buffer copy regions recorded so far
    uint32_t blasCount{};     //!< structures alive
    uint64_t blasBytes{};     //!< their storage
    uint64_t stagingBytes{};  //!< the staging buffer of the builds
    uint64_t compactions{};      //!< structures replaced by their compacted copy
    uint64_t compactedFrom{};    //!< bytes they took before
    uint64_t compactedTo{};      //!< bytes they take now
    uint64_t deferredBuilds{};   //!< builds put off by the build budget, over all frames
    uint64_t refusedForMemory{}; //!< structures the memory budget had no room for
    uint32_t poolBlocks{};       //!< device allocations holding the structures
    uint64_t poolReserved{};     //!< their bytes
    uint64_t poolBlocksOpened{}; //!< ever
    uint64_t poolBlocksClosed{}; //!< ever
  };
  RtSceneStats rtSceneStats() const noexcept;

  /// The cache, null when no preprocessor ever needed it.
  RtBlasCache* rtBlasCache() const noexcept { return m_rtBlas; }
  /// The cache, made on first use for the device behind this registry's
  /// QRhi. Only in a build with ray tracing support.
  RtBlasCache& rtBlasCacheFor(const RtDevice& device);
  /// A preprocessor starts / stops building from the cache. When the last one
  /// stops because its consumer went away, the cache is emptied into
  /// @p retire and deleted. A null @p retire keeps it: the preprocessor is
  /// only being released with its render list, and the next one finds the
  /// structures built.
  void rtBlasCacheAddUser(const RtDevice& device);
  void rtBlasCacheRemoveUser(RtRetireQueue* retire);
  /// Empties and deletes the cache, whoever uses it.
  void rtDropBlasCache(RtRetireQueue& retire);

private:
  struct ArenaState
  {
    QRhiBuffer* buffer{};
    uint32_t slot_stride{0};   // bytes per slot (arena layout is a packed
                               // std430-compatible array of this stride)
    uint32_t slot_count{0};    // total slots (capacity_bytes = stride × count)
    QRhiBuffer::UsageFlags usage{};
    QRhiBuffer::Type type{QRhiBuffer::Dynamic};

    // LIFO stack of free slot indices. Push on free, pop on allocate.
    // O(1) alloc / free, no fragmentation (every slot is the same size).
    std::vector<uint32_t> free_slots;

    // Per-slot generation, indexed by slot_index. Sized to slot_count
    // at init() and bumped on every allocate()/free() to that slot.
    // Consumers check the stamped generation in their gpu_slot_ref via
    // isLive().
    std::vector<uint32_t> slot_generations;

    // Hash of the last bytes given for each slot, and the upload epoch they
    // were uploaded in: the GPU holds them while it is the arena's. Sized on
    // the first write.
    std::vector<uint64_t> slot_content;
    std::vector<uint32_t> slot_uploaded;
    uint32_t upload_epoch{1};
  };

  bool m_contentTracking{false};
  uint64_t m_contentSerial{0};
  uint64_t m_slotUploads{0};
  uint64_t m_meshGpuCopies{0};
  uint64_t m_meshUploads{0};
  uint64_t m_instanceGpuCopies{0};
  SceneWorkStats m_sceneWork{};

  std::array<ArenaState, (std::size_t)Arena::Count_> m_arenas{};

  //! One pool for every channel. See TextureChannelState and kMaxBuckets.
  TextureChannelState m_texturePool{};

  // Per-stream backing buffers, one QRhiBuffer per attribute. Allocation is not
  // per-stream: a single m_vertexSlots hands out vertex-unit slots that every
  // vertex stream interprets through its own stride, and m_indexSlots
  // hands out those of the indices, keeping byte offsets in lockstep for baseVertex.
  struct MeshStreamState
  {
    QRhiBuffer* buffer{};
    uint32_t capacity_bytes{};
    QRhiBuffer::UsageFlags usage{};
  };
  std::array<MeshStreamState, (std::size_t)MeshStream::Count_> m_meshStreams{};

  // Mesh uploads held back by a MeshUploadBatch: one contiguous run per
  // stream, and the batch it goes to.
  struct PendingMeshUpload
  {
    QRhiResourceUpdateBatch* batch{};
    QRhiBuffer* buffer{};
    uint32_t offset{};
    std::vector<std::byte> bytes;
  };
  std::array<PendingMeshUpload, (std::size_t)MeshStream::Count_> m_pendingMeshUploads{};
  int m_meshUploadBatchDepth{};
  void flushMeshUpload(MeshStream s) noexcept;
  void flushMeshUploads() noexcept;

  // The slots of the vertices, or those of the indices: one range at first, and
  // one more each time the buffers are replaced by larger ones. An
  // OffsetAllocator cannot grow, and the slots already given keep their offset.
  // The offset of a slot is that in the stream; its metadata belongs to the
  // allocator of its range.
  struct SlotRange
  {
    std::unique_ptr<OffsetAllocator::Allocator> allocator;
    uint32_t first{};
  };
  struct SlotPool
  {
    std::vector<SlotRange> ranges;
    uint32_t capacity{};
    // What it starts with, and never goes under.
    uint32_t start{};
    // The most a buffer copy can count.
    uint32_t limit{};
    // The capacity that could not be allocated, until slots are given back. A
    // mesh that changes all the time does so in each frame: not before retryFrame.
    uint32_t failed{0xFFFFFFFFu};
    int64_t retryFrame{};
    // When reclaimMeshMemory() looks whether smaller buffers would do, or -1.
    int64_t reclaimFrame{-1};
    uint32_t used{};
    bool warnedStorage{};

    void addRange(uint32_t slots);
    OffsetAllocator::Allocation allocate(uint32_t count) noexcept;
    SlotRange* rangeOf(const OffsetAllocator::Allocation& slot) noexcept;
    void free(const OffsetAllocator::Allocation& slot) noexcept;
    // No longer counted as used; free() comes after the grace.
    void released(const OffsetAllocator::Allocation& slot) noexcept;
    uint32_t freeSlots() const noexcept;
  };
  SlotPool m_vertexSlots;
  SlotPool m_indexSlots;

  struct MovedSlots
  {
    uint32_t from{}, to{}, count{};
  };
  // The buffers the streams were in, whose content the next ones have to
  // receive, oldest first. Until recordMeshStreamGrowth(), what is uploaded for a
  // slab goes to the oldest one that has it, at the place it had there.
  struct MeshStreamGrowth
  {
    MeshStream stream{};
    QRhiBuffer* from{};
    QRhiBuffer* to{};
    uint32_t bytes{};
    // Where the slabs went when they moved, by `to`. None: they did not.
    std::shared_ptr<const std::vector<MovedSlots>> moved;
  };
  std::vector<MeshStreamGrowth> m_meshStreamGrowths;

  // Copied, and still named by geometries published in that frame.
  struct ReplacedMeshBuffer
  {
    QRhiBuffer* buffer{};
    int64_t frame{};
  };
  std::vector<ReplacedMeshBuffer> m_replacedMeshBuffers;

  uint64_t m_meshStreamGeneration{};
  // What shaders can read of a buffer.
  uint32_t m_meshStorageLimit{};
  // SCORE_GFX_MESH_ARENA_MAX_BYTES, for the tests: more is not allocated.
  uint64_t m_meshMemoryLimit{};
  // Of the first mesh refused since the last claimMeshSlabs(), which says it,
  // unless the claimant's last meshes had one refused too.
  QString m_meshRefusal;
  ossia::hash_set<const void*> m_refusedClaimants;

  using MeshStreamBuffers = std::array<QRhiBuffer*, (std::size_t)MeshStream::Count_>;
  OffsetAllocator::Allocation allocateMeshSlots(
      SlotPool& pool, uint32_t count, const MeshDemand& demand) noexcept;
  bool growMeshStreams(SlotPool& pool, uint32_t count, const MeshDemand& demand) noexcept;
  void compactMeshStreams(SlotPool& pool);
  bool createMeshStreams(const SlotPool& pool, uint32_t slots, MeshStreamBuffers& out);
  void replaceMeshStreams(
      const SlotPool& pool, uint32_t slots, const MeshStreamBuffers& buffers,
      std::shared_ptr<const std::vector<MovedSlots>> moved);
  void releaseUnseenMeshSlabs(uint32_t current_frame, uint32_t grace) noexcept;
  void clearMeshStreams() noexcept;

  ossia::hash_map<uint64_t, MeshSlab> m_meshSlabs;
  ossia::hash_map<const void*, MeshSlabClaims> m_meshSlabClaims;

  // Slabs whose `released_frame` is set are waiting out the grace
  // period before their OffsetAllocator allocations return to the
  // free list. Prevents use-after-free when an in-flight draw still
  // references the old offset.
  struct PendingRelease
  {
    uint64_t stable_id{};
    uint32_t released_frame{};
    OffsetAllocator::Allocation vertex_slot{};
    OffsetAllocator::Allocation index_slot{};
  };
  std::vector<PendingRelease> m_pendingReleases;

  // The frame counter the stamps above come from is the render list's, which
  // starts at 0 again when the list is replaced (a resize) while the slabs
  // stay. Stamps of the previous count are brought to the new one: their
  // grace is served from now.
  void followFrameCounter(uint32_t current_frame) noexcept;
  uint32_t m_lastMeshFrame{};
  uint64_t m_lastSlabSerial{};

  QRhi* m_rhi{};

  // Null until a preprocessor with a ray tracing consumer asks for it.
  RtBlasCache* m_rtBlas{};
  uint64_t m_rtBlasGeneration{};
  void rtEvictBlas(uint64_t stable_id) noexcept;
  // The QRhi is alive: wait for the device and destroy the cache's objects.
  void rtDestroyBlasCache() noexcept;

  // Set by seedDefaults() after writing the default-MaterialGPU bytes
  // into Material arena slot 0. Idempotent guard so repeated calls are
  // free.
  bool m_defaults_seeded{false};
};

} // namespace score::gfx
