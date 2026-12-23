// Pd externals may free() or realloc() memory from getbytes(), and those
// calls bind to the C library. With SCORE_ALLOCATOR=snmalloc libpd is in the
// executable, so getbytes() must still allocate with the C library's.
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstring>

extern "C" {
void* getbytes(std::size_t nbytes);
void* resizebytes(void* old, std::size_t oldsize, std::size_t newsize);
void freebytes(void* x, std::size_t nbytes);
}

#if defined(_WIN32)
#include <score/tools/AllocatorABIWindows.hpp>

#include <windows.h>
namespace
{
bool owns(const void* p)
{
  return score_alloc_owns(p) != 0;
}
using library = HMODULE;
library open_library(const char* path)
{
  return LoadLibraryA(path);
}
void* symbol(library lib, const char* name)
{
  return lib ? reinterpret_cast<void*>(GetProcAddress(lib, name)) : nullptr;
}
void close_library(library lib)
{
  if(lib)
    FreeLibrary(lib);
}
}
#else
#include <dlfcn.h>
extern "C" bool score_alloc_owns(const void* p) noexcept;
namespace
{
bool owns(const void* p)
{
  return score_alloc_owns(p);
}
using library = void*;
library open_library(const char* path)
{
  return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
void* symbol(library lib, const char* name)
{
  return lib ? dlsym(lib, name) : nullptr;
}
void close_library(library lib)
{
  if(lib)
    dlclose(lib);
}
}
#endif

namespace
{
struct external
{
  library lib = open_library(SCORE_TEST_PD_EXTERNAL);
  void* (*malloc_)(std::size_t)
      = reinterpret_cast<decltype(malloc_)>(symbol(lib, "pd_test_external_malloc"));
  void* (*realloc_)(void*, std::size_t)
      = reinterpret_cast<decltype(realloc_)>(symbol(lib, "pd_test_external_realloc"));
  void (*free_)(void*)
      = reinterpret_cast<decltype(free_)>(symbol(lib, "pd_test_external_free"));
  ~external() { close_library(lib); }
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
  CHECK_FALSE(owns(p));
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
