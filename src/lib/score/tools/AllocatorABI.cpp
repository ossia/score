#include "AllocatorABI.hpp"

// Linux only for now: macOS and Windows get their own allocator plan.
#if defined(__linux__) && defined(__GLIBC__)

#include <cstdlib>
#include <new>

#if __has_include(<malloc.h>)
#include <malloc.h>
#endif

// glibc >= 2.43; resolved at load time, absent on older systems.
extern "C" void free_sized(void*, size_t) noexcept __attribute__((weak));
extern "C" void free_aligned_sized(void*, size_t, size_t) noexcept __attribute__((weak));

namespace
{
using std::size_t;
using al = std::align_val_t;
const std::nothrow_t& nt(const void* p) noexcept
{
  return *static_cast<const std::nothrow_t*>(p);
}
void sized_free(void* p, size_t n) noexcept
{
  if(&::free_sized)
    ::free_sized(p, n);
  else
    std::free(p);
}
void aligned_sized_free(void* p, size_t a, size_t n) noexcept
{
  if(&::free_aligned_sized)
    ::free_aligned_sized(p, a, n);
  else
    std::free(p);
}
}

// The function pointers bind at link time: in a SCORE_ALLOCATOR=snmalloc
// executable they are its hidden allocator, otherwise the system's.
extern "C" const score_alloc_table_v1 score_alloc_v1 = {
    sizeof(score_alloc_table_v1),

    &std::malloc,
    &std::free,
    &std::calloc,
    &std::realloc,
    &::reallocarray,
    &::aligned_alloc,
    &::posix_memalign,
    &::memalign,
    &::valloc,
    &::pvalloc,
    &::malloc_usable_size,
    &sized_free,
    &aligned_sized_free,

    [](size_t n) { return ::operator new(n); },
    [](size_t n) { return ::operator new[](n); },
    [](size_t n, const void* t) { return ::operator new(n, nt(t)); },
    [](size_t n, const void* t) { return ::operator new[](n, nt(t)); },
    [](size_t n, size_t a) { return ::operator new(n, al(a)); },
    [](size_t n, size_t a) { return ::operator new[](n, al(a)); },
    [](size_t n, size_t a, const void* t) { return ::operator new(n, al(a), nt(t)); },
    [](size_t n, size_t a, const void* t) { return ::operator new[](n, al(a), nt(t)); },
    [](void* p) { ::operator delete(p); },
    [](void* p) { ::operator delete[](p); },
    [](void* p, size_t n) { ::operator delete(p, n); },
    [](void* p, size_t n) { ::operator delete[](p, n); },
    [](void* p, const void* t) { ::operator delete(p, nt(t)); },
    [](void* p, const void* t) { ::operator delete[](p, nt(t)); },
    [](void* p, size_t a) { ::operator delete(p, al(a)); },
    [](void* p, size_t a) { ::operator delete[](p, al(a)); },
    [](void* p, size_t n, size_t a) { ::operator delete(p, n, al(a)); },
    [](void* p, size_t n, size_t a) { ::operator delete[](p, n, al(a)); },
    [](void* p, size_t a, const void* t) { ::operator delete(p, al(a), nt(t)); },
    [](void* p, size_t a, const void* t) { ::operator delete[](p, al(a), nt(t)); },
};
#endif
