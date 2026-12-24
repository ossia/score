#pragma once
#include <Gfx/Graph/SceneTlasRequest.hpp>
#include <Gfx/Graph/rt/RayTracingCaps.hpp>
#include <Gfx/Graph/rt/RtFunctions.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <QtGui/private/qrhi_p.h>
#include <QtGui/private/qrhivulkan_p.h>
#include <qvulkanfunctions.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace score::gfx
{
/**
 * @brief What the ray tracing layer needs of the VkDevice behind a QRhi.
 */
struct RtDevice
{
  VkPhysicalDevice physDev{VK_NULL_HANDLE};
  VkDevice dev{VK_NULL_HANDLE};
  RtFunctions vk;
  VkPhysicalDeviceMemoryProperties memory{};
  // What the device enabled, and its limits: the alignments of scratch space
  // and of the shader binding table, the recursion depth, the handle size.
  RayTracingCaps caps;
  // What the header of a pipeline cache's data names (VkPhysicalDeviceProperties):
  // data written by another device or driver version is not for this one.
  // All zero when the device was not made from a QRhi.
  uint32_t vendorId{0};
  uint32_t deviceId{0};
  uint8_t pipelineCacheUuid[VK_UUID_SIZE]{};
  // Its memory is the computer's: an integrated device, or the CPU.
  bool sharedMemory{false};
  // Null when the device does not have VK_EXT_memory_budget.
  PFN_vkGetPhysicalDeviceMemoryProperties2 memoryProperties2{};

  /// The largest device-local heap, or -1.
  int deviceLocalHeap() const noexcept
  {
    int best = -1;
    for(uint32_t i = 0; i < memory.memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; i++)
      if((memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
         && (best < 0 || memory.memoryHeaps[i].size > memory.memoryHeaps[best].size))
        best = int(i);
    return best;
  }

  /// What the driver says of that heap now.
  RtHeapUse deviceLocalHeapUse() const noexcept
  {
    const int heap = deviceLocalHeap();
    if(!memoryProperties2 || heap < 0)
      return {};
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    props.pNext = &budget;
    memoryProperties2(physDev, &props);
    return {budget.heapBudget[heap], budget.heapUsage[heap]};
  }

  explicit operator bool() const noexcept
  {
    return dev != VK_NULL_HANDLE && vk.complete();
  }

  /**
   * The device behind handles, when it can trace rays: created with the ray
   * tracing extensions (@p caps.available, from RenderState::caps.rayTracing)
   * and resolving every entry point.
   *
   * The caps are part of the answer. Resolving the entry points says the
   * driver has the commands, not that this device enabled the extensions
   * they belong to, and calling them on a device that did not is undefined.
   *
   * @param resolve PFN_vkVoidFunction(const char*): vkGetDeviceProcAddr on
   *        @p dev.
   */
  template <typename Resolve>
  static RtDevice fromDevice(
      const RayTracingCaps& caps, VkPhysicalDevice physDev, VkDevice dev,
      const VkPhysicalDeviceMemoryProperties& memory, Resolve&& resolve)
  {
    RtDevice d;
    if(!caps.available || physDev == VK_NULL_HANDLE || dev == VK_NULL_HANDLE)
      return d;
    d.vk = RtFunctions::load(resolve);
    if(!d.vk.complete())
    {
      d.vk = {};
      return d;
    }
    d.physDev = physDev;
    d.dev = dev;
    d.memory = memory;
    d.caps = caps;
    return d;
  }

  /// Empty unless @p rhi is a Vulkan QRhi on a device that can trace rays;
  /// see fromDevice.
  static RtDevice fromRhi(QRhi& rhi, const RayTracingCaps& caps)
  {
    if(!caps.available || rhi.backend() != QRhi::Vulkan)
      return {};
    auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi.nativeHandles());
    if(!nh || !nh->inst || !nh->dev || !nh->physDev)
      return {};
    auto* funcs = nh->inst->functions();
    if(!funcs)
      return {};

    VkPhysicalDeviceMemoryProperties memory{};
    funcs->vkGetPhysicalDeviceMemoryProperties(nh->physDev, &memory);
    const VkDevice dev = nh->dev;
    RtDevice d = fromDevice(caps, nh->physDev, dev, memory, [funcs, dev](const char* name) {
      return funcs->vkGetDeviceProcAddr(dev, name);
    });
    VkPhysicalDeviceProperties props{};
    funcs->vkGetPhysicalDeviceProperties(nh->physDev, &props);
    d.vendorId = props.vendorID;
    d.deviceId = props.deviceID;
    std::memcpy(d.pipelineCacheUuid, props.pipelineCacheUUID, VK_UUID_SIZE);
    d.sharedMemory = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
                     || props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    // A query of the physical device: the extension has to be there, not to
    // be enabled on the VkDevice.
    uint32_t count = 0;
    funcs->vkEnumerateDeviceExtensionProperties(nh->physDev, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    funcs->vkEnumerateDeviceExtensionProperties(
        nh->physDev, nullptr, &count, extensions.data());
    extensions.resize(count);
    for(const auto& e : extensions)
      if(std::strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0)
        d.memoryProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
            nh->inst->getInstanceProcAddr("vkGetPhysicalDeviceMemoryProperties2"));
    return d;
  }
};

/// The first memory type allowed by @p typeBits that has all of @p required,
/// preferring one that also has all of @p preferred.
inline std::optional<uint32_t> rtFindMemoryType(
    const VkPhysicalDeviceMemoryProperties& memory, uint32_t typeBits,
    VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) noexcept
{
  std::optional<uint32_t> fallback;
  for(uint32_t i = 0; i < memory.memoryTypeCount && i < VK_MAX_MEMORY_TYPES; i++)
  {
    if(!(typeBits & (uint32_t(1) << i)))
      continue;
    const VkMemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
    if((flags & required) != required)
      continue;
    if((flags & preferred) == preferred)
      return i;
    if(!fallback)
      fallback = i;
  }
  return fallback;
}

/**
 * @brief A buffer the ray tracing layer owns, with its device address.
 *
 * QRhi buffers have no VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT and Qt's
 * allocator is created without the buffer-device-address flag, so they cannot
 * be acceleration-structure storage, build inputs, scratch space or a shader
 * binding table. This one has its own VkDeviceMemory, allocated with
 * VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT.
 *
 * A plain handle bundle: no destructor. Whoever replaces or drops one retires
 * it (RetireQueue) and destroys it once no submitted frame can refer to it.
 */
struct RtBuffer
{
  VkBuffer buffer{VK_NULL_HANDLE};
  VkDeviceMemory memory{VK_NULL_HANDLE};
  // Where the `size` usable bytes start: a multiple of the alignment asked
  // for. `offset` is where that is inside `buffer`, for what takes a VkBuffer
  // and an offset (the storage of an acceleration structure).
  VkDeviceAddress address{0};
  VkDeviceSize offset{0};
  VkDeviceSize size{0};
  void* mapped{nullptr}; // host-visible buffers stay mapped; points at `address`

  explicit operator bool() const noexcept { return buffer != VK_NULL_HANDLE; }

  /**
   * @param usage what the buffer is for; the device address usage is added.
   * @param memoryFlags VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT for what only the
   *        GPU touches, HOST_VISIBLE | HOST_COHERENT for what the CPU writes
   *        (instances, the shader binding table): those are mapped.
   * @param addressAlignment what `address` must be a multiple of, when the
   *        device asks for more than the buffer's own alignment: scratch
   *        space is used at a multiple of
   *        RayTracingCaps::minAccelerationStructureScratchOffsetAlignment, a
   *        shader binding table at one of shaderGroupBaseAlignment. The
   *        address of a buffer cannot be chosen, so the buffer is made
   *        `addressAlignment - 1` bytes larger and `address`, `offset` and
   *        `mapped` point at the first aligned byte in it. 0 or 1: none.
   * Returns an empty buffer, with nothing left allocated, on failure; a
   * device address of 0 is one.
   */
  static RtBuffer create(
      const RtDevice& d, VkDeviceSize size, VkBufferUsageFlags usage,
      VkMemoryPropertyFlags memoryFlags, VkDeviceSize addressAlignment = 0)
  {
    RtBuffer b;
    if(!d || size == 0)
      return b;
    const VkDeviceSize padding = addressAlignment > 1 ? addressAlignment - 1 : 0;
    if(size > ~VkDeviceSize(0) - padding)
      return b;

    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size + padding;
    info.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if(d.vk.CreateBuffer(d.dev, &info, nullptr, &b.buffer) != VK_SUCCESS)
      return {};
    // A creation that fails further down gives back what it made: the
    // device that made it destroys it.
    const auto undo = [&] { static_cast<void>(b.destroy(d)); };

    VkMemoryRequirements req{};
    d.vk.GetBufferMemoryRequirements(d.dev, b.buffer, &req);
    const auto type = rtFindMemoryType(d.memory, req.memoryTypeBits, memoryFlags);
    if(!type)
    {
      undo();
      return {};
    }

    VkMemoryAllocateFlagsInfo flags{};
    flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.pNext = &flags;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = *type;
    if(d.vk.AllocateMemory(d.dev, &alloc, nullptr, &b.memory) != VK_SUCCESS
       || d.vk.BindBufferMemory(d.dev, b.buffer, b.memory, 0) != VK_SUCCESS)
    {
      undo();
      return {};
    }

    if(memoryFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
    {
      if(d.vk.MapMemory(d.dev, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped) != VK_SUCCESS)
      {
        b.mapped = nullptr;
        undo();
        return {};
      }
    }

    VkBufferDeviceAddressInfo addr{};
    addr.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addr.buffer = b.buffer;
    const VkDeviceAddress base = d.vk.GetBufferDeviceAddress(d.dev, &addr);
    // 0 is what a device answers when it cannot give one: nothing built on
    // this buffer would work.
    if(base == 0)
    {
      undo();
      return {};
    }

    if(padding > 0)
      if(const VkDeviceAddress over = base % addressAlignment; over != 0)
        b.offset = addressAlignment - over;
    b.address = base + b.offset;
    if(b.mapped)
      b.mapped = static_cast<char*>(b.mapped) + b.offset;
    b.size = size;
    return b;
  }

  /**
   * Immediate: only once no submitted frame refers to the buffer.
   *
   * Returns false and keeps the handles when @p d cannot destroy them (no
   * device, or an entry point it needs is missing): they stay in the struct
   * for a later call with the device, instead of being forgotten: whoever
   * drops the struct after a false loses them.
   */
  [[nodiscard]] bool destroy(const RtDevice& d)
  {
    if(buffer == VK_NULL_HANDLE && memory == VK_NULL_HANDLE)
    {
      *this = {};
      return true;
    }
    if(d.dev == VK_NULL_HANDLE || !d.vk.DestroyBuffer || !d.vk.FreeMemory
       || (mapped && !d.vk.UnmapMemory))
      return false;

    if(mapped)
      d.vk.UnmapMemory(d.dev, memory);
    if(buffer != VK_NULL_HANDLE)
      d.vk.DestroyBuffer(d.dev, buffer, nullptr);
    if(memory != VK_NULL_HANDLE)
      d.vk.FreeMemory(d.dev, memory, nullptr);
    *this = {};
    return true;
  }
};
}

#endif
