// SCORE_ALLOCATOR=snmalloc: code compiled by the JIT allocates with score's
// allocator, whatever other C or C++ runtime the process has loaded: its
// malloc family and operator new/delete are pinned to score's own.
#include <JitCpp/Compiler/Driver.hpp>

#include <score_test/App.hpp>

#include <llvm/Support/TargetSelect.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <score/tools/AllocatorABIWindows.hpp>
static bool owns(const void* p)
{
  return score_alloc_owns(p) != 0;
}
#else
extern "C" bool score_alloc_owns(const void* p) noexcept;
static bool owns(const void* p)
{
  return score_alloc_owns(p);
}
#endif

namespace
{
// No header: the JIT may run without an SDK.
constexpr const char* source = R"_(
using size_t = decltype(sizeof 0);
extern "C" {
void* malloc(size_t);
void* realloc(void*, size_t);
void free(void*);
#if defined(_WIN32)
void* _recalloc(void*, size_t, size_t);
void* _aligned_malloc(size_t, size_t);
size_t _aligned_msize(void*, size_t, size_t);
void _aligned_free(void*);
#endif
}

extern "C" void* jit_alloc_entry(int what, void* p)
{
  switch(what)
  {
    case 0: return malloc(64);
    case 1: return new char[64];
    case 2: free(p); return nullptr;
    case 3: delete[] static_cast<char*>(p); return nullptr;
    case 4: return realloc(p, 4096);
#if defined(_WIN32)
    case 5: {
      // [0, 64) set, then recalloc'd to 128: [64, 128) is zero.
      auto* q = static_cast<unsigned char*>(malloc(64));
      for(int i = 0; i < 64; i++) q[i] = 0xAA;
      return _recalloc(q, 2, 64);
    }
    case 6: {
      void* a = _aligned_malloc(256, 64);
      size_t n = _aligned_msize(a, 64, 0);
      _aligned_free(a);
      return reinterpret_cast<void*>(n);
    }
#endif
  }
  return nullptr;
}
)_";

using Entry = void*(int, void*);

Entry* compile(std::shared_ptr<Jit::Driver>& driver)
{
  static const bool init = [] {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();
    return true;
  }();
  (void)init;
  driver = std::make_shared<Jit::Driver>("jit_alloc_entry");
  auto fun = (*driver).operator()<Entry>(source, {}, Jit::CompilerOptions{true});
  auto ptr = fun.target<Entry*>();
  REQUIRE(ptr);
  return *ptr;
}
}

TEST_CASE("JIT'd code allocates with score's allocator", "[jit]")
{
  score::test::run_in_app([](const auto&) {
    std::shared_ptr<Jit::Driver> driver;
    Entry* entry = compile(driver);

    void* m = entry(0, nullptr);
    CHECK(owns(m));
    std::free(m);

    void* n = entry(1, nullptr);
    CHECK(owns(n));
    delete[] static_cast<char*>(n);

    // Blocks of the host, freed or grown by JIT'd code.
    entry(2, std::malloc(32));
    entry(3, new char[32]);
    auto* h = static_cast<char*>(std::malloc(16));
    std::memcpy(h, "host", 5);
    auto* g = static_cast<char*>(entry(4, h));
    REQUIRE(g);
    CHECK(owns(g));
    CHECK(std::strcmp(g, "host") == 0);
    std::free(g);

#if defined(_WIN32)
    auto* z = static_cast<unsigned char*>(entry(5, nullptr));
    REQUIRE(z);
    CHECK(owns(z));
    bool zero = true;
    for(int i = 64; i < 128; i++)
      zero = zero && z[i] == 0;
    CHECK(zero);
    std::free(z);

    CHECK(reinterpret_cast<std::size_t>(entry(6, nullptr)) >= 256);
#endif
  });
}
