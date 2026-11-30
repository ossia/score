#pragma once
#include <Process/ExecutionAction.hpp>

#include <ossia/sync/endpoint.hpp>
#include <ossia/sync/source.hpp>

#include <score_plugin_sync_export.h>

#include <array>
#include <atomic>

namespace Sync
{
/**
 * Runs the sync endpoints of every document around each audio tick, in slots.
 * Those that use audio read the engine's inputs and write its outputs; the
 * clocks that send, and that no Lead process binds, follow the root interval
 * of the document that plays.
 */
class SCORE_PLUGIN_SYNC_EXPORT HubAction final : public Execution::ExecutionAction
{
  SCORE_CONCRETE("c14d9f8e-5ca0-4fd1-8d9a-7e9c1f3a5b80")
public:
  static constexpr int max_slots = 64;

  HubAction();
  ~HubAction() override;

  static HubAction* instance() noexcept;

  //! GUI thread. -1 when every slot is taken. `owner` is the document.
  int addSlot(ossia::sync::endpoint* ep, const void* owner, bool lead) noexcept;
  void setLead(int slot, bool lead) noexcept;
  //! The endpoint may be in use until ticks() moved on by two
  void removeSlot(int slot) noexcept;
  //! GUI thread: the document whose root the leading slots follow
  void setPlayingDocument(const void* owner) noexcept;

  int64_t ticks() const noexcept { return m_ticks.load(std::memory_order_acquire); }

  void startTick(const ossia::audio_tick_state& st) override;
  void endTick(const ossia::audio_tick_state& st) override;
  void beforeTick(const ossia::audio_tick_state& st, ossia::time_interval& root) override;
  void afterTick(const ossia::audio_tick_state& st, ossia::time_interval& root) override;

  struct Snapshot
  {
    ossia::sync::timeline_state timeline;
    double speed{};
    int64_t ticks{};
  };
  //! Where the root interval of the execution was after its last tick
  Snapshot snapshot() const noexcept { return m_snapshot.load(); }

private:
  int64_t hostTime(const ossia::audio_tick_state& st) noexcept;
  ossia::sync::tick_info info(const ossia::audio_tick_state& st) const noexcept;
  void audioIn(const ossia::audio_tick_state& st) noexcept;
  void audioOut(const ossia::audio_tick_state& st, ossia::time_interval* root) noexcept;

  struct Slot
  {
    std::atomic<ossia::sync::endpoint*> ep{};
    std::atomic<const void*> owner{};
    std::atomic<bool> lead{};
    // Audio thread
    ossia::sync::lead_state state;
    ossia::sync::endpoint* last{};
  };

  std::array<Slot, max_slots> m_slots;
  std::atomic<const void*> m_playing{};
  std::atomic<int64_t> m_ticks{};
  ossia::sync::seqlock<Snapshot> m_snapshot;
  int64_t m_tickHost{};
  int m_rate{48000};
  bool m_paused{};
  int64_t m_snapshots{};
};
}
