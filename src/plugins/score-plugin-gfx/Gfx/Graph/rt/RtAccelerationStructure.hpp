#pragma once
#include <Gfx/Graph/rt/RtAsPool.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <ossia/detail/small_vector.hpp>

#include <score_plugin_gfx_export.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * Acceleration structures, built on the device inside the frame's command
 * buffer (host builds are not used: the device feature is left off).
 *
 * Nothing here knows what the geometry is or how it is shaded. A bottom level
 * is built from triangles or from boxes whose data is at device addresses
 * (RtBuffer: QRhi buffers have none); a top level from a list of instances.
 *
 * Lifetime: these are handle bundles without destructors. An object that is
 * replaced or dropped goes to the RtRetireQueue with `lastUsedSlot`, which the
 * builder sets whenever it records a build of the object. A bottom level that
 * is only referenced by a top level built this frame is used by this frame
 * too: whoever owns it retires it with the slot of the last such frame.
 */

/// How a bottom level is going to be used.
struct RtBlasOptions
{
  /// false: built once, traced many times: prefer fast trace, and allow
  /// compaction (a later copy into a smaller structure, see
  /// RtAccelerationStructure::compacted). true: its vertices move: prefer a
  /// fast build and allow updating it in place (a refit).
  bool dynamic{false};
  /// The hit stages read the vertex positions of the triangle they hit
  /// (gl_HitTriangleVertexPositionsEXT, VK_KHR_ray_tracing_position_fetch).
  bool positionFetch{false};
  /// With `dynamic`: it is built again in full whenever it changes (its
  /// triangles change, not only their positions), never updated: allowing
  /// updates would cost memory and trace speed for nothing.
  bool rebuilt{false};
};

SCORE_PLUGIN_GFX_TEST_EXPORT
VkBuildAccelerationStructureFlagsKHR rtBlasBuildFlags(const RtBlasOptions& o) noexcept;
/// A top level is rebuilt every frame, never updated: a refit of moving
/// instances degrades it, and its build is small next to the trace.
SCORE_PLUGIN_GFX_TEST_EXPORT
VkBuildAccelerationStructureFlagsKHR rtTlasBuildFlags() noexcept;

/// Triangles at device addresses.
struct RtTriangles
{
  VkDeviceAddress vertices{0};
  VkFormat vertexFormat{VK_FORMAT_R32G32B32_SFLOAT};
  VkDeviceSize vertexStride{12};
  uint32_t vertexCount{0};

  /// 0 with VK_INDEX_TYPE_NONE_KHR: every three vertices are a triangle.
  VkDeviceAddress indices{0};
  VkIndexType indexType{VK_INDEX_TYPE_NONE_KHR};

  uint32_t triangleCount{0};
  /// Optional VkTransformMatrixKHR applied to the vertices at build time.
  VkDeviceAddress transform{0};
  /// false: the any-hit stage of the hit group runs on these triangles.
  bool opaque{true};
};

/// Boxes (VkAabbPositionsKHR, six floats) at a device address: procedural
/// geometry, whose shape the intersection stage of the hit group decides.
struct RtAabbs
{
  VkDeviceAddress data{0};
  VkDeviceSize stride{24};
  uint32_t count{0};
  bool opaque{true};
};

/// The geometries of one bottom level: triangles or boxes, not both (a
/// bottom level has one geometry type).
struct RtBlasGeometry
{
  std::vector<RtTriangles> triangles;
  std::vector<RtAabbs> aabbs;
};

/// @p geometry as the structs a build takes, with the primitive count of
/// each. Empty with @p error set when it cannot be built: no geometry, both
/// kinds, a zero address or count, a stride the device refuses.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<VkAccelerationStructureGeometryKHR> rtBlasGeometries(
    const RtBlasGeometry& geometry, std::vector<uint32_t>& primitiveCounts,
    std::string* error = nullptr);

/// One instance of a bottom level in a top level.
struct RtInstance;
/// How many of @p instances have each shader binding table offset, indexed
/// by the offset (offsets above 4095 are counted with 4095: a table that
/// large is not a few classes of material).
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<uint32_t> rtInstancesPerSbtOffset(std::span<const RtInstance> instances);

/// The largest value of RtInstance::customIndex and RtInstance::sbtOffset: an
/// instance has 24 bits for each. What is given one that does not fit refuses
/// it (RtTlas::update) instead of addressing another draw or hit group.
inline constexpr uint32_t rtMaxInstanceField = 0x00FFFFFFu;

struct RtInstance
{
  /// Object to world, three rows of four: row-major, translation in the last
  /// column.
  float transform[3][4]{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  /// gl_InstanceCustomIndexEXT, 24 bits.
  uint32_t customIndex{0};
  /// Tested against the mask a ray is traced with.
  uint8_t mask{0xFF};
  /// Added to the ray type to find the record of the shader binding table:
  /// hit group index times the number of ray types, 24 bits.
  uint32_t sbtOffset{0};
  /// VK_GEOMETRY_INSTANCE_* bits.
  VkGeometryInstanceFlagsKHR flags{0};
  VkDeviceAddress blas{0};
};

SCORE_PLUGIN_GFX_TEST_EXPORT
VkAccelerationStructureInstanceKHR rtInstance(const RtInstance& i) noexcept;

/// @p value rounded up to a multiple of @p alignment (0 and 1: unchanged).
constexpr VkDeviceSize rtAlignUp(VkDeviceSize value, VkDeviceSize alignment) noexcept
{
  return alignment > 1 ? (value + alignment - 1) / alignment * alignment : value;
}

/**
 * @brief When a buffer that is kept from frame to frame and grown on demand
 * is replaced by a smaller one.
 *
 * Such a buffer is sized by its heaviest frame (the load of a scene) and
 * would stay that large for a steady state that needs a fraction of it. The
 * largest need of each window of kFrames uses is looked at: when it is under
 * a quarter of the buffer, the buffer is replaced by one of one and a half
 * times that need. The window is longer than the period at which refitted
 * bottom levels are built again in full (twice kRtRefitsBeforeRebuild at
 * most), so that those heavier frames are in every window and the buffer
 * does not shrink below what they need; buffers under kMinBytes are left
 * alone.
 */
struct RtShrinkWindow
{
  static constexpr uint32_t kFrames = 256;
  static constexpr VkDeviceSize kFraction = 4;
  static constexpr VkDeviceSize kMinBytes = VkDeviceSize(1) << 20;

  VkDeviceSize most{0};
  uint32_t frames{0};

  /// One more use, that needs @p needed bytes of a buffer of @p size. The
  /// size to replace the buffer with, 0 to keep it.
  constexpr VkDeviceSize note(VkDeviceSize size, VkDeviceSize needed) noexcept
  {
    most = most > needed ? most : needed;
    if(++frames < kFrames)
      return 0;
    const VkDeviceSize peak = most;
    reset();
    if(size <= kMinBytes || peak >= size / kFraction)
      return 0;
    return peak + peak / 2;
  }
  constexpr void reset() noexcept
  {
    most = 0;
    frames = 0;
  }
};

struct RtAccelerationStructure
{
  VkAccelerationStructureKHR handle{VK_NULL_HANDLE};
  /// Its storage: a buffer of its own, or, made from a pool, a range of one
  /// of the pool's buffers (the pool is kept alive until the range is given
  /// back, in destroy()).
  RtBuffer storage;
  std::shared_ptr<RtAsPool> pool;
  RtAsPool::Range pooled;
  /// What an instance refers to (bottom level).
  VkDeviceAddress address{0};
  VkAccelerationStructureTypeKHR type{VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
  VkBuildAccelerationStructureFlagsKHR flags{0};

  VkDeviceSize size{0};
  VkDeviceSize buildScratchSize{0};
  VkDeviceSize updateScratchSize{0};
  /// The primitive count of each geometry it was sized for: a build may have
  /// fewer, an update must have as many as the last build. `lastBuilt` is
  /// those of the last build that was recorded; one that is only queued does
  /// not count.
  std::vector<uint32_t> capacity;
  std::vector<uint32_t> lastBuilt;
  /// The batch of builds a build of it is queued in
  /// (RtAccelerationStructureBuilder), 0 when it never was: one build of a
  /// structure per batch.
  uint64_t queuedBatch{0};

  /// A build of it has been recorded. Not yet true: nothing may trace it.
  bool built{false};
  /// It is the compacted copy of a structure that was built with
  /// ALLOW_COMPACTION (createCompacted): as small as the device can make it.
  bool compacted{false};
  /// Slot of the last frame a build of it was recorded in.
  int lastUsedSlot{RtRetireQueue::NoSlot};

  explicit operator bool() const noexcept { return handle != VK_NULL_HANDLE; }

  /// Creates the structure and its storage, sized for @p maxPrimitiveCounts
  /// primitives of each of @p geometries. Nothing is built. Empty, with
  /// nothing left allocated, on failure.
  ///
  /// @param sizeLimit the storage it may take. A structure that would take
  ///        more is not made: empty, with @p overLimit set and no error, and
  ///        nothing was allocated to find out (the device is asked the size
  ///        first).
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtAccelerationStructure create(
      const RtDevice& d, VkAccelerationStructureTypeKHR type,
      VkBuildAccelerationStructureFlagsKHR flags,
      std::span<const VkAccelerationStructureGeometryKHR> geometries,
      std::span<const uint32_t> maxPrimitiveCounts, std::string* error = nullptr,
      const std::shared_ptr<RtAsPool>& pool = {},
      VkDeviceSize sizeLimit = ~VkDeviceSize(0), bool* overLimit = nullptr);

  /// A bottom level sized for @p geometry; with @p pool, in a range of one
  /// of its buffers instead of a buffer of its own. @p sizeLimit,
  /// @p overLimit: see create().
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtAccelerationStructure createBlas(
      const RtDevice& d, const RtBlasGeometry& geometry, const RtBlasOptions& options,
      std::string* error = nullptr, const std::shared_ptr<RtAsPool>& pool = {},
      VkDeviceSize sizeLimit = ~VkDeviceSize(0), bool* overLimit = nullptr);

  /// An empty structure of @p size bytes for the compacted copy of
  /// @p source (vkCmdCopyAccelerationStructureKHR, COMPACT), @p size being
  /// what the device answered for it
  /// (VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR). It takes the
  /// place of @p source once the copy is recorded: same primitive counts,
  /// another address.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtAccelerationStructure createCompacted(
      const RtDevice& d, const RtAccelerationStructure& source, VkDeviceSize size,
      std::string* error = nullptr, const std::shared_ptr<RtAsPool>& pool = {});

  /// Immediate; see RtBuffer::destroy.
  SCORE_PLUGIN_GFX_TEST_EXPORT bool destroy(const RtDevice& d);
};

/**
 * @brief The builds of one frame.
 *
 * Builds are queued, then recorded together: every bottom level in one
 * vkCmdBuildAccelerationStructuresKHR, a barrier, every top level in another,
 * and a barrier that makes them visible to what traces. Each build has its
 * own range of one scratch buffer, at a multiple of
 * minAccelerationStructureScratchOffsetAlignment. The scratch buffer is kept
 * from frame to frame, replaced by a larger one when needed, and by a
 * smaller one when it has been much too large for a while (RtShrinkWindow).
 */
class RtAccelerationStructureBuilder
{
public:
  /// Queues a build of @p as from @p geometry, or with @p update a refit
  /// (the structure must have been created with RtBlasOptions::dynamic and
  /// built before, with the same primitive counts). @p as must stay where it
  /// is until record(); the buffers @p geometry points at until the frame has
  /// completed. Refused for a structure that is already queued in this
  /// batch: the builds of a batch run in one command, and no two of them may
  /// write the same structure.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  bool addBlas(
      RtAccelerationStructure& as, const RtBlasGeometry& geometry, bool update = false,
      std::string* error = nullptr);

  /// Queues a build of the top level @p as from @p count
  /// VkAccelerationStructureInstanceKHR at @p instances.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  bool addTlas(
      RtAccelerationStructure& as, VkDeviceAddress instances, uint32_t count,
      std::string* error = nullptr);

  bool empty() const noexcept { return m_builds.empty() && m_topBuilds.empty(); }

  /// Forgets what was queued, when it cannot be recorded after all: the
  /// structures are as they were before they were queued.
  void discard() noexcept
  {
    m_builds.clear();
    m_topBuilds.clear();
    m_batch = 0;
  }

  /**
   * Records what was queued, between rtBeginNative and rtEndNative, and
   * empties the queue.
   * @param readers the pipeline stages that will read the top levels:
   *        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR for a ray tracing
   *        pipeline, the compute / fragment stage for ray queries.
   * False, with nothing recorded, when the scratch buffer cannot be made.
   */
  SCORE_PLUGIN_GFX_TEST_EXPORT
  bool record(
      const RtDevice& d, const RtFrameCommands& cmd, RtRetireQueue& retire,
      VkPipelineStageFlags readers = VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
      std::string* error = nullptr);

  /// The scratch buffer goes to the retire queue.
  SCORE_PLUGIN_GFX_TEST_EXPORT void release(RtRetireQueue& retire);

  VkDeviceSize scratchSize() const noexcept { return m_scratch.size; }

  /// Where each of @p sizes starts in a scratch buffer whose address is a
  /// multiple of @p alignment, each start being one too; the total is
  /// appended as the last element.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static std::vector<VkDeviceSize>
  scratchOffsets(std::span<const VkDeviceSize> sizes, VkDeviceSize alignment);

private:
  // A structure of a scene has one geometry: one of each stays in the Build.
  struct Build
  {
    RtAccelerationStructure* as{};
    bool update{false};
    ossia::small_vector<VkAccelerationStructureGeometryKHR, 1> geometries;
    ossia::small_vector<VkAccelerationStructureBuildRangeInfoKHR, 1> ranges;
  };
  // Bottom levels and top levels, each in the order they were queued: the
  // bottom levels are recorded first.
  std::vector<Build> m_builds;
  std::vector<Build> m_topBuilds;
  // Which batch what is queued belongs to: a number no other batch of the
  // process has, 0 while nothing is queued.
  uint64_t m_batch{0};
  bool queue(RtAccelerationStructure& as, std::string* error);
  // What one vkCmdBuildAccelerationStructuresKHR takes, kept from frame to
  // frame.
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> m_infos;
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> m_ranges;
  RtBuffer m_scratch;
  int m_scratchSlot{RtRetireQueue::NoSlot};
  RtShrinkWindow m_scratchWindow;
};

/**
 * @brief A top level rebuilt every frame from a list of instances.
 *
 * The instances are written to a host-visible buffer, one per frame slot: the
 * build of the previous frame may still be reading the other one. The
 * structure itself is rebuilt in place (commands of successive frames run in
 * order on the queue) and replaced by a larger one when the instance count
 * outgrows it.
 */
class RtTlas
{
public:
  /// Writes @p instances and queues the build in @p builder; the structure
  /// is usable once builder.record() has run in this frame.
  ///
  /// @p tail more instances follow them, which the caller writes itself:
  /// VkAccelerationStructureInstanceKHR records copied on the GPU to
  /// tailOffset() of tailBuffer() (instances whose transforms exist on the
  /// GPU only), after this call and before builder.record(), with a barrier
  /// from the copy to the build. Their indices in the structure start at
  /// instances.size().
  ///
  /// False with @p error set, and nothing queued, for an instance whose
  /// customIndex or sbtOffset does not fit in 24 bits (rtMaxInstanceField).
  SCORE_PLUGIN_GFX_TEST_EXPORT
  bool update(
      const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtInstance> instances,
      RtAccelerationStructureBuilder& builder, RtRetireQueue& retire,
      std::string* error = nullptr, uint32_t tail = 0);

  /// Where the tail of the last update() goes: this frame slot's instance
  /// buffer and the byte offset of its first tail record.
  VkBuffer tailBuffer() const noexcept { return m_tailBuffer; }
  VkDeviceSize tailOffset() const noexcept { return m_tailOffset; }

  /// rtInstancesPerSbtOffset of the instances of the last update() that
  /// succeeded (the tail is not in it), counted while they were written: who
  /// needs the counts (rtHitStageUse) does not walk the instances again.
  std::span<const uint32_t> instancesPerSbtOffset() const noexcept { return m_perSbtOffset; }

  SCORE_PLUGIN_GFX_TEST_EXPORT void release(RtRetireQueue& retire);

  VkAccelerationStructureKHR handle() const noexcept { return m_as.handle; }
  /// Which Vulkan object handle() is: another number, never 0, each time the
  /// structure is replaced, whatever value the device gives the new handle
  /// (RtBinding::identity). 0 without a structure.
  uint64_t identity() const noexcept { return m_as ? m_identity : 0; }
  /// A frame recorded in @p slot traces the structure without building it:
  /// it is not destroyed before that slot comes round again.
  void markUsed(int slot) noexcept
  {
    if(m_as)
      m_as.lastUsedSlot = slot;
  }
  const RtAccelerationStructure& structure() const noexcept { return m_as; }
  uint32_t capacity() const noexcept { return m_capacity; }

  /// How many instances a structure that must hold @p count is sized for,
  /// given the current @p capacity: unchanged while it fits, otherwise at
  /// least doubled, and never less than 16. Not grown past @p limit, the
  /// most instances the device takes (0: not known), while @p count is
  /// within it.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static uint32_t
  grownCapacity(uint32_t capacity, uint32_t count, uint64_t limit = 0) noexcept;

private:
  RtAccelerationStructure m_as;
  static constexpr int MaxSlots = 4;
  std::array<RtBuffer, MaxSlots> m_instances;
  std::array<uint32_t, MaxSlots> m_instanceCapacity{};
  uint32_t m_capacity{0};
  VkBuffer m_tailBuffer{VK_NULL_HANDLE};
  VkDeviceSize m_tailOffset{0};
  std::vector<uint32_t> m_perSbtOffset;
  uint64_t m_identity{0};
};
}

#endif
