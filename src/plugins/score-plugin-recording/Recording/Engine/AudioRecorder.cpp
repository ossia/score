#include "AudioRecorder.hpp"
#include <thread>
#include <chrono>

#include <Process/Execution/TapLink.hpp>

#include <ossia/dataflow/audio_port.hpp>

#include <cmath>

#include <algorithm>

namespace Recording
{
namespace
{
//! Dates further apart than this between two ticks are a jump (flicks: 2 ms)
constexpr int64_t seek_tolerance = 1411200;
}
AudioTake::AudioTake(int channels, int blockFrames, int blockCount)
    : channels{std::max(1, channels)}
    , blockFrames{std::max(1, blockFrames)}
    , freeBlocks(std::size_t(std::max(1, blockCount)))
    , filledBlocks(std::size_t(std::max(1, blockCount)))
{
  m_pool.reserve(std::max(1, blockCount));
  for(int i = 0; i < std::max(1, blockCount); i++)
  {
    auto b = std::make_unique<Block>();
    b->data.resize(std::size_t(this->channels) * std::size_t(this->blockFrames));
    b->channels = this->channels;
    b->capacity = this->blockFrames;
    freeBlocks.try_enqueue(b.get());
    m_pool.push_back(std::move(b));
  }
}

AudioTake::~AudioTake() = default;

audio_record_node::audio_record_node(
    std::shared_ptr<AudioTake> take, std::shared_ptr<ossia::graph_node> clock)
    : m_take{std::move(take)}
    , m_clock{std::move(clock)}
{
  m_inlets.push_back(new ossia::audio_inlet);
}

audio_record_node::~audio_record_node() = default;

void audio_record_node::record(
    const ossia::audio_port& in, int64_t from, int64_t count) noexcept
{
  auto& take = *m_take;
  const int in_channels = int(in.channels());
  int channels = take.activeChannels.load(std::memory_order_relaxed);
  if(channels == 0)
  {
    // As many as fit in a block with a frame at least
    const int limit = std::min(take.maxChannels, take.channels * take.blockFrames);
    channels = std::clamp(in_channels, 1, limit);
    take.activeChannels.store(channels, std::memory_order_relaxed);
    take.lostChannels.store(std::max(0, in_channels - limit), std::memory_order_relaxed);
  }
  // The samples of a block, shared between the channels
  const int64_t capacity = int64_t(take.channels) * take.blockFrames / channels;
  while(count > 0)
  {
    if(!m_current)
    {
      if(!take.freeBlocks.try_dequeue(m_current))
      {
        // The writer is behind: what does not fit is lost, and counted.
        take.droppedFrames.fetch_add(count, std::memory_order_relaxed);
        return;
      }
      m_current->frames = 0;
      m_current->channels = channels;
      m_current->capacity = capacity;
    }

    auto& b = *m_current;
    const int64_t n = std::min<int64_t>(count, b.capacity - b.frames);
    for(int c = 0; c < channels; c++)
    {
      float* dst = b.data.data() + std::size_t(c) * std::size_t(b.capacity) + b.frames;
      // What the source has of [from; from + n), silence around it
      const int64_t size = c < in_channels ? int64_t(in.channel(c).size()) : 0;
      const int64_t lo = std::clamp<int64_t>(-from, 0, n);
      const int64_t hi = std::clamp<int64_t>(size - from, lo, n);
      std::fill_n(dst, lo, 0.f);
      if(hi > lo)
      {
        const double* src = in.channel(c).data() + from + lo;
        for(int64_t k = 0; k < hi - lo; k++)
          dst[lo + k] = float(src[k]);
      }
      std::fill_n(dst + hi, n - hi, 0.f);
    }
    b.frames += n;
    from += n;
    count -= n;
    take.frames.fetch_add(n, std::memory_order_relaxed);

    if(b.frames == b.capacity)
    {
      take.filledBlocks.try_enqueue(m_current);
      m_current = nullptr;
    }
  }
}

void audio_record_node::flush() noexcept
{
  // Given to the writer even empty: it alone puts blocks back in the pool
  if(m_current)
  {
    m_take->filledBlocks.try_enqueue(m_current);
    m_current = nullptr;
  }
}

bool audio_record_node::flushStopped() noexcept
{
  m_stopped.store(true, std::memory_order_seq_cst);
  // A run() is a buffer long: a second is an engine that does not run anymore
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while(m_inRun.load(std::memory_order_seq_cst) > 0)
  {
    if(std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::yield();
  }
  flush();
  return true;
}

void audio_record_node::run(
    const ossia::token_request&, ossia::exec_state_facade e) noexcept
{
  // flushStopped() and this see each other: either it sees this run and waits
  // for its end, or this sees it stopped and records nothing
  m_inRun.fetch_add(1, std::memory_order_seq_cst);
  struct leave
  {
    std::atomic<int>& n;
    ~leave() { n.fetch_sub(1, std::memory_order_seq_cst); }
  } left{m_inRun};
  if(m_stopped.load(std::memory_order_seq_cst))
    return;

  const auto& in = *m_inlets.front()->target<ossia::audio_port>();
  m_clockRun.run(
      *m_take, m_clock.get(), e.modelToSamples(), false,
      [](const TakeSpan& span) { return span.length; }, [&](const TakeSpan& span) {
    record(in, span.start + span.from, span.until - span.from);
  }, [this] { flush(); });
}
}
