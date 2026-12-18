#include "ParquetReader.hpp"

#include <Dataset/Readers/Columnar.hpp>
#include <Dataset/Readers/MappedFile.hpp>

#include <carquet/carquet.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <new>
#include <type_traits>

namespace Dataset
{
namespace
{
using detail::ColumnarTable;
using detail::ColumnPlan;
using detail::NativeTime;

//! How a leaf column of the file is read.
struct ParquetLeaf
{
  ColumnPlan plan;
  carquet_physical_type_t phys{};
  int32_t typeLength{};
  int16_t maxDef{};
  int16_t maxRep{};
  //! Lists: the definition level from which an entry is an element
  int16_t elementDef{};
  bool isUnsigned{};
  bool half{};
  //! Decimals: 10^-scale
  double scale{1.};
  //! False: a column of empty cells
  bool supported{true};
};

template <class T>
T rdle(const uint8_t* p) noexcept
{
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}

//! An enum carquet copied from the file, as its number: a damaged file can
//! hold any value, which C++ cannot load as the enum itself.
template <class E>
int enumValue(const E& e) noexcept
{
  std::underlying_type_t<E> v;
  std::memcpy(&v, &e, sizeof(v));
  return int(v);
}

int64_t parquetNsPerUnit(const carquet_time_unit_t& unit) noexcept
{
  switch(enumValue(unit))
  {
    case CARQUET_TIME_UNIT_MILLIS:
      return 1'000'000;
    case CARQUET_TIME_UNIT_MICROS:
      return 1'000;
    default:
      return 1;
  }
}

int32_t elementSize(const ParquetLeaf& l) noexcept
{
  switch(l.phys)
  {
    case CARQUET_PHYSICAL_BOOLEAN:
      return 1;
    case CARQUET_PHYSICAL_INT32:
    case CARQUET_PHYSICAL_FLOAT:
      return 4;
    case CARQUET_PHYSICAL_INT64:
    case CARQUET_PHYSICAL_DOUBLE:
      return 8;
    case CARQUET_PHYSICAL_INT96:
      return 12;
    case CARQUET_PHYSICAL_BYTE_ARRAY:
      return int32_t(sizeof(carquet_byte_array_t));
    case CARQUET_PHYSICAL_FIXED_LEN_BYTE_ARRAY:
      return l.typeLength;
    default:
      return 0;
  }
}

QString codecName(int c)
{
  switch(c)
  {
    case CARQUET_COMPRESSION_SNAPPY:
      return QStringLiteral("Snappy");
    case CARQUET_COMPRESSION_GZIP:
      return QStringLiteral("GZIP");
    case CARQUET_COMPRESSION_LZO:
      return QStringLiteral("LZO");
    case CARQUET_COMPRESSION_BROTLI:
      return QStringLiteral("Brotli");
    case CARQUET_COMPRESSION_LZ4:
    case CARQUET_COMPRESSION_LZ4_RAW:
      return QStringLiteral("LZ4");
    case CARQUET_COMPRESSION_ZSTD:
      return QStringLiteral("ZSTD");
    default:
      return QStringLiteral("codec %1").arg(c);
  }
}

bool codecAvailable(int c) noexcept
{
  switch(c)
  {
    case CARQUET_COMPRESSION_UNCOMPRESSED:
    case CARQUET_COMPRESSION_SNAPPY:
    case CARQUET_COMPRESSION_ZSTD:
    case CARQUET_COMPRESSION_GZIP:
    case CARQUET_COMPRESSION_LZ4:
    case CARQUET_COMPRESSION_LZ4_RAW:
      return true;
    default:
      return false;
  }
}

QString parquetError(const char* what, const carquet_error_t& e)
{
  return QObject::tr("Parquet: %1 (%2)")
      .arg(QLatin1String(what), QString::fromUtf8(e.message));
}

struct ColumnReaderDeleter
{
  void operator()(carquet_column_reader_t* c) const noexcept { carquet_column_reader_free(c); }
};
using ColumnReaderPtr = std::unique_ptr<carquet_column_reader_t, ColumnReaderDeleter>;

struct ParquetFile
{
  carquet_reader_t* reader{};
  const carquet_schema_t* schema{};
  std::vector<ParquetLeaf> leaves;

  ParquetFile() = default;
  ParquetFile(const ParquetFile&) = delete;
  ParquetFile& operator=(const ParquetFile&) = delete;
  ~ParquetFile() { carquet_reader_close(reader); }

  bool open(std::string_view data, QString& error)
  {
    if(data.size() < 12 || !data.starts_with("PAR1") || !data.ends_with("PAR1"))
    {
      error = QObject::tr("Not a Parquet file");
      return false;
    }
    carquet_reader_options_t o;
    carquet_reader_options_init(&o);
    o.num_threads = 1;
    o.use_mmap = false;
    o.verify_checksums = true;
    carquet_error_t err = CARQUET_ERROR_INIT;
    reader = carquet_reader_open_buffer(data.data(), data.size(), &o, &err);
    if(!reader)
    {
      error = parquetError("cannot open the file", err);
      return false;
    }
    schema = carquet_reader_schema(reader);
    if(!schema)
    {
      error = QObject::tr("Parquet: the file has no schema");
      return false;
    }

    const int ncols = carquet_schema_num_columns(schema);
    const int nel = carquet_schema_num_elements(schema);
    std::vector<int> leafElement;
    leafElement.reserve(std::max(ncols, 0));
    for(int e = 0; e < nel; e++)
      if(auto* n = carquet_schema_get_element(schema, e); n && carquet_schema_node_is_leaf(n))
        leafElement.push_back(e);
    if(ncols < 0 || std::ssize(leafElement) != ncols)
    {
      error = QObject::tr("Parquet: the schema is inconsistent");
      return false;
    }
    leaves.reserve(ncols);
    for(int k = 0; k < ncols; k++)
      leaves.push_back(describe(k, leafElement[k]));
    return true;
  }

  ParquetLeaf describe(int k, int element) const
  {
    ParquetLeaf l;
    // The physical type is checked as a number before it is held as one
    const int phys = int(carquet_schema_column_type(schema, k));
    const bool physValid
        = phys >= CARQUET_PHYSICAL_BOOLEAN && phys <= CARQUET_PHYSICAL_FIXED_LEN_BYTE_ARRAY;
    l.phys = physValid ? carquet_physical_type_t(phys) : CARQUET_PHYSICAL_BYTE_ARRAY;
    l.maxDef = carquet_schema_max_def_level(schema, k);
    l.maxRep = carquet_schema_max_rep_level(schema, k);
    const auto* node = carquet_schema_get_element(schema, element);
    l.typeLength = node ? carquet_schema_node_type_length(node) : 0;

    // The path from the root, and the nodes along it: the parents of a leaf
    // come before it in the depth-first list of elements
    constexpr int maxPath = 32;
    const char* path[maxPath]{};
    const int depth = std::clamp(carquet_schema_column_path(schema, k, path, maxPath), 0, maxPath);
    std::vector<const carquet_schema_node_t*> chain(depth);
    if(depth > 0)
      chain[depth - 1] = node;
    for(int e = element - 1, want = depth - 2; e >= 1 && want >= 0; e--)
    {
      auto* n = carquet_schema_get_element(schema, e);
      if(n && !carquet_schema_node_is_leaf(n) && path[want]
         && std::strcmp(carquet_schema_node_name(n), path[want]) == 0)
        chain[want--] = n;
    }
    int firstRepeated = -1;
    int16_t def = 0;
    bool chainComplete = depth > 0;
    for(int i = 0; i < depth; i++)
    {
      if(!chain[i])
      {
        chainComplete = false;
        break;
      }
      const int rep = int(carquet_schema_node_repetition(chain[i]));
      if(rep < CARQUET_REPETITION_REQUIRED || rep > CARQUET_REPETITION_REPEATED)
      {
        chainComplete = false;
        break;
      }
      if(rep != CARQUET_REPETITION_REQUIRED)
        def++;
      if(rep == CARQUET_REPETITION_REPEATED && firstRepeated < 0)
      {
        firstRepeated = i;
        l.elementDef = def;
      }
    }

    // A list is named after its outer group: "samples", not "samples.list.element"
    const int nameParts = l.maxRep > 0 ? std::max(firstRepeated, 1) : depth;
    std::string full;
    for(int i = 0; i < nameParts && i < depth; i++)
    {
      if(!full.empty())
        full += '.';
      full += path[i] ? path[i] : "";
    }
    std::string name, unit;
    splitNameAndUnit(full, name, unit);
    if(const char* u = carquet_reader_column_find_metadata(reader, k, "unit"); u && *u)
      unit = u;
    else if(const char* us = carquet_reader_column_find_metadata(reader, k, "units"); us && *us)
      unit = us;
    l.plan.name = name.empty() ? "col" + std::to_string(k) : std::move(name);
    l.plan.unit = std::move(unit);

    const auto* lt = node ? carquet_schema_node_logical_type(node) : nullptr;
    const int id = lt ? enumValue(lt->id) : CARQUET_LOGICAL_UNKNOWN;
    auto& p = l.plan;
    switch(physValid ? phys : -1)
    {
      case CARQUET_PHYSICAL_BOOLEAN:
        p.kind = ColumnPlan::Boolean;
        break;
      case CARQUET_PHYSICAL_INT32:
      case CARQUET_PHYSICAL_INT64:
        if(id == CARQUET_LOGICAL_DATE && l.phys == CARQUET_PHYSICAL_INT32)
        {
          p.kind = ColumnPlan::Time;
          p.time = NativeTime::Date;
          p.nsPerUnit = 86'400'000'000'000;
        }
        else if(id == CARQUET_LOGICAL_TIMESTAMP && l.phys == CARQUET_PHYSICAL_INT64)
        {
          p.kind = ColumnPlan::Time;
          p.time = NativeTime::Date;
          p.nsPerUnit = parquetNsPerUnit(lt->params.timestamp.unit);
        }
        else if(id == CARQUET_LOGICAL_TIME)
        {
          p.kind = ColumnPlan::Time;
          p.time = NativeTime::Duration;
          p.nsPerUnit = parquetNsPerUnit(lt->params.time.unit);
        }
        else if(id == CARQUET_LOGICAL_DECIMAL)
        {
          p.kind = ColumnPlan::Number;
          l.scale = std::pow(10., -double(lt->params.decimal.scale));
        }
        else
        {
          p.kind = ColumnPlan::Number;
          p.integral = true;
          l.isUnsigned = id == CARQUET_LOGICAL_INTEGER && !lt->params.integer.is_signed;
        }
        break;
      case CARQUET_PHYSICAL_INT96:
        // Legacy timestamps: nanoseconds of the day, then the Julian day
        p.kind = ColumnPlan::Time;
        p.time = NativeTime::Date;
        p.nsPerUnit = 1;
        break;
      case CARQUET_PHYSICAL_FLOAT:
      case CARQUET_PHYSICAL_DOUBLE:
        p.kind = ColumnPlan::Number;
        break;
      case CARQUET_PHYSICAL_BYTE_ARRAY:
        if(id == CARQUET_LOGICAL_UNKNOWN || id == CARQUET_LOGICAL_STRING
           || id == CARQUET_LOGICAL_ENUM || id == CARQUET_LOGICAL_JSON)
          p.kind = ColumnPlan::Text;
        else if(id == CARQUET_LOGICAL_DECIMAL)
        {
          p.kind = ColumnPlan::Number;
          l.scale = std::pow(10., -double(lt->params.decimal.scale));
        }
        else
        {
          p.kind = ColumnPlan::Other;
          l.supported = false;
        }
        break;
      case CARQUET_PHYSICAL_FIXED_LEN_BYTE_ARRAY:
        if(id == CARQUET_LOGICAL_FLOAT16 && l.typeLength == 2)
        {
          p.kind = ColumnPlan::Number;
          l.half = true;
        }
        else if(id == CARQUET_LOGICAL_DECIMAL)
        {
          p.kind = ColumnPlan::Number;
          l.scale = std::pow(10., -double(lt->params.decimal.scale));
        }
        else
        {
          p.kind = ColumnPlan::Other;
          l.supported = false;
        }
        break;
      default:
        p.kind = ColumnPlan::Other;
        l.supported = false;
        break;
    }
    if(elementSize(l) <= 0)
    {
      p.kind = ColumnPlan::Other;
      l.supported = false;
    }

    if(l.maxRep > 0)
    {
      if(l.maxRep > 1 || !chainComplete || firstRepeated < 0 || !l.supported)
      {
        p.kind = ColumnPlan::Other;
        l.supported = false;
      }
      else if(p.kind == ColumnPlan::Number || p.kind == ColumnPlan::Boolean)
      {
        p.kind = ColumnPlan::List;
        p.fixedIfUniform = true;
      }
      else if(p.kind == ColumnPlan::Text)
        p.kind = ColumnPlan::Other; // lists of strings, as generic lists
      else
      {
        p.kind = ColumnPlan::Other;
        l.supported = false;
      }
    }
    return l;
  }
};

//! A column chunk read whole: definition and repetition levels, and the
//! values of the entries that have one, side by side.
struct ColumnChunk
{
  ColumnReaderPtr reader;
  std::vector<uint8_t> vals;
  std::vector<int16_t> defs;
  std::vector<int16_t> reps;
  int64_t entries{};

  //! The entries of the first @p want rows of the @p rows of the chunk: a
  //! probe decodes no more than it shows.
  bool read(
      ParquetFile& f, int rg, int col, int64_t rows, int64_t want, QString& error)
  {
    const auto& l = f.leaves[col];
    reader.reset();
    entries = 0;

    carquet_column_chunk_metadata_t md{};
    if(carquet_reader_column_chunk_metadata(f.reader, rg, col, &md) != CARQUET_OK)
    {
      error = QObject::tr("Parquet: no metadata for column %1 of row group %2")
                  .arg(col)
                  .arg(rg);
      return false;
    }
    // As a number: a damaged file can name any codec
    if(!codecAvailable(enumValue(md.codec)))
    {
      error = QObject::tr(
                  "The Parquet file is compressed with %1, which this build of score "
                  "cannot decompress")
                  .arg(codecName(enumValue(md.codec)));
      return false;
    }

    const int64_t n = l.maxRep > 0 ? md.num_values : rows;
    constexpr int64_t maxEntries = int64_t(1) << 31;
    if(n < 0 || n > maxEntries || (l.maxRep == 0 && md.num_values != rows))
    {
      error = QObject::tr("Parquet: column %1 of row group %2 has %3 values for %4 rows")
                  .arg(col)
                  .arg(rg)
                  .arg(md.num_values)
                  .arg(rows);
      return false;
    }
    const auto es = std::size_t(elementSize(l));
    if(es == 0 || std::size_t(n) > std::numeric_limits<std::size_t>::max() / es)
    {
      error = QObject::tr("Parquet: column %1 of row group %2 is too large").arg(col).arg(rg);
      return false;
    }

    carquet_error_t err = CARQUET_ERROR_INIT;
    reader.reset(carquet_reader_get_column(f.reader, rg, col, &err));
    if(!reader)
    {
      error = parquetError("cannot read a column", err);
      return false;
    }

    // Flat: one entry per row, the rows wanted only. Lists: read by steps
    // until the row after the last one wanted starts. The buffers hold what
    // is decoded, not the whole chunk: a probe of 64 rows of a row group of
    // millions allocates for 64.
    const bool partial = want < rows;
    const bool steps = partial && l.maxRep > 0;
    const int64_t target = l.maxRep == 0 ? std::min(n, std::max<int64_t>(want, 0)) : n;
    // Each buffer on its own: the chunk is reused from column to column
    const auto room = [&](int64_t entries) {
      const auto e = std::size_t(entries);
      if(vals.size() < e * es)
        vals.resize(e * es);
      if(defs.size() < e)
        defs.resize(e);
      if(l.maxRep > 0 && reps.size() < e)
        reps.resize(e);
    };
    if(!steps)
      room(target);
    int64_t got = 0, dense = 0, rowStarts = 0;
    while(got < target)
    {
      const int64_t step = steps ? std::min<int64_t>(target - got, 4096) : target - got;
      if(steps)
        room(std::min(target, std::max(got + step, int64_t(defs.size()) * 2)));
      err = CARQUET_ERROR_INIT;
      const int64_t m = carquet_column_read_batch_ex(
          reader.get(), vals.data() + dense * es, step, defs.data() + got,
          l.maxRep > 0 ? reps.data() + got : nullptr, &err);
      if(m < 0 || err.code != CARQUET_OK || m > step)
      {
        error = parquetError("cannot decode a column", err);
        return false;
      }
      if(m == 0)
        break;
      if(l.maxDef > 0)
      {
        for(int64_t i = got; i < got + m; i++)
          dense += defs[i] == l.maxDef;
      }
      else
      {
        std::fill_n(defs.data() + got, m, int16_t(0));
        dense += m;
      }
      if(partial && l.maxRep > 0)
      {
        rowStarts += std::count(reps.data() + got, reps.data() + got + m, int16_t(0));
        if(rowStarts > want)
        {
          got += m;
          break;
        }
      }
      got += m;
    }
    if(l.maxRep == 0 && got != target)
    {
      error = QObject::tr("Parquet: column %1 of row group %2 is short").arg(col).arg(rg);
      return false;
    }
    entries = got;
    return true;
  }
};

//! A decimal stored as the bytes of its integer, the highest first, two's
//! complement.
double decimalOf(const uint8_t* p, int32_t n, double scale) noexcept
{
  if(!p || n <= 0)
    return std::numeric_limits<double>::quiet_NaN();
  double v = (p[0] & 0x80) ? -1. : 0.;
  for(int32_t i = 0; i < n; i++)
    v = v * 256. + double(p[i]);
  return v * scale;
}

double numberAt(const ParquetLeaf& l, const uint8_t* vals, int64_t k) noexcept
{
  switch(l.phys)
  {
    case CARQUET_PHYSICAL_BOOLEAN:
      return vals[k] ? 1. : 0.;
    case CARQUET_PHYSICAL_INT32: {
      const auto v = rdle<int32_t>(vals + 4 * k);
      return (l.isUnsigned ? double(uint32_t(v)) : double(v)) * l.scale;
    }
    case CARQUET_PHYSICAL_INT64: {
      const auto v = rdle<int64_t>(vals + 8 * k);
      return (l.isUnsigned ? double(uint64_t(v)) : double(v)) * l.scale;
    }
    case CARQUET_PHYSICAL_FLOAT:
      return rdle<float>(vals + 4 * k);
    case CARQUET_PHYSICAL_DOUBLE:
      return rdle<double>(vals + 8 * k);
    case CARQUET_PHYSICAL_FIXED_LEN_BYTE_ARRAY:
      if(l.half)
        return detail::halfToFloat(rdle<uint16_t>(vals + 2 * k));
      return decimalOf(vals + int64_t(l.typeLength) * k, l.typeLength, l.scale);
    case CARQUET_PHYSICAL_BYTE_ARRAY: {
      const auto b = rdle<carquet_byte_array_t>(vals + sizeof(carquet_byte_array_t) * k);
      return decimalOf(b.data, b.length, l.scale);
    }
    default:
      // Not reached: the plan of a leaf of another type reads no number
      return 0.;
  }
}

//! The stored integer of a time or integer cell; INT96 as nanoseconds.
std::optional<int64_t> integerAt(const ParquetLeaf& l, const uint8_t* vals, int64_t k) noexcept
{
  switch(l.phys)
  {
    case CARQUET_PHYSICAL_INT32: {
      const auto v = rdle<int32_t>(vals + 4 * k);
      return l.isUnsigned ? int64_t(uint32_t(v)) : int64_t(v);
    }
    case CARQUET_PHYSICAL_INT64: {
      const auto v = rdle<int64_t>(vals + 8 * k);
      if(l.isUnsigned && v < 0)
        return std::nullopt;
      return v;
    }
    case CARQUET_PHYSICAL_INT96: {
      const auto nanos = rdle<int64_t>(vals + 12 * k);
      const auto julian = rdle<int32_t>(vals + 12 * k + 8);
      int64_t ns{};
      if(detail::mul_overflow(int64_t(julian) - 2'440'588, 86'400'000'000'000, &ns)
         || detail::add_overflow(ns, nanos, &ns))
        return std::nullopt;
      return ns;
    }
    default:
      return std::nullopt;
  }
}

std::string_view textAt(const uint8_t* vals, int64_t k) noexcept
{
  const auto b = rdle<carquet_byte_array_t>(vals + sizeof(carquet_byte_array_t) * k);
  if(!b.data || b.length <= 0)
    return {};
  return {reinterpret_cast<const char*>(b.data), std::size_t(b.length)};
}

template <typename T>
void appendDense(
    const ParquetLeaf& l, const ColumnChunk& c, int64_t take, std::vector<float>& out, bool& wide)
{
  const auto* v = reinterpret_cast<const T*>(c.vals.data());
  const auto base = out.size();
  out.resize(base + std::size_t(take));
  float* dst = out.data() + base;
  int64_t k = 0;
  for(int64_t i = 0; i < take; i++)
  {
    if(c.defs[i] != l.maxDef)
    {
      detail::setMissing(dst[i]);
      continue;
    }
    T x;
    std::memcpy(&x, v + k++, sizeof(T));
    if constexpr(std::is_integral_v<T>)
    {
      if(l.isUnsigned)
      {
        using U = std::make_unsigned_t<T>;
        const U u = U(x);
        if(l.plan.integral && u > U(std::numeric_limits<int32_t>::max()))
          wide = true;
        dst[i] = float(double(u) * l.scale);
      }
      else
      {
        if(l.plan.integral
           && (x > std::numeric_limits<int32_t>::max()
               || x < std::numeric_limits<int32_t>::min()))
          wide = true;
        dst[i] = float(double(x) * l.scale);
      }
    }
    else
      dst[i] = float(x);
  }
}

void appendFlat(const ParquetLeaf& l, const ColumnChunk& c, int64_t take, ColumnarTable::Column& col)
{
  const uint8_t* vals = c.vals.data();
  switch(l.plan.kind)
  {
    case ColumnPlan::Number:
      switch(l.phys)
      {
        case CARQUET_PHYSICAL_INT32:
          return appendDense<int32_t>(l, c, take, col.flat, col.wide);
        case CARQUET_PHYSICAL_INT64:
          return appendDense<int64_t>(l, c, take, col.flat, col.wide);
        case CARQUET_PHYSICAL_FLOAT:
          return appendDense<float>(l, c, take, col.flat, col.wide);
        case CARQUET_PHYSICAL_DOUBLE:
          return appendDense<double>(l, c, take, col.flat, col.wide);
        default:
          break;
      }
      [[fallthrough]];
    case ColumnPlan::Boolean: {
      int64_t k = 0;
      for(int64_t i = 0; i < take; i++)
      {
        auto& f = col.flat.emplace_back();
        if(c.defs[i] == l.maxDef)
          f = float(numberAt(l, vals, k++));
        else
          detail::setMissing(f);
      }
      return;
    }
    case ColumnPlan::Time: {
      int64_t k = 0;
      const bool dateOnly = l.plan.nsPerUnit == 86'400'000'000'000;
      for(int64_t i = 0; i < take; i++)
      {
        std::optional<int64_t> raw;
        if(c.defs[i] == l.maxDef)
          raw = integerAt(l, vals, k++);
        if(col.info.storage == Storage::Numeric)
        {
          auto& f = col.flat.emplace_back();
          if(raw)
            f = float(double(*raw) * double(l.plan.nsPerUnit) / 1e9);
          else
            detail::setMissing(f);
          continue;
        }
        int64_t ns{};
        if(!raw || detail::mul_overflow(*raw, l.plan.nsPerUnit, &ns))
        {
          col.gen.emplace_back();
          continue;
        }
        auto text = detail::formatIso8601(ns, dateOnly);
        col.gen.emplace_back(text.empty() ? ossia::value{} : ossia::value{std::move(text)});
      }
      return;
    }
    case ColumnPlan::Text: {
      int64_t k = 0;
      for(int64_t i = 0; i < take; i++)
      {
        if(c.defs[i] == l.maxDef)
          col.gen.emplace_back(std::string(textAt(vals, k++)));
        else
          col.gen.emplace_back();
      }
      return;
    }
    default:
      col.gen.resize(col.gen.size() + std::size_t(take));
      return;
  }
}

//! Rows of a list column: a repetition level of 0 starts a row. Returns the
//! rows appended.
int64_t appendLists(
    const ParquetLeaf& l, const ColumnChunk& c, int64_t take, ColumnarTable::Column& col,
    QString& error)
{
  const uint8_t* vals = c.vals.data();
  const bool numbers = l.plan.kind == ColumnPlan::List;
  int64_t rows = 0, k = 0;
  std::vector<ossia::value> list;
  auto endRow = [&] {
    if(numbers)
      col.offsets.push_back(col.values.size());
    else
    {
      col.gen.emplace_back(std::move(list));
      list = {};
    }
  };
  for(int64_t j = 0; j < c.entries; j++)
  {
    if(c.reps[j] == 0)
    {
      if(rows > 0)
        endRow();
      if(rows == take)
        return rows;
      rows++;
    }
    else if(rows == 0)
    {
      error = QObject::tr("Parquet: a list column does not start with a row");
      return -1;
    }
    if(c.defs[j] < l.elementDef)
      continue; // an empty or null list
    const bool present = c.defs[j] == l.maxDef;
    if(numbers)
    {
      auto& f = col.values.emplace_back();
      if(present)
        f = float(numberAt(l, vals, k));
      else
        detail::setMissing(f);
    }
    else
      list.push_back(present ? ossia::value{std::string(textAt(vals, k))} : ossia::value{});
    k += present;
  }
  if(rows > 0)
    endRow();
  return rows;
}

void appendTimes(
    const ParquetLeaf& l, const ColumnChunk& c, int64_t take, TimeUnit unit,
    std::vector<int64_t>& time, std::vector<uint8_t>& missing)
{
  const uint8_t* vals = c.vals.data();
  int64_t k = 0;
  for(int64_t i = 0; i < take; i++)
  {
    std::optional<int64_t> t;
    if(c.defs[i] == l.maxDef)
    {
      switch(l.plan.kind)
      {
        case ColumnPlan::Time:
          if(auto raw = integerAt(l, vals, k))
          {
            int64_t ns{};
            if(!detail::mul_overflow(*raw, l.plan.nsPerUnit, &ns))
              t = ns;
          }
          break;
        case ColumnPlan::Number:
          if(l.plan.integral)
          {
            if(auto raw = integerAt(l, vals, k))
              t = toNanoseconds(*raw, unit);
          }
          else
            t = toNanoseconds(numberAt(l, vals, k), unit);
          break;
        case ColumnPlan::Text:
          t = parseTime(textAt(vals, k), unit);
          break;
        default:
          break;
      }
      k++;
    }
    time.push_back(t.value_or(0));
    missing.push_back(!t);
  }
}

bool canHoldTimes(const ParquetLeaf& l) noexcept
{
  return l.maxRep == 0 && l.supported
         && (l.plan.kind == ColumnPlan::Time || l.plan.kind == ColumnPlan::Number
             || l.plan.kind == ColumnPlan::Text);
}

//! The columns @p cols of the file, without rows yet.
ColumnarTable emptyTable(const ParquetFile& f, std::span<const int> cols, int tc)
{
  ColumnarTable table;
  for(int c : cols)
    table.addColumn(f.leaves[c].plan, f.leaves[c].plan.name, f.leaves[c].plan.unit);
  table.setTimeColumn(tc >= 0);
  return table;
}

//! The first @p take of the @p rows rows of row group @p rg, after the rows
//! of @p table.
bool appendRowGroup(
    ParquetFile& f, int32_t rg, int64_t rows, int64_t take, std::span<const int> cols,
    int tc, TimeUnit unit, ColumnarTable& table, ColumnChunk& chunk, QString& error)
{
  if(tc >= 0)
  {
    if(!chunk.read(f, rg, tc, rows, take, error))
      return false;
    appendTimes(f.leaves[tc], chunk, take, unit, table.time(), table.timeMissing());
  }
  for(std::size_t k = 0; k < cols.size(); k++)
  {
    const auto& leaf = f.leaves[cols[k]];
    auto& col = table.column(k);
    if(!leaf.supported)
    {
      if(col.info.storage == Storage::Ragged)
        col.offsets.insert(col.offsets.end(), std::size_t(take), col.offsets.back());
      else
        col.gen.resize(col.gen.size() + std::size_t(take));
      continue;
    }
    if(!chunk.read(f, rg, cols[k], rows, take, error))
      return false;
    if(leaf.maxRep == 0)
      appendFlat(leaf, chunk, take, col);
    else
    {
      const int64_t got = appendLists(leaf, chunk, take, col, error);
      if(got < 0)
        return false;
      if(got != take)
      {
        error = QObject::tr("Parquet: column %1 of row group %2 has %3 rows, not %4")
                    .arg(QString::fromStdString(leaf.plan.name))
                    .arg(rg)
                    .arg(got)
                    .arg(take);
        return false;
      }
    }
  }
  table.endBatch(take);
  return true;
}

//! The checks of a recipe against the file: false with @p error.
bool checkTimeColumn(const ParquetFile& f, int tc, QString& error)
{
  if(tc >= int(f.leaves.size()))
  {
    error = QObject::tr("No time column %1").arg(tc);
    return false;
  }
  if(tc >= 0 && !canHoldTimes(f.leaves[tc]))
  {
    error = QObject::tr("Column %1 cannot hold times")
                .arg(QString::fromStdString(f.leaves[tc].plan.name));
    return false;
  }
  return true;
}

TablePtr readParquet(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error,
    std::vector<ColumnPlan>* plansOut)
{
  ParquetFile f;
  if(!f.open(data, error))
    return {};

  const int ncols = int(f.leaves.size());
  const int tc = recipe.timeColumn;
  if(!checkTimeColumn(f, tc, error))
    return {};
  const auto cols = detail::selectedColumns(recipe, ncols);

  ColumnarTable table = emptyTable(f, cols, tc);

  const int64_t total = carquet_reader_num_rows(f.reader);
  const int64_t limit
      = recipe.maxRows >= 0 ? recipe.maxRows : std::numeric_limits<int64_t>::max();
  if(total > 0)
    table.reserve(std::min(total, limit));

  ColumnChunk chunk;
  const int32_t groups = carquet_reader_num_row_groups(f.reader);
  progress.set(0, total);
  for(int32_t rg = 0; rg < groups && table.rows() < limit; rg++)
  {
    if(progress.cancelled())
    {
      error = QObject::tr("Cancelled");
      return {};
    }
    carquet_row_group_metadata_t md{};
    if(carquet_reader_row_group_metadata(f.reader, rg, &md) != CARQUET_OK || md.num_rows < 0)
    {
      error = QObject::tr("Parquet: invalid row group %1").arg(rg);
      return {};
    }
    const int64_t take = std::min(md.num_rows, limit - table.rows());
    if(!appendRowGroup(
           f, rg, md.num_rows, take, cols, tc, recipe.timeUnit, table, chunk, error))
      return {};
    progress.set(table.rows(), total);
  }

  if(plansOut)
  {
    plansOut->clear();
    plansOut->reserve(f.leaves.size());
    for(const auto& l : f.leaves)
      plansOut->push_back(l.plan);
  }
  return table.finish(recipe.rate, error);
}

/**
 * @brief A streamed Parquet file: a range of rows is copied from the row
 * groups it spans, each decoded whole. The last two decoded stay, for
 * consecutive ranges of the same group.
 */
class ParquetRowSource final : public RowSource
{
public:
  std::unique_ptr<detail::MappedFile> file;
  std::vector<int> cols;
  int timeColumn{-1};
  Recipe recipe;
  Table layout;
  //! The row groups that have rows, and the first row of each; one more
  //! entry: the number of rows.
  std::vector<int32_t> groups;
  std::vector<int64_t> starts;

  bool init(QString& error)
  {
    return m_file.open(file->data, error);
  }

  //! Row group @p rg decoded, as read() decodes it.
  TablePtr decodeGroup(int32_t rg, QString& error) const
  {
    carquet_row_group_metadata_t md{};
    if(carquet_reader_row_group_metadata(m_file.reader, rg, &md) != CARQUET_OK
       || md.num_rows < 0)
    {
      error = QObject::tr("Parquet: invalid row group %1").arg(rg);
      return {};
    }
    ColumnarTable t = emptyTable(m_file, cols, timeColumn);
    t.reserve(md.num_rows);
    const bool ok = appendRowGroup(
        m_file, rg, md.num_rows, md.num_rows, cols, timeColumn, recipe.timeUnit, t,
        m_chunk, error);
    // The decoded rows are copies: the file read is not kept in memory
    file->release(0, file->data.size());
    if(!ok)
      return {};
    return t.finish(recipe.rate, error);
  }

  bool read(int64_t first, int64_t count, Table& out, QString& error) const override
  {
    if(first < 0 || count < 0 || first + count > starts.back())
    {
      error = QStringLiteral("Rows out of the file");
      return false;
    }
    prepareChunk(layout, count, out);

    // carquet's reader is not to be shared between threads
    std::lock_guard lock{m_mutex};
    int64_t row = first;
    while(row < first + count)
    {
      const auto g = std::upper_bound(starts.begin(), starts.end(), row) - starts.begin() - 1;
      const TablePtr t = cached(int(g), error);
      if(!t)
        return false;
      const int64_t from = row - starts[g];
      const int64_t n = std::min(first + count - row, t->rows - from);
      if(n <= 0)
      {
        error = QStringLiteral("The file changed since it was indexed");
        return false;
      }
      copyRows(*t, from, n, out, row - first);
      row += n;
    }
    return true;
  }

private:
  TablePtr cached(int g, QString& error) const
  {
    for(auto& c : m_cache)
      if(c.group == g && c.table)
        return c.table;
    auto t = decodeGroup(groups[g], error);
    if(!t)
      return {};
    auto& slot = m_cache[m_next];
    m_next = (m_next + 1) % std::size(m_cache);
    slot = {g, t};
    return t;
  }

  void copyRows(const Table& src, int64_t from, int64_t n, Table& out, int64_t at) const
  {
    for(std::size_t c = 0; c < layout.columns.size(); c++)
    {
      const auto& d = layout.columns[c];
      const auto& s = src.columns[c];
      switch(d.storage)
      {
        case Storage::Numeric: {
          const float* p = src.numericBlocks[s.offset].data() + from * s.width;
          std::copy_n(
              p, n * d.width, out.numericBlocks[d.offset].mut().data() + at * d.width);
          break;
        }
        case Storage::Ragged: {
          const auto& sr = src.ragged[s.offset];
          auto& dr = out.ragged[d.offset];
          auto& values = dr.values.mut();
          auto& offsets = dr.offsets.mut();
          // Rows are copied in order: the offsets before `at` are set
          for(int64_t r = 0; r < n; r++)
          {
            const auto b = sr.offsets[from + r], e = sr.offsets[from + r + 1];
            values.insert(values.end(), sr.values.begin() + b, sr.values.begin() + e);
            offsets[at + r + 1] = values.size();
          }
          break;
        }
        case Storage::Generic: {
          const auto& sg = src.generic[s.offset];
          std::copy_n(
              sg.begin() + from, n, out.generic[d.offset].mut().begin() + at);
          break;
        }
      }
    }
  }

  struct Cached
  {
    int group{-1};
    TablePtr table;
  };
  mutable std::mutex m_mutex;
  mutable ParquetFile m_file;
  mutable ColumnChunk m_chunk;
  mutable Cached m_cache[2];
  mutable std::size_t m_next{};
};

//! Two row groups decoded alike: same storage and width for each column.
bool sameLayout(const Table& a, const Table& b) noexcept
{
  if(a.columns.size() != b.columns.size())
    return false;
  for(std::size_t i = 0; i < a.columns.size(); i++)
    if(a.columns[i].storage != b.columns[i].storage
       || a.columns[i].width != b.columns[i].width)
      return false;
  return true;
}

StreamPtr openParquetStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error)
{
  auto src = std::make_shared<ParquetRowSource>();
  src->file = std::make_unique<detail::MappedFile>(path);
  if(!src->file->ok)
  {
    error = src->file->error;
    return {};
  }
  if(!src->init(error))
    return {};
  ParquetFile f;
  if(!f.open(src->file->data, error))
    return {};
  const int tc = recipe.timeColumn;
  if(!checkTimeColumn(f, tc, error))
    return {};
  src->cols = detail::selectedColumns(recipe, int(f.leaves.size()));
  src->timeColumn = tc;
  src->recipe = recipe;

  const int64_t total = carquet_reader_num_rows(f.reader);
  const int64_t limit
      = recipe.maxRows >= 0 ? recipe.maxRows : std::numeric_limits<int64_t>::max();
  const int32_t groups = carquet_reader_num_row_groups(f.reader);

  auto s = std::make_shared<Stream>();
  std::optional<StreamStats> stats;
  std::vector<int64_t> times;
  if(tc >= 0 && total > 0)
    times.reserve(std::min(total, limit));
  std::vector<uint8_t> floats;

  int64_t rows = 0;
  progress.set(0, total);
  for(int32_t rg = 0; rg < groups && rows < limit; rg++)
  {
    if(progress.cancelled())
    {
      error = QStringLiteral("Cancelled");
      return {};
    }
    auto t = src->decodeGroup(rg, error);
    if(!t)
      return {};
    if(t->rows <= 0)
      continue;
    if(recipe.maxRows >= 0 && rows + t->rows > limit)
    {
      // As read() does: the first rows of the file, before they are sorted
      error = QStringLiteral("A row limit within a row group cannot be streamed");
      return {};
    }

    if(!stats)
    {
      s->schema.columns = t->columns;
      s->schema.rate = t->rate;
      floats.assign(t->columns.size(), 0);
      stats.emplace(s->schema.columns);
    }
    else if(!sameLayout(s->schema, *t))
    {
      error = QStringLiteral("The row groups of the file hold their columns differently");
      return {};
    }
    for(std::size_t c = 0; c < t->columns.size(); c++)
    {
      const auto ty = t->columns[c].type;
      auto& sc = s->schema.columns[c];
      if(ty == ossia::val_type::FLOAT && sc.storage == Storage::Numeric)
        floats[c] = 1;
      else if(sc.storage == Storage::Generic && ty != sc.type)
        sc.type = ossia::val_type::NONE;
    }
    if(tc >= 0)
    {
      if(!times.empty() && t->time.front() < times.back())
      {
        error = QStringLiteral("The rows are not in time order");
        return {};
      }
      times.insert(times.end(), t->time.begin(), t->time.end());
    }
    stats->add(*t);
    src->groups.push_back(rg);
    src->starts.push_back(rows);
    rows += t->rows;
    progress.set(rows, total);
  }
  src->starts.push_back(rows);

  auto& schema = s->schema;
  schema.rows = rows;
  if(stats)
  {
    for(std::size_t c = 0; c < schema.columns.size(); c++)
      if(floats[c] && schema.columns[c].type == ossia::val_type::INT)
        schema.columns[c].type = ossia::val_type::FLOAT;
    stats->finish(schema.columns, s->overview);
  }
  if(tc >= 0)
    schema.time = std::move(times);
  src->layout.columns = schema.columns;
  src->layout.rate = schema.rate;
  s->source = std::move(src);
  progress.set(total, total);
  return s;
}

QString cannotReadParquet(const QString& path)
{
  return QObject::tr("Cannot read %1").arg(path);
}

//! The time of a statistics bound of the time column.
std::optional<int64_t>
statisticTime(const ParquetLeaf& l, const void* v, int32_t size, TimeUnit unit) noexcept
{
  if(!v || size != elementSize(l))
    return std::nullopt;
  const auto* p = static_cast<const uint8_t*>(v);
  if(l.plan.kind == ColumnPlan::Time)
  {
    auto raw = integerAt(l, p, 0);
    int64_t ns{};
    if(!raw || detail::mul_overflow(*raw, l.plan.nsPerUnit, &ns))
      return std::nullopt;
    return ns;
  }
  if(l.plan.kind == ColumnPlan::Number)
  {
    if(l.plan.integral)
    {
      auto raw = integerAt(l, p, 0);
      return raw ? toNanoseconds(*raw, unit) : std::nullopt;
    }
    return toNanoseconds(numberAt(l, p, 0), unit);
  }
  return std::nullopt;
}
}

QString ParquetReader::format() const noexcept
{
  return QStringLiteral("parquet");
}

QSet<QString> ParquetReader::extensions() const noexcept
{
  return {QStringLiteral("parquet"), QStringLiteral("pq")};
}

std::optional<Probe> ParquetReader::probe(const QString& path, QString& error) const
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
    auto t = readParquet(f.data, r, progress, error, &plans);
    if(!t)
      return std::nullopt;
    return detail::probeColumnar(*t, plans, format());
  }
  catch(...)
  {
    error = cannotReadParquet(path);
  }
  return std::nullopt;
}

std::optional<int64_t>
ParquetReader::timeSpan(const QString& path, const Recipe& recipe) const
{
  if(recipe.timeColumn < 0)
    return std::nullopt;
  try
  {
    detail::MappedFile mf{path};
    if(!mf.ok)
      return std::nullopt;
    ParquetFile f;
    QString error;
    if(!f.open(mf.data, error))
      return std::nullopt;
    const int tc = recipe.timeColumn;
    if(tc >= int(f.leaves.size()) || !canHoldTimes(f.leaves[tc]))
      return std::nullopt;
    if(recipe.maxRows >= 0)
      return Reader::timeSpan(path, recipe);
    const auto& leaf = f.leaves[tc];

    std::optional<int64_t> lo, hi;
    auto add = [&](int64_t t) {
      lo = lo ? std::min(*lo, t) : t;
      hi = hi ? std::max(*hi, t) : t;
    };

    // Statistics of every row group, when they all have them
    const int32_t groups = carquet_reader_num_row_groups(f.reader);
    bool complete = groups > 0;
    for(int32_t rg = 0; rg < groups && complete; rg++)
    {
      carquet_column_statistics_t st{};
      if(carquet_reader_column_statistics(f.reader, rg, tc, &st) != CARQUET_OK
         || !st.has_min_max)
      {
        complete = false;
        break;
      }
      auto a = statisticTime(leaf, st.min_value, st.min_value_size, recipe.timeUnit);
      auto b = statisticTime(leaf, st.max_value, st.max_value_size, recipe.timeUnit);
      if(!a || !b)
      {
        complete = false;
        break;
      }
      add(*a);
      add(*b);
    }

    if(!complete)
    {
      // The times of every row group: the rows need not be in time order
      lo.reset();
      hi.reset();
      if(carquet_reader_num_rows(f.reader) > detail::spanScanRows)
        return std::nullopt;
      ColumnChunk chunk;
      std::vector<int64_t> time;
      std::vector<uint8_t> missing;
      for(int32_t rg = 0; rg < groups; rg++)
      {
        carquet_row_group_metadata_t md{};
        if(carquet_reader_row_group_metadata(f.reader, rg, &md) != CARQUET_OK
           || !chunk.read(f, rg, tc, md.num_rows, md.num_rows, error))
          return std::nullopt;
        time.clear();
        missing.clear();
        appendTimes(leaf, chunk, md.num_rows, recipe.timeUnit, time, missing);
        for(std::size_t i = 0; i < time.size(); i++)
          if(!missing[i])
            add(time[i]);
      }
    }
    if(!lo)
      return std::nullopt;
    return detail::spanBetween(*lo, *hi);
  }
  catch(...)
  {
  }
  return std::nullopt;
}

TablePtr ParquetReader::read(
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
    return readParquet(f.data, recipe, progress, error, nullptr);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read %1").arg(path);
  }
  catch(...)
  {
    error = cannotReadParquet(path);
  }
  return {};
}

int64_t ParquetReader::memoryEstimate(const QString& path, const Recipe& recipe) const
{
  try
  {
    detail::MappedFile mf{path};
    if(!mf.ok)
      return 0;
    ParquetFile f;
    QString error;
    if(!f.open(mf.data, error))
      return int64_t(mf.data.size());
    int64_t rows = carquet_reader_num_rows(f.reader);
    if(recipe.maxRows >= 0)
      rows = std::min(rows, recipe.maxRows);
    const auto cols = detail::selectedColumns(recipe, int(f.leaves.size()));
    std::vector<ColumnPlan> plans;
    plans.reserve(f.leaves.size());
    for(const auto& l : f.leaves)
      plans.push_back(l.plan);
    // Lists and text: their contents, as the row groups store them
    // uncompressed
    int64_t variable = 0;
    const int32_t groups = carquet_reader_num_row_groups(f.reader);
    for(int c : cols)
    {
      if(!f.leaves[c].supported || !detail::variableSize(plans[c]))
        continue;
      for(int32_t rg = 0; rg < groups; rg++)
      {
        carquet_column_chunk_metadata_t md{};
        if(carquet_reader_column_chunk_metadata(f.reader, rg, c, &md) == CARQUET_OK
           && md.total_uncompressed_size > 0)
          variable = md.total_uncompressed_size
                             > std::numeric_limits<int64_t>::max() - variable
                         ? std::numeric_limits<int64_t>::max()
                         : variable + md.total_uncompressed_size;
      }
    }
    return detail::columnarEstimate(plans, cols, rows, recipe.timeColumn >= 0, variable);
  }
  catch(...)
  {
  }
  return 0;
}

StreamPtr ParquetReader::openStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  try
  {
    return openParquetStream(path, recipe, progress, error);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to index %1").arg(path);
  }
  catch(...)
  {
    error = cannotReadParquet(path);
  }
  return {};
}

TablePtr ParquetReader::readData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  try
  {
    return readParquet(data, recipe, progress, error, nullptr);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read the Parquet data");
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the Parquet data");
  }
  return {};
}
}
