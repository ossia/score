#include "Blosc.hpp"

#if !defined(THREEDIM_VDB_NO_ZLIB)
#include <zlib.h>
#endif

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

namespace Threedim::vdb
{
namespace
{
uint32_t load_u32(const uint8_t* p) noexcept
{
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16)
         | (uint32_t(p[3]) << 24);
}
}

std::ptrdiff_t lz4_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept
{
  const uint8_t* ip = src;
  const uint8_t* const iend = src + src_size;
  uint8_t* op = dst;
  uint8_t* const oend = dst + capacity;

  while(ip < iend)
  {
    const unsigned token = *ip++;

    std::size_t literals = token >> 4;
    if(literals == 15)
    {
      uint8_t b;
      do
      {
        if(ip >= iend)
          return -1;
        b = *ip++;
        literals += b;
      } while(b == 255);
    }
    if(literals > std::size_t(iend - ip) || literals > std::size_t(oend - op))
      return -1;
    std::memcpy(op, ip, literals);
    ip += literals;
    op += literals;

    // The last sequence of a block is literals only.
    if(ip >= iend)
      break;

    if(iend - ip < 2)
      return -1;
    const std::size_t offset = std::size_t(ip[0]) | (std::size_t(ip[1]) << 8);
    ip += 2;
    if(offset == 0 || offset > std::size_t(op - dst))
      return -1;

    std::size_t length = token & 15;
    if(length == 15)
    {
      uint8_t b;
      do
      {
        if(ip >= iend)
          return -1;
        b = *ip++;
        length += b;
      } while(b == 255);
    }
    length += 4;
    if(length > std::size_t(oend - op))
      return -1;

    const uint8_t* match = op - offset;
    if(offset >= length)
    {
      std::memcpy(op, match, length);
      op += length;
    }
    else
    {
      // Overlapping: the match repeats what it writes.
      for(std::size_t i = 0; i < length; i++)
        *op++ = *match++;
    }
  }
  return op - dst;
}

std::ptrdiff_t zlib_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept
{
#if defined(THREEDIM_VDB_NO_ZLIB)
  return -1;
#else
  uLongf n = capacity;
  if(::uncompress(dst, &n, src, src_size) != Z_OK)
    return -1;
  return std::ptrdiff_t(n);
#endif
}

std::ptrdiff_t
blosc_uncompressed_size(const uint8_t* src, std::size_t src_size) noexcept
{
  if(src_size < 16)
    return -1;
  return std::ptrdiff_t(load_u32(src + 4));
}

std::ptrdiff_t blosc_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept
{
  // Header: version, compressor version, flags, type size, then the
  // uncompressed size, the block size and the compressed size.
  if(src_size < 16)
    return -1;
  const unsigned flags = src[2];
  const std::size_t typesize = src[3];
  const std::size_t nbytes = load_u32(src + 4);
  const std::size_t blocksize = load_u32(src + 8);
  const std::size_t cbytes = load_u32(src + 12);

  const bool shuffled = flags & 0x1;
  const bool memcpyed = flags & 0x2;
  const bool bitshuffled = flags & 0x4;
  const bool dont_split = flags & 0x10;
  const unsigned compressor = (flags & 0xe0) >> 5;
  enum { blosclz = 0, lz4 = 1, snappy = 2, zlib = 3, zstd = 4 };

  if(nbytes > capacity || cbytes > src_size || typesize == 0)
    return -1;
  if(nbytes == 0)
    return 0;

  if(memcpyed)
  {
    if(nbytes > src_size - 16)
      return -1;
    std::memcpy(dst, src + 16, nbytes);
    return std::ptrdiff_t(nbytes);
  }

  if(bitshuffled || blocksize == 0 || (compressor != lz4 && compressor != zlib))
    return -1;

  const std::size_t nblocks = (nbytes + blocksize - 1) / blocksize;
  const std::size_t leftover = nbytes % blocksize;
  if(nblocks > (src_size - 16) / 4)
    return -1;

  std::unique_ptr<uint8_t[]> tmp;
  const bool unshuffle = shuffled && typesize > 1;
  // No block holds more than the whole: the block size is a number of the
  // file, and it is not what sizes this. Running out of memory is a failed
  // decode, as nothing may be thrown from here.
  if(unshuffle)
  {
    tmp.reset(new(std::nothrow) uint8_t[std::min(blocksize, nbytes)]);
    if(!tmp)
      return -1;
  }

  for(std::size_t b = 0; b < nblocks; b++)
  {
    const bool leftover_block = (b == nblocks - 1) && leftover > 0;
    const std::size_t bsize = leftover_block ? leftover : blocksize;
    uint8_t* const out = dst + b * blocksize;
    uint8_t* const block = unshuffle ? tmp.get() : out;

    // A block is stored as one stream per byte of the type, unless it is the
    // short last one or too small for that to pay.
    std::size_t nsplits = 1;
    if(!dont_split && !leftover_block && typesize <= 16
       && blocksize / typesize >= 128)
      nsplits = typesize;
    const std::size_t neblock = bsize / nsplits;

    std::size_t pos = load_u32(src + 16 + b * 4);
    std::size_t written = 0;
    for(std::size_t s = 0; s < nsplits; s++)
    {
      if(pos > src_size || src_size - pos < 4)
        return -1;
      const std::size_t stream = load_u32(src + pos);
      pos += 4;
      if(stream > src_size - pos)
        return -1;

      if(stream == neblock)
      {
        std::memcpy(block + written, src + pos, neblock);
      }
      else
      {
        const std::ptrdiff_t n
            = compressor == lz4
                  ? lz4_decompress(src + pos, stream, block + written, neblock)
                  : zlib_decompress(src + pos, stream, block + written, neblock);
        if(n != std::ptrdiff_t(neblock))
          return -1;
      }
      pos += stream;
      written += neblock;
    }
    if(written != bsize)
      return -1;

    if(unshuffle)
    {
      // Byte k of element i sits at k * count + i; what does not make a whole
      // element is stored as is at the end.
      const std::size_t count = bsize / typesize;
      for(std::size_t k = 0; k < typesize; k++)
      {
        const uint8_t* in = block + k * count;
        for(std::size_t i = 0; i < count; i++)
          out[i * typesize + k] = in[i];
      }
      const std::size_t done = count * typesize;
      std::memcpy(out + done, block + done, bsize - done);
    }
  }
  return std::ptrdiff_t(nbytes);
}
}
