#pragma once
#include <Gfx/Graph/RenderState.hpp>

#include <score_plugin_gfx_export.h>

#include <private/qrhi_p.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace score::gfx
{

/**
 * @brief Writes the top-level instances of instance groups on the GPU.
 *
 * An instance group is one mesh drawn N times; the transforms of its
 * instances exist in a GPU buffer only (the preprocessor's per-instance
 * array). One compute dispatch reads them and writes one 64-byte
 * VkAccelerationStructureInstanceKHR per instance into a storage buffer,
 * which the caller copies behind the instances it wrote on the CPU
 * (RtTlas::update, `tail`).
 *
 * The transform of instance k of a group is what the rasterizer draws it
 * with: `model * (linear_k * p + translation_k)`, `linear_k` being the
 * identity for a group without matrices.
 *
 * The records of every top-level variant are written by the same dispatch,
 * one after the other: variant v's start at record `v * total`. The variants
 * differ by the shader binding table offset of each group.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtInstanceFill
{
public:
  /// A group, for one variant: one row of the table the shader reads. std430.
  struct Group
  {
    float model[16]{};      // column-major, as PerDrawGPU::model
    uint32_t first{};       // index of its first record in the variant's run
    uint32_t count{};
    uint32_t slot_base{};   // its first slot in the per-instance array
    uint32_t flags{};       // HasMatrix
    uint32_t custom_mask{}; // instanceCustomIndex:24 | mask:8
    uint32_t sbt_flags{};   // shader binding table offset:24 | flags:8
    uint32_t blas_lo{};     // the bottom level's device address
    uint32_t blas_hi{};
    // By bytes: the row is uploaded again when it differs from what was
    // uploaded, and a NaN in a transform differs from itself as a float, which
    // would upload it, and run the fill pass, in every frame. The struct has
    // no padding.
    bool operator==(const Group& other) const noexcept
    {
      return std::memcmp(this, &other, sizeof(Group)) == 0;
    }
  };
  static constexpr uint32_t HasMatrix = 1u;
  static constexpr uint32_t RecordBytes = 64;

  /// Where a slot of the per-instance array has its translation and the
  /// three columns of its linear part, in bytes (multiples of 4).
  struct SlotLayout
  {
    uint32_t stride{32};
    uint32_t matrix{0};
    uint32_t translation{0};
    bool operator==(const SlotLayout&) const noexcept = default;
  };

  static Group group(
      const float model[16], uint32_t first, uint32_t count, uint32_t slotBase,
      bool hasMatrix, uint32_t customIndex, uint8_t mask, uint32_t sbtOffset,
      uint32_t instanceFlags, uint64_t blas) noexcept;

  /// What the shader writes for an instance of @p g whose slot of the
  /// per-instance array is at @p slot: the sixteen words of its record.
  static std::array<uint32_t, 16>
  record(const Group& g, const float* slot, const SlotLayout& layout) noexcept;

  bool init(RenderState& state);
  void release();
  bool ready() const noexcept { return m_pipeline != nullptr; }

  /**
   * Queues in @p res what the dispatch reads: @p groups, `variants` runs of
   * `groups.size() / variants` rows, each run sorted by `first` and covering
   * @p total records. False when there is nothing to write or a buffer
   * cannot be made.
   */
  bool prepare(
      QRhi& rhi, QRhiResourceUpdateBatch& res, QRhiBuffer* attribs,
      const SlotLayout& layout, std::span<const Group> groups, uint32_t variants,
      uint32_t total);
  /// Inside a compute pass begun with the batch given to prepare().
  void dispatch(QRhiCommandBuffer& cb);

  /// The records: `variants * total` of them after dispatch().
  QRhiBuffer* records() const noexcept { return m_records; }

  static constexpr int LocalSize = 64;

private:
  QRhiComputePipeline* m_pipeline{};
  QShader m_shader;
  int m_maxWorkgroupsPerDim{65535};

  QRhiShaderResourceBindings* m_srb{};
  QRhiBuffer* m_params{};
  QRhiBuffer* m_groups{};
  QRhiBuffer* m_records{};
  quint64 m_attribsId{};
  bool m_srbDirty{true};
  std::vector<Group> m_uploaded;
  int m_dispatchX{}, m_dispatchY{};
};

/**
 * @brief When the previous frame's copy of the per-instance array is written.
 *
 * Shaders compare an instance's attributes with those of the frame before
 * (where was this point one frame ago). The copy is brought up to date by a
 * buffer copy, in the frames step() says:
 * - Before: ahead of the frame's writes into the array, so that the copy has
 *   what the array held in the previous frame;
 * - After: behind them, so that the copy equals the array. There is no
 *   previous frame to compare with: the array is new, or its slots are not
 *   those of the same instances any more;
 * - None: the array did not change since the copy was made level with it.
 * The frame after the last one that wrote the array asks for Before once
 * more: nothing moved in it, and the copy must say so.
 */
struct RtInstanceHistory
{
  enum Copy { None, Before, After };

  /// `layout`: identifies the array, its copy and which instance has which
  /// slot; 0 when there is nothing to keep. `written`: this frame writes
  /// instance attributes into the array.
  Copy step(uint64_t layout, bool written) noexcept
  {
    if(layout == 0)
    {
      m_layout = 0;
      m_level = false;
      return None;
    }
    if(layout != m_layout)
    {
      m_layout = layout;
      m_level = true;
      return After;
    }
    if(written)
    {
      m_level = false;
      return Before;
    }
    if(!m_level)
    {
      m_level = true;
      return Before;
    }
    return None;
  }

  void reset() noexcept { *this = {}; }

private:
  uint64_t m_layout{};
  bool m_level{};
};

}
