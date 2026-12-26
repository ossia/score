#include "ArrowReader.hpp"

#include <Dataset/Readers/ArrowIpc.hpp>
#include <Dataset/Readers/Columnar.hpp>
#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/math/safe_math.hpp>

#include <nanoarrow/nanoarrow.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>

namespace Dataset
{
namespace
{
using detail::ColumnarTable;
using detail::ColumnPlan;
using detail::NativeTime;

constexpr int maxArrowDepth = 16;


bool isNumberStorage(ArrowType t) noexcept
{
  switch(t)
  {
    case NANOARROW_TYPE_BOOL:
    case NANOARROW_TYPE_UINT8:
    case NANOARROW_TYPE_INT8:
    case NANOARROW_TYPE_UINT16:
    case NANOARROW_TYPE_INT16:
    case NANOARROW_TYPE_UINT32:
    case NANOARROW_TYPE_INT32:
    case NANOARROW_TYPE_UINT64:
    case NANOARROW_TYPE_INT64:
    case NANOARROW_TYPE_HALF_FLOAT:
    case NANOARROW_TYPE_FLOAT:
    case NANOARROW_TYPE_DOUBLE:
      return true;
    default:
      return false;
  }
}

int64_t nsPerUnit(ArrowTimeUnit u) noexcept
{
  switch(u)
  {
    case NANOARROW_TIME_UNIT_SECOND:
      return 1'000'000'000;
    case NANOARROW_TIME_UNIT_MILLI:
      return 1'000'000;
    case NANOARROW_TIME_UNIT_MICRO:
      return 1'000;
    default:
      return 1;
  }
}

std::string metadataValue(const char* metadata, const char* key)
{
  if(!metadata)
    return {};
  ArrowStringView v{};
  if(ArrowMetadataGetValue(metadata, ArrowCharView(key), &v) != NANOARROW_OK || !v.data)
    return {};
  return std::string(v.data, std::size_t(v.size_bytes));
}

ColumnPlan planFor(const ArrowSchema* s, int index)
{
  ColumnPlan p;
  std::string name, unit;
  splitNameAndUnit(s->name ? s->name : "", name, unit);
  if(auto u = metadataValue(s->metadata, "unit"); !u.empty())
    unit = std::move(u);
  else if(auto us = metadataValue(s->metadata, "units"); !us.empty())
    unit = std::move(us);
  p.name = name.empty() ? "col" + std::to_string(index) : std::move(name);
  p.unit = std::move(unit);

  ArrowSchemaView sv{};
  ArrowError e{};
  if(ArrowSchemaViewInit(&sv, s, &e) != NANOARROW_OK)
  {
    p.kind = ColumnPlan::Other;
    return p;
  }

  switch(sv.type)
  {
    case NANOARROW_TYPE_BOOL:
      p.kind = ColumnPlan::Boolean;
      break;
    case NANOARROW_TYPE_UINT8:
    case NANOARROW_TYPE_INT8:
    case NANOARROW_TYPE_UINT16:
    case NANOARROW_TYPE_INT16:
    case NANOARROW_TYPE_UINT32:
    case NANOARROW_TYPE_INT32:
    case NANOARROW_TYPE_UINT64:
    case NANOARROW_TYPE_INT64:
      p.kind = ColumnPlan::Number;
      p.integral = true;
      break;
    case NANOARROW_TYPE_HALF_FLOAT:
    case NANOARROW_TYPE_FLOAT:
    case NANOARROW_TYPE_DOUBLE:
      p.kind = ColumnPlan::Number;
      break;
    case NANOARROW_TYPE_TIMESTAMP:
      p.kind = ColumnPlan::Time;
      p.time = NativeTime::Date;
      p.nsPerUnit = nsPerUnit(sv.time_unit);
      break;
    case NANOARROW_TYPE_DATE32:
      p.kind = ColumnPlan::Time;
      p.time = NativeTime::Date;
      p.nsPerUnit = 86'400'000'000'000;
      break;
    case NANOARROW_TYPE_DATE64:
      p.kind = ColumnPlan::Time;
      p.time = NativeTime::Date;
      p.nsPerUnit = 1'000'000;
      break;
    case NANOARROW_TYPE_DURATION:
    case NANOARROW_TYPE_TIME32:
    case NANOARROW_TYPE_TIME64:
      p.kind = ColumnPlan::Time;
      p.time = NativeTime::Duration;
      p.nsPerUnit = nsPerUnit(sv.time_unit);
      break;
    case NANOARROW_TYPE_STRING:
    case NANOARROW_TYPE_LARGE_STRING:
    case NANOARROW_TYPE_STRING_VIEW:
      p.kind = ColumnPlan::Text;
      break;
    case NANOARROW_TYPE_DICTIONARY: {
      ArrowSchemaView dv{};
      p.kind = ColumnPlan::Other;
      if(s->dictionary && ArrowSchemaViewInit(&dv, s->dictionary, &e) == NANOARROW_OK
         && (dv.type == NANOARROW_TYPE_STRING || dv.type == NANOARROW_TYPE_LARGE_STRING
             || dv.type == NANOARROW_TYPE_STRING_VIEW))
        p.kind = ColumnPlan::Text;
      break;
    }
    case NANOARROW_TYPE_FIXED_SIZE_LIST:
    case NANOARROW_TYPE_LIST:
    case NANOARROW_TYPE_LARGE_LIST: {
      ArrowSchemaView cv{};
      p.kind = ColumnPlan::Other;
      if(s->n_children == 1 && ArrowSchemaViewInit(&cv, s->children[0], &e) == NANOARROW_OK
         && !s->children[0]->dictionary && isNumberStorage(cv.type))
      {
        if(sv.type != NANOARROW_TYPE_FIXED_SIZE_LIST)
          p.kind = ColumnPlan::List;
        else if(sv.fixed_size > 0 && sv.fixed_size <= 65536)
        {
          p.kind = ColumnPlan::Fixed;
          p.width = uint32_t(sv.fixed_size);
        }
      }
      break;
    }
    default:
      p.kind = ColumnPlan::Other;
      break;
  }
  return p;
}

/// Values ///
int64_t dictionaryIndex(const ArrowArrayView* v, int64_t i) noexcept
{
  const int64_t idx = ArrowArrayViewGetIntUnsafe(v, i);
  return (v->dictionary && idx >= 0 && idx < v->dictionary->length) ? idx : -1;
}

//! @p b: what the values hold, charged before they are made; none past it
ossia::value anyValue(
    const ArrowArrayView* v, const ArrowSchema* s, int64_t i, int depth,
    detail::DecodeBudget& b)
{
  if(depth > maxArrowDepth || b.exceeded() || ArrowArrayViewIsNull(v, i))
    return {};
  if(v->dictionary)
  {
    const int64_t idx = dictionaryIndex(v, i);
    return idx >= 0 && s->dictionary ? anyValue(v->dictionary, s->dictionary, idx, depth + 1, b)
                                     : ossia::value{};
  }
  switch(v->storage_type)
  {
    case NANOARROW_TYPE_BOOL:
      return ArrowArrayViewGetIntUnsafe(v, i) != 0;
    case NANOARROW_TYPE_UINT8:
    case NANOARROW_TYPE_INT8:
    case NANOARROW_TYPE_UINT16:
    case NANOARROW_TYPE_INT16:
    case NANOARROW_TYPE_INT32:
      return int(ArrowArrayViewGetIntUnsafe(v, i));
    case NANOARROW_TYPE_UINT32:
    case NANOARROW_TYPE_INT64: {
      const int64_t x = ArrowArrayViewGetIntUnsafe(v, i);
      if(x >= std::numeric_limits<int32_t>::min() && x <= std::numeric_limits<int32_t>::max())
        return int(x);
      return float(x);
    }
    case NANOARROW_TYPE_UINT64: {
      const uint64_t x = ArrowArrayViewGetUIntUnsafe(v, i);
      if(x <= uint64_t(std::numeric_limits<int32_t>::max()))
        return int(x);
      return float(x);
    }
    case NANOARROW_TYPE_HALF_FLOAT:
    case NANOARROW_TYPE_FLOAT:
    case NANOARROW_TYPE_DOUBLE:
      return float(ArrowArrayViewGetDoubleUnsafe(v, i));
    case NANOARROW_TYPE_STRING:
    case NANOARROW_TYPE_LARGE_STRING:
    case NANOARROW_TYPE_STRING_VIEW: {
      const auto sv = ArrowArrayViewGetStringUnsafe(v, i);
      // A dictionary's text is made again in each row that has it
      if(!b.charge(sv.size_bytes))
        return {};
      return std::string(sv.data ? sv.data : "", std::size_t(sv.size_bytes));
    }
    case NANOARROW_TYPE_LIST:
    case NANOARROW_TYPE_LARGE_LIST:
    case NANOARROW_TYPE_FIXED_SIZE_LIST: {
      if(v->n_children != 1 || s->n_children != 1)
        return {};
      int64_t first{}, e{};
      if(v->storage_type == NANOARROW_TYPE_FIXED_SIZE_LIST)
      {
        const int64_t w = v->layout.child_size_elements;
        first = (v->offset + i) * w;
        e = first + w;
      }
      else
      {
        first = ArrowArrayViewListChildOffset(v, v->offset + i);
        e = ArrowArrayViewListChildOffset(v, v->offset + i + 1);
      }
      if(!b.charge(std::max<int64_t>(e - first, 0) * int64_t(sizeof(ossia::value))))
        return {};
      std::vector<ossia::value> l;
      l.reserve(std::size_t(std::max<int64_t>(e - first, 0)));
      for(int64_t k = first; k < e; k++)
        l.push_back(anyValue(v->children[0], s->children[0], k, depth + 1, b));
      return l;
    }
    case NANOARROW_TYPE_STRUCT: {
      if(!b.charge(v->n_children * int64_t(sizeof(std::string) + sizeof(ossia::value))))
        return {};
      ossia::value_map_type m;
      m.reserve(std::size_t(v->n_children));
      for(int64_t c = 0; c < v->n_children && c < s->n_children; c++)
        m.emplace_back(
            s->children[c]->name ? s->children[c]->name : "",
            anyValue(v->children[c], s->children[c], v->offset + i, depth + 1, b));
      return m;
    }
    case NANOARROW_TYPE_MAP: {
      // A list of {key, value} structs: text keys make a map
      if(v->n_children != 1 || s->n_children != 1 || v->children[0]->n_children != 2)
        return {};
      const auto* kv = v->children[0];
      const auto* kvs = s->children[0];
      if(kvs->n_children != 2)
        return {};
      const int64_t first = ArrowArrayViewListChildOffset(v, v->offset + i);
      const int64_t e = ArrowArrayViewListChildOffset(v, v->offset + i + 1);
      if(!b.charge(
             std::max<int64_t>(e - first, 0) * int64_t(sizeof(std::string) + sizeof(ossia::value))))
        return {};
      ossia::value_map_type m;
      for(int64_t k = first; k < e; k++)
      {
        auto key = anyValue(kv->children[0], kvs->children[0], kv->offset + k, depth + 1, b);
        auto* ks = key.target<std::string>();
        if(!ks)
          return {};
        m.emplace_back(
            std::move(*ks),
            anyValue(kv->children[1], kvs->children[1], kv->offset + k, depth + 1, b));
      }
      return m;
    }
    default:
      return {};
  }
}

/// Columns ///
template <typename T>
void appendTyped(const ArrowArrayView* v, int64_t n, float* dst, bool& wide) noexcept
{
  const T* src = reinterpret_cast<const T*>(v->buffer_views[1].data.data) + v->offset;
  for(int64_t i = 0; i < n; i++)
  {
    if constexpr(std::is_integral_v<T> && sizeof(T) >= 4)
    {
      if constexpr(std::is_signed_v<T>)
      {
        if(src[i] > std::numeric_limits<int32_t>::max()
           || src[i] < std::numeric_limits<int32_t>::min())
          wide = true;
      }
      else if(src[i] > uint64_t(std::numeric_limits<int32_t>::max()))
        wide = true;
    }
    dst[i] = static_cast<float>(src[i]);
  }
}

void applyValidity(const ArrowArrayView* v, int64_t n, float* dst, uint32_t width) noexcept
{
  const uint8_t* valid = v->buffer_views[0].data.as_uint8;
  if(!valid || v->null_count == 0)
    return;
  for(int64_t i = 0; i < n; i++)
    if(!ArrowBitGet(valid, v->offset + i))
      for(uint32_t k = 0; k < width; k++)
        detail::setMissing(dst[i * width + k]);
}

//! Appends one float per row of a column of numbers or booleans.
void appendNumbers(const ArrowArrayView* v, int64_t n, float* dst, bool& wide) noexcept
{
  if(n == 0)
    return;
  switch(v->storage_type)
  {
    case NANOARROW_TYPE_BOOL: {
      const uint8_t* bits = v->buffer_views[1].data.as_uint8;
      for(int64_t i = 0; i < n; i++)
        dst[i] = ArrowBitGet(bits, v->offset + i) ? 1.f : 0.f;
      break;
    }
    case NANOARROW_TYPE_UINT8: appendTyped<uint8_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_INT8: appendTyped<int8_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_UINT16: appendTyped<uint16_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_INT16: appendTyped<int16_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_UINT32: appendTyped<uint32_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_INT32: appendTyped<int32_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_UINT64: appendTyped<uint64_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_INT64: appendTyped<int64_t>(v, n, dst, wide); break;
    case NANOARROW_TYPE_FLOAT: appendTyped<float>(v, n, dst, wide); break;
    case NANOARROW_TYPE_DOUBLE: appendTyped<double>(v, n, dst, wide); break;
    case NANOARROW_TYPE_HALF_FLOAT: {
      const auto* src
          = reinterpret_cast<const uint16_t*>(v->buffer_views[1].data.data) + v->offset;
      for(int64_t i = 0; i < n; i++)
        dst[i] = detail::halfToFloat(src[i]);
      break;
    }
    default:
      for(int64_t i = 0; i < n; i++)
        detail::setMissing(dst[i]);
      return;
  }
  applyValidity(v, n, dst, 1);
}

void elementAt(const ArrowArrayView* child, int64_t k, float& out) noexcept
{
  if(ArrowArrayViewIsNull(child, k))
    detail::setMissing(out);
  else
    out = float(ArrowArrayViewGetDoubleUnsafe(child, k));
}

bool appendColumn(
    const ArrowArrayView* v, const ArrowSchema* s, int64_t n, ColumnarTable::Column& c,
    QString& error)
{
  switch(c.plan.kind)
  {
    case ColumnPlan::Number:
    case ColumnPlan::Boolean: {
      if(v->dictionary || !isNumberStorage(v->storage_type))
        break;
      const auto base = c.flat.size();
      c.flat.resize(base + std::size_t(n));
      appendNumbers(v, n, c.flat.data() + base, c.wide);
      // Integers float32 does not hold: exactly too
      switch(v->storage_type)
      {
        case NANOARROW_TYPE_INT32:
        case NANOARROW_TYPE_UINT32:
        case NANOARROW_TYPE_INT64:
          ColumnarTable::keepExact(c, base, n, [v](int64_t i) {
            return ArrowArrayViewGetIntUnsafe(v, i);
          });
          break;
        case NANOARROW_TYPE_UINT64:
          // Past int64: none kept
          ColumnarTable::keepExact(c, base, n, [v](int64_t i) -> int64_t {
            const uint64_t u = ArrowArrayViewGetUIntUnsafe(v, i);
            return u > uint64_t(std::numeric_limits<int64_t>::max()) ? missingInteger
                                                                     : int64_t(u);
          });
          break;
        default:
          break;
      }
      return true;
    }
    case ColumnPlan::Fixed: {
      if(v->n_children != 1 || v->storage_type != NANOARROW_TYPE_FIXED_SIZE_LIST)
        break;
      const auto* child = v->children[0];
      const int64_t w = c.info.width;
      const auto base = c.flat.size();
      c.flat.resize(base + std::size_t(n * w));
      float* dst = c.flat.data() + base;
      for(int64_t i = 0; i < n; i++)
      {
        if(ArrowArrayViewIsNull(v, i))
        {
          for(int64_t j = 0; j < w; j++)
            detail::setMissing(dst[i * w + j]);
          continue;
        }
        const int64_t first = (v->offset + i) * w;
        for(int64_t j = 0; j < w; j++)
          elementAt(child, first + j, dst[i * w + j]);
      }
      return true;
    }
    case ColumnPlan::List: {
      if(v->n_children != 1
         || (v->storage_type != NANOARROW_TYPE_LIST
             && v->storage_type != NANOARROW_TYPE_LARGE_LIST))
        break;
      const auto* child = v->children[0];
      for(int64_t i = 0; i < n; i++)
      {
        if(!ArrowArrayViewIsNull(v, i))
        {
          const int64_t b = ArrowArrayViewListChildOffset(v, v->offset + i);
          const int64_t e = ArrowArrayViewListChildOffset(v, v->offset + i + 1);
          for(int64_t k = b; k < e; k++)
            elementAt(child, k, c.values.emplace_back());
        }
        c.offsets.push_back(c.values.size());
      }
      return true;
    }
    case ColumnPlan::Time: {
      if(c.info.storage == Storage::Numeric)
      {
        // Durations as seconds
        const double scale = double(c.plan.nsPerUnit) / 1e9;
        for(int64_t i = 0; i < n; i++)
        {
          auto& f = c.flat.emplace_back();
          if(ArrowArrayViewIsNull(v, i))
            detail::setMissing(f);
          else
            f = float(double(ArrowArrayViewGetIntUnsafe(v, i)) * scale);
        }
      }
      else
      {
        for(int64_t i = 0; i < n; i++)
        {
          int64_t ns{};
          if(ArrowArrayViewIsNull(v, i)
             || detail::mul_overflow(ArrowArrayViewGetIntUnsafe(v, i), c.plan.nsPerUnit, &ns))
          {
            c.gen.emplace_back();
            continue;
          }
          auto text = detail::formatIso8601(ns, c.plan.nsPerUnit == 86'400'000'000'000);
          c.gen.emplace_back(
              text.empty() ? ossia::value{} : ossia::value{std::move(text)});
        }
      }
      return true;
    }
    case ColumnPlan::Text:
    case ColumnPlan::Other: {
      detail::DecodeBudget own;
      auto& b = c.budget ? *c.budget : own;
      const auto base = c.gen.size();
      for(int64_t i = 0; i < n && !b.exceeded(); i++)
        c.gen.push_back(anyValue(v, s, i, 0, b));
      // Past the budget the rows of the batch have no value: finish() gives
      // no table
      c.gen.resize(base + std::size_t(n));
      return true;
    }
  }
  error = QObject::tr("Column %1 does not have the type of its schema")
              .arg(QString::fromStdString(c.info.name));
  return false;
}

//! The time of each row of the time column, in the unit of its type or of
//! the recipe.
void appendTimes(
    const ArrowArrayView* v, const ColumnPlan& p, TimeFormat unit, int64_t n,
    std::vector<int64_t>& time, std::vector<uint8_t>& missing)
{
  for(int64_t i = 0; i < n; i++)
  {
    std::optional<int64_t> t;
    if(!ArrowArrayViewIsNull(v, i))
    {
      switch(p.kind)
      {
        case ColumnPlan::Time: {
          int64_t ns{};
          if(!detail::mul_overflow(ArrowArrayViewGetIntUnsafe(v, i), p.nsPerUnit, &ns))
            t = ns;
          break;
        }
        case ColumnPlan::Number:
        case ColumnPlan::Boolean:
          if(v->dictionary)
            break;
          if(p.integral && v->storage_type != NANOARROW_TYPE_UINT64)
            t = toNanoseconds(ArrowArrayViewGetIntUnsafe(v, i), unit);
          else
            t = toNanoseconds(ArrowArrayViewGetDoubleUnsafe(v, i), unit);
          break;
        case ColumnPlan::Text: {
          const ArrowArrayView* sv = v;
          int64_t k = i;
          if(v->dictionary)
          {
            k = dictionaryIndex(v, i);
            sv = v->dictionary;
            if(k < 0)
              break;
          }
          const auto s = ArrowArrayViewGetStringUnsafe(sv, k);
          if(s.data)
            t = parseTime(std::string_view(s.data, std::size_t(s.size_bytes)), unit);
          break;
        }
        default:
          break;
      }
    }
    time.push_back(t.value_or(0));
    missing.push_back(!t);
  }
}

//! The plans of the columns of @p src, checked against the recipe's time
//! column.
std::optional<std::vector<ColumnPlan>>
plansOf(const detail::ArrowIpcSource& src, const Recipe& recipe, QString& error)
{
  const int ncols = src.columnCount();
  const auto& schema = src.schema();
  std::vector<ColumnPlan> plans;
  plans.reserve(ncols);
  for(int c = 0; c < ncols; c++)
    plans.push_back(planFor(schema.children[c], c));

  const int tc = recipe.timeColumn;
  if(tc >= ncols)
  {
    error = QObject::tr("No time column %1").arg(tc);
    return std::nullopt;
  }
  if(tc >= 0 && plans[tc].kind != ColumnPlan::Time && plans[tc].kind != ColumnPlan::Number
     && plans[tc].kind != ColumnPlan::Text)
  {
    error = QObject::tr("Column %1 cannot hold times").arg(QString::fromStdString(plans[tc].name));
    return std::nullopt;
  }
  return plans;
}

ColumnarTable emptyTable(std::span<const ColumnPlan> plans, std::span<const int> cols, int tc)
{
  ColumnarTable table;
  for(int c : cols)
    table.addColumn(plans[c], plans[c].name, plans[c].unit);
  table.setTimeColumn(tc >= 0);
  return table;
}

//! The first @p n rows of the current record batch of @p src.
//! The sliced views of the columns of a range of a batch: kept from range
//! to range, used under the lock of a source
thread_local std::vector<ArrowArrayView> t_sliced;

//! The @p n rows of the current batch from row @p first: a shallow view of
//! each column, its offset moved, reads them
bool appendBatch(
    detail::ArrowIpcSource& src, std::span<const ColumnPlan> plans,
    std::span<const int> cols, int tc, TimeFormat unit, int64_t n, ColumnarTable& table,
    QString& error, int64_t first = 0)
{
  const auto& schema = src.schema();
  const auto slice = [&](int c) -> const ArrowArrayView* {
    const auto* v = src.column(c, error);
    if(!v || first == 0)
      return v;
    auto& s = t_sliced.emplace_back(*v);
    s.offset += first;
    s.length = n;
    return &s;
  };
  t_sliced.clear();
  t_sliced.reserve(cols.size() + 1);
  if(tc >= 0)
  {
    auto* v = slice(tc);
    if(!v)
      return false;
    appendTimes(v, plans[tc], unit, n, table.time(), table.timeMissing());
  }
  for(std::size_t k = 0; k < cols.size(); k++)
  {
    auto* v = slice(cols[k]);
    if(!v || !appendColumn(v, schema.children[cols[k]], n, table.column(k), error))
      return false;
  }
  table.endBatch(n);
  return true;
}

TablePtr readArrow(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error,
    std::vector<ColumnPlan>* plansOut)
{
  detail::ArrowIpcSource src;
  if(!src.open(data, error))
    return {};

  auto plans_ = plansOf(src, recipe, error);
  if(!plans_)
    return {};
  auto& plans = *plans_;
  const int tc = recipe.timeColumn;
  const auto cols = detail::selectedColumns(recipe, src.columnCount());
  ColumnarTable table = emptyTable(plans, cols, tc);

  const int64_t total = src.rowCount();
  const int64_t limit = recipe.maxRows >= 0 ? recipe.maxRows : std::numeric_limits<int64_t>::max();
  if(total > 0)
    table.reserve(std::min(total, limit));

  progress.set(0, total > 0 ? total : src.size());
  for(int64_t b = 0; table.rows() < limit; b++)
  {
    if(progress.cancelled())
    {
      error = QObject::tr("Cancelled");
      return {};
    }
    if(!src.seek(b, error))
    {
      if(!error.isEmpty())
        return {};
      break;
    }
    const int64_t n = std::min(src.batchRows(), limit - table.rows());
    if(!appendBatch(src, plans, cols, tc, TimeFormat::of(recipe), n, table, error))
      return {};
    if(table.overBudget())
      break;
    progress.set(total > 0 ? table.rows() : src.position(), total > 0 ? total : src.size());
  }

  if(plansOut)
    *plansOut = std::move(plans);
  table.setOrder(recipe.order);
  return table.finish(recipe.rate, error);
}

QString cannotReadArrow(const QString& path)
{
  return QObject::tr("Cannot read %1").arg(path);
}

//! A streamed Arrow IPC file: its record batches are its blocks, each read
//! from the file when it is decoded. The file is mapped only to open it.
class ArrowRowSource final : public BlockRowSource
{
public:
  std::unique_ptr<detail::MappedFile> file;
  std::vector<ColumnPlan> plans;
  std::vector<int> cols;
  Recipe recipe;
  // The decoder keeps the batch it is on: used under the lock of the source
  mutable detail::ArrowIpcSource src;

  //! A range of the rows of a record batch: what a block is
  struct Part
  {
    int64_t batch{};
    int64_t first{};
    int64_t count{};
  };
  //! The record batches in ranges of rows that the memory budget holds a few
  //! of: a batch of millions of rows is not decoded whole
  void split()
  {
    const int64_t row = std::max<int64_t>(emptyTable(plans, cols, recipe.timeColumn).rowBytes(), 1);
    const int64_t most = std::max<int64_t>(1, detail::tableLimit() / (4 * row));
    for(int64_t b = 0; b < src.batchCount(); b++)
    {
      const int64_t rows = src.batchRows(b);
      for(int64_t first = 0; first < rows; first += most)
        parts.push_back({b, first, std::min(most, rows - first)});
      if(rows <= 0)
        parts.push_back({b, 0, 0});
    }
  }
  std::vector<Part> parts;

protected:
  TablePtr decodeBlock(int64_t p, QString& error) const override
  {
    const auto& part = parts[p];
    const int64_t b = part.batch;
    // The batch the previous range was of: decoded already
    if(b != m_batch)
    {
      m_batch = -1;
      const auto [offset, length] = src.blockRange(b);
      if(length <= 0)
      {
        error = QObject::tr("Arrow: there is no record batch %1").arg(b);
        return {};
      }
      if(!file->readAt(offset, length, m_block, error) || !src.seek(b, m_block, error))
        return {};
      m_batch = b;
    }
    const int64_t n = std::min(part.count, std::max<int64_t>(src.batchRows() - part.first, 0));
    const int tc = recipe.timeColumn;
    ColumnarTable t = emptyTable(plans, cols, tc);
    t.reserve(n);
    if(!appendBatch(src, plans, cols, tc, TimeFormat::of(recipe), n, t, error, part.first))
      return {};
    t.setOrder(recipe.order);
    t.setPart(true);
    return t.finish(recipe.rate, error);
  }

private:
  //! The bytes of the batch decoded: its columns point into them
  mutable std::string m_block;
  mutable int64_t m_batch{-1};
};

StreamPtr openArrowStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error)
{
  auto s = std::make_shared<ArrowRowSource>();
  s->file = std::make_unique<detail::MappedFile>(path);
  if(!s->file->ok)
  {
    error = s->file->error;
    return {};
  }
  if(!s->src.open(s->file->data, error))
    return {};
  if(s->src.batchCount() < 0)
  {
    // Streams and dictionaries are read in order, by nanoarrow's stream reader
    error = QObject::tr(
        "This Arrow file is read in order (a stream, or dictionary-encoded columns): "
        "it cannot be streamed");
    return {};
  }
  // The footer is decoded: the batches are read from the file from now on
  s->file->unmap();
  auto plans = plansOf(s->src, recipe, error);
  if(!plans)
    return {};
  s->plans = std::move(*plans);
  s->cols = detail::selectedColumns(recipe, s->src.columnCount());
  s->recipe = recipe;
  s->split();
  const int64_t blocks = std::ssize(s->parts);
  const int64_t rows = s->src.rowCount();
  return BlockRowSource::index(
      std::move(s), blocks, recipe.maxRows, rows, recipe.order, progress, error);
}
}

QString ArrowReader::format() const noexcept
{
  return QStringLiteral("arrow");
}

QSet<QString> ArrowReader::extensions() const noexcept
{
  return {
      QStringLiteral("feather"), QStringLiteral("arrow"), QStringLiteral("arrows"),
      QStringLiteral("ipc")};
}

std::optional<Probe> ArrowReader::probe(const QString& path, QString& error) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
    {
      error = f.error;
      return std::nullopt;
    }
    Recipe r;
    r.format = format();
    r.maxRows = 64;
    Progress progress;
    std::vector<ColumnPlan> plans;
    auto t = readArrow(f.data, r, progress, error, &plans);
    if(!t)
      return std::nullopt;
    Probe p = detail::probeColumnar(*t, plans, format());
    if(detail::ArrowIpcSource src; src.open(f.data, error))
      p.rows = src.rowCount();
    return p;
  }
  catch(...)
  {
    error = cannotReadArrow(path);
  }
  return std::nullopt;
}

std::optional<int64_t>
ArrowReader::timeSpan(const QString& path, const Recipe& recipe) const
{
  if(recipe.timeColumn < 0)
    return std::nullopt;
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
      return std::nullopt;
    detail::ArrowIpcSource src;
    QString error;
    if(!src.open(f.data, error))
      return std::nullopt;
    if(src.batchCount() < 0 || recipe.maxRows >= 0)
      return Reader::timeSpan(path, recipe);
    const int tc = recipe.timeColumn;
    if(tc >= src.columnCount())
      return std::nullopt;
    const auto plan = planFor(src.schema().children[tc], tc);

    std::optional<int64_t> lo, hi;
    std::vector<int64_t> time;
    std::vector<uint8_t> missing;
    auto scan = [&](int64_t b) {
      if(!src.seek(b, error))
        return false;
      auto* v = src.column(tc, error);
      if(!v)
        return false;
      time.clear();
      missing.clear();
      appendTimes(v, plan, TimeFormat::of(recipe), src.batchRows(), time, missing);
      for(std::size_t i = 0; i < time.size(); i++)
      {
        if(missing[i])
          continue;
        lo = lo ? std::min(*lo, time[i]) : time[i];
        hi = hi ? std::max(*hi, time[i]) : time[i];
      }
      return true;
    };
    // Every batch: the rows need not be in time order
    const int64_t rows = src.rowCount();
    if(rows < 0 || rows > detail::spanScanRows)
      return std::nullopt;
    const int64_t nb = src.batchCount();
    for(int64_t b = 0; b < nb; b++)
      if(!scan(b))
        return std::nullopt;
    if(!lo)
      return std::nullopt;
    return detail::spanBetween(*lo, *hi);
  }
  catch(...)
  {
  }
  return std::nullopt;
}

TablePtr ArrowReader::read(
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
    return readArrow(f.data, recipe, progress, error, nullptr);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read %1").arg(path);
  }
  catch(...)
  {
    error = cannotReadArrow(path);
  }
  return {};
}

int64_t ArrowReader::memoryEstimate(const QString& path, const Recipe& recipe) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
      return 0;
    detail::ArrowIpcSource src;
    QString error;
    if(!src.open(f.data, error) || src.rowCount() < 0)
      return int64_t(f.data.size());
    int64_t rows = src.rowCount();
    if(recipe.maxRows >= 0)
      rows = std::min(rows, recipe.maxRows);
    const auto cols = detail::selectedColumns(recipe, src.columnCount());
    std::vector<ColumnPlan> plans;
    plans.reserve(src.columnCount());
    for(int c = 0; c < src.columnCount(); c++)
      plans.push_back(planFor(src.schema().children[c], c));
    // Lists and text: their contents are in the bodies of the file
    const bool variable = std::any_of(
        cols.begin(), cols.end(), [&](int c) { return detail::variableSize(plans[c]); });
    return detail::columnarEstimate(
        plans, cols, rows, recipe.timeColumn >= 0, variable ? int64_t(f.data.size()) : 0);
  }
  catch(...)
  {
  }
  return 0;
}

StreamPtr ArrowReader::openStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  try
  {
    return openArrowStream(path, recipe, progress, error);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to index %1").arg(path);
  }
  catch(...)
  {
    error = cannotReadArrow(path);
  }
  return {};
}

TablePtr ArrowReader::readData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  try
  {
    return readArrow(data, recipe, progress, error, nullptr);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read the Arrow data");
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the Arrow data");
  }
  return {};
}
}
