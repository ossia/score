#pragma once
#include <Dataset/Reader.hpp>

#include <string>
#include <string_view>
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
  char m_delim{};
  std::string m_scratch;
  std::vector<Field> m_fields;
};

//! The delimiter among , ; tab and | that splits the first lines into the
//! most consistent number of fields.
SCORE_PLUGIN_DATASET_EXPORT
char detectDelimiter(std::string_view data) noexcept;

class SCORE_PLUGIN_DATASET_EXPORT CSVReader final : public Reader
{
  SCORE_CONCRETE("b2b3c0d9-3a85-4c1f-8f52-0a5a0f1d4e21")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  //! The same, on text already in memory.
  static std::optional<Probe> probeData(std::string_view data, QString& error);
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);
};
}
