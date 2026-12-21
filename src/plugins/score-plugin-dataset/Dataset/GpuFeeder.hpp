#pragma once
#include <Dataset/WorkerReplies.hpp>
#include <Dataset/GpuOutputs.hpp>
#include <Dataset/Stream.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <chrono>
#include <memory>

namespace Dataset
{
/**
 * @brief Packs the GPU payloads of a playing Dataset on score::TaskPool and
 * publishes them to its feed.
 *
 * GUI thread. A table changed, or the options, packs again. One job at a
 * time: requests made meanwhile wait for it, the last one only is packed, and
 * the job stops before reading or packing if a newer request was made. A read
 * or pack that fails or throws keeps the last payload; a streamed table reads
 * the rows again later, waiting longer each time. A streamed table is packed
 * around the playhead, a coverage at a time: poll() asks for the next one
 * when the extent leaves the one there, reading the rows from the file on
 * the worker like the prefetch thread does.
 */
class SCORE_PLUGIN_DATASET_EXPORT GpuFeeder
{
public:
  explicit GpuFeeder(std::shared_ptr<GpuFeed> feed);
  ~GpuFeeder();
  GpuFeeder(const GpuFeeder&) = delete;
  GpuFeeder& operator=(const GpuFeeder&) = delete;

  //! What to pack: a table in memory, or a stream, for each output in the
  //! order of the GPU outlets. Packs what changed: an output resolved as
  //! before, on the same table, keeps its bytes, which the render thread
  //! does not upload again.
  void set(TablePtr table, StreamPtr stream, std::vector<ResolvedOutput> outputs);

  //! A streamed table: packs the rows around the playhead when the extent
  //! leaves those packed. Nothing for a table in memory.
  void poll();

  const std::shared_ptr<GpuFeed>& feed() const noexcept { return m_feed; }
  //! Publishes to @p feed from now on, starting with the last payload: that
  //! of a GPU node built again, whose new renderer has none yet.
  void setFeed(std::shared_ptr<GpuFeed> feed);
  //! Jobs posted so far
  int64_t jobs() const noexcept { return m_jobs; }
  //! Payloads published so far
  int64_t published() const noexcept { return m_published; }
  //! The last payload published
  const GpuPayloadPtr& last() const noexcept { return m_last; }
  bool busy() const noexcept { return m_inFlight; }
  //! The rows of the table the last payload holds
  RowSpan coverage() const noexcept { return m_coverage; }
  //! Reads or packs that failed so far
  int64_t failed() const noexcept { return m_failed; }
  //! Why the last one failed, while the rows are not read yet
  const QString& error() const noexcept { return m_error; }

private:
  struct Shared;
  enum class Result : int8_t
  {
    Packed,
    Failed,
    //! For an older request
    Cancelled
  };
  //! Posts the job of the last request
  void start();
  //! @p kept: per output, the bytes packed already for it, or null
  void post(RowSpan cells, std::vector<PackedOutputPtr> kept = {});
  void done(
      uint64_t generation, RowSpan cells, Result result, GpuPayload p,
      const QString& error);
  //! Streamed: the rows the outputs need around @p playhead
  RowSpan wanted(int64_t playhead) const noexcept;
  RowSpan needed(int64_t playhead) const noexcept;

  std::shared_ptr<GpuFeed> m_feed;
  std::shared_ptr<Shared> m_shared;
  TablePtr m_table;
  StreamPtr m_stream;
  std::vector<ResolvedOutput> m_outputs;
  GpuPayloadPtr m_last;
  //! What m_last was packed from
  std::weak_ptr<const Table> m_lastTable;
  std::weak_ptr<const Stream> m_lastStream;
  std::vector<ResolvedOutput> m_lastOutputs;
  RowSpan m_coverage{0, 0};
  RowSpan m_requested{0, 0};
  QString m_error;
  std::chrono::steady_clock::time_point m_retryAt;
  uint64_t m_generation{};
  uint64_t m_version{};
  //! Of each PackedOutput published
  uint64_t m_serial{};
  int64_t m_jobs{};
  int64_t m_published{};
  int64_t m_failed{};
  int m_failures{};
  bool m_inFlight{};
  //! A request waits for the job in flight
  bool m_pending{};
  //! set() was called
  bool m_asked{};
  //! Results go to qApp, until the feeder is gone
  WorkerReplies m_replies;
};
}
