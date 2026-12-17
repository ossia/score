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

extern "C" bool score_alloc_owns(const void* p) noexcept;
static bool owns(const void* p)
{
  return score_alloc_owns(p);
}

namespace
{
// No header: the JIT may run without an SDK.
constexpr const char* source = R"_(
using size_t = decltype(sizeof 0);
extern "C" {
void* malloc(size_t);
void* realloc(void*, size_t);
void free(void*);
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
  });
}
