#pragma once
#include <QString>

#include <Dataset/Rows.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

/**
 * A table too large for memory, played from its file: the file is indexed in
 * one pass, which keeps the times of the rows, the column statistics and an
 * overview to draw; the cells are read again by ranges of rows when needed.
 */
namespace Dataset
{
struct Progress;
struct Stream;
using StreamPtr = std::shared_ptr<const Stream>;

/**
 * @brief The lowest and highest value of each float of the numeric columns
 * (the mean of each list of a ragged column) over buckets of consecutive
 * rows: what the layer draws of a table that is not in memory.
 *
 * Bucket b holds rows [b × bucketRows, (b + 1) × bucketRows). NaN: no finite
 * value there.
 */
struct Overview
{
  int64_t rows{};
  int64_t bucketRows{1};
  struct Series
  {
    std::vector<float> min, max;
  };
  //! Per column, its first series: one per float of a numeric column, one for
  //! a ragged column; -1 for the others.
  std::vector<int32_t> firstSeries;
  std::vector<Series> series;

  int64_t buckets() const noexcept
  {
    return series.empty() ? 0 : int64_t(series.front().min.size());
  }
};

/**
 * @brief The column statistics and the overview of a table, from its rows
 * given once in order, without keeping them.
 *
 * At most 2 × maxBuckets buckets are kept: when there are that many, pairs
 * are merged and a bucket holds twice as many rows. The series of all the
 * columns share overviewBudgetBytes, so a wide table has fewer buckets; past
 * maxOverviewSeries, columns have no overview.
 */
class SCORE_PLUGIN_DATASET_EXPORT StreamStats
{
public:
  static constexpr int64_t overviewBudgetBytes = int64_t(64) << 20;
  static constexpr int64_t maxOverviewSeries = int64_t(1) << 16;

  //! @p columns: their storage and width. Numeric columns have one series
  //! per float, ragged columns one.
  explicit StreamStats(std::span<const ColumnInfo> columns, int64_t maxBuckets = 32768);
  ~StreamStats();

  //! The rows of @p chunk, after those given before; in the layout of the
  //! columns given at construction.
  void add(const Table& chunk);

  // Cell by cell, for readers that see the cells as they parse them. The
  // series are those of the columns given at construction.
  //! Float `k` of a numeric cell, NaN when missing.
  void number(std::size_t col, uint32_t k, float v) noexcept;
  //! A cell with no value.
  void missing(std::size_t col) noexcept;
  void endRow() noexcept;

  int64_t rows() const noexcept { return m_rows; }

  //! Each column's min / max / mean / nonFinite as computeStatistics() gives
  //! them for its storage, and the overview.
  void finish(std::vector<ColumnInfo>& columns, Overview& overview);

private:
  struct Acc;
  void flushBucket() noexcept;
  void halve() noexcept;

  std::vector<Acc> m_acc;
  std::vector<int32_t> m_firstSeries;
  std::vector<Overview::Series> m_series;
  std::vector<float> m_bmin, m_bmax;
  int64_t m_maxBuckets{};
  int64_t m_bucketRows{1};
  int64_t m_inBucket{};
  int64_t m_rows{};
};

/**
 * @brief Reads the rows of a file by ranges, in the layout of its stream's
 * schema.
 *
 * Called on worker threads, never on the audio thread, possibly from several
 * at once.
 */
class SCORE_PLUGIN_DATASET_EXPORT RowSource
{
public:
  virtual ~RowSource();
  //! Rows [first, first + count) into @p out, laid out with prepareChunk().
  //! out's storage is reused: once sized, a read of as many rows does not
  //! allocate for numeric columns.
  virtual bool read(int64_t first, int64_t count, Table& out, QString& error) const = 0;
};

/**
 * @brief A file read by blocks of rows decoded whole: Parquet row groups,
 * Arrow record batches, HDF5 hyperslabs.
 *
 * A range of rows is copied from the blocks it spans; the last two decoded
 * stay, for the consecutive ranges of a block. A part of a block is decoded
 * alone where the format can (decodeRange). Blocks are decoded one at a time,
 * under the source's lock.
 */
class SCORE_PLUGIN_DATASET_EXPORT BlockRowSource : public RowSource
{
public:
  ~BlockRowSource() override;
  bool read(int64_t first, int64_t count, Table& out, QString& error) const final;

  /**
   * @brief Indexes the file: each of its @p blocks decoded once, in order,
   * for the times, the statistics and the overview.
   *
   * Every block must hold its columns as the first one with rows does
   * (integers that turn to floats in a block are floats). @p order: that of
   * the blocks' rows. Sorted: the times of a block must not go back before
   * those of the blocks before it, the rows are not sorted across blocks.
   * AsStored: a time earlier than one before plays at that one (RowOrder).
   * @p maxRows: the first rows of the file, at a block boundary; -1: all.
   * @p totalRows: for the progress, -1 if unknown.
   */
  static StreamPtr index(
      std::shared_ptr<BlockRowSource> source, int64_t blocks, int64_t maxRows,
      int64_t totalRows, RowOrder order, Progress& progress, QString& error);

protected:
  //! Block @p b as read() would read it: its rows in the order of the
  //! recipe (RowOrder). An empty table for a block without rows.
  virtual TablePtr decodeBlock(int64_t b, QString& error) const = 0;
  //! Rows [from, from + count) of block @p b as decodeBlock() would give
  //! them, decoded alone, for a format that can: read() takes them for a part
  //! of a block that is not decoded whole already. Null with no error: the
  //! format or this block cannot, and the block is decoded whole.
  virtual TablePtr
  decodeRange(int64_t b, int64_t from, int64_t count, QString& error) const;

private:
  TablePtr cached(std::size_t block, QString& error) const;

  Table m_layout;
  //! The blocks that have rows and the first row of each; one more start:
  //! the number of rows.
  std::vector<int64_t> m_blocks;
  std::vector<int64_t> m_starts;

  struct Cached
  {
    std::size_t block{};
    TablePtr table;
  };
  mutable std::mutex m_mutex;
  mutable Cached m_cache[2];
  mutable std::size_t m_next{};
};

//! A table played from its file.
struct SCORE_PLUGIN_DATASET_EXPORT Stream
{
  std::shared_ptr<const RowSource> source;
  //! The columns with their statistics, the rows, the rate and the times:
  //! all but the cells, whose blocks are empty.
  Table schema;
  Overview overview;
  //! The bytes of the texts of a row on average, besides their cells: told
  //! by the readers that know them.
  int64_t textBytes{};

  //! The bytes of the cells of a row in memory, their texts included.
  int64_t rowBytes() const noexcept;
  //! A view of the rows with these chunks loaded.
  Rows rows(const Chunk* const* chunks, int count) const noexcept;
};

//! Lays @p out out for @p count rows of @p schema's columns, every cell
//! missing, reusing its storage.
SCORE_PLUGIN_DATASET_EXPORT
void prepareChunk(const Table& schema, int64_t count, Table& out);

//! The columns of @p schema's layout: their offsets numbered in order of
//! their storage, as a table built by TableBuilder has them.
SCORE_PLUGIN_DATASET_EXPORT
void assignOffsets(std::vector<ColumnInfo>& columns) noexcept;
}
