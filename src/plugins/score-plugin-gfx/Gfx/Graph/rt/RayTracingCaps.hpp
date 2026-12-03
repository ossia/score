#pragma once
#include <cstdint>

namespace score::gfx
{
/**
 * @brief What the VkDevice behind a RenderState enabled for ray tracing.
 *
 * Filled by createSharedVulkanDevice (Gfx/Graph/rt/VulkanRayTracingDevice.hpp)
 * from what the device reported and what was then enabled; all false / zero on
 * every other backend, on a QRhi-created VkDevice, and in a build without
 * SCORE_HAS_VULKAN_RAYTRACING. No Vulkan type here: RenderState.hpp includes
 * this on every platform.
 */
struct RayTracingCaps
{
  // The required set is enabled as a whole or not at all: acceleration
  // structures, ray tracing pipelines, ray queries, deferred host operations,
  // pipeline libraries, ray tracing maintenance1, position fetch, with the
  // buffer device address and descriptor indexing features they depend on.
  bool available{false};

  // Optional, each enabled when the device has it.
  bool invocationReorder{false}; // VK_EXT_ray_tracing_invocation_reorder (SER)
  bool invocationReorderReorders{false}; // the device does reorder, not only accept
  bool opacityMicromap{false}; // VK_EXT_opacity_micromap
  bool pipelineLibraryGroupHandles{false}; // VK_{KHR,EXT}_pipeline_library_group_handles

  // Optional features of the required extensions.
  bool traceRaysIndirect{false};
  bool traceRaysIndirect2{false};
  bool primitiveCulling{false};
  bool accelerationStructureUpdateAfterBind{false};
  bool scalarBlockLayout{false};

  // VK_MAKE_API_VERSION values. The usable core version is the smaller of the
  // two: the instance's comes from the Vulkan loader, not from the driver.
  uint32_t instanceApiVersion{0};
  uint32_t deviceApiVersion{0};

  // VkPhysicalDeviceRayTracingPipelinePropertiesKHR
  uint32_t shaderGroupHandleSize{0};
  uint32_t shaderGroupBaseAlignment{0};
  uint32_t shaderGroupHandleAlignment{0};
  uint32_t maxShaderGroupStride{0};
  uint32_t maxRayRecursionDepth{0};
  uint32_t maxRayHitAttributeSize{0};
  uint32_t maxRayDispatchInvocationCount{0};

  // VkPhysicalDeviceAccelerationStructurePropertiesKHR
  uint32_t minAccelerationStructureScratchOffsetAlignment{0};
  uint64_t maxGeometryCount{0};
  uint64_t maxInstanceCount{0};
  uint64_t maxPrimitiveCount{0};

  // VkPhysicalDeviceLimits: nanoseconds per tick of a timestamp query; 0 when
  // the device has no timestamps on every graphics and compute queue.
  float timestampPeriod{0.f};

  // VkPhysicalDeviceRayTracingInvocationReorderPropertiesEXT (0 without SER)
  uint32_t maxShaderBindingTableRecordIndex{0};
};
}
