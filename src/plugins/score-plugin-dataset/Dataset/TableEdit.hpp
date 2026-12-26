#pragma once
#include <ossia/network/value/value.hpp>

#include <QString>

class QMimeData;

#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Dataset
{
//! The contents of a cell as its column stores them: the floats of a numeric
//! or ragged cell (bit for bit), the value of a generic one.
struct Cell
{
  std::vector<float> floats;
  ossia::value value;
  //! A whole number for a column of one number per row, exactly as typed or
  //! stored (Table::exactBlocks); empty: the float says it.
  std::vector<int64_t> integers;
};

SCORE_PLUGIN_DATASET_EXPORT
Cell cellOf(const Table& t, int64_t row, int column);

//! What a column holds, in a word or two: "float", "int", "vec3", "text"...
SCORE_PLUGIN_DATASET_EXPORT
QString columnTypeText(const ColumnInfo& c);

//! Whether `c` fits the cell: as many floats as a numeric column's width.
SCORE_PLUGIN_DATASET_EXPORT
bool cellFits(const Table& t, int64_t row, int column, const Cell& c) noexcept;

/**
 * @brief A copy of `t` with one cell replaced, its statistics updated.
 *
 * Only the block of the edited column is copied: the new table shares the
 * others, and the times, with `t`. An edit costs the size of one column.
 */
SCORE_PLUGIN_DATASET_EXPORT
TablePtr withCell(const Table& t, int64_t row, int column, const Cell& c);

/**
 * @brief The cells of some columns over consecutive rows, as their columns
 * store them: what an edit of a range of cells changes, and what it undoes.
 */
struct CellRange
{
  struct Block
  {
    int32_t column{-1};
    //! Numeric: rows × width floats, a row after the other. Ragged: the lists
    //! one after the other.
    std::vector<float> floats;
    //! Ragged: rows + 1 entries, row r is floats[offsets[r], offsets[r + 1]).
    std::vector<uint64_t> offsets;
    //! Generic: one value per row.
    std::vector<ossia::value> values;
    //! Numeric columns that keep exact integers (ColumnInfo::exact): one per
    //! row, missingInteger when missing. Empty: those of the floats.
    std::vector<int64_t> integers;
  };
  int64_t firstRow{};
  int64_t rows{};
  //! Each column once
  std::vector<Block> columns;
};

//! The cells of `columns` in rows [firstRow, firstRow + rows), bit for bit;
//! empty when a column or a row is not in the table.
SCORE_PLUGIN_DATASET_EXPORT
CellRange
cellsOf(const Table& t, int64_t firstRow, int64_t rows, std::span<const int> columns);

//! Whether `r` fits the table: its rows and columns are there, each column
//! once, its blocks sized as their columns store them.
SCORE_PLUGIN_DATASET_EXPORT
bool cellsFit(const Table& t, const CellRange& r) noexcept;

//! The cell `row` (from the range's first) of block `b`.
SCORE_PLUGIN_DATASET_EXPORT
Cell cellOf(const CellRange::Block& b, const ColumnInfo& info, int64_t row);

//! Replaces cell `row` (from the range's first) of block `b`; false when `c`
//! does not fit the column (a numeric cell of another width).
SCORE_PLUGIN_DATASET_EXPORT
bool setCell(CellRange::Block& b, const ColumnInfo& info, int64_t row, const Cell& c);

/**
 * @brief A copy of `t` with the cells of `r`, the statistics of their columns
 * updated; nothing when `r` does not fit.
 *
 * As withCell: the blocks of the columns of `r` are copied once each, the
 * new table shares the others with `t`.
 */
SCORE_PLUGIN_DATASET_EXPORT
TablePtr withCells(const Table& t, const CellRange& r);

/**
 * @brief The text of a cell to edit or to copy, read back by parseCell (or
 * parseComponent for `component` >= 0, a float of a vecN cell) as the
 * same cell.
 */
SCORE_PLUGIN_DATASET_EXPORT
QString cellEditText(const Table& t, int column, int component, int64_t row);

//! What `text` typed for one float of a vecN column stores: a number, or a
//! missing float (NaN) for empty text.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<float>
parseComponent(const Table& t, int column, const QString& text, QString& error);

/**
 * @brief Cells copied as text: tab-separated when there is a tab, else
 * comma-separated, one row per line; double quotes around a cell keep its
 * separators and line breaks. A single line without a tab is one cell: the
 * whole text, so a list "[1, 2]" stays one cell, or what is in its quotes.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::vector<std::vector<QString>> parseDelimited(const QString& text);

/**
 * @brief Cells as text for other applications: tab-separated, one row per
 * line, read back by parseDelimited in the same shape.
 *
 * A cell is put in double quotes (doubled inside) when it holds a tab, a line
 * break or a double quote, or a comma when there is one column.
 */
SCORE_PLUGIN_DATASET_EXPORT
QString delimitedText(const std::vector<std::vector<QString>>& cells);

/**
 * @brief Cells on the clipboard.
 *
 * Copied from a Dataset (`exact`): their values, an invalid one for a missing
 * cell, so that they paste as they were. Else the text of other applications.
 */
struct ClipboardCells
{
  bool exact{};
  std::vector<std::vector<ossia::value>> values;
  std::vector<std::vector<QString>> text;
  //! With `values`: the cells kept exactly (Table::exactBlocks), which their
  //! value may not hold; missingInteger for the others
  std::vector<std::vector<int64_t>> integers;

  int64_t integer(std::size_t row, std::size_t column) const noexcept
  {
    return row < integers.size() && column < integers[row].size() ? integers[row][column]
                                                                  : missingInteger;
  }
  std::size_t rows() const noexcept { return exact ? values.size() : text.size(); }
  std::size_t columns(std::size_t row) const noexcept
  {
    return exact ? values[row].size() : text[row].size();
  }
};

//! The format of the values of cells copied from a Dataset.
inline constexpr const char* cellsMimeType() noexcept
{
  return "application/x-score-dataset-cells";
}

/**
 * @brief Cells of `t` copied: rows [firstRow, lastRow], one column for each
 * (column, component) of `sources` (component -1: the whole cell).
 *
 * Their values exactly, and as delimitedText for other applications; a single
 * cell as a score value too.
 */
SCORE_PLUGIN_DATASET_EXPORT
QMimeData* cellsMimeData(
    const Table& t, std::span<const std::pair<int, int>> sources, int64_t firstRow,
    int64_t lastRow);

//! The cells `mime` holds: exact ones first, else its text. Nothing when empty.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<ClipboardCells> clipboardCells(const QMimeData* mime);

//! A value copied, made a cell of `column` (an invalid value: a missing cell);
//! nothing, with `error` set, when it does not fit.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<Cell>
cellFromValue(
    const Table& t, int column, const ossia::value& v, QString& error,
    int64_t integer = missingInteger);

//! A value copied, made a float of a vecN `column`.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<float>
componentFromValue(const Table& t, int column, const ossia::value& v, QString& error);

/**
 * @brief What `text` typed in a cell of `column` stores.
 *
 * Numeric columns take numbers only: one, or as many as the column's width
 * ("1, 2" or "[1, 2]"), whole numbers in an int column, 0, 1, true or false
 * in a bool one; empty text is a missing cell. Ragged columns take a
 * list of numbers of any length. Generic columns take any value score's
 * value parser reads, else the text itself. Nothing, with `error` set, when
 * the text does not fit.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::optional<Cell>
parseCell(const Table& t, int column, const QString& text, QString& error);

//! A comparison of the cells of a column with a number.
struct FilterClause
{
  enum Op : uint8_t
  {
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    Equal,
    NotEqual
  };
  //! -1: the time of the row, in seconds.
  int column{-1};
  //! The float of a vecN column compared.
  int component{};
  Op op{Less};
  //! The number typed is a whole number: compared exactly to the exact
  //! integers of a column (Table::exactBlocks)
  bool whole{};
  double value{};
  int64_t integer{};
};

//! Rows for which every clause holds.
struct RowFilter
{
  std::vector<FilterClause> clauses;
};

/**
 * @brief `<column> <op> <number>` clauses joined by `and`.
 *
 * Ops: < <= > >= == !=. A column is named as in the table; a float of a
 * vector column as `name.0`, `name.1`...; `time` is the time of the row in
 * seconds when no column has that name. Nothing, with `error` set, when the
 * text is not such a filter.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::optional<RowFilter>
parseFilter(const Table& t, const QString& text, QString& error);

/**
 * @brief The rows where the filter holds, in order.
 *
 * A missing or non-finite cell matches no clause, `!=` included. Stops early,
 * with what it found so far, when `cancel` becomes true.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::vector<int64_t> filterRows(
    const Table& t, const RowFilter& f, const std::atomic_bool* cancel = nullptr);
}
