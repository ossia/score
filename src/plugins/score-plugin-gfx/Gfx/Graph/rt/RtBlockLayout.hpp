#pragma once
#include <score_plugin_gfx_export.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace score::gfx
{
/**
 * @brief Where the pieces of a pool made of large blocks go.
 *
 * The arithmetic of RtAsPool, without a device: blocks are numbered, each has
 * a size, and a piece is a range of one block. A piece goes into the first
 * block that has room for it; when none has, a new block is opened, twice the
 * size of the last one opened up to @p maxBlockSize (so that a small scene
 * does not reserve a large block), or of the piece's own size when it is
 * larger than that. A block whose last piece is freed is closed, and its
 * number is given to the next block opened.
 *
 * Offsets and sizes are multiples of @p granularity.
 */
class SCORE_PLUGIN_GFX_TEST_EXPORT RtBlockLayout
{
public:
  struct Piece
  {
    uint32_t block{0xFFFFFFFFu};
    uint64_t offset{};  //!< in the block, bytes
    uint64_t size{};    //!< bytes, rounded up to the granularity
    uint32_t node{0xFFFFFFFFu}; //!< the allocator's own handle

    explicit operator bool() const noexcept { return block != 0xFFFFFFFFu; }
  };

  RtBlockLayout(uint64_t firstBlockSize, uint64_t maxBlockSize, uint64_t granularity);
  ~RtBlockLayout();
  RtBlockLayout(const RtBlockLayout&) = delete;
  RtBlockLayout& operator=(const RtBlockLayout&) = delete;

  /// Empty when @p size is 0 or does not fit in 2^32 - 1 units of the
  /// granularity. @p opened is set when the piece is the first of a block
  /// that did not exist: the caller makes that block.
  Piece allocate(uint64_t size, bool* opened = nullptr);
  /// True when the piece's block is now closed: the caller lets go of it.
  bool free(const Piece& piece);

  /// 0 for a block that is not open.
  uint64_t blockSize(uint32_t block) const noexcept;
  uint32_t openBlocks() const noexcept { return m_open; }
  uint64_t reserved() const noexcept { return m_reserved; } //!< bytes of the open blocks
  uint64_t used() const noexcept { return m_used; }         //!< bytes of the pieces
  uint32_t pieces() const noexcept { return m_pieces; }
  /// How many blocks were ever opened.
  uint64_t opened() const noexcept { return m_everOpened; }

private:
  struct Block;
  std::vector<std::unique_ptr<Block>> m_blocks;
  uint64_t m_first, m_max, m_granularity;
  uint64_t m_next;
  uint32_t m_open{};
  uint64_t m_reserved{}, m_used{};
  uint32_t m_pieces{};
  uint64_t m_everOpened{};
};
}
