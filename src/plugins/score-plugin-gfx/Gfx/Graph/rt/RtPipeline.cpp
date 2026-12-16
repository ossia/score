#include <Gfx/Graph/rt/RtPipeline.hpp>
#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>
#include <Gfx/Graph/rt/RtError.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <ossia/detail/small_vector.hpp>

#include <QtGlobal>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <system_error>
#include <thread>
#include <vector>

namespace score::gfx
{
namespace
{
using rtdetail::setError;

uint32_t stageOrUnused(int stage) noexcept
{
  return stage < 0 ? VK_SHADER_UNUSED_KHR : uint32_t(stage);
}

// What the device answered, for a message: the results a pipeline creation
// gives by name, the others by number.
std::string resultText(VkResult r)
{
  switch(r)
  {
    case VK_ERROR_OUT_OF_HOST_MEMORY:
      return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
      return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INVALID_SHADER_NV:
      return "VK_ERROR_INVALID_SHADER_NV";
    case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS:
      return "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS";
    case VK_PIPELINE_COMPILE_REQUIRED:
      return "VK_PIPELINE_COMPILE_REQUIRED";
    case VK_ERROR_UNKNOWN:
      return "VK_ERROR_UNKNOWN";
    default:
      return "VkResult " + std::to_string(int(r));
  }
}
}

VkResult rtJoinDeferredOperation(
    const RtDevice& d, VkDeferredOperationKHR operation, uint32_t threads)
{
  using namespace std::chrono_literals;
  // A helper works for as long as the operation has work for a thread:
  // VK_THREAD_IDLE_KHR means none now and maybe some later, so it waits a
  // little instead of spinning; anything else (done, or an error such as out
  // of memory) and it leaves.
  const auto help = [&d, operation] {
    for(;;)
    {
      const VkResult r = d.vk.DeferredOperationJoinKHR(d.dev, operation);
      if(r != VK_THREAD_IDLE_KHR)
        return;
      std::this_thread::sleep_for(1ms);
    }
  };
  std::vector<std::thread> helpers;
  try
  {
    helpers.reserve(threads > 1 ? threads - 1 : 0);
    for(uint32_t i = 1; i < threads; i++)
      helpers.emplace_back(help);
  }
  catch(const std::system_error&)
  {
    // No more threads to be had: the ones there are do the work.
  }
  catch(const std::bad_alloc&)
  {
  }

  // This thread joins until the operation has a result. A thread that left
  // with VK_THREAD_DONE_KHR did not wait for the others, and one that left
  // with an error left work behind: an operation must be joined to its end,
  // so this thread joins again for as long as the result is not there,
  // pausing when it had nothing to do or could not. A device that refuses
  // every join for that long is not going to finish: the join's error is the
  // result then.
  VkResult result;
  uint32_t failures = 0;
  while((result = d.vk.GetDeferredOperationResultKHR(d.dev, operation)) == VK_NOT_READY)
  {
    const VkResult r = d.vk.DeferredOperationJoinKHR(d.dev, operation);
    // Negative: an error. VK_THREAD_DONE_KHR and VK_THREAD_IDLE_KHR are
    // joins that went well and found nothing to do.
    if(r >= 0)
      failures = 0;
    else if(++failures >= kRtDeferredJoinFailures)
    {
      result = r;
      break;
    }
    if(r != VK_SUCCESS)
      std::this_thread::sleep_for(1ms);
  }
  for(auto& t : helpers)
    t.join();
  return result;
}

RtHitStageUse rtHitStageUse(
    const isf::raytrace_pipeline& rt, std::span<const uint32_t> instancesPerSbtOffset) noexcept
{
  RtHitStageUse use;
  const std::size_t stride = std::max<std::size_t>(1, rt.ray_types.size());
  // Per closest-hit stage; the last slot is "no closest-hit stage".
  // On the stack for the pipelines there are: this runs every frame.
  ossia::small_vector<uint64_t, 32> perStage(rt.stages.size() + 1, uint64_t(0));
  uint64_t total = 0;
  for(std::size_t offset = 0; offset < instancesPerSbtOffset.size(); offset++)
  {
    const uint32_t count = instancesPerSbtOffset[offset];
    if(count == 0)
      continue;
    // The record a ray of the first type runs on such an instance.
    const std::size_t group = std::size_t(rt.hit_group_offset) + (offset / stride) * stride;
    int stage = -1;
    if(rt.hit_group_offset >= 0 && group < rt.groups.size())
      stage = rt.groups[group].closest_hit;
    perStage[stage >= 0 && std::size_t(stage) < rt.stages.size() ? std::size_t(stage)
                                                                  : rt.stages.size()]
        += count;
    total += count;
  }
  uint64_t most = 0;
  for(uint64_t n : perStage)
  {
    if(n > 0)
      use.stages++;
    most = std::max(most, n);
  }
  use.share = total > 0 ? float(double(most) / double(total)) : 1.f;
  return use;
}

int rtPipelineCompileThreads() noexcept
{
  static const int threads = [] {
    if(qEnvironmentVariableIsSet("SCORE_RT_PIPELINE_THREADS"))
      return std::max(1, qEnvironmentVariableIntValue("SCORE_RT_PIPELINE_THREADS"));
    return int(std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
  }();
  return threads;
}

VkShaderStageFlagBits rtStageFlag(isf::raytrace_stage_kind kind) noexcept
{
  switch(kind)
  {
    case isf::raytrace_stage_kind::raygen:
      return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    case isf::raytrace_stage_kind::miss:
      return VK_SHADER_STAGE_MISS_BIT_KHR;
    case isf::raytrace_stage_kind::closest_hit:
      return VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    case isf::raytrace_stage_kind::any_hit:
      return VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    case isf::raytrace_stage_kind::intersection:
      return VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
    case isf::raytrace_stage_kind::callable:
      return VK_SHADER_STAGE_CALLABLE_BIT_KHR;
  }
  return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
}

std::vector<VkRayTracingShaderGroupCreateInfoKHR>
rtShaderGroups(const isf::raytrace_pipeline& rt)
{
  std::vector<VkRayTracingShaderGroupCreateInfoKHR> out;
  out.reserve(rt.groups.size());
  for(const auto& g : rt.groups)
  {
    VkRayTracingShaderGroupCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
    info.generalShader = VK_SHADER_UNUSED_KHR;
    info.closestHitShader = VK_SHADER_UNUSED_KHR;
    info.anyHitShader = VK_SHADER_UNUSED_KHR;
    info.intersectionShader = VK_SHADER_UNUSED_KHR;
    switch(g.type)
    {
      case isf::raytrace_shader_group::general:
        info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        info.generalShader = stageOrUnused(g.general_stage);
        break;
      case isf::raytrace_shader_group::triangles_hit:
        info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        info.closestHitShader = stageOrUnused(g.closest_hit);
        info.anyHitShader = stageOrUnused(g.any_hit);
        break;
      case isf::raytrace_shader_group::procedural_hit:
        info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR;
        info.closestHitShader = stageOrUnused(g.closest_hit);
        info.anyHitShader = stageOrUnused(g.any_hit);
        info.intersectionShader = stageOrUnused(g.intersection);
        break;
    }
    out.push_back(info);
  }
  return out;
}

uint32_t rtRecursionDepth(const isf::raytrace_pipeline& rt, const RayTracingCaps& caps) noexcept
{
  const uint32_t asked = rt.max_recursion_depth < 0 ? 0u : uint32_t(rt.max_recursion_depth);
  return std::min(asked, caps.maxRayRecursionDepth);
}

VkDeviceSize RtSbtLayout::recordOffset(uint32_t group) const noexcept
{
  for(const RtSbtRegion* r : {&raygen, &miss, &hit, &callable})
    if(r->count > 0 && group >= r->firstGroup && group - r->firstGroup < r->count)
      return r->offset + VkDeviceSize(group - r->firstGroup) * r->stride;
  return ~VkDeviceSize(0);
}

RtSbtLayout rtSbtLayout(const isf::raytrace_pipeline& rt, const RayTracingCaps& caps)
{
  RtSbtLayout l;
  l.handleSize = caps.shaderGroupHandleSize;
  if(caps.shaderGroupHandleSize == 0)
  {
    l.error = "the device reports no shader group handle size";
    return l;
  }

  // The descriptor's own account of its groups.
  const std::size_t rayTypes = rt.ray_types.size();
  const std::size_t hitCount = rt.hit_groups.size() * rayTypes;
  const std::size_t expected = 1 + rt.miss.size() + hitCount + rt.callables.size();
  if(rt.groups.size() != expected || rt.miss_group_offset != 1
     || rt.hit_group_offset != int(1 + rt.miss.size())
     || rt.callable_group_offset != int(1 + rt.miss.size() + hitCount))
  {
    l.error = "the shader groups do not match the MISS, HIT_GROUPS and CALLABLES lists";
    return l;
  }

  const VkDeviceSize stride = rtAlignUp(caps.shaderGroupHandleSize, caps.shaderGroupHandleAlignment);
  if(caps.maxShaderGroupStride && stride > caps.maxShaderGroupStride)
  {
    l.error = "a shader binding table record is larger than the device's maximum stride";
    return l;
  }

  VkDeviceSize at = 0;
  const auto place = [&](RtSbtRegion& r, uint32_t firstGroup, std::size_t count) {
    r.firstGroup = firstGroup;
    r.count = uint32_t(count);
    if(count == 0)
      return;
    at = rtAlignUp(at, caps.shaderGroupBaseAlignment);
    r.offset = at;
    r.stride = stride;
    r.size = stride * count;
    at += r.size;
  };
  place(l.raygen, 0, 1);
  place(l.miss, uint32_t(rt.miss_group_offset), rt.miss.size());
  place(l.hit, uint32_t(rt.hit_group_offset), hitCount);
  place(l.callable, uint32_t(rt.callable_group_offset), rt.callables.size());
  l.size = at;
  return l;
}

RtPipeline RtPipeline::create(
    const RtDevice& d, const isf::raytrace_pipeline& rt,
    std::span<const std::vector<uint32_t>> spirv, VkDescriptorSetLayout setLayout,
    std::string* error, VkPipelineCache cache)
{
  RtPipeline p;
  if(!d)
  {
    setError(error, "no ray tracing device");
    return p;
  }
  if(rt.stages.empty() || rt.stages[0].kind != isf::raytrace_stage_kind::raygen)
  {
    setError(error, "the pipeline has no raygen stage");
    return p;
  }
  if(spirv.size() != rt.stages.size())
  {
    setError(error, "one SPIR-V module per stage is needed");
    return p;
  }
  p.sbtLayout = rtSbtLayout(rt, d.caps);
  if(!p.sbtLayout.valid())
  {
    setError(error, p.sbtLayout.error);
    return {};
  }
  // The device bounds the attributes an intersection stage reports (there is
  // no such bound on payloads): a larger one is invalid, and the driver's
  // answer to it does not say why.
  if(d.caps.maxRayHitAttributeSize > 0 && rt.max_hit_attribute_size > 0
     && uint32_t(rt.max_hit_attribute_size) > d.caps.maxRayHitAttributeSize)
  {
    std::string name;
    for(const auto& a : rt.hit_attributes)
      if(a.size == rt.max_hit_attribute_size)
      {
        name = a.name;
        break;
      }
    setError(
        error, "the hit attribute \"" + name + "\" takes "
                   + std::to_string(rt.max_hit_attribute_size)
                   + " bytes; the device takes at most "
                   + std::to_string(d.caps.maxRayHitAttributeSize));
    return {};
  }

  std::vector<VkShaderModule> modules(spirv.size(), VK_NULL_HANDLE);
  const auto destroyModules = [&] {
    for(auto m : modules)
      if(m != VK_NULL_HANDLE)
        d.vk.DestroyShaderModule(d.dev, m, nullptr);
  };
  const auto fail = [&](std::string text) {
    destroyModules();
    p.destroy(d);
    setError(error, std::move(text));
    return RtPipeline{};
  };

  std::vector<VkPipelineShaderStageCreateInfo> stages(spirv.size());
  for(std::size_t i = 0; i < spirv.size(); i++)
  {
    if(spirv[i].empty())
      return fail("stage \"" + rt.stages[i].name + "\" has no SPIR-V");
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = spirv[i].size() * sizeof(uint32_t);
    info.pCode = spirv[i].data();
    if(d.vk.CreateShaderModule(d.dev, &info, nullptr, &modules[i]) != VK_SUCCESS)
    {
      modules[i] = VK_NULL_HANDLE;
      return fail("vkCreateShaderModule failed for stage \"" + rt.stages[i].name + "\"");
    }
    stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[i].stage = rtStageFlag(rt.stages[i].kind);
    stages[i].module = modules[i];
    stages[i].pName = "main";
  }

  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = setLayout != VK_NULL_HANDLE ? 1 : 0;
  layoutInfo.pSetLayouts = &setLayout;
  if(d.vk.CreatePipelineLayout(d.dev, &layoutInfo, nullptr, &p.layout) != VK_SUCCESS)
  {
    p.layout = VK_NULL_HANDLE;
    return fail("vkCreatePipelineLayout failed");
  }

  const auto groups = rtShaderGroups(rt);
  p.recursionDepth = rtRecursionDepth(rt, d.caps);

  VkRayTracingPipelineCreateInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
  info.stageCount = uint32_t(stages.size());
  info.pStages = stages.data();
  info.groupCount = uint32_t(groups.size());
  info.pGroups = groups.data();
  info.maxPipelineRayRecursionDepth = p.recursionDepth;
  info.layout = p.layout;
  // The driver compiles every stage here, and that is where the time of a
  // first launch goes (seconds for a stage that holds a BSDF). As a deferred
  // operation the work can be joined by several threads, which then compile
  // the stages side by side; a driver that does not defer does it all in the
  // call, as before.
  VkResult created = VK_ERROR_UNKNOWN;
  VkDeferredOperationKHR deferred = VK_NULL_HANDLE;
  if(rtPipelineCompileThreads() > 1
     && d.vk.CreateDeferredOperationKHR(d.dev, nullptr, &deferred) != VK_SUCCESS)
    deferred = VK_NULL_HANDLE;
  if(deferred != VK_NULL_HANDLE)
  {
    const VkResult res = d.vk.CreateRayTracingPipelinesKHR(
        d.dev, deferred, cache, 1, &info, nullptr, &p.pipeline);
    if(res == VK_OPERATION_DEFERRED_KHR)
    {
      const uint32_t wanted = std::min<uint32_t>(
          uint32_t(rtPipelineCompileThreads()),
          std::max<uint32_t>(1u, d.vk.GetDeferredOperationMaxConcurrencyKHR(d.dev, deferred)));
      created = rtJoinDeferredOperation(d, deferred, wanted);
      p.compileThreads = wanted;
    }
    else
    {
      // VK_OPERATION_NOT_DEFERRED_KHR: done in the call, with success.
      created = res == VK_OPERATION_NOT_DEFERRED_KHR ? VK_SUCCESS : res;
    }
    // Only a completed operation may be destroyed: one that was given up
    // stays with the device.
    if(res != VK_OPERATION_DEFERRED_KHR
       || d.vk.GetDeferredOperationResultKHR(d.dev, deferred) != VK_NOT_READY)
      d.vk.DestroyDeferredOperationKHR(d.dev, deferred, nullptr);
  }
  else
  {
    created = d.vk.CreateRayTracingPipelinesKHR(
        d.dev, VK_NULL_HANDLE, cache, 1, &info, nullptr, &p.pipeline);
  }
  if(created != VK_SUCCESS)
  {
    p.pipeline = VK_NULL_HANDLE;
    return fail("vkCreateRayTracingPipelinesKHR failed: " + resultText(created));
  }
  destroyModules();
  modules.clear();

  // The shader binding table: the handle of each group, at its record.
  const uint32_t handleSize = d.caps.shaderGroupHandleSize;
  std::vector<uint8_t> handles(groups.size() * std::size_t(handleSize));
  if(d.vk.GetRayTracingShaderGroupHandlesKHR(
         d.dev, p.pipeline, 0, uint32_t(groups.size()), handles.size(), handles.data())
     != VK_SUCCESS)
    return fail("vkGetRayTracingShaderGroupHandlesKHR failed");

  p.sbt = RtBuffer::create(
      d, p.sbtLayout.size, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
      d.caps.shaderGroupBaseAlignment);
  if(!p.sbt || !p.sbt.mapped)
    return fail("no memory for the shader binding table");

  auto* table = static_cast<uint8_t*>(p.sbt.mapped);
  std::memset(table, 0, p.sbtLayout.size);
  for(uint32_t g = 0; g < groups.size(); g++)
  {
    const VkDeviceSize at = p.sbtLayout.recordOffset(g);
    if(at == ~VkDeviceSize(0) || at + handleSize > p.sbtLayout.size)
      return fail("a shader group has no record in the shader binding table");
    std::memcpy(table + at, handles.data() + std::size_t(g) * handleSize, handleSize);
  }

  const auto region = [&](const RtSbtRegion& r) {
    VkStridedDeviceAddressRegionKHR out{};
    if(r.count == 0)
      return out;
    out.deviceAddress = p.sbt.address + r.offset;
    out.stride = r.stride;
    out.size = r.size;
    return out;
  };
  p.raygen = region(p.sbtLayout.raygen);
  p.miss = region(p.sbtLayout.miss);
  p.hit = region(p.sbtLayout.hit);
  p.callable = region(p.sbtLayout.callable);
  return p;
}

void RtPipeline::trace(
    const RtDevice& d, const RtFrameCommands& cmd, VkDescriptorSet set, uint32_t width,
    uint32_t height, uint32_t depth)
{
  if(!d || !cmd || pipeline == VK_NULL_HANDLE)
    return;
  d.vk.CmdBindPipeline(cmd.cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
  if(set != VK_NULL_HANDLE)
    d.vk.CmdBindDescriptorSets(
        cmd.cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, layout, 0, 1, &set, 0, nullptr);
  d.vk.CmdTraceRaysKHR(cmd.cb, &raygen, &miss, &hit, &callable, width, height, depth);
  lastUsedSlot = cmd.slot;
}

bool RtPipeline::destroy(const RtDevice& d)
{
  if(pipeline != VK_NULL_HANDLE || layout != VK_NULL_HANDLE)
  {
    if(d.dev == VK_NULL_HANDLE || !d.vk.DestroyPipeline || !d.vk.DestroyPipelineLayout)
      return false;
    if(pipeline != VK_NULL_HANDLE)
      d.vk.DestroyPipeline(d.dev, pipeline, nullptr);
    if(layout != VK_NULL_HANDLE)
      d.vk.DestroyPipelineLayout(d.dev, layout, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout = VK_NULL_HANDLE;
  }
  if(!sbt.destroy(d))
    return false;
  *this = {};
  return true;
}
}

#endif
