#pragma once
#include <Gfx/Graph/rt/RtBuffer.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtRetire.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <QtGlobal>

#include <array>
#include <cstdint>
#include <vector>

namespace score::gfx
{
/**
 * @brief GPU time of sections of a frame's native commands.
 *
 * QRhi times a whole command buffer (lastCompletedGpuTime); this times what
 * is between begin() and end(), with timestamp queries: a pair per scope and
 * per frame slot. The result of a frame is read when its slot comes round
 * again, that is FramesInFlight frames later, without waiting: a slot is
 * only reused once its commands have run.
 *
 * Use, in the native section of a frame (rtBeginNative .. rtEndNative):
 *
 *     timer.beginFrame(dev, cmd);   // reads what this slot measured last time
 *     timer.begin(dev, cmd, 0); ... timer.end(dev, cmd, 0);
 *
 * A device whose queue has no timestamps (timestampPeriod 0) gives a timer
 * that is not valid(), and whose calls do nothing; so does the environment
 * variable SCORE_RT_NO_GPU_TIMING.
 */
struct RtGpuTimer
{
  static constexpr uint32_t MaxScopes = 4;

  VkQueryPool pool{VK_NULL_HANDLE};
  uint32_t slots{0};
  uint32_t scopes{0};
  double nsPerTick{0.};
  // Per slot and scope: 1 the first timestamp was written, 2 both.
  std::vector<uint8_t> written;

  //! Of the last frame read back, in nanoseconds; 0 when the scope did not
  //! run in it.
  std::array<uint64_t, MaxScopes> lastNs{};
  //! Sum over the frames read back, and how many frames had the scope.
  std::array<uint64_t, MaxScopes> totalNs{};
  std::array<uint64_t, MaxScopes> count{};
  int lastUsedSlot{RtRetireQueue::NoSlot};

  explicit operator bool() const noexcept { return pool != VK_NULL_HANDLE; }
  bool valid() const noexcept { return pool != VK_NULL_HANDLE; }

  static RtGpuTimer create(const RtDevice& d, int frameSlots, uint32_t scopeCount)
  {
    RtGpuTimer t;
    if(!d || d.caps.timestampPeriod <= 0.f || frameSlots <= 0 || scopeCount == 0
       || scopeCount > MaxScopes || qEnvironmentVariableIsSet("SCORE_RT_NO_GPU_TIMING"))
      return t;
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = uint32_t(frameSlots) * scopeCount * 2;
    if(d.vk.CreateQueryPool(d.dev, &info, nullptr, &t.pool) != VK_SUCCESS)
    {
      t.pool = VK_NULL_HANDLE;
      return t;
    }
    t.slots = uint32_t(frameSlots);
    t.scopes = scopeCount;
    t.nsPerTick = double(d.caps.timestampPeriod);
    t.written.assign(std::size_t(frameSlots) * scopeCount, 0);
    return t;
  }

  //! First thing in a frame: what the commands recorded in this slot the
  //! last time measured, then its queries reset.
  void beginFrame(const RtDevice& d, const RtFrameCommands& cmd)
  {
    if(!valid() || cmd.slot < 0 || uint32_t(cmd.slot) >= slots)
      return;
    for(uint32_t s = 0; s < scopes; s++)
    {
      uint8_t& w = written[index(cmd.slot, s)];
      uint64_t ns = 0;
      if(w == 2)
      {
        // value, availability, value, availability
        uint64_t r[4]{};
        const VkResult res = d.vk.GetQueryPoolResults(
            d.dev, pool, first(cmd.slot, s), 2, sizeof(r), r, 2 * sizeof(uint64_t),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if((res == VK_SUCCESS || res == VK_NOT_READY) && r[1] && r[3] && r[2] >= r[0])
        {
          ns = uint64_t(double(r[2] - r[0]) * nsPerTick);
          totalNs[s] += ns;
          count[s]++;
        }
      }
      lastNs[s] = ns;
      w = 0;
    }
    d.vk.CmdResetQueryPool(cmd.cb, pool, first(cmd.slot, 0), scopes * 2);
    lastUsedSlot = cmd.slot;
  }

  void begin(const RtDevice& d, const RtFrameCommands& cmd, uint32_t scope)
  {
    if(!valid() || scope >= scopes || cmd.slot != lastUsedSlot)
      return;
    uint8_t& w = written[index(cmd.slot, scope)];
    if(w != 0)
      return;
    d.vk.CmdWriteTimestamp(
        cmd.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, first(cmd.slot, scope));
    w = 1;
  }

  void end(const RtDevice& d, const RtFrameCommands& cmd, uint32_t scope)
  {
    if(!valid() || scope >= scopes || cmd.slot != lastUsedSlot)
      return;
    uint8_t& w = written[index(cmd.slot, scope)];
    if(w != 1)
      return;
    d.vk.CmdWriteTimestamp(
        cmd.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, first(cmd.slot, scope) + 1);
    w = 2;
  }

  double lastMs(uint32_t scope) const noexcept
  {
    return scope < MaxScopes ? double(lastNs[scope]) * 1e-6 : 0.;
  }
  double meanMs(uint32_t scope) const noexcept
  {
    return scope < MaxScopes && count[scope] > 0
               ? double(totalNs[scope]) * 1e-6 / double(count[scope])
               : 0.;
  }

  bool destroy(const RtDevice& d)
  {
    if(pool != VK_NULL_HANDLE && d.dev != VK_NULL_HANDLE && d.vk.DestroyQueryPool)
      d.vk.DestroyQueryPool(d.dev, pool, nullptr);
    pool = VK_NULL_HANDLE;
    return true;
  }

private:
  std::size_t index(int slot, uint32_t scope) const noexcept
  {
    return std::size_t(slot) * scopes + scope;
  }
  uint32_t first(int slot, uint32_t scope) const noexcept
  {
    return uint32_t(index(slot, scope)) * 2;
  }
};
}

#endif
