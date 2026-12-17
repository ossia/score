// score_alloc.dll: the allocator of score on Windows (SCORE_ALLOCATOR=snmalloc,
// llvm-mingw, UCRT). One snmalloc heap for score.exe, the SDK's libc++.dll and
// binary add-ons.
//
// Exports (score_alloc.def)
//  - the 20 replaceable operator new/delete signatures, under their Itanium
//    names: the SDK's libc++.dll is built without them and its exports of the
//    same names are PE forwarders to this DLL, so every module that links
//    libc++.dll allocates here;
//  - a prefixed C API (score/tools/AllocatorABIWindows.hpp), onto which score_alloc_shim.cpp maps a
//    module's own malloc/free/...
//
// Pointers snmalloc does not own (UCRT _fullpath(NULL), memory of DLLs
// without the shim) are handed to UCRT by the secondary allocator.
#define SCORE_ALLOC_BUILDING 1
#include <score/tools/AllocatorABIWindows.hpp>

#include "ScorePAL.hpp"

#define SNMALLOC_PROVIDE_OWN_CONFIG
#include <snmalloc/backend/globalconfig.h>
#include <snmalloc/snmalloc_core.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <new>

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace score::alloc
{
// For tests, per thread: no shared counter on every foreign free.
inline thread_local std::size_t t_forwarded_frees{0};
inline thread_local std::size_t t_forwarded_sizes{0};
}

namespace snmalloc
{
// Foreign pointers go back to the UCRT heap. The calls below bind to UCRT's
// imports (api-ms-win-crt-heap-l1-1-0.dll): this DLL never defines the
// unprefixed malloc family itself.
struct UcrtForwardSecondary
{
  static constexpr inline bool pass_through = false;
  SNMALLOC_FAST_PATH static void initialize() { }
  template <class SizeAlign>
  SNMALLOC_FAST_PATH static void* allocate(SizeAlign&&)
  {
    return nullptr;
  }
  SNMALLOC_SLOW_PATH static void deallocate(void* p)
  {
    if(p)
    {
      ++score::alloc::t_forwarded_frees;
      ::free(p);
    }
  }
  SNMALLOC_SLOW_PATH static size_t alloc_size(const void* p)
  {
    ++score::alloc::t_forwarded_sizes;
    return ::_msize(const_cast<void*>(p));
  }
};
using Config
    = StandardConfigClientMeta<NoClientMetaDataProvider, UcrtForwardSecondary>;
}

#include <snmalloc/snmalloc.h>

namespace
{
// Every entry point may get a foreign pointer before this DLL allocated
// anything (an UCRT block handed to score_alloc_free by a C client): the
// pagemap must be set up before it is read.
SNMALLOC_FAST_PATH_INLINE void ready() noexcept
{
  snmalloc::Config::ensure_init();
}

// Any pointer, including addresses beyond those the pagemap covers.
inline bool owned(const void* p) noexcept
{
  if(!p)
    return false;
  ready();
  return (snmalloc::address_cast(p) >> snmalloc::Aal::address_bits) == 0
         && snmalloc::is_owned(const_cast<void*>(p));
}

inline bool is_pow2(size_t a) noexcept
{
  return a != 0 && (a & (a - 1)) == 0;
}

// score_alloc.dll must not import libc++.dll: libc++.dll imports operator
// new/delete from here, and a static import cycle would let libc++.dll's
// DllMain (iostreams, locale) allocate before this DLL's own initialisation.
// The two C++-runtime services operator new needs on failure -- the current
// new_handler and throwing std::bad_alloc -- are looked up in libc++.dll at
// that point, which is necessarily loaded by then. This DLL is built with
// -fno-exceptions -funwind-tables: its frames carry .pdata, so the exception
// thrown by libc++.dll unwinds through them to the caller.
using new_handler_fn = void (*)();
std::atomic<new_handler_fn (*)()> g_get_new_handler{nullptr};
std::atomic<void (*)()> g_throw_bad_alloc{nullptr};

HMODULE cxx_runtime() noexcept
{
  return GetModuleHandleW(L"libc++.dll");
}

new_handler_fn current_new_handler() noexcept
{
  auto get = g_get_new_handler.load(std::memory_order_acquire);
  if(!get)
  {
    if(HMODULE m = cxx_runtime())
      get = reinterpret_cast<new_handler_fn (*)()>(
          reinterpret_cast<void*>(GetProcAddress(m, "_ZSt15get_new_handlerv")));
    if(!get)
      return nullptr;
    g_get_new_handler.store(get, std::memory_order_release);
  }
  return get();
}

[[noreturn]] void throw_bad_alloc()
{
  auto thr = g_throw_bad_alloc.load(std::memory_order_acquire);
  if(!thr)
  {
    if(HMODULE m = cxx_runtime())
      thr = reinterpret_cast<void (*)()>(
          reinterpret_cast<void*>(GetProcAddress(m, "_ZSt17__throw_bad_allocv")));
    if(thr)
      g_throw_bad_alloc.store(thr, std::memory_order_release);
  }
  if(thr)
    thr();
  std::abort();
}

// [new.delete.single]/3: loop calling the new_handler until success or throw.
void* cxx_alloc(size_t size, size_t align)
{
  const size_t sz = align > 1 ? snmalloc::aligned_size(align, size) : size;
  for(;;)
  {
    if(void* p = snmalloc::alloc(sz))
      return p;
    new_handler_fn nh = current_new_handler();
    if(!nh)
      throw_bad_alloc();
    nh();
  }
}

// [new.delete.single]/7 wants "calls operator new(size), returns nullptr if it
// throws". Without a personality routine this DLL cannot catch, so a
// new_handler that throws would propagate out of the nothrow form: the SDK's
// libc++.dll keeps its own nothrow operator new (libc++abi's try/catch around
// the throwing one, which it forwards here) and does not forward these. They
// are exact when no new_handler is installed, or when it does not throw.
void* cxx_alloc_nothrow(size_t size, size_t align) noexcept
{
  const size_t sz = align > 1 ? snmalloc::aligned_size(align, size) : size;
  for(;;)
  {
    if(void* p = snmalloc::alloc(sz))
      return p;
    new_handler_fn nh = current_new_handler();
    if(!nh)
      return nullptr;
    nh();
  }
}

inline void cxx_free(void* p) noexcept
{
  if(p)
  {
    ready();
    snmalloc::dealloc(p); // foreign -> UcrtForwardSecondary::deallocate
  }
}

// A foreign aligned operator new block comes from stock libc++abi's aligned
// new, i.e. UCRT _aligned_malloc: it goes back to _aligned_free.
inline void cxx_free_aligned(void* p) noexcept
{
  if(!p)
    return;
  if(!owned(p))
  {
    ++score::alloc::t_forwarded_frees;
    ::_aligned_free(p);
    return;
  }
  snmalloc::dealloc(p);
}
}

// ---- operator new / delete: the 20 replaceable signatures of [new.delete] ----
// (snmalloc's own override/new.cc lacks the two align_val_t + nothrow_t
// deletes; libc++abi defines them, so they must exist once libc++abi's are off.)
// Exported through score_alloc.def: libc++ <new> declares these without
// dllexport, and a redeclaration cannot add it.
#define SA_EXPORT

SA_EXPORT void* operator new(size_t n) { return cxx_alloc(n, 1); }
SA_EXPORT void* operator new[](size_t n) { return cxx_alloc(n, 1); }
SA_EXPORT void* operator new(size_t n, const std::nothrow_t&) noexcept
{
  return cxx_alloc_nothrow(n, 1);
}
SA_EXPORT void* operator new[](size_t n, const std::nothrow_t&) noexcept
{
  return cxx_alloc_nothrow(n, 1);
}
SA_EXPORT void* operator new(size_t n, std::align_val_t a)
{
  return cxx_alloc(n, size_t(a));
}
SA_EXPORT void* operator new[](size_t n, std::align_val_t a)
{
  return cxx_alloc(n, size_t(a));
}
SA_EXPORT void*
operator new(size_t n, std::align_val_t a, const std::nothrow_t&) noexcept
{
  return cxx_alloc_nothrow(n, size_t(a));
}
SA_EXPORT void*
operator new[](size_t n, std::align_val_t a, const std::nothrow_t&) noexcept
{
  return cxx_alloc_nothrow(n, size_t(a));
}

SA_EXPORT void operator delete(void* p) noexcept { cxx_free(p); }
SA_EXPORT void operator delete[](void* p) noexcept { cxx_free(p); }
SA_EXPORT void operator delete(void* p, size_t) noexcept { cxx_free(p); }
SA_EXPORT void operator delete[](void* p, size_t) noexcept { cxx_free(p); }
SA_EXPORT void operator delete(void* p, const std::nothrow_t&) noexcept
{
  cxx_free(p);
}
SA_EXPORT void operator delete[](void* p, const std::nothrow_t&) noexcept
{
  cxx_free(p);
}
SA_EXPORT void operator delete(void* p, std::align_val_t) noexcept { cxx_free_aligned(p); }
SA_EXPORT void operator delete[](void* p, std::align_val_t) noexcept
{
  cxx_free_aligned(p);
}
SA_EXPORT void operator delete(void* p, size_t, std::align_val_t) noexcept
{
  cxx_free_aligned(p);
}
SA_EXPORT void operator delete[](void* p, size_t, std::align_val_t) noexcept
{
  cxx_free_aligned(p);
}
SA_EXPORT void
operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
  cxx_free_aligned(p);
}
SA_EXPORT void
operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
  cxx_free_aligned(p);
}

// ---- C API ----
namespace
{
// Bytes past the block's request up to its usable size are zero after any
// recalloc: _msize is the usable size here, and a later recalloc that grows
// within it zeroes only from there (UCRT zeroes from the previous request).
void zero_tail(void* r, size_t kept, size_t total) noexcept
{
  const size_t usable = snmalloc::libc::malloc_usable_size(r);
  const size_t from = kept < total ? kept : total;
  if(usable > from)
    std::memset(static_cast<char*>(r) + from, 0, usable - from);
}

bool mul_overflows(size_t n, size_t size, size_t& total) noexcept
{
  if(size && n > SIZE_MAX / size)
  {
    errno = ENOMEM;
    return true;
  }
  total = n * size;
  return false;
}
}

extern "C" {
SCORE_ALLOC_API void* score_alloc_malloc(size_t size)
{
  return snmalloc::libc::malloc(size);
}

SCORE_ALLOC_API void* score_alloc_calloc(size_t n, size_t size)
{
  return snmalloc::libc::calloc(n, size);
}

SCORE_ALLOC_API void* score_alloc_realloc(void* p, size_t size)
{
  // Foreign p: snmalloc sizes it with UCRT _msize, copies, frees it via UCRT.
  ready();
  return snmalloc::libc::realloc(p, size);
}

SCORE_ALLOC_API void score_alloc_free(void* p)
{
  if(!p)
    return;
  ready();
  snmalloc::libc::free(p);
}

SCORE_ALLOC_API size_t score_alloc_msize(void* p)
{
  if(!p)
  {
    errno = EINVAL;
    return size_t(-1); // UCRT _msize(NULL) contract
  }
  ready();
  return snmalloc::libc::malloc_usable_size(p);
}

SCORE_ALLOC_API void* score_alloc_recalloc(void* p, size_t n, size_t size)
{
  if(p && !owned(p))
    return ::_recalloc(p, n, size);
  size_t total{};
  if(mul_overflows(n, size, total))
    return nullptr;
  const size_t old = p ? snmalloc::libc::malloc_usable_size(p) : 0;
  void* r = score_alloc_realloc(p, total);
  if(r)
    zero_tail(r, old, total);
  return r;
}

SCORE_ALLOC_API void* score_alloc_expand(void* p, size_t size)
{
  if(!p)
  {
    errno = EINVAL;
    return nullptr;
  }
  if(!owned(p))
    return ::_expand(p, size);
  if(size <= snmalloc::libc::malloc_usable_size(p))
    return p;
  errno = ENOMEM;
  return nullptr;
}

SCORE_ALLOC_API void* score_alloc_aligned_malloc(size_t size, size_t align)
{
  if(!is_pow2(align))
  {
    errno = EINVAL;
    return nullptr;
  }
  return snmalloc::alloc_aligned(align, size);
}

SCORE_ALLOC_API void* score_alloc_aligned_realloc(void* p, size_t size, size_t align)
{
  if(p && !owned(p))
    return ::_aligned_realloc(p, size, align);
  if(!is_pow2(align))
  {
    errno = EINVAL;
    return nullptr;
  }
  if(!p)
    return score_alloc_aligned_malloc(size, align);
  if(size == 0)
  {
    score_alloc_aligned_free(p);
    return nullptr;
  }
  const size_t usable = snmalloc::libc::malloc_usable_size(p);
  if(size <= usable && (reinterpret_cast<uintptr_t>(p) & (align - 1)) == 0)
    return p;
  void* r = score_alloc_aligned_malloc(size, align);
  if(r)
  {
    std::memcpy(r, p, size < usable ? size : usable);
    score_alloc_aligned_free(p);
  }
  return r;
}

SCORE_ALLOC_API void*
score_alloc_aligned_recalloc(void* p, size_t n, size_t size, size_t align)
{
  if(p && !owned(p))
    return ::_aligned_recalloc(p, n, size, align);
  if(!is_pow2(align))
  {
    errno = EINVAL;
    return nullptr;
  }
  size_t total{};
  if(mul_overflows(n, size, total))
    return nullptr;
  const size_t old = p ? snmalloc::libc::malloc_usable_size(p) : 0;
  void* r = score_alloc_aligned_realloc(p, total, align);
  if(r)
    zero_tail(r, old, total);
  return r;
}

SCORE_ALLOC_API void score_alloc_aligned_free(void* p)
{
  cxx_free_aligned(p);
}

SCORE_ALLOC_API size_t score_alloc_aligned_msize(void* p, size_t align, size_t offset)
{
  if(p && !owned(p))
    return ::_aligned_msize(p, align, offset);
  if(!p || !is_pow2(align))
  {
    errno = EINVAL;
    return size_t(-1);
  }
  return snmalloc::libc::malloc_usable_size(p);
}

// Blocks whose user pointer is aligned at an offset stay UCRT's, with UCRT's
// header: _aligned_free, _aligned_msize and the offset reallocators forward
// them. A block of score_alloc_aligned_malloc (offset 0) moves to UCRT when
// reallocated at a nonzero offset.
SCORE_ALLOC_API void*
score_alloc_aligned_offset_malloc(size_t size, size_t align, size_t offset)
{
  return ::_aligned_offset_malloc(size, align, offset);
}

SCORE_ALLOC_API void*
score_alloc_aligned_offset_realloc(void* p, size_t size, size_t align, size_t offset)
{
  if(!p || !owned(p))
    return ::_aligned_offset_realloc(p, size, align, offset);
  if(offset == 0)
    return score_alloc_aligned_realloc(p, size, align);
  if(size == 0)
  {
    score_alloc_aligned_free(p);
    return nullptr;
  }
  void* r = ::_aligned_offset_malloc(size, align, offset);
  if(r)
  {
    const size_t usable = snmalloc::libc::malloc_usable_size(p);
    std::memcpy(r, p, size < usable ? size : usable);
    score_alloc_aligned_free(p);
  }
  return r;
}

SCORE_ALLOC_API void* score_alloc_aligned_offset_recalloc(
    void* p, size_t n, size_t size, size_t align, size_t offset)
{
  if(!p || !owned(p))
    return ::_aligned_offset_recalloc(p, n, size, align, offset);
  if(offset == 0)
    return score_alloc_aligned_recalloc(p, n, size, align);
  size_t total{};
  if(mul_overflows(n, size, total))
    return nullptr;
  void* r = ::_aligned_offset_recalloc(nullptr, n, size, align, offset);
  if(r || total == 0)
  {
    const size_t usable = snmalloc::libc::malloc_usable_size(p);
    if(r)
      std::memcpy(r, p, total < usable ? total : usable);
    score_alloc_aligned_free(p);
  }
  return r;
}

SCORE_ALLOC_API int score_alloc_owns(const void* p)
{
  return owned(p) ? 1 : 0;
}

SCORE_ALLOC_API score_alloc_statistics_t score_alloc_statistics(void)
{
  using namespace score::alloc;
  return {
      t_forwarded_frees,
      t_forwarded_sizes,
      g_kept_committed.load(std::memory_order_relaxed)};
}

SCORE_ALLOC_API const score_alloc_table* score_alloc_get_table(void)
{
  static constexpr score_alloc_table table{
      SCORE_ALLOC_TABLE_VERSION,  sizeof(score_alloc_table),
      &score_alloc_malloc,        &score_alloc_calloc,
      &score_alloc_realloc,       &score_alloc_free,
      &score_alloc_msize,         &score_alloc_recalloc,
      &score_alloc_expand,        &score_alloc_aligned_malloc,
      &score_alloc_aligned_realloc, &score_alloc_aligned_recalloc,
      &score_alloc_aligned_free,  &score_alloc_aligned_msize,
      &score_alloc_owns,          &score_alloc_aligned_offset_malloc,
      &score_alloc_aligned_offset_realloc, &score_alloc_aligned_offset_recalloc};
  return &table;
}
}
