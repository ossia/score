#include "TableEdit.hpp"

#include <State/Value.hpp>
#include <State/ValueClipboard.hpp>
#include <State/ValueSerialization.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QMimeData>

#include <Dataset/Reader.hpp>

#include <ctre.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>

namespace Dataset
{
namespace
{
QString tr(const char* s)
{
  return QCoreApplication::translate("Dataset::Editor", s);
}

bool numberOf(const ossia::value& v, double& out) noexcept
{
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      out = *v.target<float>();
      return true;
    case ossia::val_type::INT:
      out = *v.target<int>();
      return true;
    case ossia::val_type::BOOL:
      out = *v.target<bool>() ? 1. : 0.;
      return true;
    default:
      return false;
  }
}

//! The numbers of a value: one, or those of a vector or a list of numbers.
std::optional<std::vector<float>> numbersOfValue(const ossia::value& v)
{
  std::vector<float> res;
  double d{};
  if(numberOf(v, d))
  {
    res.push_back(float(d));
    return res;
  }
  switch(v.get_type())
  {
    case ossia::val_type::VEC2F:
    case ossia::val_type::VEC3F:
    case ossia::val_type::VEC4F:
    case ossia::val_type::LIST: {
      const auto l = ossia::convert<std::vector<ossia::value>>(v);
      res.reserve(l.size());
      for(const auto& e : l)
      {
        if(!numberOf(e, d))
          return std::nullopt;
        res.push_back(float(d));
      }
      return res;
    }
    default:
      return std::nullopt;
  }
}

//! The numbers of `text`: one, or a list, with or without brackets.
std::optional<std::vector<float>> numbersOf(const QString& text)
{
  const auto parse = [](const QString& s) -> std::optional<std::vector<float>> {
    auto v = State::parseValue(s.toStdString());
    if(!v || !v->valid())
      return std::nullopt;
    return numbersOfValue(*v);
  };
  const QString s = text.trimmed();
  if(auto r = parse(s))
    return r;
  if(!s.startsWith('['))
    return parse(QStringLiteral("[%1]").arg(s));
  return std::nullopt;
}

/**
 * @brief Whether the floats of a numeric cell are values of its column's
 * type: the display, the outlets and the statistics read an int or a bool
 * column each in their own way, which only agree on such values.
 */
bool keepsType(const ColumnInfo& info, std::span<const float> v) noexcept
{
  constexpr double int_max = std::numeric_limits<int32_t>::max();
  switch(info.type)
  {
    case ossia::val_type::INT:
      return std::all_of(v.begin(), v.end(), [=](float f) {
        return ossia::safe_isnan(f)
               || (ossia::safe_isfinite(f) && std::trunc(f) == f
                   && std::abs(double(f)) <= int_max);
      });
    case ossia::val_type::BOOL:
      return std::all_of(v.begin(), v.end(), [](float f) {
        return ossia::safe_isnan(f) || f == 0.f || f == 1.f;
      });
    default:
      return true;
  }
}

//! An exact cell as the float says it
int64_t integerOf(float f) noexcept
{
  return ossia::safe_isfinite(f) ? int64_t(std::llround(f)) : missingInteger;
}

//! A whole number spelled the whole of @p text, exactly
std::optional<int64_t> wholeNumber(const QString& text) noexcept
{
  const QByteArray s = text.trimmed().toLatin1();
  int64_t v{};
  const char* b = s.constData();
  if(!s.isEmpty() && *b == '+')
    b++;
  auto [p, ec] = std::from_chars(b, s.constData() + s.size(), v);
  if(ec != std::errc{} || p != s.constData() + s.size())
    return std::nullopt;
  return v;
}

//! Exact integers for a column of whole numbers that takes one float32 does
//! not hold: its block is made from its floats, its cells kept from then on.
void writeExact(
    Table& t, ColumnInfo& info, int64_t first, std::span<const int64_t> v,
    std::span<const float> floats)
{
  if(info.storage != Storage::Numeric || info.width != 1)
    return;
  if(info.exact < 0)
  {
    if(info.type != ossia::val_type::INT
       || !std::ranges::any_of(v, [](int64_t x) { return x != missingInteger && beyondFloat(x); }))
      return;
    const auto& f = t.numericBlocks[info.offset].get();
    std::vector<int64_t> block(f.size());
    for(std::size_t r = 0; r < f.size(); r++)
      block[r] = integerOf(f[r]);
    info.exact = int32_t(t.exactBlocks.size());
    t.exactBlocks.emplace_back(std::move(block));
  }
  auto& e = t.exactBlocks[info.exact].mut();
  for(std::size_t i = 0; i < floats.size(); i++)
    e[first + i] = i < v.size() ? v[i] : integerOf(floats[i]);

  // The last integer float32 does not hold is gone, an edit undone: the column
  // is one of floats again, as it is read
  if(info.type != ossia::val_type::INT || std::ranges::any_of(e, [](int64_t x) {
       return x != missingInteger && beyondFloat(x);
     }))
    return;
  const auto dropped = info.exact;
  t.exactBlocks.erase(t.exactBlocks.begin() + dropped);
  info.exact = -1;
  for(auto& c : t.columns)
    if(c.exact > dropped)
      c.exact--;
}

QString typeError(const ColumnInfo& info)
{
  return info.type == ossia::val_type::BOOL
             ? tr("%1 expects true or false").arg(QString::fromStdString(info.name))
             : tr("%1 expects a whole number").arg(QString::fromStdString(info.name));
}
}

Cell cellOf(const Table& t, int64_t row, int column)
{
  Cell c;
  if(column < 0 || column >= std::ssize(t.columns) || row < 0 || row >= t.rows)
    return c;
  switch(t.columns[column].storage)
  {
    case Storage::Numeric: {
      const auto f = t.numeric(column, row);
      c.floats.assign(f.begin(), f.end());
      if(const int64_t* e = t.exact(column, row))
        c.integers = {*e};
      break;
    }
    case Storage::Ragged: {
      const auto f = t.list(column, row);
      c.floats.assign(f.begin(), f.end());
      break;
    }
    case Storage::Generic:
      c.value = t.any(column, row);
      break;
  }
  return c;
}

bool cellFits(const Table& t, int64_t row, int column, const Cell& c) noexcept
{
  if(column < 0 || column >= std::ssize(t.columns) || row < 0 || row >= t.rows)
    return false;
  const auto& info = t.columns[column];
  return info.storage != Storage::Numeric || c.floats.size() == info.width;
}

TablePtr withCell(const Table& t, int64_t row, int column, const Cell& c)
{
  if(!cellFits(t, row, column, c))
    return {};

  // Copies the pointers to the blocks; mut() copies the one changed
  auto copy = std::make_shared<Table>(t);
  auto& info = copy->columns[column];
  switch(info.storage)
  {
    case Storage::Numeric:
      std::memcpy(
          copy->numericBlocks[info.offset].mut().data() + row * info.width,
          c.floats.data(), c.floats.size() * sizeof(float));
      writeExact(*copy, info, row, c.integers, c.floats);
      break;
    case Storage::Ragged: {
      auto& r = copy->ragged[info.offset];
      const auto begin = r.offsets[row], end = r.offsets[row + 1];
      const auto& old = r.values.get();
      std::vector<float> values;
      values.reserve(old.size() - (end - begin) + c.floats.size());
      values.insert(values.end(), old.begin(), old.begin() + begin);
      values.insert(values.end(), c.floats.begin(), c.floats.end());
      values.insert(values.end(), old.begin() + end, old.end());
      r.values = std::move(values);

      const int64_t delta = int64_t(c.floats.size()) - int64_t(end - begin);
      if(delta != 0)
      {
        auto& offsets = r.offsets.mut();
        for(std::size_t k = row + 1; k < offsets.size(); k++)
          offsets[k] = uint64_t(int64_t(offsets[k]) + delta);
      }
      break;
    }
    case Storage::Generic:
      copy->generic[info.offset].mut()[row] = c.value;
      break;
  }
  computeStatistics(*copy, column);
  return copy;
}

CellRange
cellsOf(const Table& t, int64_t firstRow, int64_t rows, std::span<const int> columns)
{
  CellRange r;
  if(firstRow < 0 || rows <= 0 || firstRow + rows > t.rows)
    return r;
  r.firstRow = firstRow;
  r.rows = rows;
  r.columns.reserve(columns.size());
  for(int c : columns)
  {
    if(c < 0 || c >= std::ssize(t.columns))
      return CellRange{};
    auto& b = r.columns.emplace_back();
    b.column = c;
    const auto& info = t.columns[c];
    switch(info.storage)
    {
      case Storage::Numeric: {
        const float* p = t.numericBlocks[info.offset].data() + firstRow * info.width;
        b.floats.assign(p, p + rows * info.width);
        if(info.exact >= 0)
        {
          const int64_t* e = t.exactBlocks[info.exact].data() + firstRow;
          b.integers.assign(e, e + rows);
        }
        break;
      }
      case Storage::Ragged: {
        const auto& rc = t.ragged[info.offset];
        const uint64_t begin = rc.offsets[firstRow], end = rc.offsets[firstRow + rows];
        b.floats.assign(rc.values.data() + begin, rc.values.data() + end);
        b.offsets.resize(rows + 1);
        for(int64_t k = 0; k <= rows; k++)
          b.offsets[k] = rc.offsets[firstRow + k] - begin;
        break;
      }
      case Storage::Generic: {
        const auto& g = t.generic[info.offset];
        b.values.assign(g.begin() + firstRow, g.begin() + firstRow + rows);
        break;
      }
    }
  }
  return r;
}

bool cellsFit(const Table& t, const CellRange& r) noexcept
{
  if(r.firstRow < 0 || r.rows <= 0 || r.firstRow + r.rows > t.rows || r.columns.empty())
    return false;
  for(std::size_t i = 0; i < r.columns.size(); i++)
  {
    const auto& b = r.columns[i];
    if(b.column < 0 || b.column >= std::ssize(t.columns))
      return false;
    for(std::size_t j = 0; j < i; j++)
      if(r.columns[j].column == b.column)
        return false;
    const auto& info = t.columns[b.column];
    switch(info.storage)
    {
      case Storage::Numeric:
        if(b.floats.size() != std::size_t(r.rows) * info.width
           || (!b.integers.empty()
               && (info.width != 1 || b.integers.size() != std::size_t(r.rows))))
          return false;
        break;
      case Storage::Ragged:
        if(b.offsets.size() != std::size_t(r.rows) + 1 || b.offsets.front() != 0
           || b.offsets.back() != b.floats.size()
           || !std::is_sorted(b.offsets.begin(), b.offsets.end()))
          return false;
        break;
      case Storage::Generic:
        if(b.values.size() != std::size_t(r.rows))
          return false;
        break;
    }
  }
  return true;
}

Cell cellOf(const CellRange::Block& b, const ColumnInfo& info, int64_t row)
{
  Cell c;
  switch(info.storage)
  {
    case Storage::Numeric:
      c.floats.assign(
          b.floats.begin() + row * info.width,
          b.floats.begin() + (row + 1) * info.width);
      if(!b.integers.empty())
        c.integers = {b.integers[row]};
      break;
    case Storage::Ragged:
      c.floats.assign(
          b.floats.begin() + b.offsets[row], b.floats.begin() + b.offsets[row + 1]);
      break;
    case Storage::Generic:
      c.value = b.values[row];
      break;
  }
  return c;
}

bool setCell(CellRange::Block& b, const ColumnInfo& info, int64_t row, const Cell& c)
{
  switch(info.storage)
  {
    case Storage::Numeric:
      if(c.floats.size() != info.width)
        return false;
      std::copy(c.floats.begin(), c.floats.end(), b.floats.begin() + row * info.width);
      if(info.width == 1 && (!c.integers.empty() || !b.integers.empty()))
      {
        // Exact from now on in this block: the others as their floats say
        if(b.integers.empty())
        {
          b.integers.resize(b.floats.size());
          for(std::size_t k = 0; k < b.floats.size(); k++)
            b.integers[k] = integerOf(b.floats[k]);
        }
        b.integers[row] = c.integers.empty() ? integerOf(c.floats[0]) : c.integers[0];
      }
      return true;
    case Storage::Ragged: {
      const auto begin = b.offsets[row], end = b.offsets[row + 1];
      const auto old = end - begin;
      const auto size = c.floats.size();
      if(size > old)
        b.floats.insert(b.floats.begin() + end, size - old, 0.f);
      else if(size < old)
        b.floats.erase(b.floats.begin() + begin + size, b.floats.begin() + end);
      std::copy(c.floats.begin(), c.floats.end(), b.floats.begin() + begin);
      if(size != old)
        for(std::size_t k = row + 1; k < b.offsets.size(); k++)
          b.offsets[k] = b.offsets[k] - old + size;
      return true;
    }
    case Storage::Generic:
      b.values[row] = c.value;
      return true;
  }
  return false;
}

TablePtr withCells(const Table& t, const CellRange& r)
{
  if(!cellsFit(t, r))
    return {};

  // Copies the pointers to the blocks; mut() copies each block changed once
  auto copy = std::make_shared<Table>(t);
  const int64_t first = r.firstRow, rows = r.rows;
  for(const auto& b : r.columns)
  {
    auto& info = copy->columns[b.column];
    switch(info.storage)
    {
      case Storage::Numeric:
        std::memcpy(
            copy->numericBlocks[info.offset].mut().data() + first * info.width,
            b.floats.data(), b.floats.size() * sizeof(float));
        writeExact(*copy, info, first, b.integers, b.floats);
        break;
      case Storage::Ragged: {
        auto& rc = copy->ragged[info.offset];
        const uint64_t begin = rc.offsets[first], end = rc.offsets[first + rows];
        const auto& old = rc.values.get();
        std::vector<float> values;
        values.reserve(old.size() - (end - begin) + b.floats.size());
        values.insert(values.end(), old.begin(), old.begin() + begin);
        values.insert(values.end(), b.floats.begin(), b.floats.end());
        values.insert(values.end(), old.begin() + end, old.end());
        rc.values = std::move(values);

        auto& offsets = rc.offsets.mut();
        for(int64_t k = 1; k <= rows; k++)
          offsets[first + k] = begin + b.offsets[k];
        const int64_t delta = int64_t(b.floats.size()) - int64_t(end - begin);
        if(delta != 0)
          for(std::size_t k = first + rows + 1; k < offsets.size(); k++)
            offsets[k] = uint64_t(int64_t(offsets[k]) + delta);
        break;
      }
      case Storage::Generic:
        std::copy(
            b.values.begin(), b.values.end(),
            copy->generic[info.offset].mut().begin() + first);
        break;
    }
    computeStatistics(*copy, b.column);
  }
  return copy;
}

QString cellEditText(const Table& t, int column, int component, int64_t row)
{
  if(column < 0 || column >= std::ssize(t.columns) || row < 0 || row >= t.rows)
    return {};
  const auto& info = t.columns[column];
  switch(info.storage)
  {
    case Storage::Numeric:
      if(info.width > 1 && component >= 0 && component < int(info.width))
      {
        const float f = t.numeric(column, row)[component];
        if(!ossia::safe_isfinite(f))
          return ossia::safe_isinf(f) ? QString(f > 0.f ? "inf" : "-inf") : QString{};
        char buf[32];
        const auto res = std::to_chars(buf, buf + sizeof(buf), f);
        return QString::fromLatin1(buf, res.ptr - buf);
      }
      return QString::fromStdString(detail::cellText(t, column, row));
    case Storage::Ragged:
      return QString::fromStdString(detail::cellText(t, column, row));
    case Storage::Generic: {
      const auto& v = t.any(column, row);
      return v.valid() ? State::valueClipboardText(v) : QString{};
    }
  }
  return {};
}

std::optional<float>
parseComponent(const Table& t, int column, const QString& text, QString& error)
{
  if(column < 0 || column >= std::ssize(t.columns)
     || t.columns[column].storage != Storage::Numeric)
  {
    error = tr("This column cannot be edited");
    return std::nullopt;
  }
  if(text.trimmed().isEmpty())
  {
    float f{};
    ossia::safe_set_nan(f);
    return f;
  }
  auto n = numbersOf(text);
  if(!n || n->size() != 1)
  {
    error = tr("%1 expects a number").arg(QString::fromStdString(t.columns[column].name));
    return std::nullopt;
  }
  return n->front();
}

std::vector<std::vector<QString>> parseDelimited(const QString& text)
{
  std::vector<std::vector<QString>> rows;
  QString s = text;
  s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  // The line break after the last line is not another row
  if(s.endsWith(QLatin1Char('\n')))
    s.chop(1);
  const bool tabs = s.contains(QLatin1Char('\t'));
  const bool lines = s.contains(QLatin1Char('\n'));
  if(!tabs && !lines && !s.startsWith(QLatin1Char('"')))
  {
    rows.push_back({s});
    return rows;
  }

  // One line without a tab: one cell, in quotes
  const QChar sep = tabs ? QLatin1Char('\t') : lines ? QLatin1Char(',') : QChar{};
  std::vector<QString> row;
  QString cell;
  bool quoted = false;
  for(qsizetype i = 0; i < s.size(); i++)
  {
    const QChar c = s[i];
    if(quoted)
    {
      if(c == QLatin1Char('"'))
      {
        if(i + 1 < s.size() && s[i + 1] == QLatin1Char('"'))
        {
          cell += c;
          i++;
        }
        else
          quoted = false;
      }
      else
        cell += c;
    }
    else if(c == QLatin1Char('"') && cell.isEmpty())
      quoted = true;
    else if(c == sep)
      row.push_back(std::exchange(cell, QString{}));
    else if(c == QLatin1Char('\n'))
    {
      row.push_back(std::exchange(cell, QString{}));
      rows.push_back(std::exchange(row, {}));
    }
    else
      cell += c;
  }
  row.push_back(std::move(cell));
  rows.push_back(std::move(row));
  return rows;
}

std::optional<Cell>
parseCell(const Table& t, int column, const QString& text, QString& error)
{
  if(column < 0 || column >= std::ssize(t.columns))
  {
    error = tr("This column cannot be edited");
    return std::nullopt;
  }
  const auto& info = t.columns[column];
  const bool empty = text.trimmed().isEmpty();
  Cell c;
  switch(info.storage)
  {
    case Storage::Numeric: {
      if(empty)
      {
        c.floats.clear();
        resizeMissing(c.floats, info.width);
        return c;
      }
      // A whole number, exactly, for a column of them
      const bool integers = info.width == 1
                            && (info.exact >= 0 || info.type == ossia::val_type::INT);
      std::optional<int64_t> whole = integers ? wholeNumber(text) : std::nullopt;
      // Not every int64 is a value of score
      auto n = whole ? std::vector<float>{float(*whole)} : numbersOf(text);
      if(!n || n->size() != info.width)
      {
        error = info.width == 1
                    ? tr("%1 expects a number").arg(QString::fromStdString(info.name))
                    : tr("%1 expects %2 numbers").arg(QString::fromStdString(info.name))
                          .arg(info.width);
        return std::nullopt;
      }
      if(info.exact >= 0 && !whole)
      {
        error = typeError(info);
        return std::nullopt;
      }
      if(whole && info.type == ossia::val_type::INT
         && (*whole > std::numeric_limits<int32_t>::max()
             || *whole < std::numeric_limits<int32_t>::min()))
      {
        error = typeError(info);
        return std::nullopt;
      }
      if(!whole && !keepsType(info, *n))
      {
        error = typeError(info);
        return std::nullopt;
      }
      c.floats = std::move(*n);
      if(whole)
      {
        c.floats[0] = float(*whole);
        c.integers = {*whole};
      }
      return c;
    }
    case Storage::Ragged: {
      if(empty)
        return c;
      auto n = numbersOf(text);
      if(!n)
      {
        error = tr("%1 expects a list of numbers").arg(QString::fromStdString(info.name));
        return std::nullopt;
      }
      c.floats = std::move(*n);
      return c;
    }
    case Storage::Generic:
      if(auto v = State::parseValueText(text))
        c.value = std::move(*v);
      return c;
  }
  return std::nullopt;
}

QString delimitedText(const std::vector<std::vector<QString>>& cells)
{
  bool oneColumn = true;
  qsizetype size = 0;
  for(const auto& row : cells)
  {
    oneColumn = oneColumn && row.size() <= 1;
    for(const auto& c : row)
      size += c.size() + 3;
  }
  QString text;
  text.reserve(size);
  for(const auto& row : cells)
  {
    for(std::size_t i = 0; i < row.size(); i++)
    {
      if(i > 0)
        text += QLatin1Char('\t');
      const QString& c = row[i];
      const bool quote = c.contains(QLatin1Char('\t')) || c.contains(QLatin1Char('\n'))
                         || c.contains(QLatin1Char('\r')) || c.contains(QLatin1Char('"'))
                         || (oneColumn && c.contains(QLatin1Char(',')));
      if(quote)
      {
        text += QLatin1Char('"');
        for(QChar ch : c)
        {
          if(ch == QLatin1Char('"'))
            text += QLatin1Char('"');
          text += ch;
        }
        text += QLatin1Char('"');
      }
      else
        text += c;
    }
    text += QLatin1Char('\n');
  }
  return text;
}

namespace
{
constexpr quint32 cellsMagic = 0x44534331; // DSC1
constexpr quint32 exactMagic = 0x44534531; // DSE1

ossia::value copiedValue(const Table& t, int column, int component, int64_t row)
{
  const auto& info = t.columns[column];
  if(component >= 0 && info.storage == Storage::Numeric)
  {
    const float f = t.numeric(column, row)[component];
    return ossia::safe_isnan(f) ? ossia::value{} : ossia::value{f};
  }
  if(info.storage == Storage::Generic)
    return t.any(column, row);
  return t.value(column, row);
}

//! What a score value read as JSON keeps exactly: no NaN or infinity
bool finiteValue(const ossia::value& v) noexcept
{
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      return ossia::safe_isfinite(*v.target<float>());
    case ossia::val_type::VEC2F:
    case ossia::val_type::VEC3F:
    case ossia::val_type::VEC4F:
    case ossia::val_type::LIST: {
      const auto l = ossia::convert<std::vector<ossia::value>>(v);
      return std::all_of(l.begin(), l.end(), [](const auto& e) { return finiteValue(e); });
    }
    default:
      return true;
  }
}
}

QMimeData* cellsMimeData(
    const Table& t, std::span<const std::pair<int, int>> sources, int64_t firstRow,
    int64_t lastRow)
{
  auto* mime = new QMimeData;
  if(sources.empty() || firstRow < 0 || lastRow < firstRow || lastRow >= t.rows)
    return mime;
  for(const auto& [column, k] : sources)
    if(column < 0 || column >= std::ssize(t.columns))
      return mime;

  const int64_t rows = lastRow - firstRow + 1;
  std::vector<std::vector<QString>> text(rows);
  QByteArray bytes;
  {
    DataStreamReader r{&bytes};
    r.stream().stream << cellsMagic << qint64(rows) << qint32(sources.size());
    for(int64_t i = 0; i < rows; i++)
    {
      text[i].reserve(sources.size());
      for(const auto& [column, k] : sources)
      {
        r.stream() << copiedValue(t, column, k, firstRow + i);
        text[i].push_back(cellEditText(t, column, k, firstRow + i));
      }
    }
    // Then what no value holds: the integers beyond float32 and int32
    r.stream().stream << exactMagic;
    for(int64_t i = 0; i < rows; i++)
      for(const auto& [column, k] : sources)
      {
        const int64_t* e = t.exact(column, firstRow + i);
        r.stream().stream << qint64(e ? *e : missingInteger);
      }
  }
  mime->setData(cellsMimeType(), bytes);
  if(rows == 1 && sources.size() == 1)
  {
    // Also a value for the other editors of score
    const auto v = copiedValue(t, sources[0].first, sources[0].second, firstRow);
    if(v.valid() && finiteValue(v))
      State::setValueMimeData(*mime, v);
  }
  mime->setText(delimitedText(text));
  return mime;
}

std::optional<ClipboardCells> clipboardCells(const QMimeData* mime)
{
  if(!mime)
    return std::nullopt;
  ClipboardCells res;
  if(mime->hasFormat(cellsMimeType()))
  {
    const QByteArray bytes = mime->data(cellsMimeType());
    DataStreamWriter w{bytes};
    auto& s = w.stream().stream;
    quint32 magic{};
    qint64 rows{};
    qint32 columns{};
    s >> magic >> rows >> columns;
    // Each value takes some bytes: a count past them is not of this format
    if(s.status() == QDataStream::Ok && magic == cellsMagic && rows > 0 && columns > 0
       && rows <= bytes.size() && columns <= bytes.size()
       && rows * columns <= bytes.size())
    {
      res.exact = true;
      res.values.resize(rows);
      for(auto& row : res.values)
      {
        row.resize(columns);
        for(auto& v : row)
          w.stream() >> v;
      }
      if(s.status() == QDataStream::Ok)
      {
        quint32 exact{};
        s >> exact;
        if(exact == exactMagic)
        {
          res.integers.assign(rows, std::vector<int64_t>(columns, missingInteger));
          for(auto& row : res.integers)
            for(auto& i : row)
            {
              qint64 v{};
              s >> v;
              i = v;
            }
          if(s.status() != QDataStream::Ok)
            res.integers.clear();
        }
        return res;
      }
    }
    res = {};
  }
  const QString text = mime->text();
  if(text.isEmpty())
    return std::nullopt;
  res.text = parseDelimited(text);
  return res;
}

std::optional<Cell>
cellFromValue(
    const Table& t, int column, const ossia::value& v, QString& error, int64_t integer)
{
  if(column < 0 || column >= std::ssize(t.columns))
  {
    error = tr("This column cannot be edited");
    return std::nullopt;
  }
  const auto& info = t.columns[column];
  if(!v.valid())
  {
    Cell c;
    if(info.storage == Storage::Numeric)
      resizeMissing(c.floats, info.width);
    return c;
  }
  switch(info.storage)
  {
    case Storage::Numeric:
    case Storage::Ragged: {
      // As typed, for a column that keeps it
      if(integer != missingInteger && info.storage == Storage::Numeric && info.width == 1
         && (info.exact >= 0 || info.type == ossia::val_type::INT))
        return parseCell(t, column, QString::number(integer), error);
      // Text copied into a column of numbers: read as typed
      if(v.get_type() == ossia::val_type::STRING)
        return parseCell(t, column, QString::fromStdString(*v.target<std::string>()), error);
      auto n = numbersOfValue(v);
      if(!n || (info.storage == Storage::Numeric && n->size() != info.width))
        return parseCell(t, column, State::valueClipboardText(v), error);
      if(info.storage == Storage::Numeric && !keepsType(info, *n))
      {
        error = typeError(info);
        return std::nullopt;
      }
      // Whole numbers only, there as when typed
      if(info.storage == Storage::Numeric && info.exact >= 0
         && !ossia::safe_isnan((*n)[0]) && std::trunc((*n)[0]) != (*n)[0])
      {
        error = typeError(info);
        return std::nullopt;
      }
      Cell c;
      c.floats = std::move(*n);
      if(info.storage == Storage::Numeric && v.get_type() == ossia::val_type::INT)
        c.integers = {int64_t(*v.target<int>())};
      return c;
    }
    case Storage::Generic: {
      Cell c;
      c.value = v;
      return c;
    }
  }
  return std::nullopt;
}

std::optional<float>
componentFromValue(const Table& t, int column, const ossia::value& v, QString& error)
{
  if(!v.valid())
    return parseComponent(t, column, QString{}, error);
  double d{};
  if(numberOf(v, d) && column >= 0 && column < std::ssize(t.columns)
     && t.columns[column].storage == Storage::Numeric)
    return float(d);
  return parseComponent(t, column, State::valueClipboardText(v), error);
}

std::optional<RowFilter>
parseFilter(const Table& t, const QString& text, QString& error)
{
  // As QRegularExpression read them: "and" in any case, a dot not a
  // newline, white space ASCII only
  const QStringView view{text};
  const std::u16string_view all{view.utf16(), std::size_t(view.size())};
  const auto captured = [](const auto& m) {
    const std::u16string_view v = m.to_view();
    return QStringView{v.data(), qsizetype(v.size())}.toString();
  };

  RowFilter f;
  std::vector<std::u16string_view> parts;
  for(const auto& p : ctre::split<"\\s+[aA][nN][dD]\\s+">(all))
    if(!p.to_view().empty())
      parts.push_back(p.to_view());
  f.clauses.reserve(parts.size());
  for(const auto part : parts)
  {
    const auto m
        = ctre::match<"\\s*([^\\n]+?)\\s*(<=|>=|==|!=|<|>)\\s*(\\S+)\\s*">(part);
    if(!m)
    {
      error = tr("Expected <column> <op> <number>");
      return std::nullopt;
    }

    FilterClause c;
    const QString op = captured(m.get<2>());
    c.op = op == "<"    ? FilterClause::Less
           : op == "<=" ? FilterClause::LessEqual
           : op == ">"  ? FilterClause::Greater
           : op == ">=" ? FilterClause::GreaterEqual
           : op == "==" ? FilterClause::Equal
                        : FilterClause::NotEqual;
    bool ok{};
    {
      bool isInteger{};
      c.integer = captured(m.get<3>()).toLongLong(&isInteger);
      c.whole = isInteger;
    }
    c.value = captured(m.get<3>()).toDouble(&ok);
    if(!ok || !ossia::safe_isfinite(c.value))
    {
      error = tr("\"%1\" is not a number").arg(captured(m.get<3>()));
      return std::nullopt;
    }

    const QString name = captured(m.get<1>());
    const std::string n = name.toStdString();
    int col = -2;
    for(std::size_t i = 0; i < t.columns.size(); i++)
      if(t.columns[i].name == n)
      {
        col = int(i);
        break;
      }
    if(col == -2)
    {
      // name.k: a float of a vector column
      if(const auto dot = n.rfind('.'); dot != std::string::npos)
      {
        bool isIndex{};
        const int k = name.mid(int(dot) + 1).toInt(&isIndex);
        for(std::size_t i = 0; isIndex && i < t.columns.size(); i++)
          if(t.columns[i].name == n.substr(0, dot))
          {
            const auto& info = t.columns[i];
            if(info.storage == Storage::Numeric && k >= 0 && k < int(info.width))
            {
              col = int(i);
              c.component = k;
            }
            break;
          }
      }
    }
    if(col == -2 && name.compare(QStringLiteral("time"), Qt::CaseInsensitive) == 0)
      col = -1;
    if(col == -2)
    {
      error = tr("No column %1").arg(name);
      return std::nullopt;
    }

    if(col >= 0)
    {
      const auto& info = t.columns[col];
      if(info.storage != Storage::Numeric)
      {
        error = tr("%1 does not hold numbers").arg(name);
        return std::nullopt;
      }
      if(info.width > 1 && c.component == 0 && QString::fromStdString(info.name) == name)
      {
        error = tr("Use %1.0 to %1.%2").arg(name).arg(info.width - 1);
        return std::nullopt;
      }
    }
    c.column = col;
    f.clauses.push_back(c);
  }
  if(f.clauses.empty())
  {
    error = tr("Nothing to filter with");
    return std::nullopt;
  }
  return f;
}

namespace
{
template <typename T>
bool compare(FilterClause::Op op, T v, T value) noexcept
{
  switch(op)
  {
    case FilterClause::Less:
      return v < value;
    case FilterClause::LessEqual:
      return v <= value;
    case FilterClause::Greater:
      return v > value;
    case FilterClause::GreaterEqual:
      return v >= value;
    case FilterClause::Equal:
      return v == value;
    case FilterClause::NotEqual:
      return v != value;
  }
  return false;
}
}

std::vector<int64_t>
filterRows(const Table& t, const RowFilter& f, const std::atomic_bool* cancel)
{
  std::vector<int64_t> rows;
  const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;

  const auto holds = [&](const FilterClause& c, int64_t r) noexcept {
    double v{}, value = c.value;
    if(c.column < 0)
    {
      v = t.time.empty() ? double(r) / rate : double(t.time[r]) * 1e-9;
    }
    else
    {
      const auto& info = t.columns[c.column];
      const float x = t.numericBlocks[info.offset][r * info.width + c.component];
      if(!ossia::safe_isfinite(x))
        return false;
      v = x;
      if(const int64_t* e = t.exact(c.column, r); e && *e != missingInteger)
      {
        // Both exact: past 2^53 a double would make them one
        if(c.whole)
          return compare(c.op, *e, c.integer);
        v = double(*e);
      }
      else if(info.type != ossia::val_type::INT && info.type != ossia::val_type::BOOL)
        // The number typed is one shown: "0.1" is the float shown so
        value = double(float(c.value));
    }
    switch(c.op)
    {
      case FilterClause::Less:
        return v < value;
      case FilterClause::LessEqual:
        return v <= value;
      case FilterClause::Greater:
        return v > value;
      case FilterClause::GreaterEqual:
        return v >= value;
      case FilterClause::Equal:
        return v == value;
      case FilterClause::NotEqual:
        return v != value;
    }
    return false;
  };

  for(int64_t r = 0; r < t.rows; r++)
  {
    if(cancel && (r & 0xffff) == 0 && cancel->load(std::memory_order_relaxed))
      break;
    if(std::all_of(f.clauses.begin(), f.clauses.end(), [&](const auto& c) {
         return holds(c, r);
       }))
      rows.push_back(r);
  }
  return rows;
}

QString columnTypeText(const ColumnInfo& c)
{
  switch(c.storage)
  {
    case Storage::Numeric:
      switch(c.type)
      {
        case ossia::val_type::INT:
          return QObject::tr("int");
        case ossia::val_type::BOOL:
          return QObject::tr("bool");
        case ossia::val_type::VEC2F:
          return QObject::tr("vec2");
        case ossia::val_type::VEC3F:
          return QObject::tr("vec3");
        case ossia::val_type::VEC4F:
          return QObject::tr("vec4");
        case ossia::val_type::LIST:
          return QObject::tr("list of %1").arg(c.width);
        default:
          return QObject::tr("float");
      }
    case Storage::Ragged:
      return QObject::tr("lists");
    case Storage::Generic:
      switch(c.type)
      {
        case ossia::val_type::STRING:
          return QObject::tr("string");
        case ossia::val_type::MAP:
          return QObject::tr("maps");
        default:
          return QObject::tr("values");
      }
  }
  return {};
}
}
