#pragma once
#include <Dataset/Reader.hpp>

namespace Dataset
{
/**
 * @brief Arrow IPC files (Feather version 2: .feather, .arrow, .ipc) and
 * streams (.arrows), uncompressed or compressed with LZ4 or ZSTD.
 *
 * Integers, floats and booleans are numbers, a null is NaN. Fixed-size lists
 * of numbers are vectors, other lists of numbers are lists. Strings and every
 * other type are generic values: structs are maps.
 *
 * Timestamps and dates are the candidate time columns: they are read in the
 * unit of their type whatever Recipe::timeUnit says, which only applies to a
 * time column of plain numbers or text. Not taken as the time, dates are
 * ISO 8601 text and durations are seconds.
 */
class SCORE_PLUGIN_DATASET_EXPORT ArrowReader final : public Reader
{
  SCORE_CONCRETE("2b1e8f3c-4a77-4d0e-9f59-2c6f0a8e5b14")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  //! From the time column of every record batch of a file, up to
  //! detail::spanScanRows rows.
  std::optional<int64_t> timeSpan(const QString& path, const Recipe& recipe) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;
  //! rows × columns × 4 bytes, from the footer; a stream: its size.
  int64_t memoryEstimate(const QString& path, const Recipe& recipe) const override;
  bool canStream() const noexcept override { return true; }
  bool columnsFromMetadata() const noexcept override { return true; }
  //! A file read through its footer: a range of rows is read from the
  //! record batches that hold it, only the columns asked for decoded. Streams
  //! and dictionary-encoded files cannot be streamed.
  StreamPtr openStream(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  //! The same, of a file in memory.
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress, QString& error);
};
}
