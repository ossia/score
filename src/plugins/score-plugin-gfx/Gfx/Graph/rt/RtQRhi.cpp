#include <Gfx/Graph/rt/RtQRhi.hpp>

#include <Gfx/Graph/BufferWriteSerial.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <atomic>

namespace score::gfx
{
namespace
{
// qrhivulkan.cpp, accessIsWrite.
constexpr bool accessIsWrite(VkAccessFlags access) noexcept
{
  return (access
          & (VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
             | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT
             | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT))
         != 0;
}

// qrhivulkan.cpp, aspectMaskForTextureFormat.
VkImageAspectFlags aspectOf(QRhiTexture::Format format) noexcept
{
  switch(format)
  {
    case QRhiTexture::D16:
    case QRhiTexture::D24:
    case QRhiTexture::D32F:
      return VK_IMAGE_ASPECT_DEPTH_BIT;
    case QRhiTexture::D24S8:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    case QRhiTexture::D32FS8:
#endif
      return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default:
      return VK_IMAGE_ASPECT_COLOR_BIT;
  }
}
}

static std::atomic<uint64_t> g_nativeSections{0};

uint64_t rtNativeSectionCount() noexcept
{
  return g_nativeSections.load(std::memory_order_relaxed);
}

RtFrameCommands rtBeginNative(QRhi& rhi, QRhiCommandBuffer& cb)
{
  if(rhi.backend() != QRhi::Vulkan)
    return {};
  g_nativeSections.fetch_add(1, std::memory_order_relaxed);
  cb.beginExternal();
  auto* nh = static_cast<const QRhiVulkanCommandBufferNativeHandles*>(cb.nativeHandles());
  if(!nh || nh->commandBuffer == VK_NULL_HANDLE)
  {
    cb.endExternal();
    return {};
  }
  return RtFrameCommands{nh->commandBuffer, rhi.currentFrameSlot(), &rhi, &cb};
}

void rtEndNative(QRhiCommandBuffer& cb)
{
  cb.endExternal();
}

RtImageTransition rtImageTransition(
    VkImage image, VkImageAspectFlags aspect, const RtTextureUse& last,
    const RtTextureUse& next) noexcept
{
  RtImageTransition t;
  if(last.layout == next.layout && last.access == next.access && last.stage == next.stage
     && !accessIsWrite(next.access))
    return t;

  t.needed = true;
  t.barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  t.barrier.srcAccessMask = last.access;
  t.barrier.dstAccessMask = next.access;
  // A texture QRhi created and never used is PREINITIALIZED, which is a legal
  // old layout.
  t.barrier.oldLayout = last.layout;
  t.barrier.newLayout = next.layout;
  t.barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  t.barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  t.barrier.image = image;
  t.barrier.subresourceRange.aspectMask = aspect;
  t.barrier.subresourceRange.baseMipLevel = 0;
  t.barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
  t.barrier.subresourceRange.baseArrayLayer = 0;
  t.barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
  t.srcStage = last.stage ? last.stage : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  t.dstStage = next.stage;
  return t;
}

void rtUseTexture(
    const RtDevice& d, const RtFrameCommands& cmd, QRhiTexture& tex,
    const RtTextureUse& use)
{
  if(!d || !cmd)
    return;
  auto* texD = QRHI_RES(QVkTexture, &tex);
  if(texD->image == VK_NULL_HANDLE)
    return;

  auto& s = texD->usageState;
  const auto t = rtImageTransition(
      texD->image, aspectOf(tex.format()), RtTextureUse{s.layout, s.access, s.stage}, use);
  if(t.needed)
    d.vk.CmdPipelineBarrier(
        cmd.cb, t.srcStage, t.dstStage, 0, 0, nullptr, 0, nullptr, 1, &t.barrier);

  s.layout = use.layout;
  s.access = use.access;
  s.stage = use.stage;
  texD->lastActiveFrameSlot = cmd.slot;
}

VkBuffer rtUseBuffer(
    const RtDevice& d, const RtFrameCommands& cmd, QRhiBuffer& buf, VkAccessFlags access,
    VkPipelineStageFlags stage)
{
  if(!d || !cmd)
    return VK_NULL_HANDLE;
  const VkBuffer native = rtNativeBuffer(cmd, buf);
  if(native == VK_NULL_HANDLE)
    return VK_NULL_HANDLE;

  auto* bufD = QRHI_RES(QVkBuffer, &buf);
  // The state of a non-Dynamic buffer is in entry 0, like its VkBuffer.
  const int slot = buf.type() == QRhiBuffer::Dynamic ? cmd.slot : 0;
  auto& s = bufD->usageState[slot];
  // As trackedBufferBarrier: nothing to wait for on a first use, nor between
  // two reads.
  if(s.stage && !(s.access == access && s.stage == stage && !accessIsWrite(access)))
  {
    VkBufferMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    barrier.srcAccessMask = s.access;
    barrier.dstAccessMask = access;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = native;
    barrier.offset = 0;
    barrier.size = VK_WHOLE_SIZE;
    d.vk.CmdPipelineBarrier(cmd.cb, s.stage, stage, 0, 0, nullptr, 1, &barrier, 0, nullptr);
  }
  s.access = access;
  s.stage = stage;
  bufD->lastActiveFrameSlot = cmd.slot;
  // Native stages are about to write it: QRhi does not see that.
  if(accessIsWrite(access))
    noteNativeBufferWrite(&buf);
  return native;
}

void rtUseSampler(const RtFrameCommands& cmd, QRhiSampler& sampler)
{
  if(cmd)
    QRHI_RES(QVkSampler, &sampler)->lastActiveFrameSlot = cmd.slot;
}

VkImageView rtNativeImageView(QRhiTexture& tex)
{
  return QRHI_RES(QVkTexture, &tex)->imageView;
}

VkSampler rtNativeSampler(QRhiSampler& sampler)
{
  return QRHI_RES(QVkSampler, &sampler)->sampler;
}

VkBuffer rtNativeBuffer(const RtFrameCommands& cmd, QRhiBuffer& buf)
{
  auto* bufD = QRHI_RES(QVkBuffer, &buf);
  if(buf.type() != QRhiBuffer::Dynamic)
    return bufD->buffers[0];
  if(cmd.slot < 0 || cmd.slot >= QVK_FRAMES_IN_FLIGHT)
    return VK_NULL_HANDLE;

  // Not QRhiBuffer::nativeBuffer(): it runs the pending host writes of every
  // slot, under a frame in flight. A read-back runs those of the current one
  // alone; that of a Dynamic buffer is done at once and records nothing.
  if(!bufD->pendingDynamicUpdates[cmd.slot].isEmpty())
  {
    auto* batch
        = cmd.rhi && cmd.commands ? cmd.rhi->nextResourceUpdateBatch() : nullptr;
    if(!batch)
      return VK_NULL_HANDLE;
    QRhiReadbackResult unused;
    batch->readBackBuffer(&buf, 0, 1, &unused);
    cmd.commands->resourceUpdate(batch);
  }
  return bufD->buffers[cmd.slot];
}

namespace
{
// QRhi numbers every resource of the process (globalResourceId, from 1) and
// counts, per resource, how many times its native objects were created
// (generation): together they name one set of native objects. One is added
// to the number so that the result is never 0, which means "not known".
constexpr uint64_t identityOf(quint64 resourceId, uint generation) noexcept
{
  return ((uint64_t(resourceId) + 1) << 24) | (uint64_t(generation) & 0xFFFFFFu);
}
}

uint64_t rtTextureIdentity(QRhiTexture& tex)
{
  return identityOf(tex.globalResourceId(), QRHI_RES(QVkTexture, &tex)->generation);
}

uint64_t rtBufferIdentity(QRhiBuffer& buf)
{
  return identityOf(buf.globalResourceId(), QRHI_RES(QVkBuffer, &buf)->generation);
}

uint64_t rtSamplerIdentity(QRhiSampler& sampler)
{
  return identityOf(sampler.globalResourceId(), QRHI_RES(QVkSampler, &sampler)->generation);
}

uint32_t rtNativeMipLevels(QRhiTexture& tex)
{
  return QRHI_RES(QVkTexture, &tex)->mipLevelCount;
}
}

#endif
