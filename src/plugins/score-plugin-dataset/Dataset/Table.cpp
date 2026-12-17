#include "Table.hpp"

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace Dataset
{
namespace
{
float nan_f() noexcept
{
  float f;
  ossia::safe_set_nan(f);
  return f;
}

bool all_nan(std::span<const float> v) noexcept
{
  for(float f : v)
    if(!ossia::safe_isnan(f))
      return false;
  return true;
}

//! An int column holds floats: 2147483647 is stored as 2^31, which no int
//! holds. Past the ints, infinities included, the nearest one; converting
//! such a float is undefined.
int saturatingInt(float f) noexcept
{
  if(!(f < 2147483648.f))
    return std::numeric_limits<int32_t>::max();
  if(f < -2147483648.f)
    return std::numeric_limits<int32_t>::min();
  return int(f);
}

//! The types a numeric cell of @p width floats is emitted as.
bool numericType(ossia::val_type t, uint32_t width) noexcept
{
  switch(t)
  {
    case ossia::val_type::FLOAT:
    case ossia::val_type::INT:
    case ossia::val_type::BOOL:
      return width == 1;
    case ossia::val_type::VEC2F:
      return width == 2;
    case ossia::val_type::VEC3F:
      return width == 3;
    case ossia::val_type::VEC4F:
      return width == 4;
    case ossia::val_type::LIST:
      return true;
    default:
      return false;
  }
}

bool same_bits(std::span<const float> a, std::span<const float> b) noexcept
{
  return a.size() == b.size()
         && (a.empty() || std::memcmp(a.data(), b.data(), a.size_bytes()) == 0);
}
}

ossia::value numericValue(std::span<const float> v, ossia::val_type type)
{
  if(v.empty() || all_nan(v))
    return {};
  switch(type)
  {
    case ossia::val_type::INT:
      return saturatingInt(v[0]);
    case ossia::val_type::BOOL:
      return v[0] != 0.f;
    case ossia::val_type::VEC2F:
      if(v.size() == 2)
        return ossia::vec2f{v[0], v[1]};
      break;
    case ossia::val_type::VEC3F:
      if(v.size() == 3)
        return ossia::vec3f{v[0], v[1], v[2]};
      break;
    case ossia::val_type::VEC4F:
      if(v.size() == 4)
        return ossia::vec4f{v[0], v[1], v[2], v[3]};
      break;
    case ossia::val_type::LIST: {
      std::vector<ossia::value> l;
      l.reserve(v.size());
      for(float f : v)
        l.emplace_back(f);
      return l;
    }
    default:
      break;
  }
  return v[0];
}

ossia::value Table::value(std::size_t col, int64_t row) const
{
  if(col >= columns.size() || row < 0 || row >= rows)
    return {};
  const auto& c = columns[col];
  switch(c.storage)
  {
    case Storage::Numeric:
      return numericValue(numeric(col, row), c.type);
    case Storage::Ragged: {
      auto l = list(col, row);
      std::vector<ossia::value> v;
      v.reserve(l.size());
      for(float f : l)
        v.emplace_back(f);
      return v;
    }
    case Storage::Generic:
      return any(col, row);
  }
  return {};
}

bool Table::valid() const noexcept
{
  // Sizes are compared by division, never multiplied: a document chooses
  // rows and widths, and their product can wrap to the size of a block.
  if(rows < 0)
    return false;
  if(!time.empty() && std::ssize(time) != rows)
    return false;
  if(!std::is_sorted(time.begin(), time.end()))
    return false;
  for(const auto& r : ragged)
  {
    if(r.offsets.empty() || std::ssize(r.offsets) - 1 != rows || r.offsets.front() != 0
       || r.offsets.back() != r.values.size()
       || !std::is_sorted(r.offsets.begin(), r.offsets.end()))
      return false;
  }
  for(const auto& g : generic)
    if(std::ssize(g) != rows)
      return false;

  // Each block belongs to exactly one column of its kind
  std::vector<uint8_t> used_numeric(numericBlocks.size());
  std::vector<uint8_t> used_ragged(ragged.size()), used_generic(generic.size());
  for(const auto& c : columns)
  {
    switch(c.storage)
    {
      case Storage::Numeric:
      {
        if(c.width == 0 || c.width > (1u << 24) || !numericType(c.type, c.width)
           || c.offset >= numericBlocks.size() || used_numeric[c.offset]++)
          return false;
        const auto size = numericBlocks[c.offset].size();
        if(size % c.width != 0 || int64_t(size / c.width) != rows)
          return false;
        break;
      }
      case Storage::Ragged:
        if(c.offset >= ragged.size() || used_ragged[c.offset]++)
          return false;
        break;
      case Storage::Generic:
        if(c.offset >= generic.size() || used_generic[c.offset]++)
          return false;
        break;
      default:
        return false;
    }
  }
  return std::ranges::all_of(used_numeric, [](uint8_t u) { return u == 1; })
         && std::ranges::all_of(used_ragged, [](uint8_t u) { return u == 1; })
         && std::ranges::all_of(used_generic, [](uint8_t u) { return u == 1; });
}

bool sameContents(const Table& lhs, const Table& rhs) noexcept
{
  if(lhs.rows != rhs.rows || lhs.time != rhs.time
     || lhs.columns.size() != rhs.columns.size()
     || lhs.numericBlocks.size() != rhs.numericBlocks.size()
     || lhs.ragged.size() != rhs.ragged.size() || lhs.generic != rhs.generic)
    return false;
  if(std::memcmp(&lhs.rate, &rhs.rate, sizeof(double)) != 0)
    return false;
  for(std::size_t i = 0; i < lhs.columns.size(); i++)
  {
    const auto& a = lhs.columns[i];
    const auto& b = rhs.columns[i];
    if(a.name != b.name || a.unit != b.unit || a.storage != b.storage
       || a.type != b.type || a.width != b.width || a.offset != b.offset
       || a.nonFinite != b.nonFinite
       || std::memcmp(&a.min, &b.min, sizeof(float)) != 0
       || std::memcmp(&a.max, &b.max, sizeof(float)) != 0
       || std::memcmp(&a.mean, &b.mean, sizeof(double)) != 0)
      return false;
  }
  for(std::size_t i = 0; i < lhs.numericBlocks.size(); i++)
    if(!same_bits(lhs.numericBlocks[i], rhs.numericBlocks[i]))
      return false;
  for(std::size_t i = 0; i < lhs.ragged.size(); i++)
  {
    if(lhs.ragged[i].offsets != rhs.ragged[i].offsets
       || !same_bits(lhs.ragged[i].values, rhs.ragged[i].values))
      return false;
  }
  return true;
}

void computeStatistics(Table& t, std::size_t column) noexcept
{
  struct acc
  {
    float min = std::numeric_limits<float>::max();
    float max = std::numeric_limits<float>::lowest();
    double sum{};
    int64_t count{};
    int64_t nonFinite{};
    void operator()(float f) noexcept
    {
      if(!ossia::safe_isfinite(f))
      {
        nonFinite++;
        return;
      }
      min = std::min(min, f);
      max = std::max(max, f);
      sum += f;
      count++;
    }
    void store(ColumnInfo& c) const noexcept
    {
      c.nonFinite = nonFinite;
      if(count > 0)
      {
        c.min = min;
        c.max = max;
        c.mean = sum / double(count);
      }
      else
      {
        c.min = c.max = 0.f;
        c.mean = 0.;
      }
    }
  };

  if(column >= t.columns.size())
    return;
  auto& c = t.columns[column];
  acc a;
  switch(c.storage)
  {
    case Storage::Numeric:
      for(float f : t.numericBlocks[c.offset])
        a(f);
      a.store(c);
      break;
    case Storage::Ragged:
      for(float f : t.ragged[c.offset].values)
        a(f);
      a.store(c);
      break;
    case Storage::Generic: {
      int64_t empty = 0;
      for(const auto& v : t.generic[c.offset])
      {
        switch(v.get_type())
        {
          case ossia::val_type::NONE:
            empty++;
            break;
          case ossia::val_type::FLOAT:
          case ossia::val_type::INT:
          case ossia::val_type::BOOL:
            a(ossia::convert<float>(v));
            break;
          default:
            break;
        }
      }
      a.store(c);
      c.nonFinite = empty;
      break;
    }
  }
}

void computeStatistics(Table& t) noexcept
{
  for(std::size_t c = 0; c < t.columns.size(); c++)
    computeStatistics(t, c);
}

/// Builder ///
struct TableBuilder::Column
{
  enum Kind : uint8_t
  {
    Empty,
    Numeric,
    Ragged,
    Generic
  } kind{Empty};

  std::string name;
  std::string unit;

  //! Rows that have a cell, missing ones included.
  int64_t filled{};
  //! Set by the current row.
  bool set{};

  uint32_t width{};
  std::vector<float> flat;

  std::vector<float> values;
  std::vector<uint64_t> offsets;

  std::vector<ossia::value> gen;

  // What the numbers seen so far were.
  bool integral{true};
  bool boolean{true};
  bool any_number{};
  double max_abs{};
  int64_t reserved{};
};

TableBuilder::TableBuilder(std::size_t columns)
    : m_cols(columns)
{
}

TableBuilder::~TableBuilder() = default;

std::size_t TableBuilder::columnCount() const noexcept
{
  return m_cols.size();
}

void TableBuilder::setName(std::size_t col, std::string name)
{
  if(col < m_cols.size())
    m_cols[col].name = std::move(name);
}

void TableBuilder::setUnit(std::size_t col, std::string unit)
{
  if(col < m_cols.size())
    m_cols[col].unit = std::move(unit);
}

void TableBuilder::reserve(int64_t rows)
{
  if(rows <= 0)
    return;
  m_time.reserve(rows);
  for(auto& c : m_cols)
    c.reserved = rows;
}

void TableBuilder::fill(Column& c)
{
  // Cells of the rows before this column had a kind are missing
  switch(c.kind)
  {
    case Column::Numeric:
      c.flat.reserve(std::max(c.reserved, c.filled + 1) * c.width);
      c.flat.resize(c.filled * c.width, nan_f());
      break;
    case Column::Ragged:
      c.offsets.reserve(std::max(c.reserved, c.filled + 1) + 1);
      c.offsets.assign(c.filled + 1, 0);
      break;
    case Column::Generic:
      c.gen.reserve(std::max(c.reserved, c.filled + 1));
      c.gen.resize(c.filled);
      break;
    default:
      break;
  }
}

void TableBuilder::toRagged(Column& c)
{
  if(c.kind == Column::Empty)
  {
    c.kind = Column::Ragged;
    fill(c);
    return;
  }
  if(c.kind != Column::Numeric)
    return;

  c.values.clear();
  c.values.reserve(c.flat.size());
  c.offsets.clear();
  c.offsets.reserve(std::max(c.reserved, c.filled + 1) + 1);
  c.offsets.push_back(0);
  for(int64_t r = 0; r < c.filled; r++)
  {
    std::span<const float> row{c.flat.data() + r * c.width, c.width};
    if(!all_nan(row))
      c.values.insert(c.values.end(), row.begin(), row.end());
    c.offsets.push_back(c.values.size());
  }
  c.flat = {};
  c.kind = Column::Ragged;
}

void TableBuilder::toGeneric(Column& c)
{
  switch(c.kind)
  {
    case Column::Empty:
      c.kind = Column::Generic;
      fill(c);
      return;
    case Column::Numeric: {
      ossia::val_type t = ossia::val_type::FLOAT;
      if(c.width == 1)
        t = (c.any_number && c.boolean)  ? ossia::val_type::BOOL
            : c.any_number && c.integral ? ossia::val_type::INT
                                         : ossia::val_type::FLOAT;
      else if(c.width == 2)
        t = ossia::val_type::VEC2F;
      else if(c.width == 3)
        t = ossia::val_type::VEC3F;
      else if(c.width == 4)
        t = ossia::val_type::VEC4F;
      else
        t = ossia::val_type::LIST;
      c.gen.clear();
      c.gen.reserve(std::max(c.reserved, c.filled + 1));
      for(int64_t r = 0; r < c.filled; r++)
        c.gen.push_back(
            numericValue({c.flat.data() + r * c.width, c.width}, t));
      c.flat = {};
      break;
    }
    case Column::Ragged: {
      c.gen.clear();
      c.gen.reserve(std::max(c.reserved, c.filled + 1));
      for(int64_t r = 0; r < c.filled; r++)
      {
        const auto b = c.offsets[r], e = c.offsets[r + 1];
        if(b == e)
        {
          c.gen.emplace_back();
          continue;
        }
        std::vector<ossia::value> l;
        l.reserve(e - b);
        for(auto i = b; i < e; i++)
          l.emplace_back(c.values[i]);
        c.gen.emplace_back(std::move(l));
      }
      c.values = {};
      c.offsets = {};
      break;
    }
    default:
      return;
  }
  c.kind = Column::Generic;
}

void TableBuilder::number(std::size_t col, double v, bool integral)
{
  if(col >= m_cols.size() || m_cols[col].set)
    return;
  auto& c = m_cols[col];
  c.set = true;
  const float f = float(v);
  if(ossia::safe_isfinite(v))
  {
    c.any_number = true;
    c.integral = c.integral && integral;
    c.boolean = false;
    c.max_abs = std::max(c.max_abs, std::abs(v));
  }
  else if(!ossia::safe_isnan(v))
  {
    // No int or bool holds an infinity
    c.integral = false;
    c.boolean = false;
  }

  if(c.kind == Column::Empty)
  {
    c.kind = Column::Numeric;
    c.width = 1;
    fill(c);
  }
  else if(c.kind == Column::Numeric && c.width != 1)
  {
    toRagged(c);
  }

  switch(c.kind)
  {
    case Column::Numeric:
      c.flat.push_back(f);
      break;
    case Column::Ragged:
      c.values.push_back(f);
      c.offsets.push_back(c.values.size());
      break;
    case Column::Generic:
      if(integral && std::abs(v) <= double(std::numeric_limits<int32_t>::max()))
        c.gen.emplace_back(int32_t(v));
      else
        c.gen.emplace_back(f);
      break;
    default:
      break;
  }
}

void TableBuilder::boolean(std::size_t col, bool v)
{
  if(col >= m_cols.size() || m_cols[col].set)
    return;
  auto& c = m_cols[col];
  if(c.kind == Column::Generic)
  {
    c.set = true;
    c.gen.emplace_back(v);
    return;
  }
  // number() clears c.boolean: a column of only booleans stays BOOL
  const bool only_booleans = c.boolean;
  number(col, v ? 1. : 0., true);
  c.boolean = only_booleans;
}

void TableBuilder::list(std::size_t col, std::span<const float> v)
{
  if(col >= m_cols.size() || m_cols[col].set)
    return;
  auto& c = m_cols[col];
  c.set = true;
  if(!v.empty())
  {
    // Lists are floats, those of one number too
    c.integral = false;
    c.boolean = false;
  }
  for(float f : v)
    if(ossia::safe_isfinite(f))
      c.any_number = true;

  if(c.kind == Column::Empty)
  {
    if(v.empty())
    {
      toRagged(c);
    }
    else
    {
      c.kind = Column::Numeric;
      c.width = v.size();
      fill(c);
    }
  }
  else if(c.kind == Column::Numeric && c.width != v.size())
  {
    toRagged(c);
  }

  switch(c.kind)
  {
    case Column::Numeric:
      c.flat.insert(c.flat.end(), v.begin(), v.end());
      break;
    case Column::Ragged:
      c.values.insert(c.values.end(), v.begin(), v.end());
      c.offsets.push_back(c.values.size());
      break;
    case Column::Generic: {
      std::vector<ossia::value> l;
      l.reserve(v.size());
      for(float f : v)
        l.emplace_back(f);
      c.gen.emplace_back(std::move(l));
      break;
    }
    default:
      break;
  }
}

void TableBuilder::text(std::size_t col, std::string_view v)
{
  value(col, std::string(v));
}

void TableBuilder::value(std::size_t col, ossia::value v)
{
  if(col >= m_cols.size() || m_cols[col].set)
    return;
  auto& c = m_cols[col];
  if(!v.valid())
  {
    missing(col);
    return;
  }
  c.set = true;
  toGeneric(c);
  c.gen.push_back(std::move(v));
}

void TableBuilder::missing(std::size_t col)
{
  if(col >= m_cols.size() || m_cols[col].set)
    return;
  auto& c = m_cols[col];
  c.set = true;
  switch(c.kind)
  {
    case Column::Numeric:
      c.flat.resize(c.flat.size() + c.width, nan_f());
      break;
    case Column::Ragged:
      c.offsets.push_back(c.values.size());
      break;
    case Column::Generic:
      c.gen.emplace_back();
      break;
    default:
      break;
  }
}

void TableBuilder::time(int64_t ns)
{
  if(std::ssize(m_time) > m_rows)
    return;
  if(!m_hasTime)
  {
    if(m_rows > 0)
      return;
    m_hasTime = true;
  }
  m_time.push_back(ns);
}

void TableBuilder::endRow()
{
  if(m_hasTime && std::ssize(m_time) == m_rows)
    m_time.push_back(m_time.empty() ? 0 : m_time.back());

  for(std::size_t i = 0; i < m_cols.size(); i++)
  {
    auto& c = m_cols[i];
    if(!c.set)
      missing(i);
    c.set = false;
    c.filled++;
  }
  m_rows++;
}

std::shared_ptr<Table> TableBuilder::finalize()
{
  auto t = std::make_shared<Table>();
  t->rows = m_rows;
  t->rate = m_rate;
  t->columns.resize(m_cols.size());

  for(std::size_t i = 0; i < m_cols.size(); i++)
  {
    auto& c = m_cols[i];
    auto& info = t->columns[i];
    info.name = std::move(c.name);
    info.unit = std::move(c.unit);

    if(c.kind == Column::Empty)
    {
      c.kind = Column::Numeric;
      c.width = 1;
      fill(c);
    }

    switch(c.kind)
    {
      case Column::Numeric:
        info.storage = Storage::Numeric;
        info.width = c.width;
        info.offset = t->numericBlocks.size();
        // Missing cells at the end of a column that was given none
        c.flat.resize(std::size_t(m_rows) * c.width, nan_f());
        t->numericBlocks.push_back(std::move(c.flat));
        if(c.width == 1)
        {
          constexpr double int_max = std::numeric_limits<int32_t>::max();
          info.type = (c.any_number && c.boolean) ? ossia::val_type::BOOL
                      : (c.any_number && c.integral && c.max_abs <= int_max)
                          ? ossia::val_type::INT
                          : ossia::val_type::FLOAT;
        }
        else if(c.width == 2)
          info.type = ossia::val_type::VEC2F;
        else if(c.width == 3)
          info.type = ossia::val_type::VEC3F;
        else if(c.width == 4)
          info.type = ossia::val_type::VEC4F;
        else
          info.type = ossia::val_type::LIST;
        break;
      case Column::Ragged:
        info.storage = Storage::Ragged;
        info.type = ossia::val_type::LIST;
        info.width = 0;
        info.offset = t->ragged.size();
        t->ragged.push_back({std::move(c.values), std::move(c.offsets)});
        break;
      case Column::Generic: {
        info.storage = Storage::Generic;
        info.width = 0;
        info.offset = t->generic.size();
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
        t->generic.push_back(std::move(c.gen));
        break;
      }
      default:
        break;
    }
  }

  if(m_hasTime)
  {
    t->time = std::move(m_time);
    if(!std::is_sorted(t->time.begin(), t->time.end()))
    {
      // Rows in time order; rows at the same time keep their file order
      std::vector<int64_t> perm(m_rows);
      std::iota(perm.begin(), perm.end(), 0);
      std::stable_sort(perm.begin(), perm.end(), [&](int64_t a, int64_t b) {
        return t->time[a] < t->time[b];
      });

      std::vector<int64_t> time(m_rows);
      for(int64_t r = 0; r < m_rows; r++)
        time[r] = t->time[perm[r]];
      t->time = std::move(time);

      for(std::size_t i = 0; i < t->columns.size(); i++)
      {
        const auto& info = t->columns[i];
        if(info.storage != Storage::Numeric)
          continue;
        const std::vector<float>& src = t->numericBlocks[info.offset];
        std::vector<float> sorted(src.size());
        for(int64_t r = 0; r < m_rows; r++)
          std::copy_n(
              src.data() + perm[r] * info.width, info.width,
              sorted.data() + r * info.width);
        t->numericBlocks[info.offset] = std::move(sorted);
      }

      for(auto& rc : t->ragged)
      {
        std::vector<float> values;
        std::vector<uint64_t> offsets;
        values.reserve(rc.values.size());
        offsets.reserve(rc.offsets.size());
        offsets.push_back(0);
        for(int64_t r = 0; r < m_rows; r++)
        {
          auto b = rc.values.begin() + rc.offsets[perm[r]];
          auto e = rc.values.begin() + rc.offsets[perm[r] + 1];
          values.insert(values.end(), b, e);
          offsets.push_back(values.size());
        }
        rc.values = std::move(values);
        rc.offsets = std::move(offsets);
      }

      for(auto& g : t->generic)
      {
        auto& src = g.mut();
        std::vector<ossia::value> sorted;
        sorted.reserve(src.size());
        for(int64_t r = 0; r < m_rows; r++)
          sorted.push_back(std::move(src[perm[r]]));
        g = std::move(sorted);
      }
    }
  }

  computeStatistics(*t);
  m_cols.clear();
  m_rows = 0;
  m_time.clear();
  m_hasTime = false;
  return t;
}
}
