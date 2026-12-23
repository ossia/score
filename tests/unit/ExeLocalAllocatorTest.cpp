// SCORE_ALLOCATOR=snmalloc: the allocator serves the executable only.
// Memory from libc and shared libraries is handed back to glibc, a library
// loaded with RTLD_DEEPBIND (VST2) keeps glibc, and nothing leaves the
// executable's dynamic symbol table.
#include <catch2/catch_test_macros.hpp>

#include <ossia/detail/system_alloc.hpp>

#include <dlfcn.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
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

TEST_CASE("the allocator is not exported")
{
  // What a shared library would bind to: glibc, not the executable's malloc.
  void* global = dlsym(RTLD_DEFAULT, "malloc");
  REQUIRE(global);
  CHECK(global != reinterpret_cast<void*>(&::malloc));
}

TEST_CASE("memory from libc is freed by glibc")
{
  char* s = strdup("from libc");
  REQUIRE(s);
  CHECK_FALSE(score_alloc_owns(s));
  CHECK(malloc_usable_size(s) >= std::strlen("from libc") + 1);

  const auto before = score_alloc_statistics().forwarded_frees;
  std::free(s);
  CHECK(score_alloc_statistics().forwarded_frees == before + 1);
}

TEST_CASE("realloc of a libc pointer keeps its contents")
{
  char* s = strdup("hello");
  REQUIRE(s);
  auto* r = static_cast<char*>(std::realloc(s, 1 << 16));
  REQUIRE(r);
  CHECK(std::strcmp(r, "hello") == 0);
  CHECK(score_alloc_owns(r));
  std::free(r);
}

TEST_CASE("a library loaded with RTLD_DEEPBIND keeps the system allocator")
{
  for(int flags : {RTLD_NOW | RTLD_LOCAL, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND})
  {
    void* lib = dlopen(SCORE_ALLOC_TEST_FIXTURE, flags);
    REQUIRE(lib);
    auto strdup_free = reinterpret_cast<int (*)()>(dlsym(lib, "fixture_strdup_free"));
    auto lib_malloc = reinterpret_cast<void* (*)(size_t)>(dlsym(lib, "fixture_malloc"));
    REQUIRE(strdup_free);
    REQUIRE(lib_malloc);

    // libc's strdup and the library's free agree: both glibc.
    CHECK(strdup_free() == 0);

    // The library's memory is the system's; freed here, it goes back there.
    void* p = lib_malloc(128);
    REQUIRE(p);
    CHECK_FALSE(score_alloc_owns(p));
    const auto before = score_alloc_statistics().forwarded_frees;
    std::free(p);
    CHECK(score_alloc_statistics().forwarded_frees == before + 1);
    dlclose(lib);
  }
}

static bool all_zero(const unsigned char* p, std::size_t n)
{
  for(std::size_t i = 0; i < n; i++)
    if(p[i])
      return false;
  return true;
}

TEST_CASE("calloc returns zeroed memory after reuse, locked or not")
{
  constexpr std::size_t size = 4 << 20;
  // With memory locked the kernel refuses madvise: calloc must not rely on it.
  const bool locked = mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT) == 0;
  if(!locked)
    WARN("mlockall refused (RLIMIT_MEMLOCK): only the unlocked case runs");
  for(int i = 0; i < 16; i++)
  {
    auto* dirty = static_cast<unsigned char*>(std::malloc(size));
    REQUIRE(dirty);
    std::memset(dirty, 0xAA, size);
    std::free(dirty);
    auto* zero = static_cast<unsigned char*>(std::calloc(1, size));
    REQUIRE(zero);
    CHECK(all_zero(zero, size));
    std::free(zero);
  }
  if(locked)
    munlockall();
}

TEST_CASE("a real-time thread does not return memory to the kernel")
{
  // PipeWire (through rtkit) and jack2 set SCHED_RESET_ON_FORK, which the
  // kernel reports or'ed into the policy.
  for(int policy : {SCHED_FIFO, SCHED_FIFO | SCHED_RESET_ON_FORK, SCHED_RR | SCHED_RESET_ON_FORK})
  {
    INFO("policy " << std::hex << policy);
    bool realtime = false;
    int reported = 0;
    score_alloc_statistics_t before{}, after{};
    std::thread t{[&] {
      sched_param param{};
      param.sched_priority = sched_get_priority_min(SCHED_FIFO);
      realtime = pthread_setschedparam(pthread_self(), policy, &param) == 0;
      if(!realtime)
        return;
      reported = sched_getscheduler(0);
      before = score_alloc_statistics();
      // Several large blocks alive at once, then freed: more than the
      // allocator keeps for reuse, so the frees reach the platform layer.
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
      SKIP("real-time scheduling not permitted (RLIMIT_RTPRIO)");
    CHECK(reported == policy);
    CHECK(after.kept_on_realtime_thread > before.kept_on_realtime_thread);
    CHECK(after.released_to_os == before.released_to_os);
  }
}

static std::size_t rss_kib()
{
  std::size_t kib = 0;
  if(FILE* f = std::fopen("/proc/self/status", "r"))
  {
    char line[256];
    while(std::fgets(line, sizeof(line), f))
      if(std::sscanf(line, "VmRSS: %zu", &kib) == 1)
        break;
    std::fclose(f);
  }
  return kib;
}

TEST_CASE("a jack1 client locking all memory does not fault in the pagemap")
{
  // jack1 clients call mlockall(MCL_CURRENT | MCL_FUTURE) without
  // MCL_ONFAULT, which faults in every readable mapping. snmalloc's pagemap
  // reserves 256 GiB: it must be inaccessible until used.
  std::free(std::malloc(1));
  int large = 0;
  if(FILE* f = std::fopen("/proc/self/maps", "r"))
  {
    char line[512];
    while(std::fgets(line, sizeof(line), f))
    {
      unsigned long start{}, end{};
      char perms[5]{};
      if(std::sscanf(line, "%lx-%lx %4s", &start, &end, perms) != 3)
        continue;
      if(end - start >= (64ul << 30))
      {
        INFO(line);
        large++;
        REQUIRE(perms[0] == '-');
      }
    }
    std::fclose(f);
  }
  REQUIRE(large > 0);

  // In a child: what it locks cannot leak into the other test cases.
  const pid_t pid = fork();
  REQUIRE(pid >= 0);
  if(pid == 0)
  {
    if(mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
      _exit(77);
    std::vector<void*> blocks;
    for(int i = 0; i < 64; i++)
    {
      void* p = std::malloc(1 << 20);
      std::memset(p, 1, 1 << 20);
      blocks.push_back(p);
    }
    const bool small = rss_kib() < (2u << 20);
    for(void* p : blocks)
      std::free(p);
    _exit(small ? 0 : 1);
  }
  int status = 0;
  REQUIRE(waitpid(pid, &status, 0) == pid);
  if(WIFEXITED(status) && WEXITSTATUS(status) == 77)
    SKIP("mlockall(MCL_CURRENT | MCL_FUTURE) refused (RLIMIT_MEMLOCK)");
  CHECK(WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 0);
}

TEST_CASE("ossia::system_malloc memory is the C library's, not score's")
{
  // For memory handed to code that frees it with the C library (a plug-in,
  // a C library): it must not come from score's allocator.
  void* lib = dlopen(SCORE_ALLOC_TEST_FIXTURE, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
  REQUIRE(lib);
  auto lib_free = reinterpret_cast<void (*)(void*)>(dlsym(lib, "fixture_free"));
  REQUIRE(lib_free);
  void* p = ossia::system_malloc(64);
  REQUIRE(p);
  CHECK_FALSE(score_alloc_owns(p));
  lib_free(p);
  char* s = ossia::system_strdup("freed by the library");
  REQUIRE(s);
  CHECK_FALSE(score_alloc_owns(s));
  lib_free(s);
  dlclose(lib);
}

#if defined(SCORE_ALLOC_TEST_SHIM_FIXTURE)
TEST_CASE("an add-on built with the SDK's shim allocates with score's allocator")
{
  // The add-on's malloc and operator new are hidden in it and go through the
  // executable's score_alloc_v1 table: blocks cross in both directions.
  void* lib = dlopen(SCORE_ALLOC_TEST_SHIM_FIXTURE, RTLD_NOW | RTLD_LOCAL);
  if(!lib)
    FAIL(dlerror());
  REQUIRE(lib);
  auto lib_malloc = reinterpret_cast<void* (*)(size_t)>(dlsym(lib, "shim_fixture_malloc"));
  auto lib_realloc
      = reinterpret_cast<void* (*)(void*, size_t)>(dlsym(lib, "shim_fixture_realloc"));
  auto lib_free = reinterpret_cast<void (*)(void*)>(dlsym(lib, "shim_fixture_free"));
  auto lib_new = reinterpret_cast<char* (*)(size_t)>(dlsym(lib, "shim_fixture_new"));
  auto lib_delete = reinterpret_cast<void (*)(char*)>(dlsym(lib, "shim_fixture_delete"));
  REQUIRE(lib_malloc);
  REQUIRE(lib_realloc);
  REQUIRE(lib_free);
  REQUIRE(lib_new);
  REQUIRE(lib_delete);

  const auto before = score_alloc_statistics().forwarded_frees;

  void* p = lib_malloc(64);
  CHECK(score_alloc_owns(p));
  std::free(p);

  char* n = lib_new(100);
  CHECK(score_alloc_owns(n));
  delete[] n;

  void* q = std::malloc(32);
  std::memcpy(q, "score", 6);
  auto* r = static_cast<char*>(lib_realloc(q, 1 << 16));
  REQUIRE(r);
  CHECK(score_alloc_owns(r));
  CHECK(std::strcmp(r, "score") == 0);
  lib_free(r);
  lib_delete(new char[100]);

  // Nothing went to the system allocator.
  CHECK(score_alloc_statistics().forwarded_frees == before);
  dlclose(lib);
}
#endif

#if defined(SCORE_ALLOC_TEST_CXX_FIXTURE)
TEST_CASE("a C++ plug-in on the shared libstdc++ keeps the system allocator")
{
  // Its GLIBCXX_* references must not bind to the C++ runtime the executable
  // exports, which allocates with score's allocator.
  void* lib = dlopen(SCORE_ALLOC_TEST_CXX_FIXTURE, RTLD_NOW | RTLD_LOCAL);
  if(!lib)
    FAIL(dlerror());
  REQUIRE(lib);
  auto grow = reinterpret_cast<std::size_t (*)()>(dlsym(lib, "fixture_string_grow"));
  REQUIRE(grow);
  CHECK(grow() == 64 * 16);
  dlclose(lib);
}
#endif
