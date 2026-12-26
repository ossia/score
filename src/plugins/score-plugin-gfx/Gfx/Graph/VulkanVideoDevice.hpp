#pragma once
#include <Gfx/Graph/rt/RayTracingCaps.hpp>

#include <score/gfx/Vulkan.hpp>

#if QT_HAS_VULKAN && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)

#include <QtGui/private/qrhivulkan_p.h>
#include <qvulkanfunctions.h>
#include <vulkan/vulkan.h>

#if __has_include(<vulkan/vulkan_win32.h>)
#include <vulkan/vulkan.h>
#ifdef Q_OS_WIN
#include <vulkan/vulkan_win32.h>
#endif
#endif

#include <Gfx/Graph/rt/VulkanRayTracingDevice.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QVersionNumber>

#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <Gfx/Graph/GpuSelection.hpp>

namespace score::gfx
{
/// Extensions every Qt Quick window's VkDevice asks for (Spout import into a TextureSource); the head of sharedVulkanDeviceExtensions().
inline std::vector<const char*> qtQuickVulkanDeviceExtensions()
{
  return {
      VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
#if defined(_WIN32) && defined(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)
      VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
#endif
      VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
      VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
  };
}

/// A device-level command resolved through @p rhi's own VkDevice: null unless that device enabled its extension (or core version).
inline PFN_vkVoidFunction vulkanDeviceCommand(QRhi& rhi, const char* name)
{
  if(rhi.backend() != QRhi::Vulkan)
    return nullptr;
  auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi.nativeHandles());
  if(!nh || !nh->inst || !nh->dev)
    return nullptr;
  return nh->inst->functions()->vkGetDeviceProcAddr(nh->dev, name);
}
}

#ifdef VK_KHR_video_decode_queue

namespace score::gfx
{

inline double sharedVulkanDeviceTraceClockMs()
{
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

/// SCORE_GFX_NO_VKDEVICE_CACHE=1 sends every caller back to a private
/// per-RenderState VkDevice. An escape hatch for drivers that dislike two
/// QRhis over one device, and the control arm when measuring the cache.
inline bool sharedVulkanDeviceCacheDisabled()
{
  static const bool off
      = qEnvironmentVariableIsSet("SCORE_GFX_NO_VKDEVICE_CACHE");
  return off;
}

/// vkDestroyDevice on @p dev, resolved through @p inst.
inline void destroySharedVulkanDevice(QVulkanInstance* inst, VkDevice dev)
{
  if(!inst || dev == VK_NULL_HANDLE)
    return;
  auto fn = reinterpret_cast<PFN_vkDestroyDevice>(
      inst->getInstanceProcAddr("vkDestroyDevice"));
  if(!fn)
    return;

  const double t0 = sharedVulkanDeviceTraceClockMs();
  fn(dev, nullptr);
}

/**
 * @brief Shared Vulkan device info for FFmpeg + QRhi interop.
 *
 * When Vulkan Video decode or ray tracing is available, we create the VkDevice ourselves
 * with graphics and (if any) video decode queue families enabled, then import
 * it into QRhi. This allows FFmpeg and QRhi to share the same device,
 * enabling zero-copy texture wrapping of decoded AVVkFrame VkImages.
 */
struct SharedVulkanDevice
{
  VkPhysicalDevice physDev{VK_NULL_HANDLE};
  VkDevice dev{VK_NULL_HANDLE};
  VkQueue gfxQueue{VK_NULL_HANDLE};
  uint32_t gfxQueueFamilyIdx{0};
  bool hasVideoDecodeQueue{false};
  /// timelineSemaphore was queried-supported and therefore ENABLED at
  /// device creation (we enable everything the query returns). QRhi-created
  /// devices (Qt < 6.6 path) do NOT enable it — interop fast paths must
  /// check vkinterop::deviceTimelineSemaphoresEnabled().
  bool timelineSemaphores{false};
  uint32_t videoDecodeQueueFamilyIdx{0};

  /// What the device enabled for ray tracing: all false unless it has the
  /// whole required set (VulkanRayTracingDeviceRequest) and the build has
  /// SCORE_HAS_VULKAN_RAYTRACING. SCORE_GFX_NO_RAYTRACING=1 leaves it off.
  RayTracingCaps rayTracing;

  // Persistent storage for extension name strings (FFmpeg needs const char*)
  std::vector<std::string> enabledExtensions;

  // Queue family info for FFmpeg's AVVulkanDeviceContext
  struct QueueFamilyInfo
  {
    uint32_t idx;
    uint32_t count;
    VkQueueFlags flags;
  };
  std::vector<QueueFamilyInfo> queueFamilies;

  void destroy() { destroy(staticVulkanInstance(false)); }

  void destroy(QVulkanInstance* inst)
  {
    destroySharedVulkanDevice(inst, dev);
    dev = VK_NULL_HANDLE;
  }

  explicit operator bool() const { return dev != VK_NULL_HANDLE; }
};

/**
 * @brief Returns the curated list of Vulkan device extensions needed
 *        for Qt QRhi + FFmpeg Vulkan Video + our zero-copy decoders.
 *
 * Used by both createSharedVulkanDevice() and setupHardwareDecoder()
 * to ensure consistent extension reporting.
 */
inline std::vector<const char*> sharedVulkanDeviceExtensions()
{
  auto exts = qtQuickVulkanDeviceExtensions();
  exts.insert(exts.end(), {
      // Qt QRhi requirements
      VK_KHR_SWAPCHAIN_EXTENSION_NAME,
#ifdef VK_KHR_MAINTENANCE_1_EXTENSION_NAME
      VK_KHR_MAINTENANCE_1_EXTENSION_NAME,
#endif
#ifdef VK_KHR_MAINTENANCE_2_EXTENSION_NAME
      VK_KHR_MAINTENANCE_2_EXTENSION_NAME,
#endif
#ifdef VK_KHR_MAINTENANCE_3_EXTENSION_NAME
      VK_KHR_MAINTENANCE_3_EXTENSION_NAME,
#endif
#ifdef VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME
      VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME,
#endif
#ifdef VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME
      VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME,
#endif
#ifdef VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME
      VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME,
#endif
#ifdef VK_KHR_MULTIVIEW_EXTENSION_NAME
      VK_KHR_MULTIVIEW_EXTENSION_NAME,
#endif
#ifdef VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME
      VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME,
#endif
#ifdef VK_KHR_SPIRV_1_4_EXTENSION_NAME
      VK_KHR_SPIRV_1_4_EXTENSION_NAME,
#endif
#ifdef VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME
      VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME,
#endif
      // External memory (DMA-BUF, CUDA interop)
      VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
#ifdef VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME
      VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
#endif
#ifdef VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME
      VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
#endif
#ifdef VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME
      VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME,
#endif
#ifdef VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME
      VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
#endif
#ifdef VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME
      VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
#endif
#ifdef VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
      VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME,
#endif
      // Vulkan Video decode
      VK_KHR_VIDEO_QUEUE_EXTENSION_NAME,
      VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME,
#ifdef VK_KHR_VIDEO_DECODE_H264_EXTENSION_NAME
      VK_KHR_VIDEO_DECODE_H264_EXTENSION_NAME,
#endif
#ifdef VK_KHR_VIDEO_DECODE_H265_EXTENSION_NAME
      VK_KHR_VIDEO_DECODE_H265_EXTENSION_NAME,
#endif
#ifdef VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME
      VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME,
#endif
      // Synchronization
      VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
      VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME,
      // YCbCr
#ifdef VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME
      VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
#endif
#ifdef VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME
      VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
#endif
#ifdef VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME
      VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
#endif
#ifdef VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME
      VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME,
#endif
#ifdef VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME
      VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME,
#endif
#ifdef VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME
      VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME,
#endif
#ifdef VK_KHR_VIDEO_MAINTENANCE_1_EXTENSION_NAME
      VK_KHR_VIDEO_MAINTENANCE_1_EXTENSION_NAME,
#endif
#ifdef VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME
      VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
#endif
#ifdef VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME
      VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
#endif
      // What NVIDIA NGX (DLSS Ray Reconstruction, the process of
      // score-addon-antialiasing) asks of the device, with buffer device
      // address and push descriptors; kept only where the device has them.
      // An add-on cannot add to this list: the device exists before it runs.
      // This is NGX's own answer for that feature
      // (NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements, SDK
      // 310.9.16), which needs the SDK and so cannot be asked from here: the
      // node asks it again when it starts NGX and refuses, naming the
      // extension, should the answer hold one that is not in this list.
      "VK_NVX_binary_import",
      "VK_NVX_image_view_handle",
  });
  return exts;
}

/**
 * @brief Resolve which GPU the shared VkDevice must be created on.
 *
 * An explicit caller request wins, else QT_VK_PHYSICAL_DEVICE_INDEX from the
 * startup environment, else the Graphics settings' GPU, else the first
 * enumerated device; an index past the device count is the first. The Vulkan
 * QRhi score creates use this device, through the shared VkDevice or, without
 * one, by importing the physical device alone. Split out of
 * createSharedVulkanDevice so the device cache can key on the resolved GPU
 * without creating anything.
 */
inline VkPhysicalDevice resolveSharedVulkanPhysicalDevice(
    QVulkanInstance* inst, VkPhysicalDevice preferredPhysDev = VK_NULL_HANDLE)
{
  if(!inst)
    return VK_NULL_HANDLE;
  if(preferredPhysDev != VK_NULL_HANDLE)
    return preferredPhysDev;

  auto* funcs = inst->functions();
  if(!funcs)
    return VK_NULL_HANDLE;

  uint32_t devCount = 0;
  funcs->vkEnumeratePhysicalDevices(inst->vkInstance(), &devCount, nullptr);
  if(devCount == 0)
    return VK_NULL_HANDLE;

  std::vector<VkPhysicalDevice> physDevs(devCount);
  funcs->vkEnumeratePhysicalDevices(inst->vkInstance(), &devCount, physDevs.data());

  static const int envIdx = [] {
    bool ok = false;
    const int idx = qEnvironmentVariableIntValue("QT_VK_PHYSICAL_DEVICE_INDEX", &ok);
    return ok && idx >= 0 ? idx : -1;
  }();
  const int idx = envIdx >= 0 ? envIdx : score::gfx::selectedGpuIndex();
  if(idx < 0)
    return physDevs[0];
  if(uint32_t(idx) < devCount)
    return physDevs[uint32_t(idx)];
  static std::atomic_bool warned{};
  if(!warned.exchange(true))
    qWarning() << "score::gfx: GPU" << idx << "is not one of the" << devCount
               << "Vulkan devices; using GPU 0";
  return physDevs[0];
}

/**
 * @brief Create a VkDevice with video decode queue and ray tracing support.
 *
 * Creates a VkDevice with queues from ALL available queue families
 * (graphics, compute, transfer, video decode, etc.) and enables
 * ALL available device extensions and features. This ensures
 * compatibility with both Qt's QRhi and FFmpeg's Vulkan hwcontext.
 *
 * Returns empty SharedVulkanDevice if the GPU has neither video decode nor
 * ray tracing, or if device creation fails. In that case, caller should fall back
 * to normal QRhi device creation.
 */
/// If preferredPhysDev is non-null, use that GPU. Otherwise use the first one.
inline SharedVulkanDevice createSharedVulkanDevice(
    QVulkanInstance* inst, VkPhysicalDevice preferredPhysDev = VK_NULL_HANDLE)
{
  SharedVulkanDevice result;
  if(!inst)
    return result;

  auto* funcs = inst->functions();
  if(!funcs)
    return result;

  // --- Pick physical device (prefer discrete GPU) ---

  // Use the caller-specified physical device (matching QRhi's GPU),
  // else honour QT_VK_PHYSICAL_DEVICE_INDEX (the same env QRhi's own
  // device selection respects — critical on multi-GPU boxes where CUDA
  // interop pins the workload to one specific GPU), else the first one.
  result.physDev = resolveSharedVulkanPhysicalDevice(inst, preferredPhysDev);
  if(result.physDev == VK_NULL_HANDLE)
    return result;

  uint32_t qfCount = 0;
  funcs->vkGetPhysicalDeviceQueueFamilyProperties(
      result.physDev, &qfCount, nullptr);
  if(qfCount == 0)
    return result;

  std::vector<VkQueueFamilyProperties> qfProps(qfCount);
  funcs->vkGetPhysicalDeviceQueueFamilyProperties(
      result.physDev, &qfCount, qfProps.data());

  bool foundGfx = false;
  for(uint32_t i = 0; i < qfCount; i++)
  {
    if(!foundGfx && (qfProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
    {
      result.gfxQueueFamilyIdx = i;
      foundGfx = true;
    }
    if(qfProps[i].queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR)
    {
      result.hasVideoDecodeQueue = true;
      result.videoDecodeQueueFamilyIdx = i;
    }
  }

  if(!foundGfx)
    return {};

  // --- Enumerate available device extensions ---

  uint32_t extCount = 0;
  funcs->vkEnumerateDeviceExtensionProperties(
      result.physDev, nullptr, &extCount, nullptr);
  std::vector<VkExtensionProperties> avail(extCount);
  funcs->vkEnumerateDeviceExtensionProperties(
      result.physDev, nullptr, &extCount, avail.data());

  auto hasExt = [&](const char* name) {
    for(auto& e : avail)
      if(std::strcmp(e.extensionName, name) == 0)
        return true;
    return false;
  };

  // Only enable extensions that are actually available from the curated list.
  // Use string literal pointers directly — DO NOT copy into std::string
  // then take c_str(), as vector<string> reallocation invalidates all
  // previous c_str() pointers (caused vkCreateDevice to get garbage names).
  auto wantedExtensions = sharedVulkanDeviceExtensions();
  std::vector<const char*> extPtrs;
  for(auto* ext : wantedExtensions)
  {
    if(hasExt(ext))
    {
      result.enabledExtensions.push_back(ext);
      extPtrs.push_back(ext); // ext is a string literal, always valid
    }
  }

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  // Ray tracing: selected here, enabled below once its features are known.
  // SCORE_GFX_NO_RAYTRACING=1 turns it off; =0 does not.
  VulkanRayTracingDeviceRequest rayTracing;
  if(!VulkanRayTracingDeviceRequest::disabledByEnvironmentValue(
         qgetenv("SCORE_GFX_NO_RAYTRACING").constData()))
  {
    VkPhysicalDeviceProperties deviceProps{};
    funcs->vkGetPhysicalDeviceProperties(result.physDev, &deviceProps);
    const QVersionNumber instanceVersion = inst->apiVersion();
    rayTracing.select(
        VK_MAKE_API_VERSION(
            0, instanceVersion.majorVersion(), instanceVersion.minorVersion(),
            instanceVersion.microVersion()),
        deviceProps.apiVersion, hasExt);
  }
#endif

  // --- Query and enable ALL supported features ---

  auto vkGetPhysicalDeviceFeatures2Fn
      = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
          inst->getInstanceProcAddr("vkGetPhysicalDeviceFeatures2"));
  if(!vkGetPhysicalDeviceFeatures2Fn)
    return {};

  // Build feature chain: Vulkan 1.1 → 1.2 → 1.3
  VkPhysicalDeviceVulkan13Features vk13{};
  vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;

  VkPhysicalDeviceVulkan12Features vk12{};
  vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  vk12.pNext = &vk13;

  VkPhysicalDeviceVulkan11Features vk11{};
  vk11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  vk11.pNext = &vk12;

  VkPhysicalDeviceFeatures2 features2{};
  features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features2.pNext = &vk11;

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  rayTracing.chain(features2);
#endif

  // Query fills all fields with what the device supports
  vkGetPhysicalDeviceFeatures2Fn(result.physDev, &features2);
  result.timelineSemaphores = vk12.timelineSemaphore == VK_TRUE;

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  // All of ray tracing or none of it: a device missing one required feature
  // gets the chain it had before, and no extension is added below.
  const bool hasRayTracing = rayTracing.resolve(features2, vk12);
#else
  constexpr bool hasRayTracing = false;
#endif

  // A device of our own is only worth it for what QRhi does not ask of its own.
  if(!result.hasVideoDecodeQueue && !hasRayTracing)
    return {};

  // Do not enable the robustness features: they force bounds-checked GPU
  // memory access on every operation, a documented slow path on several
  // drivers, and nothing in score or the interop paths relies on them.
  features2.features.robustBufferAccess = VK_FALSE;
  vk13.robustImageAccess = VK_FALSE;

  // --- Create queue infos (1 queue per family) ---

  std::vector<VkDeviceQueueCreateInfo> queueInfos;
  float priority = 1.0f;
  for(uint32_t i = 0; i < qfCount; i++)
  {
    VkDeviceQueueCreateInfo qi{};
    qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qi.queueFamilyIndex = i;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    queueInfos.push_back(qi);

    result.queueFamilies.push_back(
        {i, 1, qfProps[i].queueFlags});
  }

  // --- Create VkDevice ---

  VkDeviceCreateInfo devInfo{};
  devInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  devInfo.pNext = &features2; // Features via pNext, not pEnabledFeatures
  devInfo.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
  devInfo.pQueueCreateInfos = queueInfos.data();
  devInfo.enabledExtensionCount = static_cast<uint32_t>(extPtrs.size());
  devInfo.ppEnabledExtensionNames = extPtrs.data();

  auto vkCreateDeviceFn = reinterpret_cast<PFN_vkCreateDevice>(
      inst->getInstanceProcAddr("vkCreateDevice"));
  if(!vkCreateDeviceFn)
    return {};

  const double t0 = sharedVulkanDeviceTraceClockMs();
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  // With the ray tracing extensions; should the driver refuse them after
  // having advertised them, once more as the device was created before.
  VkResult vkResult = rayTracing.createDevice(
      features2, devInfo, extPtrs,
      [&](const VkDeviceCreateInfo& info) {
        return vkCreateDeviceFn(result.physDev, &info, nullptr, &result.dev);
      },
      [](VkResult failed) {
        qWarning() << "createSharedVulkanDevice: vkCreateDevice failed with the ray "
                      "tracing extensions:"
                   << failed << "- creating the device without ray tracing";
      });
  result.enabledExtensions.assign(extPtrs.begin(), extPtrs.end());
#else
  VkResult vkResult
      = vkCreateDeviceFn(result.physDev, &devInfo, nullptr, &result.dev);
#endif
  if(vkResult != VK_SUCCESS)
  {
    qDebug() << "createSharedVulkanDevice: vkCreateDevice failed:" << vkResult;
    result.dev = VK_NULL_HANDLE;
    return {};
  }

#if defined(SCORE_HAS_VULKAN_RAYTRACING)
  {
    auto vkGetPhysicalDeviceProperties2Fn
        = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            inst->getInstanceProcAddr("vkGetPhysicalDeviceProperties2"));
    result.rayTracing = rayTracing.caps(vk12, [&](VkPhysicalDeviceProperties2& props2) {
      if(vkGetPhysicalDeviceProperties2Fn)
        vkGetPhysicalDeviceProperties2Fn(result.physDev, &props2);
    });
  }
#endif

  // --- Get graphics queue ---

  auto vkGetDeviceQueueFn = reinterpret_cast<PFN_vkGetDeviceQueue>(
      inst->getInstanceProcAddr("vkGetDeviceQueue"));
  if(vkGetDeviceQueueFn)
    vkGetDeviceQueueFn(
        result.dev, result.gfxQueueFamilyIdx, 0, &result.gfxQueue);

  return result;
}

/**
 * @brief Process-wide cache of imported VkDevices, keyed by (VkInstance, GPU).
 *
 * vkCreateDevice on the curated extension/feature set is expensive, and so is
 * vkDestroyDevice; paying both on every shader-preview selection froze the GUI
 * thread for the duration of each click. Entries are refcounted, but a
 * refcount of zero does NOT destroy: selecting a preview tears the old
 * BackgroundNode down before building the new one, so a destroy-at-zero cache
 * would drop to zero and back to one across every transition and save nothing.
 * The cache instead owns the device for the process lifetime and releases it
 * from a qAddPostRoutine at shutdown, so a preview-to-preview transition never
 * touches the driver at all.
 *
 * Keyed on the GPU as well as the instance: createSharedVulkanDevice honours
 * QT_VK_PHYSICAL_DEVICE_INDEX and a caller-chosen preferredPhysDev, and handing
 * back a device for the wrong GPU on a multi-GPU box would be silent corruption.
 */
class SharedVulkanDeviceCache;
inline SharedVulkanDeviceCache& sharedVulkanDeviceCache();

class SharedVulkanDeviceCache
{
public:
  /// Returns a device for @p inst on the resolved GPU with its refcount
  /// incremented, or an empty device if none can be made — in which case the
  /// caller must fall back to letting QRhi create its own, exactly as it does
  /// for an uncached createSharedVulkanDevice() failure.
  SharedVulkanDevice
  acquire(QVulkanInstance* inst, VkPhysicalDevice preferredPhysDev = VK_NULL_HANDLE)
  {
    if(!inst)
      return {};

    const VkPhysicalDevice physDev
        = resolveSharedVulkanPhysicalDevice(inst, preferredPhysDev);
    if(physDev == VK_NULL_HANDLE)
      return {};

    std::lock_guard lock{m_mutex};
    for(auto& e : m_entries)
    {
      if(e.inst == inst && e.device.physDev == physDev)
      {
        e.refcount++;
        return e.device;
      }
    }

    SharedVulkanDevice dev = createSharedVulkanDevice(inst, physDev);
    if(!dev)
    {
      return {};
    }

    m_created++;
    m_entries.push_back(Entry{.inst = inst, .device = dev, .refcount = 1});
    // Per creation rather than once per process: Qt runs each post routine at
    // most once, and a process that boots a second QCoreApplication (the tests
    // do) would otherwise leave its second device undestroyed.
    qAddPostRoutine([] { sharedVulkanDeviceCache().shutdown(); });
    return dev;
  }

  /// Drops one reference. The device stays alive: see the class docs.
  void release(VkDevice dev)
  {
    if(dev == VK_NULL_HANDLE)
      return;
    std::lock_guard lock{m_mutex};
    for(auto& e : m_entries)
    {
      if(e.device.dev == dev)
      {
        if(e.refcount > 0)
          e.refcount--;
        return;
      }
    }
  }

  /// Destroys every idle cached device. Called from a qAddPostRoutine, i.e.
  /// after the widgets that hold references are gone but while the
  /// QVulkanInstance is still alive.
  void shutdown()
  {
    std::lock_guard lock{m_mutex};
    std::vector<Entry> stillUsed;
    for(auto& e : m_entries)
    {
      if(e.refcount != 0)
      {
        // Destroying under a live QRhi would be a use-after-free. Keep the
        // entry so a later acquire hands back the device its holders are
        // already using rather than making a second one.
        qWarning() << "SharedVulkanDeviceCache: device still referenced at "
                      "shutdown, refcount ="
                   << e.refcount;
        stillUsed.push_back(e);
        continue;
      }
      e.device.destroy(e.inst);
    }
    m_entries = std::move(stillUsed);
    m_created = int(m_entries.size());
  }

  /// How many times the cache called vkCreateDevice for the devices it
  /// currently holds — reset by shutdown(), so this counts one application
  /// session. The point of the cache is that it stays at 1 no matter how many
  /// previews that session opens.
  int createdDeviceCount() const
  {
    std::lock_guard lock{m_mutex};
    return m_created;
  }

private:
  struct Entry
  {
    QVulkanInstance* inst{};
    SharedVulkanDevice device;
    int refcount{};
  };

  mutable std::mutex m_mutex;
  std::vector<Entry> m_entries;
  int m_created{};
};

inline SharedVulkanDeviceCache& sharedVulkanDeviceCache()
{
  static SharedVulkanDeviceCache cache;
  return cache;
}

} // namespace score::gfx

#endif // VK_KHR_video_decode_queue
#endif // QT_HAS_VULKAN
