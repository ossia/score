#include "Columnar.hpp"

#include <ossia/math/safe_math.hpp>

#include <QObject>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace Dataset::detail
{
int64_t columnarEstimate(
    std::span<const ColumnPlan> plans, std::span<const int> cols, int64_t rows,
    bool timeColumn, int64_t variableBytes) noexcept
{
  // What a row of each column holds once read
  double perRow = timeColumn ? double(sizeof(int64_t)) : 0.;
  for(int c : cols)
  {
    if(c < 0 || c >= std::ssize(plans))
      continue;
    const auto& p = plans[c];
    switch(p.kind)
    {
      case ColumnPlan::Number:
      case ColumnPlan::Boolean:
        perRow += sizeof(float);
        break;
      case ColumnPlan::Fixed:
        perRow += double(sizeof(float)) * p.width;
        break;
      case ColumnPlan::List:
        perRow += sizeof(uint64_t);
        break;
      case ColumnPlan::Time:
        // Durations are seconds; dates ISO 8601 text
        perRow += p.time == NativeTime::Duration ? double(sizeof(float))
                                                 : double(sizeof(ossia::value)) + 32.;
        break;
      case ColumnPlan::Text:
      case ColumnPlan::Other:
        perRow += sizeof(ossia::value);
        break;
    }
  }
  // A row of no column costs too: what an Index or Time output packs of it
  perRow = std::max(perRow, double(sizeof(float)));
  const double total = double(std::max<int64_t>(rows, 0)) * perRow
                       + double(std::max<int64_t>(variableBytes, 0));
  return total >= 0x1p63 ? std::numeric_limits<int64_t>::max() : int64_t(total);
}

bool variableSize(const ColumnPlan& p) noexcept
{
  return p.kind == ColumnPlan::List || p.kind == ColumnPlan::Text
         || p.kind == ColumnPlan::Other;
}

TimeUnit suggestedUnit(const ColumnPlan& p) noexcept
{
  const bool date = p.time == NativeTime::Date;
  switch(p.nsPerUnit)
  {
    case 1:
      return date ? TimeUnit::EpochNanoseconds : TimeUnit::Nanoseconds;
    case 1'000:
      return date ? TimeUnit::EpochMicroseconds : TimeUnit::Microseconds;
    case 1'000'000:
      return date ? TimeUnit::EpochMilliseconds : TimeUnit::Milliseconds;
    default:
      return date ? TimeUnit::EpochSeconds : TimeUnit::Seconds;
  }
}

namespace
{
// Howard Hinnant's civil_from_days
struct civil
{
  int64_t y;
  unsigned m, d;
};
constexpr civil civil_from_days(int64_t z) noexcept
{
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  return {y + (m <= 2), m, d};
}

void putDigits(std::string& out, int64_t v, int digits)
{
  char buf[20];
  for(int i = digits - 1; i >= 0; i--)
  {
    buf[i] = char('0' + v % 10);
    v /= 10;
  }
  out.append(buf, digits);
}
}

std::string formatIso8601(int64_t ns, bool dateOnly)
{
  constexpr int64_t ns_per_day = 86'400'000'000'000;
  int64_t days = ns / ns_per_day;
  int64_t rem = ns % ns_per_day;
  if(rem < 0)
  {
    rem += ns_per_day;
    days--;
  }
  const auto c = civil_from_days(days);
  if(c.y < 0 || c.y > 9999)
    return {};

  std::string out;
  out.reserve(30);
  putDigits(out, c.y, 4);
  out += '-';
  putDigits(out, c.m, 2);
  out += '-';
  putDigits(out, c.d, 2);
  if(dateOnly)
    return out;

  const int64_t secs = rem / 1'000'000'000;
  const int64_t frac = rem % 1'000'000'000;
  out += 'T';
  putDigits(out, secs / 3600, 2);
  out += ':';
  putDigits(out, (secs / 60) % 60, 2);
  out += ':';
  putDigits(out, secs % 60, 2);
  if(frac != 0)
  {
    out += '.';
    putDigits(out, frac, 9);
    while(out.back() == '0')
      out.pop_back();
  }
  out += 'Z';
  return out;
}

float halfToFloat(uint16_t h) noexcept
{
  const uint32_t sign = uint32_t(h & 0x8000) << 16;
  const uint32_t exp = (h >> 10) & 0x1f;
  uint32_t mant = h & 0x3ff;
  uint32_t bits{};
  if(exp == 0)
  {
    if(mant == 0)
      bits = sign;
    else
    {
      // Subnormal: normalize
      int e = -1;
      do
      {
        e++;
        mant <<= 1;
      } while((mant & 0x400) == 0);
      bits = sign | uint32_t(127 - 15 - e) << 23 | (mant & 0x3ff) << 13;
    }
  }
  else if(exp == 0x1f)
    bits = sign | 0x7f800000 | mant << 13;
  else
    bits = sign | (exp + 127 - 15) << 23 | mant << 13;
  return std::bit_cast<float>(bits);
}

std::size_t
ColumnarTable::addColumn(const ColumnPlan& plan, std::string name, std::string unit)
{
  auto& c = m_cols.emplace_back();
  c.plan = plan;
  c.info.name = std::move(name);
  c.info.unit = std::move(unit);
  switch(plan.kind)
  {
    case ColumnPlan::Number:
      c.info.storage = Storage::Numeric;
      c.info.type = plan.integral ? ossia::val_type::INT : ossia::val_type::FLOAT;
      c.info.width = 1;
      break;
    case ColumnPlan::Boolean:
      c.info.storage = Storage::Numeric;
      c.info.type = ossia::val_type::BOOL;
      c.info.width = 1;
      break;
    case ColumnPlan::Fixed:
      c.info.storage = Storage::Numeric;
      c.info.width = std::max<uint32_t>(plan.width, 1);
      c.info.type = c.info.width == 2   ? ossia::val_type::VEC2F
                    : c.info.width == 3 ? ossia::val_type::VEC3F
                    : c.info.width == 4 ? ossia::val_type::VEC4F
                    : c.info.width == 1 ? ossia::val_type::FLOAT
                                        : ossia::val_type::LIST;
      break;
    case ColumnPlan::List:
      c.info.storage = Storage::Ragged;
      c.info.type = ossia::val_type::LIST;
      c.info.width = 0;
      c.offsets.push_back(0);
      break;
    case ColumnPlan::Time:
      // Durations and times of day as seconds; dates as ISO 8601 text
      if(plan.time == NativeTime::Duration)
      {
        c.info.storage = Storage::Numeric;
        c.info.type = ossia::val_type::FLOAT;
        c.info.width = 1;
        if(c.info.unit.empty())
          c.info.unit = "s";
      }
      else
      {
        c.info.storage = Storage::Generic;
        c.info.type = ossia::val_type::STRING;
        c.info.width = 0;
      }
      break;
    case ColumnPlan::Text:
      c.info.storage = Storage::Generic;
      c.info.type = ossia::val_type::STRING;
      c.info.width = 0;
      break;
    case ColumnPlan::Other:
      c.info.storage = Storage::Generic;
      c.info.type = ossia::val_type::NONE;
      c.info.width = 0;
      break;
  }
  m_cols.back().budget = m_budget.get();
  return m_cols.size() - 1;
}

namespace
{
//! The bytes the vectors of the columns and the times hold
int64_t heldBytes(
    std::span<const ColumnarTable::Column> cols, std::size_t times, std::size_t marks) noexcept
{
  int64_t n = int64_t(times * sizeof(int64_t) + marks);
  for(const auto& c : cols)
    n += int64_t(
        (c.flat.size() + c.values.size()) * sizeof(float)
        + c.offsets.size() * sizeof(uint64_t) + c.exact.size() * sizeof(int64_t)
        + c.gen.size() * sizeof(ossia::value));
  return n;
}
}

void ColumnarTable::endBatch(int64_t n) noexcept
{
  m_rows += n;
  tally();
}

void ColumnarTable::tally() noexcept
{
  const int64_t held = heldBytes(m_cols, m_time.size(), m_timeMissing.size());
  m_budget->charge(held - m_counted);
  m_counted = held;
}

int64_t ColumnarTable::rowBytes() const noexcept
{
  int64_t perRow = m_hasTime ? int64_t(sizeof(int64_t) + 1) : 0;
  for(const auto& c : m_cols)
    perRow += c.info.storage == Storage::Numeric  ? int64_t(c.info.width * sizeof(float))
              : c.info.storage == Storage::Ragged ? int64_t(sizeof(uint64_t))
                                                  : int64_t(sizeof(ossia::value));
  return perRow;
}

void ColumnarTable::reserve(int64_t rows)
{
  if(rows <= 0)
    return;
  // What the metadata say, no more than the budget of a whole read holds:
  // a guess, which a block of a streamed file grows past as it is decoded
  rows = std::min(
      rows, std::min(m_budget->room(), tableLimit()) / std::max<int64_t>(rowBytes(), 1));
  if(m_hasTime)
  {
    m_time.reserve(rows);
    m_timeMissing.reserve(rows);
  }
  for(auto& c : m_cols)
  {
    switch(c.info.storage)
    {
      case Storage::Numeric:
        c.flat.reserve(std::size_t(rows) * c.info.width);
        break;
      case Storage::Ragged:
        c.offsets.reserve(std::size_t(rows) + 1);
        break;
      case Storage::Generic:
        c.gen.reserve(rows);
        break;
    }
  }
}

namespace
{
template <typename T>
void keepRows(std::vector<T>& v, std::span<const uint8_t> missing, std::size_t width)
{
  std::size_t w = 0;
  for(std::size_t r = 0; r < missing.size(); r++)
  {
    if(missing[r])
      continue;
    if(w != r)
      for(std::size_t k = 0; k < width; k++)
        v[w * width + k] = std::move(v[r * width + k]);
    w++;
  }
  v.resize(w * width);
}

}

TablePtr ColumnarTable::finish(double rate, QString& error)
{
  if(m_budget->exceeded())
  {
    error = budgetError(*m_budget);
    return {};
  }
  int64_t rows = m_rows;
  for(const auto& c : m_cols)
  {
    const auto expected = c.info.storage == Storage::Numeric ? std::size_t(rows) * c.info.width
                          : c.info.storage == Storage::Ragged ? std::size_t(rows) + 1
                                                               : std::size_t(rows);
    const auto got = c.info.storage == Storage::Numeric  ? c.flat.size()
                     : c.info.storage == Storage::Ragged ? c.offsets.size()
                                                         : c.gen.size();
    if(got != expected)
    {
      error = QObject::tr("Column %1 has %2 cells for %3 rows")
                  .arg(QString::fromStdString(c.info.name))
                  .arg(got)
                  .arg(rows);
      return {};
    }
  }

  if(m_hasTime)
  {
    if(std::ssize(m_time) != rows || std::ssize(m_timeMissing) != rows)
    {
      error = QObject::tr("The time column does not have a time per row");
      return {};
    }
    const auto dropped = std::count(m_timeMissing.begin(), m_timeMissing.end(), 1);
    if(dropped == rows && rows > 0 && !m_part)
    {
      error = QObject::tr("No cell of the time column is a time");
      return {};
    }
    if(dropped > 0)
    {
      // As the text readers do: a row without a time is not read
      keepRows(m_time, m_timeMissing, 1);
      for(auto& c : m_cols)
      {
        switch(c.info.storage)
        {
          case Storage::Numeric:
            keepRows(c.flat, m_timeMissing, c.info.width);
            if(c.exactOn && c.exact.size() == std::size_t(rows))
              keepRows(c.exact, m_timeMissing, 1);
            else
              c.exact.clear();
            break;
          case Storage::Generic:
            keepRows(c.gen, m_timeMissing, 1);
            break;
          case Storage::Ragged: {
            std::vector<float> values;
            std::vector<uint64_t> offsets;
            values.reserve(c.values.size());
            offsets.reserve(rows - dropped + 1);
            offsets.push_back(0);
            for(int64_t r = 0; r < rows; r++)
            {
              if(m_timeMissing[r])
                continue;
              values.insert(
                  values.end(), c.values.begin() + c.offsets[r],
                  c.values.begin() + c.offsets[r + 1]);
              offsets.push_back(values.size());
            }
            c.values = std::move(values);
            c.offsets = std::move(offsets);
            break;
          }
        }
      }
      rows -= dropped;
    }
  }

  auto t = std::make_shared<Table>();
  t->rows = rows;
  t->rate = rate > 0. ? rate : 1.;
  t->columns.reserve(m_cols.size());
  for(auto& c : m_cols)
  {
    auto& info = t->columns.emplace_back(std::move(c.info));

    // Lists all as long as each other: numbers of a fixed width
    if(info.storage == Storage::Ragged && c.plan.fixedIfUniform && rows > 0)
    {
      uint64_t width = 0;
      bool uniform = true;
      for(int64_t r = 0; r < rows && uniform; r++)
      {
        const uint64_t n = c.offsets[r + 1] - c.offsets[r];
        if(n == 0)
          continue;
        if(width == 0)
          width = n;
        else if(n != width)
          uniform = false;
      }
      // As wide as the widest list, empty rows too: kept as lists past the
      // memory budget
      const int64_t held = int64_t(c.values.size() * sizeof(float) + c.offsets.size() * sizeof(uint64_t));
      int64_t bytes{};
      if(uniform && width > 0 && width <= 4096
         && !mul_overflow(rows * int64_t(sizeof(float)), int64_t(width), &bytes)
         && (bytes <= held || m_budget->charge(bytes - held)))
      {
        c.flat.clear();
        c.flat.reserve(std::size_t(rows) * width);
        for(int64_t r = 0; r < rows; r++)
        {
          const auto b = c.offsets[r], e = c.offsets[r + 1];
          if(b == e)
            appendMissing(c.flat, width);
          else
            c.flat.insert(c.flat.end(), c.values.begin() + b, c.values.begin() + e);
        }
        c.values = {};
        c.offsets = {};
        info.storage = Storage::Numeric;
        info.width = uint32_t(width);
        info.type = width == 1   ? ossia::val_type::FLOAT
                    : width == 2 ? ossia::val_type::VEC2F
                    : width == 3 ? ossia::val_type::VEC3F
                    : width == 4 ? ossia::val_type::VEC4F
                                 : ossia::val_type::LIST;
      }
    }

    switch(info.storage)
    {
      case Storage::Numeric:
        if(info.type == ossia::val_type::INT && c.wide)
          info.type = ossia::val_type::FLOAT;
        info.offset = t->numericBlocks.size();
        // Only when every row went through keepExact
        if(c.exactOn && info.width == 1 && c.exact.size() == c.flat.size()
           && (info.type == ossia::val_type::INT || info.type == ossia::val_type::FLOAT))
        {
          info.exact = int32_t(t->exactBlocks.size());
          t->exactBlocks.push_back(std::move(c.exact));
        }
        t->numericBlocks.push_back(std::move(c.flat));
        break;
      case Storage::Ragged:
        info.offset = t->ragged.size();
        t->ragged.push_back({std::move(c.values), std::move(c.offsets)});
        break;
      case Storage::Generic: {
        info.offset = t->generic.size();
        if(c.plan.kind == ColumnPlan::Other)
        {
          // The type of the values when they all have the same
          info.type = ossia::val_type::NONE;
          bool first = true;
          for(const auto& v : c.gen)
          {
            if(!v.valid())
              continue;
            if(first)
            {
              info.type = v.get_type();
              first = false;
            }
            else if(v.get_type() != info.type)
            {
              info.type = ossia::val_type::NONE;
              break;
            }
          }
        }
        t->generic.push_back(std::move(c.gen));
        break;
      }
    }
  }
  m_cols.clear();

  if(m_hasTime)
    t->time = std::move(m_time);
  // Reversed also without times: rows at the rate
  applyRowOrder(*t, m_order);
  computeStatistics(*t);
  if(!t->valid())
  {
    error = QObject::tr("The columns of the file do not make a table");
    return {};
  }
  return t;
}

Probe probeColumnar(const Table& t, std::span<const ColumnPlan> plans, const QString& format)
{
  auto p = probeFromTable(t, format);

  // A column of dates by its type is the time column, in the unit of its type
  int native = -1;
  const int tc = p.suggested.timeColumn;
  if(tc >= 0 && tc < std::ssize(plans) && plans[tc].kind == ColumnPlan::Time)
    native = tc;
  // Never the only column: none would be left to play
  for(std::size_t i = 0; native < 0 && plans.size() > 1 && i < plans.size(); i++)
    if(plans[i].kind == ColumnPlan::Time && plans[i].time == NativeTime::Date)
      native = int(i);
  if(native >= 0)
  {
    p.suggested.timeColumn = native;
    p.suggested.timeUnit = suggestedUnit(plans[native]);
    p.timeUnitAmbiguous = false;
  }
  return p;
}
}
