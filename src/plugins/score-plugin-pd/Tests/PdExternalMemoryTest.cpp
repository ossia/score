// Pd externals may free() or realloc() memory from getbytes(), and those
// calls bind to the C library. With SCORE_ALLOCATOR=snmalloc libpd is in the
// executable, so getbytes() must still allocate with the C library's.
#include <catch2/catch_test_macros.hpp>

#include <dlfcn.h>

#include <cstddef>
#include <cstring>

extern "C" {
void* getbytes(std::size_t nbytes);
void* resizebytes(void* old, std::size_t oldsize, std::size_t newsize);
void freebytes(void* x, std::size_t nbytes);
bool score_alloc_owns(const void* p) noexcept;
}

namespace
{
struct external
{
  void* lib = dlopen(SCORE_TEST_PD_EXTERNAL, RTLD_NOW | RTLD_LOCAL);
  void* (*malloc_)(std::size_t)
      = reinterpret_cast<decltype(malloc_)>(dlsym(lib, "pd_test_external_malloc"));
  void* (*realloc_)(void*, std::size_t)
      = reinterpret_cast<decltype(realloc_)>(dlsym(lib, "pd_test_external_realloc"));
  void (*free_)(void*)
      = reinterpret_cast<decltype(free_)>(dlsym(lib, "pd_test_external_free"));
  ~external() { dlclose(lib); }
};
}

TEST_CASE("an external can free() and realloc() getbytes() memory")
{
  external ext;
  REQUIRE(ext.lib);
  REQUIRE(ext.malloc_);
  REQUIRE(ext.realloc_);
  REQUIRE(ext.free_);

  void* p = getbytes(64);
  REQUIRE(p);
  CHECK_FALSE(score_alloc_owns(p));
  ext.free_(p);

  auto* q = static_cast<char*>(getbytes(32));
  REQUIRE(q);
  std::memcpy(q, "pd", 3);
  auto* r = static_cast<char*>(ext.realloc_(q, 4096));
  REQUIRE(r);
  CHECK(std::strcmp(r, "pd") == 0);
  freebytes(r, 4096);
}

TEST_CASE("Pd can resize and free an external's malloc() memory")
{
  external ext;
  REQUIRE(ext.lib);
  REQUIRE(ext.malloc_);
  REQUIRE(ext.realloc_);
  REQUIRE(ext.free_);

  auto* p = static_cast<char*>(ext.malloc_(16));
  REQUIRE(p);
  std::memcpy(p, "external", 9);
  auto* q = static_cast<char*>(resizebytes(p, 16, 1 << 16));
  REQUIRE(q);
  CHECK(std::strcmp(q, "external") == 0);
  freebytes(q, 1 << 16);
}
