#include "TableEdit.hpp"

#include <State/Value.hpp>
#include <State/ValueClipboard.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>

#include <ctre.hpp>

#include <algorithm>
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

//! The numbers of `text`: one, or a list, with or without brackets.
std::optional<std::vector<float>> numbersOf(const QString& text)
{
  const auto parse = [](const QString& s) -> std::optional<std::vector<float>> {
    auto v = State::parseValue(s.toStdString());
    if(!v || !v->valid())
      return std::nullopt;
    std::vector<float> res;
    double d{};
    if(numberOf(*v, d))
    {
      res.push_back(float(d));
      return res;
    }
    switch(v->get_type())
    {
      case ossia::val_type::VEC2F:
      case ossia::val_type::VEC3F:
      case ossia::val_type::VEC4F:
      case ossia::val_type::LIST: {
        const auto l = ossia::convert<std::vector<ossia::value>>(*v);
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
  const auto& info = copy->columns[column];
  switch(info.storage)
  {
    case Storage::Numeric:
      std::memcpy(
          copy->numericBlocks[info.offset].mut().data() + row * info.width,
          c.floats.data(), c.floats.size() * sizeof(float));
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
        c.floats.assign(info.width, std::numeric_limits<float>::quiet_NaN());
        return c;
      }
      auto n = numbersOf(text);
      if(!n || n->size() != info.width)
      {
        error = info.width == 1
                    ? tr("%1 expects a number").arg(QString::fromStdString(info.name))
                    : tr("%1 expects %2 numbers").arg(QString::fromStdString(info.name))
                          .arg(info.width);
        return std::nullopt;
      }
      if(!keepsType(info, *n))
      {
        error = typeError(info);
        return std::nullopt;
      }
      c.floats = std::move(*n);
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

std::vector<int64_t>
filterRows(const Table& t, const RowFilter& f, const std::atomic_bool* cancel)
{
  std::vector<int64_t> rows;
  const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;

  const auto holds = [&](const FilterClause& c, int64_t r) noexcept {
    double v{};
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
    }
    switch(c.op)
    {
      case FilterClause::Less:
        return v < c.value;
      case FilterClause::LessEqual:
        return v <= c.value;
      case FilterClause::Greater:
        return v > c.value;
      case FilterClause::GreaterEqual:
        return v >= c.value;
      case FilterClause::Equal:
        return v == c.value;
      case FilterClause::NotEqual:
        return v != c.value;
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
}
