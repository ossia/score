#pragma once
#include <Recording/Engine/TakeClock.hpp>
#include <Recording/Engine/Take.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/lockfree_queue.hpp>

#include <score_plugin_recording_export.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace Recording
{
/**
 * What an audio recorder and the session that owns it share.
 *
 * The audio thread fills blocks taken from a pool and hands them to a writer
 * thread, which gives them back: nothing is allocated or locked on the audio
 * thread. The session asks for a start or a stop, and reads where the take
 * is, through atomics.
 */
struct SCORE_PLUGIN_RECORDING_EXPORT AudioTake : TakeState
{
  struct Block
  {
    //! One channel after the other, `capacity` frames each
    std::vector<float> data;
    int64_t frames{};
    //! Frames lost just before its own, when no block was free
    int64_t lostBefore{};
    //! Frames of a channel the block holds: its samples shared between the
    //! channels recorded
    int64_t capacity{};
    int channels{};

    const float* channel(int c) const noexcept
    {
      return data.data() + std::size_t(c) * std::size_t(capacity);
    }
  };

  //! The most channels a take keeps: set before it starts
  int maxChannels{64};

  //! `blockCount` blocks of `blockFrames` frames for `channels` channels. A
  //! take keeps as many channels as its source gives when it starts
  //! (activeChannels), up to maxChannels: with more than `channels`, the
  //! blocks hold fewer frames each.
  AudioTake(int channels, int blockFrames, int blockCount);
  ~AudioTake();
  AudioTake(const AudioTake&) = delete;
  AudioTake& operator=(const AudioTake&) = delete;

  const int channels;
  const int blockFrames;

  // Audio thread -> GUI thread
  std::atomic<int64_t> frames{0};
  //! The channels recorded: the source's when the take started
  std::atomic<int> activeChannels{0};
  //! Channels of the source beyond maxChannels, which are not recorded
  std::atomic<int> lostChannels{0};
  //! Frames that could not be recorded: no free block. Never silent.
  std::atomic<int64_t> droppedFrames{0};
  //! Those after the last block, once the take is over: read by drain()
  std::atomic<int64_t> lostAtEnd{0};

  // Audio thread
  ossia::spsc_queue<Block*> freeBlocks;
  // Writer thread
  ossia::spsc_queue<Block*> filledBlocks;

  //! Called by the writer thread for every filled block, in order; the block
  //! goes back to the pool afterwards. Silent ones come where frames were lost:
  //! what follows stays in time. Returns how many blocks it handled.
  template <typename F>
  int drain(F&& write)
  {
    const auto silence = [&](int64_t frames, int channels, int64_t capacity) {
      m_silence.channels = channels;
      m_silence.capacity = capacity;
      for(; frames > 0; frames -= m_silence.frames)
      {
        m_silence.frames = std::min(frames, capacity);
        write(m_silence);
      }
    };
    // Before the blocks: once it is said, all of them are in the queue
    const int64_t at_end = lostAtEnd.exchange(0, std::memory_order_acquire);
    int n = 0;
    Block* b{};
    while(filledBlocks.try_dequeue(b))
    {
      silence(std::exchange(b->lostBefore, 0), b->channels, b->capacity);
      write(*b);
      b->frames = 0;
      freeBlocks.try_enqueue(b);
      n++;
    }
    if(at_end > 0)
    {
      const int c = std::max(1, activeChannels.load(std::memory_order_relaxed));
      silence(at_end, c, int64_t(channels) * blockFrames / c);
    }
    return n;
  }

private:
  std::vector<std::unique_ptr<Block>> m_pool;
  //! Writer thread
  Block m_silence;
};

/**
 * Records what reaches its inlet, in the time of a box: the clock is the node
 * of the box's interval, whose requested tokens say, every tick, which dates
 * of the box the buffer covers. Before the box plays, or before the start
 * date, nothing is recorded; the start lands exactly on the grid sample
 * (token_request::physical_position), and the take stops on the sample its
 * length ends at.
 */
class SCORE_PLUGIN_RECORDING_EXPORT audio_record_node final : public ossia::graph_node
{
public:
  audio_record_node(std::shared_ptr<AudioTake> take, std::shared_ptr<ossia::graph_node> clock);
  ~audio_record_node() override;

  /**
   * The frames recorded once the take ended by itself (its length, its box):
   * a sound card input gives late what was played before. Its dates do not
   * count them, and a stop that is asked for is at once. Called before it runs;
   * `bufferSize` is the most frames of a run().
   */
  void recordAfterEnd(int64_t frames, int bufferSize);

  std::string label() const noexcept override { return "audio recorder"; }
  /**
   * Stops the node and hands the block being filled to the writer, from the
   * GUI thread, whether the engine still runs the node or not: once a run()
   * in progress is over, the node records nothing more, and the block is
   * given by this thread alone. False when a run() did not end in time: the
   * block is then not given.
   */
  bool flushStopped() noexcept;
  void run(const ossia::token_request&, ossia::exec_state_facade e) noexcept override;

  const std::shared_ptr<AudioTake>& take() const noexcept { return m_take; }

private:
  void record(const ossia::audio_port& in, int64_t from, int64_t count) noexcept;
  //! Records [from, until) of the buffer after the end of the take, which is
  //! over once it has all it needs or is asked to stop
  void recordLate(const ossia::audio_port& in, int64_t from, int64_t until) noexcept;
  //! Keeps [from, until) of the buffer: recorded if the box turns out over
  void hold(const ossia::audio_port& in, int64_t from, int64_t until) noexcept;
  bool nextBlock() noexcept;
  void flush() noexcept;

  std::shared_ptr<AudioTake> m_take;
  std::shared_ptr<ossia::graph_node> m_clock;
  AudioTake::Block* m_current{};
  TakeClock m_clockRun;
  //! Frames lost since the last block
  int64_t m_lost{};
  //! Frames to record after the end of the take, and those left to
  int64_t m_afterEnd{};
  int64_t m_late{};
  //! What came since the last frame recorded, while the box may be over
  ossia::audio_port m_held;
  int64_t m_heldFrames{};
  //! Set by flushStopped(): run() does nothing more
  std::atomic<bool> m_stopped{false};
  //! run() calls in progress, for flushStopped() to wait for
  std::atomic<int> m_inRun{0};
};
}
