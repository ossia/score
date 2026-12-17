// The allocator of the score executable (SCORE_ALLOCATOR=snmalloc).
//
// It serves only code linked into the executable: every malloc-family and
// operator new/delete definition below is hidden, so shared libraries -
// libc itself, GPU drivers, JACK, PipeWire, plug-ins loaded with
// RTLD_DEEPBIND - keep binding to the system allocator. A pointer this
// allocator does not own (strdup, getline, a driver's buffer, ...) is
// handed back to the system allocator by the secondary allocator below.
//
// Built only into static, monolithic Linux builds (static Qt, static libc++,
// static plug-ins): a shared libstdc++/libc++ would grow buffers allocated
// here with its own operator new.
#include <cstddef>

#include <atomic>

#include <dlfcn.h>

#include "ScorePAL.hpp"

#define SNMALLOC_PROVIDE_OWN_CONFIG
#include <snmalloc/snmalloc_core.h>
#include <snmalloc/backend/globalconfig.h>

namespace score::alloc
{
// For tests: per thread, so that foreign frees on audio or GUI threads do not
// contend on a shared counter.
inline thread_local std::size_t t_forwarded_frees{0};

// The process's free() and malloc_usable_size(): glibc's, or those of an
// allocator preloaded in front of it (LD_PRELOAD=libjemalloc.so), which then
// also serves libc's strdup, getline, ... Looked up by name in the global
// scope, which does not contain this executable's hidden definitions.
inline std::atomic<void (*)(void*)> g_system_free{nullptr};
inline std::atomic<std::size_t (*)(void*)> g_system_usable_size{nullptr};

inline void resolve_system_allocator() noexcept
{
  g_system_free.store(
      reinterpret_cast<void (*)(void*)>(::dlsym(RTLD_DEFAULT, "free")),
      std::memory_order_release);
  g_system_usable_size.store(
      reinterpret_cast<std::size_t (*)(void*)>(::dlsym(RTLD_DEFAULT, "malloc_usable_size")),
      std::memory_order_release);
}
template <typename F>
inline F system_function(std::atomic<F>& f) noexcept
{
  F fun = f.load(std::memory_order_acquire);
  if(!fun) [[unlikely]]
  {
    resolve_system_allocator();
    fun = f.load(std::memory_order_acquire);
    if(!fun)
      __builtin_trap();
  }
  return fun;
}
}

namespace snmalloc
{
struct ForwardToGlibc
{
  static constexpr bool pass_through = false;

  // Called once, by snmalloc's initialisation, before it hands out memory.
  static void initialize();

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
      score::alloc::system_function(score::alloc::g_system_free)(p);
    }
  }

  SNMALLOC_SLOW_PATH static std::size_t alloc_size(const void* p)
  {
    return score::alloc::system_function(score::alloc::g_system_usable_size)(
        const_cast<void*>(p));
  }
};

using Config = StandardConfigClientMeta<NoClientMetaDataProvider, ForwardToGlibc>;
}

#include <snmalloc/snmalloc.h>

#include <snmalloc/override/malloc.cc>
#include <snmalloc/override/new.cc>

// snmalloc's new.cc does not define these two.
void operator delete(void* p, std::align_val_t a, const std::nothrow_t&) noexcept
{
  ::operator delete(p, a);
}
void operator delete[](void* p, std::align_val_t a, const std::nothrow_t&) noexcept
{
  ::operator delete[](p, a);
}

// <new> declares the replaceable functions with default visibility, which
// would win over -fvisibility=hidden; hide them, and everything else
// malloc.cc defines, at the object level.
#define SCORE_ALLOC_HIDE(s) __asm__(".hidden " #s);
SCORE_ALLOC_HIDE(malloc)
SCORE_ALLOC_HIDE(free)
SCORE_ALLOC_HIDE(calloc)
SCORE_ALLOC_HIDE(realloc)
SCORE_ALLOC_HIDE(reallocarray)
SCORE_ALLOC_HIDE(reallocarr)
SCORE_ALLOC_HIDE(memalign)
SCORE_ALLOC_HIDE(aligned_alloc)
SCORE_ALLOC_HIDE(posix_memalign)
SCORE_ALLOC_HIDE(valloc)
SCORE_ALLOC_HIDE(pvalloc)
SCORE_ALLOC_HIDE(malloc_usable_size)
SCORE_ALLOC_HIDE(malloc_good_size)
SCORE_ALLOC_HIDE(free_sized)
SCORE_ALLOC_HIDE(free_aligned_sized)
SCORE_ALLOC_HIDE(cfree)
SCORE_ALLOC_HIDE(__malloc_end_pointer)
SCORE_ALLOC_HIDE(__malloc_hook)
SCORE_ALLOC_HIDE(__free_hook)
SCORE_ALLOC_HIDE(__realloc_hook)
SCORE_ALLOC_HIDE(__memalign_hook)
SCORE_ALLOC_HIDE(_Znwm)
SCORE_ALLOC_HIDE(_Znam)
SCORE_ALLOC_HIDE(_ZnwmRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZnamRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZnwmSt11align_val_t)
SCORE_ALLOC_HIDE(_ZnamSt11align_val_t)
SCORE_ALLOC_HIDE(_ZnwmSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZnamSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZdlPv)
SCORE_ALLOC_HIDE(_ZdaPv)
SCORE_ALLOC_HIDE(_ZdlPvm)
SCORE_ALLOC_HIDE(_ZdaPvm)
SCORE_ALLOC_HIDE(_ZdlPvRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZdaPvRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZdlPvSt11align_val_t)
SCORE_ALLOC_HIDE(_ZdaPvSt11align_val_t)
SCORE_ALLOC_HIDE(_ZdlPvmSt11align_val_t)
SCORE_ALLOC_HIDE(_ZdaPvmSt11align_val_t)
SCORE_ALLOC_HIDE(_ZdlPvSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_HIDE(_ZdaPvSt11align_val_tRKSt9nothrow_t)

// For tests linked with this allocator; hidden, like everything above.
extern "C" __attribute__((visibility("hidden"))) bool
score_alloc_owns(const void* p) noexcept
{
  return snmalloc::is_owned(const_cast<void*>(p));
}

struct score_alloc_statistics_t
{
  std::size_t forwarded_frees; // on the calling thread
  std::size_t released_to_os;
  std::size_t kept_on_realtime_thread;
  std::size_t kept_after_refusal;
};
extern "C" __attribute__((visibility("hidden"))) score_alloc_statistics_t
score_alloc_statistics() noexcept
{
  using namespace score::alloc;
  return {
      t_forwarded_frees,
      g_released_to_os.load(std::memory_order_relaxed),
      g_kept_on_realtime_thread.load(std::memory_order_relaxed),
      g_kept_after_refusal.load(std::memory_order_relaxed)};
}

// Before snmalloc hands out its first block, whichever thread or initialiser
// allocates first: foreign frees are forwarded to the process's free().
void snmalloc::ForwardToGlibc::initialize()
{
  score::alloc::resolve_system_allocator();
}

// Initialise before any other constructor runs, so that a free() of a
// foreign pointer from an early initialiser is already forwarded.
static void score_alloc_preinit()
{
  snmalloc::Config::ensure_init();
}
__attribute__((section(".preinit_array"), used)) static void (*score_alloc_preinit_p)()
    = &score_alloc_preinit;
