#pragma once
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <isf.hpp>

#include <score_plugin_gfx_export.h>

#include <span>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * A ray tracing pipeline and its shader binding table, from what
 * isf::parser gives for a RAW_RAYTRACE_PIPELINE shader: the descriptor
 * (isf::raytrace_pipeline) and one SPIR-V module per entry of its `stages`.
 *
 * The order of the shader groups, hence of the shader binding table, is the
 * one the descriptor documents (isf.hpp, raytrace_pipeline::groups):
 *
 *   [0]                               raygen
 *   [miss_group_offset + m]           MISS[m]
 *   [hit_group_offset + h * R + r]    HIT_GROUPS[h] for ray type r
 *   [callable_group_offset + c]       CALLABLES[c]
 *
 * with R the number of ray types: rays are traced with sbtRecordStride = R
 * and sbtRecordOffset = the ray type, and an instance of hit group h has
 * RtInstance::sbtOffset = h * R.
 */

SCORE_PLUGIN_GFX_TEST_EXPORT
VkShaderStageFlagBits rtStageFlag(isf::raytrace_stage_kind kind) noexcept;

/// The groups of @p rt as Vulkan wants them: stage indices are indices into
/// rt.stages, which is the order of the pipeline's stage list.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<VkRayTracingShaderGroupCreateInfoKHR>
rtShaderGroups(const isf::raytrace_pipeline& rt);

/// The depth the pipeline is created with: what the shader asks for, at most
/// what the device does. When that is less than the shader asks for, its
/// stages must have been compiled knowing it
/// (isf::raytrace_capability_defines): whoever creates the pipeline checks.
SCORE_PLUGIN_GFX_TEST_EXPORT
uint32_t rtRecursionDepth(const isf::raytrace_pipeline& rt, const RayTracingCaps& caps) noexcept;

/// One of the four tables of the shader binding table.
struct RtSbtRegion
{
  VkDeviceSize offset{0}; //!< in the buffer; a multiple of shaderGroupBaseAlignment
  VkDeviceSize stride{0}; //!< between records; a multiple of shaderGroupHandleAlignment
  VkDeviceSize size{0};   //!< stride * count
  uint32_t firstGroup{0}; //!< index in raytrace_pipeline::groups of its first record
  uint32_t count{0};
};

/// Where every record of the shader binding table goes. `error` is empty
/// when the layout is usable.
struct RtSbtLayout
{
  RtSbtRegion raygen;
  RtSbtRegion miss;
  RtSbtRegion hit;
  RtSbtRegion callable;
  VkDeviceSize size{0};
  uint32_t handleSize{0};
  std::string error;

  bool valid() const noexcept { return error.empty() && size > 0; }
  /// Offset in the buffer of the record of group @p group, ~0 when there is
  /// none.
  SCORE_PLUGIN_GFX_TEST_EXPORT VkDeviceSize recordOffset(uint32_t group) const noexcept;
};

/// A record is a shader group handle and nothing else: no per-record data.
/// The raygen table has one record, whose size is its stride as
/// vkCmdTraceRaysKHR requires.
SCORE_PLUGIN_GFX_TEST_EXPORT
RtSbtLayout rtSbtLayout(const isf::raytrace_pipeline& rt, const RayTracingCaps& caps);

/**
 * @brief Which closest-hit stages the instances of a scene run, and how
 * unevenly.
 *
 * A shader that sorts its rays by the stage they are about to run (shader
 * execution reordering) pays for the sort whatever it finds: it is worth it
 * where the rays land on several stages, and a loss where nearly all land on
 * one. `stages` is the number of distinct closest-hit stages (of the first
 * ray type) that at least one instance runs; `share` the fraction of the
 * instances that run the most used of them (1 when there is no instance).
 * The node sends both to the shader: ISF_RT_HIT_STAGES, ISF_RT_HIT_STAGE_SHARE.
 */
struct RtHitStageUse
{
  uint32_t stages{0};
  float share{1.f};
};

/// @param instancesPerSbtOffset how many instances have each shader binding
///        table offset (rtInstancesPerSbtOffset).
SCORE_PLUGIN_GFX_TEST_EXPORT
RtHitStageUse rtHitStageUse(
    const isf::raytrace_pipeline& rt, std::span<const uint32_t> instancesPerSbtOffset) noexcept;

/// How many threads join the creation of a pipeline (the driver's
/// compilation of its stages): the machine's, at most 16;
/// SCORE_RT_PIPELINE_THREADS overrides it (1: no deferred operation).
SCORE_PLUGIN_GFX_TEST_EXPORT int rtPipelineCompileThreads() noexcept;

/// How many joins in a row may fail before rtJoinDeferredOperation gives the
/// operation up: with a pause of a millisecond after each, a quarter of a
/// second of a device that refuses every join.
inline constexpr uint32_t kRtDeferredJoinFailures = 250;

/// Joins the deferred operation @p operation with @p threads threads, this
/// one included, until it has a result, which is returned. Returns even when
/// a join fails (out of memory) or a helper thread cannot be started: this
/// thread then goes on joining, with pauses, since an operation that nobody
/// joins never completes. After kRtDeferredJoinFailures failed joins in a
/// row the operation is given up, and the error of the last join returned:
/// the operation is then not complete (vkGetDeferredOperationResultKHR still
/// answers VK_NOT_READY), and may not be destroyed.
SCORE_PLUGIN_GFX_TEST_EXPORT
VkResult rtJoinDeferredOperation(
    const RtDevice& d, VkDeferredOperationKHR operation, uint32_t threads);

struct RtPipeline
{
  VkPipeline pipeline{VK_NULL_HANDLE};
  VkPipelineLayout layout{VK_NULL_HANDLE};
  RtBuffer sbt;
  RtSbtLayout sbtLayout;
  VkStridedDeviceAddressRegionKHR raygen{};
  VkStridedDeviceAddressRegionKHR miss{};
  VkStridedDeviceAddressRegionKHR hit{};
  VkStridedDeviceAddressRegionKHR callable{};
  uint32_t recursionDepth{0};
  /// Slot of the last frame it traced in.
  int lastUsedSlot{RtRetireQueue::NoSlot};
  /// Threads that compiled the stages together when the pipeline was created
  /// (0: the driver did it all in the creating call).
  uint32_t compileThreads{0};

  explicit operator bool() const noexcept { return pipeline != VK_NULL_HANDLE; }

  /**
   * @param spirv one module per rt.stages entry, same order.
   * @param setLayout the layout of descriptor set 0, the only set the
   *        generated stages use (RtDescriptorSets::layout).
   * @param cache the pipeline cache the driver looks the stages up in and
   *        adds them to (RtPipelineCache); none: compiled every time.
   * Empty, with nothing left allocated and @p error set, on failure.
   */
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtPipeline create(
      const RtDevice& d, const isf::raytrace_pipeline& rt,
      std::span<const std::vector<uint32_t>> spirv, VkDescriptorSetLayout setLayout,
      std::string* error = nullptr, VkPipelineCache cache = VK_NULL_HANDLE);

  /// Binds the pipeline and @p set and traces @p width x @p height x
  /// @p depth rays, between rtBeginNative and rtEndNative. The resources of
  /// the set must have been put in the state the stages need first
  /// (rtUseTexture, rtUseBuffer) and the acceleration structures built.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  void trace(
      const RtDevice& d, const RtFrameCommands& cmd, VkDescriptorSet set, uint32_t width,
      uint32_t height, uint32_t depth = 1);

  /// Immediate; see RtBuffer::destroy.
  SCORE_PLUGIN_GFX_TEST_EXPORT bool destroy(const RtDevice& d);
};
}

#endif
