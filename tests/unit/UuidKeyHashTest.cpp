#include <score/plugins/UuidKey.hpp>

#include <ossia/detail/hash_map.hpp>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <random>
#include <vector>

// Why ossia::hash is specialized for it: a type that is not trivially copyable
// is hashed through std::hash, which is the byte loop of hash_value.
static_assert(!std::is_trivially_copyable_v<score::uuid_t>);

namespace
{
struct Tag;
using Key = UuidKey<Tag>;

score::uuid_t make_uuid(const std::array<uint8_t, 16>& bytes)
{
  uint8_t raw[16];
  std::memcpy(raw, bytes.data(), 16);
  return score::uuid_t{raw};
}

// Version 4: random but for the version nibble and the variant bits.
std::vector<score::uuid_t> random_v4(int n)
{
  std::mt19937_64 rng{20261221};
  std::vector<score::uuid_t> v;
  v.reserve(n);
  for(int i = 0; i < n; i++)
  {
    std::array<uint8_t, 16> b;
    for(auto& x : b)
      x = uint8_t(rng());
    b[6] = uint8_t((b[6] & 0x0F) | 0x40);
    b[8] = uint8_t((b[8] & 0x3F) | 0x80);
    v.push_back(make_uuid(b));
  }
  return v;
}
}

TEST_CASE("ossia::hash of a UuidKey is the hash of its uuid", "[uuid][hash]")
{
  for(const auto& u : random_v4(64))
    CHECK(ossia::hash<Key>{}(Key{u}) == ossia::hash<score::uuid_t>{}(u));
}

TEST_CASE("UUIDs that differ in a single byte hash differently", "[uuid][hash]")
{
  // Hand-written keys such as 00000000-0000-0000-0000-00000000000N.
  for(int byte = 0; byte < 16; byte++)
  {
    std::array<uint8_t, 16> a{}, b{};
    b[byte] = 1;
    CHECK(ossia::hash<score::uuid_t>{}(make_uuid(a))
          != ossia::hash<score::uuid_t>{}(make_uuid(b)));
  }
}

TEMPLATE_TEST_CASE(
    "every byte of a UUID reaches the hash, at either size_t width", "[uuid][hash]",
    uint32_t, uint64_t)
{
  // uint32_t is the size_t of wasm32: CI may build no 32-bit target, so the
  // fold is checked at both widths here.
  using score::uuids::table_hash;
  const std::array<uint8_t, 16> zero{};
  for(int byte = 0; byte < 16; byte++)
  {
    for(int bit = 0; bit < 8; bit++)
    {
      std::array<uint8_t, 16> b{};
      b[byte] = uint8_t(1 << bit);
      CHECK(
          table_hash<TestType>(make_uuid(zero))
          != table_hash<TestType>(make_uuid(b)));
    }

    // Sequential hand-written UUIDs counting in this byte all hash apart.
    std::vector<TestType> hashes;
    hashes.reserve(256);
    for(int i = 0; i < 256; i++)
    {
      std::array<uint8_t, 16> b{};
      b[byte] = uint8_t(i);
      hashes.push_back(table_hash<TestType>(make_uuid(b)));
    }
    std::sort(hashes.begin(), hashes.end());
    CHECK(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
  }
}

TEST_CASE("the native hash is the fold at the width of size_t", "[uuid][hash]")
{
  for(const auto& u : random_v4(64))
  {
    CHECK(
        ossia::hash<score::uuid_t>{}(u)
        == score::uuids::table_hash<std::size_t>(u));
    if constexpr(sizeof(std::size_t) == 8)
    {
      // 64-bit targets: the plain xor of the two halves.
      uint64_t a, b;
      std::memcpy(&a, u.data, 8);
      std::memcpy(&b, u.data + 8, 8);
      CHECK(ossia::hash<score::uuid_t>{}(u) == std::size_t(a ^ b));
    }
  }
}

TEST_CASE("a factory map finds every UUID it holds, and no other", "[uuid][hash]")
{
  // As InterfaceListMain: filled, then optimize()d.
  const auto keys = random_v4(1000);
  ossia::hash_map<score::uuid_t, int> map;
  for(int i = 0; i < (int)keys.size(); i++)
    map.emplace(keys[i], i);

  // Sequential hand-written UUIDs, which are not random in any half.
  for(int i = 0; i < 64; i++)
  {
    std::array<uint8_t, 16> b{};
    b[15] = uint8_t(i);
    map.emplace(make_uuid(b), 1000 + i);
  }
  map.max_load_factor(0.1f);
  map.reserve(map.size());

  REQUIRE(map.size() == 1064);
  for(int i = 0; i < (int)keys.size(); i++)
  {
    auto it = map.find(keys[i]);
    REQUIRE(it != map.end());
    CHECK(it->second == i);
  }
  for(int i = 0; i < 64; i++)
  {
    std::array<uint8_t, 16> b{};
    b[15] = uint8_t(i);
    auto it = map.find(make_uuid(b));
    REQUIRE(it != map.end());
    CHECK(it->second == 1000 + i);
  }
  for(const auto& absent : random_v4(1100))
    if(std::find(keys.begin(), keys.end(), absent) == keys.end())
      CHECK(map.find(absent) == map.end());
}
