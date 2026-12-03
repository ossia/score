#pragma once
#include <score/gfx/Vulkan.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <vulkan/vulkan.h>

#include <vector>

namespace score::gfx
{
// The device-level entry points the ray tracing layer calls. QRhi's own
// function table (QVulkanDeviceFunctions) stops at core Vulkan, and
// score_plugin_gfx does not link to libvulkan, so these are resolved by name
// through vkGetDeviceProcAddr on the device that enabled the extensions.
//
// Core: what node-owned buffers with a device address need, then what a
// pipeline, its descriptor sets and the commands around a trace need, and the
// query pool the compacted size of an acceleration structure is read from,
// and the timestamps a section of a frame is timed with (RtGpuTimer).
#define SCORE_RT_CORE_FUNCTIONS(X) \
  X(CreateBuffer) \
  X(DestroyBuffer) \
  X(GetBufferMemoryRequirements) \
  X(AllocateMemory) \
  X(FreeMemory) \
  X(BindBufferMemory) \
  X(MapMemory) \
  X(UnmapMemory) \
  X(GetBufferDeviceAddress) \
  X(CreateShaderModule) \
  X(DestroyShaderModule) \
  X(CreatePipelineLayout) \
  X(DestroyPipelineLayout) \
  X(DestroyPipeline) \
  X(CreatePipelineCache) \
  X(DestroyPipelineCache) \
  X(GetPipelineCacheData) \
  X(CreateDescriptorSetLayout) \
  X(DestroyDescriptorSetLayout) \
  X(CreateDescriptorPool) \
  X(DestroyDescriptorPool) \
  X(AllocateDescriptorSets) \
  X(UpdateDescriptorSets) \
  X(CmdBindPipeline) \
  X(CmdBindDescriptorSets) \
  X(CmdPipelineBarrier) \
  X(CmdCopyBuffer) \
  X(CreateComputePipelines) \
  X(CmdDispatch) \
  X(CreateQueryPool) \
  X(DestroyQueryPool) \
  X(CmdResetQueryPool) \
  X(GetQueryPoolResults) \
  X(CmdWriteTimestamp)

// VK_KHR_acceleration_structure, VK_KHR_ray_tracing_pipeline,
// VK_KHR_ray_tracing_maintenance1, VK_KHR_deferred_host_operations (with
// which a pipeline's stages are compiled on several threads): all in the
// required set.
#define SCORE_RT_EXTENSION_FUNCTIONS(X) \
  X(CreateDeferredOperationKHR) \
  X(DestroyDeferredOperationKHR) \
  X(DeferredOperationJoinKHR) \
  X(GetDeferredOperationResultKHR) \
  X(GetDeferredOperationMaxConcurrencyKHR) \
  X(CreateAccelerationStructureKHR) \
  X(DestroyAccelerationStructureKHR) \
  X(GetAccelerationStructureBuildSizesKHR) \
  X(GetAccelerationStructureDeviceAddressKHR) \
  X(CmdBuildAccelerationStructuresKHR) \
  X(CmdCopyAccelerationStructureKHR) \
  X(CmdWriteAccelerationStructuresPropertiesKHR) \
  X(CreateRayTracingPipelinesKHR) \
  X(GetRayTracingShaderGroupHandlesKHR) \
  X(CmdTraceRaysKHR) \
  X(CmdTraceRaysIndirectKHR) \
  X(CmdTraceRaysIndirect2KHR)

#define SCORE_RT_FUNCTIONS(X) \
  SCORE_RT_CORE_FUNCTIONS(X) \
  SCORE_RT_EXTENSION_FUNCTIONS(X)

struct RtFunctions
{
#define SCORE_RT_DECLARE(name) PFN_vk##name name{nullptr};
  SCORE_RT_FUNCTIONS(SCORE_RT_DECLARE)
#undef SCORE_RT_DECLARE

  /// @param resolve PFN_vkVoidFunction(const char* name), e.g.
  ///        vkGetDeviceProcAddr bound to the device.
  template <typename Resolve>
  static RtFunctions load(Resolve&& resolve)
  {
    RtFunctions f;
#define SCORE_RT_LOAD(name) \
  f.name = reinterpret_cast<PFN_vk##name>(resolve("vk" #name));
    SCORE_RT_FUNCTIONS(SCORE_RT_LOAD)
#undef SCORE_RT_LOAD
    return f;
  }

  /// The entry points that did not resolve: empty on a device created with
  /// the ray tracing extensions (RayTracingCaps::available).
  std::vector<const char*> missing() const
  {
    std::vector<const char*> res;
#define SCORE_RT_CHECK(name) \
  if(!name) \
    res.push_back("vk" #name);
    SCORE_RT_FUNCTIONS(SCORE_RT_CHECK)
#undef SCORE_RT_CHECK
    return res;
  }

  bool complete() const
  {
#define SCORE_RT_CHECK(name) \
  if(!name) \
    return false;
    SCORE_RT_FUNCTIONS(SCORE_RT_CHECK)
#undef SCORE_RT_CHECK
    return true;
  }
};
}

#endif
