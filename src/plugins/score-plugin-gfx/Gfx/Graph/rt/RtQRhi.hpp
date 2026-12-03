#pragma once
#include <Gfx/Graph/rt/RtBuffer.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score_plugin_gfx_export.h>

namespace score::gfx
{
/**
 * @brief Native Vulkan commands inside a QRhi frame, and QRhi resources used
 * by them.
 *
 * QRhi records its own commands lazily and tracks, per texture and per buffer,
 * the layout / access / stage of their last use, to emit the barrier the next
 * use needs (qrhivulkan.cpp, trackedImageBarrier and trackedBufferBarrier). It
 * also remembers the frame slot each resource was last used in, to delay its
 * destruction (lastActiveFrameSlot, executeDeferredReleases). A native command
 * that uses a QRhi texture, buffer or sampler has to keep both up to date, or
 * the next QRhi pass or readback transitions from a state the image is not
 * in, and a resource released right after the frame is destroyed while the
 * GPU still uses it.
 *
 * QRhiTexture::setNativeLayout only sets the layout: the access and stage of
 * the last use stay what QRhi last recorded, so the barrier QRhi emits later
 * does not wait for a native write. The functions below set all three,
 * through the private QVk* structs, which is why they need this Qt.
 */

/// Where native commands of the current frame go.
struct RtFrameCommands
{
  VkCommandBuffer cb{VK_NULL_HANDLE};
  /// QRhi::currentFrameSlot(): what objects used by these commands are
  /// retired with (RetireQueue::retire).
  int slot{-1};
  /// The frame they are part of, for what only QRhi can do (rtNativeBuffer).
  QRhi* rhi{};
  QRhiCommandBuffer* commands{};

  explicit operator bool() const noexcept { return cb != VK_NULL_HANDLE; }
};

/**
 * Starts native recording: QRhiCommandBuffer::beginExternal(), which records
 * what QRhi had deferred so far, then the frame's VkCommandBuffer.
 *
 * Only outside a render or compute pass: inside one, QRhi hands out a
 * secondary command buffer that inherits the render pass, where acceleration
 * structure builds and vkCmdTraceRaysKHR are not allowed. Empty when @p rhi is
 * not Vulkan. Every call is matched by rtEndNative.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
RtFrameCommands rtBeginNative(QRhi& rhi, QRhiCommandBuffer& cb);
SCORE_PLUGIN_GFX_TEST_EXPORT
void rtEndNative(QRhiCommandBuffer& cb);
/// How many native sections were begun in this process. For tests: a graph
/// that traces nothing must not move it.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint64_t rtNativeSectionCount() noexcept;

/// What a native command does with a QRhi texture.
struct RtTextureUse
{
  VkImageLayout layout{VK_IMAGE_LAYOUT_GENERAL};
  VkAccessFlags access{0};
  VkPipelineStageFlags stage{0};
};

/// A storage image the ray tracing stages read and write.
inline constexpr RtTextureUse rtStorageImageUse{
    VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
    VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR};
/// A texture the ray tracing stages sample.
inline constexpr RtTextureUse rtSampledTextureUse{
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
    VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR};

/// The barrier between the last recorded use of an image and @p next, as
/// QRhi's trackedImageBarrier decides it: none for a read after the same
/// read. `srcStage` is never 0.
struct RtImageTransition
{
  bool needed{false};
  VkImageMemoryBarrier barrier{};
  VkPipelineStageFlags srcStage{0};
  VkPipelineStageFlags dstStage{0};
};
SCORE_PLUGIN_GFX_TEST_EXPORT
RtImageTransition rtImageTransition(
    VkImage image, VkImageAspectFlags aspect, const RtTextureUse& last,
    const RtTextureUse& next) noexcept;

/**
 * Records the barrier that takes @p tex from its last use (QRhi's or native)
 * to @p use, and makes that QRhi's idea of the texture: layout, access, stage
 * and last active frame slot. Call between rtBeginNative and rtEndNative,
 * before the command that uses the texture.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
void rtUseTexture(
    const RtDevice& d, const RtFrameCommands& cmd, QRhiTexture& tex,
    const RtTextureUse& use);

/// Same for a QRhi buffer used by the ray tracing stages (@p access:
/// VK_ACCESS_SHADER_READ_BIT, plus WRITE for a storage buffer they write).
/// Returns the VkBuffer of the frame slot, null if the buffer has none.
SCORE_PLUGIN_GFX_TEST_EXPORT
VkBuffer rtUseBuffer(
    const RtDevice& d, const RtFrameCommands& cmd, QRhiBuffer& buf,
    VkAccessFlags access,
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);

/// A sampler has no state, only a lifetime.
SCORE_PLUGIN_GFX_TEST_EXPORT
void rtUseSampler(const RtFrameCommands& cmd, QRhiSampler& sampler);

/// The native handles behind QRhi resources, for descriptor writes.
SCORE_PLUGIN_GFX_TEST_EXPORT VkImageView rtNativeImageView(QRhiTexture& tex);
SCORE_PLUGIN_GFX_TEST_EXPORT VkSampler rtNativeSampler(QRhiSampler& sampler);
/// The VkBuffer the frame of @p cmd must use: a Dynamic QRhi buffer has one
/// per frame slot. Applies the host writes that one has pending, and leaves
/// the others alone: the GPU may still read them for an earlier frame.
SCORE_PLUGIN_GFX_TEST_EXPORT
VkBuffer rtNativeBuffer(const RtFrameCommands& cmd, QRhiBuffer& buf);
/// Which native objects are behind a QRhi resource now (RtBinding::identity):
/// never 0, and another number once the resource has been created again, or
/// for another resource that got the handles of a destroyed one.
SCORE_PLUGIN_GFX_TEST_EXPORT uint64_t rtTextureIdentity(QRhiTexture& tex);
SCORE_PLUGIN_GFX_TEST_EXPORT uint64_t rtBufferIdentity(QRhiBuffer& buf);
SCORE_PLUGIN_GFX_TEST_EXPORT uint64_t rtSamplerIdentity(QRhiSampler& sampler);
/// Mip levels of the VkImage behind @p tex.
SCORE_PLUGIN_GFX_TEST_EXPORT uint32_t rtNativeMipLevels(QRhiTexture& tex);
}

#endif
