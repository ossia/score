// SCORE_ALLOCATOR=snmalloc on macOS: the C malloc family serves the
// executable only, operator new/delete serve every image, and the system's
// free(), realloc() and malloc_size() accept the executable's memory.
#include <catch2/catch_test_macros.hpp>

#include <ossia/detail/system_alloc.hpp>

#include <dlfcn.h>
#include <malloc/malloc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

extern "C" bool score_alloc_owns(const void* p) noexcept;
struct score_alloc_statistics_t
{
  std::size_t forwarded_frees;
  std::size_t released_to_os;
  std::size_t kept_on_realtime_thread;
  std::size_t kept_after_refusal;
};
extern "C" score_alloc_statistics_t score_alloc_statistics() noexcept;

namespace
{
struct fixture
{
  void* lib = dlopen(SCORE_ALLOC_TEST_FIXTURE, RTLD_NOW | RTLD_LOCAL);
  ~fixture()
  {
    if(lib)
      dlclose(lib);
  }
  template <typename F>
  F* get(const char* name) const
  {
    return reinterpret_cast<F*>(dlsym(lib, name));
  }
};
}

TEST_CASE("the executable allocates with its own allocator")
{
  void* p = std::malloc(64);
  auto q = std::make_unique<int>(3);
  std::vector<char> v(1 << 20);
  CHECK(score_alloc_owns(p));
  CHECK(score_alloc_owns(q.get()));
  CHECK(score_alloc_owns(v.data()));
  std::free(p);
}

TEST_CASE("malloc is not exported, operator new and delete are")
{
  CHECK(dlsym(RTLD_MAIN_ONLY, "malloc") == nullptr);
  CHECK(dlsym(RTLD_MAIN_ONLY, "free") == nullptr);
  for(const char* name :
      {"_Znwm", "_Znam", "_ZnwmRKSt9nothrow_t", "_ZnwmSt11align_val_t", "_ZdlPv",
       "_ZdaPv", "_ZdlPvm", "_ZdlPvSt11align_val_t", "_ZdlPvmSt11align_val_t",
       "_ZdaPvSt11align_val_tRKSt9nothrow_t"})
  {
    INFO(name);
    CHECK(dlsym(RTLD_MAIN_ONLY, name) != nullptr);
  }
}

TEST_CASE("libc++.dylib allocates with the executable's operator new")
{
  // Grown inside libc++.dylib (basic_string::__grow_by is not inlined).
  std::string s;
  for(int i = 0; i < 64; i++)
    s.append("0123456789abcdef");
  CHECK(score_alloc_owns(s.data()));
}

TEST_CASE("memory from the system is freed by the system")
{
  char* s = strdup("from libc");
  REQUIRE(s);
  CHECK_FALSE(score_alloc_owns(s));
  CHECK(malloc_size(s) >= std::strlen("from libc") + 1);

  const auto before = score_alloc_statistics().forwarded_frees;
  std::free(s);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);
}

TEST_CASE("realloc of a system pointer keeps its contents")
{
  char* s = strdup("hello");
  REQUIRE(s);
  auto* r = static_cast<char*>(std::realloc(s, 1 << 16));
  REQUIRE(r);
  CHECK(std::strcmp(r, "hello") == 0);
  CHECK(score_alloc_owns(r));
  std::free(r);
}

TEST_CASE("another image's free, realloc and malloc_size accept the executable's memory")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_free = f.get<void(void*)>("fixture_free");
  auto lib_realloc = f.get<void*(void*, std::size_t)>("fixture_realloc");
  auto lib_malloc_size = f.get<std::size_t(const void*)>("fixture_malloc_size");
  auto lib_malloc = f.get<void*(std::size_t)>("fixture_malloc");
  REQUIRE(lib_free);
  REQUIRE(lib_realloc);
  REQUIRE(lib_malloc_size);
  REQUIRE(lib_malloc);

  auto* p = static_cast<char*>(std::malloc(100));
  REQUIRE(score_alloc_owns(p));
  malloc_zone_t* zone = malloc_zone_from_ptr(p);
  REQUIRE(zone);
  CHECK(std::strcmp(malloc_get_zone_name(zone), "score") == 0);
  CHECK(lib_malloc_size(p) >= 100);

  std::strcpy(p, "kept across realloc");
  auto* r = static_cast<char*>(lib_realloc(p, 1 << 20));
  REQUIRE(r);
  CHECK(std::strcmp(r, "kept across realloc") == 0);
  CHECK(score_alloc_owns(r));
  lib_free(r);

  // The other way: the library's memory is the system's.
  void* q = lib_malloc(128);
  REQUIRE(q);
  CHECK_FALSE(score_alloc_owns(q));
  const auto before = score_alloc_statistics().forwarded_frees;
  std::free(q);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);
}

TEST_CASE("the system's malloc_size accepts any address")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_malloc_size = f.get<std::size_t(const void*)>("fixture_malloc_size");
  REQUIRE(lib_malloc_size);
  // CoreFoundation asks about addresses like these while reading a plist.
  for(std::uintptr_t a :
      {std::uintptr_t{0x002985ce47578ae8}, std::uintptr_t{1} << 48,
       ~std::uintptr_t{0} & ~std::uintptr_t{0xf}, std::uintptr_t{0x10}})
  {
    INFO(a);
    CHECK(lib_malloc_size(reinterpret_cast<const void*>(a)) == 0);
  }
}

TEST_CASE("the system's malloc_size of an interior pointer is 0")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_malloc_size = f.get<std::size_t(const void*)>("fixture_malloc_size");
  REQUIRE(lib_malloc_size);
  // As for libmalloc's own zones: only the start of a block is a block.
  for(std::size_t n : {std::size_t(24), std::size_t(112), std::size_t(4096),
                       std::size_t(131072), std::size_t(3) << 20})
  {
    INFO(n);
    auto* p = static_cast<char*>(std::malloc(n));
    REQUIRE(p);
    CHECK(lib_malloc_size(p) >= n);
    CHECK(lib_malloc_size(p + 16) == 0);
    CHECK(malloc_zone_from_ptr(p + 16) == nullptr);
    std::free(p);
  }
}

// An initialiser of an object linked before the allocator's: on Mach-O it runs
// first, whatever the allocator's constructor priority.
static const bool g_zone_known_in_early_initialiser = [] {
  void* p = std::malloc(32);
  const bool known = malloc_zone_from_ptr(p) != nullptr;
  std::free(p);
  return known;
}();

TEST_CASE("the zone knows the executable's memory from its first allocation")
{
  CHECK(g_zone_known_in_early_initialiser);
}

TEST_CASE("getline grows a buffer the executable allocated")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_getline = f.get<long(char**, std::size_t*, const char*)>("fixture_getline");
  REQUIRE(lib_getline);

  std::size_t cap = 4;
  auto* line = static_cast<char*>(std::malloc(cap));
  REQUIRE(score_alloc_owns(line));
  const std::string text(5000, 'x');
  CHECK(lib_getline(&line, &cap, text.c_str()) == 5000);
  CHECK(cap > 5000);
  CHECK(std::string(line) == text);
  std::free(line);
}

TEST_CASE("another image's operator new is the executable's")
{
  fixture f;
  REQUIRE(f.lib);
  auto lib_new = f.get<char*(std::size_t)>("fixture_new");
  auto lib_delete = f.get<void(char*)>("fixture_delete");
  REQUIRE(lib_new);
  REQUIRE(lib_delete);

  char* p = lib_new(1000);
  CHECK(score_alloc_owns(p));
  delete[] p;

  auto* q = new char[1000];
  lib_delete(q);
}

TEST_CASE("a plug-in's own operator delete frees what libc++.dylib allocated")
{
  void* lib = dlopen(SCORE_ALLOC_TEST_OWN_NEW_FIXTURE, RTLD_NOW | RTLD_LOCAL);
  REQUIRE(lib);
  auto own_new_string
      = reinterpret_cast<std::size_t (*)()>(dlsym(lib, "fixture_own_new_string"));
  REQUIRE(own_new_string);
  CHECK(own_new_string() == 64 * 16);
  dlclose(lib);
}

TEST_CASE("a time-constraint thread does not return memory to the kernel")
{
  bool realtime = false;
  score_alloc_statistics_t before{}, after{};
  std::thread t{[&] {
    // As CoreAudio's I/O thread: 128 frames at 48 kHz.
    mach_timebase_info_data_t tb{};
    mach_timebase_info(&tb);
    const auto ns = [&](double v) { return uint32_t(v * tb.denom / tb.numer); };
    thread_time_constraint_policy_data_t policy{
        ns(2.67e6), ns(1.0e6), ns(2.67e6), true};
    realtime = thread_policy_set(
                   pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                   reinterpret_cast<thread_policy_t>(&policy),
                   THREAD_TIME_CONSTRAINT_POLICY_COUNT)
               == KERN_SUCCESS;
    if(!realtime)
      return;
    before = score_alloc_statistics();
    // Several large blocks alive at once, then freed: more than the allocator
    // keeps for reuse, so the frees reach the platform layer.
    std::vector<void*> blocks;
    for(int i = 0; i < 16; i++)
    {
      void* p = std::malloc(16 << 20);
      std::memset(p, 1, 16 << 20);
      blocks.push_back(p);
    }
    for(void* p : blocks)
      std::free(p);
    after = score_alloc_statistics();
  }};
  t.join();
  if(!realtime)
    SKIP("time-constraint policy refused");
  CHECK(after.kept_on_realtime_thread > before.kept_on_realtime_thread);
  CHECK(after.released_to_os == before.released_to_os);
}

TEST_CASE("an ordinary thread returns memory to the kernel")
{
  const auto before = score_alloc_statistics();
  std::thread t{[] {
    std::vector<void*> blocks;
    for(int i = 0; i < 16; i++)
    {
      void* p = std::malloc(16 << 20);
      std::memset(p, 1, 16 << 20);
      blocks.push_back(p);
    }
    for(void* p : blocks)
      std::free(p);
  }};
  t.join();
  CHECK(score_alloc_statistics().released_to_os > before.released_to_os);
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
  CHECK_FALSE(score_alloc_owns(p));
  lib_free(p);
  char* s = ossia::system_strdup("freed by the library");
  REQUIRE(s);
  CHECK_FALSE(score_alloc_owns(s));
  lib_free(s);
}
