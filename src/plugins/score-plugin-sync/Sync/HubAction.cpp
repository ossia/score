#include "HubAction.hpp"

#include <Audio/AudioTick.hpp>

#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/sync/hub.hpp>

namespace Sync
{
namespace
{
HubAction* g_instance{};
}

HubAction::HubAction()
{
  g_instance = this;
}

HubAction::~HubAction()
{
  if(g_instance == this)
    g_instance = nullptr;
}

HubAction* HubAction::instance() noexcept
{
  return g_instance;
}

int HubAction::addSlot(ossia::sync::endpoint* ep, const void* owner, bool lead) noexcept
{
  for(int i = 0; i < max_slots; i++)
  {
    auto& s = m_slots[i];
    if(s.ep.load() == nullptr)
    {
      s.owner.store(owner);
      s.lead.store(lead);
      s.ep.store(ep, std::memory_order_release);
      return i;
    }
  }
  return -1;
}

void HubAction::setLead(int slot, bool lead) noexcept
{
  if(slot >= 0 && slot < max_slots)
    m_slots[slot].lead.store(lead);
}

void HubAction::removeSlot(int slot) noexcept
{
  if(slot >= 0 && slot < max_slots)
    m_slots[slot].ep.store(nullptr, std::memory_order_release);
}

void HubAction::setPlayingDocument(const void* owner) noexcept
{
  m_playing.store(owner);
}

int64_t HubAction::hostTime(const ossia::audio_tick_state& st) noexcept
{
  return st.host_time_ns != 0 ? st.host_time_ns : ossia::sync::host_now_ns();
}

ossia::sync::tick_info HubAction::info(const ossia::audio_tick_state& st) const noexcept
{
  return {m_tickHost, int(st.frames), double(m_rate), m_paused};
}

void HubAction::audioIn(const ossia::audio_tick_state& st) noexcept
{
  m_rate = Audio::execution_sample_rate.load(std::memory_order_relaxed);
  m_tickHost = hostTime(st);
  const auto tick = info(st);
  for(auto& s : m_slots)
  {
    auto ep = s.ep.load(std::memory_order_acquire);
    if(ep != s.last)
    {
      s.state = {};
      s.last = ep;
    }
    if(ep && ep->uses_audio())
      ep->audio_in(st, tick);
  }
}

void HubAction::audioOut(const ossia::audio_tick_state& st, ossia::time_interval* root) noexcept
{
  const auto tick = info(st);
  const auto playing = m_playing.load(std::memory_order_relaxed);
  ossia::sync::timeline_state now;
  if(root)
    now = ossia::sync::read_timeline(*root);
  for(auto& s : m_slots)
  {
    auto ep = s.ep.load(std::memory_order_acquire);
    if(!ep)
      continue;
    const bool lead = root && s.lead.load(std::memory_order_relaxed)
                      && s.owner.load(std::memory_order_relaxed) == playing;
    if(lead)
      ossia::sync::lead_tick(
          *ep, s.state, now, tick, root->get_internal_speed() * root->drive_speed());
    else
      ossia::sync::lead_stop(*ep, s.state, tick);
    if(ep->uses_audio())
      ep->audio_out(st, tick);
  }
  m_ticks.fetch_add(1, std::memory_order_release);
}

void HubAction::startTick(const ossia::audio_tick_state& st)
{
  m_paused = true;
  audioIn(st);
}

void HubAction::endTick(const ossia::audio_tick_state& st)
{
  audioOut(st, nullptr);
}

void HubAction::beforeTick(const ossia::audio_tick_state& st, ossia::time_interval&)
{
  m_paused = false;
  audioIn(st);
}

void HubAction::afterTick(const ossia::audio_tick_state& st, ossia::time_interval& root)
{
  audioOut(st, &root);
  m_snapshot.store(
      {ossia::sync::read_timeline(root), root.get_internal_speed() * root.drive_speed(),
       ++m_snapshots});
}
}
