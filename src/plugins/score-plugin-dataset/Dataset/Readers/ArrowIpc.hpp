#pragma once
#include <QString>

#include <score_plugin_dataset_export.h>

#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

struct ArrowSchema;
struct ArrowArrayView;

namespace Dataset::detail
{
/**
 * @brief The record batches of an Arrow IPC file (Feather v2) or stream, in
 * memory, decoded one at a time with nanoarrow.
 *
 * A file is read through its footer: the blocks of its record batches are
 * known before reading any, and only the fields asked for are decoded (and
 * decompressed). A stream, or a file with dictionary-encoded fields, is read
 * in order with nanoarrow's stream reader, which decodes every field.
 *
 * The bytes must outlive the source: decoded views point into them when the
 * file is not compressed.
 */
class ArrowIpcSource
{
public:
  ArrowIpcSource();
  ~ArrowIpcSource();
  ArrowIpcSource(const ArrowIpcSource&) = delete;
  ArrowIpcSource& operator=(const ArrowIpcSource&) = delete;

  bool open(std::string_view bytes, QString& error);

  const ArrowSchema& schema() const noexcept;
  int columnCount() const noexcept;

  //! Record batches of a file read through its footer; -1 when only reading
  //! them in order tells.
  int64_t batchCount() const noexcept;
  //! Rows of the whole file read through its footer, -1 otherwise.
  int64_t rowCount() const noexcept;

  //! Goes to record batch @p i: any batch for a file read through its
  //! footer, only the next one otherwise. False at the end, or on an error
  //! (then @p error is set).
  bool seek(int64_t i, QString& error);
  //! Offset and length in the file of record batch @p i of a file read
  //! through its footer: its metadata, then its body.
  std::pair<int64_t, int64_t> blockRange(int64_t i) const noexcept;
  //! Goes to record batch @p i, read from @p block: the bytes of
  //! blockRange(i), which must outlive the batch's columns. The bytes given to
  //! open() are then needed only for the footer.
  bool seek(int64_t i, std::string_view block, QString& error);
  //! The next record batch.
  bool next(QString& error);
  //! Rows of the current record batch.
  int64_t batchRows() const noexcept;
  //! Rows of record batch @p i of a file read through its footer, as its
  //! header says
  int64_t batchRows(int64_t i) const noexcept;

  //! Column @p c of the current record batch, decoded and validated; null
  //! (and @p error set) when it cannot be. Valid until the next seek().
  const ArrowArrayView* column(int c, QString& error);

  //! Bytes of the source consumed so far: progress for a stream.
  int64_t position() const noexcept;
  int64_t size() const noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> m;
};

//! Whether nanoarrow was built with these decompressors.
SCORE_PLUGIN_DATASET_TEST_EXPORT bool arrowHasLZ4() noexcept;
SCORE_PLUGIN_DATASET_TEST_EXPORT bool arrowHasZstd() noexcept;
}
