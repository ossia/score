#pragma once
#include <Gfx/Graph/rt/RayTracingCaps.hpp>

#include <score/gfx/Vulkan.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace score::gfx
{
/**
 * @brief The ray tracing part of the shared VkDevice's creation.
 *
 * createSharedVulkanDevice drives it in five steps around its own
 * query-then-enable feature chain:
 *
 *   select()        which extensions the device has: the required set as a
 *                   whole, then the optional ones. Nothing is selected when
 *                   one required extension is missing or when the smaller of
 *                   the instance and device versions is below Vulkan 1.3.
 *   chain()         put the feature structs of the selected extensions in
 *                   front of the VkPhysicalDeviceFeatures2 chain, before the
 *                   query.
 *   resolve()       after the query: drop everything when a required feature
 *                   came back false, otherwise turn off the features nothing
 *                   uses.
 *   createDevice()  vkCreateDevice with the selected extensions added; when
 *                   that fails, once more without ray tracing.
 *   caps()          what was enabled, for RenderState::Caps.
 *
 * A device on which select(), resolve() or the first vkCreateDevice gives up
 * is created exactly as it was before this code existed: no extension added,
 * no struct in the chain.
 *
 * Neither copyable nor movable: chain() links the feature structs below to
 * each other and to the caller's chain by address.
 */
struct VulkanRayTracingDeviceRequest
{
  VulkanRayTracingDeviceRequest() = default;
  VulkanRayTracingDeviceRequest(const VulkanRayTracingDeviceRequest&) = delete;
  VulkanRayTracingDeviceRequest& operator=(const VulkanRayTracingDeviceRequest&) = delete;

  VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructure{};
  VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayTracingPipeline{};
  VkPhysicalDeviceRayQueryFeaturesKHR rayQuery{};
  VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR maintenance1{};
  VkPhysicalDeviceRayTracingPositionFetchFeaturesKHR positionFetch{};
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT invocationReorder{};
#endif
#if defined(VK_EXT_opacity_micromap)
  VkPhysicalDeviceOpacityMicromapFeaturesEXT opacityMicromap{};
#endif
#if defined(VK_EXT_pipeline_library_group_handles)
  // The KHR extension is a promotion of the EXT one: same struct, same sType.
  VkPhysicalDevicePipelineLibraryGroupHandlesFeaturesEXT groupHandles{};
#endif

  // String literals, in the order they are handed to vkCreateDevice.
  std::vector<const char*> extensions;

  bool selected{false};
  bool hasInvocationReorder{false};
  bool hasOpacityMicromap{false};
  bool hasGroupHandles{false};

  static std::vector<const char*> requiredExtensions()
  {
    return {
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_RAY_QUERY_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME,
    };
  }

  /**
   * Whether a value of SCORE_GFX_NO_RAYTRACING turns ray tracing off: any
   * value does, except those that say no. Unset (null), empty, a number equal
   * to zero ("0", "00", "0.0"), "false", "off" and "no" (in any case) leave it
   * on.
   */
  static bool disabledByEnvironmentValue(const char* value) noexcept
  {
    if(!value)
      return false;
    std::string_view v{value};
    while(!v.empty() && std::isspace((unsigned char)v.front()))
      v.remove_prefix(1);
    while(!v.empty() && std::isspace((unsigned char)v.back()))
      v.remove_suffix(1);
    if(v.empty())
      return false;
    for(std::string_view no : {"false", "off", "no"})
      if(std::equal(v.begin(), v.end(), no.begin(), no.end(), [](char a, char b) {
           return std::tolower((unsigned char)a) == b;
         }))
        return false;
    // A number, all of it: zero or not.
    const std::string text{v};
    char* end = nullptr;
    const double number = std::strtod(text.c_str(), &end);
    if(end == text.c_str() + text.size())
      return number != 0.;
    return true;
  }

  /// The core version the device can be used at: the instance's comes from
  /// the Vulkan loader and may be older than the driver's.
  static constexpr uint32_t usableApiVersion(
      uint32_t instanceApiVersion, uint32_t deviceApiVersion) noexcept
  {
    return instanceApiVersion < deviceApiVersion ? instanceApiVersion : deviceApiVersion;
  }

  /**
   * @param instanceApiVersion the version the VkInstance was created for
   *        (VK_MAKE_API_VERSION; 0 when it was not set, which is Vulkan 1.0).
   * @param deviceApiVersion VkPhysicalDeviceProperties::apiVersion.
   * @param hasExt bool(const char*): the device exposes that extension.
   */
  template <typename HasExt>
  void select(uint32_t instanceApiVersion, uint32_t deviceApiVersion, HasExt&& hasExt)
  {
    reset();
    m_instanceApiVersion = instanceApiVersion;
    m_deviceApiVersion = deviceApiVersion;

    // SPIR-V 1.6, which the ray tracing stages are compiled to, is Vulkan 1.3.
    if(usableApiVersion(instanceApiVersion, deviceApiVersion) < VK_API_VERSION_1_3)
      return;

    const auto required = requiredExtensions();
    for(const char* ext : required)
      if(!hasExt(ext))
        return;

    selected = true;
    extensions = required;

#if defined(VK_EXT_ray_tracing_invocation_reorder)
    if(hasExt(VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME))
    {
      hasInvocationReorder = true;
      extensions.push_back(VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME);
    }
#endif
#if defined(VK_EXT_opacity_micromap)
    if(hasExt(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME))
    {
      hasOpacityMicromap = true;
      extensions.push_back(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
    }
#endif
#if defined(VK_EXT_pipeline_library_group_handles)
#if defined(VK_KHR_pipeline_library_group_handles)
    if(hasExt(VK_KHR_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME))
    {
      hasGroupHandles = true;
      extensions.push_back(VK_KHR_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME);
    }
    else
#endif
        if(hasExt(VK_EXT_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME))
    {
      hasGroupHandles = true;
      extensions.push_back(VK_EXT_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME);
    }
#endif
  }

  /// Links the selected feature structs in front of @p features2's chain.
  void chain(VkPhysicalDeviceFeatures2& features2)
  {
    if(!selected)
      return;

    void* next = features2.pNext;
    auto link = [&next](auto& s, VkStructureType type) {
      s.sType = type;
      s.pNext = next;
      next = &s;
    };

#if defined(VK_EXT_pipeline_library_group_handles)
    if(hasGroupHandles)
      link(
          groupHandles,
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_LIBRARY_GROUP_HANDLES_FEATURES_EXT);
#endif
#if defined(VK_EXT_opacity_micromap)
    if(hasOpacityMicromap)
      link(opacityMicromap, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT);
#endif
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    if(hasInvocationReorder)
      link(
          invocationReorder,
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT);
#endif
    link(
        positionFetch,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR);
    link(maintenance1, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_MAINTENANCE_1_FEATURES_KHR);
    link(rayQuery, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
    link(rayTracingPipeline, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR);
    link(
        accelerationStructure,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);

    m_chainedBefore = features2.pNext;
    m_chained = true;
    features2.pNext = next;
  }

  /**
   * After vkGetPhysicalDeviceFeatures2 filled the chain. @p vk12 is the
   * caller's VkPhysicalDeviceVulkan12Features of the same query: the
   * acceleration structure extension depends on its bufferDeviceAddress and
   * descriptor indexing features, which the caller enables as queried.
   *
   * Returns false, with the chain and the extension list restored to what
   * they were without ray tracing, when a required feature is missing.
   */
  bool resolve(VkPhysicalDeviceFeatures2& features2, const VkPhysicalDeviceVulkan12Features& vk12)
  {
    if(!selected)
      return false;

    const bool ok
        = accelerationStructure.accelerationStructure
          && rayTracingPipeline.rayTracingPipeline && rayQuery.rayQuery
          && maintenance1.rayTracingMaintenance1 && positionFetch.rayTracingPositionFetch
          && vk12.bufferDeviceAddress && vk12.descriptorIndexing
          && vk12.runtimeDescriptorArray
          && vk12.shaderSampledImageArrayNonUniformIndexing
          && vk12.shaderStorageBufferArrayNonUniformIndexing;
    if(!ok)
    {
      drop(features2);
      return false;
    }

    // Host-side builds are deprecated (device builds only), and capture /
    // replay is a tool feature that costs on the normal path.
    accelerationStructure.accelerationStructureHostCommands = VK_FALSE;
    accelerationStructure.accelerationStructureCaptureReplay = VK_FALSE;
    rayTracingPipeline.rayTracingPipelineShaderGroupHandleCaptureReplay = VK_FALSE;
    rayTracingPipeline.rayTracingPipelineShaderGroupHandleCaptureReplayMixed = VK_FALSE;
#if defined(VK_EXT_opacity_micromap)
    if(hasOpacityMicromap)
    {
      opacityMicromap.micromapHostCommands = VK_FALSE;
      opacityMicromap.micromapCaptureReplay = VK_FALSE;
    }
#endif
    return true;
  }

  /**
   * Creates the device. @p extensionNames holds the extensions enabled without
   * ray tracing; the selected ones are appended, and @p info is pointed at the
   * list. @p create is VkResult(const VkDeviceCreateInfo&), the vkCreateDevice
   * call; @p info.pNext is expected to lead to @p features2.
   *
   * When the creation fails with the ray tracing set, @p warn (void(VkResult))
   * is called once and the device is created a second time as it would have
   * been without this code: @p extensionNames back to what it held,
   * @p features2's chain without the ray tracing structs. The request is then
   * unselected, so caps() says unavailable.
   *
   * Returns the result of the last creation; @p extensionNames is what it was
   * given.
   */
  template <typename Create, typename Warn>
  VkResult createDevice(
      VkPhysicalDeviceFeatures2& features2, VkDeviceCreateInfo& info,
      std::vector<const char*>& extensionNames, Create&& create, Warn&& warn)
  {
    const std::size_t withoutRayTracing = extensionNames.size();
    const auto point = [&] {
      info.enabledExtensionCount = static_cast<uint32_t>(extensionNames.size());
      info.ppEnabledExtensionNames = extensionNames.data();
    };

    if(selected)
      extensionNames.insert(extensionNames.end(), extensions.begin(), extensions.end());
    point();
    const VkResult first = create(static_cast<const VkDeviceCreateInfo&>(info));
    if(first == VK_SUCCESS || !selected)
      return first;

    warn(first);
    extensionNames.resize(withoutRayTracing);
    drop(features2);
    point();
    return create(static_cast<const VkDeviceCreateInfo&>(info));
  }

  /**
   * The features and extensions the device was created with, its limits, and
   * the two API versions (also when ray tracing is unavailable).
   * @p properties is void(VkPhysicalDeviceProperties2&), the
   * vkGetPhysicalDeviceProperties2 call; only called when available.
   */
  template <typename Properties>
  RayTracingCaps
  caps(const VkPhysicalDeviceVulkan12Features& vk12, Properties&& properties) const
  {
    RayTracingCaps c = caps(vk12);
    if(c.available)
    {
      Limits limits;
      VkPhysicalDeviceProperties2 props2{};
      props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
      limits.chain(props2, c);
      properties(props2);
      limits.read(c);
      if(props2.properties.limits.timestampComputeAndGraphics)
        c.timestampPeriod = props2.properties.limits.timestampPeriod;
    }
    return c;
  }

  /// The same without the limits.
  RayTracingCaps caps(const VkPhysicalDeviceVulkan12Features& vk12) const
  {
    RayTracingCaps c;
    c.instanceApiVersion = m_instanceApiVersion;
    c.deviceApiVersion = m_deviceApiVersion;
    if(!selected)
      return c;
    c.available = true;
    c.traceRaysIndirect = rayTracingPipeline.rayTracingPipelineTraceRaysIndirect;
    c.traceRaysIndirect2 = maintenance1.rayTracingPipelineTraceRaysIndirect2;
    c.primitiveCulling = rayTracingPipeline.rayTraversalPrimitiveCulling;
    c.accelerationStructureUpdateAfterBind
        = accelerationStructure.descriptorBindingAccelerationStructureUpdateAfterBind;
    c.scalarBlockLayout = vk12.scalarBlockLayout;
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    c.invocationReorder
        = hasInvocationReorder && invocationReorder.rayTracingInvocationReorder;
#endif
#if defined(VK_EXT_opacity_micromap)
    c.opacityMicromap = hasOpacityMicromap && opacityMicromap.micromap;
#endif
#if defined(VK_EXT_pipeline_library_group_handles)
    c.pipelineLibraryGroupHandles
        = hasGroupHandles && groupHandles.pipelineLibraryGroupHandles;
#endif
    return c;
  }

  /// Chains the property structs matching @p c in front of @p props2; after
  /// vkGetPhysicalDeviceProperties2, readLimits() copies them into the caps.
  struct Limits
  {
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR pipeline{};
    VkPhysicalDeviceAccelerationStructurePropertiesKHR accelerationStructure{};
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    VkPhysicalDeviceRayTracingInvocationReorderPropertiesEXT invocationReorder{};
#endif

    void chain(VkPhysicalDeviceProperties2& props2, const RayTracingCaps& c)
    {
      pipeline.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
      pipeline.pNext = props2.pNext;
      accelerationStructure.sType
          = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
      accelerationStructure.pNext = &pipeline;
      props2.pNext = &accelerationStructure;
#if defined(VK_EXT_ray_tracing_invocation_reorder)
      if(c.invocationReorder)
      {
        invocationReorder.sType
            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_EXT;
        invocationReorder.pNext = props2.pNext;
        props2.pNext = &invocationReorder;
      }
#else
      (void)c;
#endif
    }

    void read(RayTracingCaps& c) const
    {
      c.shaderGroupHandleSize = pipeline.shaderGroupHandleSize;
      c.shaderGroupBaseAlignment = pipeline.shaderGroupBaseAlignment;
      c.shaderGroupHandleAlignment = pipeline.shaderGroupHandleAlignment;
      c.maxShaderGroupStride = pipeline.maxShaderGroupStride;
      c.maxRayRecursionDepth = pipeline.maxRayRecursionDepth;
      c.maxRayHitAttributeSize = pipeline.maxRayHitAttributeSize;
      c.maxRayDispatchInvocationCount = pipeline.maxRayDispatchInvocationCount;
      c.minAccelerationStructureScratchOffsetAlignment
          = accelerationStructure.minAccelerationStructureScratchOffsetAlignment;
      c.maxGeometryCount = accelerationStructure.maxGeometryCount;
      c.maxInstanceCount = accelerationStructure.maxInstanceCount;
      c.maxPrimitiveCount = accelerationStructure.maxPrimitiveCount;
#if defined(VK_EXT_ray_tracing_invocation_reorder)
      if(c.invocationReorder)
      {
        c.invocationReorderReorders
            = invocationReorder.rayTracingInvocationReorderReorderingHint
              == VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
        c.maxShaderBindingTableRecordIndex
            = invocationReorder.maxShaderBindingTableRecordIndex;
      }
#endif
    }
  };

private:
  // Back to nothing selected; the versions select() saw are kept.
  void reset()
  {
    accelerationStructure = {};
    rayTracingPipeline = {};
    rayQuery = {};
    maintenance1 = {};
    positionFetch = {};
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    invocationReorder = {};
#endif
#if defined(VK_EXT_opacity_micromap)
    opacityMicromap = {};
#endif
#if defined(VK_EXT_pipeline_library_group_handles)
    groupHandles = {};
#endif
    extensions.clear();
    selected = false;
    hasInvocationReorder = false;
    hasOpacityMicromap = false;
    hasGroupHandles = false;
    m_chained = false;
    m_chainedBefore = nullptr;
  }

  // Takes the ray tracing structs out of the chain they were put in front of.
  void drop(VkPhysicalDeviceFeatures2& features2)
  {
    if(m_chained)
      features2.pNext = m_chainedBefore;
    reset();
  }

  void* m_chainedBefore{nullptr};
  bool m_chained{false};
  uint32_t m_instanceApiVersion{0};
  uint32_t m_deviceApiVersion{0};
};
}

#endif
