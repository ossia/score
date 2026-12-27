#include "Reader.hpp"
#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/detail/from_chars.hpp>

#include <Dataset/NumberText.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QFileInfo>
#include <QObject>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <chrono>
#include <limits>
#include <thread>

namespace Dataset
{
Reader::~Reader() = default;

std::optional<Probe>
Reader::reprobe(const QString& path, const Recipe&, QString& error) const
{
  return probe(path, error);
}

ParseSettings Reader::parseSettings() const noexcept
{
  return {};
}

QString malformedText(const MalformedRecords& m)
{
  QStringList lines;
  lines.reserve(qsizetype(m.notes.size()) + 1);
  for(const auto& n : m.notes)
    lines.push_back(QString::fromStdString(n));
  if(m.count > 0)
  {
    const QString quote = QObject::tr("unclosed quote");
    if(m.unterminatedQuote && m.count == 1)
      lines.push_back(QObject::tr("Row %1: %2").arg(m.first).arg(quote));
    else
    {
      QString t = QObject::tr(
                      "%n row(s) with extra fields, first at row %1 (ignored)", nullptr,
                      int(std::min<int64_t>(m.count, INT32_MAX)))
                      .arg(m.first);
      if(m.unterminatedQuote)
        t += QStringLiteral(", ") + quote;
      lines.push_back(std::move(t));
    }
  }
  return lines.join(QChar('\n'));
}

std::optional<int64_t> Reader::timeSpan(const QString& path, const Recipe& recipe) const
{
  constexpr qint64 max_size = 1024 * 1024;
  if(recipe.timeColumn < 0 || QFileInfo{path}.size() > max_size)
    return std::nullopt;
  Progress progress;
  QString error;
  auto t = read(path, recipe, progress, error);
  if(!t || t->time.empty())
    return std::nullopt;
  return detail::spanBetween(t->time.front(), t->time.back());
}
QString budgetError(const detail::DecodeBudget& b)
{
  return QObject::tr(
             "The table takes more than %1 bytes once read, past the memory budget of "
             "%2 bytes (Settings > Data)")
      .arg(b.needed())
      .arg(b.limit());
}

int64_t Reader::memoryEstimate(const QString& path, const Recipe&) const
{
  return QFileInfo{path}.size();
}

namespace detail
{
namespace
{
std::atomic<int64_t> g_inMemoryFileLimit{defaultInMemoryFileLimit};
std::atomic<int64_t> g_memoryBudget{defaultMemoryBudget};
//! The limit of the innermost TableLimit of the thread; -1: none
thread_local int64_t t_tableLimit{-1};
//! The limit of the innermost TimeIndexLimit of the thread; -1: none
thread_local int64_t t_timeIndexLimit{-1};
}

int64_t timeIndexLimit() noexcept
{
  return t_timeIndexLimit >= 0 ? t_timeIndexLimit : maxDecodedBatch;
}

int64_t maxIndexedTimes() noexcept
{
  return timeIndexLimit() / int64_t(sizeof(int64_t));
}

QString timesNotIndexed()
{
  return QObject::tr(
             "The times of the rows of the file take more than %1 bytes: they cannot "
             "be indexed")
      .arg(timeIndexLimit());
}

TimeIndexLimit::TimeIndexLimit(int64_t bytes) noexcept
    : m_previous{std::exchange(t_timeIndexLimit, std::max<int64_t>(bytes, 0))}
{
}

TimeIndexLimit::~TimeIndexLimit()
{
  t_timeIndexLimit = m_previous;
}

int64_t tableLimit() noexcept
{
  return t_tableLimit >= 0 ? t_tableLimit : decodeLimit();
}

TableLimit::TableLimit(int64_t bytes) noexcept
    : m_previous{std::exchange(t_tableLimit, std::max<int64_t>(bytes, 0))}
{
}

TableLimit::~TableLimit()
{
  t_tableLimit = m_previous;
}

int64_t decodeLimit() noexcept
{
  return std::min(g_memoryBudget.load(std::memory_order_relaxed), maxDecodedBatch);
}

void setMemoryBudget(int64_t bytes) noexcept
{
  g_memoryBudget.store(std::max<int64_t>(bytes, 0), std::memory_order_relaxed);
}

int64_t inMemoryFileLimit() noexcept
{
  return g_inMemoryFileLimit.load(std::memory_order_relaxed);
}

void setInMemoryFileLimit(int64_t bytes) noexcept
{
  g_inMemoryFileLimit.store(std::max<int64_t>(bytes, 0), std::memory_order_relaxed);
}
}

bool Reader::canStream() const noexcept
{
  return false;
}

StreamPtr
Reader::openStream(const QString&, const Recipe&, Progress&, QString& error) const
{
  error = QObject::tr("This format cannot be streamed");
  return {};
}

std::string previewCell(const std::string& cell, ossia::val_type type)
{
  std::string out = cell;
  // Of a column of numbers: the reader found them so with its delimiter
  if(type != ossia::val_type::STRING)
    if(const auto comma = out.find(','); comma != std::string::npos)
      out[comma] = '.';
  return out;
}

QString rowsNotInTimeOrder()
{
  return QObject::tr("Rows not in time order");
}

QString orderNotStreamable()
{
  return QObject::tr("Rows played last first or with late rows left out are not played "
                     "from the file");
}

std::optional<ColumnList>
Reader::columns(const QString& path, const Recipe& recipe, QString& error) const
{
  Recipe r = recipe;
  if(columnsFromMetadata())
    r.maxRows = 0;
  Progress progress;
  if(auto t = read(path, r, progress, error))
    return t->columns;
  return std::nullopt;
}

bool Reader::columnsFromMetadata() const noexcept
{
  return false;
}

std::optional<ColumnList>
readColumns(const Reader& reader, const QString& path, const Recipe& recipe)
{
  Recipe r = readRecipe(recipe);
  r.maxRows = 64;
  QString error;
  return reader.columns(path, r, error);
}

namespace
{
std::atomic<int64_t> g_readerJobs{};
std::atomic_bool g_readersClosing{};
}

bool detail::readersClosing() noexcept
{
  return g_readersClosing.load(std::memory_order_relaxed);
}

ReaderJob::ReaderJob() noexcept
{
  g_readerJobs.fetch_add(1, std::memory_order_relaxed);
}

ReaderJob::ReaderJob(ReaderJob&& other) noexcept
    : m_held{std::exchange(other.m_held, false)}
{
}

ReaderJob::~ReaderJob()
{
  end();
}

void ReaderJob::end() const noexcept
{
  // Release: what the job did with the readers comes before their destruction
  if(std::exchange(m_held, false))
    g_readerJobs.fetch_sub(1, std::memory_order_release);
}

void ReaderJob::drain() noexcept
{
  g_readersClosing.store(true, std::memory_order_relaxed);
  // At quit: a read stops at its next check of its progress
  while(g_readerJobs.load(std::memory_order_acquire) > 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  g_readersClosing.store(false, std::memory_order_relaxed);
}

QString exceptionText(std::exception_ptr e)
{
  try
  {
    std::rethrow_exception(e);
  }
  catch(const std::bad_alloc&)
  {
    return QObject::tr("Not enough memory");
  }
  catch(const std::exception& ex)
  {
    return QString::fromUtf8(ex.what());
  }
  catch(...)
  {
  }
  return QObject::tr("Unknown error");
}

ReaderList::~ReaderList()
{
  ReaderJob::drain();
}

const Reader* ReaderList::forFormat(const QString& format) const noexcept
{
  for(const auto& r : *this)
    if(r.format().compare(format, Qt::CaseInsensitive) == 0)
      return &r;
  return nullptr;
}

const Reader* ReaderList::forPath(const QString& path) const noexcept
{
  const auto ext = QFileInfo{path}.suffix().toLower();
  for(const auto& r : *this)
    if(r.extensions().contains(ext))
      return &r;
  return nullptr;
}

namespace
{
std::string_view trim(std::string_view s) noexcept
{
  while(!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  while(!s.empty() && (s.back() == ' ' || s.back() == '\t'))
    s.remove_suffix(1);
  return s;
}

char lower(char c) noexcept
{
  return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b) noexcept
{
  if(a.size() != b.size())
    return false;
  for(std::size_t i = 0; i < a.size(); i++)
    if(lower(a[i]) != lower(b[i]))
      return false;
  return true;
}

constexpr int64_t scale(TimeUnit u) noexcept
{
  switch(u)
  {
    case TimeUnit::Seconds:
    case TimeUnit::EpochSeconds:
      return 1'000'000'000;
    case TimeUnit::Milliseconds:
    case TimeUnit::EpochMilliseconds:
      return 1'000'000;
    case TimeUnit::Microseconds:
    case TimeUnit::EpochMicroseconds:
      return 1'000;
    default:
      return 1;
  }
}

// Howard Hinnant's days_from_civil
constexpr int64_t days_from_civil(int64_t y, unsigned m, unsigned d) noexcept
{
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

constexpr unsigned days_in_month(int64_t y, unsigned m) noexcept
{
  constexpr unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if(m == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)))
    return 29;
  return days[m - 1];
}

struct cursor
{
  std::string_view s;
  std::size_t i{};
  bool done() const noexcept { return i >= s.size(); }
  char peek() const noexcept { return done() ? '\0' : s[i]; }
  bool eat(char c) noexcept
  {
    if(peek() == c)
    {
      i++;
      return true;
    }
    return false;
  }
  //! Exactly n digits
  bool digits(int n, int& out) noexcept
  {
    out = 0;
    for(int k = 0; k < n; k++)
    {
      const char c = peek();
      if(c < '0' || c > '9')
        return false;
      out = out * 10 + (c - '0');
      i++;
    }
    return true;
  }
};
}

namespace
{
bool validRate(double rate) noexcept
{
  return rate > 0. && ossia::safe_isfinite(rate);
}

std::optional<int64_t> roundedNanoseconds(double ns) noexcept
{
  // 2^63 is exactly representable; anything at or past it does not fit
  if(!ossia::safe_isfinite(ns) || ns >= 9223372036854775808.
     || ns < -9223372036854775808.)
    return std::nullopt;
  return int64_t(std::llround(ns));
}

// (m * mul + add) / div, for m < div < 2^63 and a quotient below 2^32:
// clang-cl has 128-bit integers but does not link the division they need.
uint64_t wideMulDiv(uint64_t m, uint64_t mul, uint64_t add, uint64_t div) noexcept
{
  const uint64_t hiPart = (m >> 32) * mul;
  const uint64_t loPart = (m & 0xffff'ffffu) * mul;
  uint64_t lo = loPart + (hiPart << 32);
  uint64_t hi = (hiPart >> 32) + (lo < loPart);
  lo += add;
  hi += lo < add;
  // hi < div: the remainder, doubled, stays below 2^64
  uint64_t rem = hi, q = 0;
  for(int i = 63; i >= 0; i--)
  {
    rem = (rem << 1) | ((lo >> i) & 1);
    if(rem >= div)
    {
      rem -= div;
      q |= uint64_t(1) << i;
    }
  }
  return q;
}

// Index v at a whole rate r, to the nearest nanosecond, halves away from zero
std::optional<int64_t> sampleNanoseconds(int64_t v, int64_t r) noexcept
{
  constexpr int64_t G = 1'000'000'000;
  const int64_t whole = v / r;
  const int64_t rest = v % r;
  const uint64_t m = rest < 0 ? uint64_t(0) - uint64_t(rest) : uint64_t(rest);
  const uint64_t ur = uint64_t(r), half = ur / 2;
  const uint64_t frac = m <= (std::numeric_limits<uint64_t>::max() - half) / G
                            ? (m * G + half) / ur
                            : wideMulDiv(m, G, half, ur);
  int64_t ns{};
  if(detail::mul_overflow(whole, G, &ns)
     || detail::add_overflow(ns, rest < 0 ? -int64_t(frac) : int64_t(frac), &ns))
    return std::nullopt;
  return ns;
}
}

std::optional<int64_t> toNanoseconds(double v, TimeFormat f) noexcept
{
  if(!ossia::safe_isfinite(v))
    return std::nullopt;
  if(f.unit == TimeUnit::CompactDate)
  {
    // The digits of a whole number
    if(v != std::floor(v) || v < 0. || v >= 1e15)
      return std::nullopt;
    return toNanoseconds(int64_t(v), f);
  }
  if(f.unit == TimeUnit::SampleIndex)
  {
    if(!validRate(f.rate))
      return std::nullopt;
    return roundedNanoseconds(v * 1e9 / f.rate);
  }
  return roundedNanoseconds(v * double(scale(f.unit)));
}

std::optional<int64_t> toNanoseconds(int64_t v, TimeFormat f) noexcept
{
  if(f.unit == TimeUnit::CompactDate)
  {
    if(v < 0)
      return std::nullopt;
    char buf[24];
    auto [p, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if(ec != std::errc{})
      return std::nullopt;
    return parseCompactDate({buf, std::size_t(p - buf)});
  }
  if(f.unit == TimeUnit::SampleIndex)
  {
    if(!validRate(f.rate))
      return std::nullopt;
    // Index 13 at 10 Hz is 1.3 s to the nanosecond, however far in the file
    if(f.rate == std::floor(f.rate) && f.rate <= 9.2e18)
      return sampleNanoseconds(v, int64_t(f.rate));
    return roundedNanoseconds(double(v) * 1e9 / f.rate);
  }

  int64_t out{};
  if(detail::mul_overflow(v, scale(f.unit), &out))
    return std::nullopt;
  return out;
}

std::optional<int64_t> parseIso8601(std::string_view str) noexcept
{
  cursor c{trim(str)};
  int y{}, mo{1}, d{1};
  if(!c.digits(4, y))
    return std::nullopt;
  // Reduced forms: "2024" and "2024-03", from their first day
  const bool year = c.done();
  if(!year && (!c.eat('-') || !c.digits(2, mo)))
    return std::nullopt;
  if(c.done())
  {
    if(mo < 1 || mo > 12)
      return std::nullopt;
    int64_t ns{};
    if(detail::mul_overflow(
           days_from_civil(y, mo, 1) * 86400, int64_t(1'000'000'000), &ns))
      return std::nullopt;
    return ns;
  }
  if(!c.eat('-') || !c.digits(2, d))
    return std::nullopt;
  if(mo < 1 || mo > 12 || d < 1 || unsigned(d) > days_in_month(y, mo))
    return std::nullopt;

  int h{}, mi{}, sec{};
  int64_t frac_ns{};
  if(c.eat('T') || c.eat(' ') || c.eat('t'))
  {
    if(!c.digits(2, h) || !c.eat(':') || !c.digits(2, mi))
      return std::nullopt;
    if(c.eat(':'))
    {
      if(!c.digits(2, sec))
        return std::nullopt;
      if(c.eat('.') || c.eat(','))
      {
        int n = 0;
        int64_t scale_ns = 100'000'000;
        while(!c.done() && c.peek() >= '0' && c.peek() <= '9')
        {
          if(n < 9)
          {
            frac_ns += (c.peek() - '0') * scale_ns;
            scale_ns /= 10;
          }
          n++;
          c.i++;
        }
        if(n == 0)
          return std::nullopt;
      }
    }
    if(h > 24 || mi > 59 || sec > 60 || (h == 24 && (mi != 0 || sec != 0 || frac_ns)))
      return std::nullopt;

    // Offset from UTC
    int off_min = 0;
    if(c.eat('Z') || c.eat('z'))
    {
    }
    else if(c.peek() == '+' || c.peek() == '-')
    {
      const int sign = c.peek() == '-' ? -1 : 1;
      c.i++;
      int oh{}, om{};
      if(!c.digits(2, oh))
        return std::nullopt;
      if(c.eat(':'))
      {
        if(!c.digits(2, om))
          return std::nullopt;
      }
      else if(!c.done())
      {
        if(!c.digits(2, om))
          return std::nullopt;
      }
      if(oh > 23 || om > 59)
        return std::nullopt;
      off_min = sign * (oh * 60 + om);
    }
    mi -= off_min;
  }
  if(!c.done())
    return std::nullopt;

  const int64_t days = days_from_civil(y, mo, d);
  const int64_t secs = days * 86400 + int64_t(h) * 3600 + int64_t(mi) * 60 + sec;
  int64_t ns{};
  if(detail::mul_overflow(secs, int64_t(1'000'000'000), &ns)
     || detail::add_overflow(ns, frac_ns, &ns))
    return std::nullopt;
  return ns;
}

std::optional<int64_t> parseCompactDate(std::string_view str) noexcept
{
  cursor c{trim(str)};
  const auto n = c.s.size();
  if(n != 8 && n != 10 && n != 12 && n != 14)
    return std::nullopt;
  int y{}, mo{}, d{}, h{}, mi{}, sec{};
  if(!c.digits(4, y) || !c.digits(2, mo) || !c.digits(2, d))
    return std::nullopt;
  if(n >= 10 && !c.digits(2, h))
    return std::nullopt;
  if(n >= 12 && !c.digits(2, mi))
    return std::nullopt;
  if(n >= 14 && !c.digits(2, sec))
    return std::nullopt;
  if(y < 1000 || mo < 1 || mo > 12 || d < 1 || unsigned(d) > days_in_month(y, mo)
     || h > 23 || mi > 59 || sec > 60)
    return std::nullopt;
  const int64_t secs = days_from_civil(y, mo, d) * 86400 + int64_t(h) * 3600
                       + int64_t(mi) * 60 + sec;
  int64_t ns{};
  if(detail::mul_overflow(secs, int64_t(1'000'000'000), &ns))
    return std::nullopt;
  return ns;
}

bool parseNumber(std::string_view s, double& out, bool& integral) noexcept
{
  int64_t exact{};
  bool hasExact{};
  return parseNumber(s, out, integral, exact, hasExact);
}

bool parseNumber(
    std::string_view s, double& out, bool& integral, int64_t& exact, bool& hasExact) noexcept
{
  hasExact = false;
  s = trim(s);
  if(!s.empty() && s.front() == '+')
    s.remove_prefix(1);
  if(s.empty())
    return false;

  const char* b = s.data();
  const char* e = b + s.size();
  integral = std::none_of(b, e, [](char c) {
    return c == '.' || c == 'e' || c == 'E' || c == 'n' || c == 'N' || c == 'i'
           || c == 'I';
  });

  if(integral)
  {
    int64_t i{};
    auto [p, ec] = std::from_chars(b, e, i);
    if(ec == std::errc{} && p == e)
    {
      out = double(i);
      exact = i;
      hasExact = true;
      return true;
    }
  }

  double d{};
  auto [p, ec] = ossia::from_chars(b, e, d);
  if(ec != std::errc{} || p != e)
    return false;
  out = d;
  return true;
}

std::optional<int64_t> parseTime(std::string_view s, TimeFormat f) noexcept
{
  s = trim(s);
  if(s.empty())
    return std::nullopt;
  if(f.unit == TimeUnit::CompactDate)
    return parseCompactDate(s);

  if(f.unit != TimeUnit::Iso8601)
  {
    if(s.front() == '+')
      s.remove_prefix(1);
    int64_t i{};
    if(auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), i);
       ec == std::errc{} && p == s.data() + s.size())
      return toNanoseconds(i, f);

    double d{};
    bool integral{};
    if(parseNumber(s, d, integral))
      return toNanoseconds(d, f);
  }
  return parseIso8601(s);
}

bool isMissingMarker(std::string_view s) noexcept
{
  s = trim(s);
  return s.empty() || iequals(s, "na") || iequals(s, "n/a") || iequals(s, "null")
         || iequals(s, "none");
}

bool looksLikeTimeColumn(std::string_view name) noexcept
{
  name = trim(name);
  for(std::string_view n :
      {"time", "t", "timestamp", "date", "datetime", "time_ns", "time_ms", "time_s",
       "time_us", "seconds", "elapsed", "ts", "sample", "sample_index", "sample_idx"})
    if(iequals(name, n))
      return true;

  // "time (s)", "Time [ms]"
  const auto sp = name.find_first_of(" ([");
  if(sp != std::string_view::npos)
    return looksLikeTimeColumn(name.substr(0, sp));
  return false;
}

namespace
{
bool isSampleWord(std::string_view tok) noexcept
{
  return iequals(tok, "sample") || iequals(tok, "samples") || iequals(tok, "index")
         || iequals(tok, "idx");
}

std::optional<TimeUnit> unitFromName(std::string_view name) noexcept
{
  if(isSampleWord(trim(name)))
    return TimeUnit::SampleIndex;

  // The last token of the name: "t_ms", "time (us)", "Time[ns]", "time.s"
  std::string_view tok = trim(name);
  while(!tok.empty() && (tok.back() == ')' || tok.back() == ']'))
    tok.remove_suffix(1);
  const auto sep = tok.find_last_of(" _-([.");
  if(sep == std::string_view::npos)
    return std::nullopt;
  tok = trim(tok.substr(sep + 1));

  if(iequals(tok, "s") || iequals(tok, "sec") || iequals(tok, "seconds"))
    return TimeUnit::Seconds;
  if(iequals(tok, "ms") || iequals(tok, "msec") || iequals(tok, "millis"))
    return TimeUnit::Milliseconds;
  if(iequals(tok, "us") || tok == "\xc2\xb5s" || iequals(tok, "usec")
     || iequals(tok, "micros"))
    return TimeUnit::Microseconds;
  if(iequals(tok, "ns") || iequals(tok, "nsec") || iequals(tok, "nanos"))
    return TimeUnit::Nanoseconds;
  if(isSampleWord(tok))
    return TimeUnit::SampleIndex;
  return std::nullopt;
}
}

bool looksLikeSampleIndex(std::span<const std::string> cells) noexcept
{
  int64_t prev = -1;
  std::size_t n = 0;
  for(const auto& cell : cells)
  {
    if(isMissingMarker(cell))
      continue;
    double d{};
    bool integral{};
    if(!parseNumber(cell, d, integral) || !integral || d < 0. || d >= 1e8
       || int64_t(d) <= prev)
      return false;
    prev = int64_t(d);
    n++;
  }
  return n >= 2;
}

namespace
{
//! Every cell a compact date of one length
bool compactDates(std::span<const std::string> cells) noexcept
{
  std::size_t length = 0, n = 0;
  for(const auto& cell : cells)
  {
    if(isMissingMarker(cell))
      continue;
    const auto s = trim(cell);
    if((length != 0 && s.size() != length) || !parseCompactDate(s))
      return false;
    length = s.size();
    n++;
  }
  return n > 0;
}

//! Every cell four digits: years, when the file wrote them as text
bool yearsAsText(std::span<const std::string> cells) noexcept
{
  std::size_t n = 0;
  for(const auto& cell : cells)
  {
    if(isMissingMarker(cell))
      continue;
    const auto s = trim(cell);
    if(s.size() != 4 || !std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; }))
      return false;
    n++;
  }
  return n > 0;
}
}

TimeUnit suggestTimeUnit(
    std::string_view name, std::span<const std::string> cells, bool* ambiguous,
    bool text) noexcept
{
  if(ambiguous)
    *ambiguous = false;

  std::size_t numbers = 0, dates = 0;
  double first{}, prev{};
  // In order, either way: files are also written newest first
  bool increasing = true, decreasing = true;
  for(const auto& cell : cells)
  {
    if(isMissingMarker(cell))
      continue;
    double d{};
    bool integral{};
    if(parseNumber(cell, d, integral))
    {
      if(numbers == 0)
        first = d;
      else if(d < prev)
        increasing = false;
      else if(d > prev)
        decreasing = false;
      prev = d;
      numbers++;
    }
    else if(parseIso8601(cell))
    {
      dates++;
    }
  }
  const bool ordered = increasing || decreasing;

  if(dates > 0 && dates >= numbers)
    return TimeUnit::Iso8601;
  if(text && yearsAsText(cells))
    return TimeUnit::Iso8601;

  // A unit in the name is the unit: the magnitude only tells a date since
  // the epoch (from about 1973 on) from a time since the start
  if(const auto named = unitFromName(name))
  {
    if(*named != TimeUnit::SampleIndex && numbers > 0 && ordered
       && std::abs(first) * double(scale(*named)) >= 1e17)
    {
      switch(*named)
      {
        case TimeUnit::Seconds:
          return TimeUnit::EpochSeconds;
        case TimeUnit::Milliseconds:
          return TimeUnit::EpochMilliseconds;
        case TimeUnit::Microseconds:
          return TimeUnit::EpochMicroseconds;
        case TimeUnit::Nanoseconds:
          return TimeUnit::EpochNanoseconds;
        default:
          break;
      }
    }
    return *named;
  }

  if(numbers > 0 && compactDates(cells))
    return TimeUnit::CompactDate;

  if(numbers > 0 && ordered)
  {
    const double m = std::abs(first);
    if(m >= 1e17)
      return TimeUnit::EpochNanoseconds;
    if(m >= 1e14)
      return TimeUnit::EpochMicroseconds;
    if(m >= 1e11)
      return TimeUnit::EpochMilliseconds;
    if(m >= 1e8)
      return TimeUnit::EpochSeconds;
  }

  if(ambiguous)
    *ambiguous = true;
  return TimeUnit::Seconds;
}

void splitNameAndUnit(std::string_view in, std::string& name, std::string& unit)
{
  in = trim(in);
  unit.clear();
  if(in.size() > 2 && (in.back() == ')' || in.back() == ']'))
  {
    const char open = in.back() == ')' ? '(' : '[';
    if(const auto p = in.rfind(open); p != std::string_view::npos && p > 0)
    {
      const auto u = trim(in.substr(p + 1, in.size() - p - 2));
      const auto n = trim(in.substr(0, p));
      if(!u.empty() && !n.empty())
      {
        name.assign(n);
        unit.assign(u);
        return;
      }
    }
  }
  name.assign(in);
}

std::string sanitizeColumnName(std::string_view name, std::size_t index)
{
  std::string out;
  out.reserve(std::min<std::size_t>(name.size(), 32));
  for(char c : trim(name))
  {
    if(out.size() >= 32)
      break;
    const auto u = static_cast<unsigned char>(c);
    // OSC address and pattern characters, separators, control characters
    if(u < 0x20 || c == ' ' || c == '/' || c == '#' || c == '*' || c == ','
       || c == '?' || c == '[' || c == ']' || c == '{' || c == '}' || c == '\\'
       || c == ':' || c == '"' || c == '\'' || c == '(' || c == ')' || c == '@'
       || c == '$' || c == '\t')
    {
      if(!out.empty() && out.back() != '_')
        out.push_back('_');
    }
    else
    {
      out.push_back(c);
    }
  }
  // Not cut inside a character of several bytes
  if(out.size() >= 32)
  {
    std::size_t lead = out.size() - 1;
    while(lead > 0 && (static_cast<unsigned char>(out[lead]) & 0xC0) == 0x80)
      lead--;
    const auto u = static_cast<unsigned char>(out[lead]);
    const std::size_t bytes = u >= 0xF0 ? 4 : u >= 0xE0 ? 3 : u >= 0xC0 ? 2 : 1;
    if(out.size() - lead < bytes)
      out.resize(lead);
  }
  while(!out.empty() && out.back() == '_')
    out.pop_back();
  if(out.empty())
    out = "col" + std::to_string(index);
  return out;
}

Recipe readRecipe(const Recipe& r)
{
  if(!atRate(r.order) || r.timeColumn < 0)
    return r;
  Recipe out = r;
  out.timeColumn = -1;
  if(!out.columns.empty() && std::ranges::find(out.columns, r.timeColumn) == out.columns.end())
    out.columns.insert(out.columns.begin(), r.timeColumn);
  return out;
}

int timeColumnInTable(const Recipe& r) noexcept
{
  if(!atRate(r.order) || r.timeColumn < 0)
    return -1;
  if(r.columns.empty())
    return r.timeColumn;
  // As selectedColumns() keeps them: the first of each, in order
  int k = 0;
  for(std::size_t i = 0; i < r.columns.size(); i++)
  {
    const int c = r.columns[i];
    if(c < 0 || std::find(r.columns.begin(), r.columns.begin() + i, c) != r.columns.begin() + i)
      continue;
    if(c == r.timeColumn)
      return k;
    k++;
  }
  return 0;
}

namespace detail
{
namespace
{
void appendInteger(std::string& out, int64_t v)
{
  char buf[24];
  if(auto res = std::to_chars(buf, buf + sizeof(buf), v); res.ec == std::errc{})
    out.append(buf, res.ptr);
}

//! A float as it is: not widened, which with denormals flushed makes a
//! subnormal 0
void appendNumber(std::string& out, float v, bool integral)
{
  if(!ossia::safe_isfinite(v))
  {
    if(ossia::safe_isinf(v))
      out += v > 0 ? "inf" : "-inf";
    return;
  }
  if(integral)
    return appendInteger(out, int64_t(v));
  char buf[32];
  out.append(buf, detail::shortestText(buf, v));
}

void appendValue(std::string& out, const ossia::value& v)
{
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      appendNumber(out, *v.target<float>(), false);
      break;
    case ossia::val_type::INT:
      appendInteger(out, *v.target<int>());
      break;
    case ossia::val_type::BOOL:
      out += *v.target<bool>() ? "true" : "false";
      break;
    case ossia::val_type::STRING:
      out += *v.target<std::string>();
      break;
    case ossia::val_type::VEC2F:
    case ossia::val_type::VEC3F:
    case ossia::val_type::VEC4F:
    case ossia::val_type::LIST: {
      const auto l = ossia::convert<std::vector<ossia::value>>(v);
      out += '[';
      for(std::size_t i = 0; i < l.size(); i++)
      {
        if(i > 0)
          out += ", ";
        appendValue(out, l[i]);
      }
      out += ']';
      break;
    }
    case ossia::val_type::MAP: {
      out += '{';
      bool first = true;
      for(const auto& [k, e] : *v.target<ossia::value_map_type>())
      {
        if(!first)
          out += ", ";
        first = false;
        out += k;
        out += ": ";
        appendValue(out, e);
      }
      out += '}';
      break;
    }
    default:
      break;
  }
}
}

std::string cellText(const Table& t, std::size_t col, int64_t row)
{
  std::string out;
  if(col >= t.columns.size() || row < 0 || row >= t.rows)
    return out;
  const auto& c = t.columns[col];
  if(const int64_t* e = t.exact(col, row))
  {
    if(*e != missingInteger)
      out = std::to_string(*e);
    return out;
  }
  if(c.storage == Storage::Numeric && c.width == 1)
  {
    const float f = t.numeric(col, row)[0];
    appendNumber(
        out, f, c.type == ossia::val_type::INT || c.type == ossia::val_type::BOOL);
    if(c.type == ossia::val_type::BOOL && !out.empty())
      out = (f != 0.f) ? "true" : "false";
    return out;
  }
  appendValue(out, t.value(col, row));
  return out;
}

Probe probeFromTable(const Table& t, const QString& format)
{
  Probe p;
  p.suggested.format = format;
  const auto n = t.columns.size();
  p.names.reserve(n);
  p.types.reserve(n);
  p.units.reserve(n);
  for(const auto& c : t.columns)
  {
    p.names.push_back(c.unit.empty() ? c.name : c.name + " (" + c.unit + ")");
    p.types.push_back(c.type);
    p.units.push_back(c.unit);
  }
  const int64_t rows = std::min<int64_t>(t.rows, 64);
  p.preview.resize(rows);
  for(int64_t r = 0; r < rows; r++)
  {
    p.preview[r].reserve(n);
    for(std::size_t c = 0; c < n; c++)
      p.preview[r].push_back(cellText(t, c, r));
  }

  std::vector<std::string> cells;
  auto column_cells = [&](std::size_t c) {
    cells.clear();
    cells.reserve(rows);
    for(int64_t r = 0; r < rows; r++)
      cells.push_back(p.preview[r][c]);
  };
  // Cells the file wrote as text: "1749" there is a year, not a number
  const auto text = [&](int c) {
    return t.columns[c].storage == Storage::Generic
           && t.columns[c].type == ossia::val_type::STRING;
  };
  const int tc = suggestTimeColumn(
      int(n), [&](int c) -> std::string_view { return t.columns[c].name; },
      [&](int c, std::vector<std::string>& out) {
    column_cells(c);
    out = cells;
  }, true, text);
  if(tc >= 0)
  {
    column_cells(tc);
    p.suggested.timeColumn = tc;
    p.suggested.timeUnit = suggestTimeUnit(p.names[tc], cells, nullptr, text(tc));
    p.timeUnitAmbiguous = p.suggested.timeUnit != TimeUnit::Iso8601
                          && timeUnitAmbiguous(p.names[tc], cells);
  }
  return p;
}

int suggestTimeColumn(
    int columns, const std::function<std::string_view(int)>& name,
    const std::function<void(int, std::vector<std::string>&)>& cells, bool byName,
    const std::function<bool(int)>& text)
{
  // The only column as the time would leave no column to play
  if(columns < 2)
    return -1;
  std::vector<std::string> c;
  // A column named "Time" may hold times of day, "00:00", that are no time
  // the rows can be read with: the file would not be read at all
  const auto isText = [&](int i) { return text && text(i); };
  // How many distinct times the probed cells hold: none, not a time column.
  // Of several, the finest wins: "Date" of days is no time for rows a
  // quarter of an hour apart next to "Date - Heure".
  std::vector<int64_t> seen;
  const auto distinctTimes = [&](std::string_view n, int i) {
    const TimeFormat f{suggestTimeUnit(n, c, nullptr, isText(i)), 1.};
    seen.clear();
    for(const auto& cell : c)
      if(!isMissingMarker(cell))
        if(auto t = parseTime(cell, f))
          seen.push_back(*t);
    std::sort(seen.begin(), seen.end());
    return int(std::unique(seen.begin(), seen.end()) - seen.begin());
  };
  int best = -1, bestCount = 0;
  if(byName)
    for(int i = 0; i < columns; i++)
      if(looksLikeTimeColumn(name(i)))
      {
        cells(i, c);
        if(const int k = distinctTimes(name(i), i); k > bestCount)
        {
          best = i;
          bestCount = k;
        }
      }
  if(best >= 0)
    return best;
  for(int i = 0; i < columns; i++)
  {
    cells(i, c);
    if(c.empty())
      continue;
    const auto u = suggestTimeUnit({}, c, nullptr, isText(i));
    if(u != TimeUnit::Iso8601 && u != TimeUnit::CompactDate)
      continue;
    if(const int k = distinctTimes({}, i); k > bestCount)
    {
      best = i;
      bestCount = k;
    }
  }
  return best;
}

bool timeUnitAmbiguous(std::string_view name, std::span<const std::string> cells) noexcept
{
  bool ambiguous{};
  suggestTimeUnit(name, cells, &ambiguous);
  if(!ambiguous)
    return false;
  for(const auto& cell : cells)
  {
    if(isMissingMarker(cell))
      continue;
    double v{};
    bool integral{};
    if(parseNumber(cell, v, integral) && !integral)
      return false;
  }
  return true;
}

std::vector<int> selectedColumns(const Recipe& r, int fileColumns)
{
  std::vector<int> cols;
  if(r.columns.empty())
  {
    cols.reserve(fileColumns);
    for(int i = 0; i < fileColumns; i++)
      if(i != r.timeColumn)
        cols.push_back(i);
  }
  else
  {
    cols.reserve(r.columns.size());
    for(int i : r.columns)
      if(i >= 0 && i < fileColumns && i != r.timeColumn
         && std::find(cols.begin(), cols.end(), i) == cols.end())
        cols.push_back(i);
  }
  return cols;
}
}
}
