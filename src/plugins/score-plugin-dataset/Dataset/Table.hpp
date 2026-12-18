#pragma once
#include <ossia/math/safe_math.hpp>
#include <ossia/network/common/parameter_properties.hpp>
#include <ossia/network/value/value.hpp>

#include <score_plugin_dataset_export.h>

#include <bit>
#include <concepts>
#include <cstring>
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

  // Computed once when the table is built, over the finite values.
  float min{}, max{};
  double mean{};
  //! Numeric / Ragged: non-finite floats. Generic: empty cells.
  int64_t nonFinite{};

  bool operator==(const ColumnInfo&) const noexcept = default;
};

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

//! An imported data file. Immutable once built: shared as a TablePtr.
//! Every column has its own block, so that tables made from one another by
//! edits share the columns that did not change.
struct SCORE_PLUGIN_DATASET_EXPORT Table
{
  int64_t rows{};
  //! Nanoseconds, sorted. Empty: the rows are spaced by 1 / rate.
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

  //! The cell as the value the column emits. Allocates for lists:
  //! for the GUI and the tests, not for the audio thread.
  ossia::value value(std::size_t col, int64_t row) const;

  //! Checks that every size and offset is consistent: a table read from a
  //! document is validated before anything indexes into it.
  bool valid() const noexcept;
};

using TablePtr = std::shared_ptr<const Table>;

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
