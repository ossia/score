#pragma once
// snmalloc platform layer for score: as upstream, except that freed ranges
// are not handed back to the kernel when that would cost a real-time thread a
// syscall it does not need, or (Linux) when the kernel refuses it anyway.
//
// Releasing a range (madvise MADV_FREE on Linux, MADV_FREE_REUSABLE on macOS)
// runs on the thread that owns it, which can be an audio thread. With
// transparent huge pages off it measured ~0.1-0.8 ms per call on Linux. It is
// skipped:
// - on real-time threads, whatever created them: SCHED_FIFO / SCHED_RR, with
//   or without SCHED_RESET_ON_FORK (JACK, PipeWire through rtkit, score's own
//   audio threads) and, on macOS, time-constraint
//   threads (CoreAudio's I/O thread);
// - on Linux, once the kernel answered EINVAL: the range is locked (score's
//   "lock memory" setting, mlockall(MCL_FUTURE)), so the call can never
//   succeed. Every 256th skipped call retries, in case memory was unlocked.
//
// Only the release is skipped. On macOS a range that was released must be
// taken back with MADV_FREE_REUSE before it is written again, or the kernel
// may discard what is written, so notify_using stays as upstream there.
//
// Windows: freed ranges are never decommitted. Upstream's MEM_DECOMMIT cost
// 1.77 M page faults per 10 s of a mixed workload and ~220 us per 4 MiB free,
// on any thread; kept committed, a 4 MiB free takes 0.2 us. The process's
// commit charge stays at its peak.
// snmalloc's PAL headers call abort() without including <cstdlib>.
#include <cstdlib>

#include <snmalloc/aal/aal.h>
#include <snmalloc/mitigations/mitigations_all.h>

#if defined(_WIN32)
#include <snmalloc/pal/pal_windows.h>

#include <cstring>
#elif defined(__APPLE__)
#include <snmalloc/pal/pal_apple.h>

#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#else
#include <snmalloc/pal/pal_linux.h>

#include <sched.h>
#include <sys/mman.h>
#endif

#include <atomic>
#include <cerrno>
#include <cstddef>

namespace score::alloc
{
inline std::atomic<bool> g_kernel_refuses_madvise{false};
inline std::atomic<unsigned> g_skipped_since_refusal{0};

// Read by tests (score_alloc_statistics in ScoreAllocator.cpp).
inline std::atomic<std::size_t> g_released_to_os{0};
inline std::atomic<std::size_t> g_kept_on_realtime_thread{0};
inline std::atomic<std::size_t> g_kept_after_refusal{0};
inline std::atomic<std::size_t> g_kept_committed{0};

#if !defined(_WIN32)
// The kernel reports SCHED_RESET_ON_FORK or'ed into the policy.
constexpr bool is_realtime_policy(int policy) noexcept
{
#if defined(SCHED_RESET_ON_FORK)
  policy &= ~SCHED_RESET_ON_FORK;
#endif
  return policy == SCHED_FIFO || policy == SCHED_RR;
}

inline bool current_thread_is_realtime() noexcept
{
#if defined(__APPLE__)
  int policy{};
  sched_param param{};
  if(::pthread_getschedparam(::pthread_self(), &policy, &param) == 0
     && is_realtime_policy(policy))
    return true;

  // pthread_mach_thread_np does not take a port reference.
  thread_time_constraint_policy_data_t tc{};
  mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
  boolean_t get_default = false;
  if(::thread_policy_get(
         ::pthread_mach_thread_np(::pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
         reinterpret_cast<thread_policy_t>(&tc), &count, &get_default)
     != KERN_SUCCESS)
    return false;
  return !get_default;
#else
  return is_realtime_policy(::sched_getscheduler(0));
#endif
}
#endif
}

namespace snmalloc
{
#if defined(_WIN32)
class PALWindowsScore : public PALWindows
{
public:
  static void notify_not_using(void*, size_t) noexcept
  {
    score::alloc::g_kept_committed.fetch_add(1, std::memory_order_relaxed);
  }

  template <ZeroMem zero_mem>
  static bool notify_using(void* p, size_t size) noexcept
  {
    if(!PALWindows::notify_using<NoZero>(p, size))
      return false;
    // Upstream gets zeroed pages from decommitting. snmalloc zeroes calloc'd
    // memory itself and asks for NoZero only; a kept range is not fresh, so
    // should zeroed pages be requested, they are zeroed here.
    if constexpr(zero_mem == YesZero)
      ::memset(p, 0, size);
    return true;
  }

  // Upstream zeroes by decommitting and committing again.
  template <bool page_aligned = false>
  static void zero(void* p, size_t size) noexcept
  {
    ::memset(p, 0, size);
  }
};
#elif defined(__APPLE__)
class PALAppleScore : public PALApple<>
{
public:
  static void notify_not_using(void* p, size_t size) noexcept
  {
    if constexpr(!mitigations(pal_enforce_access))
    {
      if(score::alloc::current_thread_is_realtime())
      {
        score::alloc::g_kept_on_realtime_thread.fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }
    score::alloc::g_released_to_os.fetch_add(1, std::memory_order_relaxed);
    PALApple<>::notify_not_using(p, size);
  }
};
#else
class PALLinuxScore : public PALLinux
{
public:
  static void notify_not_using(void* p, size_t size) noexcept
  {
    SNMALLOC_ASSERT(is_aligned_block<page_size>(p, size));
    if constexpr(mitigations(pal_enforce_access))
    {
      PALLinux::notify_not_using(p, size);
      return;
    }

    using namespace score::alloc;
    if(current_thread_is_realtime())
    {
      g_kept_on_realtime_thread.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    if(g_kernel_refuses_madvise.load(std::memory_order_relaxed))
    {
      if((g_skipped_since_refusal.fetch_add(1, std::memory_order_relaxed) & 255u) != 255u)
      {
        g_kept_after_refusal.fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }

    KeepErrno k;
    if(::madvise(p, size, MADV_FREE) == 0)
    {
      g_kernel_refuses_madvise.store(false, std::memory_order_relaxed);
      g_released_to_os.fetch_add(1, std::memory_order_relaxed);
    }
    else if(errno == EINVAL)
    {
      g_kernel_refuses_madvise.store(true, std::memory_order_relaxed);
      g_kept_after_refusal.fetch_add(1, std::memory_order_relaxed);
    }
  }
};
#endif
}

#if defined(_WIN32)
#define SNMALLOC_MEMORY_PROVIDER PALWindowsScore
#elif defined(__APPLE__)
#define SNMALLOC_MEMORY_PROVIDER PALAppleScore
#else
#define SNMALLOC_MEMORY_PROVIDER PALLinuxScore
#endif
