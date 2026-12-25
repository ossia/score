#include "CSVReader.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

namespace Dataset
{
namespace
{
using detail::probe_bytes;
using detail::skipBom;
constexpr int probe_rows = 64;

//! At most 64 KiB, cut after the last complete line when the file is longer.
std::string_view probeWindow(std::string_view data) noexcept
{
  if(data.size() <= probe_bytes)
    return data;
  auto w = data.substr(0, probe_bytes);
  if(auto nl = w.find_last_of('\n'); nl != std::string_view::npos)
    w = w.substr(0, nl + 1);
  return w;
}

bool isBlank(const std::vector<std::string_view>& fields) noexcept
{
  return fields.size() == 1 && fields[0].find_first_not_of(" \t") == std::string_view::npos;
}

//! A number, also with a decimal comma when the delimiter is not a comma.
//! @p exact: an integer as the file spells it, set when @p hasExact is.
bool parseCellNumber(
    std::string_view f, char delim, double& v, bool& integral, int64_t& exact,
    bool& hasExact, std::string& tmp) noexcept
{
  if(parseNumber(f, v, integral, exact, hasExact))
    return true;
  if(delim == ',' || f.size() > 64)
    return false;
  const auto comma = f.find(',');
  if(comma == std::string_view::npos || f.find(',', comma + 1) != std::string_view::npos
     || f.find('.') != std::string_view::npos)
    return false;
  tmp.assign(f);
  tmp[comma] = '.';
  return parseNumber(tmp, v, integral, exact, hasExact);
}

bool parseCellNumber(
    std::string_view f, char delim, double& v, bool& integral, std::string& tmp) noexcept
{
  int64_t exact{};
  bool hasExact{};
  return parseCellNumber(f, delim, v, integral, exact, hasExact, tmp);
}

//! A time, also with a decimal comma when the delimiter is not a comma, as
//! parseCellNumber reads the other cells of such a file.
std::optional<int64_t>
parseCellTime(std::string_view f, char delim, TimeFormat format, std::string& tmp) noexcept
{
  if(auto t = parseTime(f, format))
    return t;
  if(delim == ',' || f.size() > 64)
    return std::nullopt;
  const auto comma = f.find(',');
  if(comma == std::string_view::npos || f.find(',', comma + 1) != std::string_view::npos
     || f.find('.') != std::string_view::npos)
    return std::nullopt;
  tmp.assign(f);
  tmp[comma] = '.';
  return parseTime(tmp, format);
}

struct Layout
{
  char delimiter{','};
  bool header{true};
  std::vector<std::string> headerCells;
  int columns{};
  //! Average bytes per record in the probe window: to reserve the table.
  double bytesPerRecord{};
  //! The same without the header: what the rows after it take
  double bytesPerRow{};
  //! Where the rows start, after the skipped rows and the header
  std::size_t rowsStart{};
};

//! What the rows of @p data, laid out as @p l, take read whole: each as wide
//! as the header, a float a cell at least, and the time; the largest int64
//! when it does not fit one
int64_t tableBytes(
    const Layout& l, std::size_t dataSize, std::size_t cols, const Recipe& recipe) noexcept
{
  int64_t rows = 0;
  if(l.bytesPerRow > 0. && dataSize > l.rowsStart)
    rows = int64_t(double(dataSize - l.rowsStart) / l.bytesPerRow) + 1;
  if(recipe.maxRows >= 0)
    rows = std::min(rows, recipe.maxRows);
  const int64_t row = int64_t(cols) * int64_t(sizeof(float))
                      + (recipe.timeColumn >= 0 ? int64_t(sizeof(int64_t)) : 0);
  int64_t bytes{};
  if(detail::mul_overflow(rows, row, &bytes))
    return std::numeric_limits<int64_t>::max();
  return bytes;
}

//! Delimiter, header and column count from the beginning of the file.
Layout analyze(std::string_view data, const Recipe* recipe)
{
  Layout l;
  const auto window = probeWindow(data);
  l.delimiter = (recipe && recipe->delimiter) ? recipe->delimiter : detectDelimiter(window);

  CsvTokenizer tok{window, l.delimiter};
  std::vector<std::string_view> fields;
  fields.reserve(64);
  int skip = recipe ? std::max(0, recipe->skipRows) : 0;
  while(skip > 0 && tok.next(fields))
    skip--;

  const std::size_t start = tok.position();
  int records = 0;
  bool first = true;
  while(records < probe_rows && tok.next(fields))
  {
    if(isBlank(fields))
      continue;
    if(first)
    {
      first = false;
      if(recipe)
      {
        l.header = recipe->header;
      }
      else
      {
        // A header has at least one cell that is not a number nor a date
        double v{};
        bool integral{};
        std::string tmp;
        l.header = std::any_of(fields.begin(), fields.end(), [&](std::string_view f) {
          return !isMissingMarker(f) && !parseCellNumber(f, l.delimiter, v, integral, tmp)
                 && !parseCellTime(f, l.delimiter, TimeFormat{}, tmp);
        });
      }
      if(l.header)
      {
        l.headerCells.assign(fields.begin(), fields.end());
        l.columns = std::ssize(fields);
        l.rowsStart = tok.position();
        continue;
      }
    }
    l.columns = std::max(l.columns, int(std::ssize(fields)));
    records++;
  }
  if(records > 0)
  {
    l.bytesPerRecord = double(tok.position() - start) / records;
    if(!l.header)
      l.rowsStart = start;
    l.bytesPerRow = double(tok.position() - l.rowsStart) / records;
  }
  return l;
}

void headerNames(
    const Layout& l, std::vector<std::string>& names, std::vector<std::string>& units)
{
  names.resize(l.columns);
  units.resize(l.columns);
  for(int i = 0; i < l.columns; i++)
  {
    if(i < std::ssize(l.headerCells))
      splitNameAndUnit(l.headerCells[i], names[i], units[i]);
    if(names[i].empty())
      names[i] = "col" + std::to_string(i);
  }
}
}

CsvTokenizer::CsvTokenizer(std::string_view data, char delimiter) noexcept
    : m_data{data}
    , m_delim{delimiter}
{
}

bool CsvTokenizer::next(std::vector<std::string_view>& fields)
{
  fields.clear();
  const std::size_t n = m_data.size();
  if(m_pos >= n || m_overLimit)
    return false;

  m_scratch.clear();
  m_fields.clear();
  m_records++;
  m_unterminated = false;
  const char* d = m_data.data();
  const char delim = m_delim;
  // A space delimiter: columns aligned with runs of spaces or tabs, as text
  // exports of instruments are. Leading and trailing blanks are not fields.
  const bool blanks = delim == ' ';
  const auto isDelim = [delim, blanks](char c) noexcept {
    return blanks ? (c == ' ' || c == '\t') : c == delim;
  };
  if(blanks)
    while(m_pos < n && (d[m_pos] == ' ' || d[m_pos] == '\t'))
      m_pos++;
  // What the record holds in memory with @p text more bytes of quoted text
  // and one more field: false past the limit
  const auto fits = [&](std::size_t text) noexcept {
    const auto bytes = (m_fields.size() + 1) * (sizeof(Field) + sizeof(std::string_view))
                       + m_scratch.size() + text;
    if(bytes <= std::size_t(std::max<int64_t>(m_limit, 0)))
      return true;
    m_overLimit = true;
    m_fields.clear();
    m_scratch.clear();
    return false;
  };

  for(;;)
  {
    if(m_pos < n && d[m_pos] == '"')
    {
      const std::size_t start = ++m_pos;
      std::size_t end = n;
      bool doubled = false;
      for(;;)
      {
        const void* q = std::memchr(d + m_pos, '"', n - m_pos);
        if(!q)
        {
          // Unterminated quote: the rest of the data
          end = n;
          m_pos = n;
          m_unterminated = true;
          break;
        }
        const std::size_t qi = static_cast<const char*>(q) - d;
        if(qi + 1 < n && d[qi + 1] == '"')
        {
          doubled = true;
          m_pos = qi + 2;
          continue;
        }
        end = qi;
        m_pos = qi + 1;
        break;
      }

      if(!fits(doubled ? end - start : 0))
        return false;
      if(doubled)
      {
        const std::size_t off = m_scratch.size();
        for(std::size_t i = start; i < end; i++)
        {
          m_scratch.push_back(d[i]);
          if(d[i] == '"' && i + 1 < end && d[i + 1] == '"')
            i++;
        }
        m_fields.push_back({nullptr, m_scratch.size() - off, off, true});
      }
      else
      {
        m_fields.push_back({d + start, end - start, 0, false});
      }

      // Anything between the closing quote and the delimiter is dropped
      while(m_pos < n && !isDelim(d[m_pos]) && d[m_pos] != '\n' && d[m_pos] != '\r')
        m_pos++;
    }
    else
    {
      if(!fits(0))
        return false;
      const std::size_t start = m_pos;
      if(blanks)
      {
        while(m_pos < n)
        {
          const char c = d[m_pos];
          if(c == ' ' || c == '\t' || c == '\n' || c == '\r')
            break;
          m_pos++;
        }
      }
      else
      {
        while(m_pos < n)
        {
          const char c = d[m_pos];
          if(c == delim || c == '\n' || c == '\r')
            break;
          m_pos++;
        }
      }
      m_fields.push_back({d + start, m_pos - start, 0, false});
    }

    if(m_pos >= n)
      break;
    if(blanks && (d[m_pos] == ' ' || d[m_pos] == '\t'))
    {
      // The whole run is one delimiter; blanks before the end of the line
      // are none
      while(m_pos < n && (d[m_pos] == ' ' || d[m_pos] == '\t'))
        m_pos++;
      if(m_pos >= n)
        break;
      if(d[m_pos] != '\n' && d[m_pos] != '\r')
        continue;
    }
    const char c = d[m_pos];
    if(!blanks && c == delim)
    {
      m_pos++;
      if(m_pos >= n)
      {
        m_fields.push_back({d + n, 0, 0, false});
        break;
      }
      continue;
    }
    // End of record
    m_pos++;
    if(c == '\r' && m_pos < n && d[m_pos] == '\n')
      m_pos++;
    break;
  }

  fields.reserve(m_fields.size());
  for(const auto& f : m_fields)
    fields.emplace_back(f.in_scratch ? m_scratch.data() + f.scratch_offset : f.data, f.size);
  return true;
}

char detectDelimiter(std::string_view data) noexcept
{
  data = probeWindow(skipBom(data));
  // On a tie the first wins: a semicolon file often has decimal commas, and
  // a file of any of the others splits as well on its spaces after them
  constexpr std::array<char, 5> candidates{'\t', ';', '|', ',', ' '};
  char best = ',';
  int best_score = 0;

  std::vector<std::string_view> fields;
  fields.reserve(64);
  std::array<int, 65> counts{};
  double v{};
  bool integral{};
  for(char c : candidates)
  {
    counts.fill(0);
    CsvTokenizer tok{data, c};
    int records = 0;
    while(records < probe_rows && tok.next(fields))
    {
      if(isBlank(fields))
        continue;
      records++;
      // Spaces split phrases as well as columns: only rows of numbers say
      // that they are columns
      if(c == ' ' && !std::all_of(fields.begin(), fields.end(), [&](std::string_view f) {
           return isMissingMarker(f) || parseNumber(f, v, integral);
         }))
        continue;
      counts[std::min<std::size_t>(fields.size(), 64)]++;
    }
    // How many records have the most common field count above one
    int score = 0;
    for(int k = 2; k < 65; k++)
      score = std::max(score, counts[k]);
    if(score > best_score)
    {
      best = c;
      best_score = score;
    }
  }
  return best;
}

QString CSVReader::format() const noexcept
{
  return QStringLiteral("csv");
}

QSet<QString> CSVReader::extensions() const noexcept
{
  // Text exports of instruments and data sets: columns separated by tabs or
  // spaces, sometimes commas, under the extension of any text file
  return {QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("txt")};
}

std::optional<Probe> CSVReader::probe(const QString& path, QString& error) const
{
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
    {
      error = QObject::tr("Cannot open %1: %2").arg(path, f.errorString());
      return std::nullopt;
    }
    // A few bytes more than the window: a longer file is then seen as one,
    // and its last row in the window is not taken as whole
    const QByteArray head = f.read(probe_bytes + 4);
    return probeData(std::string_view(head.constData(), head.size()), error);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
    return std::nullopt;
  }
}

std::optional<Probe>
CSVReader::reprobe(const QString& path, const Recipe& hint, QString& error) const
{
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
    {
      error = QObject::tr("Cannot open %1: %2").arg(path, f.errorString());
      return std::nullopt;
    }
    // A few bytes more than the window: a longer file is then seen as one,
    // and its last row in the window is not taken as whole
    const QByteArray head = f.read(probe_bytes + 4);
    return probeData(std::string_view(head.constData(), head.size()), error, &hint);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
    return std::nullopt;
  }
}

std::optional<int64_t> CSVReader::timeSpan(const QString& path, const Recipe& recipe) const
{
  if(recipe.timeColumn < 0)
    return std::nullopt;
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
      return std::nullopt;
    const qint64 size = f.size();
    const QByteArray head = f.read(probe_bytes);
    const bool whole = size <= qint64(probe_bytes);
    std::string_view first{head.constData(), std::size_t(head.size())};
    if(!whole)
    {
      // Not the beginning of a record cut by the window
      const auto nl = first.find_last_of('\n');
      if(nl == std::string_view::npos)
        return std::nullopt;
      first = first.substr(0, nl + 1);
    }
    int64_t rows = 0;
    auto range = timeRange(first, recipe, true, &rows);
    if(recipe.maxRows >= 0)
    {
      // The first rows only: known when they are all in the window
      if(!range || (!whole && rows < recipe.maxRows))
        return std::nullopt;
      return detail::spanBetween(range->first, range->second);
    }
    if(!whole && f.seek(size - qint64(probe_bytes)))
    {
      const QByteArray tail = f.read(probe_bytes);
      if(auto r = timeRange({tail.constData(), std::size_t(tail.size())}, recipe, false))
      {
        if(range)
          range = std::pair{std::min(range->first, r->first), std::max(range->second, r->second)};
        else
          range = r;
      }
    }
    if(!range)
      return std::nullopt;
    return detail::spanBetween(range->first, range->second);
  }
  catch(...)
  {
    return std::nullopt;
  }
}

std::optional<std::pair<int64_t, int64_t>>
CSVReader::timeRange(
    std::string_view data, const Recipe& recipe, bool fromStart, int64_t* rows)
{
  const int tc = recipe.timeColumn;
  if(tc < 0)
    return std::nullopt;

  char delim = recipe.delimiter;
  if(fromStart)
  {
    data = skipBom(data);
    if(!delim)
      delim = detectDelimiter(data);
  }
  else
  {
    // From the first record that starts in the window. A quoted newline
    // before it can make the first one wrong: it then rarely parses as a time.
    const auto nl = data.find('\n');
    if(nl == std::string_view::npos)
      return std::nullopt;
    data.remove_prefix(nl + 1);
    if(!delim)
      delim = detectDelimiter(data);
  }

  CsvTokenizer tok{data, delim};
  std::vector<std::string_view> fields;
  fields.reserve(tc + 8);
  const int64_t limit = fromStart && recipe.maxRows >= 0
                            ? recipe.maxRows
                            : std::numeric_limits<int64_t>::max();
  if(fromStart)
  {
    // As read() does: the skipped rows, then the header
    for(int skip = std::max(0, recipe.skipRows); skip > 0 && tok.next(fields); skip--)
      ;
    if(recipe.header)
      while(tok.next(fields) && isBlank(fields))
        ;
  }

  std::optional<std::pair<int64_t, int64_t>> range;
  std::string tmp;
  int64_t found = 0;
  while(found < limit && tok.next(fields))
  {
    if(tc >= std::ssize(fields))
      continue;
    if(auto t = parseCellTime(fields[tc], delim, TimeFormat::of(recipe), tmp))
    {
      found++;
      if(range)
        range = std::pair{std::min(range->first, *t), std::max(range->second, *t)};
      else
        range = std::pair{*t, *t};
    }
  }
  if(rows)
    *rows = found;
  return range;
}

std::optional<Probe>
CSVReader::probeData(std::string_view data, QString& error, const Recipe* hint)
{
  data = skipBom(data);
  const std::size_t full = data.size();
  data = probeWindow(data);
  const bool whole = data.size() == full;
  if(data.find_first_not_of(" \t\r\n") == std::string_view::npos)
  {
    error = QObject::tr("The file is empty");
    return std::nullopt;
  }

  const Layout l = analyze(data, hint);
  Probe p;
  headerNames(l, p.names, p.units);
  p.suggested.format = QStringLiteral("csv");
  p.suggested.delimiter = l.delimiter;
  p.suggested.header = l.header;
  p.suggested.skipRows = hint ? std::max(0, hint->skipRows) : 0;

  CsvTokenizer tok{data, l.delimiter};
  std::vector<std::string_view> fields;
  for(int skip = p.suggested.skipRows; skip > 0 && tok.next(fields); skip--)
    ;
  if(l.header)
    while(tok.next(fields) && isBlank(fields))
      ;
  while(std::ssize(p.preview) < probe_rows && tok.next(fields))
  {
    if(isBlank(fields))
      continue;
    // A quote open at the end of the window may close after it
    const bool unterminated = tok.unterminated() && whole;
    if(std::ssize(fields) > l.columns || unterminated)
      p.malformed.add(tok.records(), unterminated);
    auto& row = p.preview.emplace_back();
    row.reserve(l.columns);
    for(int i = 0; i < l.columns; i++)
      row.emplace_back(i < std::ssize(fields) ? fields[i] : std::string_view{});
  }

  p.types.assign(l.columns, ossia::val_type::FLOAT);
  std::string tmp;
  for(int i = 0; i < l.columns; i++)
  {
    bool any = false, all_int = true, text = false;
    for(const auto& row : p.preview)
    {
      if(isMissingMarker(row[i]))
        continue;
      double v{};
      bool integral{};
      if(parseCellNumber(row[i], l.delimiter, v, integral, tmp))
      {
        any = true;
        all_int = all_int && integral;
      }
      else
      {
        text = true;
        break;
      }
    }
    p.types[i] = text                ? ossia::val_type::STRING
                 : (any && all_int) ? ossia::val_type::INT
                                     : ossia::val_type::FLOAT;
  }

  // The time column: named like one, or a column of dates
  std::vector<std::string> cells;
  auto column_cells = [&](int c) {
    cells.clear();
    cells.reserve(p.preview.size());
    for(const auto& row : p.preview)
      cells.push_back(
          c < std::ssize(row) ? previewCell(row[c], p.types[c]) : std::string{});
  };
  const auto header_of = [&](int c) -> std::string_view {
    return c < std::ssize(l.headerCells) ? l.headerCells[c] : p.names[c];
  };
  const int tc = detail::suggestTimeColumn(
      l.columns, header_of,
      [&](int c, std::vector<std::string>& out) {
    column_cells(c);
    out = cells;
  }, l.header);
  if(tc >= 0)
  {
    column_cells(tc);
    const std::string header_cell
        = tc < std::ssize(l.headerCells) ? l.headerCells[tc] : p.names[tc];
    p.suggested.timeColumn = tc;
    p.suggested.timeUnit = suggestTimeUnit(header_cell, cells);
    p.timeUnitAmbiguous = detail::timeUnitAmbiguous(header_cell, cells);
  }
  p.headerAmbiguous
      = l.header && !p.preview.empty()
        && std::all_of(p.types.begin(), p.types.end(), [](ossia::val_type t) {
    return t == ossia::val_type::STRING;
  });
  return p;
}

TablePtr CSVReader::read(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
    {
      error = f.error;
      return {};
    }
    return readData(f.data, recipe, progress, error);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read %1").arg(path);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
  }
  return {};
}

namespace
{
//! A record of the file past what the memory budget still holds
QString recordPastBudget(const CsvTokenizer& tok, int64_t limit)
{
  return QObject::tr(
             "CSV: record %1 holds more than the %2 bytes the memory budget (Settings > "
             "Data) still has room for")
      .arg(tok.records())
      .arg(limit);
}
}

TablePtr CSVReader::readData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  const std::size_t total = data.size();
  data = skipBom(data);
  if(data.find_first_not_of(" \t\r\n") == std::string_view::npos)
  {
    error = QObject::tr("The file is empty");
    return {};
  }

  const Layout l = analyze(data, &recipe);
  std::vector<std::string> names, units;
  headerNames(l, names, units);

  if(recipe.timeColumn >= l.columns)
  {
    error = QObject::tr("No time column %1").arg(recipe.timeColumn);
    return {};
  }
  const auto cols = detail::selectedColumns(recipe, l.columns);
  const int tc = recipe.timeColumn;

  TableBuilder b{cols.size()};
  for(std::size_t k = 0; k < cols.size(); k++)
  {
    b.setName(k, names[cols[k]]);
    b.setUnit(k, units[cols[k]]);
  }
  b.setRate(recipe.rate > 0. ? recipe.rate : 1.);
  b.setOrder(recipe.order);
  // Every row as wide as the header: a short row takes all its cells too.
  // Past the budget, nothing is read: the file plays from itself.
  const int64_t limit = detail::tableLimit();
  const int64_t rowBytes = std::max<int64_t>(
      int64_t(cols.size()) * int64_t(sizeof(float)) + (tc >= 0 ? int64_t(sizeof(int64_t)) : 0),
      1);
  const auto pastBudget = [&](int64_t bytes) {
    error = QObject::tr(
                "CSV: the rows of %1 columns take more than %2 bytes once read, past the "
                "memory budget of %3 bytes (Settings > Data)")
                .arg(cols.size())
                .arg(bytes)
                .arg(limit);
    return TablePtr{};
  };
  if(const int64_t bytes = tableBytes(l, data.size(), cols.size(), recipe); bytes > limit)
    return pastBudget(bytes);
  if(l.bytesPerRecord > 0.)
  {
    int64_t estimate = int64_t(double(data.size()) / l.bytesPerRecord) + 1;
    if(recipe.maxRows >= 0)
      estimate = std::min(estimate, recipe.maxRows);
    b.reserve(std::min(estimate, limit / rowBytes));
  }

  CsvTokenizer tok{data, l.delimiter};
  // A record, a quoted field of the whole file included, within the budget
  tok.setLimit(b.budget().room());
  std::vector<std::string_view> fields;
  fields.reserve(l.columns + 4);
  for(int skip = std::max(0, recipe.skipRows); skip > 0 && tok.next(fields); skip--)
    ;
  if(l.header)
    while(tok.next(fields) && isBlank(fields))
      ;

  std::string tmp;
  int64_t records = 0, without_time = 0;
  MalformedRecords malformed;
  progress.set(0, int64_t(total));
  while(tok.next(fields))
  {
    if(isBlank(fields))
      continue;
    if(recipe.maxRows >= 0 && b.rows() >= recipe.maxRows)
      break;
    // Rows shorter than the probe's: counted as they come
    if(b.rows() >= limit / rowBytes)
      return pastBudget((b.rows() + 1) * rowBytes);

    if((++records & 4095) == 0)
    {
      progress.set(int64_t(tok.position()), int64_t(total));
      if(progress.cancelled())
      {
        error = QObject::tr("Cancelled");
        return {};
      }
    }

    if(std::ssize(fields) > l.columns || tok.unterminated())
      malformed.add(tok.records(), tok.unterminated());

    if(tc >= 0)
    {
      auto t = tc < std::ssize(fields)
                   ? parseCellTime(fields[tc], l.delimiter, TimeFormat::of(recipe), tmp)
                   : std::nullopt;
      if(!t)
      {
        without_time++;
        continue;
      }
      b.time(*t);
    }

    for(std::size_t k = 0; k < cols.size(); k++)
    {
      const int c = cols[k];
      if(c >= std::ssize(fields) || isMissingMarker(fields[c]))
      {
        b.missing(k);
        continue;
      }
      double v{};
      bool integral{};
      int64_t exact{};
      bool hasExact{};
      if(!parseCellNumber(fields[c], l.delimiter, v, integral, exact, hasExact, tmp))
        b.text(k, fields[c]);
      else if(hasExact && exact != missingInteger)
        b.integer(k, exact);
      else
        // INT64_MIN marks a missing exact integer: that one is a number
        b.number(k, v, integral && !hasExact);
    }
    b.endRow();
  }

  if(tok.overLimit())
  {
    error = recordPastBudget(tok, b.budget().room());
    return {};
  }
  if(tc >= 0 && b.rows() == 0 && without_time > 0)
  {
    error = QObject::tr("No cell of column %1 is a time in the chosen unit")
                .arg(QString::fromStdString(names[tc]));
    return {};
  }

  progress.set(int64_t(total), int64_t(total));
  auto t = b.finalize();
  if(!t)
  {
    error = budgetError(b.budget());
    return {};
  }
  t->malformed = malformed;
  return t;
}
}

namespace Dataset
{
namespace
{
//! Rows between two positions kept by the index of a streamed CSV file.
constexpr int64_t csvIndexStride = 1024;

//! A streamed CSV file: its rows are found again from the positions the
//! index pass kept, read from the file and parsed as that pass did.
class CsvRowSource final : public RowSource
{
public:
  //! Not mapped once indexed: read by ranges
  std::unique_ptr<detail::MappedFile> file;
  //! Where the rows start in the file: after a byte order mark
  int64_t base{};
  int64_t size{};
  char delimiter{','};
  std::vector<int> cols;
  int timeColumn{-1};
  TimeFormat timeFormat{};
  //! Offset after `base` of rows 0, stride, 2 × stride...
  std::vector<uint64_t> index;
  Table layout;
  int64_t rows{};
  //! Sorted, the file's times never increasing: the rows play from its last
  //! one, those of one time in their order in the file, as a stable sort by
  //! time puts them. @p times: as they play.
  bool reversed{};
  SharedVector<int64_t> times;

  bool read(int64_t first, int64_t count, Table& out, QString& error) const override
  {
    if(first < 0 || count < 0 || first + count > rows)
    {
      error = QObject::tr("Rows out of the file");
      return false;
    }
    prepareChunk(layout, count, out);
    if(count == 0)
      return true;
    if(!reversed)
      return readFile(first, first + count, out, [first](int64_t f) { return f - first; }, error);

    // The rows of one time are as many in the file, the times mirrored: the
    // played rows [lo, hi) of a time are the file's [rows - hi, rows - lo).
    const auto& t = times.get();
    const auto runOf = [&t](int64_t p) {
      const auto [a, b] = std::equal_range(t.begin(), t.end(), t[p]);
      return std::pair{int64_t(a - t.begin()), int64_t(b - t.begin())};
    };
    const int64_t fileFirst = rows - runOf(first + count - 1).second;
    const int64_t fileEnd = rows - runOf(first).first;
    std::pair<int64_t, int64_t> run{-1, -1};
    return readFile(fileFirst, fileEnd, out, [&](int64_t f) -> int64_t {
      const int64_t p0 = rows - 1 - f;
      if(p0 < run.first || p0 >= run.second)
        run = runOf(p0);
      const int64_t p = run.first + (f - (rows - run.second));
      return p >= first && p < first + count ? p - first : -1;
    }, error);
  }

private:
  //! Rows [first, end) of the file, each into the row of @p out that @p at
  //! gives, if any.
  template <typename At>
  bool readFile(int64_t first, int64_t end, Table& out, At at, QString& error) const
  {
    const int64_t count = end - first;
    // The bytes from the indexed row before `first` to the one after the
    // last row asked for, or to the end
    const int64_t e = first / csvIndexStride;
    const auto next = std::size_t((first + count - 1) / csvIndexStride + 1);
    const int64_t from = base + int64_t(index[e]);
    const int64_t to = next < index.size() ? base + int64_t(index[next]) : size;
    std::lock_guard lock{m_mutex};
    if(!file->readAt(from, to - from, m_bytes, error))
      return false;
    CsvTokenizer tok{m_bytes, delimiter};
    tok.setLimit(detail::tableLimit());
    std::vector<std::string_view> fields;
    fields.reserve(cols.size() + 8);
    std::string tmp;
    int64_t row = e * csvIndexStride;
    while(row < first + count && tok.next(fields))
    {
      if(isBlank(fields))
        continue;
      if(timeColumn >= 0
         && !(timeColumn < std::ssize(fields)
              && parseCellTime(fields[timeColumn], delimiter, timeFormat, tmp)))
        continue;
      if(row++ < first)
        continue;

      const int64_t r = at(row - 1);
      if(r < 0)
        continue;
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const int c = cols[k];
        const auto& info = layout.columns[k];
        if(c >= std::ssize(fields) || isMissingMarker(fields[c]))
          continue;
        double v{};
        bool integral{};
        int64_t exact{};
        bool hasExact{};
        const bool num
            = parseCellNumber(fields[c], delimiter, v, integral, exact, hasExact, tmp);
        if(info.storage == Storage::Numeric)
        {
          if(num)
          {
            out.numericBlocks[info.offset].mut()[r] = float(v);
            if(info.exact >= 0 && ossia::safe_isfinite(v))
              out.exactBlocks[info.exact].mut()[r] = hasExact ? exact : int64_t(v);
          }
        }
        else
        {
          auto& g = out.generic[info.offset].mut()[r];
          if(!num)
            g = std::string(fields[c]);
          else if(integral && std::abs(v) <= double(std::numeric_limits<int32_t>::max()))
            g = int32_t(v);
          else
            g = float(v);
        }
      }
    }
    if(tok.overLimit())
    {
      error = recordPastBudget(tok, detail::tableLimit());
      return false;
    }
    if(row != first + count)
    {
      error = QObject::tr("The file changed since it was indexed");
      return false;
    }
    return true;
  }

  mutable std::mutex m_mutex;
  mutable std::string m_bytes;
};
}

int64_t CSVReader::memoryEstimate(const QString& path, const Recipe& recipe) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
      return 0;
    const std::string_view data = skipBom(f.data);
    const Layout l = analyze(data, &recipe);
    const auto cols = detail::selectedColumns(recipe, l.columns);
    return std::max(
        int64_t(f.data.size()), tableBytes(l, data.size(), cols.size(), recipe));
  }
  catch(...)
  {
  }
  return Reader::memoryEstimate(path, recipe);
}

StreamPtr CSVReader::openStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  if(!streamable(recipe.order))
  {
    error = orderNotStreamable();
    return {};
  }
  try
  {
    auto src = std::make_shared<CsvRowSource>();
    src->file = std::make_unique<detail::MappedFile>(path);
    if(!src->file->ok)
    {
      error = src->file->error;
      return {};
    }
    const std::size_t total = src->file->data.size();
    std::string_view data = skipBom(src->file->data);
    if(data.find_first_not_of(" \t\r\n") == std::string_view::npos)
    {
      error = QObject::tr("The file is empty");
      return {};
    }

    const Layout l = analyze(data, &recipe);
    std::vector<std::string> names, units;
    headerNames(l, names, units);
    if(recipe.timeColumn >= l.columns)
    {
      error = QObject::tr("No time column %1").arg(recipe.timeColumn);
      return {};
    }
    src->delimiter = l.delimiter;
    src->cols = detail::selectedColumns(recipe, l.columns);
    src->timeColumn = recipe.timeColumn;
    src->timeFormat = TimeFormat::of(recipe);
    const auto& cols = src->cols;
    const int tc = recipe.timeColumn;

    // What the cells of each column were, as TableBuilder decides its tier
    struct Kind
    {
      //! exact: every number an integer an int64 holds, INT64_MIN aside
      bool text{}, number{}, integral{true}, exact{true};
      double maxAbs{};
      //! Of its texts, all the rows together
      int64_t textBytes{};
    };
    std::vector<Kind> kinds(cols.size());
    std::vector<ColumnInfo> provisional(cols.size());
    StreamStats stats{provisional};

    const int64_t estimate
        = l.bytesPerRecord > 0. ? int64_t(double(data.size()) / l.bytesPerRecord) + 1 : 0;
    std::vector<int64_t> times;
    const int64_t maxTimes = detail::maxIndexedTimes();
    if(tc >= 0)
      times.reserve(std::min(
          recipe.maxRows >= 0 ? std::min(estimate, recipe.maxRows) : estimate, maxTimes));
    src->index.reserve(estimate / csvIndexStride + 2);

    CsvTokenizer tok{data, l.delimiter};
    tok.setLimit(detail::tableLimit());
    std::vector<std::string_view> fields;
    fields.reserve(l.columns + 4);
    for(int skip = std::max(0, recipe.skipRows); skip > 0 && tok.next(fields); skip--)
      ;
    if(l.header)
      while(tok.next(fields) && isBlank(fields))
        ;

    std::string tmp;
    int64_t rows = 0, records = 0, without_time = 0;
    MalformedRecords malformed;
    // Where the rows used end: past them the file is not read
    std::size_t used = data.size();
    // Sorted: the times so far, in the file's order, never decrease or never
    // increase. Played from its last row, a file written newest first is.
    bool ascending = true, descending = true;
    const std::size_t bomOffset = data.data() - src->file->data.data();
    std::size_t released = 0;
    progress.set(0, int64_t(total));
    for(;;)
    {
      const std::size_t start = tok.position();
      if(!tok.next(fields))
        break;
      if(isBlank(fields))
        continue;
      if(recipe.maxRows >= 0 && rows >= recipe.maxRows)
      {
        used = start;
        break;
      }
      if(std::ssize(fields) > l.columns || tok.unterminated())
        malformed.add(tok.records(), tok.unterminated());
      if((++records & 4095) == 0)
      {
        progress.set(int64_t(tok.position()), int64_t(total));
        if(progress.cancelled())
        {
          error = QObject::tr("Cancelled");
          return {};
        }
        // The file passed through is not kept in memory
        if(tok.position() - released > (std::size_t(64) << 20))
        {
          src->file->release(bomOffset + released, start - released);
          released = start;
        }
      }

      if(tc >= 0)
      {
        auto t = tc < std::ssize(fields)
                     ? parseCellTime(fields[tc], l.delimiter, TimeFormat::of(recipe), tmp)
                     : std::nullopt;
        if(!t)
        {
          without_time++;
          continue;
        }
        if(recipe.order == RowOrder::Sorted)
        {
          // Sorted, rows in no time order would have to be read whole
          if(!times.empty())
          {
            ascending = ascending && *t >= times.back();
            descending = descending && *t <= times.back();
          }
          if(!ascending && !descending)
          {
            error = rowsNotInTimeOrder();
            return {};
          }
        }
        else if(!times.empty() && *t < times.back())
        {
          // As stored, a time earlier than one before plays at that one
          *t = times.back();
        }
        if(std::ssize(times) >= maxTimes)
        {
          error = detail::timesNotIndexed();
          return {};
        }
        times.push_back(*t);
      }
      if(rows % csvIndexStride == 0)
        src->index.push_back(start);

      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const int c = cols[k];
        if(c >= std::ssize(fields) || isMissingMarker(fields[c]))
        {
          stats.missing(k);
          continue;
        }
        double v{};
        bool integral{};
        int64_t exact{};
        bool hasExact{};
        auto& kd = kinds[k];
        if(parseCellNumber(fields[c], l.delimiter, v, integral, exact, hasExact, tmp))
        {
          kd.number = true;
          if(ossia::safe_isfinite(v))
          {
            kd.integral = kd.integral && integral;
            kd.exact = kd.exact && hasExact && exact != missingInteger;
            kd.maxAbs = std::max(kd.maxAbs, std::abs(v));
          }
          else if(!ossia::safe_isnan(v))
          {
            // As TableBuilder: no int holds an infinity
            kd.integral = false;
          }
          stats.number(k, 0, float(v));
        }
        else
        {
          kd.text = true;
          kd.textBytes += int64_t(fields[c].size());
        }
      }
      stats.endRow();
      rows++;
    }
    if(tok.overLimit())
    {
      error = recordPastBudget(tok, detail::tableLimit());
      return {};
    }

    if(tc >= 0 && rows == 0 && without_time > 0)
    {
      error = QObject::tr("No cell of column %1 is a time in the chosen unit")
                  .arg(QString::fromStdString(names[tc]));
      return {};
    }

    auto s = std::make_shared<Stream>();
    auto& schema = s->schema;
    schema.rows = rows;
    schema.rate = recipe.rate > 0. ? recipe.rate : 1.;
    schema.malformed = malformed;
    schema.columns.resize(cols.size());
    int32_t exactBlocks = 0;
    int64_t textBytes = 0;
    for(std::size_t k = 0; k < cols.size(); k++)
    {
      auto& info = schema.columns[k];
      const auto& kd = kinds[k];
      info.name = names[cols[k]];
      info.unit = units[cols[k]];
      if(kd.text)
      {
        textBytes += kd.textBytes;
        info.storage = Storage::Generic;
        // Text and numbers mixed: no single type
        info.type = kd.number ? ossia::val_type::NONE : ossia::val_type::STRING;
      }
      else
      {
        constexpr double int_max = std::numeric_limits<int32_t>::max();
        info.storage = Storage::Numeric;
        info.width = 1;
        // Past int64 they are not whole numbers to TableBuilder either; up to
        // INT64_MAX when all of them were read as integers
        const bool whole
            = kd.number && kd.integral && (kd.exact || kd.maxAbs < 9.2e18);
        info.type = (whole && kd.maxAbs <= int_max) ? ossia::val_type::INT
                                                    : ossia::val_type::FLOAT;
        // Whole numbers float32 does not all hold: kept exactly as well, as
        // a table read whole keeps them (Table::exactBlocks)
        if(whole && kd.maxAbs > double(int64_t(1) << 24))
          info.exact = exactBlocks++;
      }
    }
    assignOffsets(schema.columns);
    stats.finish(schema.columns, s->overview);
    // A chunk of long texts holds fewer rows: its texts count
    s->textBytes = rows > 0 ? (textBytes + rows - 1) / rows : 0;
    const bool reversed = tc >= 0 && !ascending;
    if(reversed)
      std::reverse(times.begin(), times.end());
    if(tc >= 0)
      schema.time = std::move(times);

    src->base = int64_t(bomOffset);
    src->size = int64_t(bomOffset + used);
    src->file->unmap();
    src->layout.columns = schema.columns;
    src->layout.rate = schema.rate;
    src->rows = rows;
    src->reversed = reversed;
    src->times = schema.time;

    // Played from its end: the overview is of the rows in that order, read
    // again from the file
    if(reversed)
    {
      StreamStats played{schema.columns};
      Table chunk;
      // By chunks of about 4 MiB, texts included, as the stream window reads
      const int64_t chunkRows
          = std::clamp<int64_t>((int64_t(4) << 20) / std::max<int64_t>(s->rowBytes(), 1), 1, 65536);
      for(int64_t first = 0; first < rows; first += chunkRows)
      {
        if(progress.cancelled())
        {
          error = QObject::tr("Cancelled");
          return {};
        }
        if(!src->read(first, std::min(chunkRows, rows - first), chunk, error))
          return {};
        played.add(chunk);
      }
      auto columns = schema.columns;
      played.finish(columns, s->overview);
    }
    s->source = std::move(src);
    progress.set(int64_t(total), int64_t(total));
    return s;
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to index %1").arg(path);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
  }
  return {};
}
}
