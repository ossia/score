#pragma once
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score_plugin_gfx_export.h>

#include <span>
#include <string>

namespace score::gfx
{
/**
 * @brief A compute pipeline made natively, for a compute shader that reads an
 * acceleration structure through ray queries.
 *
 * QRhi has no acceleration structure binding: a QRhiComputePipeline cannot
 * be given one. Such a shader is compiled by QRhi's baker like any other
 * (its SPIR-V is this pipeline's module), its other resources stay QRhi's,
 * described and put in state by rtDescribeBindings / rtUseBindings with the
 * compute stage, and the dispatch is recorded between rtBeginNative and
 * rtEndNative.
 */
struct RtComputePipeline
{
  VkPipeline pipeline{VK_NULL_HANDLE};
  VkPipelineLayout layout{VK_NULL_HANDLE};
  /// Slot of the last frame it was dispatched in.
  int lastUsedSlot{RtRetireQueue::NoSlot};

  explicit operator bool() const noexcept { return pipeline != VK_NULL_HANDLE; }

  /**
   * @param spirv the compute stage, entry point `main`.
   * @param setLayout the layout of descriptor set 0 (RtDescriptorSets::layout).
   * @param cache the pipeline cache the driver looks the stage up in and adds
   *        it to (RtPipelineCache, as RtPipeline::create); none: compiled
   *        every time the pipeline is made.
   * Empty, with nothing left allocated and @p error set, on failure.
   */
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtComputePipeline create(
      const RtDevice& d, std::span<const uint32_t> spirv, VkDescriptorSetLayout setLayout,
      std::string* error = nullptr, VkPipelineCache cache = VK_NULL_HANDLE);

  /// Binds the pipeline and @p set and dispatches @p x * @p y * @p z work
  /// groups, between rtBeginNative and rtEndNative.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  void dispatch(
      const RtDevice& d, const RtFrameCommands& cmd, VkDescriptorSet set, uint32_t x,
      uint32_t y, uint32_t z);

  /// Immediate; see RtBuffer::destroy.
  SCORE_PLUGIN_GFX_TEST_EXPORT bool destroy(const RtDevice& d);
};
}

#endif
