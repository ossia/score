#pragma once
#include <Gfx/Graph/SceneTlasRequest.hpp>
#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <ossia/detail/hash_map.hpp>

#include <score_plugin_gfx_export.h>

#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * The acceleration structures of a scene, as the Scene Preprocessor builds
 * them for the nodes that ask (SceneTlasRequest.hpp):
 *
 *  - one bottom level per mesh, kept in RtBlasCache, which belongs to the
 *    GpuResourceRegistry like the mesh slabs it is built from: shared by every
 *    preprocessor of the registry's QRhi, and kept when a render list is
 *    rebuilt;
 *  - one top level per preprocessor and per profile of request (RtSceneTlas),
 *    with one instance per draw.
 */

/**
 * @brief What a geometry carries about a top level structure
 * (ossia::geometry::auxiliary_acceleration_structure::handle).
 *
 * The struct stays where it is for as long as its producer publishes it; the
 * Vulkan object behind `handle` is rebuilt in place and sometimes replaced.
 *
 * A consumer may use `handle` only in a frame where `usableFrame` is its
 * RenderList::frame: the producer has then recorded, earlier in this frame's
 * command buffer, whatever the structure needed, and counts this frame's slot
 * as one that uses it, so that it is not destroyed under the consumer. In any
 * other frame the consumer does not trace.
 */
struct RtPublishedTlas
{
  VkAccelerationStructureKHR handle{VK_NULL_HANDLE};
  //! RenderList::frame of the last frame the structure was made usable in.
  int64_t usableFrame{-1};
  uint32_t instanceCount{0};
  //! How many of the instances have each shader binding table offset (hit
  //! group x ray type count), indexed by that offset: what says which of a
  //! consumer's hit stages the scene runs, and how unevenly
  //! (rtHitStageUse).
  std::vector<uint32_t> instancesPerSbtOffset;
  //! Draws whose bottom level is not built yet: the frame's build budget was
  //! spent (RtSceneBudget), and they are built in the next frames. Their
  //! instances are in the structure, inactive: no ray meets them. sceneSerial
  //! moves in every frame that builds some, so a renderer that accumulates
  //! restarts until the scene is whole.
  uint32_t pending{0};
  //! Draws left out because the memory budget is spent.
  uint32_t overBudget{0};
  //! Changes when `handle` becomes another Vulkan object.
  uint64_t generation{0};
  //! The stages the last build was made visible to.
  VkPipelineStageFlags readers{0};
  //! How many times the structure was built. For tests and diagnostics.
  uint64_t builds{0};
  //! Moves in every frame in which what a picture of the scene depends on
  //! changed, as far as the publisher can tell: the scene's content (draws,
  //! transforms, materials, lights, environment) or its cameras. A consumer
  //! that accumulates over frames restarts when it differs from the value it
  //! saw in its previous frame.
  uint64_t sceneSerial{0};
  //! Which Vulkan object `handle` is (RtBinding::identity): unlike the handle
  //! value, which a device gives again to a new structure once the old one is
  //! destroyed, never the same for two structures. 0 without a structure.
  uint64_t identity{0};
};

/// One mesh of the scene as the bottom level cache needs it: where its
/// positions and indices are in the registry's mesh arena.
struct RtSceneMesh
{
  uint64_t stable_id{};
  uint32_t base_vertex{};  //!< first vertex in the position stream
  uint32_t first_index{};  //!< first index in the index stream
  uint32_t vertex_count{};
  uint32_t index_count{};
  //! What tells the content of the arena apart from another at the same place, or
  //! 0: the mesh can move in the arena without being built again.
  uint64_t serial{};
  //! The positions (the indices) are copied into the arena on the GPU every
  //! frame from a buffer something else writes, and nothing says when they
  //! change.
  bool gpu_positions{};
  bool gpu_indices{};
  //! For such a mesh: the arena was written in this frame. Its bottom level
  //! is refitted (rebuilt, when the indices are on the GPU too) in the frames
  //! where this is set, and left alone in the others.
  bool rewritten{};
  //! The positions are not the arena's: they are in this buffer (vec4 per
  //! vertex, `base_vertex` the first), written on the GPU; `rewritten` says
  //! when. A skinned mesh in its pose: `stable_id` is then the caller's key
  //! for that pose of the mesh, which the caller evicts.
  QRhiBuffer* positions{};
};

/**
 * How many times a bottom level is refitted before it is built again in
 * full.
 *
 * A refit moves the boxes of the hierarchy the last build made and keeps its
 * shape: the further the vertices travel from where they were at that build,
 * the more the boxes overlap and the more each ray costs, without bound. The
 * positions exist on the GPU only, so how far they went cannot be measured
 * here; what is done instead is the usual practice for deforming meshes
 * whose motion is not known: refit most frames, and rebuild every so many
 * refits, the rebuilds of the meshes being spread over frames. 64: at 60 frames per second a mesh is built again about once a
 * second, which bounds the decay to a second of motion, and one build of a
 * mesh every 64 frames adds a few percent to what its refits cost.
 */
inline constexpr uint32_t kRtRefitsBeforeRebuild = 64;

/// The refits a bottom level gets before its first rebuild: between
/// kRtRefitsBeforeRebuild and twice that, depending on @p stable_id, so that
/// meshes that appear in the same frame are not all rebuilt in the same
/// frame later. After that first one, every kRtRefitsBeforeRebuild refits.
SCORE_PLUGIN_GFX_TEST_EXPORT uint32_t rtRefitsBeforeFirstRebuild(uint64_t stable_id) noexcept;

/// How many times the compaction of a bottom level is tried again when the
/// device does not go through with it (no memory for the copy, no query
/// pool), before the structure is left as it is.
inline constexpr uint32_t kRtCompactionAttempts = 3;

/// Once the bottom levels take more than half of RtSceneBudget::memoryBytes,
/// structures down to this fraction of RtSceneBudget::compactionMinBytes are
/// compacted too: the saving of one small structure is not worth a copy, but
/// a scene made of thousands of them is otherwise never compacted, and runs
/// out of budget at about twice the size it needs.
inline constexpr uint64_t kRtPressureCompactionDivisor = 16;

/// The size from which a bottom level that is built once is compacted, when
/// the bottom levels take @p bytesInUse.
constexpr uint64_t
rtCompactionMinBytes(const RtSceneBudget& budget, uint64_t bytesInUse) noexcept
{
  return bytesInUse > budget.memoryBytes / 2
             ? budget.compactionMinBytes / kRtPressureCompactionDivisor
             : budget.compactionMinBytes;
}

/**
 * @brief The bottom levels of the meshes in a registry's mesh arena, by
 * stable id.
 *
 * QRhi buffers have no device address, so the positions and indices of a mesh
 * that needs a build are first copied, on the GPU, from the arena into a
 * staging buffer that has one. The bottom levels are built with position
 * fetch, hence keep their own copy of the positions: the staging buffer is
 * free again once the frame's builds have run, and the next frame reuses it.
 *
 *  - a mesh whose data was uploaded from the CPU is built once, for tracing;
 *  - a mesh whose positions are copied into the arena on the GPU is built
 *    for updating and refitted in the frames where the copy was made (every
 *    frame, when its producer does not say when it writes), and built again
 *    in full every kRtRefitsBeforeRebuild refits; when its indices are too,
 *    it is rebuilt in those frames, and is not made updatable.
 *
 * An entry is replaced when its mesh moved in the arena or changed counts,
 * and dropped when the registry frees the mesh's slab (evict()).
 *
 * Memory: the structures are ranges of a few large buffers (RtAsPool), not
 * one device allocation each. A structure that is built once is compacted a
 * frame or two later (the device says how small it can be, a copy is made
 * into a structure of that size, the first one is retired): its address
 * changes then, and epoch() says so. RtSceneBudget bounds the memory, one
 * total for the caches of all the outputs of the process
 * (RtSceneMemoryShare), and the triangles built per frame.
 *
 * The cache outlives render lists but not the QRhi: it keeps the device it
 * was made for. Objects it lets go of are handed to the retire queue of the
 * render list that is recording, or destroyed at once with the device idle.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtBlasCache
{
public:
  explicit RtBlasCache(const RtDevice& device);
  ~RtBlasCache();
  RtBlasCache(const RtBlasCache&) = delete;
  RtBlasCache& operator=(const RtBlasCache&) = delete;

  const RtDevice& device() const noexcept { return m_device; }

  /**
   * Makes sure every mesh of @p meshes has a bottom level that is current
   * for frame @p frame, and gives their addresses in @p addresses (0 for a
   * mesh without triangles, or whose structure could not be made or is
   * neither built nor queued in @p builder).
   *
   * Between rtBeginNative and rtEndNative, before builder.record(): records
   * the copies into the staging buffer and queues the builds in @p builder.
   * A mesh listed several times, or already brought up to date in this frame
   * by another caller, is built once.
   *
   * @param positions, indices the arena's position and index streams.
   * @return false with @p error set when the device refuses; nothing of what
   *         was queued may then be recorded.
   */
  bool prepare(
      std::span<const RtSceneMesh> meshes, QRhiBuffer& positions, QRhiBuffer& indices,
      const RtFrameCommands& cmd, RtAccelerationStructureBuilder& builder,
      RtRetireQueue& retire, int64_t frame, std::vector<VkDeviceAddress>& addresses,
      std::string* error = nullptr);

  /// What the last prepare() left for later, among the meshes it was given.
  struct Deferred
  {
    uint32_t pending{};    //!< entries of the list over the frame's build budget
    uint32_t overBudget{}; //!< entries the memory budget has no room for
    uint32_t built{};      //!< bottom levels it queued a full build of
  };
  Deferred deferred() const noexcept { return m_deferred; }

  /// The limit on the bottom levels of the process, for this device.
  uint64_t memoryLimit() const noexcept;
  /// What those of this cache take of it.
  uint64_t memoryBytes() const noexcept { return m_memory.bytes(); }
  /// Under the limit, the device had too little memory left for a mesh.
  bool heapFull() const noexcept { return m_heapFullAt.has_value(); }

  /// Something is left to do in a frame where the scene did not change: a
  /// build that was put off, a compaction in flight, room that appeared for
  /// a mesh the memory budget had refused.
  bool wantsWork() const noexcept;

  /// The registry freed the slab of @p stable_id: its bottom level goes, at
  /// the next call that has a retire queue.
  void evict(uint64_t stable_id) noexcept;

  /// Everything goes to @p retire; the cache is empty afterwards.
  void retireAll(RtRetireQueue& retire);
  /// Everything is destroyed now: only with the device idle
  /// (QRhi::finish()).
  void destroyAll();

  bool empty() const noexcept;

  /// Changes when an entry is added, replaced or dropped: a top level built
  /// before that may refer to a bottom level that is gone.
  uint64_t epoch() const noexcept { return m_epoch; }

  struct Stats
  {
    uint64_t builds{};    //!< full builds queued
    uint64_t refits{};    //!< updates queued
    uint64_t evictions{}; //!< entries dropped or replaced
    uint64_t copies{};    //!< vkCmdCopyBuffer regions recorded
    uint32_t count{};     //!< bottom levels alive
    uint64_t bytes{};     //!< their storage
    uint64_t stagingBytes{};
    uint64_t compactions{};       //!< structures replaced by their compacted copy
    uint64_t compactedFrom{};     //!< bytes those structures took
    uint64_t compactedTo{};       //!< bytes their copies take
    uint64_t deferredBuilds{};    //!< builds put off by the build budget, summed over frames
    uint64_t refusedForMemory{};  //!< structures not made for lack of budget
    //! Among `builds`: refitted structures built again in full
    //! (kRtRefitsBeforeRebuild).
    uint64_t rebuilds{};
    RtAsPool::Stats pool;         //!< the buffers the structures are in
  };
  Stats stats() const noexcept;

  /// How many preprocessors build from this cache; see
  /// GpuResourceRegistry::rtBlasCacheRemoveUser.
  int users{0};

private:
  struct Stamp
  {
    uint64_t serial{};
    uint32_t base_vertex{}, first_index{}, vertex_count{}, index_count{};
    // 0: built once; 1: refitted when rewritten; 2: rebuilt when rewritten.
    int kind{};
    bool operator==(const Stamp&) const noexcept = default;
  };
  static constexpr uint64_t kNotRefused = ~uint64_t(0);
  struct Entry
  {
    Stamp stamp;
    RtAccelerationStructure as;
    RtBlasGeometry geometry;
    // The frame the structure was last built or refitted in.
    int64_t currentFrame{-1};
    // The builder that build or refit was queued in. A structure that is not
    // built yet is built by whoever records its build: a caller that finds
    // one queued in another builder in this frame is looking at a build
    // that was given up (that caller ran, and did not record), and queues it
    // itself.
    const RtAccelerationStructureBuilder* queuedIn{};
    // Built once, large enough, not compacted yet: waits for a place in a
    // batch of compactions.
    bool wantsCompaction{};
    // Built once and under the size worth compacting for itself: compacted
    // when the memory budget is half spent (rtCompactionMinBytes).
    bool smallUncompacted{};
    // Compactions of it that did not go through.
    uint8_t compactionTries{};
    // Refits left before it is built again in full.
    uint32_t refitsLeft{};
    // Which structure `as` is, among those the entry had: a handle value
    // comes back after a structure is destroyed.
    uint64_t serial{};
    // The memory budget had no room for it when m_roomSerial was this
    // (kNotRefused: it was not refused): tried again once room appeared.
    uint64_t refusedAt{kNotRefused};
  };
  // A query pool the device writes compacted sizes into.
  struct QueryPool
  {
    VkQueryPool pool{VK_NULL_HANDLE};
    explicit operator bool() const noexcept { return pool != VK_NULL_HANDLE; }
    bool destroy(const RtDevice& d)
    {
      if(pool != VK_NULL_HANDLE && d.dev != VK_NULL_HANDLE && d.vk.DestroyQueryPool)
        d.vk.DestroyQueryPool(d.dev, pool, nullptr);
      pool = VK_NULL_HANDLE;
      return true;
    }
  };

  void dropEntry(Entry& e);
  void flushDropped(RtRetireQueue& retire);
  void compact(const RtFrameCommands& cmd, int64_t frame, const RtSceneBudget& budget);
  void retryCompaction(Entry& e) noexcept;
  void roomAppeared() noexcept;
  bool underMemoryPressure() const noexcept;
  void setRefused(Entry& e) noexcept;
  void clearRefused(Entry& e) noexcept;

  RtDevice m_device;
  // Entries do not move: a queued build points at its structure.
  ossia::hash_map<uint64_t, std::unique_ptr<Entry>> m_entries;
  // Structures let go of while no retire queue was at hand.
  std::vector<RtAccelerationStructure> m_dropped;

  RtBuffer m_staging;
  int m_stagingSlot{RtRetireQueue::NoSlot};
  RtShrinkWindow m_stagingWindow;

  std::shared_ptr<RtAsPool> m_pool;
  RtSceneMemoryShare m_memory; // storage of the structures of m_entries
  // RtSceneBudget::memoryBytes when it is not set: what the device allows.
  uint64_t m_deviceLimit{kRtSceneMemoryMin};
  // The driver had too little memory left for a mesh, at that time: there is
  // no telling when it has more, the refused meshes are tried again now and
  // then.
  std::optional<std::chrono::steady_clock::time_point> m_heapFullAt;

  // Moves whenever there is more room under the memory budget than before:
  // the bottom levels of the process take less (a structure dropped, or
  // replaced by its compacted copy, here or in another output), or the
  // budget went up.
  uint64_t m_roomSerial{0};
  // The entries the memory budget refused, and those among them that were
  // refused before m_roomSerial last moved: not tried again yet.
  uint32_t m_refused{0};
  uint32_t m_refusedStale{0};
  // The frames wantsWork() still reports that room appeared in: every
  // caller gets one in which to try its refused meshes again, and an entry
  // nobody lists any more does not keep the callers at work.
  uint32_t m_roomFrames{0};

  // Compactions in flight: the structures whose compacted size was asked
  // for in frame m_batchFrame, in the order of their queries.
  struct Compaction
  {
    uint64_t stable_id{};
    VkAccelerationStructureKHR handle{VK_NULL_HANDLE};
    uint64_t serial{};
  };
  QueryPool m_queries;
  int m_queriesSlot{RtRetireQueue::NoSlot};
  std::vector<Compaction> m_batch;
  int64_t m_batchFrame{-1};
  uint32_t m_waitingCompaction{0};
  uint32_t m_smallUncompacted{0};
  uint64_t m_nextSerial{1};

  // What one prepare() works with, kept from frame to frame: the builds and
  // refits of the frame, the entry of each mesh it was given, and the copy
  // regions of the staging buffer.
  struct Work
  {
    Entry* entry{};
    const RtSceneMesh* mesh{};
    bool refit{};
    // A refitted structure built again in full.
    bool rebuild{};
    VkDeviceSize positions{};
    VkDeviceSize indices{};
  };
  // A buffer some meshes name for their positions, and its regions in
  // m_ownRegions.
  struct OwnPositions
  {
    QRhiBuffer* source{};
    VkBuffer native{VK_NULL_HANDLE};
    uint32_t first{};
    uint32_t count{};
  };
  std::vector<Work> m_work;
  std::vector<Entry*> m_resolved;
  std::vector<OwnPositions> m_ownPositions;
  std::vector<VkBufferCopy> m_ownRegions;
  std::vector<VkBufferCopy> m_positionRegions;
  std::vector<VkBufferCopy> m_indexRegions;

  // The frame the build budget is counted for, and what was spent of it.
  int64_t m_budgetFrame{-1};
  uint64_t m_memoryBudget{0};
  uint64_t m_budgetTriangles{0};
  uint32_t m_budgetBuilds{0};
  Deferred m_deferred;
  // The builds every prepare() of the frame m_budgetFrame put off, and those
  // of the frame before it: the cache serves several callers, each of which
  // asks wantsWork() before its own prepare() of a frame, and what one of
  // them left for later is not the last call's to forget.
  uint32_t m_pendingThisFrame{0};
  uint32_t m_pendingLastFrame{0};

  int64_t m_lastFrame{-1};
  uint64_t m_epoch{1};
  Stats m_stats;
};

/// A run of instances of a top level that are written on the GPU: how many,
/// and the shader binding table offset they all have.
struct RtInstanceRun
{
  uint32_t count{0};
  uint32_t sbtOffset{0};
};

/**
 * @brief The top level of one preprocessor for one profile of request.
 */
struct RtSceneTlas
{
  uint64_t profile{0};
  RtTlas tlas;
  std::shared_ptr<RtPublishedTlas> published{std::make_shared<RtPublishedTlas>()};
  //! Slot of the last frame the structure was built or declared usable in.
  int lastUsedSlot{RtRetireQueue::NoSlot};

  /// Builds the structure from @p instances (queued in @p builder: usable
  /// once builder.record() has run).
  ///
  /// @p tail the instances that follow them, in runs that share a shader
  /// binding table offset: their records are the caller's to copy to
  /// tlas.tailBuffer() / tailOffset() before builder.record() (RtTlas::update).
  ///
  /// False with @p error set for an instance or a run whose shader binding
  /// table offset, or an instance whose custom index, does not fit in 24 bits.
  bool build(
      const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtInstance> instances,
      RtAccelerationStructureBuilder& builder, RtRetireQueue& retire,
      std::string* error = nullptr, std::span<const RtInstanceRun> tail = {});

  /// After builder.record(), or in a frame that needed no build: the
  /// consumers of frame @p frame, recorded in @p slot, may trace it.
  void publish(int64_t frame, int slot, VkPipelineStageFlags readers) noexcept;

  /// Nothing may trace it until the next build.
  void unpublish() noexcept;

  void release(RtRetireQueue& retire);

private:
  bool m_built{false};
};
}

#endif
