#pragma once
#include <Dataset/Reader.hpp>

namespace Dataset
{
/**
 * @brief JSON tables: an array of objects (one per row), an object of arrays
 * (one per column), an array of arrays (rows; the first one may be the names)
 * or an array of values (one column).
 *
 * Numbers and booleans go to the numeric tier, arrays of numbers to the
 * numeric tier when they all have the same length and to the ragged tier
 * otherwise; strings, objects and mixed arrays become generic values.
 *
 * JSON Lines (.jsonl, .ndjson): one such value per line, each line a row:
 * objects give a column per key, in the order the keys first appear, arrays
 * a column per position (the first line may be the names), other values one
 * column. Read line by line; blank lines are skipped.
 */
class SCORE_PLUGIN_DATASET_EXPORT JSONDataReader final : public Reader
{
  SCORE_CONCRETE("6f0f6a3c-5a0e-4c64-9b8a-0f6f7e0d7c11")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  //! With the header of @p hint: the first array of an array of arrays read
  //! as the names or as a row.
  std::optional<Probe>
  reprobe(const QString& path, const Recipe& hint, QString& error) const override;
  //! The header, for arrays of arrays
  ParseSettings parseSettings() const noexcept override { return {.header = true}; }
  //! JSON Lines: from the lines at the start and at the end of the file
  std::optional<int64_t>
  timeSpan(const QString& path, const Recipe& recipe) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;
  //! A document: what it takes parsed, its values and texts; JSON lines:
  //! the file, read one line at a time
  int64_t memoryEstimate(const QString& path, const Recipe& recipe) const override;
  //! A document larger than a probe: of the part of it a probe reads, not
  //! parsed whole
  std::optional<ColumnList>
  columns(const QString& path, const Recipe& recipe, QString& error) const override;

  static std::optional<Probe>
  probeData(std::string_view data, QString& error, const Recipe* hint = nullptr);
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);

  //! A file of JSON Lines, by its extension
  static bool isLines(const QString& path) noexcept;
  static std::optional<Probe>
  probeLines(std::string_view data, QString& error, const Recipe* hint = nullptr);
  static TablePtr readLines(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);
};
}
