#pragma once
#include <Dataset/Reader.hpp>

#include <ossia/math/safe_math.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

/**
 * Shared by the readers of columnar files (Arrow IPC / Feather, Parquet): the
 * file says the type of each column before any row is read, so each column of
 * the table is given its tier once and filled a batch of rows at a time.
 */
namespace Dataset::detail
{
//! Sets @p f to NaN, a missing number. In place: under -ffast-math a NaN
//! returned or passed by value can be folded into another number.
inline void setMissing(float& f) noexcept
{
  ossia::safe_set_nan(f);
}

//! Appends @p n missing numbers to @p v.
inline void appendMissing(std::vector<float>& v, std::size_t n)
{
  resizeMissing(v, v.size() + n);
}

//! The unit of a native time type, as a multiple of nanoseconds.
enum class NativeTime : uint8_t
{
  None,
  //! A date or a date and time since the epoch
  Date,
  //! A duration or a time of day: no date
  Duration
};

//! How a column of the file is read.
struct ColumnPlan
{
  enum Kind : uint8_t
  {
    Number,  //!< integers, floats: one float per row
    Boolean, //!< one float per row, emitted as bool
    Fixed,   //!< lists of `width` numbers: `width` floats per row
    List,    //!< lists of numbers of any length: Ragged
    Time,    //!< native date / time / duration: see `time`
    Text,    //!< strings: Generic
    Other    //!< anything else: Generic, as the reader can make it
  } kind{Number};

  NativeTime time{NativeTime::None};
  //! Time: nanoseconds per unit of the stored integer
  int64_t nsPerUnit{1};
  //! Fixed: the length of the lists
  uint32_t width{1};
  //! Number: the file's integers, which are emitted as int while they fit
  bool integral{};
  //! List: equal lengths make a Fixed column. For formats whose schema cannot
  //! tell fixed-size lists apart (Parquet), as JSON arrays of numbers are read.
  bool fixedIfUniform{};

  std::string name;
  std::string unit;
};

/**
 * @brief Roughly the bytes a table of @p rows rows of the columns @p cols of
 * @p plans holds once read: what Reader::memoryEstimate compares with the
 * memory budget.
 *
 * Lists, text and other values add their contents, which the plans do not
 * tell: @p variableBytes, the bytes the file stores them in. Saturates.
 */
SCORE_PLUGIN_DATASET_EXPORT
int64_t columnarEstimate(
    std::span<const ColumnPlan> plans, std::span<const int> cols, int64_t rows,
    bool timeColumn, int64_t variableBytes) noexcept;

//! Lists, text and other values: cells whose size the plan does not tell.
SCORE_PLUGIN_DATASET_EXPORT
bool variableSize(const ColumnPlan& p) noexcept;

//! The epoch-based unit of the dialog that a native time unit stands for.
SCORE_PLUGIN_DATASET_EXPORT
TimeUnit suggestedUnit(const ColumnPlan& p) noexcept;

//! "2024-03-01T12:30:00.125Z": a date as nanoseconds since the epoch, to
//! the nanosecond when it has a fraction, without one otherwise. "" when out
//! of the range of years 0 to 9999.
SCORE_PLUGIN_DATASET_EXPORT
std::string formatIso8601(int64_t ns, bool dateOnly = false);

//! IEEE 754 half precision to single precision.
SCORE_PLUGIN_DATASET_EXPORT
float halfToFloat(uint16_t h) noexcept;

/**
 * @brief The columns of a table being read, appended a batch at a time.
 *
 * Each column is given its tier when it is added. The reader appends exactly
 * `n` rows to every column for a batch of `n` rows, then calls endBatch(n).
 */
class SCORE_PLUGIN_DATASET_EXPORT ColumnarTable
{
public:
  struct Column
  {
    ColumnInfo info;
    ColumnPlan plan;
    std::vector<float> flat;
    std::vector<float> values;
    std::vector<uint64_t> offsets;
    std::vector<ossia::value> gen;
    //! Integers beyond int32 seen: the column is emitted as float
    bool wide{};
    //! Integers beyond float32 seen: their exact values, one per row
    //! (keepExact, Table::exactBlocks)
    std::vector<int64_t> exact;
    bool exactOn{};
    //! A value that has no exact integer: none kept
    bool exactLost{};
    //! The table's: what texts, lists and other values hold, charged by
    //! the reader before they are made (ColumnarTable::budget())
    detail::DecodeBudget* budget{};

    //! Room for @p bytes more; false past the memory budget
    bool charge(int64_t bytes) noexcept { return !budget || budget->charge(bytes); }
  };

  /**
   * @brief After the floats of the rows [base, base + n) of a Number column
   * were appended from integers, `get(i)` the integer of the row base + i
   * (missing rows NaN in the floats): keeps them exactly once one does not
   * survive float32. A column that gets rows another way loses them at
   * finish().
   */
  template <typename Get>
  static void keepExact(Column& c, std::size_t base, int64_t n, Get get)
  {
    // Not on yet: the rows before are its floats, taken when it turns on
    if(c.info.width != 1 || !c.plan.integral || c.exactLost
       || (c.exactOn && c.exact.size() != base))
      return;
    if(!c.exactOn)
    {
      bool beyond = false;
      for(int64_t i = 0; i < n && !beyond; i++)
        beyond = !ossia::safe_isnan(c.flat[base + i]) && beyondFloat(int64_t(get(i)));
      if(!beyond)
        return;
      // The rows before: whole numbers float32 holds, or missing
      c.exact.reserve(c.flat.capacity());
      for(std::size_t r = 0; r < base; r++)
        c.exact.push_back(ossia::safe_isnan(c.flat[r]) ? missingInteger : int64_t(c.flat[r]));
      c.exactOn = true;
    }
    for(int64_t i = 0; i < n; i++)
    {
      if(ossia::safe_isnan(c.flat[base + i]))
      {
        c.exact.push_back(missingInteger);
        continue;
      }
      const int64_t v = get(i);
      if(v == missingInteger)
      {
        c.exact = {};
        c.exactOn = false;
        c.exactLost = true;
        return;
      }
      c.exact.push_back(v);
    }
  }

  //! The column that a cell of @p plan goes to.
  std::size_t addColumn(const ColumnPlan& plan, std::string name, std::string unit);
  void setTimeColumn(bool t) noexcept { m_hasTime = t; }
  //! The order of the rows of the table finished; Sorted by default.
  void setOrder(RowOrder o) noexcept { m_order = o; }
  //! The rows are a part of the file: none of them having a time is no error.
  void setPart(bool p) noexcept { m_part = p; }
  bool hasTime() const noexcept { return m_hasTime; }
  void reserve(int64_t rows);

  Column& column(std::size_t i) noexcept { return m_cols[i]; }
  std::size_t columnCount() const noexcept { return m_cols.size(); }

  //! The times of the rows of the batch, appended by the reader; a row
  //! without a time (missing, or out of range) is marked in timeMissing().
  std::vector<int64_t>& time() noexcept { return m_time; }
  std::vector<uint8_t>& timeMissing() noexcept { return m_timeMissing; }

  int64_t rows() const noexcept { return m_rows; }
  //! Counts what the batch of @p n rows added to the columns against the
  //! memory budget
  void endBatch(int64_t n) noexcept;
  //! Counts what the columns hold now, in the middle of a batch
  void tally() noexcept;
  //! What a row takes at least in the columns and the time: lists, texts
  //! and other values hold more
  int64_t rowBytes() const noexcept;

  //! What all the columns take, with the cells' contents the readers
  //! charge: past the memory budget, finish() gives no table
  detail::DecodeBudget& budget() noexcept { return *m_budget; }
  bool overBudget() const noexcept { return m_budget->exceeded(); }

  //! Drops the rows without time, puts the rows in the order set
  //! (applyRowOrder), chooses the emitted types and computes the statistics.
  TablePtr finish(double rate, QString& error);

private:
  //! Where it stays when the table is moved: the columns point to it
  std::unique_ptr<detail::DecodeBudget> m_budget{std::make_unique<detail::DecodeBudget>()};
  std::vector<Column> m_cols;
  std::vector<int64_t> m_time;
  std::vector<uint8_t> m_timeMissing;
  int64_t m_rows{};
  //! The bytes of the columns counted by endBatch()
  int64_t m_counted{};
  RowOrder m_order{RowOrder::Sorted};
  bool m_hasTime{};
  bool m_part{};
};

/**
 * @brief The probe of a table read with every column of a columnar file:
 * probeFromTable(), then the first native date column as the suggested time
 * column, with the unit of its type.
 *
 * @p plans: one per column of @p t.
 */
SCORE_PLUGIN_DATASET_EXPORT
Probe probeColumnar(const Table& t, std::span<const ColumnPlan> plans, const QString& format);
}
