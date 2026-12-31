// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace PixLite
{
// Both the engine and the panel can push. There is one command slot, held
// through a status read, and one independent cancellation. A second command
// is rejected, never replayed later. Only the editor consumes and releases.
class CueMailbox
{
  using Word = std::uint64_t;
  static_assert(std::atomic<Word>::is_always_lock_free);
  static_assert(std::atomic<bool>::is_always_lock_free);

  enum : Word
  {
    Active = 1,
    Ready = 2,
    Busy = 4,
    Fresh = 8,
    Reserved = 16,
    EpochShift = 5
  };

public:
  enum class Kind
  {
    Local,
    Disconnect,
    Output,
    Show
  };
  enum class Rejection : Word
  {
    None,
    Offline,
    Stale,
    Busy,
    TooLong
  };

  struct Cue
  {
    const char* path{}; // All routes are string literals.
    Word epoch{};
    std::chrono::steady_clock::time_point deadline{};
    bool output{};
    std::array<char, 63> file{}; // PixLite root filenames are at most 63 ASCII bytes.
    std::size_t length{};
  };

  // Publish the session and admission flags together. A producer can only
  // set Reserved, so at most one retry is possible on the editor thread.
  // Keep the editor's prepared names frozen while a cue owns the slot.
  bool publish(Word epoch, bool ready, bool busy, bool fresh) noexcept
  {
    const Word flags = (epoch << EpochShift) | Active | (ready ? Ready : 0)
                       | (busy ? Busy : 0) | (fresh ? Fresh : 0);
    auto old = m_state.load();
    while(!m_state.compare_exchange_strong(old, flags | (old & Reserved)))
    {
    }
    return !(old & Reserved);
  }

  void retire() noexcept { m_state.store(0); }

  bool submit(const char* path, Kind kind, std::string_view file = {}) noexcept
  {
    auto state = m_state.load();
    if(!(state & Active))
      return false;

    const auto epoch = state >> EpochShift;
    if(kind == Kind::Disconnect && (state & Reserved))
    {
      Word empty{};
      return m_cancel.compare_exchange_strong(empty, state);
    }

    const bool output = kind == Kind::Show || kind == Kind::Output;
    if(output && !(state & Ready))
      return reject(epoch, Rejection::Offline);
    if(kind == Kind::Show && !(state & Fresh))
      return reject(epoch, Rejection::Stale);
    if(file.size() > m_cue.file.size())
      return reject(epoch, Rejection::TooLong);
    if((state & Reserved) || (output && (state & Busy))
       || !m_state.compare_exchange_strong(state, state | Reserved))
      return reject(epoch, Rejection::Busy);

    m_cue.path = path;
    m_cue.epoch = epoch;
    m_cue.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{250};
    m_cue.output = output;
    m_cue.length = file.copy(m_cue.file.data(), file.size());
    m_pending.store(true, std::memory_order_release);
    return true;
  }

  const Cue* take() noexcept
  {
    return m_pending.exchange(false, std::memory_order_acquire) ? &m_cue : nullptr;
  }

  void release() noexcept { m_state.fetch_and(~Reserved); }

  bool takeDisconnect(Word epoch) noexcept
  {
    const auto state = m_cancel.exchange(0);
    return state && (state >> EpochShift) == epoch;
  }

  Rejection takeRejection(Word epoch) noexcept
  {
    const auto notice = m_rejection.exchange(0);
    return (notice >> EpochShift) == epoch ? Rejection(notice & 0x1f) : Rejection::None;
  }

private:
  bool reject(Word epoch, Rejection reason) noexcept
  {
    // Coalesce bursts to one notice per editor tick.
    Word empty{};
    m_rejection.compare_exchange_strong(empty, (epoch << EpochShift) | Word(reason));
    return false;
  }

  std::atomic<Word> m_state{}, m_cancel{}, m_rejection{};
  std::atomic<bool> m_pending{};
  Cue m_cue;
};
}
