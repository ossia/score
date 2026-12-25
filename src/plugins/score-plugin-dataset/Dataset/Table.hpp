#pragma once
#include <ossia/math/safe_math.hpp>
#include <ossia/network/common/parameter_properties.hpp>
#include <ossia/network/value/value.hpp>

#include <QString>

#include <score_plugin_dataset_export.h>

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstring>
#include <limits>
#include <type_traits>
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
  //! Index in Table::numericBlocks, Table::ragged or Table::generic.
  uint32_t offset{};
  //! Numeric columns of one whole number per row whose values float32 does
  //! not all hold (beyond 2^24): index of their exact values in
  //! Table::exactBlocks; -1 for every other column.
  int32_t exact{-1};

  // Computed once when the table is built, over the finite values.
  float min{}, max{};
  double mean{};
  //! Numeric / Ragged: non-finite floats. Generic: empty cells.
  int64_t nonFinite{};

  bool operator==(const ColumnInfo&) const noexcept = default;
};

//! The columns of a table, in order
using ColumnList = std::vector<ColumnInfo>;

//! The same column names in the same order: the same outlets
SCORE_PLUGIN_DATASET_EXPORT
bool sameColumnNames(const ColumnList& a, const ColumnList& b) noexcept;

/**
 * @brief A block of a table shared between the tables made from one another.
 *
 * Read like the vector it holds. An edit of a table copies the Table, which
 * copies only pointers, then mut() copies the one block it changes: the
 * other blocks stay shared, so a cell edit costs one column.
 */
template <typename T>
class SharedVector
{
public:
  using vector_type = std::vector<T>;

  SharedVector() noexcept = default;
  SharedVector(vector_type v)
      : m_p{v.empty() ? nullptr : std::make_shared<vector_type>(std::move(v))}
  {
  }
  SharedVector& operator=(vector_type v)
  {
    *this = SharedVector{std::move(v)};
    return *this;
  }

  const vector_type& get() const noexcept { return m_p ? *m_p : empty_vector(); }
  operator const vector_type&() const noexcept { return get(); }
  operator std::span<const T>() const noexcept { return get(); }

  std::size_t size() const noexcept { return m_p ? m_p->size() : 0; }
  bool empty() const noexcept { return !m_p || m_p->empty(); }
  const T* data() const noexcept { return m_p ? m_p->data() : nullptr; }
  const T& operator[](std::size_t i) const noexcept { return (*m_p)[i]; }
  auto begin() const noexcept { return get().begin(); }
  auto end() const noexcept { return get().end(); }
  const T& front() const noexcept { return m_p->front(); }
  const T& back() const noexcept { return m_p->back(); }

  //! The vector to change: copied first when another table shares it.
  vector_type& mut()
  {
    if(!m_p)
      m_p = std::make_shared<vector_type>();
    else if(m_p.use_count() != 1)
      m_p = std::make_shared<vector_type>(*m_p);
    // Always created non-const by this class
    return const_cast<vector_type&>(*m_p);
  }

  //! What the storage is: equal for two tables that share it.
  const void* identity() const noexcept { return m_p.get(); }
  //! The storage, to keep it while something made from it is used.
  std::shared_ptr<const void> owner() const noexcept { return m_p; }

  friend bool operator==(const SharedVector& a, const SharedVector& b) noexcept
  {
    return a.m_p == b.m_p || a.get() == b.get();
  }
  friend bool operator==(const SharedVector& a, const vector_type& b) noexcept
  {
    return a.get() == b;
  }

private:
  static const vector_type& empty_vector() noexcept
  {
    static const vector_type e;
    return e;
  }
  std::shared_ptr<const vector_type> m_p;
};

/**
 * @brief The order the rows of a file with a time column play in, and when.
 *
 * A row is "late" when its time is earlier than the time of a row played
 * before it.
 *
 * - Sorted: by time, earliest first; rows at one time in their order in the
 *   file. Each plays at its time. The whole file is read to sort it; a file
 *   played from its file is not sorted.
 * - AsStored: in their order in the file, each at its time; a late row plays
 *   at once, at the time of the latest row before it. Table::time holds these
 *   play times (the running maximum of the file's times).
 * - SkipLate: in their order in the file, each at its time; a late row is
 *   left out of the table (Table::lateRows counts them).
 * - RowNumber: in their order in the file, one after the other at the rate
 *   of the recipe. The time column is not read as times: it is a column like
 *   the others, with its outlet.
 * - The Reversed ones: the same, the last row of the file first. For files
 *   written newest first.
 *
 * Saved as its number: new orders go at the end.
 */
enum class RowOrder : uint8_t
{
  Sorted,
  AsStored,
  RowNumber,
  SkipLate,
  AsStoredReversed,
  RowNumberReversed,
  SkipLateReversed
};
inline constexpr RowOrder lastRowOrder = RowOrder::SkipLateReversed;

//! The last row of the file plays first
constexpr bool isReversed(RowOrder o) noexcept
{
  return o == RowOrder::AsStoredReversed || o == RowOrder::RowNumberReversed
         || o == RowOrder::SkipLateReversed;
}
//! @p o with the first row of the file first
constexpr RowOrder forwardOrder(RowOrder o) noexcept
{
  switch(o)
  {
    case RowOrder::AsStoredReversed:
      return RowOrder::AsStored;
    case RowOrder::RowNumberReversed:
      return RowOrder::RowNumber;
    case RowOrder::SkipLateReversed:
      return RowOrder::SkipLate;
    default:
      return o;
  }
}
//! @p o, reversed or not; Sorted is never reversed (the earliest time first)
constexpr RowOrder withReversed(RowOrder o, bool reversed) noexcept
{
  switch(forwardOrder(o))
  {
    case RowOrder::AsStored:
      return reversed ? RowOrder::AsStoredReversed : RowOrder::AsStored;
    case RowOrder::RowNumber:
      return reversed ? RowOrder::RowNumberReversed : RowOrder::RowNumber;
    case RowOrder::SkipLate:
      return reversed ? RowOrder::SkipLateReversed : RowOrder::SkipLate;
    default:
      return RowOrder::Sorted;
  }
}
//! The rows play at the rate; the time column is read as a column
constexpr bool atRate(RowOrder o) noexcept
{
  return forwardOrder(o) == RowOrder::RowNumber;
}
//! A file can be played from its file in this order: its rows are those of
//! the file, in the file's order (none reversed, none left out)
constexpr bool streamable(RowOrder o) noexcept
{
  return o == RowOrder::Sorted || o == RowOrder::AsStored || o == RowOrder::RowNumber;
}

//! Records of a file that were not as they should be, read anyway (CSV: more
//! fields than the columns, a quote never closed), and parts of it that could
//! not be read. Reported, not saved.
struct MalformedRecords
{
  int64_t count{};
  //! The first of them: its record in the file, from 1, the header and the
  //! rows skipped included; -1: none.
  int64_t first{-1};
  //! A quote is never closed: the rest of the file is in one cell.
  bool unterminatedQuote{};
  //! A part of the file that could not be read and what the table lacks
  //! for it, one sentence each, as the user reads them (a workbook's styles:
  //! dates shown as numbers).
  std::vector<std::string> notes;

  void add(int64_t record, bool unterminated) noexcept
  {
    if(count++ == 0)
      first = record;
    unterminatedQuote = unterminatedQuote || unterminated;
  }
  bool operator==(const MalformedRecords&) const noexcept = default;
};

//! An imported data file. Immutable once built: shared as a TablePtr.
//! Every column has its own block, so that tables made from one another by
//! edits share the columns that did not change.
struct SCORE_PLUGIN_DATASET_EXPORT Table
{
  int64_t rows{};
  //! Nanoseconds, never decreasing: the times the rows play at (RowOrder).
  //! Empty: the rows are spaced by 1 / rate.
  SharedVector<int64_t> time;
  //! Rows per second when there is no time column.
  double rate{1.};
  std::vector<ColumnInfo> columns;

  //! Numeric columns, one block each, by the column's offset: rows × width
  //! floats, a row after the other. NaN: missing.
  std::vector<SharedVector<float>> numericBlocks;

  struct RaggedColumn
  {
    SharedVector<float> values;
    //! rows + 1 entries: row r is values[offsets[r], offsets[r + 1]).
    SharedVector<uint64_t> offsets;
    bool operator==(const RaggedColumn&) const noexcept = default;
  };
  std::vector<RaggedColumn> ragged;

  //! Generic columns: one value per row. A none value is missing.
  std::vector<SharedVector<ossia::value>> generic;

  /**
   * @brief The exact values of the integer columns float32 does not hold
   * (ColumnInfo::exact), one per row; missingInteger: missing.
   *
   * Exact up to 2^53, as the numbers the readers parse are doubles; a 64-bit
   * integer type of a columnar file, exact over its range. The column's
   * numeric block still holds the values as floats: drawing, interpolation
   * and GPU outputs read those. Cells, edits, saving and the values sent use
   * these: a column of type INT (every value fits an int, 32 bits) sends them
   * exactly, a column of type FLOAT (one does not) sends the nearest float,
   * the closest an ossia value holds to them. Not kept for a table played
   * from its file.
   */
  std::vector<SharedVector<int64_t>> exactBlocks;

  //! What the reader could not read as it was, if anything
  MalformedRecords malformed;
  //! Rows left out by RowOrder::SkipLate: their time was earlier than that of
  //! a row before them. Reported, not saved.
  int64_t lateRows{};

  std::span<const float> numeric(std::size_t col, int64_t row) const noexcept
  {
    const auto& c = columns[col];
    return {numericBlocks[c.offset].data() + row * c.width, c.width};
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

  //! The exact value of a cell of a column that has them (ColumnInfo::exact),
  //! missingInteger when missing; nullptr for the other columns.
  const int64_t* exact(std::size_t col, int64_t row) const noexcept
  {
    const int32_t e = columns[col].exact;
    return e < 0 ? nullptr : exactBlocks[e].data() + row;
  }

  //! The cell as the value the column emits. Allocates for lists:
  //! for the GUI and the tests, not for the audio thread.
  ossia::value value(std::size_t col, int64_t row) const;

  //! Checks that every size and offset is consistent: a table read from a
  //! document is validated before anything indexes into it.
  bool valid() const noexcept;
};

using TablePtr = std::shared_ptr<const Table>;

//! A missing cell of Table::exactBlocks
inline constexpr int64_t missingInteger = INT64_MIN;

//! An integer float32 does not hold exactly
constexpr bool beyondFloat(int64_t v) noexcept
{
  return v > (int64_t(1) << 24) || v < -(int64_t(1) << 24);
}

//! An exact cell (Table::exactBlocks) as a column of @p type emits it: an int
//! for INT, its nearest float otherwise; none when missing.
SCORE_PLUGIN_DATASET_EXPORT
ossia::value exactValue(int64_t v, ossia::val_type type) noexcept;

//! A missing number (NaN) to return by value. Its bits are hidden from the
//! optimizer: under -ffast-math a NaN constant can be folded into another
//! number, and a select between a value and a NaN into the value.
template <typename T>
  requires(std::same_as<T, float> || std::same_as<T, double>)
inline T missingNumber() noexcept
{
  using U = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
  U bits = sizeof(T) == 4 ? U(0x7fc00000u) : U(0x7ff8000000000000ull);
#if defined(__GNUC__) || defined(__clang__)
  asm("" : "+r"(bits));
#endif
  T f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

namespace detail
{
SCORE_PLUGIN_DATASET_EXPORT
int64_t decodeLimit() noexcept;

//! What a file read whole on this thread may hold, the checks of what it
//! says it holds included: decodeLimit(), or the limit of the innermost
//! TableLimit alive on it
SCORE_PLUGIN_DATASET_EXPORT
int64_t tableLimit() noexcept;

//! While it lives, the files read on this thread may hold up to @p bytes: a
//! file the user asked to read whole past the memory budget
class SCORE_PLUGIN_DATASET_EXPORT TableLimit
{
public:
  explicit TableLimit(int64_t bytes) noexcept;
  ~TableLimit();
  TableLimit(const TableLimit&) = delete;
  TableLimit& operator=(const TableLimit&) = delete;

private:
  int64_t m_previous;
};

//! What the times of the rows of a stream take at most, held whole in memory
//! whatever the memory budget: maxDecodedBatch, or the limit of the innermost
//! TimeIndexLimit alive on this thread
SCORE_PLUGIN_DATASET_TEST_EXPORT
int64_t timeIndexLimit() noexcept;
//! The most rows whose times a stream opened on this thread indexes
SCORE_PLUGIN_DATASET_TEST_EXPORT
int64_t maxIndexedTimes() noexcept;
//! The error of a stream whose times go past timeIndexLimit()
SCORE_PLUGIN_DATASET_TEST_EXPORT
QString timesNotIndexed();

//! While it lives, the time index of a stream opened on this thread may take
//! up to @p bytes
class SCORE_PLUGIN_DATASET_TEST_EXPORT TimeIndexLimit
{
public:
  explicit TimeIndexLimit(int64_t bytes) noexcept;
  ~TimeIndexLimit();
  TimeIndexLimit(const TimeIndexLimit&) = delete;
  TimeIndexLimit& operator=(const TimeIndexLimit&) = delete;

private:
  int64_t m_previous;
};

/**
 * @brief What a table being read takes, all its columns together, against
 * decodeLimit(): charged before it is allocated.
 *
 * What the contents of a file make, not its length: lists padded to the
 * widest of their column, a text a dictionary repeats in every row, cells
 * of keys a row does not have. Once refused, refused for good.
 */
class DecodeBudget
{
public:
  DecodeBudget() noexcept
      : m_limit{std::max<int64_t>(tableLimit(), 0)}
  {
  }

  //! @p bytes more; false, now and from then on, past the limit
  bool charge(int64_t bytes) noexcept
  {
    if(m_over)
      return false;
    if(bytes <= 0)
      return true;
    if(bytes > m_limit - m_used)
    {
      m_over = true;
      m_needed = bytes > std::numeric_limits<int64_t>::max() - m_used
                     ? std::numeric_limits<int64_t>::max()
                     : m_used + bytes;
      return false;
    }
    m_used += bytes;
    return true;
  }
  //! Bytes given back: what a column held before it changed its kind
  void release(int64_t bytes) noexcept
  {
    m_used -= std::clamp<int64_t>(bytes, 0, m_used);
  }
  //! The bytes that still fit
  int64_t room() const noexcept { return m_over ? 0 : m_limit - m_used; }
  bool exceeded() const noexcept { return m_over; }
  int64_t used() const noexcept { return m_used; }
  //! What was asked for when it was refused
  int64_t needed() const noexcept { return m_needed; }
  int64_t limit() const noexcept { return m_limit; }

private:
  int64_t m_limit{};
  int64_t m_used{};
  int64_t m_needed{};
  bool m_over{};
};

//! The bytes @p v takes, what its texts, lists and maps hold included
SCORE_PLUGIN_DATASET_EXPORT
int64_t valueBytes(const ossia::value& v) noexcept;
}

//! Grows or shrinks @p v to @p size floats; the new ones are missing (NaN).
//! Written in place: under -ffast-math a NaN passed or returned by value is
//! folded into another number.
inline void resizeMissing(std::vector<float>& v, std::size_t size)
{
  const auto old = v.size();
  v.resize(size);
  for(auto i = old; i < size; i++)
    ossia::safe_set_nan(v[i]);
}

//! Same rows, columns, statistics and values. Floats are compared bit by bit,
//! so a NaN equals the same NaN.
SCORE_PLUGIN_DATASET_EXPORT
bool sameContents(const Table& lhs, const Table& rhs) noexcept;

/**
 * @brief @p t made of the columns @p cols, found by name: each column of
 * @p t keeps its cells, shared, and a column @p t lacks has no value in any
 * row. The columns of @p t not in @p cols are left out.
 */
SCORE_PLUGIN_DATASET_EXPORT
TablePtr conformTable(const TablePtr& t, const ColumnList& cols);

//! The floats of a numeric cell as a value of the column's type; none when
//! they are all NaN. Allocates only for LIST.
SCORE_PLUGIN_DATASET_EXPORT
ossia::value numericValue(std::span<const float> v, ossia::val_type type);

//! Fills each column's min / max / mean / nonFinite.
SCORE_PLUGIN_DATASET_EXPORT
void computeStatistics(Table& t) noexcept;
//! Those of one column.
SCORE_PLUGIN_DATASET_EXPORT
void computeStatistics(Table& t, std::size_t column) noexcept;

//! Puts the rows of @p t in the order of its time column, one row per time:
//! rows at the same time keep their order. Nothing when it is sorted.
SCORE_PLUGIN_DATASET_EXPORT
void sortRowsByTime(Table& t);

//! The times of @p v as rows in their order play them: each one at least the
//! one before it. True when one was earlier than one before it.
SCORE_PLUGIN_DATASET_EXPORT
bool playTimesInOrder(std::span<int64_t> v) noexcept;

//! Keeps the rows @p rows of @p t, in this order: indices of rows of @p t,
//! each at most once. The time column and every block follow.
SCORE_PLUGIN_DATASET_EXPORT
void gatherRows(Table& t, std::span<const int64_t> rows);

//! The rows of @p t, in their file order with the times of the file (if
//! any), put in @p order (RowOrder): reversed, sorted, late rows left out,
//! or kept with the play times.
SCORE_PLUGIN_DATASET_EXPORT
void applyRowOrder(Table& t, RowOrder order);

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
  //! The order of the rows of the table finalized; Sorted by default.
  void setOrder(RowOrder o) noexcept { m_order = o; }

  void number(std::size_t col, double v, bool integral);
  //! An integer of the file, kept exactly beyond 2^53 too
  void integer(std::size_t col, int64_t v);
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

  //! What the columns take, all together, before they are allocated: past
  //! the memory budget, the cells given are not kept, and finalize() gives
  //! no table.
  const detail::DecodeBudget& budget() const noexcept { return m_budget; }
  bool overBudget() const noexcept { return m_budget.exceeded(); }
  //! Room for @p bytes a reader is about to take to give a cell: false, and
  //! the budget refused, past it
  bool admit(int64_t bytes) noexcept
  {
    if(bytes <= m_budget.room())
      return true;
    m_budget.charge(bytes);
    return false;
  }

  //! Puts the rows in the order set (applyRowOrder) and computes the
  //! statistics. None past the memory budget (overBudget()).
  std::shared_ptr<Table> finalize();

private:
  struct Column;
  //! False past the budget
  bool fill(Column& c);
  bool toRagged(Column& c);
  bool toGeneric(Column& c);
  //! Room for @p n more elements of @p elem bytes after @p used ones
  int64_t capacityFor(int64_t used, int64_t n, int64_t elem) const noexcept;
  void append(std::size_t col, double v, bool integral, const int64_t* exact);
  //! The exact value of the number @p v just appended to a numeric column:
  //! @p exact when the file gives it
  void noteExact(Column& c, double v, const int64_t* exact);

  std::vector<Column> m_cols;
  std::vector<int64_t> m_time;
  detail::DecodeBudget m_budget;
  int64_t m_rows{};
  double m_rate{1.};
  RowOrder m_order{RowOrder::Sorted};
  bool m_hasTime{};
};
}
