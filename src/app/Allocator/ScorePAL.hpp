#pragma once
// snmalloc platform layer for score: as upstream on Linux, except that freed
// ranges are not handed back to the kernel when that would cost a real-time
// thread a syscall it does not need, or when the kernel refuses it anyway.
//
// madvise(MADV_FREE) runs on the thread that owns the range, typically a
// decoder or the GUI thread. With transparent huge pages off it measured
// ~0.1-0.8 ms per call. It is skipped:
// - on SCHED_FIFO / SCHED_RR threads, with or without SCHED_RESET_ON_FORK,
//   whatever created them (JACK, PipeWire through rtkit, score's own audio
//   threads);
// - once the kernel answered EINVAL: the range is locked (score's "lock
//   memory" setting, mlockall(MCL_FUTURE)), so the call can never succeed.
//   Every 256th skipped call retries, in case the process unlocked memory.
// snmalloc's PAL headers call abort() without including <cstdlib>.
#include <cstdlib>

#include <snmalloc/aal/aal.h>
#include <snmalloc/mitigations/mitigations_all.h>
#include <snmalloc/pal/pal_linux.h>

#include <sched.h>
#include <sys/mman.h>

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
  return is_realtime_policy(::sched_getscheduler(0));
}
}

namespace snmalloc
{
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
}

#define SNMALLOC_MEMORY_PROVIDER PALLinuxScore
