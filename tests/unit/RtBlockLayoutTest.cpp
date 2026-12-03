// Where the acceleration structures of a pool go (Gfx/Graph/rt/RtBlockLayout.hpp):
// the arithmetic of RtAsPool, without a device.
#include <Gfx/Graph/rt/RtBlockLayout.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <vector>

using score::gfx::RtBlockLayout;

namespace
{
constexpr uint64_t MiB = 1ull << 20;
}

TEST_CASE("RT block layout: pieces are multiples of the granularity, in the first block", "[rt][pool]")
{
  RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
  CHECK(layout.openBlocks() == 0);
  CHECK(layout.reserved() == 0);

  bool opened = false;
  const auto a = layout.allocate(1000, &opened);
  REQUIRE(bool(a));
  CHECK(opened);
  CHECK(a.block == 0);
  CHECK(a.offset % 256 == 0);
  CHECK(a.size == 1024);
  CHECK(layout.openBlocks() == 1);
  CHECK(layout.blockSize(0) == 4 * MiB);
  CHECK(layout.reserved() == 4 * MiB);
  CHECK(layout.used() == 1024);

  const auto b = layout.allocate(256, &opened);
  REQUIRE(bool(b));
  CHECK_FALSE(opened);
  CHECK(b.block == 0);
  CHECK(b.offset % 256 == 0);
  CHECK(b.size == 256);
  // The two do not overlap.
  CHECK((b.offset >= a.offset + a.size || a.offset >= b.offset + b.size));
  CHECK(layout.pieces() == 2);
  CHECK(layout.used() == 1280);

  CHECK_FALSE(bool(layout.allocate(0)));
}

TEST_CASE("RT block layout: thousands of small pieces take a handful of blocks", "[rt][pool]")
{
  RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
  std::vector<RtBlockLayout::Piece> pieces;
  // 2,000 structures of 6 KiB: 12 MiB. One device allocation each without a
  // pool; here the blocks of 4 and 8 MiB.
  for(int i = 0; i < 2000; i++)
  {
    pieces.push_back(layout.allocate(6000));
    REQUIRE(bool(pieces.back()));
  }
  CHECK(layout.pieces() == 2000);
  // 11.7 MiB of pieces: the blocks of 4 and 8 MiB, and a third one if the
  // allocator leaves the end of a block unused.
  CHECK(layout.openBlocks() >= 2);
  CHECK(layout.openBlocks() <= 3);
  CHECK(layout.blockSize(0) == 4 * MiB);
  CHECK(layout.blockSize(1) == 8 * MiB);
  CHECK(layout.reserved() <= 28 * MiB);
  CHECK(layout.used() == 2000ull * 6144);

  // No two overlap, and each is inside its block.
  std::sort(pieces.begin(), pieces.end(), [](const auto& a, const auto& b) {
    return a.block != b.block ? a.block < b.block : a.offset < b.offset;
  });
  for(std::size_t i = 0; i < pieces.size(); i++)
  {
    CHECK(pieces[i].offset + pieces[i].size <= layout.blockSize(pieces[i].block));
    if(i > 0 && pieces[i].block == pieces[i - 1].block)
      CHECK(pieces[i].offset >= pieces[i - 1].offset + pieces[i - 1].size);
  }
}

TEST_CASE("RT block layout: blocks double up to the largest, and a larger piece has its own", "[rt][pool]")
{
  RtBlockLayout layout{4 * MiB, 16 * MiB, 256};
  std::vector<RtBlockLayout::Piece> pieces;
  // Each piece fills the block it opens.
  for(const uint64_t size : {4 * MiB, 8 * MiB, 16 * MiB, 16 * MiB})
  {
    bool opened = false;
    pieces.push_back(layout.allocate(size, &opened));
    REQUIRE(bool(pieces.back()));
    CHECK(opened);
    CHECK(layout.blockSize(pieces.back().block) == size);
  }
  CHECK(layout.openBlocks() == 4);
  CHECK(layout.reserved() == 44 * MiB);

  // Larger than any block of the series: a block of its own size.
  bool opened = false;
  const auto big = layout.allocate(40 * MiB + 100, &opened);
  REQUIRE(bool(big));
  CHECK(opened);
  CHECK(big.offset == 0);
  CHECK(big.size == 40 * MiB + 256);
  CHECK(layout.blockSize(big.block) == 40 * MiB + 256);
  CHECK(layout.openBlocks() == 5);
}

TEST_CASE("RT block layout: a piece larger than the next block opens one that holds it", "[rt][pool]")
{
  // The first mesh of a scene may be the largest one.
  for(uint64_t size = 4 * MiB + 256; size <= 64 * MiB; size += 997 * 256)
  {
    CAPTURE(size);
    RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
    bool opened = false;
    const auto a = layout.allocate(size, &opened);
    REQUIRE(bool(a));
    CHECK(opened);
    CHECK(a.size == size);
    CHECK(layout.blockSize(a.block) >= size);
    CHECK(layout.blockSize(a.block) < 2 * size);
    CHECK(layout.openBlocks() == 1);
    CHECK(layout.free(a));
    CHECK(layout.reserved() == 0);
  }

  // One with a block of its own leaves the series where it was.
  RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
  REQUIRE(bool(layout.allocate(100 * MiB, nullptr)));
  const auto small = layout.allocate(MiB, nullptr);
  REQUIRE(bool(small));
  CHECK(layout.blockSize(small.block) == 4 * MiB);
}

TEST_CASE("RT block layout: a block closes with its last piece, and its number is reused", "[rt][pool]")
{
  RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
  const auto a = layout.allocate(3 * MiB);
  const auto b = layout.allocate(3 * MiB); // does not fit in block 0
  const auto c = layout.allocate(512);     // does
  REQUIRE((bool(a) && bool(b) && bool(c)));
  CHECK(a.block == 0);
  CHECK(b.block == 1);
  CHECK(c.block == 0);
  CHECK(layout.reserved() == 12 * MiB);

  CHECK_FALSE(layout.free(a)); // c is still in block 0
  CHECK(layout.openBlocks() == 2);
  CHECK(layout.free(b));       // block 1 is empty: closed
  CHECK(layout.openBlocks() == 1);
  CHECK(layout.blockSize(1) == 0);
  CHECK(layout.reserved() == 4 * MiB);
  CHECK(layout.used() == 512);

  // What was freed is used again, in the block that is left.
  const auto d = layout.allocate(3 * MiB);
  REQUIRE(bool(d));
  CHECK(d.block == 0);
  // And the next block that opens takes the number that was let go of.
  bool opened = false;
  const auto e = layout.allocate(3 * MiB, &opened);
  REQUIRE(bool(e));
  CHECK(opened);
  CHECK(e.block == 1);
  CHECK(layout.opened() == 3);

  CHECK_FALSE(layout.free(c)); // d is still in block 0
  CHECK(layout.free(d));
  CHECK(layout.free(e));
  // Freeing twice, or what was never given out, does nothing.
  CHECK_FALSE(layout.free(e));
  CHECK_FALSE(layout.free(RtBlockLayout::Piece{}));
  CHECK(layout.openBlocks() == 0);
  CHECK(layout.used() == 0);
}

TEST_CASE("RT block layout: everything freed leaves nothing, and the series starts over", "[rt][pool]")
{
  RtBlockLayout layout{4 * MiB, 64 * MiB, 256};
  std::mt19937 rng{7};
  std::vector<RtBlockLayout::Piece> pieces;
  for(int round = 0; round < 3; round++)
  {
    for(int i = 0; i < 3000; i++)
    {
      pieces.push_back(layout.allocate(256 + rng() % (64 * 1024)));
      REQUIRE(bool(pieces.back()));
    }
    CHECK(layout.pieces() == 3000);
    CHECK(layout.used() <= layout.reserved());
    std::shuffle(pieces.begin(), pieces.end(), rng);
    for(const auto& p : pieces)
      layout.free(p);
    pieces.clear();
    CHECK(layout.pieces() == 0);
    CHECK(layout.used() == 0);
    CHECK(layout.openBlocks() == 0);
    CHECK(layout.reserved() == 0);
    // The first block is the small one again.
    const auto first = layout.allocate(256);
    CHECK(layout.blockSize(first.block) == 4 * MiB);
    CHECK(layout.free(first));
  }
}
