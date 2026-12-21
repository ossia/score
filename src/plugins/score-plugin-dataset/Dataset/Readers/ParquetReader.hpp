#pragma once
#include <Dataset/Reader.hpp>

namespace Dataset
{
/**
 * @brief Parquet files (.parquet, .pq), uncompressed or compressed with
 * Snappy, ZSTD, GZIP or LZ4, read one row group at a time with carquet.
 *
 * Each leaf column of the file is a column: the fields of a struct are
 * "struct.field". Integers, floats, decimals and booleans are numbers, a null
 * is NaN. Lists of numbers are lists, or vectors when they all have the same
 * length, as Parquet does not tell fixed-size lists apart. Strings are generic
 * values; nested lists and other types are left empty.
 *
 * Timestamps and dates are the candidate time columns, read in the unit of
 * their type whatever Recipe::timeUnit says.
 */
class SCORE_PLUGIN_DATASET_EXPORT ParquetReader final : public Reader
{
  SCORE_CONCRETE("8f4d0c6a-1b52-4e3a-a7c9-5e0b2d7f9a61")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  //! From the statistics of the time column, else from the column in every
  //! row group, up to detail::spanScanRows rows.
  std::optional<int64_t> timeSpan(const QString& path, const Recipe& recipe) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;
  //! rows × columns × 4 bytes, from the footer.
  int64_t memoryEstimate(const QString& path, const Recipe& recipe) const override;
  bool canStream() const noexcept override { return true; }
  bool columnsFromMetadata() const noexcept override { return true; }
  //! Row groups in time order: a range of rows is read from the row groups
  //! that hold it.
  StreamPtr openStream(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  //! The same, of a file in memory.
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress, QString& error);
};
}
