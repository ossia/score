#include <Gfx/Graph/rt/RtCompute.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

namespace score::gfx
{
RtComputePipeline RtComputePipeline::create(
    const RtDevice& d, std::span<const uint32_t> spirv, VkDescriptorSetLayout setLayout,
    std::string* error, VkPipelineCache cache)
{
  RtComputePipeline p;
  const auto fail = [&](std::string why) {
    if(error)
      *error = std::move(why);
    p.destroy(d);
    return RtComputePipeline{};
  };
  if(!d || !d.vk.CreateComputePipelines || !d.vk.CmdDispatch)
    return fail("the device has no native compute functions");
  if(spirv.empty())
    return fail("the compute stage has no SPIR-V");

  VkShaderModule module = VK_NULL_HANDLE;
  VkShaderModuleCreateInfo moduleInfo{};
  moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  moduleInfo.codeSize = spirv.size() * sizeof(uint32_t);
  moduleInfo.pCode = spirv.data();
  if(d.vk.CreateShaderModule(d.dev, &moduleInfo, nullptr, &module) != VK_SUCCESS)
    return fail("vkCreateShaderModule failed for the compute stage");

  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = setLayout != VK_NULL_HANDLE ? 1 : 0;
  layoutInfo.pSetLayouts = &setLayout;
  if(d.vk.CreatePipelineLayout(d.dev, &layoutInfo, nullptr, &p.layout) != VK_SUCCESS)
  {
    p.layout = VK_NULL_HANDLE;
    d.vk.DestroyShaderModule(d.dev, module, nullptr);
    return fail("vkCreatePipelineLayout failed");
  }

  VkComputePipelineCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = module;
  info.stage.pName = "main";
  info.layout = p.layout;
  const VkResult res = d.vk.CreateComputePipelines(d.dev, cache, 1, &info, nullptr, &p.pipeline);
  d.vk.DestroyShaderModule(d.dev, module, nullptr);
  if(res != VK_SUCCESS)
  {
    p.pipeline = VK_NULL_HANDLE;
    return fail("vkCreateComputePipelines failed");
  }
  return p;
}

void RtComputePipeline::dispatch(
    const RtDevice& d, const RtFrameCommands& cmd, VkDescriptorSet set, uint32_t x,
    uint32_t y, uint32_t z)
{
  if(!d || !cmd || pipeline == VK_NULL_HANDLE)
    return;
  d.vk.CmdBindPipeline(cmd.cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  if(set != VK_NULL_HANDLE)
    d.vk.CmdBindDescriptorSets(
        cmd.cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
  d.vk.CmdDispatch(cmd.cb, x, y, z);
  lastUsedSlot = cmd.slot;
}

bool RtComputePipeline::destroy(const RtDevice& d)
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
  return true;
}
}

#endif
