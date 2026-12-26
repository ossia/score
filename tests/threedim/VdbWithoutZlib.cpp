// The volume readers built without zlib (THREEDIM_VDB_NO_ZLIB, as the plug-in
// is where zlib was not found): what is compressed with LZ4 is read, and a
// file compressed with zlib is refused by that name.

#include <Threedim/Vdb/Blosc.hpp>
#include <Threedim/Vdb/NanoVdb.hpp>
#include <Threedim/Vdb/VdbReader.hpp>

#include "VdbHandMade.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace vdb = Threedim::vdb;

namespace
{
std::string slurp(const char* name)
{
  std::ifstream f(std::string(THREEDIM_TEST_DIR) + "/" + name, std::ios::binary);
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

const char* const no_zlib
    = "the file is compressed with zlib, which this build of score does not have";
}

TEST_CASE("without zlib, a zlib stream is refused", "[threedim][vdb][zlib]")
{
  REQUIRE_FALSE(vdb::has_zlib);

  // "abc", stored: the two bytes of the header, one block, the checksum.
  const uint8_t stream[]{0x78, 0x01, 0x01, 0x03, 0x00, 0xfc, 0xff,
                         'a',  'b',  'c',  0x02, 0x4d, 0x01, 0x27};
  uint8_t out[3]{};
  CHECK(vdb::zlib_decompress(stream, sizeof(stream), out, sizeof(out)) == -1);
}

TEST_CASE("without zlib, files compressed with LZ4 are read", "[threedim][vdb][zlib]")
{
  CHECK(vdb::load_nvdb(slurp("vdb-fog-blosc.nvdb")).grids.size() == 2);
  CHECK(vdb::load_vdb(slurp("vdb-fog.vdb")).grids.size() == 2);
}

TEST_CASE("without zlib, a NanoVDB file compressed with zlib says so", "[threedim][vdb][zlib]")
{
  // The codec of the header: zlib in place of Blosc.
  std::string file = slurp("vdb-fog-blosc.nvdb");
  const uint16_t zip = 1;
  std::memcpy(file.data() + 14, &zip, 2);
  const vdb::nano_file f = vdb::load_nvdb(file);
  CHECK(f.grids.empty());
  CHECK(f.error == no_zlib);
}

TEST_CASE("without zlib, an OpenVDB file compressed with zlib says so", "[threedim][vdb][zlib]")
{
  // The compression of the one grid of a file made by hand: zlib and the
  // active mask, in place of the active mask alone. Its arrays then read as
  // the sizes of zlib streams and what follows.
  std::string file = vdb_hand_made::file({vdb_hand_made::Grid{.name = "density"}});
  REQUIRE(vdb::read(file).grids.size() == 1);
  // Where the grid starts is written after its name, its type and the name
  // of its instance parent; its compression comes first.
  int64_t at{};
  std::memcpy(&at, file.data() + 65 + (4 + 7) + (4 + 16) + 4, 8);
  REQUIRE(at > 0);
  REQUIRE(std::size_t(at) + 4 <= file.size());
  uint32_t flags{};
  std::memcpy(&flags, file.data() + at, 4);
  REQUIRE(flags == 0x2);
  flags = 0x3;
  std::memcpy(file.data() + at, &flags, 4);

  const vdb::file r = vdb::read(file);
  CHECK(r.grids.empty());
  bool said = r.error.find(no_zlib) != std::string::npos;
  for(const std::string& s : r.skipped)
    said = said || s.find(no_zlib) != std::string::npos;
  CHECK(said);
}
