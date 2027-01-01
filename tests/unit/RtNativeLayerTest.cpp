// The CPU side of the native ray tracing layer (Gfx/Graph/rt): the retire
// queue that delays the destruction of node-owned GPU objects by QRhi's frame
// slots, the table of device entry points, and the buffers with a device
// address, created here against a fake device that records what it is asked.
// Nothing here creates a Vulkan instance or device.
#include <Gfx/Graph/rt/RetireQueue.hpp>
#include <Gfx/Graph/rt/RtBuffer.hpp>
#include <Gfx/Graph/rt/RtFunctions.hpp>

#include <ossia/detail/flat_set.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using score::gfx::RetireQueue;

namespace
{
// Every call is a new frame of the QRhi, unless a test says otherwise.
uint64_t nextFrame()
{
  static uint64_t frame = 0;
  return ++frame;
}
}

TEST_CASE("RT retire queue: an object lives until its frame slot begins again", "[rt][retire]")
{
  RetireQueue<int> q; // two frame slots, as QRhi
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };

  // Frame A, slot 0: object 1 is replaced while the frame is recorded.
  q.beginFrame(0, nextFrame(), destroy);
  q.retire(1, 0);
  CHECK(q.pending() == 1);

  // Frame B, slot 1: frame A may still be executing.
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed.empty());
  q.retire(2, 1);

  // Frame C, slot 0 again: frame A's fence has been waited on.
  q.beginFrame(0, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{1});
  CHECK(q.pending() == 1);

  // Frame D, slot 1 again.
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{1, 2});
  CHECK(q.empty());
}

TEST_CASE("RT retire queue: retiring in the frame that begins does not destroy", "[rt][retire]")
{
  // beginFrame(slot) only vouches for the frames submitted before it.
  RetireQueue<int> q;
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };

  q.beginFrame(1, nextFrame(), destroy);
  q.retire(7, 1);
  q.beginFrame(0, nextFrame(), destroy);
  CHECK(destroyed.empty());
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{7});
}

TEST_CASE("RT retire queue: beginning the same frame twice destroys nothing", "[rt][retire]")
{
  // Two users of one queue each begin the frame; the first retires an object
  // in between. The frame being recorded still uses it.
  RetireQueue<int> q;
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };

  q.beginFrame(0, 100, destroy); // frame 100, slot 0
  q.retire(1, 0);
  q.retire(2, RetireQueue<int>::NoSlot);
  q.beginFrame(0, 100, destroy); // the same frame again
  CHECK(destroyed.empty());
  CHECK(q.pending() == 2);
  // Whatever slot the repeated call names.
  q.beginFrame(1, 100, destroy);
  CHECK(destroyed.empty());

  // The next frame: the object no frame used goes, the other waits for slot 0.
  q.beginFrame(1, 101, destroy);
  q.beginFrame(1, 101, destroy);
  CHECK(destroyed == std::vector<int>{2});
  q.beginFrame(0, 102, destroy);
  CHECK(destroyed == std::vector<int>{2, 1});
  CHECK(q.empty());

  // The identity is the frame, not the slot: an owner that only records every
  // other frame sees the same slot each time, and its objects still go.
  q.beginFrame(0, 104, destroy);
  q.retire(3, 0);
  q.beginFrame(0, 106, destroy);
  CHECK(destroyed == std::vector<int>{2, 1, 3});

  // An invalid slot is not a frame: the next valid call is not a repeat.
  q.retire(4, 0);
  q.beginFrame(-1, 107, destroy);
  q.beginFrame(0, 107, destroy);
  CHECK(destroyed == std::vector<int>{2, 1, 3, 4});

  // A queue that never began a frame begins frame 0 like any other.
  RetireQueue<int> fresh;
  fresh.retire(5, RetireQueue<int>::NoSlot);
  fresh.beginFrame(0, 0, destroy);
  CHECK(destroyed.back() == 5);
}

TEST_CASE("RT retire queue: never used, and unknown last use", "[rt][retire]")
{
  RetireQueue<int> q;
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };

  // No submitted frame refers to it: gone at the next frame, whatever its slot.
  q.retire(1, RetireQueue<int>::NoSlot);
  CHECK(destroyed.empty()); // never from retire() itself
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{1});
  destroyed.clear();

  // Unknown: every slot has to begin again. An out-of-range slot is unknown.
  q.retire(2, RetireQueue<int>::AllSlots);
  q.retire(3, 5);
  q.retire(4, -7);
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed.empty());
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed.empty());
  q.beginFrame(0, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{2, 3, 4});
}

TEST_CASE("RT retire queue: offscreen frames use the same slots", "[rt][retire]")
{
  // An offscreen frame begins by waiting for its slot and ends by advancing
  // it, like a swapchain frame: a sequence of offscreen frames alone retires
  // objects at the same pace.
  RetireQueue<int> q;
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };

  int slot = 0;
  for(int frame = 0; frame < 6; frame++)
  {
    q.beginFrame(slot, nextFrame(), destroy);
    // Each frame replaces the object the previous frame created.
    q.retire(frame, slot);
    // Never more than one object per slot in flight.
    CHECK(q.pending() <= 2);
    slot = (slot + 1) % 2;
  }
  CHECK(destroyed == std::vector<int>{0, 1, 2, 3});

  // The last two are still in flight when the rendering stops: the owner
  // drains the queue, with the device idle, before letting go of it.
  q.drain(destroy);
  CHECK(destroyed == std::vector<int>{0, 1, 2, 3, 4, 5});
}

TEST_CASE("RT retire queue: an invalid slot destroys nothing", "[rt][retire]")
{
  RetireQueue<int> q;
  int destroyed = 0;
  q.retire(1, 0);
  q.beginFrame(-1, nextFrame(), [&](int) { destroyed++; });
  q.beginFrame(2, nextFrame(), [&](int) { destroyed++; });
  CHECK(destroyed == 0);
  CHECK(q.pending() == 1);
  q.drain([&](int) { destroyed++; });
  CHECK(destroyed == 1);
}

TEST_CASE("RT retire queue: drain destroys everything, once", "[rt][retire]")
{
  RetireQueue<std::unique_ptr<int>> q; // move-only objects
  std::vector<int> destroyed;
  q.retire(std::make_unique<int>(1), 0);
  q.retire(std::make_unique<int>(2), 1);
  q.retire(std::make_unique<int>(3), RetireQueue<std::unique_ptr<int>>::AllSlots);
  q.drain([&](std::unique_ptr<int> p) { destroyed.push_back(*p); });
  CHECK(destroyed == std::vector<int>{1, 2, 3});
  CHECK(q.empty());

  // Nothing is destroyed twice.
  q.drain([&](std::unique_ptr<int> p) { destroyed.push_back(*p); });
  q.beginFrame(0, nextFrame(), [&](std::unique_ptr<int> p) { destroyed.push_back(*p); });
  CHECK(destroyed.size() == 3);
}

TEST_CASE("RT retire queue: retiring from the destroy callback", "[rt][retire]")
{
  // Destroying an acceleration structure retires its buffer.
  RetireQueue<int> q;
  std::vector<int> destroyed;

  q.retire(10, 0);
  q.retire(20, 1);
  q.beginFrame(0, nextFrame(), [&](int v) {
    destroyed.push_back(v);
    q.retire(v + 1, 0);
  });
  // 10 is gone; 11 waits for slot 0 to begin once more; 20 keeps its place
  // in front of it.
  CHECK(destroyed == std::vector<int>{10});
  CHECK(q.pending() == 2);
  q.beginFrame(1, nextFrame(), [&](int v) { destroyed.push_back(v); });
  CHECK(destroyed == std::vector<int>{10, 20});
  q.beginFrame(0, nextFrame(), [&](int v) { destroyed.push_back(v); });
  CHECK(destroyed == std::vector<int>{10, 20, 11});

  // drain() follows the chain to its end.
  q.retire(1, 0);
  destroyed.clear();
  q.drain([&](int v) {
    destroyed.push_back(v);
    if(v < 3)
      q.retire(v + 1, 0);
  });
  CHECK(destroyed == std::vector<int>{1, 2, 3});
  CHECK(q.empty());
}

TEST_CASE("RT retire queue: a queue destroyed with objects in it reports them", "[rt][retire]")
{
  // The queue has no device to destroy them with: they leak, and that is
  // reported instead of passing unnoticed.
  static std::vector<std::size_t> reported;
  struct Handler
  {
    score::gfx::RetireQueueLeak::Handler previous;
    Handler()
        : previous{score::gfx::RetireQueueLeak::handler}
    {
      reported.clear();
      score::gfx::RetireQueueLeak::handler = [](std::size_t n) { reported.push_back(n); };
    }
    ~Handler() { score::gfx::RetireQueueLeak::handler = previous; }
  } handler;

  {
    RetireQueue<int> q;
    q.retire(1, 0);
    q.retire(2, 1);
    q.retire(3, RetireQueue<int>::NoSlot);
  }
  CHECK(reported == std::vector<std::size_t>{3});
  reported.clear();

  // Drained, emptied by its frames, or never used: nothing to report.
  {
    RetireQueue<int> drained;
    drained.retire(1, 0);
    drained.drain([](int) {});
    RetireQueue<int> emptied;
    emptied.retire(1, RetireQueue<int>::NoSlot);
    emptied.beginFrame(0, nextFrame(), [](int) {});
    RetireQueue<int> unused;
  }
  CHECK(reported.empty());

  // Moving a queue moves its objects: one report, from the queue that has
  // them at the end.
  {
    RetireQueue<std::unique_ptr<int>> a{3};
    a.retire(std::make_unique<int>(1), 0);
    a.retire(std::make_unique<int>(2), 1);
    RetireQueue<std::unique_ptr<int>> b{std::move(a)};
    CHECK(b.pending() == 2);
    CHECK(b.frameSlots() == 3);
  }
  CHECK(reported == std::vector<std::size_t>{2});
  reported.clear();
  {
    RetireQueue<int> a;
    a.retire(1, 0);
    RetireQueue<int> b{std::move(a)};
    std::vector<int> destroyed;
    b.drain([&](int v) { destroyed.push_back(v); });
    CHECK(destroyed == std::vector<int>{1});
  }
  CHECK(reported.empty());
  STATIC_REQUIRE_FALSE(std::is_move_assignable_v<RetireQueue<int>>);
  STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<RetireQueue<int>>);
}

TEST_CASE("RT retire queue: more frames in flight", "[rt][retire]")
{
  RetireQueue<int> q{3};
  CHECK(q.frameSlots() == 3);
  std::vector<int> destroyed;
  const auto destroy = [&](int v) { destroyed.push_back(v); };
  q.retire(1, 2);
  q.retire(2, RetireQueue<int>::AllSlots);
  q.beginFrame(0, nextFrame(), destroy);
  q.beginFrame(1, nextFrame(), destroy);
  CHECK(destroyed.empty());
  q.beginFrame(2, nextFrame(), destroy);
  CHECK(destroyed == std::vector<int>{1, 2});

  // Clamped to something usable.
  CHECK(RetireQueue<int>{0}.frameSlots() == 1);
  CHECK(RetireQueue<int>{100}.frameSlots() == 32);
}

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

using score::gfx::RtBuffer;
using score::gfx::RtDevice;
using score::gfx::RtFunctions;
using score::gfx::rtFindMemoryType;

namespace
{
void VKAPI_CALL anyFunction() { }

// A device that records what it is asked and can be told to fail.
struct FakeDevice
{
  VkBufferCreateInfo bufferInfo{};
  VkMemoryAllocateInfo allocInfo{};
  VkMemoryAllocateFlags allocFlags{0};
  bool allocHadFlagsInfo{false};
  int liveBuffers{0};
  int liveMemory{0};
  int liveMaps{0};
  int binds{0};
  bool failCreate{false};
  bool failAllocate{false};
  bool failBind{false};
  bool failMap{false};
  uint32_t memoryTypeBits{0b0110};
  VkDeviceAddress address{0xABCD0000u};
  char storage[512]{};
};
FakeDevice* g_fake = nullptr;

const VkBuffer fakeBuffer = reinterpret_cast<VkBuffer>(uintptr_t(0x1000));
const VkDeviceMemory fakeMemory = reinterpret_cast<VkDeviceMemory>(uintptr_t(0x2000));
const VkDevice fakeDevice = reinterpret_cast<VkDevice>(uintptr_t(0x3000));

VKAPI_ATTR VkResult VKAPI_CALL fakeCreateBuffer(
    VkDevice, const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* out)
{
  g_fake->bufferInfo = *info;
  if(g_fake->failCreate)
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  g_fake->liveBuffers++;
  *out = fakeBuffer;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fakeDestroyBuffer(VkDevice, VkBuffer b, const VkAllocationCallbacks*)
{
  if(b == fakeBuffer)
    g_fake->liveBuffers--;
}
VKAPI_ATTR void VKAPI_CALL
fakeGetBufferMemoryRequirements(VkDevice, VkBuffer, VkMemoryRequirements* req)
{
  req->size = 4096;
  req->alignment = 256;
  req->memoryTypeBits = g_fake->memoryTypeBits;
}
VKAPI_ATTR VkResult VKAPI_CALL fakeAllocateMemory(
    VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*,
    VkDeviceMemory* out)
{
  g_fake->allocInfo = *info;
  for(auto* p = static_cast<const VkBaseInStructure*>(info->pNext); p; p = p->pNext)
    if(p->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO)
    {
      g_fake->allocHadFlagsInfo = true;
      g_fake->allocFlags = reinterpret_cast<const VkMemoryAllocateFlagsInfo*>(p)->flags;
    }
  if(g_fake->failAllocate)
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  g_fake->liveMemory++;
  *out = fakeMemory;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fakeFreeMemory(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks*)
{
  if(m == fakeMemory)
    g_fake->liveMemory--;
}
VKAPI_ATTR VkResult VKAPI_CALL
fakeBindBufferMemory(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize)
{
  g_fake->binds++;
  return g_fake->failBind ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL fakeMapMemory(
    VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** out)
{
  if(g_fake->failMap)
    return VK_ERROR_MEMORY_MAP_FAILED;
  g_fake->liveMaps++;
  *out = g_fake->storage;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fakeUnmapMemory(VkDevice, VkDeviceMemory)
{
  g_fake->liveMaps--;
}
VKAPI_ATTR VkDeviceAddress VKAPI_CALL
fakeGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info)
{
  return info->buffer == fakeBuffer ? g_fake->address : 0;
}

struct FakeScope
{
  FakeDevice fake;
  RtDevice dev;
  FakeScope()
  {
    g_fake = &fake;
    // Every entry point resolves; the buffer ones to the fakes above.
    dev.vk = RtFunctions::load(
        [](const char*) { return reinterpret_cast<PFN_vkVoidFunction>(&anyFunction); });
    dev.vk.CreateBuffer = fakeCreateBuffer;
    dev.vk.DestroyBuffer = fakeDestroyBuffer;
    dev.vk.GetBufferMemoryRequirements = fakeGetBufferMemoryRequirements;
    dev.vk.AllocateMemory = fakeAllocateMemory;
    dev.vk.FreeMemory = fakeFreeMemory;
    dev.vk.BindBufferMemory = fakeBindBufferMemory;
    dev.vk.MapMemory = fakeMapMemory;
    dev.vk.UnmapMemory = fakeUnmapMemory;
    dev.vk.GetBufferDeviceAddress = fakeGetBufferDeviceAddress;
    dev.dev = fakeDevice;

    // Type 0: device local. 1: host visible + coherent. 2: device local.
    dev.memory.memoryTypeCount = 3;
    dev.memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    dev.memory.memoryTypes[1].propertyFlags
        = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    dev.memory.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  }
  ~FakeScope() { g_fake = nullptr; }
};
}

TEST_CASE("RT functions: every entry point is asked for by its Vulkan name", "[rt][functions]")
{
  ossia::flat_set<std::string> asked;
  const auto f = RtFunctions::load([&](const char* name) {
    asked.insert(name);
    return reinterpret_cast<PFN_vkVoidFunction>(&anyFunction);
  });
  CHECK(f.complete());
  CHECK(f.missing().empty());

  for(const char* name :
      {"vkCreateBuffer", "vkDestroyBuffer", "vkGetBufferMemoryRequirements",
       "vkAllocateMemory", "vkFreeMemory", "vkBindBufferMemory", "vkMapMemory",
       "vkUnmapMemory", "vkGetBufferDeviceAddress", "vkCreateShaderModule",
       "vkDestroyShaderModule", "vkCreatePipelineLayout", "vkDestroyPipelineLayout",
       "vkDestroyPipeline", "vkCreateDescriptorSetLayout", "vkDestroyDescriptorSetLayout",
       "vkCreateDescriptorPool", "vkDestroyDescriptorPool", "vkAllocateDescriptorSets",
       "vkUpdateDescriptorSets", "vkCmdBindPipeline", "vkCmdBindDescriptorSets",
       "vkCmdPipelineBarrier", "vkCmdCopyBuffer", "vkCreateQueryPool",
       "vkDestroyQueryPool",
       "vkCmdResetQueryPool", "vkGetQueryPoolResults", "vkCreateAccelerationStructureKHR",
       "vkDestroyAccelerationStructureKHR", "vkGetAccelerationStructureBuildSizesKHR",
       "vkGetAccelerationStructureDeviceAddressKHR", "vkCmdBuildAccelerationStructuresKHR",
       "vkCmdCopyAccelerationStructureKHR", "vkCmdWriteAccelerationStructuresPropertiesKHR",
       "vkCreateRayTracingPipelinesKHR", "vkGetRayTracingShaderGroupHandlesKHR",
       "vkCmdTraceRaysKHR", "vkCmdTraceRaysIndirectKHR", "vkCmdTraceRaysIndirect2KHR"})
  {
    INFO(name);
    CHECK(asked.contains(name));
  }
  CHECK(asked.size() == 51);
}

TEST_CASE("RT functions: a device without the extensions is incomplete", "[rt][functions]")
{
  // What vkGetDeviceProcAddr answers for a command of an extension the device
  // did not enable: null.
  const auto f = RtFunctions::load([](const char* name) -> PFN_vkVoidFunction {
    if(std::string_view{name}.ends_with("KHR"))
      return nullptr;
    return reinterpret_cast<PFN_vkVoidFunction>(&anyFunction);
  });
  CHECK_FALSE(f.complete());
  const auto missing = f.missing();
  CHECK(missing.size() == 17);
  CHECK(
      std::find(missing.begin(), missing.end(), std::string_view{"vkCmdTraceRaysKHR"})
      != missing.end());
  CHECK(f.CreateBuffer != nullptr);
  CHECK(f.CmdTraceRaysKHR == nullptr);

  RtDevice d;
  d.dev = reinterpret_cast<VkDevice>(uintptr_t(0x3000));
  d.vk = f;
  CHECK_FALSE(bool(d));
  // Nothing is called through a null entry point.
  CHECK_FALSE(bool(RtBuffer::create(d, 64, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)));

  CHECK_FALSE(RtFunctions{}.complete());
  CHECK(RtFunctions{}.missing().size() == 51);
}

TEST_CASE("RT device: entry points alone do not make a ray tracing device", "[rt][functions]")
{
  // A driver can resolve the commands of extensions the device was created
  // without. What was enabled is in the caps.
  const auto everything
      = [](const char*) { return reinterpret_cast<PFN_vkVoidFunction>(&anyFunction); };
  const auto physDev = reinterpret_cast<VkPhysicalDevice>(uintptr_t(0x4000));
  const auto dev = reinterpret_cast<VkDevice>(uintptr_t(0x3000));
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 2;
  memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

  score::gfx::RayTracingCaps without;
  score::gfx::RayTracingCaps with;
  with.available = true;

  int resolved = 0;
  const RtDevice no = RtDevice::fromDevice(without, physDev, dev, memory, [&](const char* n) {
    resolved++;
    return everything(n);
  });
  CHECK_FALSE(bool(no));
  CHECK(no.dev == VK_NULL_HANDLE);
  CHECK(no.physDev == VK_NULL_HANDLE);
  CHECK_FALSE(no.vk.complete());
  CHECK(no.vk.CmdTraceRaysKHR == nullptr);
  // Not even asked.
  CHECK(resolved == 0);
  CHECK_FALSE(bool(RtBuffer::create(no, 64, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)));

  const RtDevice yes = RtDevice::fromDevice(with, physDev, dev, memory, everything);
  CHECK(bool(yes));
  CHECK(yes.dev == dev);
  CHECK(yes.physDev == physDev);
  CHECK(yes.vk.complete());
  CHECK(yes.memory.memoryTypeCount == 2);
  CHECK(yes.memory.memoryTypes[1].propertyFlags == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

  // Enabled, but an entry point is missing: no device either, and no
  // half-filled table to call through.
  const RtDevice partial
      = RtDevice::fromDevice(with, physDev, dev, memory, [&](const char* n) -> PFN_vkVoidFunction {
          return std::string_view{n} == "vkCmdTraceRaysIndirect2KHR" ? nullptr : everything(n);
        });
  CHECK_FALSE(bool(partial));
  CHECK(partial.dev == VK_NULL_HANDLE);
  CHECK(partial.vk.CreateBuffer == nullptr);

  // No handles, no device.
  CHECK_FALSE(bool(RtDevice::fromDevice(with, VK_NULL_HANDLE, dev, memory, everything)));
  CHECK_FALSE(bool(RtDevice::fromDevice(with, physDev, VK_NULL_HANDLE, memory, everything)));
}

TEST_CASE("RT buffer: memory type selection", "[rt][buffer]")
{
  VkPhysicalDeviceMemoryProperties m{};
  m.memoryTypeCount = 4;
  m.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  m.memoryTypes[1].propertyFlags
      = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  m.memoryTypes[2].propertyFlags
      = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  m.memoryTypes[3].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

  const auto host
      = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  CHECK(rtFindMemoryType(m, 0b1111, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0u);
  // Only the types the buffer allows.
  CHECK(rtFindMemoryType(m, 0b1000, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 3u);
  CHECK(rtFindMemoryType(m, 0b1111, host) == 1u);
  // Preferred flags pick a later type, and are given up when no type has them.
  CHECK(rtFindMemoryType(m, 0b1111, host, VK_MEMORY_PROPERTY_HOST_CACHED_BIT) == 2u);
  CHECK(rtFindMemoryType(m, 0b0011, host, VK_MEMORY_PROPERTY_HOST_CACHED_BIT) == 1u);
  // All required flags, or nothing.
  CHECK_FALSE(rtFindMemoryType(m, 0b1001, host).has_value());
  CHECK_FALSE(rtFindMemoryType(m, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT).has_value());
  CHECK_FALSE(rtFindMemoryType(
                  m, 0b1111,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
                  .has_value());
}

TEST_CASE("RT buffer: created with a device address", "[rt][buffer]")
{
  FakeScope s;
  REQUIRE(bool(s.dev));

  auto b = RtBuffer::create(
      s.dev, 1000, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  REQUIRE(bool(b));
  CHECK(b.size == 1000);
  CHECK(b.address == 0xABCD0000u);
  CHECK(b.mapped == nullptr);

  // The requested usage plus the device address one.
  CHECK(s.fake.bufferInfo.size == 1000);
  CHECK(
      s.fake.bufferInfo.usage
      == (VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR
          | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT));
  // Memory of the size the device asked for, from a type the buffer allows
  // (types 1 and 2) that is device local, allocated for device addresses.
  CHECK(s.fake.allocInfo.allocationSize == 4096);
  CHECK(s.fake.allocInfo.memoryTypeIndex == 2);
  CHECK(s.fake.allocHadFlagsInfo);
  CHECK(s.fake.allocFlags == VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT);
  CHECK(s.fake.binds == 1);
  CHECK(s.fake.liveBuffers == 1);
  CHECK(s.fake.liveMemory == 1);
  CHECK(s.fake.liveMaps == 0);

  CHECK(b.destroy(s.dev));
  CHECK_FALSE(bool(b));
  CHECK(b.address == 0);
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
  // Destroying an empty buffer does nothing.
  CHECK(b.destroy(s.dev));
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
}

TEST_CASE("RT buffer: destroying without a device keeps the handles", "[rt][buffer]")
{
  FakeScope s;
  auto b = RtBuffer::create(
      s.dev, 64, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  REQUIRE(bool(b));
  const RtBuffer before = b;

  // No device, or a device that cannot free: nothing is freed, and nothing
  // is forgotten.
  CHECK_FALSE(b.destroy(RtDevice{}));
  RtDevice noFree = s.dev;
  noFree.vk.FreeMemory = nullptr;
  CHECK_FALSE(b.destroy(noFree));
  RtDevice noUnmap = s.dev;
  noUnmap.vk.UnmapMemory = nullptr;
  CHECK_FALSE(b.destroy(noUnmap));
  CHECK(bool(b));
  CHECK(b.buffer == before.buffer);
  CHECK(b.memory == before.memory);
  CHECK(b.address == before.address);
  CHECK(b.mapped == before.mapped);
  CHECK(b.size == before.size);
  CHECK(s.fake.liveBuffers == 1);
  CHECK(s.fake.liveMemory == 1);
  CHECK(s.fake.liveMaps == 1);

  // With the device they are still there to be destroyed.
  CHECK(b.destroy(s.dev));
  CHECK_FALSE(bool(b));
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
  CHECK(s.fake.liveMaps == 0);

  // An empty buffer has nothing to keep: destroyed whatever the device.
  RtBuffer empty;
  CHECK(empty.destroy(RtDevice{}));
}

TEST_CASE("RT buffer: the address is aligned as asked", "[rt][buffer]")
{
  const VkMemoryPropertyFlags host
      = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

  SECTION("scratch space on a device address that is not a multiple of 128")
  {
    // minAccelerationStructureScratchOffsetAlignment is 128 on the RTX 4090.
    FakeScope s;
    s.fake.address = 0xABCD0010u;
    auto b = RtBuffer::create(
        s.dev, 1000, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 128);
    REQUIRE(bool(b));
    CHECK(b.address == 0xABCD0080u);
    CHECK(b.address % 128 == 0);
    CHECK(b.offset == 0x70);
    CHECK(b.size == 1000);
    // Room for the 1000 bytes wherever the buffer lands.
    CHECK(s.fake.bufferInfo.size == 1000 + 127);
    CHECK(b.offset + b.size <= s.fake.bufferInfo.size);
    CHECK(b.destroy(s.dev));
    CHECK(s.fake.liveBuffers == 0);
    CHECK(s.fake.liveMemory == 0);
  }

  SECTION("a shader binding table: the mapping follows the address")
  {
    // shaderGroupBaseAlignment is 64.
    FakeScope s;
    s.fake.address = 0x10000024u;
    auto b = RtBuffer::create(
        s.dev, 96, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR, host, 64);
    REQUIRE(bool(b));
    CHECK(b.address == 0x10000040u);
    CHECK(b.offset == 28);
    CHECK(b.mapped == s.fake.storage + 28);
    CHECK(s.fake.bufferInfo.size == 96 + 63);
    CHECK(b.destroy(s.dev));
    CHECK(s.fake.liveMaps == 0);
  }

  SECTION("already aligned, or every remainder")
  {
    for(VkDeviceAddress low = 0; low < 96; low++)
    {
      // Not a power of two: nothing assumes one.
      FakeScope s;
      s.fake.address = 96 * 1000 + low;
      auto b = RtBuffer::create(s.dev, 16, 0, host, 96);
      REQUIRE(bool(b));
      INFO(low);
      CHECK(b.address % 96 == 0);
      CHECK(b.address >= s.fake.address);
      CHECK(b.offset == b.address - s.fake.address);
      CHECK(b.offset < 96);
      CHECK((low != 0 || b.offset == 0));
      CHECK(b.mapped == s.fake.storage + b.offset);
      CHECK(b.destroy(s.dev));
    }
  }

  SECTION("no alignment asked: the buffer as it is")
  {
    for(VkDeviceSize alignment : {VkDeviceSize(0), VkDeviceSize(1)})
    {
      FakeScope s;
      s.fake.address = 0xABCD0013u;
      auto b = RtBuffer::create(s.dev, 1000, 0, host, alignment);
      REQUIRE(bool(b));
      CHECK(b.address == 0xABCD0013u);
      CHECK(b.offset == 0);
      CHECK(b.mapped == s.fake.storage);
      CHECK(s.fake.bufferInfo.size == 1000);
      CHECK(b.destroy(s.dev));
    }
  }

  SECTION("a size the padding would overflow")
  {
    FakeScope s;
    CHECK_FALSE(bool(RtBuffer::create(s.dev, ~VkDeviceSize(0) - 10, 0, host, 64)));
    CHECK(s.fake.liveBuffers == 0);
  }
}

TEST_CASE("RT buffer: a device address of 0 is a failed creation", "[rt][buffer]")
{
  FakeScope s;
  s.fake.address = 0;
  auto b = RtBuffer::create(
      s.dev, 64, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 64);
  CHECK_FALSE(bool(b));
  CHECK(b.address == 0);
  CHECK(b.mapped == nullptr);
  // The buffer and its memory were created, then given back.
  CHECK(s.fake.binds == 1);
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
  CHECK(s.fake.liveMaps == 0);
}

TEST_CASE("RT buffer: host-visible buffers stay mapped", "[rt][buffer]")
{
  FakeScope s;
  auto b = RtBuffer::create(
      s.dev, 64, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  REQUIRE(bool(b));
  CHECK(b.mapped == s.fake.storage);
  CHECK(s.fake.allocInfo.memoryTypeIndex == 1);
  CHECK(s.fake.liveMaps == 1);
  CHECK(b.destroy(s.dev));
  CHECK(s.fake.liveMaps == 0);
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
}

TEST_CASE("RT buffer: a failed creation leaves nothing allocated", "[rt][buffer]")
{
  for(int step = 0; step < 5; step++)
  {
    FakeScope s;
    VkMemoryPropertyFlags flags
        = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    switch(step)
    {
      case 0: s.fake.failCreate = true; break;
      case 1: s.fake.memoryTypeBits = 0b0001; break; // no host-visible type allowed
      case 2: s.fake.failAllocate = true; break;
      case 3: s.fake.failBind = true; break;
      case 4: s.fake.failMap = true; break;
    }
    auto b = RtBuffer::create(s.dev, 64, 0, flags);
    INFO(step);
    CHECK_FALSE(bool(b));
    CHECK(b.address == 0);
    CHECK(b.mapped == nullptr);
    CHECK(s.fake.liveBuffers == 0);
    CHECK(s.fake.liveMemory == 0);
    CHECK(s.fake.liveMaps == 0);
  }

  // An empty buffer is not a buffer.
  FakeScope s;
  CHECK_FALSE(bool(RtBuffer::create(s.dev, 0, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)));
  CHECK(s.fake.liveBuffers == 0);
}

TEST_CASE("RT buffer: retired buffers are destroyed by the queue", "[rt][buffer][retire]")
{
  // How the pieces are meant to be used together.
  FakeScope s;
  RetireQueue<RtBuffer> q;
  const auto destroy = [&](RtBuffer b) { CHECK(b.destroy(s.dev)); };

  q.beginFrame(0, nextFrame(), destroy);
  auto b = RtBuffer::create(
      s.dev, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  REQUIRE(bool(b));
  q.retire(b, 0);

  q.beginFrame(1, nextFrame(), destroy);
  CHECK(s.fake.liveBuffers == 1);
  q.beginFrame(0, nextFrame(), destroy);
  CHECK(s.fake.liveBuffers == 0);
  CHECK(s.fake.liveMemory == 0);
}

#endif
