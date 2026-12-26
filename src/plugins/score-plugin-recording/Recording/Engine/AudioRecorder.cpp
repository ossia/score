#include "AudioRecorder.hpp"
#include <thread>
#include <chrono>

#include <Process/Execution/TapLink.hpp>

#include <ossia/dataflow/audio_port.hpp>

#include <cmath>

#include <algorithm>
#include <utility>

namespace Recording
{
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
  m_silence.data.resize(std::size_t(this->channels) * std::size_t(this->blockFrames));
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

void audio_record_node::recordAfterEnd(int64_t frames, int bufferSize)
{
  m_afterEnd = std::max<int64_t>(0, frames);
  // A box that does not play for a tick may play at the next: the end of the
  // buffer it last played in, and that tick
  const auto size = std::min<int64_t>(m_afterEnd, 2 * int64_t(bufferSize));
  const int channels
      = std::min(m_take->maxChannels, m_take->channels * m_take->blockFrames);
  m_held.set_channels(std::size_t(std::max(1, channels)));
  for(auto& c : m_held)
    c.resize(std::size_t(size));
}

bool audio_record_node::nextBlock() noexcept
{
  auto& take = *m_take;
  if(!take.freeBlocks.try_dequeue(m_current))
    return false;
  // The samples of a block, shared between the channels
  const int channels = take.activeChannels.load(std::memory_order_relaxed);
  m_current->frames = 0;
  m_current->lostBefore = std::exchange(m_lost, 0);
  m_current->channels = channels;
  m_current->capacity = int64_t(take.channels) * take.blockFrames / channels;
  return true;
}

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
  while(count > 0)
  {
    if(!m_current && !nextBlock())
    {
      // The writer is behind: what does not fit is lost, and counted. The next
      // block says how much, for silence to take its place.
      take.droppedFrames.fetch_add(count, std::memory_order_relaxed);
      m_lost += count;
      return;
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

void audio_record_node::hold(
    const ossia::audio_port& in, int64_t from, int64_t until) noexcept
{
  const int64_t n = std::clamp<int64_t>(
      until - from, 0, int64_t(m_held.channel(0).size()) - m_heldFrames);
  const int channels = m_take->activeChannels.load(std::memory_order_relaxed);
  for(int c = 0; c < channels; c++)
  {
    const int64_t size = c < int(in.channels()) ? int64_t(in.channel(c).size()) : 0;
    const int64_t has = std::clamp<int64_t>(size - from, 0, n);
    auto* dst = m_held.channel(c).data() + m_heldFrames;
    if(has > 0)
      std::copy_n(in.channel(c).data() + from, has, dst);
    std::fill_n(dst + has, n - has, 0.);
  }
  m_heldFrames += n;
}

void audio_record_node::recordLate(
    const ossia::audio_port& in, int64_t from, int64_t until) noexcept
{
  auto& take = *m_take;
  if(take.stopRequested.exchange(false))
  {
    m_late = 0;
  }
  else
  {
    const int64_t n = std::clamp<int64_t>(until - from, 0, m_late);
    record(in, from, n);
    m_late -= n;
  }

  if(m_late == 0)
  {
    flush();
    take.state.store(TakeState::Done, std::memory_order_release);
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
  // Lost at the very end: no block follows to say it
  if(m_lost > 0)
    m_take->lostAtEnd.store(std::exchange(m_lost, 0), std::memory_order_release);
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
  if(m_late > 0)
  {
    recordLate(in, 0, e.bufferSize());
    return;
  }

  // The first sample of the buffer after what is recorded of it
  int64_t end = 0;
  m_clockRun.run(
      *m_take, m_clock.get(), e.modelToSamples(), false,
      [](const TakeSpan& span) { return span.length; }, [&](const TakeSpan& span) {
    // It goes on: what came while its box did not play is not in it
    m_heldFrames = 0;
    record(in, span.start + span.from, span.until - span.from);
    end = span.start + span.until;
  }, [this] { flush(); }, [&] {
    if(m_afterEnd <= 0)
      return false;
    const int64_t held = std::min(std::exchange(m_heldFrames, 0), m_afterEnd);
    record(m_held, 0, held);
    m_late = m_afterEnd - held;
    recordLate(in, end, e.bufferSize());
    return true;
  });

  if(m_afterEnd > 0 && m_late == 0
     && m_take->state.load(std::memory_order_relaxed) == TakeState::Recording)
    hold(in, end, e.bufferSize());
}
}
