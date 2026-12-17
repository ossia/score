#pragma once
#include <ossia/network/value/value.hpp>

#include <QString>

#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

namespace Dataset
{
//! The contents of a cell as its column stores them: the floats of a numeric
//! or ragged cell (bit for bit), the value of a generic one.
struct Cell
{
  std::vector<float> floats;
  ossia::value value;
};

SCORE_PLUGIN_DATASET_EXPORT
Cell cellOf(const Table& t, int64_t row, int column);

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
  double value{};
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
