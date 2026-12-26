#pragma once
#include <Gfx/Graph/rt/RtBlockLayout.hpp>
#include <Gfx/Graph/rt/RtBuffer.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score_plugin_gfx_export.h>

#include <vector>

namespace score::gfx
{
/**
 * @brief Storage for many acceleration structures in a few buffers.
 *
 * A device takes a limited number of memory allocations
 * (maxMemoryAllocationCount, 4096 on many), and a scene has thousands of
 * bottom levels: each in a buffer of its own, as RtAccelerationStructure::
 * create makes them without a pool, is that many allocations. Here they are
 * ranges of large buffers (RtBlockLayout: 4 MiB, doubling up to 64 MiB),
 * at multiples of 256 bytes, which is what the offset of an acceleration
 * structure in its buffer must be.
 *
 * A structure made from a pool keeps the pool alive (shared_ptr) and gives
 * its range back when it is destroyed, which the retire queue does once no
 * frame refers to it; a block whose last range comes back is destroyed then.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtAsPool
{
public:
  static constexpr VkDeviceSize kFirstBlock = VkDeviceSize(4) << 20;
  static constexpr VkDeviceSize kMaxBlock = VkDeviceSize(64) << 20;
  static constexpr VkDeviceSize kGranularity = 256;

  explicit RtAsPool(
      const RtDevice& device, VkDeviceSize firstBlock = kFirstBlock,
      VkDeviceSize maxBlock = kMaxBlock);
  /// Destroys nothing: the blocks whose ranges all came back are destroyed
  /// already, and one with a range out holds a structure that was not
  /// destroyed, like an abandoned one. Those are counted in a warning.
  ~RtAsPool();
  RtAsPool(const RtAsPool&) = delete;
  RtAsPool& operator=(const RtAsPool&) = delete;

  struct Range
  {
    RtBlockLayout::Piece piece;
    VkBuffer buffer{VK_NULL_HANDLE};
    VkDeviceSize offset{0}; //!< in `buffer`, a multiple of 256
    VkDeviceSize size{0};

    explicit operator bool() const noexcept { return buffer != VK_NULL_HANDLE; }
  };

  /// Empty when the device has no memory for a new block.
  Range allocate(VkDeviceSize size);
  void free(Range& range);

  /// The device is gone: what is left is not destroyed.
  void forget() noexcept;

  /// The structure in @p range is given up without being destroyed: the
  /// buffer it is in is never destroyed either (it holds a live structure),
  /// and the range is not given back. The other blocks are not affected:
  /// structures that are destroyed later still return their ranges, and
  /// their blocks are destroyed with them.
  void abandon(Range& range) noexcept;

  struct Stats
  {
    uint32_t blocks{};        //!< buffers alive: device memory allocations
    uint64_t reserved{};      //!< their bytes
    uint64_t used{};          //!< bytes of the ranges given out
    uint32_t ranges{};
    uint64_t blocksOpened{};  //!< ever
    uint64_t blocksClosed{};  //!< ever
  };
  Stats stats() const noexcept;

private:
  RtDevice m_device;
  RtBlockLayout m_layout;
  std::vector<RtBuffer> m_buffers; // by block number
  uint64_t m_closed{};
};
}

#endif
