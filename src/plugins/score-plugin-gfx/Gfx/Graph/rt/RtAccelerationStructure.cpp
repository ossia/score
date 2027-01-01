#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>
#include <Gfx/Graph/rt/RtError.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>

namespace score::gfx
{
namespace
{
// One more instance with shader binding table offset @p sbtOffset.
inline void countSbtOffset(std::vector<uint32_t>& counts, uint32_t sbtOffset)
{
  const std::size_t offset = std::min<std::size_t>(sbtOffset, 4095);
  if(offset >= counts.size())
    counts.resize(offset + 1, 0);
  counts[offset]++;
}
}

std::vector<uint32_t> rtInstancesPerSbtOffset(std::span<const RtInstance> instances)
{
  std::vector<uint32_t> counts;
  for(const RtInstance& inst : instances)
    countSbtOffset(counts, inst.sbtOffset);
  return counts;
}

namespace
{
using rtdetail::setError;

using Geometries = ossia::small_vector<VkAccelerationStructureGeometryKHR, 1>;
using PrimitiveCounts = ossia::small_vector<uint32_t, 1>;

// rtBlasGeometries, into containers that hold one geometry without
// allocating: what a bottom level of a scene has.
template <typename GeometryList, typename CountList>
bool blasGeometries(
    const RtBlasGeometry& geometry, GeometryList& out, CountList& primitiveCounts,
    std::string* error);

// The storage of `as` (a range of `pool`, or a buffer of its own), the
// Vulkan object in it and its address. Leaves nothing allocated on failure.
bool makeStructure(
    const RtDevice& d, RtAccelerationStructure& as, VkAccelerationStructureTypeKHR type,
    VkDeviceSize size, const std::shared_ptr<RtAsPool>& pool, std::string* error)
{
  VkAccelerationStructureCreateInfoKHR create{};
  create.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
  create.size = size;
  create.type = type;
  // The offset of an acceleration structure in its buffer must be a multiple
  // of 256 (VUID-VkAccelerationStructureCreateInfoKHR-offset-03734): 0 in a
  // buffer of its own, and the pool's ranges are.
  if(pool)
  {
    as.pooled = pool->allocate(size);
    if(!as.pooled)
    {
      setError(error, "no memory for the acceleration structure");
      return false;
    }
    as.pool = pool;
    create.buffer = as.pooled.buffer;
    create.offset = as.pooled.offset;
  }
  else
  {
    as.storage = RtBuffer::create(
        d, size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(!as.storage)
    {
      setError(error, "no memory for the acceleration structure");
      return false;
    }
    create.buffer = as.storage.buffer;
    create.offset = as.storage.offset;
  }
  if(d.vk.CreateAccelerationStructureKHR(d.dev, &create, nullptr, &as.handle) != VK_SUCCESS
     || as.handle == VK_NULL_HANDLE)
  {
    as.handle = VK_NULL_HANDLE;
    if(as.pool)
      as.pool->free(as.pooled);
    as.pool.reset();
    // Made by this device a moment ago: it destroys it.
    static_cast<void>(as.storage.destroy(d));
    setError(error, "vkCreateAccelerationStructureKHR failed");
    return false;
  }

  VkAccelerationStructureDeviceAddressInfoKHR addr{};
  addr.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
  addr.accelerationStructure = as.handle;
  as.address = d.vk.GetAccelerationStructureDeviceAddressKHR(d.dev, &addr);
  as.size = size;
  return true;
}

VkAccelerationStructureGeometryKHR instancesGeometry(VkDeviceAddress address) noexcept
{
  VkAccelerationStructureGeometryKHR g{};
  g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  g.geometry.instances.sType
      = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  g.geometry.instances.arrayOfPointers = VK_FALSE;
  g.geometry.instances.data.deviceAddress = address;
  return g;
}
}

VkBuildAccelerationStructureFlagsKHR rtBlasBuildFlags(const RtBlasOptions& o) noexcept
{
  VkBuildAccelerationStructureFlagsKHR flags
      = o.dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                  : (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
                     | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
  // Only what is refitted pays for being updatable.
  if(o.dynamic && !o.rebuilt)
    flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
  if(o.positionFetch)
    flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR;
  return flags;
}

VkBuildAccelerationStructureFlagsKHR rtTlasBuildFlags() noexcept
{
  return VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
}

namespace
{
template <typename GeometryList, typename CountList>
bool blasGeometries(
    const RtBlasGeometry& geometry, GeometryList& out, CountList& primitiveCounts,
    std::string* error)
{
  primitiveCounts.clear();
  out.clear();
  if(geometry.triangles.empty() && geometry.aabbs.empty())
  {
    setError(error, "a bottom level needs at least one geometry");
    return false;
  }
  if(!geometry.triangles.empty() && !geometry.aabbs.empty())
  {
    setError(
        error, "a bottom level holds triangles or boxes, not both: use two bottom levels");
    return false;
  }

  for(const auto& t : geometry.triangles)
  {
    const bool indexed = t.indexType != VK_INDEX_TYPE_NONE_KHR;
    if(t.vertices == 0 || t.vertexCount == 0 || t.triangleCount == 0)
    {
      setError(error, "triangles without vertices");
      out.clear();
      return false;
    }
    if(indexed != (t.indices != 0))
    {
      setError(error, "an index type without indices, or indices without an index type");
      out.clear();
      return false;
    }
    if(indexed && t.indexType != VK_INDEX_TYPE_UINT16 && t.indexType != VK_INDEX_TYPE_UINT32)
    {
      setError(error, "indices of an acceleration structure are 16 or 32 bits");
      out.clear();
      return false;
    }
    // VUID-VkAccelerationStructureGeometryTrianglesDataKHR-vertexStride-03735:
    // a multiple of the size of a component of the format, here 4 bytes.
    if(t.vertexStride < 12 || t.vertexStride % 4 != 0 || t.vertexStride > 0xFFFFFFFFu)
    {
      setError(error, "the vertex stride must be a multiple of 4, at least 12");
      out.clear();
      return false;
    }
    if(!indexed && uint64_t(t.triangleCount) * 3 > t.vertexCount)
    {
      setError(error, "more triangles than the vertices make");
      out.clear();
      return false;
    }

    VkAccelerationStructureGeometryKHR g{};
    g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    g.flags = t.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    auto& tri = g.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = t.vertexFormat;
    tri.vertexData.deviceAddress = t.vertices;
    tri.vertexStride = t.vertexStride;
    tri.maxVertex = t.vertexCount - 1;
    tri.indexType = t.indexType;
    tri.indexData.deviceAddress = t.indices;
    tri.transformData.deviceAddress = t.transform;
    out.push_back(g);
    primitiveCounts.push_back(t.triangleCount);
  }

  for(const auto& a : geometry.aabbs)
  {
    if(a.data == 0 || a.count == 0)
    {
      setError(error, "boxes without data");
      out.clear();
      return false;
    }
    // VUID-VkAccelerationStructureGeometryAabbsDataKHR-stride-03545: a
    // multiple of 8; a box is six floats.
    if(a.stride < 24 || a.stride % 8 != 0 || a.stride > 0xFFFFFFFFu)
    {
      setError(error, "the stride of boxes must be a multiple of 8, at least 24");
      out.clear();
      return false;
    }
    VkAccelerationStructureGeometryKHR g{};
    g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    g.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    g.flags = a.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    g.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    g.geometry.aabbs.data.deviceAddress = a.data;
    g.geometry.aabbs.stride = a.stride;
    out.push_back(g);
    primitiveCounts.push_back(a.count);
  }
  return true;
}
}

std::vector<VkAccelerationStructureGeometryKHR> rtBlasGeometries(
    const RtBlasGeometry& geometry, std::vector<uint32_t>& primitiveCounts,
    std::string* error)
{
  std::vector<VkAccelerationStructureGeometryKHR> out;
  if(!blasGeometries(geometry, out, primitiveCounts, error))
    out.clear();
  return out;
}


VkAccelerationStructureInstanceKHR rtInstance(const RtInstance& i) noexcept
{
  VkAccelerationStructureInstanceKHR out{};
  static_assert(sizeof(out.transform.matrix) == sizeof(i.transform));
  std::memcpy(out.transform.matrix, i.transform, sizeof(i.transform));
  out.instanceCustomIndex = i.customIndex & 0xFFFFFFu;
  out.mask = i.mask;
  out.instanceShaderBindingTableRecordOffset = i.sbtOffset & 0xFFFFFFu;
  out.flags = i.flags & 0xFFu;
  out.accelerationStructureReference = i.blas;
  return out;
}

RtAccelerationStructure RtAccelerationStructure::create(
    const RtDevice& d, VkAccelerationStructureTypeKHR type,
    VkBuildAccelerationStructureFlagsKHR flags,
    std::span<const VkAccelerationStructureGeometryKHR> geometries,
    std::span<const uint32_t> maxPrimitiveCounts, std::string* error,
    const std::shared_ptr<RtAsPool>& pool, VkDeviceSize sizeLimit, bool* overLimit)
{
  RtAccelerationStructure as;
  if(overLimit)
    *overLimit = false;
  if(!d)
  {
    setError(error, "no ray tracing device");
    return as;
  }
  if(geometries.empty() || geometries.size() != maxPrimitiveCounts.size())
  {
    setError(error, "an acceleration structure needs a primitive count per geometry");
    return as;
  }
  if(d.caps.maxGeometryCount && geometries.size() > d.caps.maxGeometryCount)
  {
    setError(error, "more geometries than the device takes in one acceleration structure");
    return as;
  }
  const uint64_t maxCount = type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                                ? d.caps.maxInstanceCount
                                : d.caps.maxPrimitiveCount;
  uint64_t total = 0;
  for(uint32_t c : maxPrimitiveCounts)
    total += c;
  if(maxCount && total > maxCount)
  {
    setError(
        error, type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                   ? "more instances than the device takes in one acceleration structure"
                   : "more primitives than the device takes in one acceleration structure");
    return as;
  }

  VkAccelerationStructureBuildGeometryInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
  info.type = type;
  info.flags = flags;
  info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  info.geometryCount = uint32_t(geometries.size());
  info.pGeometries = geometries.data();

  VkAccelerationStructureBuildSizesInfoKHR sizes{};
  sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
  d.vk.GetAccelerationStructureBuildSizesKHR(
      d.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info,
      maxPrimitiveCounts.data(), &sizes);
  if(sizes.accelerationStructureSize == 0)
  {
    setError(error, "the device gave no size for the acceleration structure");
    return as;
  }
  if(sizes.accelerationStructureSize > sizeLimit)
  {
    if(overLimit)
      *overLimit = true;
    else
      setError(error, "the acceleration structure is larger than it may be");
    return as;
  }

  if(!makeStructure(d, as, type, sizes.accelerationStructureSize, pool, error))
    return {};

  as.type = type;
  as.flags = flags;
  as.buildScratchSize = sizes.buildScratchSize;
  as.updateScratchSize = sizes.updateScratchSize;
  as.capacity.assign(maxPrimitiveCounts.begin(), maxPrimitiveCounts.end());
  return as;
}

RtAccelerationStructure RtAccelerationStructure::createBlas(
    const RtDevice& d, const RtBlasGeometry& geometry, const RtBlasOptions& options,
    std::string* error, const std::shared_ptr<RtAsPool>& pool, VkDeviceSize sizeLimit,
    bool* overLimit)
{
  if(overLimit)
    *overLimit = false;
  Geometries geometries;
  PrimitiveCounts counts;
  if(!blasGeometries(geometry, geometries, counts, error))
    return {};
  return create(
      d, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, rtBlasBuildFlags(options),
      geometries, counts, error, pool, sizeLimit, overLimit);
}

RtAccelerationStructure RtAccelerationStructure::createCompacted(
    const RtDevice& d, const RtAccelerationStructure& source, VkDeviceSize size,
    std::string* error, const std::shared_ptr<RtAsPool>& pool)
{
  RtAccelerationStructure as;
  if(!d || !source || size == 0)
  {
    setError(error, "nothing to compact");
    return as;
  }
  if(!makeStructure(d, as, source.type, size, pool, error))
    return {};
  as.type = source.type;
  as.flags = source.flags;
  as.buildScratchSize = source.buildScratchSize;
  as.updateScratchSize = source.updateScratchSize;
  as.capacity = source.capacity;
  as.lastBuilt = source.lastBuilt;
  as.compacted = true;
  return as;
}

bool RtAccelerationStructure::destroy(const RtDevice& d)
{
  if(handle != VK_NULL_HANDLE)
  {
    if(d.dev == VK_NULL_HANDLE || !d.vk.DestroyAccelerationStructureKHR)
      return false;
    d.vk.DestroyAccelerationStructureKHR(d.dev, handle, nullptr);
    handle = VK_NULL_HANDLE;
  }
  if(pool)
  {
    pool->free(pooled);
    pool.reset();
  }
  if(!storage.destroy(d))
    return false;
  *this = {};
  return true;
}

// Marks @p as as having a build in the batch being queued; false when it has
// one already.
bool RtAccelerationStructureBuilder::queue(RtAccelerationStructure& as, std::string* error)
{
  if(m_batch == 0)
  {
    static std::atomic<uint64_t> batches{0};
    m_batch = batches.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  if(as.queuedBatch == m_batch)
  {
    setError(error, "the acceleration structure is already queued for a build in this batch");
    return false;
  }
  as.queuedBatch = m_batch;
  return true;
}

bool RtAccelerationStructureBuilder::addBlas(
    RtAccelerationStructure& as, const RtBlasGeometry& geometry, bool update,
    std::string* error)
{
  if(!as || as.type != VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR)
  {
    setError(error, "not a bottom-level acceleration structure");
    return false;
  }
  // Its storage is as small as what was built in it: it holds no other build.
  if(as.compacted)
  {
    setError(error, "a compacted acceleration structure cannot be built again");
    return false;
  }
  Build b;
  PrimitiveCounts counts;
  if(!blasGeometries(geometry, b.geometries, counts, error))
    return false;
  if(counts.size() != as.capacity.size())
  {
    setError(error, "the acceleration structure was created for another geometry count");
    return false;
  }
  for(std::size_t i = 0; i < counts.size(); i++)
    if(counts[i] > as.capacity[i])
    {
      setError(error, "more primitives than the acceleration structure was created for");
      return false;
    }
  if(update)
  {
    if(!(as.flags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR))
    {
      setError(error, "the acceleration structure was not created to be updated");
      return false;
    }
    // An update keeps the topology of the last build.
    if(!as.built || !std::equal(
                        as.lastBuilt.begin(), as.lastBuilt.end(), counts.begin(), counts.end()))
    {
      setError(error, "an update needs a previous build with the same primitive counts");
      return false;
    }
  }

  if(!queue(as, error))
    return false;

  b.as = &as;
  b.update = update;
  // The counts stay with the queued build: they become the structure's
  // (lastBuilt) when the build is recorded.
  for(uint32_t c : counts)
  {
    VkAccelerationStructureBuildRangeInfoKHR r{};
    r.primitiveCount = c;
    b.ranges.push_back(r);
  }
  m_builds.push_back(std::move(b));
  return true;
}

bool RtAccelerationStructureBuilder::addTlas(
    RtAccelerationStructure& as, VkDeviceAddress instances, uint32_t count,
    std::string* error)
{
  if(!as || as.type != VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR || as.capacity.size() != 1)
  {
    setError(error, "not a top-level acceleration structure");
    return false;
  }
  if(count > as.capacity[0])
  {
    setError(error, "more instances than the acceleration structure was created for");
    return false;
  }
  if(instances == 0)
  {
    setError(error, "instances without an address");
    return false;
  }
  if(!queue(as, error))
    return false;
  Build b;
  b.as = &as;
  b.geometries.push_back(instancesGeometry(instances));
  VkAccelerationStructureBuildRangeInfoKHR r{};
  r.primitiveCount = count;
  b.ranges.push_back(r);
  m_topBuilds.push_back(std::move(b));
  return true;
}

std::vector<VkDeviceSize> RtAccelerationStructureBuilder::scratchOffsets(
    std::span<const VkDeviceSize> sizes, VkDeviceSize alignment)
{
  std::vector<VkDeviceSize> offsets;
  offsets.reserve(sizes.size() + 1);
  VkDeviceSize at = 0;
  for(VkDeviceSize s : sizes)
  {
    at = rtAlignUp(at, alignment);
    offsets.push_back(at);
    at += s;
  }
  offsets.push_back(at);
  return offsets;
}

bool RtAccelerationStructureBuilder::record(
    const RtDevice& d, const RtFrameCommands& cmd, RtRetireQueue& retire,
    VkPipelineStageFlags readers, std::string* error)
{
  if(empty())
    return true;
  if(!d || !cmd)
  {
    discard();
    setError(error, "no ray tracing device or no command buffer");
    return false;
  }

  // Bottom levels first, in the order they were queued, then the top levels:
  // each build has its range of the scratch buffer, placed as scratchOffsets
  // places them.
  const std::size_t bottomCount = m_builds.size();
  const std::size_t topCount = m_topBuilds.size();
  const auto build = [&](std::size_t i) -> Build& {
    return i < bottomCount ? m_builds[i] : m_topBuilds[i - bottomCount];
  };
  const auto scratchOf = [](const Build& b) {
    return b.update ? b.as->updateScratchSize : b.as->buildScratchSize;
  };
  const VkDeviceSize alignment = d.caps.minAccelerationStructureScratchOffsetAlignment;
  VkDeviceSize total = 0;
  for(std::size_t i = 0; i < bottomCount + topCount; i++)
    total = rtAlignUp(total, alignment) + scratchOf(build(i));
  const VkDeviceSize needed = std::max<VkDeviceSize>(total, 1);

  if(m_scratch.size < needed)
  {
    retire.retire(m_scratch, m_scratchSlot);
    // Grown by half over what was needed: a scene that grows a little every
    // frame does not make a new buffer every frame.
    m_scratch = RtBuffer::create(
        d, needed + needed / 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, alignment);
    if(!m_scratch)
    {
      discard();
      setError(error, "no memory for the acceleration structure scratch buffer");
      return false;
    }
    m_scratchWindow.reset();
  }
  else if(const VkDeviceSize smaller = m_scratchWindow.note(m_scratch.size, needed))
  {
    // Much larger than anything needed for a while: a smaller one takes its
    // place. When that one cannot be made, the large one stays.
    RtBuffer scratch = RtBuffer::create(
        d, smaller, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        alignment);
    if(scratch)
    {
      retire.retire(m_scratch, m_scratchSlot);
      m_scratch = scratch;
    }
  }
  m_scratchSlot = cmd.slot;

  m_infos.clear();
  m_ranges.clear();
  VkDeviceSize at = 0;
  for(std::size_t i = 0; i < bottomCount + topCount; i++)
  {
    Build& b = build(i);
    at = rtAlignUp(at, alignment);
    VkAccelerationStructureBuildGeometryInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = b.as->type;
    info.flags = b.as->flags;
    info.mode = b.update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
                         : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.srcAccelerationStructure = b.update ? b.as->handle : VK_NULL_HANDLE;
    info.dstAccelerationStructure = b.as->handle;
    info.geometryCount = uint32_t(b.geometries.size());
    info.pGeometries = b.geometries.data();
    info.scratchData.deviceAddress = m_scratch.address + at;
    at += scratchOf(b);
    m_infos.push_back(info);
    m_ranges.push_back(b.ranges.data());

    b.as->built = true;
    b.as->lastUsedSlot = cmd.slot;
    // Into the storage it has: no allocation for a refit.
    b.as->lastBuilt.resize(b.ranges.size());
    for(std::size_t g = 0; g < b.ranges.size(); g++)
      b.as->lastBuilt[g] = b.ranges[g].primitiveCount;
  }
  const auto* infos = &m_infos;
  const auto* ranges = &m_ranges;

  // MEMORY_WRITE / MEMORY_READ on top of the acceleration structure bits:
  // with the latter alone, a top level built right after a bottom level was
  // refitted kept the bounds the bottom level had before the refit. Seen on
  // NVIDIA 595.99 with GPU-assisted validation on (never without it), and
  // not explained; test_gfx_ray_trace_slice "a bottom level refitted" is the
  // case.
  const auto barrier = [&](VkPipelineStageFlags to) {
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask
        = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask
        = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_MEMORY_READ_BIT;
    d.vk.CmdPipelineBarrier(
        cmd.cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, to, 0, 1, &mb, 0,
        nullptr, 0, nullptr);
  };

  // What these builds write was written, and read, before: a structure
  // rebuilt in place was traced by the previous frame, and the scratch
  // buffer is the one of the previous builds. The builds wait for both.
  // By any stage that can trace, and not `readers`: those read what is built
  // now, and the previous frame's reader may have been another one (a node
  // that was unplugged since, or one that another builder's structures are
  // for).
  {
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR
                       | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
                       | VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = mb.srcAccessMask;
    d.vk.CmdPipelineBarrier(
        cmd.cb,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
            | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR
            | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | readers,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, nullptr, 0,
        nullptr);
  }

  if(bottomCount > 0)
  {
    d.vk.CmdBuildAccelerationStructuresKHR(
        cmd.cb, uint32_t(bottomCount), infos->data(), ranges->data());
    // The top levels built next read them; so does a top level built in a
    // later frame.
    barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | readers);
  }
  if(topCount > 0)
  {
    d.vk.CmdBuildAccelerationStructuresKHR(
        cmd.cb, uint32_t(topCount), infos->data() + bottomCount,
        ranges->data() + bottomCount);
    barrier(readers);
  }

  discard();
  return true;
}

void RtAccelerationStructureBuilder::release(RtRetireQueue& retire)
{
  discard();
  retire.retire(m_scratch, m_scratchSlot);
  m_scratchSlot = RtRetireQueue::NoSlot;
}

uint32_t
RtTlas::grownCapacity(uint32_t capacity, uint32_t count, uint64_t limit) noexcept
{
  if(capacity >= count && capacity > 0)
    return capacity;
  const uint64_t doubled = uint64_t(capacity) * 2;
  uint64_t wanted = std::max<uint64_t>({doubled, count, 16});
  if(limit > 0)
    wanted = std::max<uint64_t>(count, std::min(wanted, limit));
  return uint32_t(std::min<uint64_t>(wanted, 0xFFFFFFFFu));
}

bool RtTlas::update(
    const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtInstance> instances,
    RtAccelerationStructureBuilder& builder, RtRetireQueue& retire, std::string* error,
    uint32_t tail)
{
  m_tailBuffer = VK_NULL_HANDLE;
  m_tailOffset = 0;
  m_perSbtOffset.clear();
  if(!d || !cmd || cmd.slot < 0 || cmd.slot >= MaxSlots)
  {
    setError(error, "no ray tracing device or no frame");
    return false;
  }
  const uint32_t written = uint32_t(instances.size());
  if(uint64_t(written) + tail > 0xFFFFFFFFull)
  {
    setError(error, "more instances than the device takes in one acceleration structure");
    return false;
  }
  const uint32_t count = written + tail;
  if(d.caps.maxInstanceCount && count > d.caps.maxInstanceCount)
  {
    setError(error, "more instances than the device takes in one acceleration structure");
    return false;
  }

  // This frame slot's instances.
  auto& buf = m_instances[cmd.slot];
  if(!buf || m_instanceCapacity[cmd.slot] < count)
  {
    // The last frame recorded in this slot has completed: that is what
    // beginning the slot means.
    retire.retire(buf, cmd.slot);
    const uint32_t cap = grownCapacity(
        m_instanceCapacity[cmd.slot], count, d.caps.maxInstanceCount);
    buf = RtBuffer::create(
        d, VkDeviceSize(cap) * sizeof(VkAccelerationStructureInstanceKHR),
        // TRANSFER_DST: the tail is copied into it on the GPU.
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
            | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 16);
    if(!buf)
    {
      m_instanceCapacity[cmd.slot] = 0;
      setError(error, "no memory for the instances");
      return false;
    }
    m_instanceCapacity[cmd.slot] = cap;
  }
  auto* out = static_cast<VkAccelerationStructureInstanceKHR*>(buf.mapped);
  for(uint32_t i = 0; i < written; i++)
  {
    const RtInstance& inst = instances[i];
    // An instance has 24 bits for each: one that does not fit would be
    // another draw's, or run another hit group.
    if(inst.customIndex > rtMaxInstanceField || inst.sbtOffset > rtMaxInstanceField)
    {
      m_perSbtOffset.clear();
      setError(
          error, "instance " + std::to_string(i) + ": its "
                     + (inst.customIndex > rtMaxInstanceField
                            ? "custom index"
                            : "shader binding table offset")
                     + " does not fit in 24 bits");
      return false;
    }
    out[i] = rtInstance(inst);
    countSbtOffset(m_perSbtOffset, inst.sbtOffset);
  }
  if(tail > 0)
  {
    m_tailBuffer = buf.buffer;
    m_tailOffset
        = buf.offset + VkDeviceSize(written) * sizeof(VkAccelerationStructureInstanceKHR);
  }

  if(!m_as || m_capacity < count)
  {
    // Frames that trace the structure without building it need not say so
    // (markUsed): every slot has to come round before it is destroyed.
    retire.retire(
        m_as, m_as.lastUsedSlot == RtRetireQueue::NoSlot ? RtRetireQueue::NoSlot
                                                         : RtRetireQueue::AllSlots);
    m_capacity = grownCapacity(m_capacity, count, d.caps.maxInstanceCount);
    const auto g = instancesGeometry(buf.address);
    m_as = RtAccelerationStructure::create(
        d, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, rtTlasBuildFlags(),
        std::span{&g, 1}, std::span{&m_capacity, 1}, error);
    if(!m_as)
    {
      m_capacity = 0;
      m_perSbtOffset.clear();
      return false;
    }
    // One number per top level ever made in the process.
    static std::atomic<uint64_t> made{0};
    m_identity = made.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  if(!builder.addTlas(m_as, buf.address, count, error))
  {
    m_perSbtOffset.clear();
    return false;
  }
  return true;
}

void RtTlas::release(RtRetireQueue& retire)
{
  // The instance buffers are read by the builds of the frames of their slot.
  for(int i = 0; i < MaxSlots; i++)
  {
    retire.retire(m_instances[i], i);
    m_instanceCapacity[i] = 0;
  }
  // As in update(): any frame in flight may be tracing it.
  retire.retire(
      m_as, m_as.lastUsedSlot == RtRetireQueue::NoSlot ? RtRetireQueue::NoSlot
                                                       : RtRetireQueue::AllSlots);
  m_capacity = 0;
  m_perSbtOffset.clear();
}
}

#endif
