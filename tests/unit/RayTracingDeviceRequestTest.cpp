// The ray tracing part of the shared VkDevice's creation, without a device:
// VulkanRayTracingDeviceRequest decides from an extension list and a filled
// feature chain what createSharedVulkanDevice enables. All of the required set
// or nothing; a device that lacks it keeps the chain and the extension list it
// had before, and so does one whose vkCreateDevice refuses the set. What a
// real device reports is checked by the GPU tests.
#include <Gfx/Graph/rt/VulkanRayTracingDevice.hpp>

#include <ossia/detail/flat_set.hpp>

#include <catch2/catch_test_macros.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <cstddef>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace
{
using score::gfx::VulkanRayTracingDeviceRequest;

struct FakeDevice
{
  ossia::flat_set<std::string> extensions;
  bool operator()(const char* name) const { return extensions.contains(name); }
};

FakeDevice deviceWithRequiredSet()
{
  FakeDevice d;
  for(const char* e : VulkanRayTracingDeviceRequest::requiredExtensions())
    d.extensions.insert(e);
  return d;
}

// What vkGetPhysicalDeviceFeatures2 does on a device that has everything:
// every VkBool32 after sType / pNext in every chained struct becomes true.
template <typename T>
void fillTrue(T& s)
{
  const auto offset = offsetof(T, pNext) + sizeof(void*);
  auto* p = reinterpret_cast<unsigned char*>(&s) + offset;
  const std::size_t n = (sizeof(T) - offset) / sizeof(VkBool32);
  for(std::size_t i = 0; i < n; i++)
  {
    const VkBool32 t = VK_TRUE;
    std::memcpy(p + i * sizeof(VkBool32), &t, sizeof t);
  }
}

void queryAllTrue(VulkanRayTracingDeviceRequest& r)
{
  fillTrue(r.accelerationStructure);
  fillTrue(r.rayTracingPipeline);
  fillTrue(r.rayQuery);
  fillTrue(r.maintenance1);
  fillTrue(r.positionFetch);
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  if(r.hasInvocationReorder)
    fillTrue(r.invocationReorder);
#endif
#if defined(VK_EXT_opacity_micromap)
  if(r.hasOpacityMicromap)
    fillTrue(r.opacityMicromap);
#endif
#if defined(VK_EXT_pipeline_library_group_handles)
  if(r.hasGroupHandles)
    fillTrue(r.groupHandles);
#endif
}

VkPhysicalDeviceVulkan12Features vk12AllTrue()
{
  VkPhysicalDeviceVulkan12Features f{};
  fillTrue(f);
  f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  return f;
}

int chainLength(const void* p)
{
  int n = 0;
  for(auto* s = static_cast<const VkBaseInStructure*>(p); s; s = s->pNext)
    n++;
  return n;
}

std::vector<VkStructureType> chainTypes(const void* p)
{
  std::vector<VkStructureType> res;
  for(auto* s = static_cast<const VkBaseInStructure*>(p); s; s = s->pNext)
    res.push_back(s->sType);
  return res;
}

// The caller's side of createSharedVulkanDevice: its feature chain
// (features2 -> 1.1 -> 1.2 -> 1.3) and the extensions it enables by itself.
struct Caller
{
  VkPhysicalDeviceVulkan13Features vk13{};
  VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
  VkPhysicalDeviceVulkan11Features vk11{};
  VkPhysicalDeviceFeatures2 features2{};
  VkDeviceCreateInfo info{};
  std::vector<const char*> extensions{"VK_KHR_swapchain", "VK_KHR_video_queue"};

  Caller()
  {
    vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    vk12.pNext = &vk13;
    vk11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    vk11.pNext = &vk12;
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &vk11;
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &features2;
  }
  Caller(const Caller&) = delete;

  static std::vector<VkStructureType> ownChain()
  {
    return {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  }
};

// vkCreateDevice: records what each call was given, answers what it is told.
struct FakeCreate
{
  struct Call
  {
    std::vector<std::string> extensions;
    std::vector<VkStructureType> chain;
  };
  std::vector<Call> calls;
  std::vector<VkResult> results;

  VkResult operator()(const VkDeviceCreateInfo& info)
  {
    Call c;
    for(uint32_t i = 0; i < info.enabledExtensionCount; i++)
      c.extensions.emplace_back(info.ppEnabledExtensionNames[i]);
    c.chain = chainTypes(info.pNext);
    calls.push_back(std::move(c));
    return results.at(calls.size() - 1);
  }
};

std::vector<std::string> strings(const std::vector<const char*>& v)
{
  return {v.begin(), v.end()};
}

bool chainHas(const void* p, VkStructureType t)
{
  for(auto* s = static_cast<const VkBaseInStructure*>(p); s; s = s->pNext)
    if(s->sType == t)
      return true;
  return false;
}
}

TEST_CASE("RT device request: the required set is selected as a whole", "[rt][device]")
{
  VulkanRayTracingDeviceRequest r;
  auto dev = deviceWithRequiredSet();
  r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
  REQUIRE(r.selected);
  CHECK(r.extensions == VulkanRayTracingDeviceRequest::requiredExtensions());
  CHECK_FALSE(r.hasInvocationReorder);
  CHECK_FALSE(r.hasOpacityMicromap);
  CHECK_FALSE(r.hasGroupHandles);

  // deferred_host_operations comes before acceleration_structure, which
  // depends on it, and acceleration_structure before the pipeline.
  REQUIRE(r.extensions.size() == 7);
  CHECK(std::string{r.extensions[0]} == "VK_KHR_deferred_host_operations");
  CHECK(std::string{r.extensions[1]} == "VK_KHR_acceleration_structure");
}

TEST_CASE("RT device request: one missing required extension selects nothing", "[rt][device]")
{
  for(const char* missing : VulkanRayTracingDeviceRequest::requiredExtensions())
  {
    auto dev = deviceWithRequiredSet();
    dev.extensions.erase(missing);
    // Optional extensions do not make up for it.
    dev.extensions.insert("VK_EXT_opacity_micromap");
    dev.extensions.insert("VK_EXT_ray_tracing_invocation_reorder");

    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    INFO(missing);
    CHECK_FALSE(r.selected);
    CHECK(r.extensions.empty());

    VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &vk12;
    r.chain(f2);
    CHECK(f2.pNext == &vk12);
    CHECK_FALSE(r.resolve(f2, vk12));
    CHECK_FALSE(r.caps(vk12).available);
  }
}

TEST_CASE("RT device request: the smaller of the instance and device versions decides", "[rt][device]")
{
  // SPIR-V 1.6 needs Vulkan 1.3, and a device is only usable at the version
  // the instance was created for: the loader's may be older than the driver's.
  struct Case
  {
    uint32_t instance, device;
    bool selected;
  };
  for(const Case& c : {
          Case{VK_API_VERSION_1_4, VK_API_VERSION_1_4, true},
          Case{VK_API_VERSION_1_3, VK_API_VERSION_1_4, true}, // this machine's loader
          Case{VK_API_VERSION_1_4, VK_API_VERSION_1_3, true},
          Case{VK_API_VERSION_1_3, VK_API_VERSION_1_3, true},
          Case{VK_API_VERSION_1_2, VK_API_VERSION_1_4, false}, // old loader, new driver
          Case{VK_API_VERSION_1_4, VK_API_VERSION_1_2, false},
          Case{VK_API_VERSION_1_1, VK_API_VERSION_1_4, false},
          Case{0, VK_API_VERSION_1_4, false}, // version never set: Vulkan 1.0
          Case{VK_MAKE_API_VERSION(0, 1, 2, 300), VK_API_VERSION_1_4, false},
      })
  {
    VulkanRayTracingDeviceRequest r;
    auto dev = deviceWithRequiredSet();
    r.select(c.instance, c.device, dev);
    INFO(VK_API_VERSION_MINOR(c.instance) << " / " << VK_API_VERSION_MINOR(c.device));
    CHECK(r.selected == c.selected);
    CHECK(r.extensions.empty() == !c.selected);

    // Both versions are reported either way.
    VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
    const auto caps = r.caps(vk12);
    CHECK(caps.instanceApiVersion == c.instance);
    CHECK(caps.deviceApiVersion == c.device);
    CHECK(caps.available == c.selected);
  }
  CHECK(
      VulkanRayTracingDeviceRequest::usableApiVersion(VK_API_VERSION_1_3, VK_API_VERSION_1_4)
      == VK_API_VERSION_1_3);
  CHECK(
      VulkanRayTracingDeviceRequest::usableApiVersion(VK_API_VERSION_1_4, VK_API_VERSION_1_2)
      == VK_API_VERSION_1_2);

  // A second select() starts over.
  VulkanRayTracingDeviceRequest r;
  auto dev = deviceWithRequiredSet();
  r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
  REQUIRE(r.selected);
  r.select(VK_API_VERSION_1_2, VK_API_VERSION_1_4, dev);
  CHECK_FALSE(r.selected);
  CHECK(r.extensions.empty());
}

TEST_CASE("RT device request: the request stays where its chain points", "[rt][device]")
{
  // chain() links the members to each other by address: a copy would hand
  // vkCreateDevice the structs of the original.
  STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<VulkanRayTracingDeviceRequest>);
  STATIC_REQUIRE_FALSE(std::is_move_constructible_v<VulkanRayTracingDeviceRequest>);
  STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<VulkanRayTracingDeviceRequest>);
  STATIC_REQUIRE_FALSE(std::is_move_assignable_v<VulkanRayTracingDeviceRequest>);

  // Every struct of the chain is a member of the request, or the caller's.
  VulkanRayTracingDeviceRequest r;
  auto dev = deviceWithRequiredSet();
  dev.extensions.insert("VK_EXT_opacity_micromap");
  r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
  Caller caller;
  r.chain(caller.features2);
  const auto* begin = reinterpret_cast<const unsigned char*>(&r);
  const auto* end = begin + sizeof r;
  int inRequest = 0;
  const VkBaseInStructure* s = static_cast<const VkBaseInStructure*>(caller.features2.pNext);
  for(; s && s != reinterpret_cast<const VkBaseInStructure*>(&caller.vk11); s = s->pNext)
  {
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    CHECK((p >= begin && p < end));
    inRequest++;
  }
  CHECK(inRequest == 6);
  CHECK(s == reinterpret_cast<const VkBaseInStructure*>(&caller.vk11));
}

TEST_CASE("RT device request: SCORE_GFX_NO_RAYTRACING=0 does not disable", "[rt][device]")
{
  const auto disabled = VulkanRayTracingDeviceRequest::disabledByEnvironmentValue;
  // Unset, empty, or a way of saying no.
  CHECK_FALSE(disabled(nullptr));
  for(const char* v : {"", " ", "0", " 0 ", "00", "0.0", "-0", "false", "FALSE", "off", "Off", "no"})
  {
    INFO("\"" << v << "\"");
    CHECK_FALSE(disabled(v));
  }
  for(const char* v : {"1", " 1", "2", "-1", "0.5", "true", "yes", "on", "y", "01", "0x", "no way"})
  {
    INFO("\"" << v << "\"");
    CHECK(disabled(v));
  }
}

TEST_CASE("RT device request: optional extensions follow the device", "[rt][device]")
{
  auto dev = deviceWithRequiredSet();
  dev.extensions.insert("VK_EXT_opacity_micromap");
  dev.extensions.insert("VK_EXT_ray_tracing_invocation_reorder");
  dev.extensions.insert("VK_EXT_pipeline_library_group_handles");

  VulkanRayTracingDeviceRequest r;
  r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
  REQUIRE(r.selected);
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  CHECK(r.hasInvocationReorder);
#endif
  CHECK(r.hasOpacityMicromap);
  CHECK(r.hasGroupHandles);

  VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
  VkPhysicalDeviceFeatures2 f2{};
  f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  f2.pNext = &vk12;
  r.chain(f2);

  // The caller's chain is still there, behind the ray tracing structs.
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_MAINTENANCE_1_FEATURES_KHR));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR));
  CHECK(chainHas(f2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT));
  CHECK(chainLength(f2.pNext) == int(r.extensions.size()) - 2 + 1);

  queryAllTrue(r);
  REQUIRE(r.resolve(f2, vk12));

  // Enabled as queried, minus what nothing uses.
  CHECK(r.accelerationStructure.accelerationStructure == VK_TRUE);
  CHECK(r.accelerationStructure.accelerationStructureHostCommands == VK_FALSE);
  CHECK(r.accelerationStructure.accelerationStructureCaptureReplay == VK_FALSE);
  CHECK(r.rayTracingPipeline.rayTracingPipelineShaderGroupHandleCaptureReplay == VK_FALSE);
  CHECK(r.rayTracingPipeline.rayTracingPipelineShaderGroupHandleCaptureReplayMixed == VK_FALSE);
  CHECK(r.opacityMicromap.micromapHostCommands == VK_FALSE);
  CHECK(r.opacityMicromap.micromap == VK_TRUE);

  const auto caps = r.caps(vk12);
  CHECK(caps.available);
  CHECK(caps.opacityMicromap);
  CHECK(caps.pipelineLibraryGroupHandles);
  CHECK(caps.traceRaysIndirect);
  CHECK(caps.traceRaysIndirect2);
  CHECK(caps.primitiveCulling);
  CHECK(caps.scalarBlockLayout);
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  CHECK(caps.invocationReorder);
#endif
}

TEST_CASE("RT device request: the chain for every set of optional extensions", "[rt][device]")
{
  // Front to back: the required five, then the optional ones present, then
  // what the caller had chained.
  for(int mask = 0; mask < 16; mask++)
  {
    const bool reorder = mask & 1, micromap = mask & 2, handlesExt = mask & 4,
               handlesKhr = mask & 8;
    auto dev = deviceWithRequiredSet();
    if(reorder)
      dev.extensions.insert("VK_EXT_ray_tracing_invocation_reorder");
    if(micromap)
      dev.extensions.insert("VK_EXT_opacity_micromap");
    if(handlesExt)
      dev.extensions.insert("VK_EXT_pipeline_library_group_handles");
    if(handlesKhr)
      dev.extensions.insert("VK_KHR_pipeline_library_group_handles");

    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    REQUIRE(r.selected);
    INFO("reorder " << reorder << " micromap " << micromap << " handles EXT " << handlesExt
                    << " KHR " << handlesKhr);

    std::vector<std::string> extensions = strings(VulkanRayTracingDeviceRequest::requiredExtensions());
    std::vector<VkStructureType> chain{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_MAINTENANCE_1_FEATURES_KHR,
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR};
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    if(reorder)
    {
      extensions.push_back("VK_EXT_ray_tracing_invocation_reorder");
      chain.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT);
    }
    CHECK(r.hasInvocationReorder == reorder);
#endif
    if(micromap)
    {
      extensions.push_back("VK_EXT_opacity_micromap");
      chain.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT);
    }
    CHECK(r.hasOpacityMicromap == micromap);
    if(handlesExt || handlesKhr)
    {
      // One of the two names, the KHR one when the headers and the device
      // have it: same struct either way.
#if defined(VK_KHR_pipeline_library_group_handles)
      extensions.push_back(
          handlesKhr ? "VK_KHR_pipeline_library_group_handles"
                     : "VK_EXT_pipeline_library_group_handles");
      chain.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_LIBRARY_GROUP_HANDLES_FEATURES_EXT);
      CHECK(r.hasGroupHandles);
#else
      if(handlesExt)
      {
        extensions.push_back("VK_EXT_pipeline_library_group_handles");
        chain.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_LIBRARY_GROUP_HANDLES_FEATURES_EXT);
      }
      CHECK(r.hasGroupHandles == handlesExt);
#endif
    }
    else
      CHECK_FALSE(r.hasGroupHandles);
    CHECK(strings(r.extensions) == extensions);

    Caller caller;
    r.chain(caller.features2);
    const auto own = Caller::ownChain();
    chain.insert(chain.end(), own.begin() + 1, own.end());
    CHECK(chainTypes(caller.features2.pNext) == chain);

    // What an absent optional extension would have enabled stays off.
    queryAllTrue(r);
    REQUIRE(r.resolve(caller.features2, caller.vk12));
    const auto caps = r.caps(caller.vk12);
    CHECK(caps.available);
    CHECK(caps.opacityMicromap == micromap);
#if defined(VK_EXT_ray_tracing_invocation_reorder)
    CHECK(caps.invocationReorder == reorder);
#endif
    CHECK(caps.pipelineLibraryGroupHandles == r.hasGroupHandles);
  }
}

TEST_CASE("RT device request: vkCreateDevice is given the selected extensions", "[rt][device]")
{
  auto dev = deviceWithRequiredSet();
  dev.extensions.insert("VK_EXT_opacity_micromap");
  VulkanRayTracingDeviceRequest r;
  r.select(VK_API_VERSION_1_3, VK_API_VERSION_1_4, dev);
  Caller caller;
  r.chain(caller.features2);
  queryAllTrue(r);
  REQUIRE(r.resolve(caller.features2, caller.vk12));

  FakeCreate create;
  create.results = {VK_SUCCESS};
  int warnings = 0;
  const VkResult res = r.createDevice(
      caller.features2, caller.info, caller.extensions, create, [&](VkResult) { warnings++; });
  CHECK(res == VK_SUCCESS);
  CHECK(warnings == 0);
  REQUIRE(create.calls.size() == 1);

  // The caller's extensions, then the ray tracing ones, in that order.
  std::vector<std::string> expected{"VK_KHR_swapchain", "VK_KHR_video_queue"};
  for(const char* e : VulkanRayTracingDeviceRequest::requiredExtensions())
    expected.emplace_back(e);
  expected.emplace_back("VK_EXT_opacity_micromap");
  CHECK(create.calls[0].extensions == expected);
  CHECK(create.calls[0].extensions.size() == 10);
  // The list the caller keeps is the one the device was created with.
  CHECK(strings(caller.extensions) == expected);
  CHECK(caller.info.ppEnabledExtensionNames == caller.extensions.data());
  CHECK(caller.info.enabledExtensionCount == 10);

  // features2, the six ray tracing structs, then the caller's three.
  CHECK(create.calls[0].chain.size() == 1 + 6 + 3);
  CHECK(create.calls[0].chain[1] == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);

  REQUIRE(r.selected);
  // The caps come from the request and, for the limits, from the device.
  int queries = 0;
  const auto caps = r.caps(caller.vk12, [&](VkPhysicalDeviceProperties2& props2) {
    queries++;
    // The header of each struct is read by copy: reading it through
    // VkBaseOutStructure is not something an optimizing build has to follow,
    // as the structs were not written through that type.
    for(void* s = props2.pNext; s;)
    {
      VkBaseOutStructure head;
      std::memcpy(&head, s, sizeof(head));
      if(head.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR)
      {
        auto* p = static_cast<VkPhysicalDeviceRayTracingPipelinePropertiesKHR*>(s);
        p->shaderGroupHandleSize = 32;
        p->maxRayRecursionDepth = 31;
      }
      if(head.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR)
        static_cast<VkPhysicalDeviceAccelerationStructurePropertiesKHR*>(s)
            ->minAccelerationStructureScratchOffsetAlignment = 128;
      s = head.pNext;
    }
  });
  CHECK(queries == 1);
  CHECK(caps.available);
  CHECK(caps.opacityMicromap);
  CHECK(caps.traceRaysIndirect);
  CHECK(caps.instanceApiVersion == VK_API_VERSION_1_3);
  CHECK(caps.deviceApiVersion == VK_API_VERSION_1_4);
  CHECK(caps.shaderGroupHandleSize == 32);
  CHECK(caps.maxRayRecursionDepth == 31);
  CHECK(caps.minAccelerationStructureScratchOffsetAlignment == 128);
}

TEST_CASE("RT device request: a refused creation is retried once without ray tracing", "[rt][device]")
{
  auto dev = deviceWithRequiredSet();
  dev.extensions.insert("VK_EXT_opacity_micromap");
  dev.extensions.insert("VK_EXT_ray_tracing_invocation_reorder");

  SECTION("the retry succeeds")
  {
    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    Caller caller;
    r.chain(caller.features2);
    queryAllTrue(r);
    REQUIRE(r.resolve(caller.features2, caller.vk12));

    FakeCreate create;
    create.results = {VK_ERROR_FEATURE_NOT_PRESENT, VK_SUCCESS};
    std::vector<VkResult> warnings;
    const VkResult res = r.createDevice(
        caller.features2, caller.info, caller.extensions, create,
        [&](VkResult failed) { warnings.push_back(failed); });

    CHECK(res == VK_SUCCESS);
    // One warning, with what the first creation answered.
    CHECK(warnings == std::vector<VkResult>{VK_ERROR_FEATURE_NOT_PRESENT});
    REQUIRE(create.calls.size() == 2);
    CHECK(create.calls[0].extensions.size() > 2);
    CHECK(create.calls[0].chain.size() > 4);

    // The second creation is the one a build without ray tracing makes:
    // the caller's extensions and the caller's chain, nothing else.
    CHECK(create.calls[1].extensions == std::vector<std::string>{"VK_KHR_swapchain", "VK_KHR_video_queue"});
    CHECK(create.calls[1].chain == Caller::ownChain());
    CHECK(strings(caller.extensions) == std::vector<std::string>{"VK_KHR_swapchain", "VK_KHR_video_queue"});
    CHECK(caller.info.enabledExtensionCount == 2);
    CHECK(caller.info.ppEnabledExtensionNames == caller.extensions.data());
    CHECK(caller.features2.pNext == &caller.vk11);
    CHECK(caller.vk13.pNext == nullptr);
    // What the caller enabled of its own is untouched.
    CHECK(caller.vk12.bufferDeviceAddress == VK_TRUE);

    // And the caps say so, without asking the device for limits.
    CHECK_FALSE(r.selected);
    CHECK(r.extensions.empty());
    int queries = 0;
    const auto caps = r.caps(caller.vk12, [&](VkPhysicalDeviceProperties2&) { queries++; });
    CHECK(queries == 0);
    CHECK_FALSE(caps.available);
    CHECK_FALSE(caps.opacityMicromap);
    CHECK_FALSE(caps.invocationReorder);
    CHECK_FALSE(caps.traceRaysIndirect);
    CHECK(caps.shaderGroupHandleSize == 0);
    CHECK(caps.deviceApiVersion == VK_API_VERSION_1_4);
  }

  SECTION("the retry fails too: no third attempt")
  {
    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    Caller caller;
    r.chain(caller.features2);
    queryAllTrue(r);
    REQUIRE(r.resolve(caller.features2, caller.vk12));

    FakeCreate create;
    create.results = {VK_ERROR_EXTENSION_NOT_PRESENT, VK_ERROR_INITIALIZATION_FAILED, VK_SUCCESS};
    int warnings = 0;
    const VkResult res = r.createDevice(
        caller.features2, caller.info, caller.extensions, create, [&](VkResult) { warnings++; });
    CHECK(res == VK_ERROR_INITIALIZATION_FAILED);
    CHECK(warnings == 1);
    CHECK(create.calls.size() == 2);
    CHECK_FALSE(r.caps(caller.vk12).available);
  }

  SECTION("without ray tracing a failure is final")
  {
    // Not selected: one creation, as before, and its result.
    auto bare = deviceWithRequiredSet();
    bare.extensions.erase("VK_KHR_ray_query");
    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, bare);
    Caller caller;
    r.chain(caller.features2);
    CHECK_FALSE(r.resolve(caller.features2, caller.vk12));

    FakeCreate create;
    create.results = {VK_ERROR_INITIALIZATION_FAILED, VK_SUCCESS};
    int warnings = 0;
    const VkResult res = r.createDevice(
        caller.features2, caller.info, caller.extensions, create, [&](VkResult) { warnings++; });
    CHECK(res == VK_ERROR_INITIALIZATION_FAILED);
    CHECK(warnings == 0);
    REQUIRE(create.calls.size() == 1);
    CHECK(create.calls[0].extensions == std::vector<std::string>{"VK_KHR_swapchain", "VK_KHR_video_queue"});
    CHECK(create.calls[0].chain == Caller::ownChain());
  }

  SECTION("a request that was never selected creates the device as before")
  {
    // SCORE_GFX_NO_RAYTRACING=1: select() is not called at all.
    VulkanRayTracingDeviceRequest r;
    Caller caller;
    r.chain(caller.features2);
    CHECK_FALSE(r.resolve(caller.features2, caller.vk12));
    FakeCreate create;
    create.results = {VK_SUCCESS};
    CHECK(r.createDevice(caller.features2, caller.info, caller.extensions, create, [](VkResult) {
      FAIL("no warning without ray tracing");
    }) == VK_SUCCESS);
    REQUIRE(create.calls.size() == 1);
    CHECK(create.calls[0].extensions.size() == 2);
    CHECK(create.calls[0].chain == Caller::ownChain());
    const auto caps = r.caps(caller.vk12);
    CHECK_FALSE(caps.available);
    CHECK(caps.instanceApiVersion == 0);
    CHECK(caps.deviceApiVersion == 0);
  }
}

TEST_CASE("RT device request: a missing required feature restores the chain", "[rt][device]")
{
  // 0..4: one of the five extension features; 5..9: the Vulkan 1.2 features
  // the acceleration structure and the scene bindings depend on.
  for(int missing = 0; missing < 10; missing++)
  {
    auto dev = deviceWithRequiredSet();
    dev.extensions.insert("VK_EXT_opacity_micromap");

    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    REQUIRE(r.selected);

    VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &vk12;
    r.chain(f2);
    REQUIRE(f2.pNext != &vk12);
    queryAllTrue(r);

    switch(missing)
    {
      case 0: r.accelerationStructure.accelerationStructure = VK_FALSE; break;
      case 1: r.rayTracingPipeline.rayTracingPipeline = VK_FALSE; break;
      case 2: r.rayQuery.rayQuery = VK_FALSE; break;
      case 3: r.maintenance1.rayTracingMaintenance1 = VK_FALSE; break;
      case 4: r.positionFetch.rayTracingPositionFetch = VK_FALSE; break;
      case 5: vk12.bufferDeviceAddress = VK_FALSE; break;
      case 6: vk12.descriptorIndexing = VK_FALSE; break;
      case 7: vk12.runtimeDescriptorArray = VK_FALSE; break;
      case 8: vk12.shaderSampledImageArrayNonUniformIndexing = VK_FALSE; break;
      case 9: vk12.shaderStorageBufferArrayNonUniformIndexing = VK_FALSE; break;
    }

    INFO(missing);
    CHECK_FALSE(r.resolve(f2, vk12));
    CHECK(f2.pNext == &vk12);
    CHECK(vk12.pNext == nullptr);
    CHECK_FALSE(r.selected);
    CHECK(r.extensions.empty());
    CHECK_FALSE(r.caps(vk12).available);

    // Nothing of it reaches vkCreateDevice.
    VkDeviceCreateInfo info{};
    info.pNext = &f2;
    std::vector<const char*> extensions{"VK_KHR_swapchain"};
    FakeCreate create;
    create.results = {VK_SUCCESS};
    CHECK(r.createDevice(f2, info, extensions, create, [](VkResult) {}) == VK_SUCCESS);
    REQUIRE(create.calls.size() == 1);
    CHECK(create.calls[0].extensions == std::vector<std::string>{"VK_KHR_swapchain"});
    CHECK(create.calls[0].chain.size() == 2);
  }

  // The control: with all ten, the request resolves.
  {
    auto dev = deviceWithRequiredSet();
    VulkanRayTracingDeviceRequest r;
    r.select(VK_API_VERSION_1_4, VK_API_VERSION_1_4, dev);
    VkPhysicalDeviceVulkan12Features vk12 = vk12AllTrue();
    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &vk12;
    r.chain(f2);
    queryAllTrue(r);
    CHECK(r.resolve(f2, vk12));
  }
}

TEST_CASE("RT device request: limits are read from the property chain", "[rt][device]")
{
  score::gfx::RayTracingCaps caps;
  caps.available = true;
  caps.invocationReorder = true;

  VulkanRayTracingDeviceRequest::Limits limits;
  VkPhysicalDeviceProperties2 props2{};
  props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  limits.chain(props2, caps);
  CHECK(chainHas(props2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR));
  CHECK(chainHas(props2.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR));

  // The values of the RTX 4090 this was written on.
  limits.pipeline.shaderGroupHandleSize = 32;
  limits.pipeline.shaderGroupBaseAlignment = 64;
  limits.pipeline.shaderGroupHandleAlignment = 32;
  limits.pipeline.maxShaderGroupStride = 4096;
  limits.pipeline.maxRayRecursionDepth = 31;
  limits.pipeline.maxRayHitAttributeSize = 32;
  limits.accelerationStructure.minAccelerationStructureScratchOffsetAlignment = 128;
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  limits.invocationReorder.rayTracingInvocationReorderReorderingHint
      = VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
#endif
  limits.read(caps);
  CHECK(caps.shaderGroupHandleSize == 32);
  CHECK(caps.shaderGroupBaseAlignment == 64);
  CHECK(caps.shaderGroupHandleAlignment == 32);
  CHECK(caps.maxShaderGroupStride == 4096);
  CHECK(caps.maxRayRecursionDepth == 31);
  CHECK(caps.maxRayHitAttributeSize == 32);
  CHECK(caps.minAccelerationStructureScratchOffsetAlignment == 128);
#if defined(VK_EXT_ray_tracing_invocation_reorder)
  CHECK(caps.invocationReorderReorders);
#endif
}

#else

TEST_CASE("RT device request: compiled out", "[rt][device]")
{
  // No SCORE_HAS_VULKAN_RAYTRACING: the caps exist and say no.
  score::gfx::RayTracingCaps caps;
  CHECK_FALSE(caps.available);
}

#endif
