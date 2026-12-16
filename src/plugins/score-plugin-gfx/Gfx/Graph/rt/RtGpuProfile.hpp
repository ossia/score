#pragma once
#include <Gfx/Graph/rt/RtQRhi.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <ossia/detail/string_map.hpp>

#include <QDebug>
#include <QtGlobal>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace score::gfx
{
/**
 * @brief Where the GPU time of a frame goes, section by section.
 *
 * QRhi times a whole command buffer; this writes a timestamp at every mark()
 * and attributes the time between two consecutive marks to the label of the
 * second one ("what ran since the previous mark"). Meant for the render
 * list: one mark after each node's passes.
 *
 * Off unless the environment variable SCORE_GFX_GPU_PROFILE is set to a
 * number of frames N: the means over N frames are then printed every N
 * frames, largest first. Every mark opens a native section
 * (QRhiCommandBuffer::beginExternal), which ends QRhi's batching at that
 * point: the profile perturbs what it measures a little, and is not meant to
 * stay on.
 *
 * A frame's results are read when its frame slot comes round again.
 */
struct RtGpuProfile
{
  static constexpr uint32_t MaxMarks = 192;

  VkQueryPool pool{VK_NULL_HANDLE};
  uint32_t slots{0};
  double nsPerTick{0.};
  int period{0};
  int frames{0};

  struct Slot
  {
    std::vector<std::string> labels; // labels[i] names the span ending at mark i
    bool submitted{false};
  };
  std::vector<Slot> perSlot;
  int current{-1};

  struct Acc
  {
    double ms{0.};
    uint64_t spans{0};
  };
  ossia::string_map<Acc> acc;
  int accFrames{0};

  static int requestedPeriod() noexcept
  {
    static const int n = qEnvironmentVariableIntValue("SCORE_GFX_GPU_PROFILE");
    return n;
  }

  bool valid() const noexcept { return pool != VK_NULL_HANDLE; }

  bool create(const RtDevice& d, int frameSlots)
  {
    period = requestedPeriod();
    if(period <= 0 || !d || d.caps.timestampPeriod <= 0.f || frameSlots <= 0)
      return false;
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = uint32_t(frameSlots) * MaxMarks;
    if(d.vk.CreateQueryPool(d.dev, &info, nullptr, &pool) != VK_SUCCESS)
    {
      pool = VK_NULL_HANDLE;
      return false;
    }
    slots = uint32_t(frameSlots);
    nsPerTick = double(d.caps.timestampPeriod);
    perSlot.resize(slots);
    return true;
  }

  void destroy(const RtDevice& d)
  {
    if(pool != VK_NULL_HANDLE && d.dev != VK_NULL_HANDLE && d.vk.DestroyQueryPool)
      d.vk.DestroyQueryPool(d.dev, pool, nullptr);
    pool = VK_NULL_HANDLE;
  }

  //! First thing in a frame.
  void beginFrame(const RtDevice& d, QRhi& rhi, QRhiCommandBuffer& cb)
  {
    current = -1;
    if(!valid())
      return;
    const RtFrameCommands cmd = rtBeginNative(rhi, cb);
    // Without commands there is no native section to end: rtBeginNative
    // opened none, or closed the one it opened.
    if(!cmd)
      return;
    if(cmd.slot < 0 || uint32_t(cmd.slot) >= slots)
    {
      rtEndNative(cb);
      return;
    }
    Slot& s = perSlot[cmd.slot];
    if(s.submitted && s.labels.size() >= 2)
    {
      const uint32_t n = uint32_t(s.labels.size());
      std::vector<uint64_t> r(std::size_t(n) * 2);
      const VkResult res = d.vk.GetQueryPoolResults(
          d.dev, pool, uint32_t(cmd.slot) * MaxMarks, n, r.size() * sizeof(uint64_t),
          r.data(), 2 * sizeof(uint64_t),
          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
      if(res == VK_SUCCESS || res == VK_NOT_READY)
      {
        bool all = true;
        for(uint32_t i = 0; i < n; i++)
          all = all && r[i * 2 + 1];
        if(all)
        {
          for(uint32_t i = 1; i < n; i++)
          {
            const uint64_t a = r[(i - 1) * 2], b = r[i * 2];
            Acc& e = acc[s.labels[i]];
            e.ms += b >= a ? double(b - a) * nsPerTick * 1e-6 : 0.;
            e.spans++;
          }
          Acc& total = acc["= total (first to last mark)"];
          // A counter that wrapped gives no span, as above.
          const uint64_t first = r[0], last = r[(n - 1) * 2];
          total.ms += last >= first ? double(last - first) * nsPerTick * 1e-6 : 0.;
          total.spans++;
          accFrames++;
        }
      }
    }
    s.labels.clear();
    s.submitted = true;
    d.vk.CmdResetQueryPool(cmd.cb, pool, uint32_t(cmd.slot) * MaxMarks, MaxMarks);
    d.vk.CmdWriteTimestamp(
        cmd.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, uint32_t(cmd.slot) * MaxMarks);
    s.labels.emplace_back("frame start");
    current = cmd.slot;
    rtEndNative(cb);

    if(++frames >= period)
    {
      print();
      frames = 0;
    }
  }

  //! Everything recorded since the previous mark is @p label.
  void mark(const RtDevice& d, QRhi& rhi, QRhiCommandBuffer& cb, std::string label)
  {
    if(!valid() || current < 0)
      return;
    Slot& s = perSlot[current];
    if(s.labels.size() >= MaxMarks)
      return;
    const RtFrameCommands cmd = rtBeginNative(rhi, cb);
    if(!cmd)
      return;
    if(cmd.slot == current)
    {
      d.vk.CmdWriteTimestamp(
          cmd.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool,
          uint32_t(current) * MaxMarks + uint32_t(s.labels.size()));
      s.labels.push_back(std::move(label));
    }
    rtEndNative(cb);
  }

  void print()
  {
    if(accFrames <= 0)
      return;
    std::vector<std::pair<std::string, Acc>> v(acc.begin(), acc.end());
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
      return a.second.ms > b.second.ms;
    });
    qInfo().noquote() << QStringLiteral("[gpu-profile] means over %1 frames").arg(accFrames);
    for(const auto& [label, a] : v)
    {
      qInfo().noquote() << QStringLiteral("[gpu-profile] %1 ms  x%2  %3")
                               .arg(a.ms / accFrames, 8, 'f', 3)
                               .arg(double(a.spans) / accFrames, 0, 'f', 1)
                               .arg(QString::fromStdString(label));
    }
    acc.clear();
    accFrames = 0;
  }
};
}

#endif
