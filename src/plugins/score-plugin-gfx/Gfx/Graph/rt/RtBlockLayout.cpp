#include <Gfx/Graph/rt/RtBlockLayout.hpp>

#ifndef OFFSETALLOCATOR_HPP_2026_04_24
#define OFFSETALLOCATOR_HPP_2026_04_24
#include <offsetAllocator.hpp>
#endif

#include <algorithm>

namespace score::gfx
{
namespace
{
constexpr uint32_t kWholeBlock = 0xFFFFFFFEu;
}

struct RtBlockLayout::Block
{
  OffsetAllocator::Allocator allocator;
  uint64_t size{};
  uint32_t pieces{};
  // One piece, the whole block: a piece larger than the blocks of the
  // series. The allocator is not asked (its bins round sizes).
  bool whole{};

  Block(uint32_t units, uint64_t bytes)
      : allocator{units, std::min<uint32_t>(units, 128u * 1024u)}
      , size{bytes}
  {
  }
};

RtBlockLayout::RtBlockLayout(
    uint64_t firstBlockSize, uint64_t maxBlockSize, uint64_t granularity)
    : m_granularity{std::max<uint64_t>(1, granularity)}
{
  const auto round = [&](uint64_t v) {
    return std::max<uint64_t>(1, (v + m_granularity - 1) / m_granularity) * m_granularity;
  };
  m_max = round(maxBlockSize);
  m_first = std::min(round(firstBlockSize), m_max);
  m_next = m_first;
}

RtBlockLayout::~RtBlockLayout() = default;

uint64_t RtBlockLayout::blockSize(uint32_t block) const noexcept
{
  return block < m_blocks.size() && m_blocks[block] ? m_blocks[block]->size : 0;
}

RtBlockLayout::Piece RtBlockLayout::allocate(uint64_t size, bool* opened)
{
  if(opened)
    *opened = false;
  Piece piece;
  if(size == 0)
    return piece;
  const uint64_t units64 = (size + m_granularity - 1) / m_granularity;
  if(units64 >= 0xFFFFFFFFull)
    return piece;
  const uint32_t units = uint32_t(units64);

  const auto take = [&](uint32_t index) {
    Block& b = *m_blocks[index];
    if(b.whole)
    {
      if(b.pieces > 0)
        return false;
      piece.block = index;
      piece.offset = 0;
      piece.size = uint64_t(units) * m_granularity;
      piece.node = kWholeBlock;
      b.pieces++;
      m_pieces++;
      m_used += piece.size;
      return true;
    }
    const OffsetAllocator::Allocation a = b.allocator.allocate(units);
    if(a.offset == OffsetAllocator::Allocation::NO_SPACE)
      return false;
    piece.block = index;
    piece.offset = uint64_t(a.offset) * m_granularity;
    piece.size = uint64_t(units) * m_granularity;
    piece.node = a.metadata;
    b.pieces++;
    m_pieces++;
    m_used += piece.size;
    return true;
  };

  for(uint32_t i = 0; i < m_blocks.size(); i++)
    if(m_blocks[i] && !m_blocks[i]->whole
       && m_blocks[i]->size >= uint64_t(units) * m_granularity && take(i))
      return piece;

  // A new block: the next size of the series that holds the piece, or the
  // piece's own when it is larger than any of the series. Never a block of the
  // series cut to the piece: the allocator rounds what is asked up to one of
  // its bins and what is free down to one, so that a block of exactly the size
  // of the piece does not hold it.
  const uint64_t asked = uint64_t(units) * m_granularity;
  const bool whole = asked > m_max;
  while(!whole && m_next < asked)
    m_next = std::min(m_next * 2, m_max);
  const uint64_t bytes = whole ? asked : m_next;
  if(!whole)
    m_next = std::min(m_next * 2, m_max);
  if(bytes / m_granularity >= 0xFFFFFFFFull)
    return piece;
  uint32_t index = 0;
  while(index < m_blocks.size() && m_blocks[index])
    index++;
  if(index == m_blocks.size())
    m_blocks.emplace_back();
  m_blocks[index] = std::make_unique<Block>(
      whole ? 1u : uint32_t(bytes / m_granularity), bytes);
  m_blocks[index]->whole = whole;
  m_open++;
  m_everOpened++;
  m_reserved += bytes;
  if(!take(index))
  {
    m_reserved -= bytes;
    m_open--;
    m_everOpened--;
    m_blocks[index].reset();
    return {};
  }
  if(opened)
    *opened = true;
  return piece;
}

bool RtBlockLayout::free(const Piece& piece)
{
  if(!piece || piece.block >= m_blocks.size() || !m_blocks[piece.block])
    return false;
  Block& b = *m_blocks[piece.block];
  if(b.pieces == 0 || b.whole != (piece.node == kWholeBlock))
    return false;
  if(!b.whole)
  {
    OffsetAllocator::Allocation a;
    a.offset = uint32_t(piece.offset / m_granularity);
    a.metadata = piece.node;
    b.allocator.free(a);
  }
  b.pieces--;
  m_pieces--;
  m_used -= piece.size;
  if(b.pieces > 0)
    return false;
  m_reserved -= b.size;
  m_open--;
  m_blocks[piece.block].reset();
  // With nothing left, the series starts over.
  if(m_open == 0)
    m_next = m_first;
  return true;
}
}
