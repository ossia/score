#pragma once
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score_plugin_gfx_export.h>

#include <array>
#include <span>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * The descriptor set of a ray tracing pipeline: set 0, which is the only one
 * the stages libisf generates use.
 *
 * It is described by a flat list of RtBinding: a binding number, what kind of
 * resource it is, and the native handle. An array binding is several entries
 * with the same number and consecutive `arrayElement`. The acceleration
 * structure and the output images are entries like the others.
 *
 * A node that already has its resources as QRhiShaderResourceBinding values
 * (Gfx/Graph/RawPipelineBindings.hpp builds that list for the raw raster
 * node, and the ray tracing stages declare the same resources at the same
 * bindings) converts them with rtDescribeBindings + rtUseBindings.
 */
enum class RtBindingKind : uint8_t
{
  AccelerationStructure,
  StorageImage,
  UniformBuffer,
  StorageBuffer,
  CombinedImageSampler,
  //! A texture without a sampler (`texture2D`, `texture2DArray`...), and a
  //! sampler without a texture (`sampler`): what the generated stages declare
  //! for a run of auxiliary textures, as `<base>_tex[N]` and `<base>_smp`,
  //! combined in the shader where they are sampled.
  SampledImage,
  Sampler
};

struct RtBinding
{
  uint32_t binding{0};
  RtBindingKind kind{RtBindingKind::UniformBuffer};
  uint32_t arrayElement{0};

  VkAccelerationStructureKHR accelerationStructure{VK_NULL_HANDLE};
  VkImageView view{VK_NULL_HANDLE};
  VkImageLayout layout{VK_IMAGE_LAYOUT_GENERAL};
  VkSampler sampler{VK_NULL_HANDLE};
  VkBuffer buffer{VK_NULL_HANDLE};
  VkDeviceSize offset{0};
  VkDeviceSize range{VK_WHOLE_SIZE};

  /// Which object the handle is, among those the device may give the same
  /// handle value one after the other: a device reuses the value of a
  /// destroyed object, so an equal handle does not say the set still points
  /// at a live object. A number that differs for two objects with the same
  /// handle (rtTextureIdentity, rtBufferIdentity,
  /// RtPublishedTlas::identity...). 0: not known; RtDescriptorSets::write then writes the binding
  /// every time. `identity` is the image's, the buffer's or the acceleration
  /// structure's, `samplerIdentity` the sampler's.
  uint64_t identity{0};
  uint64_t samplerIdentity{0};

  static RtBinding
  tlas(uint32_t binding, VkAccelerationStructureKHR as, uint64_t identity = 0) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::AccelerationStructure;
    b.accelerationStructure = as;
    b.identity = identity;
    return b;
  }
  static RtBinding
  storageImage(uint32_t binding, VkImageView view, uint64_t identity = 0) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::StorageImage;
    b.view = view;
    b.layout = VK_IMAGE_LAYOUT_GENERAL;
    b.identity = identity;
    return b;
  }
  static RtBinding uniformBuffer(
      uint32_t binding, VkBuffer buffer, VkDeviceSize offset = 0,
      VkDeviceSize range = VK_WHOLE_SIZE) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::UniformBuffer;
    b.buffer = buffer;
    b.offset = offset;
    b.range = range;
    return b;
  }
  static RtBinding storageBuffer(
      uint32_t binding, VkBuffer buffer, VkDeviceSize offset = 0,
      VkDeviceSize range = VK_WHOLE_SIZE) noexcept
  {
    RtBinding b = uniformBuffer(binding, buffer, offset, range);
    b.kind = RtBindingKind::StorageBuffer;
    return b;
  }
  static RtBinding sampledTexture(
      uint32_t binding, VkImageView view, VkSampler sampler, uint32_t arrayElement = 0) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::CombinedImageSampler;
    b.arrayElement = arrayElement;
    b.view = view;
    b.sampler = sampler;
    b.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return b;
  }
  static RtBinding
  sampledImage(uint32_t binding, VkImageView view, uint32_t arrayElement = 0) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::SampledImage;
    b.arrayElement = arrayElement;
    b.view = view;
    b.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return b;
  }
  static RtBinding
  samplerOnly(uint32_t binding, VkSampler sampler, uint32_t arrayElement = 0) noexcept
  {
    RtBinding b;
    b.binding = binding;
    b.kind = RtBindingKind::Sampler;
    b.arrayElement = arrayElement;
    b.sampler = sampler;
    return b;
  }
};

SCORE_PLUGIN_GFX_TEST_EXPORT VkDescriptorType rtDescriptorType(RtBindingKind kind) noexcept;

/// Every stage of a ray tracing pipeline: the stages all declare the same
/// resources.
inline constexpr VkShaderStageFlags rtAllStages
    = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR
      | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR
      | VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;
/// And the compute stage of a shader that reads an acceleration structure
/// through ray queries (RtComputePipeline): what the layouts are made for.
inline constexpr VkShaderStageFlags rtLayoutStages = rtAllStages | VK_SHADER_STAGE_COMPUTE_BIT;

/// The layout @p bindings describe, sorted by binding number; the count of an
/// array binding is its largest arrayElement + 1. Empty with @p error set
/// for a binding given two kinds, an array element given twice, or an array
/// with a missing element.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<VkDescriptorSetLayoutBinding>
rtLayoutBindings(std::span<const RtBinding> bindings, std::string* error = nullptr);

/// Whether set @p next of a descriptor set must be written over @p last,
/// what the set points at now: the two differ, or @p next does not say which
/// object its handle is (RtBinding::identity).
SCORE_PLUGIN_GFX_TEST_EXPORT
bool rtBindingNeedsWrite(const RtBinding& last, const RtBinding& next) noexcept;

/// What a pool must hold for @p sets sets of that layout.
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<VkDescriptorPoolSize>
rtPoolSizes(std::span<const VkDescriptorSetLayoutBinding> layout, uint32_t sets);

/**
 * @brief Layout, pool and one set per frame slot.
 *
 * One set per frame slot because a set cannot be written while a submitted
 * command buffer uses it, and what it points at changes from frame to frame:
 * a Dynamic QRhi buffer is a different VkBuffer in each slot, a top level may
 * have been replaced. write() the set of the current slot every frame, after
 * the frame began (the previous frame of that slot has completed then).
 *
 * write() remembers what each slot's set points at and only writes the
 * bindings that changed since the slot was last written; in a frame where
 * nothing did, it calls nothing on the device and allocates nothing.
 */
struct RtDescriptorSets
{
  static constexpr int MaxSlots = 4;
  VkDescriptorSetLayout layout{VK_NULL_HANDLE};
  VkDescriptorPool pool{VK_NULL_HANDLE};
  std::array<VkDescriptorSet, MaxSlots> sets{};
  int slots{0};
  std::vector<VkDescriptorSetLayoutBinding> layoutBindings;
  /// Slot of the last frame a set was written for.
  int lastUsedSlot{RtRetireQueue::NoSlot};

  /// What write() last pointed the set of each slot at, in the order it was
  /// given.
  std::array<std::vector<RtBinding>, MaxSlots> written;
  /// The binding list write() last compared with the layout, as (binding,
  /// kind, array element): a list with the same ones is not compared again.
  struct Shape
  {
    uint32_t binding{0};
    uint32_t arrayElement{0};
    RtBindingKind kind{RtBindingKind::UniformBuffer};
    bool operator==(const Shape&) const noexcept = default;
  };
  std::vector<Shape> checkedShape;
  /// How many descriptors write() has written, and how many it left as they
  /// were. For tests and diagnostics.
  uint64_t descriptorsWritten{0};
  uint64_t descriptorsKept{0};
  /// The structs of one vkUpdateDescriptorSets call, kept from frame to frame.
  struct WriteScratch
  {
    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorImageInfo> images;
    std::vector<VkDescriptorBufferInfo> buffers;
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> structures;
    std::vector<VkAccelerationStructureKHR> handles;
  };
  WriteScratch scratch;

  explicit operator bool() const noexcept { return layout != VK_NULL_HANDLE; }

  /// @p bindings give the layout; their handles are not looked at.
  /// @param frameSlots QRhi::resourceLimit(QRhi::FramesInFlight).
  SCORE_PLUGIN_GFX_TEST_EXPORT
  static RtDescriptorSets create(
      const RtDevice& d, std::span<const RtBinding> bindings, int frameSlots,
      std::string* error = nullptr);

  /// Whether @p bindings have the layout the sets were created with: when
  /// not, new sets (and a new pipeline layout) are needed.
  SCORE_PLUGIN_GFX_TEST_EXPORT bool compatible(std::span<const RtBinding> bindings) const;

  /// Points the set of frame slot @p slot at @p bindings: writes those that
  /// differ from what the set points at already, and those without an
  /// RtBinding::identity. False, with the set untouched, when a handle is
  /// missing or the layout differs.
  SCORE_PLUGIN_GFX_TEST_EXPORT
  bool write(
      const RtDevice& d, int slot, std::span<const RtBinding> bindings,
      std::string* error = nullptr);

  VkDescriptorSet set(int slot) const noexcept
  {
    return slot >= 0 && slot < slots ? sets[slot] : VK_NULL_HANDLE;
  }

  /// Immediate; see RtBuffer::destroy.
  SCORE_PLUGIN_GFX_TEST_EXPORT bool destroy(const RtDevice& d);
};

/// A QRhiShaderResourceBinding in neutral form: which QRhi resource is at
/// which binding, before any native handle is looked up.
struct RtQRhiBinding
{
  uint32_t binding{0};
  RtBindingKind kind{RtBindingKind::UniformBuffer};
  uint32_t arrayElement{0};

  QRhiBuffer* buffer{nullptr};
  uint32_t offset{0};
  uint32_t size{0}; //!< 0: the whole buffer
  QRhiTexture* texture{nullptr};
  QRhiSampler* sampler{nullptr};
  int level{0};      //!< mip level of a storage image
  bool written{false}; //!< the stages may write it (storage image / buffer)
};

/**
 * @brief What @p bindings bind, entry by entry: a sampler array becomes one
 * entry per element.
 *
 * QRhi's kinds map as: UniformBuffer; SampledTexture -> CombinedImageSampler;
 * Texture -> SampledImage (one entry per element); Sampler -> Sampler;
 * ImageLoad / ImageStore / ImageLoadStore -> StorageImage; BufferLoad /
 * BufferStore / BufferLoadStore -> StorageBuffer. The stage flags are not
 * kept: every ray tracing stage sees every binding. No device is needed.
 *
 * Empty with @p error set for what has no equivalent here: a uniform buffer
 * with a dynamic offset, a null resource.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
std::vector<RtQRhiBinding> rtDescribeBindings(
    std::span<const QRhiShaderResourceBinding> bindings, std::string* error = nullptr);
/// The same into @p out, whose storage is reused: what a caller that
/// describes its bindings every frame keeps as a member. False, with @p out
/// empty and @p error set, where the other returns nothing.
SCORE_PLUGIN_GFX_TEST_EXPORT
bool rtDescribeBindings(
    std::span<const QRhiShaderResourceBinding> bindings, std::vector<RtQRhiBinding>& out,
    std::string* error = nullptr);

/**
 * @brief The native bindings of this frame for @p bindings, appended to
 * @p out, with the barriers their use by the ray tracing stages needs.
 *
 * Between rtBeginNative and rtEndNative, before the trace. Puts every texture
 * and buffer in the state the stages use it in and tells QRhi (rtUseTexture,
 * rtUseBuffer, rtUseSampler), and resolves the VkBuffer of the frame slot.
 * Each binding gets the identity of its QRhi resources (RtBinding::identity),
 * so that RtDescriptorSets::write leaves alone those that did not change.
 * A texture that is bound as a storage image and sampled as well is in the
 * storage image's layout (GENERAL) for all of its bindings.
 * False with @p error set when a resource has no native object yet, or for a
 * storage image of a mip level other than 0.
 */
SCORE_PLUGIN_GFX_TEST_EXPORT
bool rtUseBindings(
    const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtQRhiBinding> bindings,
    std::vector<RtBinding>& out, std::string* error = nullptr,
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
}

#endif
