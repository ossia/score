#include <Gfx/Graph/rt/RtAsPool.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <QtGlobal>

namespace score::gfx
{
RtAsPool::RtAsPool(const RtDevice& device, VkDeviceSize firstBlock, VkDeviceSize maxBlock)
    : m_device{device}
    , m_layout{firstBlock, maxBlock, kGranularity}
{
}

// A block is destroyed when its last range comes back (free()): one that is
// still here has a range out, of a structure that went away without being
// destroyed (a retire queue that was never drained, a cache dropped with the
// device gone). Its buffer holds that structure, and the device may not be
// there to ask: it is left alone, like an abandoned one, and said.
RtAsPool::~RtAsPool()
{
  std::size_t left = 0;
  for(const auto& b : m_buffers)
    left += b.buffer != VK_NULL_HANDLE;
  if(left > 0)
    qWarning(
        "score: an acceleration structure pool was destroyed with %zu buffer(s) that "
        "still hold structures nobody destroyed.",
        left);
}

void RtAsPool::forget() noexcept
{
  m_device = {};
  for(auto& b : m_buffers)
    b = {};
}

void RtAsPool::abandon(Range& range) noexcept
{
  if(range.piece && range.piece.block < m_buffers.size())
    m_buffers[range.piece.block] = {};
  range = {};
}

RtAsPool::Range RtAsPool::allocate(VkDeviceSize size)
{
  Range r;
  if(!m_device)
    return r;
  bool opened = false;
  r.piece = m_layout.allocate(size, &opened);
  if(!r.piece)
    return {};
  if(m_buffers.size() <= r.piece.block)
    m_buffers.resize(r.piece.block + 1);
  RtBuffer& block = m_buffers[r.piece.block];
  if(opened)
  {
    // The ranges start at multiples of 256 bytes of the buffer: so must the
    // usable part of the buffer itself.
    block = RtBuffer::create(
        m_device, m_layout.blockSize(r.piece.block),
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(!block)
    {
      m_layout.free(r.piece);
      return {};
    }
  }
  r.buffer = block.buffer;
  r.offset = block.offset + r.piece.offset;
  r.size = r.piece.size;
  return r;
}

void RtAsPool::free(Range& range)
{
  if(!range.piece)
    return;
  const uint32_t block = range.piece.block;
  if(m_layout.free(range.piece) && block < m_buffers.size())
  {
    // Its last structure is gone, and with it the last frame that could
    // refer to the buffer.
    if(m_device && !m_buffers[block].destroy(m_device))
      qWarning("score: a buffer of an acceleration structure pool could not be destroyed.");
    m_buffers[block] = {};
    m_closed++;
  }
  range = {};
}

RtAsPool::Stats RtAsPool::stats() const noexcept
{
  Stats s;
  s.blocks = m_layout.openBlocks();
  s.reserved = m_layout.reserved();
  s.used = m_layout.used();
  s.ranges = m_layout.pieces();
  s.blocksOpened = m_layout.opened();
  s.blocksClosed = m_closed;
  return s;
}
}

#endif
