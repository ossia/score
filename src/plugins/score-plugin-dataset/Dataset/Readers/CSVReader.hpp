#pragma once
#include <Dataset/Reader.hpp>

#include <string>
#include <string_view>
#include <limits>
#include <vector>

namespace Dataset
{
/**
 * @brief Splits CSV text into records.
 *
 * RFC 4180 quoting: a quoted field may hold delimiters, newlines and doubled
 * quotes. Records end with LF, CRLF or CR. The fields stay valid until the
 * next call to next().
 */
class SCORE_PLUGIN_DATASET_EXPORT CsvTokenizer
{
public:
  CsvTokenizer(std::string_view data, char delimiter) noexcept;

  //! False at the end of the data.
  bool next(std::vector<std::string_view>& fields);
  std::size_t position() const noexcept { return m_pos; }
  //! Records read so far: the one next() just gave, from 1.
  int64_t records() const noexcept { return m_records; }
  //! The record next() just gave has a quote that is never closed.
  bool unterminated() const noexcept { return m_unterminated; }
  //! The most the record being read may hold in memory, its fields and the
  //! text of its quoted ones: past it, next() gives false, from then on
  void setLimit(int64_t bytes) noexcept { m_limit = bytes; }
  //! next() stopped at a record past the limit
  bool overLimit() const noexcept { return m_overLimit; }

private:
  struct Field
  {
    const char* data;
    std::size_t size;
    std::size_t scratch_offset;
    bool in_scratch;
  };

  std::string_view m_data;
  std::size_t m_pos{};
  int64_t m_records{};
  int64_t m_limit{std::numeric_limits<int64_t>::max()};
  char m_delim{};
  bool m_unterminated{};
  bool m_overLimit{};
  std::string m_scratch;
  std::vector<Field> m_fields;
};

//! The delimiter among , ; tab | and space that splits the first lines into
//! the most consistent number of fields. A space delimiter is any run of
//! spaces and tabs, the ones that start or end a line not counted.
SCORE_PLUGIN_DATASET_EXPORT
char detectDelimiter(std::string_view data) noexcept;

class SCORE_PLUGIN_DATASET_EXPORT CSVReader final : public Reader
{
  SCORE_CONCRETE("b2b3c0d9-3a85-4c1f-8f52-0a5a0f1d4e21")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  std::optional<Probe>
  reprobe(const QString& path, const Recipe& hint, QString& error) const override;
  ParseSettings parseSettings() const noexcept override
  {
    return {.delimiter = true, .header = true, .skipRows = true};
  }
  //! From the first and the last 64 KiB of the file; with a row limit, from
  //! the first 64 KiB only, unknown when they hold fewer rows than the limit.
  std::optional<int64_t> timeSpan(const QString& path, const Recipe& recipe) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;
  bool canStream() const noexcept override { return true; }
  bool columnsFromMetadata() const noexcept override { return true; }
  //! The rows estimated from the probe, each as wide as the header: short
  //! rows of many columns take more than their bytes
  int64_t memoryEstimate(const QString& path, const Recipe& recipe) const override;
  //! One pass that keeps the times and the position of every 1024th row:
  //! a range of rows is parsed from the nearest one before it.
  StreamPtr openStream(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  //! The same, on text already in memory. @p hint: its delimiter (0 still
  //! detects), header and skipped rows instead of the detected ones.
  static std::optional<Probe>
  probeData(std::string_view data, QString& error, const Recipe* hint = nullptr);
  //! The earliest and latest times of the rows in @p data, a window of the
  //! file that may start or end in the middle of a record. @p fromStart: the
  //! beginning of the file, whose skipped rows, header and the rows past
  //! the recipe's limit are not rows, as for read(); @p rows: the rows found.
  static std::optional<std::pair<int64_t, int64_t>> timeRange(
      std::string_view data, const Recipe& recipe, bool fromStart,
      int64_t* rows = nullptr);
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);
};
}
