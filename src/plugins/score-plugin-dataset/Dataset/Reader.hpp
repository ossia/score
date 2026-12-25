#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <ossia/network/common/parameter_properties.hpp>

#include <QSet>
#include <QString>

#include <Dataset/Stream.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <atomic>
#include <functional>
#include <limits>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Dataset
{
//! "The table takes more than … bytes once read, past the memory budget":
//! what a reader says when @p b was refused.
SCORE_PLUGIN_DATASET_EXPORT
QString budgetError(const detail::DecodeBudget& b);

//! How the cells of the time column are read. The Epoch units, Iso8601 and
//! CompactDate are absolute dates; the others are durations from the start
//! of the recording.
//! SampleIndex: whole numbers counting samples at Recipe::rate per second,
//! with gaps where samples are not in the file.
//! Iso8601: "2024-03-01T12:30:00Z" and its shorter forms, down to "2024-03"
//! and "2024" (parseIso8601).
//! CompactDate: dates as digits without separators, numbers or text, UTC:
//! YYYYMMDD, YYYYMMDDHH, YYYYMMDDHHMM, YYYYMMDDHHMMSS (parseCompactDate).
//! Saved as its number: new units go at the end.
enum class TimeUnit : uint8_t
{
  Seconds,
  Milliseconds,
  Microseconds,
  Nanoseconds,
  EpochSeconds,
  EpochMilliseconds,
  EpochMicroseconds,
  EpochNanoseconds,
  Iso8601,
  SampleIndex,
  CompactDate
};
inline constexpr TimeUnit lastTimeUnit = TimeUnit::CompactDate;
constexpr bool isAbsolute(TimeUnit u) noexcept
{
  return (u >= TimeUnit::EpochSeconds && u <= TimeUnit::Iso8601)
         || u == TimeUnit::CompactDate;
}

//! Saved with the file reference: reading the file again with it gives the
//! same table.
struct Recipe
{
  QString format; //!< "csv", "json", "npy", ...: a Reader's format()
  char delimiter{0}; //!< 0: detect
  bool header{true};
  int skipRows{0};
  QString sheetOrDataset; //!< xlsx sheet, hdf5 dataset path
  int timeColumn{-1};     //!< in the file's columns; -1: no time column
  TimeUnit timeUnit{TimeUnit::Seconds};
  //! Rows per second when there is no time column; samples per second of a
  //! SampleIndex time column.
  double rate{1.};
  std::vector<int> columns; //!< the file's columns to read; empty: all
  int64_t maxRows{-1};
  //! The order the rows play in, and when (RowOrder), when there is a time
  //! column
  RowOrder order{RowOrder::Sorted};

  bool operator==(const Recipe&) const noexcept = default;
};

//! The recipe a reader is given for @p r: at the rate (atRate()) the time
//! column is read as a column like the others, first when the columns are
//! listed, and the rows are at the rate; otherwise @p r.
SCORE_PLUGIN_DATASET_EXPORT
Recipe readRecipe(const Recipe& r);

//! At the rate (atRate()) with a time column, the index of the time
//! column among the columns of the table readRecipe(@p r) reads; -1
//! otherwise.
SCORE_PLUGIN_DATASET_EXPORT
int timeColumnInTable(const Recipe& r) noexcept;

//! The beginning of a file: enough for an import dialog.
struct Probe
{
  std::vector<std::string> names;
  std::vector<ossia::val_type> types;
  //! Rows of cells as text
  std::vector<std::vector<std::string>> preview;
  Recipe suggested;
  //! Nothing but the default decided the time unit: integers without a unit
  //! in their name could be seconds, milliseconds or frames.
  bool timeUnitAmbiguous{};
  //! The first row was taken as a header but every column holds text: it may
  //! as well be data.
  bool headerAmbiguous{};
  //! The tables of the file, for formats that hold several (sheets,
  //! datasets): the names Recipe::sheetOrDataset takes. The rest of the probe
  //! is of suggested.sheetOrDataset. Empty for formats of one table.
  std::vector<QString> parts;
  //! What each of the parts holds, for the user choosing one: its rows,
  //! columns and type ("131,072 rows, float64"). As many as parts, or
  //! empty; an empty one: nothing more than the name to show.
  std::vector<QString> partDetails;
  //! The unit of each column, when the file gives one; empty: none known
  std::vector<std::string> units;
  //! In the rows probed
  MalformedRecords malformed;
  //! The bytes of a probed row on average, for files of a row per line: the
  //! rows of a longer file are estimated from it. 0: not known.
  double bytesPerRow{};
  //! The rows of the whole file, when its header or footer gives them, not
  //! read here. -1: not known.
  int64_t rows{-1};
};

//! A cell of Probe::preview as the times and numbers of a column of @p type
//! are parsed: a number the file writes with a decimal comma has a point.
SCORE_PLUGIN_DATASET_EXPORT
std::string previewCell(const std::string& cell, ossia::val_type type);

//! The settings of a Recipe a reader reads files with, besides the part and
//! the columns: what an import dialog offers.
struct ParseSettings
{
  bool delimiter{}; //!< Recipe::delimiter
  bool header{};    //!< Recipe::header
  bool skipRows{};  //!< Recipe::skipRows
};

//! Shared between a reader on a worker thread and the GUI.
namespace detail
{
//! The readers are being destroyed: every read in flight stops
SCORE_PLUGIN_DATASET_EXPORT
bool readersClosing() noexcept;
}

struct Progress
{
  std::atomic<int64_t> done{};
  std::atomic<int64_t> total{};
  std::atomic_bool cancel{};

  bool cancelled() const noexcept
  {
    return cancel.load(std::memory_order_relaxed) || detail::readersClosing();
  }
  void set(int64_t d, int64_t t) noexcept
  {
    total.store(t, std::memory_order_relaxed);
    done.store(d, std::memory_order_relaxed);
  }
};

/// Time parsing ///

//! What a number of the time column is: its unit, and for SampleIndex the
//! samples per second. A unit alone has no rate: sample indices then read as
//! nothing.
struct TimeFormat
{
  TimeUnit unit{TimeUnit::Seconds};
  double rate{0.};

  constexpr TimeFormat() noexcept = default;
  constexpr TimeFormat(TimeUnit u, double r = 0.) noexcept
      : unit{u}
      , rate{r}
  {
  }
  static constexpr TimeFormat of(const Recipe& r) noexcept
  {
    return {r.timeUnit, r.rate};
  }
};

//! What the records that could not be read as they are became, and the parts
//! of the file that could not be read, a line each, for the import summary
//! and the inspector; empty when there are none.
SCORE_PLUGIN_DATASET_EXPORT
QString malformedText(const MalformedRecords& m);

//! A duration or date in @p f, as nanoseconds. nullopt if out of range, or
//! a sample index without a positive finite rate.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<int64_t> toNanoseconds(double v, TimeFormat f) noexcept;
//! Exact for integers; for sample indices, at a whole-number rate.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<int64_t> toNanoseconds(int64_t v, TimeFormat f) noexcept;

//! ISO-8601 date as nanoseconds since the Unix epoch: "2024-03-01",
//! "2024-03-01T12:30:00", "2024-03-01 12:30:00.125", with "Z" or "+02:00";
//! the reduced forms "2024-03" (its first day) and "2024" (its first day).
//! A date without offset is taken as UTC.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<int64_t> parseIso8601(std::string_view s) noexcept;

//! A date written as digits only, UTC, as nanoseconds since the Unix epoch:
//! YYYYMMDD (8 digits), YYYYMMDDHH (10), YYYYMMDDHHMM (12) or YYYYMMDDHHMMSS
//! (14), years 1000 to 9999. Each field must be valid: month 1-12, a day of
//! that month, hour 0-23, minute 0-59, second 0-60.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<int64_t> parseCompactDate(std::string_view s) noexcept;

//! The error of a stream whose rows go back in time while its recipe sorts
//! them: what the process looks for to offer the file order instead.
SCORE_PLUGIN_DATASET_EXPORT
QString rowsNotInTimeOrder();

//! The error of a stream asked for in an order it cannot play (streamable()).
SCORE_PLUGIN_DATASET_EXPORT
QString orderNotStreamable();

//! A cell of the time column: a number in @p f, or an ISO date.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<int64_t> parseTime(std::string_view s, TimeFormat f) noexcept;

//! A number spelled the whole of @p s (spaces around it allowed).
//! @p integral: no fraction, exponent, nan or inf.
SCORE_PLUGIN_DATASET_EXPORT
bool parseNumber(std::string_view s, double& out, bool& integral) noexcept;
//! The same; an integer an int64 holds also in @p exact, which a double may
//! not (past 2^53). @p exact is set when the function returns true and
//! @p hasExact is.
SCORE_PLUGIN_DATASET_EXPORT
bool parseNumber(
    std::string_view s, double& out, bool& integral, int64_t& exact, bool& hasExact) noexcept;

//! Cells that mean "no value": empty, NA, N/A, null, None.
SCORE_PLUGIN_DATASET_EXPORT
bool isMissingMarker(std::string_view s) noexcept;

//! "time", "t", "timestamp", "date", ...
SCORE_PLUGIN_DATASET_EXPORT
bool looksLikeTimeColumn(std::string_view name) noexcept;

//! Whole numbers from 0, increasing, below the range of the Unix times: the
//! cells could count samples (1 2 3 13 14 18) rather than seconds.
SCORE_PLUGIN_DATASET_EXPORT
bool looksLikeSampleIndex(std::span<const std::string> cells) noexcept;

/**
 * @brief The unit of a time column, from its name and first cells.
 *
 * In this order:
 * - ISO dates give Iso8601 ("2024-03-01", "1749-01"); with @p text, cells
 *   that are the file's text, also years alone ("1749").
 * - A unit in the name ("t_ms", "time (us)", "sample_index"): that unit, an
 *   epoch one when the numbers are dates (from about 1973 on).
 * - Every cell a compact date of the same length (parseCompactDate):
 *   CompactDate ("18690101", "2016010100").
 * - Numbers in order, increasing or decreasing: around 1e9 epoch seconds,
 *   1e12 epoch milliseconds, 1e15 epoch microseconds, 1e18 epoch
 *   nanoseconds.
 * - Seconds, and @p ambiguous is set: nothing but the default decided.
 * Missing cells are passed over.
 */
SCORE_PLUGIN_DATASET_EXPORT
TimeUnit suggestTimeUnit(
    std::string_view name, std::span<const std::string> cells,
    bool* ambiguous = nullptr, bool text = false) noexcept;

//! "speed (m/s)" or "speed [m/s]" -> "speed" and "m/s".
SCORE_PLUGIN_DATASET_EXPORT
void splitNameAndUnit(std::string_view in, std::string& name, std::string& unit);

//! Short and usable as an OSC node: no spaces, slashes or OSC pattern
//! characters. Empty names get "col<index>".
SCORE_PLUGIN_DATASET_EXPORT
std::string sanitizeColumnName(std::string_view name, std::size_t index);

/**
 * @brief Reads one kind of data file into a Table.
 *
 * Plug-ins add readers for their formats. probe() and read() never throw:
 * they report problems in @p error and return nothing.
 */
class SCORE_PLUGIN_DATASET_EXPORT Reader : public score::InterfaceBase
{
  SCORE_INTERFACE(Reader, "0dc0d8d2-8c6b-4b08-9a8b-61b4d9c7fd06")
public:
  ~Reader() override;

  //! The Recipe::format this reader handles.
  virtual QString format() const noexcept = 0;
  //! Lower-case file extensions, without the dot.
  virtual QSet<QString> extensions() const noexcept = 0;

  //! Bounded: reads at most the first 64 KiB or 64 rows.
  virtual std::optional<Probe> probe(const QString& path, QString& error) const = 0;

  //! The same, read with the delimiter, header, skipped rows and part of
  //! @p hint, for an import dialog whose user changed them. By default the
  //! plain probe: formats without these settings.
  virtual std::optional<Probe>
  reprobe(const QString& path, const Recipe& hint, QString& error) const;

  //! The settings of the recipe this reader reads with, which an import
  //! dialog offers. By default none: the files say how they are read.
  virtual ParseSettings parseSettings() const noexcept;

  //! Last minus first time of the rows @p recipe reads, in nanoseconds, if
  //! it has a time column. Bounded, on the GUI thread: by default only files
  //! of at most 1 MiB, read whole; a reader that can read the time column
  //! alone does better. The rows need not be in time order: the extremes
  //! of all of them, not the first and the last.
  virtual std::optional<int64_t> timeSpan(const QString& path, const Recipe& recipe) const;

  //! Called on a worker thread; checks @p progress for cancellation. The
  //! rows are in the order of @p recipe (RowOrder): a reader gives it to its
  //! TableBuilder or ColumnarTable.
  virtual TablePtr
  read(const QString& path, const Recipe& recipe, Progress& progress, QString& error)
      const = 0;

  //! The columns read() gives @p path with @p recipe, a recipe readRecipe()
  //! made, of a few rows: what readColumns() reads. Bounded as probe() is,
  //! any thread. By default those of read(), of no row when
  //! columnsFromMetadata().
  virtual std::optional<ColumnList>
  columns(const QString& path, const Recipe& recipe, QString& error) const;
  //! The columns of read() are those of the file's metadata (a header line,
  //! a schema, a footer): columns() reads no row. False by default: a few
  //! rows, as the columns of some formats come with their rows.
  virtual bool columnsFromMetadata() const noexcept;

  //! Roughly the bytes read() would hold in memory: above the memory budget
  //! a file is streamed. Bounded, any thread. By default the file's size.
  virtual int64_t memoryEstimate(const QString& path, const Recipe& recipe) const;

  //! openStream() can play a file of this format from disk; false by default
  virtual bool canStream() const noexcept;

  /**
   * @brief The file indexed in one pass, to be played without holding its
   * cells: times, statistics and an overview are kept, the rows are read
   * again by ranges.
   *
   * On a worker thread; checks @p progress for cancellation. nullptr, with
   * @p error, when the reader cannot stream (the default), or this file
   * cannot be streamed: its rows are not in time order and @p recipe sorts
   * them (a streamed file is never sorted; as stored, it plays as it is).
   */
  virtual StreamPtr openStream(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const;
};

/**
 * @brief The columns @p reader gives @p path read with @p recipe, from its
 * first rows: what the outlets of the file are made of before it is read
 * whole. Any thread; bounded as a probe is.
 *
 * nullopt when it cannot be read. Columns that only rows further on have
 * (keys of later JSON lines) are not in it.
 */
SCORE_PLUGIN_DATASET_EXPORT
std::optional<ColumnList>
readColumns(const Reader& reader, const QString& path, const Recipe& recipe);

//! Why a job stopped on the exception @p e
SCORE_PLUGIN_DATASET_EXPORT
QString exceptionText(std::exception_ptr e);

/**
 * @brief Held by a job that uses a Reader on a worker, until it ends: the
 * readers of a ReaderList are destroyed once no such job runs.
 *
 * Taken on the thread that posts the job and moved into it. The job ends it
 * with the Scope of its body: the task pool keeps a task until the next one.
 */
class SCORE_PLUGIN_DATASET_EXPORT ReaderJob
{
public:
  ReaderJob() noexcept;
  ReaderJob(ReaderJob&& other) noexcept;
  ReaderJob& operator=(ReaderJob&&) = delete;
  ReaderJob(const ReaderJob&) = delete;
  ReaderJob& operator=(const ReaderJob&) = delete;
  ~ReaderJob();

  //! Ends the job once it is destroyed
  struct Scope
  {
    const ReaderJob& job;
    ~Scope() { job.end(); }
  };
  [[nodiscard]] Scope scope() const noexcept { return Scope{*this}; }
  void end() const noexcept;

  //! Runs @p f, the reads of the job: what they throw is in @p error, and the
  //! job goes on to its reply, which never waits for an end that would not come.
  template <typename F>
  bool run(QString& error, F&& f) const
  {
    try
    {
      std::forward<F>(f)();
      return true;
    }
    catch(...)
    {
      error = exceptionText(std::current_exception());
      return false;
    }
  }

  //! Cancels the reads of the jobs running and waits for them to end.
  static void drain() noexcept;

private:
  mutable bool m_held{true};
};

class SCORE_PLUGIN_DATASET_EXPORT ReaderList final
    : public score::InterfaceList<Reader>
{
public:
  //! Once the jobs using its readers have ended
  ~ReaderList() override;

  const Reader* forFormat(const QString& format) const noexcept;
  const Reader* forPath(const QString& path) const noexcept;
};

/// Shared by the readers ///
namespace detail
{
inline constexpr bool mul_overflow(int64_t a, int64_t b, int64_t* out) noexcept
{
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_mul_overflow(a, b, out);
#else
  constexpr int64_t hi = std::numeric_limits<int64_t>::max();
  constexpr int64_t lo = std::numeric_limits<int64_t>::min();
  // b is a positive scale in every caller
  if(b > 0 && (a > hi / b || a < lo / b))
    return true;
  *out = a * b;
  return false;
#endif
}

inline constexpr bool add_overflow(int64_t a, int64_t b, int64_t* out) noexcept
{
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_add_overflow(a, b, out);
#else
  constexpr int64_t hi = std::numeric_limits<int64_t>::max();
  constexpr int64_t lo = std::numeric_limits<int64_t>::min();
  if((b > 0 && a > hi - b) || (b < 0 && a < lo - b))
    return true;
  *out = a + b;
  return false;
#endif
}

//! @p last - @p first, or nothing when it does not fit in int64 nanoseconds:
//! two dates that each fit can be more than 292 years apart.
inline constexpr std::optional<int64_t> spanBetween(int64_t first, int64_t last) noexcept
{
  int64_t out{};
#if defined(__GNUC__) || defined(__clang__)
  if(__builtin_sub_overflow(last, first, &out))
    return std::nullopt;
#else
  constexpr int64_t hi = std::numeric_limits<int64_t>::max();
  constexpr int64_t lo = std::numeric_limits<int64_t>::min();
  if((first < 0 && last > hi + first) || (first > 0 && last < lo + first))
    return std::nullopt;
  out = last - first;
#endif
  return out;
}

//! How much of a text file a probe reads.
inline constexpr std::size_t probe_bytes = 64 * 1024;

//! The most rows whose times Reader::timeSpan reads for their extremes: rows
//! need not be in time order, so the first and the last ones do not give
//! the span. Past it, the span is not known, unless the file gives the
//! extremes.
inline constexpr int64_t spanScanRows = int64_t(1) << 24;

//! A cell as text, for previews.
SCORE_PLUGIN_DATASET_EXPORT
std::string cellText(const Table& t, std::size_t col, int64_t row);

//! A probe of the first rows of a table read with every column and no time
//! column: the suggested time column comes from the names and the cells.
SCORE_PLUGIN_DATASET_EXPORT
Probe probeFromTable(const Table& t, const QString& format);

//! The time column a probe suggests, among @p columns columns: the first
//! named like one (looksLikeTimeColumn) of which a probed cell is a time in
//! the unit suggestTimeUnit gives, else the first of dates (ISO or compact,
//! every probed cell one). @p name and @p cells give a column's name, with
//! its unit, and its probed cells; @p text, whether its cells are text in
//! the file (suggestTimeUnit). -1: none, and always for a single column:
//! none would be left to play.
SCORE_PLUGIN_DATASET_EXPORT
int suggestTimeColumn(
    int columns, const std::function<std::string_view(int)>& name,
    const std::function<void(int, std::vector<std::string>&)>& cells,
    bool byName = true, const std::function<bool(int)>& text = {});

//! The unit suggestTimeUnit gives these cells is a guess, and the cells are
//! whole numbers: seconds, milliseconds and frame counts all look alike.
//! Fractional values read as seconds without doubt.
SCORE_PLUGIN_DATASET_EXPORT
bool timeUnitAmbiguous(std::string_view name, std::span<const std::string> cells) noexcept;

//! The columns a recipe asks for, in order, without the time column and the
//! ones that do not exist.
SCORE_PLUGIN_DATASET_EXPORT
std::vector<int> selectedColumns(const Recipe& r, int fileColumns);
}
}
