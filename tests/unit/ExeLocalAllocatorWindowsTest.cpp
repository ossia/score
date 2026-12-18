// SCORE_ALLOCATOR=snmalloc on Windows: score_alloc.dll is the heap of the
// executable's malloc family (score_alloc_shim.cpp) and of operator
// new/delete in every module (the SDK's libc++.dll forwards them); memory
// UCRT allocated is handed back to UCRT.
#include <catch2/catch_test_macros.hpp>

#include <score/tools/AllocatorABIWindows.hpp>

#include <ossia/detail/system_alloc.hpp>

#include <windows.h>

#include <malloc.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cxxabi.h>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace
{
struct fixture
{
  HMODULE lib = LoadLibraryA(SCORE_ALLOC_TEST_FIXTURE);
  ~fixture()
  {
    if(lib)
      FreeLibrary(lib);
  }
  template <typename F>
  F* get(const char* name) const
  {
    return reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(lib, name)));
  }
};

bool owns(const void* p)
{
  return score_alloc_owns(p) != 0;
}
}

TEST_CASE("the executable allocates with score_alloc.dll")
{
  void* p = std::malloc(64);
  void* a = _aligned_malloc(100, 64);
  auto q = std::make_unique<int>(3);
  std::vector<char> v(1 << 20);
  CHECK(owns(p));
  CHECK(owns(a));
  CHECK(owns(q.get()));
  CHECK(owns(v.data()));
  CHECK((reinterpret_cast<uintptr_t>(a) & 63) == 0);
  _aligned_free(a);
  std::free(p);
}

TEST_CASE("libc++.dll allocates with score_alloc.dll")
{
  // basic_string::__grow_by is in libc++.dll, whose operator new forwards.
  std::string s;
  for(int i = 0; i < 64; i++)
    s.append("0123456789abcdef");
  CHECK(owns(s.data()));
  CHECK(GetModuleHandleA("score_alloc.dll") != nullptr);
}

TEST_CASE("memory UCRT allocated is freed by UCRT")
{
  // _fullpath(nullptr, ...) allocates inside ucrtbase.dll.
  char* path = _fullpath(nullptr, ".", 0);
  REQUIRE(path);
  CHECK_FALSE(owns(path));
  CHECK(_msize(path) >= std::strlen(path) + 1);
  const auto before = score_alloc_statistics().forwarded_frees;
  std::free(path);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);
}

TEST_CASE("realloc of a UCRT pointer keeps its contents")
{
  char* path = _fullpath(nullptr, ".", 0);
  REQUIRE(path);
  const std::string copy = path;
  auto* r = static_cast<char*>(std::realloc(path, 1 << 16));
  REQUIRE(r);
  CHECK(copy == r);
  CHECK(owns(r));
  std::free(r);
}

TEST_CASE("a DLL without the shim: UCRT malloc, score_alloc.dll new")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_malloc = f.get<void*(size_t)>("fixture_malloc");
  auto lib_aligned = f.get<void*(size_t, size_t)>("fixture_aligned_malloc");
  auto lib_new = f.get<char*(size_t)>("fixture_new");
  auto lib_delete = f.get<void(char*)>("fixture_delete");
  auto lib_string = f.get<size_t()>("fixture_string");
  REQUIRE(lib_malloc);
  REQUIRE(lib_aligned);
  REQUIRE(lib_new);
  REQUIRE(lib_delete);
  REQUIRE(lib_string);

  void* p = lib_malloc(128);
  REQUIRE(p);
  CHECK_FALSE(owns(p));
  auto before = score_alloc_statistics().forwarded_frees;
  std::free(p);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);

  // An UCRT _aligned_malloc block goes back to UCRT's _aligned_free.
  void* a = lib_aligned(256, 64);
  REQUIRE(a);
  CHECK_FALSE(owns(a));
  before = score_alloc_statistics().forwarded_frees;
  _aligned_free(a);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);

  // operator new/delete are the same in every module.
  char* n = lib_new(1000);
  CHECK(owns(n));
  delete[] n;
  lib_delete(new char[1000]);
  CHECK(lib_string() == 64 * 16);
}

static bool all_zero(const unsigned char* p, std::size_t n)
{
  for(std::size_t i = 0; i < n; i++)
    if(p[i])
      return false;
  return true;
}

TEST_CASE("calloc returns zeroed memory after reuse, ranges kept committed")
{
  // Freed ranges are never decommitted, so reused memory is dirty: calloc
  // must still return zeroes.
  const auto before = score_alloc_statistics().kept_committed;
  for(std::size_t size : {std::size_t(1) << 12, std::size_t(1) << 16,
                          std::size_t(1) << 20, std::size_t(4) << 20,
                          std::size_t(16) << 20})
  {
    for(int i = 0; i < 8; i++)
    {
      std::vector<unsigned char*> dirty;
      for(int k = 0; k < 8; k++)
      {
        auto* d = static_cast<unsigned char*>(std::malloc(size));
        REQUIRE(d);
        std::memset(d, 0xAA, size);
        dirty.push_back(d);
      }
      for(auto* d : dirty)
        std::free(d);
      auto* z = static_cast<unsigned char*>(std::calloc(1, size));
      REQUIRE(z);
      INFO(size);
      CHECK(all_zero(z, size));
      std::free(z);
    }
  }
  CHECK(score_alloc_statistics().kept_committed > before);
}

TEST_CASE("ossia::system_malloc memory is the C library's, not score's")
{
  // For memory handed to code that frees it with the C library (a plug-in,
  // a C library): it must not come from score's allocator.
  fixture f;
  REQUIRE(f.lib);
  auto lib_free = f.get<void(void*)>("fixture_free");
  REQUIRE(lib_free);
  void* p = ossia::system_malloc(64);
  REQUIRE(p);
  CHECK_FALSE(owns(p));
  lib_free(p);
  char* s = ossia::system_strdup("freed by the library");
  REQUIRE(s);
  CHECK_FALSE(owns(s));
  lib_free(s);
}

TEST_CASE("an aligned operator new block of another runtime goes to _aligned_free")
{
  fixture f;
  REQUIRE(f.lib);
  auto roundtrip = f.get<int()>("fixture_own_aligned_new_sized_delete");
  REQUIRE(roundtrip);
  const auto before = score_alloc_statistics().forwarded_frees;
  CHECK(roundtrip() == 0);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);
}

TEST_CASE("_recalloc zeroes what it grows, after a shrink too")
{
  auto* p = static_cast<unsigned char*>(_recalloc(nullptr, 64, 1));
  REQUIRE(p);
  p[63] = 0xAA;
  p = static_cast<unsigned char*>(_recalloc(p, 63, 1));
  REQUIRE(p);
  p = static_cast<unsigned char*>(_recalloc(p, 64, 1));
  REQUIRE(p);
  CHECK(p[63] == 0);
  std::free(p);

  auto* a = static_cast<unsigned char*>(_aligned_recalloc(nullptr, 64, 1, 64));
  REQUIRE(a);
  a[63] = 0xAA;
  a = static_cast<unsigned char*>(_aligned_recalloc(a, 63, 1, 64));
  REQUIRE(a);
  a = static_cast<unsigned char*>(_aligned_recalloc(a, 64, 1, 64));
  REQUIRE(a);
  CHECK(a[63] == 0);
  _aligned_free(a);
}

TEST_CASE("invalid arguments fail as with UCRT")
{
  void* a = _aligned_malloc(64, 64);
  REQUIRE(a);
  errno = 0;
  CHECK(_aligned_realloc(a, 63, 3) == nullptr);
  CHECK(errno == EINVAL);
  errno = 0;
  CHECK(_aligned_recalloc(a, 63, 1, 3) == nullptr);
  CHECK(errno == EINVAL);
  _aligned_free(a);

  void* p = std::malloc(64);
  REQUIRE(p);
  errno = 0;
  CHECK(_expand(p, SIZE_MAX) == nullptr);
  CHECK(errno == ENOMEM);
  std::free(p);
}

TEST_CASE("the offset aligned family keeps UCRT's blocks")
{
  // A block of _aligned_malloc, reallocated at offset 0 and then at 16.
  auto* p = static_cast<char*>(_aligned_malloc(256, 64));
  REQUIRE(p);
  std::memcpy(p, "aligned", 8);
  p = static_cast<char*>(_aligned_offset_realloc(p, 512, 64, 0));
  REQUIRE(p);
  CHECK((reinterpret_cast<uintptr_t>(p) & 63) == 0);
  CHECK(std::strcmp(p, "aligned") == 0);
  p = static_cast<char*>(_aligned_offset_realloc(p, 1024, 64, 16));
  REQUIRE(p);
  CHECK(((reinterpret_cast<uintptr_t>(p) + 16) & 63) == 0);
  CHECK(std::strcmp(p, "aligned") == 0);
  CHECK(_aligned_msize(p, 64, 16) >= 1024);
  _aligned_free(p);

  auto* z = static_cast<unsigned char*>(_aligned_offset_recalloc(nullptr, 4, 32, 64, 8));
  REQUIRE(z);
  CHECK(((reinterpret_cast<uintptr_t>(z) + 8) & 63) == 0);
  CHECK(all_zero(z, 128));
  _aligned_free(z);
}

TEST_CASE("__cxa_demangle grows a buffer from score's malloc")
{
  std::size_t n = 1;
  int status = -4;
  auto* buf = static_cast<char*>(std::malloc(n));
  REQUIRE(buf);
  char* r = abi::__cxa_demangle("_Z3foov", buf, &n, &status);
  REQUIRE(status == 0);
  REQUIRE(r);
  CHECK(std::strcmp(r, "foo()") == 0);
  CHECK(n >= 6);
  CHECK(owns(r));
  std::free(r);

  char* fresh = abi::__cxa_demangle("_Z3barv", nullptr, nullptr, &status);
  REQUIRE(fresh);
  CHECK(std::strcmp(fresh, "bar()") == 0);
  std::free(fresh);
}

TEST_CASE("an add-on built with the SDK's shim allocates with score_alloc.dll")
{
  HMODULE lib = LoadLibraryA(SCORE_ALLOC_TEST_SHIM_FIXTURE);
  REQUIRE(lib);
  auto get = [&]<typename F>(F*, const char* name) {
    return reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(lib, name)));
  };
  auto lib_malloc = get((void* (*)(size_t)) nullptr, "shim_fixture_malloc");
  auto lib_free = get((void (*)(void*)) nullptr, "shim_fixture_free");
  auto lib_offset = get((void* (*)(size_t, size_t, size_t)) nullptr, "shim_fixture_aligned_offset_malloc");
  auto lib_aligned_free = get((void (*)(void*)) nullptr, "shim_fixture_aligned_free");
  REQUIRE(lib_malloc);
  REQUIRE(lib_free);
  REQUIRE(lib_offset);
  REQUIRE(lib_aligned_free);

  const auto before = score_alloc_statistics().forwarded_frees;
  void* p = lib_malloc(64);
  CHECK(owns(p));
  std::free(p);
  lib_free(std::malloc(64));
  CHECK(score_alloc_statistics().forwarded_frees == before);

  // An offset block is UCRT's, wherever it is freed.
  void* o = lib_offset(100, 64, 8);
  REQUIRE(o);
  CHECK_FALSE(owns(o));
  _aligned_free(o);
  lib_aligned_free(_aligned_offset_malloc(100, 64, 8));
  FreeLibrary(lib);
}
