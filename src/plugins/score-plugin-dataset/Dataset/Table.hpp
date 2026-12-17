#pragma once
#include <ossia/network/common/parameter_properties.hpp>
#include <ossia/network/value/value.hpp>

#include <score_plugin_dataset_export.h>

#include <bit>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Dataset
{
// The embedded binary encoding and the DataStream format write the blocks as
// they are in memory.
static_assert(std::endian::native == std::endian::little);

//! Where the values of a column live in a Table.
enum class Storage : uint8_t
{
  Numeric, //!< floats in the row-major block, `width` per row
  Ragged,  //!< lists of floats of any length, in Table::ragged
  Generic  //!< any ossia::value, in Table::generic
};

struct ColumnInfo
{
  std::string name;
  std::string unit;
  Storage storage{Storage::Numeric};
  //! The type the values had in the file: they are emitted as such.
  ossia::val_type type{ossia::val_type::FLOAT};
  //! Numeric: floats per row.
  uint32_t width{1};
  //! Numeric: first float of the column in a row of the block.
  //! Ragged / Generic: index in Table::ragged / Table::generic.
  uint32_t offset{};

  // Computed once when the table is built, over the finite values.
  float min{}, max{};
  double mean{};
  //! Numeric / Ragged: non-finite floats. Generic: empty cells.
  int64_t nonFinite{};

  bool operator==(const ColumnInfo&) const noexcept = default;
};

//! An imported data file. Immutable once built: shared as a TablePtr.
struct SCORE_PLUGIN_DATASET_EXPORT Table
{
  int64_t rows{};
  //! Nanoseconds, sorted. Empty: the rows are spaced by 1 / rate.
  std::vector<int64_t> time;
  //! Rows per second when there is no time column.
  double rate{1.};
  std::vector<ColumnInfo> columns;

  //! Numeric columns, row-major: rows × stride floats. NaN: missing.
  uint32_t stride{};
  std::vector<float> block;

  struct RaggedColumn
  {
    std::vector<float> values;
    //! rows + 1 entries: row r is values[offsets[r], offsets[r + 1]).
    std::vector<uint64_t> offsets;
    bool operator==(const RaggedColumn&) const noexcept = default;
  };
  std::vector<RaggedColumn> ragged;

  //! Generic columns: one value per row. A none value is missing.
  std::vector<std::vector<ossia::value>> generic;

  std::span<const float> numeric(std::size_t col, int64_t row) const noexcept
  {
    const auto& c = columns[col];
    return {block.data() + row * stride + c.offset, c.width};
  }

  std::span<const float> list(std::size_t col, int64_t row) const noexcept
  {
    const auto& r = ragged[columns[col].offset];
    return {r.values.data() + r.offsets[row], r.values.data() + r.offsets[row + 1]};
  }

  const ossia::value& any(std::size_t col, int64_t row) const noexcept
  {
    return generic[columns[col].offset][row];
  }

  //! The cell as the value the column emits. Allocates for lists:
  //! for the GUI and the tests, not for the audio thread.
  ossia::value value(std::size_t col, int64_t row) const;

  //! Checks that every size and offset is consistent: a table read from a
  //! document is validated before anything indexes into it.
  bool valid() const noexcept;
};

using TablePtr = std::shared_ptr<const Table>;

//! Same rows, columns, statistics and values. Floats are compared bit by bit,
//! so a NaN equals the same NaN.
SCORE_PLUGIN_DATASET_EXPORT
bool sameContents(const Table& lhs, const Table& rhs) noexcept;

//! The floats of a numeric cell as a value of the column's type; none when
//! they are all NaN. Allocates only for LIST.
SCORE_PLUGIN_DATASET_EXPORT
ossia::value numericValue(std::span<const float> v, ossia::val_type type);

//! Fills each column's min / max / mean / nonFinite.
SCORE_PLUGIN_DATASET_EXPORT
void computeStatistics(Table& t) noexcept;

/**
 * @brief Builds a Table row by row; used by the readers.
 *
 * Each row sets the cells it has, then calls endRow(): a cell that was not set
 * is missing. A column starts numeric and is demoted, by itself, when a cell
 * does not fit: to Ragged when lists of numbers change length, to Generic for
 * text, maps and mixed types.
 */
class SCORE_PLUGIN_DATASET_EXPORT TableBuilder
{
public:
  explicit TableBuilder(std::size_t columns);
  ~TableBuilder();
  TableBuilder(const TableBuilder&) = delete;
  TableBuilder& operator=(const TableBuilder&) = delete;

  void setName(std::size_t col, std::string name);
  void setUnit(std::size_t col, std::string unit);
  void reserve(int64_t rows);
  void setRate(double rate) noexcept { m_rate = rate; }

  void number(std::size_t col, double v, bool integral);
  void boolean(std::size_t col, bool v);
  void list(std::size_t col, std::span<const float> v);
  void text(std::size_t col, std::string_view v);
  void value(std::size_t col, ossia::value v);
  void missing(std::size_t col);
  //! Once a row sets a time, every row must.
  void time(int64_t ns);
  void endRow();

  int64_t rows() const noexcept { return m_rows; }
  std::size_t columnCount() const noexcept;

  //! Sorts the rows by time when needed and computes the statistics.
  std::shared_ptr<Table> finalize();

private:
  struct Column;
  void fill(Column& c);
  void toRagged(Column& c);
  void toGeneric(Column& c);

  std::vector<Column> m_cols;
  std::vector<int64_t> m_time;
  int64_t m_rows{};
  double m_rate{1.};
  bool m_hasTime{};
};
}
