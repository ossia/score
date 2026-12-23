// The allocator of the score executable (SCORE_ALLOCATOR=snmalloc).
//
// The C malloc family below serves only code linked into the executable: it
// is hidden, so shared libraries - libc itself, GPU drivers, JACK, PipeWire,
// system frameworks, plug-ins - keep the system malloc. A pointer this
// allocator does not own (strdup, getline, a driver's buffer, ...) is handed
// back to the system allocator by the secondary allocator below.
//
// operator new/delete:
// - Linux: hidden too. Built only into static, monolithic builds (static Qt,
//   static libc++/libstdc++, static plug-ins), so every C++ runtime and Qt
//   allocation site is in the executable. Plug-ins loaded with RTLD_DEEPBIND
//   keep their own.
// - macOS: exported. dyld binds every image's operator new/delete, libc++.dylib
//   and plug-ins included, to the main executable's definitions, so C++
//   allocations stay paired process-wide. snmalloc is also registered as a
//   malloc zone, so that the system's free(), realloc() and malloc_size()
//   accept this allocator's memory when a framework or a plug-in is handed it.
#include <cstddef>

#include <atomic>
#include <new>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <dlfcn.h>
#endif

#include "ScorePAL.hpp"

#define SNMALLOC_PROVIDE_OWN_CONFIG
#include <snmalloc/snmalloc_core.h>
#include <snmalloc/backend/globalconfig.h>

namespace score::alloc
{
// For tests: per thread, so that foreign frees on audio or GUI threads do not
// contend on a shared counter.
inline thread_local std::size_t t_forwarded_frees{0};

#if !defined(__APPLE__)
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
#endif
}

namespace snmalloc
{
struct ForwardToSystem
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
    if(!p)
      return;
    ++score::alloc::t_forwarded_frees;
#if defined(__APPLE__)
    if(malloc_zone_t* z = ::malloc_zone_from_ptr(p))
      ::malloc_zone_free(z, p);
#else
    score::alloc::system_function(score::alloc::g_system_free)(p);
#endif
  }

  SNMALLOC_SLOW_PATH static std::size_t alloc_size(const void* p)
  {
#if defined(__APPLE__)
    malloc_zone_t* z = ::malloc_zone_from_ptr(p);
    return z ? z->size(z, p) : 0;
#else
    return score::alloc::system_function(score::alloc::g_system_usable_size)(
        const_cast<void*>(p));
#endif
  }
};

using Config = StandardConfigClientMeta<NoClientMetaDataProvider, ForwardToSystem>;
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

#if defined(__APPLE__)
// The libmalloc functions that malloc.cc does not define: the system's would
// not know this allocator's memory.
extern "C" std::size_t malloc_size(const void* p)
{
  return snmalloc::libc::malloc_usable_size(p);
}
extern "C" void* reallocf(void* p, std::size_t n)
{
  void* q = snmalloc::libc::realloc(p, n);
  if(!q && n)
    snmalloc::libc::free(p);
  return q;
}
#endif

// <stdlib.h> and <new> may declare these with default visibility, which would
// win over -fvisibility=hidden: set it at the object level.
#if defined(__APPLE__)
#define SCORE_ALLOC_HIDE(s) __asm__(".private_extern _" #s);
// Exported, and kept under -dead_strip even though the executable itself
// may not reference them: other images bind to them.
#define SCORE_ALLOC_KEEP(s) __asm__(".no_dead_strip _" #s);
#else
#define SCORE_ALLOC_HIDE(s) __asm__(".hidden " #s);
#define SCORE_ALLOC_KEEP(s) SCORE_ALLOC_HIDE(s)
#endif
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
#if defined(__APPLE__)
SCORE_ALLOC_HIDE(malloc_size)
SCORE_ALLOC_HIDE(reallocf)
#else
SCORE_ALLOC_HIDE(__malloc_hook)
SCORE_ALLOC_HIDE(__free_hook)
SCORE_ALLOC_HIDE(__realloc_hook)
SCORE_ALLOC_HIDE(__memalign_hook)
#endif
SCORE_ALLOC_KEEP(_Znwm)
SCORE_ALLOC_KEEP(_Znam)
SCORE_ALLOC_KEEP(_ZnwmRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZnamRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZnwmSt11align_val_t)
SCORE_ALLOC_KEEP(_ZnamSt11align_val_t)
SCORE_ALLOC_KEEP(_ZnwmSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZnamSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZdlPv)
SCORE_ALLOC_KEEP(_ZdaPv)
SCORE_ALLOC_KEEP(_ZdlPvm)
SCORE_ALLOC_KEEP(_ZdaPvm)
SCORE_ALLOC_KEEP(_ZdlPvRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZdaPvRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZdlPvSt11align_val_t)
SCORE_ALLOC_KEEP(_ZdaPvSt11align_val_t)
SCORE_ALLOC_KEEP(_ZdlPvmSt11align_val_t)
SCORE_ALLOC_KEEP(_ZdaPvmSt11align_val_t)
SCORE_ALLOC_KEEP(_ZdlPvSt11align_val_tRKSt9nothrow_t)
SCORE_ALLOC_KEEP(_ZdaPvSt11align_val_tRKSt9nothrow_t)

#if defined(__APPLE__)
namespace
{
// A malloc zone over snmalloc. libmalloc asks each registered zone's size()
// about a pointer the default zone does not know, so the system free(),
// realloc() and malloc_size() of an image that is not the executable accept
// memory allocated here: NSData freeWhenDone, kCFAllocatorMalloc, getline,
// or a plug-in whose own operator delete calls free().
//
// libmalloc asks with any pointer, not only heap ones: CoreFoundation calls
// malloc_size() on addresses beyond those snmalloc's pagemap covers. The zone
// is registered while snmalloc initialises: until it has, nothing is owned.
bool owned_here(const void* p) noexcept
{
  return snmalloc::Config::is_initialised()
         && (snmalloc::address_cast(p) >> snmalloc::Aal::address_bits) == 0
         && snmalloc::is_owned(const_cast<void*>(p));
}
// As libmalloc's zones: the size of a block that starts at p, 0 for any other
// address, an interior pointer included.
std::size_t zone_size(malloc_zone_t*, const void* p)
{
  if(!owned_here(p))
    return 0;
  void* q = const_cast<void*>(p);
  if(snmalloc::external_pointer<snmalloc::Start>(q) != q)
    return 0;
  return snmalloc::libc::malloc_usable_size(p);
}
void* zone_malloc(malloc_zone_t*, std::size_t n)
{
  return snmalloc::libc::malloc(n);
}
void* zone_calloc(malloc_zone_t*, std::size_t a, std::size_t b)
{
  return snmalloc::libc::calloc(a, b);
}
void* zone_valloc(malloc_zone_t*, std::size_t n)
{
  return snmalloc::libc::memalign(snmalloc::OS_PAGE_SIZE, n);
}
void zone_free(malloc_zone_t*, void* p)
{
  snmalloc::libc::free(p);
}
void zone_free_definite_size(malloc_zone_t*, void* p, std::size_t)
{
  snmalloc::libc::free(p);
}
void* zone_realloc(malloc_zone_t*, void* p, std::size_t n)
{
  return snmalloc::libc::realloc(p, n);
}
void* zone_memalign(malloc_zone_t*, std::size_t a, std::size_t n)
{
  return snmalloc::libc::memalign(a, n);
}
void zone_destroy(malloc_zone_t*) { }
unsigned zone_batch_malloc(malloc_zone_t*, std::size_t n, void** r, unsigned count)
{
  unsigned i = 0;
  for(; i < count; i++)
    if(!(r[i] = snmalloc::libc::malloc(n)))
      break;
  return i;
}
void zone_batch_free(malloc_zone_t*, void** p, unsigned count)
{
  for(unsigned i = 0; i < count; i++)
    snmalloc::libc::free(p[i]);
}
std::size_t zone_pressure_relief(malloc_zone_t*, std::size_t)
{
  return 0;
}
boolean_t zone_claimed_address(malloc_zone_t*, void* p)
{
  return owned_here(p);
}

// Memory tools (leaks, heap, Instruments) see no allocations in this zone.
kern_return_t zone_enumerator(
    task_t, void*, unsigned, vm_address_t, memory_reader_t, vm_range_recorder_t)
{
  return KERN_SUCCESS;
}
std::size_t zone_good_size(malloc_zone_t*, std::size_t n)
{
  return snmalloc::round_size(n);
}
boolean_t zone_check(malloc_zone_t*)
{
  return true;
}
void zone_print(malloc_zone_t*, boolean_t) { }
void zone_log(malloc_zone_t*, void*) { }
// Called around fork() for every registered zone.
void zone_force_lock(malloc_zone_t*) { }
void zone_force_unlock(malloc_zone_t*) { }
void zone_reinit_lock(malloc_zone_t*) { }
void zone_statistics(malloc_zone_t*, malloc_statistics_t* s)
{
  *s = {};
}
boolean_t zone_locked(malloc_zone_t*)
{
  return false;
}

malloc_introspection_t g_zone_introspection = [] {
  malloc_introspection_t z{};
  z.enumerator = zone_enumerator;
  z.good_size = zone_good_size;
  z.check = zone_check;
  z.print = zone_print;
  z.log = zone_log;
  z.force_lock = zone_force_lock;
  z.force_unlock = zone_force_unlock;
  z.statistics = zone_statistics;
  z.zone_locked = zone_locked;
  z.reinit_lock = zone_reinit_lock;
  return z;
}();

malloc_zone_t g_zone = [] {
  malloc_zone_t z{};
  z.size = zone_size;
  z.malloc = zone_malloc;
  z.calloc = zone_calloc;
  z.valloc = zone_valloc;
  z.free = zone_free;
  z.realloc = zone_realloc;
  z.destroy = zone_destroy;
  z.zone_name = "score";
  z.batch_malloc = zone_batch_malloc;
  z.batch_free = zone_batch_free;
  z.introspect = &g_zone_introspection;
  // Up to claimed_address: libmalloc reads no later field of a zone this old.
  z.version = 10;
  z.memalign = zone_memalign;
  z.free_definite_size = zone_free_definite_size;
  z.pressure_relief = zone_pressure_relief;
  z.claimed_address = zone_claimed_address;
  return z;
}();
}
#endif

// For tests linked with this allocator; hidden, like the C functions above.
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
// allocates first: the system's free(), realloc() and malloc_size() must
// accept every block it ever returns (macOS), and foreign frees are forwarded
// to the process's free() (Linux).
void snmalloc::ForwardToSystem::initialize()
{
#if defined(__APPLE__)
  ::malloc_zone_register(&g_zone);
#else
  score::alloc::resolve_system_allocator();
#endif
}

// Initialise before other initialisers of the executable run.
static void score_alloc_preinit()
{
  snmalloc::Config::ensure_init();
}
#if defined(__APPLE__)
// Mach-O has no .preinit_array, and the priority does not order initialisers
// across objects: an initialiser of an object linked earlier may allocate
// first. That allocation initialises snmalloc, which registers the zone.
__attribute__((constructor(101))) static void score_alloc_init()
{
  score_alloc_preinit();
}
#else
__attribute__((section(".preinit_array"), used)) static void (*score_alloc_preinit_p)()
    = &score_alloc_preinit;
#endif
