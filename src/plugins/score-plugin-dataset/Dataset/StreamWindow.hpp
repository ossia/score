#pragma once
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <Dataset/Rows.hpp>
#include <Dataset/Stream.hpp>

#include <score_plugin_dataset_export.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace Dataset
{
/**
 * @brief The chunks of a streamed table around where it plays: filled by the
 * prefetch thread, read by the audio thread.
 *
 * A fixed set of chunks goes around: the prefetch thread fills a free one
 * and hands it over in a queue; the audio thread keeps at most maxActive,
 * and hands back in another queue the one it needs least when a new one
 * comes. Neither side allocates, locks, nor waits: a chunk a queue does not
 * take (as a queue built for TSAN can refuse) stays with its sender, which
 * hands it over again on its next turn. Chunks are freed with the window,
 * never on the audio thread.
 *
 * Which chunks are wanted is a function of the request the audio thread
 * publishes (row, direction, speed, loop): both sides compute the same list,
 * so that what one fills the other keeps.
 */
class SCORE_PLUGIN_DATASET_EXPORT StreamWindow
    : public std::enable_shared_from_this<StreamWindow>
{
public:
  static constexpr int maxActive = 4;

  //! What the audio thread asks for.
  struct Request
  {
    int64_t row{};
    //! +1 forward, -1 backward, 0 still
    int dir{1};
    //! Rows played per second
    double rowsPerSecond{};
    //! Looping over [loopFirst, loopLast]; loopFirst < 0: not looping
    int64_t loopFirst{-1};
    int64_t loopLast{-1};
  };
  //! The chunk starts wanted, the most needed first; -1 ends the list.
  using Wanted = std::array<int64_t, maxActive>;

  //! @p chunkRows: rows per chunk, 0: from the row size, about 4 MiB a chunk.
  //! Registers with the prefetch thread, which starts filling around row 0.
  static std::shared_ptr<StreamWindow>
  create(StreamPtr stream, int64_t chunkRows = 0, int spare = 2);
  ~StreamWindow();

  /// Audio thread ///
  //! Takes the chunks filled since the last call, gives back those that
  //! are no longer wanted, and publishes @p r. Wakes the prefetch thread
  //! when it asks for another chunk than before.
  void update(const Request& r) noexcept;
  //! The rows of the stream, with the chunks it has now.
  Rows rows() const noexcept { return m_stream->rows(m_active.data(), m_activeCount); }
  //! Rows were needed and in no chunk: counted, and the prefetch thread
  //! woken at once.
  void miss(int64_t count) noexcept;

  /// Prefetch thread ///
  //! Fills the wanted chunks that are not out yet: true when it filled one.
  bool service();

  /// Any thread ///
  const StreamPtr& stream() const noexcept { return m_stream; }
  int64_t chunkRows() const noexcept { return m_chunkRows; }
  //! Rows needed by the audio thread that were not loaded.
  int64_t misses() const noexcept { return m_misses.load(std::memory_order_relaxed); }
  //! Chunks filled so far.
  int64_t fills() const noexcept { return m_fills.load(std::memory_order_relaxed); }
  //! Nanoseconds from the last request of a chunk that was not out to that
  //! chunk being filled.
  int64_t lastLatencyNs() const noexcept
  {
    return m_lastLatency.load(std::memory_order_relaxed);
  }
  //! The last read failed: the source returned false or threw. It is read
  //! again after 50 ms, doubled for each failure in a row, 1.6 s at most;
  //! the other windows go on being filled.
  bool failed() const noexcept { return m_failed.load(std::memory_order_acquire); }
  //! Reads that failed so far.
  int64_t failures() const noexcept
  {
    return m_failureCount.load(std::memory_order_relaxed);
  }
  //! Why the last read failed. Not for the audio thread.
  QString error() const;

  //! The chunks wanted for @p r of a table of @p rows rows.
  static Wanted wanted(const Request& r, int64_t rows, int64_t chunkRows) noexcept;

private:
  StreamWindow(StreamPtr stream, int64_t chunkRows, int spare);
  static int rank(const Wanted& w, int64_t first) noexcept;
  void failed(QString error);

  StreamPtr m_stream;
  int64_t m_chunkRows{};
  std::vector<std::unique_ptr<Chunk>> m_storage;

  ossia::spsc_queue<Chunk*> m_filled;
  ossia::spsc_queue<Chunk*> m_returned;

  // Audio thread
  std::array<Chunk*, maxActive> m_active{};
  int m_activeCount{};
  int64_t m_lastChunk{-1};
  int m_lastDir{2};
  bool m_lastLoop{};
  //! Given back, not taken by m_returned yet; room for every chunk
  std::vector<Chunk*> m_unreturned;

  //! The request, as one snapshot: published by the audio thread
  ossia::triple_buffer<Request> m_request;
  std::atomic<int64_t> m_missAt{-1};

  // Prefetch thread
  std::vector<Chunk*> m_free;
  std::vector<int64_t> m_out;
  //! Filled, not taken by m_filled yet; room for every chunk
  std::vector<Chunk*> m_unsent;
  Request m_current;
  //! After a failed read, the source is read again from then on
  int64_t m_retryAt{};
  int m_failures{};

  std::atomic<int64_t> m_misses{0};
  std::atomic<int64_t> m_fills{0};
  std::atomic<int64_t> m_lastLatency{0};
  std::atomic_bool m_failed{false};
  std::atomic<int64_t> m_failureCount{0};
  // Written by the prefetch thread, read by the GUI: never the audio thread
  mutable std::mutex m_errorMutex;
  QString m_error;
};

//! Until the chunk of @p row is filled, for at most @p timeoutMs: for tests
//! and offline use, never the audio thread. Runs the window's update itself.
SCORE_PLUGIN_DATASET_EXPORT
bool waitForRow(StreamWindow& w, int64_t row, int timeoutMs);
}
