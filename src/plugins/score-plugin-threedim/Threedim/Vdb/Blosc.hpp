#pragma once
#include <cstddef>
#include <cstdint>

namespace Threedim::vdb
{
// Decoders for the compressed blocks of OpenVDB and NanoVDB files, so that
// reading them does not need the Blosc library.

// One LZ4 block. Returns the number of bytes written, or -1 when the input is
// malformed or does not fit in `capacity`.
std::ptrdiff_t lz4_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept;

// One Blosc 1 frame, as written by blosc_compress_ctx with the "lz4" or "zlib"
// compressor and byte shuffling, which is what OpenVDB and NanoVDB write.
// Returns the number of bytes written, or -1 when the frame is malformed, does
// not fit in `capacity` or uses another compressor.
std::ptrdiff_t blosc_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept;

// The uncompressed size a Blosc 1 frame announces, or -1.
std::ptrdiff_t blosc_uncompressed_size(
    const uint8_t* src, std::size_t src_size) noexcept;

// Whether this build has zlib (THREEDIM_VDB_NO_ZLIB is set by the build when
// it was not found): without it zlib_decompress refuses every stream, and
// the readers say that this is why.
#if defined(THREEDIM_VDB_NO_ZLIB)
inline constexpr bool has_zlib = false;
#else
inline constexpr bool has_zlib = true;
#endif

// A zlib stream. Returns the number of bytes written, or -1.
std::ptrdiff_t zlib_decompress(
    const uint8_t* src, std::size_t src_size, uint8_t* dst,
    std::size_t capacity) noexcept;
}
