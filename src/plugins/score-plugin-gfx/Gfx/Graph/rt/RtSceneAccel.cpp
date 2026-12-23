#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#include <Gfx/Graph/rt/RtError.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <Gfx/Graph/SceneTlasRequest.hpp>

#include <QtGlobal>

#include <algorithm>
#include <array>

namespace score::gfx
{

// The instance flags travel as plain numbers where Vulkan is not included.
static_assert(
    SceneRtInstanceFlag::FacingCullDisable
    == VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR);
static_assert(
    SceneRtInstanceFlag::FlipFacing == VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR);
static_assert(SceneRtInstanceFlag::ForceOpaque == VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR);
static_assert(
    SceneRtInstanceFlag::ForceNoOpaque == VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR);
static_assert(
    SceneTlasRequest{}.reader_stages == VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);

namespace
{
using rtdetail::setError;

// Positions are vec3 in 16-byte slots, indices 32-bit: the arena's layout
// (GpuResourceRegistry::kMeshStride).
constexpr VkDeviceSize kPositionStride = 16;
constexpr VkDeviceSize kIndexStride = 4;

// How long meshes refused because the driver had too little memory left wait.
constexpr std::chrono::seconds kHeapFullRetry{2};
}

uint32_t rtRefitsBeforeFirstRebuild(uint64_t stable_id) noexcept
{
  // The finalizer of splitmix64: ids that differ by one land far apart.
  uint64_t x = stable_id;
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return kRtRefitsBeforeRebuild + uint32_t(x % kRtRefitsBeforeRebuild);
}

RtBlasCache::RtBlasCache(const RtDevice& device)
    : m_device{device}
    , m_pool{std::make_shared<RtAsPool>(device)}
{
  if(const int heap = device.deviceLocalHeap(); heap >= 0)
    m_deviceLimit
        = rtSceneMemoryLimit(device.memory.memoryHeaps[heap].size, device.sharedMemory);
}

uint64_t RtBlasCache::memoryLimit() const noexcept
{
  const uint64_t set = rtSceneBudget().memoryBytes;
  return set > 0 ? set : m_deviceLimit;
}

// More than half of the memory is spent, by all the outputs together.
bool RtBlasCache::underMemoryPressure() const noexcept
{
  return RtSceneMemoryShare::total() > memoryLimit() / 2;
}

// Whoever owns the cache empties it while the device can still destroy what
// it holds (retireAll, destroyAll). What is left here is not destroyed: the
// cache is reached with something in it only when the QRhi went away first
// (GpuResourceRegistry::destroy()), and the device cannot be asked anything.
// The pool is told which ranges the structures left are in, and keeps the
// buffers they are in; structures that were retired keep the pool alive
// until the queue has destroyed them, and their blocks are destroyed then.
// The staging buffer and the query pool of the compactions are the cache's
// too: they are counted with the rest, and their handles dropped.
RtBlasCache::~RtBlasCache()
{
  std::size_t structures = 0;
  const auto abandon = [&](RtAccelerationStructure& as) {
    if(!as)
      return;
    structures++;
    if(as.pool)
      as.pool->abandon(as.pooled);
  };
  for(auto& [id, e] : m_entries)
    abandon(e->as);
  for(auto& as : m_dropped)
    abandon(as);
  const int staging = m_staging ? 1 : 0;
  const int queries = m_queries ? 1 : 0;
  m_staging = {};
  m_queries = {};
  if(structures > 0 || staging > 0 || queries > 0)
    qWarning(
        "score: a bottom level cache was destroyed with %zu acceleration structure(s), "
        "%d staging buffer(s) and %d query pool(s) it never destroyed; retireAll() or "
        "destroyAll() it first.",
        structures, staging, queries);
}

bool RtBlasCache::empty() const noexcept
{
  return m_entries.empty() && m_dropped.empty() && !m_staging && !m_queries;
}

bool RtBlasCache::wantsWork() const noexcept
{
  return m_pendingThisFrame > 0 || m_pendingLastFrame > 0 || !m_batch.empty()
         || m_waitingCompaction > 0
         || (m_refusedStale > 0 && m_roomFrames > 0)
         || (m_refused > 0
             && (m_memory.othersMadeRoom()
                 || (m_heapFullAt
                     && std::chrono::steady_clock::now() - *m_heapFullAt > kHeapFullRetry)))
         || (m_smallUncompacted > 0 && underMemoryPressure());
}

void RtBlasCache::roomAppeared() noexcept
{
  m_roomSerial++;
  m_refusedStale = m_refused;
  // The rest of this frame, and the next one in full.
  m_roomFrames = 2;
}

void RtBlasCache::setRefused(Entry& e) noexcept
{
  if(e.refusedAt == kNotRefused)
    m_refused++;
  else if(e.refusedAt != m_roomSerial)
    m_refusedStale--;
  e.refusedAt = m_roomSerial;
}

void RtBlasCache::clearRefused(Entry& e) noexcept
{
  if(e.refusedAt == kNotRefused)
    return;
  m_refused--;
  if(e.refusedAt != m_roomSerial)
    m_refusedStale--;
  e.refusedAt = kNotRefused;
}

RtBlasCache::Stats RtBlasCache::stats() const noexcept
{
  Stats s = m_stats;
  s.count = 0;
  s.bytes = 0;
  for(const auto& [id, e] : m_entries)
    if(e->as)
    {
      s.count++;
      s.bytes += e->as.size;
    }
  s.stagingBytes = m_staging.size;
  s.pool = m_pool->stats();
  return s;
}

void RtBlasCache::dropEntry(Entry& e)
{
  if(e.as)
  {
    m_memory.remove(e.as.size);
    m_dropped.push_back(std::move(e.as));
    e.as = {};
    m_stats.evictions++;
    m_epoch++;
    roomAppeared();
  }
  if(e.wantsCompaction)
  {
    e.wantsCompaction = false;
    m_waitingCompaction--;
  }
  if(e.smallUncompacted)
  {
    e.smallUncompacted = false;
    m_smallUncompacted--;
  }
  e.compactionTries = 0;
  e.currentFrame = -1;
}

void RtBlasCache::retryCompaction(Entry& e) noexcept
{
  if(e.wantsCompaction || !e.as || e.as.compacted)
    return;
  if(++e.compactionTries >= kRtCompactionAttempts)
    return;
  e.wantsCompaction = true;
  m_waitingCompaction++;
}

void RtBlasCache::flushDropped(RtRetireQueue& retire)
{
  // A bottom level was referenced by the top levels of earlier frames, which
  // those frames' traces read: every slot has to come round.
  for(auto& as : m_dropped)
    retire.retire(as, RtRetireQueue::AllSlots);
  m_dropped.clear();
}

void RtBlasCache::evict(uint64_t stable_id) noexcept
{
  auto it = m_entries.find(stable_id);
  if(it == m_entries.end())
    return;
  dropEntry(*it->second);
  clearRefused(*it->second);
  m_entries.erase(it);
}

void RtBlasCache::retireAll(RtRetireQueue& retire)
{
  for(auto& [id, e] : m_entries)
    dropEntry(*e);
  m_entries.clear();
  m_refused = 0;
  m_refusedStale = 0;
  flushDropped(retire);
  retire.retire(m_staging, m_stagingSlot);
  m_stagingSlot = RtRetireQueue::NoSlot;
  retire.retire(m_queries, RtRetireQueue::AllSlots);
  m_batch.clear();
  m_deferred = {};
  m_pendingThisFrame = 0;
  m_pendingLastFrame = 0;
  m_lastFrame = -1;
}

void RtBlasCache::destroyAll()
{
  for(auto& [id, e] : m_entries)
    dropEntry(*e);
  m_entries.clear();
  m_refused = 0;
  m_refusedStale = 0;
  for(auto& as : m_dropped)
    as.destroy(m_device);
  m_dropped.clear();
  // A buffer the device could not destroy keeps its handles: the cache is
  // not empty() then, and says so when it goes.
  static_cast<void>(m_staging.destroy(m_device));
  m_stagingSlot = RtRetireQueue::NoSlot;
  m_queries.destroy(m_device);
  m_batch.clear();
  m_deferred = {};
  m_pendingThisFrame = 0;
  m_pendingLastFrame = 0;
  m_lastFrame = -1;
}

// Compaction, a batch at a time. In one frame the device is asked how small
// the structures of the batch can be (they were built in an earlier frame);
// once it has answered, a frame or two later, each gets a structure of that
// size, a copy into it, and the place of the original, which is retired.
void RtBlasCache::compact(
    const RtFrameCommands& cmd, int64_t frame, const RtSceneBudget& budget)
{
  constexpr uint32_t kQueries = 256;
  // The entry a batch element asked about, if it still has that structure.
  const auto entryOf = [&](const Compaction& c) -> Entry* {
    auto it = m_entries.find(c.stable_id);
    if(it == m_entries.end() || it->second->as.handle != c.handle
       || it->second->serial != c.serial)
      return nullptr;
    return it->second.get();
  };

  if(!m_batch.empty() && frame != m_batchFrame)
  {
    // The queries were reset and written by commands of an earlier frame.
    // Until those have run, the queries still hold the sizes of the batch
    // before, and say they are available: reading them then gives sizes of
    // other structures, and a copy into a structure too small. The commands
    // have run once their frame slot begins again (QRhi waits for it, the
    // clock of RtRetireQueue); not before.
    if(cmd.slot != m_queriesSlot)
    {
      if(frame > m_batchFrame && frame - m_batchFrame < 16)
        return;
      // The slot never came back (its frame was not submitted, or the frames
      // are no longer the same ones): the structures are asked about again.
      for(const Compaction& c : m_batch)
      {
        Entry* e = entryOf(c);
        if(!e || e->wantsCompaction)
          continue;
        e->wantsCompaction = true;
        m_waitingCompaction++;
      }
      m_batch.clear();
      return;
    }
    std::array<VkDeviceSize, kQueries> sizes{};
    const std::size_t asked = std::min<std::size_t>(m_batch.size(), kQueries);
    const VkResult res = m_device.vk.GetQueryPoolResults(
        m_device.dev, m_queries.pool, 0, uint32_t(asked), asked * sizeof(VkDeviceSize),
        sizes.data(), sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT);
    bool copied = false;
    for(std::size_t i = 0; i < asked; i++)
    {
      // Dropped or replaced since the question was asked.
      Entry* found = entryOf(m_batch[i]);
      if(!found || !found->as.built)
        continue;
      Entry& e = *found;
      // No answer: asked again, a few times.
      if(res != VK_SUCCESS)
      {
        retryCompaction(e);
        continue;
      }
      // Nothing to gain: it stays as it is.
      if(sizes[i] == 0 || rtAlignUp(sizes[i], RtAsPool::kGranularity) >= e.as.size)
        continue;
      RtAccelerationStructure compacted
          = RtAccelerationStructure::createCompacted(m_device, e.as, sizes[i], nullptr, m_pool);
      // No room for the copy now: tried again, a few times.
      if(!compacted)
      {
        retryCompaction(e);
        continue;
      }
      VkCopyAccelerationStructureInfoKHR copy{};
      copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
      copy.src = e.as.handle;
      copy.dst = compacted.handle;
      copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
      m_device.vk.CmdCopyAccelerationStructureKHR(cmd.cb, &copy);
      copied = true;
      compacted.built = true;
      compacted.lastUsedSlot = cmd.slot;

      m_stats.compactions++;
      m_stats.compactedFrom += e.as.size;
      m_stats.compactedTo += compacted.size;
      m_memory.remove(e.as.size);
      m_memory.add(compacted.size);
      roomAppeared();
      // The top levels of earlier frames refer to the original.
      m_dropped.push_back(std::move(e.as));
      e.as = std::move(compacted);
      e.serial = m_nextSerial++;
      m_epoch++;
    }
    m_batch.clear();
    if(copied)
    {
      // The copies are read by the top level builds of this frame.
      VkMemoryBarrier mb{};
      mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
      mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR
                         | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
      m_device.vk.CmdPipelineBarrier(
          cmd.cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, nullptr, 0,
          nullptr);
    }
  }

  if(!m_batch.empty() || m_waitingCompaction == 0)
    return;

  // The next batch: structures whose build was recorded in an earlier frame.
  std::array<VkAccelerationStructureKHR, kQueries> handles{};
  uint32_t count = 0;
  const uint32_t most = std::clamp<uint32_t>(budget.compactionBatch, 1, kQueries);
  for(auto& [id, e] : m_entries)
  {
    if(count >= most)
      break;
    if(!e->wantsCompaction || !e->as || !e->as.built || e->currentFrame == frame)
      continue;
    e->wantsCompaction = false;
    m_waitingCompaction--;
    m_batch.push_back({id, e->as.handle, e->serial});
    handles[count++] = e->as.handle;
  }
  if(count == 0)
    return;
  if(!m_queries)
  {
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    info.queryCount = kQueries;
    if(m_device.vk.CreateQueryPool(m_device.dev, &info, nullptr, &m_queries.pool)
       != VK_SUCCESS)
    {
      m_queries.pool = VK_NULL_HANDLE;
      // Nothing was asked: the structures wait for a later frame, a few
      // times.
      for(const Compaction& c : m_batch)
        if(Entry* e = entryOf(c))
          retryCompaction(*e);
      m_batch.clear();
      return;
    }
  }
  m_device.vk.CmdResetQueryPool(cmd.cb, m_queries.pool, 0, count);
  m_device.vk.CmdWriteAccelerationStructuresPropertiesKHR(
      cmd.cb, count, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
      m_queries.pool, 0);
  m_queriesSlot = cmd.slot;
  m_batchFrame = frame;
}

bool RtBlasCache::prepare(
    std::span<const RtSceneMesh> meshes, QRhiBuffer& positions, QRhiBuffer& indices,
    const RtFrameCommands& cmd, RtAccelerationStructureBuilder& builder,
    RtRetireQueue& retire, int64_t frame, std::vector<VkDeviceAddress>& addresses,
    std::string* error)
{
  addresses.assign(meshes.size(), 0);
  if(!m_device || !cmd)
  {
    setError(error, "no ray tracing device or no command buffer");
    return false;
  }
  // A render list counts its frames from 0: after a new one, a frame number
  // seen before says nothing.
  if(frame < m_lastFrame)
  {
    for(auto& [id, e] : m_entries)
      e->currentFrame = -1;
    m_budgetFrame = -1;
  }
  m_lastFrame = frame;

  RtSceneBudget budget = rtSceneBudget();
  budget.memoryBytes = memoryLimit();
  // More than half of the memory is spent: the structures that were too
  // small to be worth compacting one by one are compacted after all.
  if(m_smallUncompacted > 0 && underMemoryPressure())
  {
    for(auto& [id, e] : m_entries)
    {
      if(!e->smallUncompacted)
        continue;
      e->smallUncompacted = false;
      if(!e->wantsCompaction && e->as && !e->as.compacted)
      {
        e->wantsCompaction = true;
        m_waitingCompaction++;
      }
    }
    m_smallUncompacted = 0;
  }

  compact(cmd, frame, budget);
  flushDropped(retire);

  if(m_budgetFrame != frame)
  {
    m_budgetFrame = frame;
    m_budgetTriangles = 0;
    m_budgetBuilds = 0;
    m_pendingLastFrame = m_pendingThisFrame;
    m_pendingThisFrame = 0;
    if(m_roomFrames > 0)
      m_roomFrames--;
  }
  m_deferred = {};
  // Another budget: what was refused is tried again.
  if(budget.memoryBytes != m_memoryBudget)
  {
    m_memoryBudget = budget.memoryBytes;
    roomAppeared();
  }
  // So it is when another output gave memory back, and some time after the
  // driver had none left.
  const bool waited
      = m_heapFullAt && std::chrono::steady_clock::now() - *m_heapFullAt > kHeapFullRetry;
  if(m_memory.othersMadeRoom() || waited)
  {
    m_memory.seen();
    m_heapFullAt.reset();
    roomAppeared();
  }

  auto& work = m_work;
  work.clear();
  // The entry of each mesh, found once: its address is read from it below.
  m_resolved.assign(meshes.size(), nullptr);
  VkDeviceSize stagingBytes = 0;

  for(std::size_t meshIndex = 0; meshIndex < meshes.size(); meshIndex++)
  {
    const RtSceneMesh& mesh = meshes[meshIndex];
    if(mesh.stable_id == 0 || mesh.index_count < 3 || mesh.vertex_count == 0)
    {
      // Not a mesh to build, but an entry of that id gives its address.
      if(mesh.stable_id != 0 && mesh.index_count >= 3)
        if(auto it = m_entries.find(mesh.stable_id); it != m_entries.end())
          m_resolved[meshIndex] = it->second.get();
      continue;
    }
    Stamp stamp;
    stamp.serial = mesh.serial;
    if(mesh.serial == 0 || mesh.positions)
      stamp.base_vertex = mesh.base_vertex;
    if(mesh.serial == 0)
      stamp.first_index = mesh.first_index;
    stamp.vertex_count = mesh.vertex_count;
    stamp.index_count = mesh.index_count;
    // 0: built once. 1: its positions move, its triangles do not: refitted.
    // 2: its indices arrive every frame too: nothing of the last build holds.
    stamp.kind = mesh.gpu_indices ? 2 : (mesh.gpu_positions || mesh.positions ? 1 : 0);

    auto& slot = m_entries[mesh.stable_id];
    if(!slot)
      slot = std::make_unique<Entry>();
    Entry& e = *slot;
    m_resolved[meshIndex] = &e;
    if(e.as && !(e.stamp == stamp))
      dropEntry(e);
    e.stamp = stamp;

    bool build = false;
    bool refit = false;
    bool rebuild = false;
    // Not built yet, unless it was queued earlier in this frame in this
    // builder: the mesh of an earlier draw of this list.
    if(!e.as || !e.as.built)
      build = e.currentFrame != frame || e.queuedIn != &builder;
    else if(e.currentFrame != frame && mesh.rewritten)
    {
      refit = stamp.kind == 1;
      build = stamp.kind == 2;
      // Refitted long enough: built again in full, in a frame whose share of
      // builds has room for it (the first build of a frame always goes).
      // Until then it goes on being refitted.
      if(refit && e.refitsLeft == 0)
      {
        const uint64_t triangles = mesh.index_count / 3;
        if(m_budgetBuilds == 0
           || m_budgetTriangles + triangles <= budget.buildTrianglesPerFrame)
        {
          m_budgetBuilds++;
          m_budgetTriangles += triangles;
          refit = false;
          build = true;
          rebuild = true;
        }
      }
    }
    if(!build && !refit)
      continue;
    if(build && !e.as)
    {
      // No room for it, and none appeared since it was last tried.
      if(e.refusedAt == m_roomSerial)
      {
        m_deferred.overBudget++;
        continue;
      }
      // The frame's share of new structures is spent (the first one always
      // goes): this one waits for the next frame.
      const uint64_t triangles = mesh.index_count / 3;
      if(m_budgetBuilds > 0 && m_budgetTriangles + triangles > budget.buildTrianglesPerFrame)
      {
        m_deferred.pending++;
        m_pendingThisFrame++;
        m_stats.deferredBuilds++;
        continue;
      }
      m_budgetBuilds++;
      m_budgetTriangles += triangles;
    }
    e.currentFrame = frame;
    e.queuedIn = &builder;

    Work w;
    w.entry = &e;
    w.mesh = &mesh;
    w.refit = refit;
    w.rebuild = rebuild;
    stagingBytes = rtAlignUp(stagingBytes, kPositionStride);
    w.positions = stagingBytes;
    stagingBytes += VkDeviceSize(mesh.vertex_count) * kPositionStride;
    w.indices = stagingBytes;
    stagingBytes += VkDeviceSize(mesh.index_count) * kIndexStride;
    work.push_back(w);
  }

  if(!work.empty())
  {
    if(m_staging.size < stagingBytes)
    {
      retire.retire(m_staging, m_stagingSlot);
      m_staging = RtBuffer::create(
          m_device, stagingBytes + stagingBytes / 2,
          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
              | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 16);
      if(!m_staging)
      {
        for(auto& w : work)
          w.entry->currentFrame = -1;
        setError(error, "no memory for the staging copy of the scene's positions");
        return false;
      }
      m_stagingWindow.reset();
    }
    else if(const VkDeviceSize smaller = m_stagingWindow.note(m_staging.size, stagingBytes))
    {
      // Sized by the load of the scene, and much too large for what the
      // frames copy since: a smaller one takes its place. When that one
      // cannot be made, the large one stays.
      RtBuffer staging = RtBuffer::create(
          m_device, smaller,
          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
              | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 16);
      if(staging)
      {
        retire.retire(m_staging, m_stagingSlot);
        m_staging = staging;
      }
    }
    m_stagingSlot = cmd.slot;

    const auto memoryBarrier
        = [&](VkAccessFlags from, VkPipelineStageFlags fromStages, VkAccessFlags to,
              VkPipelineStageFlags toStages) {
      VkMemoryBarrier mb{};
      mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      mb.srcAccessMask = from;
      mb.dstAccessMask = to;
      m_device.vk.CmdPipelineBarrier(
          cmd.cb, fromStages, toStages, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };

    // The copies overwrite what the builds of the previous frame read in the
    // staging buffer, and read what this frame wrote into the arena: its
    // uploads (QRhi's, transfers), and the copies and compute passes the
    // preprocessor recorded natively, which QRhi's own tracking of the
    // arena buffers knows nothing about.
    memoryBarrier(
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT
            | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
            | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkBuffer nativePositions = rtUseBuffer(
        m_device, cmd, positions, VK_ACCESS_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkBuffer nativeIndices = rtUseBuffer(
        m_device, cmd, indices, VK_ACCESS_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    if(nativePositions == VK_NULL_HANDLE || nativeIndices == VK_NULL_HANDLE)
    {
      for(auto& w : work)
        w.entry->currentFrame = -1;
      setError(error, "the mesh arena has no native buffer");
      return false;
    }

    // The positions of a mesh that names its own buffer are copied from it.
    auto& ownPositions = m_ownPositions;
    ownPositions.clear();
    for(const auto& w : work)
    {
      QRhiBuffer* source = w.mesh->positions;
      if(!source || std::any_of(ownPositions.begin(), ownPositions.end(), [&](const auto& o) {
           return o.source == source;
         }))
        continue;
      const VkBuffer native = rtUseBuffer(
          m_device, cmd, *source, VK_ACCESS_TRANSFER_READ_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT);
      if(native == VK_NULL_HANDLE)
      {
        for(auto& other : work)
          other.entry->currentFrame = -1;
        setError(error, "the posed positions of a mesh have no native buffer");
        return false;
      }
      ownPositions.push_back({source, native, 0, 0});
    }

    const auto positionRegion = [&](const Work& w) {
      VkBufferCopy p{};
      p.srcOffset = VkDeviceSize(w.mesh->base_vertex) * kPositionStride;
      p.dstOffset = m_staging.offset + w.positions;
      p.size = VkDeviceSize(w.mesh->vertex_count) * kPositionStride;
      return p;
    };
    // The regions of each such buffer, next to each other in one list.
    m_ownRegions.clear();
    for(auto& o : ownPositions)
    {
      o.first = uint32_t(m_ownRegions.size());
      for(const auto& w : work)
        if(w.mesh->positions == o.source)
          m_ownRegions.push_back(positionRegion(w));
      o.count = uint32_t(m_ownRegions.size()) - o.first;
    }

    auto& positionRegions = m_positionRegions;
    auto& indexRegions = m_indexRegions;
    positionRegions.clear();
    indexRegions.clear();
    for(const auto& w : work)
    {
      if(!w.mesh->positions)
        positionRegions.push_back(positionRegion(w));
      // A refit keeps the triangles of the last build, but may read the
      // indices again to find the vertices of each of them.
      VkBufferCopy i{};
      i.srcOffset = VkDeviceSize(w.mesh->first_index) * kIndexStride;
      i.dstOffset = m_staging.offset + w.indices;
      i.size = VkDeviceSize(w.mesh->index_count) * kIndexStride;
      indexRegions.push_back(i);
    }
    if(!positionRegions.empty())
      m_device.vk.CmdCopyBuffer(
          cmd.cb, nativePositions, m_staging.buffer, uint32_t(positionRegions.size()),
          positionRegions.data());
    for(const auto& o : ownPositions)
    {
      m_device.vk.CmdCopyBuffer(
          cmd.cb, o.native, m_staging.buffer, o.count, m_ownRegions.data() + o.first);
      m_stats.copies += o.count;
    }
    if(!indexRegions.empty())
      m_device.vk.CmdCopyBuffer(
          cmd.cb, nativeIndices, m_staging.buffer, uint32_t(indexRegions.size()),
          indexRegions.data());
    m_stats.copies += positionRegions.size() + indexRegions.size();

    memoryBarrier(
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR);

    std::optional<RtHeapUse> heap;
    for(auto& w : work)
    {
      Entry& e = *w.entry;
      RtTriangles t;
      t.vertices = m_staging.address + w.positions;
      t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
      t.vertexStride = kPositionStride;
      t.vertexCount = w.mesh->vertex_count;
      t.indices = m_staging.address + w.indices;
      t.indexType = VK_INDEX_TYPE_UINT32;
      t.triangleCount = w.mesh->index_count / 3;
      // Whether the any-hit stage runs is decided per instance.
      t.opaque = true;
      // Into the storage the entry has: no allocation for a refit.
      e.geometry.triangles.assign(1, t);
      e.geometry.aabbs.clear();

      if(!e.as)
      {
        // The hit stages read the positions of the triangle they hit: every
        // bottom level of the scene keeps them.
        // Updatable only when it is refitted: one whose indices arrive every
        // frame is built again each time.
        const RtBlasOptions options{
            .dynamic = e.stamp.kind != 0,
            .positionFetch = true,
            .rebuilt = e.stamp.kind == 2};
        // The device is asked the size before anything is allocated: a mesh
        // over the memory budget costs no storage, no pool block.
        const uint64_t used = RtSceneMemoryShare::total();
        // Asked once for the builds of a frame; what they take is added here.
        if(!heap)
          heap = m_device.deviceLocalHeapUse();
        const VkDeviceSize room = rtSceneMemoryRoom(budget.memoryBytes, used, *heap);
        bool overBudget = false;
        e.as = RtAccelerationStructure::createBlas(
            m_device, e.geometry, options, error, m_pool, room, &overBudget);
        // Over the memory budget: not made.
        if(overBudget)
        {
          e.as = {};
          e.currentFrame = -1;
          setRefused(e);
          if(room < rtSceneMemoryRoom(budget.memoryBytes, used, {}))
            m_heapFullAt = std::chrono::steady_clock::now();
          m_stats.refusedForMemory++;
          m_deferred.overBudget++;
          continue;
        }
        if(!e.as)
        {
          for(auto& other : work)
            if(!other.entry->as || !other.entry->as.built)
              other.entry->currentFrame = -1;
          return false;
        }
        clearRefused(e);
        e.serial = m_nextSerial++;
        e.compactionTries = 0;
        m_memory.add(e.as.size);
        heap->usage += e.as.size;
        m_epoch++;
      }
      if(!builder.addBlas(e.as, e.geometry, w.refit, error))
        return false;
      if(w.refit)
      {
        m_stats.refits++;
        if(e.refitsLeft > 0)
          e.refitsLeft--;
      }
      else
      {
        m_stats.builds++;
        m_deferred.built++;
        if(e.stamp.kind == 1)
        {
          e.refitsLeft = w.rebuild ? kRtRefitsBeforeRebuild
                                   : rtRefitsBeforeFirstRebuild(w.mesh->stable_id);
          if(w.rebuild)
            m_stats.rebuilds++;
        }
        // Built once: worth compacting when it is large enough, or, smaller,
        // once the memory budget is half spent.
        if(e.stamp.kind == 0 && !e.as.compacted && !e.wantsCompaction
           && !e.smallUncompacted)
        {
          if(e.as.size >= rtCompactionMinBytes(budget, RtSceneMemoryShare::total()))
          {
            e.wantsCompaction = true;
            m_waitingCompaction++;
          }
          else if(e.as.size >= budget.compactionMinBytes / kRtPressureCompactionDivisor)
          {
            e.smallUncompacted = true;
            m_smallUncompacted++;
          }
        }
      }
    }
  }

  // The address of a structure nothing has built, and nothing this caller
  // records will build, is not given: a top level may not refer to it.
  for(std::size_t i = 0; i < meshes.size(); i++)
    if(const Entry* e = m_resolved[i];
       e && e->as && (e->as.built || (e->currentFrame == frame && e->queuedIn == &builder)))
      addresses[i] = e->as.address;
  return true;
}



bool RtSceneTlas::build(
    const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtInstance> instances,
    RtAccelerationStructureBuilder& builder, RtRetireQueue& retire, std::string* error,
    std::span<const RtInstanceRun> tail)
{
  uint64_t tailCount = 0;
  for(const RtInstanceRun& run : tail)
  {
    tailCount += run.count;
    if(run.count > 0 && run.sbtOffset > rtMaxInstanceField)
    {
      setError(
          error, "a run of instances has a shader binding table offset that does not fit "
                 "in 24 bits");
      unpublish();
      return false;
    }
  }
  if(tailCount > 0xFFFFFFFFull
     || !tlas.update(d, cmd, instances, builder, retire, error, uint32_t(tailCount)))
  {
    unpublish();
    return false;
  }
  m_built = true;
  lastUsedSlot = cmd.slot;
  published->instanceCount = uint32_t(instances.size() + tailCount);
  // Counted by the update while it wrote the instances; into the storage the
  // published list has.
  const auto perOffset = tlas.instancesPerSbtOffset();
  published->instancesPerSbtOffset.assign(perOffset.begin(), perOffset.end());
  for(const RtInstanceRun& run : tail)
  {
    if(run.count == 0)
      continue;
    auto& counts = published->instancesPerSbtOffset;
    const std::size_t offset = std::min<std::size_t>(run.sbtOffset, 4095);
    if(offset >= counts.size())
      counts.resize(offset + 1, 0);
    counts[offset] += run.count;
  }
  published->builds++;
  return true;
}

void RtSceneTlas::publish(int64_t frame, int slot, VkPipelineStageFlags readers) noexcept
{
  if(!m_built || tlas.handle() == VK_NULL_HANDLE)
    return;
  // By identity: a structure that replaced another may have its handle value.
  if(published->handle != tlas.handle() || published->identity != tlas.identity())
  {
    published->handle = tlas.handle();
    published->identity = tlas.identity();
    published->generation++;
  }
  published->usableFrame = frame;
  published->readers = readers;
  // The consumers of this frame trace it: this frame's slot uses it, whether
  // or not it was built in it.
  lastUsedSlot = slot;
  tlas.markUsed(slot);
}

void RtSceneTlas::unpublish() noexcept
{
  m_built = false;
  published->usableFrame = -1;
}

void RtSceneTlas::release(RtRetireQueue& retire)
{
  unpublish();
  published->handle = VK_NULL_HANDLE;
  published->identity = 0;
  published->instanceCount = 0;
  published->instancesPerSbtOffset.clear();
  tlas.release(retire);
  lastUsedSlot = RtRetireQueue::NoSlot;
}
}

#endif
