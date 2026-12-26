#include "ParquetReader.hpp"

#include <Dataset/Readers/Columnar.hpp>
#include <Dataset/Readers/MappedFile.hpp>

#include <carquet/carquet.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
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
  //! Opened by openFile(): read by ranges, with checked reads
  FILE* stream{};

  ParquetFile() = default;
  ParquetFile(const ParquetFile&) = delete;
  ParquetFile& operator=(const ParquetFile&) = delete;
  ~ParquetFile()
  {
    carquet_reader_close(reader);
    if(stream)
      std::fclose(stream);
  }

  static carquet_reader_options_t options() noexcept
  {
    carquet_reader_options_t o;
    carquet_reader_options_init(&o);
    o.num_threads = 1;
    o.use_mmap = false;
    o.verify_checksums = true;
    return o;
  }

  bool open(std::string_view data, QString& error)
  {
    if(data.size() < 12 || !data.starts_with("PAR1") || !data.ends_with("PAR1"))
    {
      error = QObject::tr("Not a Parquet file");
      return false;
    }
    const auto o = options();
    carquet_error_t err = CARQUET_ERROR_INIT;
    reader = carquet_reader_open_buffer(data.data(), data.size(), &o, &err);
    if(!reader)
    {
      error = parquetError("cannot open the file", err);
      return false;
    }
    return describeColumns(error);
  }

  //! The file read with positional reads rather than mapped: a file played
  //! from for a long time can be truncated meanwhile, which a read reports.
  bool openFile(const QString& path, QString& error)
  {
#if defined(_WIN32)
    stream = _wfopen(reinterpret_cast<const wchar_t*>(path.utf16()), L"rb");
#else
    stream = std::fopen(QFile::encodeName(path).constData(), "rb");
#endif
    if(!stream)
    {
      error = QObject::tr("Cannot open %1").arg(path);
      return false;
    }
    char magic[4]{};
    if(std::fread(magic, 1, 4, stream) != 4 || std::memcmp(magic, "PAR1", 4) != 0
       || std::fseek(stream, 0, SEEK_SET) != 0)
    {
      error = QObject::tr("Not a Parquet file");
      return false;
    }
    const auto o = options();
    carquet_error_t err = CARQUET_ERROR_INIT;
    reader = carquet_reader_open_file(stream, &o, &err);
    if(!reader)
    {
      error = parquetError("cannot open the file", err);
      return false;
    }
    return describeColumns(error);
  }

  bool describeColumns(QString& error)
  {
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

  //! @p entries of @p l decoded, with their levels: refused past
  //! tableLimit(), with what the file says and the limit.
  static bool fitsBudget(
      const ParquetLeaf& l, int64_t entries, int col, int rg, QString& error)
  {
    const int64_t perEntry
        = int64_t(elementSize(l)) + int64_t(sizeof(int16_t)) * (l.maxRep > 0 ? 2 : 1);
    const int64_t limit = detail::tableLimit();
    int64_t bytes{};
    if(!detail::mul_overflow(std::max<int64_t>(entries, 0), perEntry, &bytes)
       && bytes <= limit)
      return true;
    error = QObject::tr(
                "Parquet: column %1 of row group %2 says it holds %3 values, %4 bytes "
                "once decoded, past the memory budget of %5 bytes (Settings > Data)")
                .arg(col)
                .arg(rg)
                .arg(entries)
                .arg(double(entries) * double(perEntry), 0, 'f', 0)
                .arg(limit);
    return false;
  }

  //! Opens the reader of column @p col of row group @p rg, of @p rows rows,
  //! once its metadata is checked: @p n, its entries.
  bool open(ParquetFile& f, int rg, int col, int64_t rows, int64_t& n, QString& error)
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

    n = l.maxRep > 0 ? md.num_values : rows;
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
    return true;
  }

  //! The rows of a window of a column without lists: what its buffers hold
  //! at most, whatever the row group says it has, and no more than half of
  //! @p room
  static int64_t windowRows(const ParquetLeaf& l, int64_t room) noexcept
  {
    constexpr int64_t windowBytes = int64_t(4) << 20;
    const int64_t perRow = int64_t(elementSize(l)) + int64_t(sizeof(int16_t));
    return std::max<int64_t>(
        1, std::min(windowBytes, room / 2) / std::max<int64_t>(perRow, 1));
  }

  //! The next @p count entries of the open reader of a column without lists,
  //! one per row, from the start of the buffers.
  bool readNext(const ParquetLeaf& l, int64_t count, QString& error)
  {
    const auto es = std::size_t(elementSize(l));
    const auto e = std::size_t(count);
    if(vals.size() < e * es)
      vals.resize(e * es);
    if(defs.size() < e)
      defs.resize(e);
    int64_t got = 0, dense = 0;
    while(got < count)
    {
      carquet_error_t err = CARQUET_ERROR_INIT;
      const int64_t m = carquet_column_read_batch_ex(
          reader.get(), vals.data() + dense * es, count - got, defs.data() + got, nullptr,
          &err);
      if(m < 0 || err.code != CARQUET_OK || m > count - got)
      {
        error = parquetError("cannot decode a column", err);
        return false;
      }
      if(m == 0)
        break;
      if(l.maxDef > 0)
        dense += std::count(defs.data() + got, defs.data() + got + m, l.maxDef);
      else
      {
        std::fill_n(defs.data() + got, m, int16_t(0));
        dense += m;
      }
      got += m;
    }
    entries = got;
    if(got != count)
    {
      error = QObject::tr("Parquet: a column is short");
      return false;
    }
    return true;
  }

  //! The entries of the first @p want rows of the @p rows of the chunk: a
  //! probe decodes no more than it shows.
  bool read(
      ParquetFile& f, int rg, int col, int64_t rows, int64_t want, QString& error)
  {
    const auto& l = f.leaves[col];
    int64_t n{};
    if(!open(f, rg, col, rows, n, error))
      return false;
    const auto es = std::size_t(elementSize(l));
    carquet_error_t err = CARQUET_ERROR_INIT;

    // Flat: one entry per row, the rows wanted only. Lists: read by steps
    // until the row after the last one wanted starts. The buffers hold what
    // is decoded, not the whole chunk: a probe of 64 rows of a row group of
    // millions allocates for 64.
    const bool partial = want < rows;
    const bool steps = partial && l.maxRep > 0;
    const int64_t target = l.maxRep == 0 ? std::min(n, std::max<int64_t>(want, 0)) : n;
    // A list's entries are the file's to say, also for a probe of one row,
    // past what the rows count: before any buffer is sized for them
    if(l.maxRep > 0 && !fitsBudget(l, target, col, rg, error))
      return false;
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
        case CARQUET_PHYSICAL_INT64: {
          const auto base = col.flat.size();
          if(l.phys == CARQUET_PHYSICAL_INT32)
            appendDense<int32_t>(l, c, take, col.flat, col.wide);
          else
            appendDense<int64_t>(l, c, take, col.flat, col.wide);
          // Integers float32 does not hold, not scaled: exactly too. The
          // values of the present rows, in order.
          if(l.scale == 1. && l.plan.integral)
          {
            std::vector<int64_t> ints(std::size_t(std::max<int64_t>(take, 0)));
            int64_t k = 0;
            for(int64_t i = 0; i < take; i++)
            {
              std::optional<int64_t> v;
              if(c.defs[i] == l.maxDef)
                v = integerAt(l, vals, k++);
              ints[i] = v ? *v : missingInteger;
            }
            ColumnarTable::keepExact(
                col, base, take, [&ints](int64_t i) { return ints[i]; });
          }
          return;
        }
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
        {
          // A dictionary's text is made again in each row that has it
          const auto text = textAt(vals, k++);
          col.gen.emplace_back(
              col.charge(int64_t(text.size())) ? ossia::value{std::string(text)}
                                               : ossia::value{});
        }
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
    {
      const auto text = present ? textAt(vals, k) : std::string_view{};
      list.push_back(
          present && col.charge(int64_t(sizeof(ossia::value) + text.size()))
              ? ossia::value{std::string(text)}
              : ossia::value{});
    }
    k += present;
  }
  if(rows > 0)
    endRow();
  return rows;
}

void appendTimes(
    const ParquetLeaf& l, const ColumnChunk& c, int64_t take, TimeFormat unit,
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
    int tc, TimeFormat unit, ColumnarTable& table, ColumnChunk& chunk, QString& error)
{
  // What the rows add to the table, before any is decoded
  if(int64_t bytes{};
     detail::mul_overflow(take, table.rowBytes(), &bytes) || bytes > table.budget().room())
  {
    error = QObject::tr(
                "Parquet: row group %1 of %2 rows takes more than %3 bytes once read, "
                "past the memory budget of %4 bytes (Settings > Data)")
                .arg(rg)
                .arg(take)
                .arg(double(take) * double(table.rowBytes()), 0, 'f', 0)
                .arg(table.budget().limit());
    return false;
  }
  // A column without lists, a window of rows at a time: its buffers hold
  // one window, counted with the table while they do
  const auto windows = [&](int col, auto&& append) {
    const auto& l = f.leaves[col];
    int64_t n{};
    if(!chunk.open(f, rg, col, rows, n, error))
      return false;
    const int64_t step = ColumnChunk::windowRows(l, table.budget().room());
    const int64_t scratch = step * (int64_t(elementSize(l)) + int64_t(sizeof(int16_t)));
    if(!table.budget().charge(scratch))
      return true; // finish() says it
    bool ok = true;
    for(int64_t done = 0; done < take && !table.overBudget();)
    {
      const int64_t m = std::min(step, take - done);
      if(!(ok = chunk.readNext(l, m, error)))
        break;
      append(m);
      done += m;
      table.tally();
    }
    table.budget().release(scratch);
    return ok;
  };
  if(tc >= 0)
  {
    const auto& leaf = f.leaves[tc];
    if(leaf.maxRep == 0)
    {
      if(!windows(tc, [&](int64_t m) {
           appendTimes(leaf, chunk, m, unit, table.time(), table.timeMissing());
         }))
        return false;
    }
    else
    {
      if(!chunk.read(f, rg, tc, rows, take, error))
        return false;
      appendTimes(leaf, chunk, take, unit, table.time(), table.timeMissing());
    }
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
    if(leaf.maxRep == 0)
    {
      if(!windows(cols[k], [&](int64_t m) { appendFlat(leaf, chunk, m, col); }))
        return false;
      continue;
    }
    if(!chunk.read(f, rg, cols[k], rows, take, error))
      return false;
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
  int64_t decoded = 0;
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
    // What the lists of the row groups read so far and of this one decode
    // to, as their metadata say: past the budget before a buffer is sized
    const auto counted = [&](int c) {
      if(c < 0 || c >= std::ssize(f.leaves) || !f.leaves[c].supported
         || f.leaves[c].maxRep == 0)
        return true;
      const auto& l = f.leaves[c];
      carquet_column_chunk_metadata_t cm{};
      if(carquet_reader_column_chunk_metadata(f.reader, rg, c, &cm) != CARQUET_OK)
        return true;
      int64_t bytes{};
      const int64_t entries = cm.num_values;
      return entries >= 0 && !detail::mul_overflow(entries, int64_t(elementSize(l)), &bytes)
             && !detail::add_overflow(decoded, bytes, &decoded)
             && decoded <= detail::tableLimit();
    };
    bool fits = counted(tc);
    for(int c : cols)
      fits = fits && counted(c);
    if(!fits)
    {
      error = QObject::tr(
                  "Parquet: the lists of the row groups up to %1 say they hold more than "
                  "%2 bytes once decoded, past the memory budget of %3 bytes (Settings > "
                  "Data)")
                  .arg(rg)
                  .arg(decoded)
                  .arg(detail::tableLimit());
      return {};
    }
    if(!appendRowGroup(
           f, rg, md.num_rows, take, cols, tc, TimeFormat::of(recipe), table, chunk, error))
      return {};
    if(table.overBudget())
      break;
    progress.set(table.rows(), total);
  }

  if(plansOut)
  {
    plansOut->clear();
    plansOut->reserve(f.leaves.size());
    for(const auto& l : f.leaves)
      plansOut->push_back(l.plan);
  }
  table.setOrder(recipe.order);
  return table.finish(recipe.rate, error);
}

std::optional<int64_t>
statisticTime(const ParquetLeaf& l, const void* v, int32_t size, TimeFormat unit) noexcept;

//! A streamed Parquet file: its row groups are its blocks.
class ParquetRowSource final : public BlockRowSource
{
public:
  std::vector<int> cols;
  int timeColumn{-1};
  Recipe recipe;

  bool init(const QString& path, QString& error) { return m_file.openFile(path, error); }
  const ParquetFile& parquet() const noexcept { return m_file; }

  //! A range of the rows of a row group: what a block is
  struct Part
  {
    int32_t group{};
    int64_t first{};
    int64_t count{};
  };
  //! The row groups in ranges of rows that the memory budget holds a few of,
  //! when every column read is without lists: a row group of millions of
  //! rows is not decoded whole. A row group with lists is one block.
  bool split(QString& error)
  {
    const int64_t row = std::max<int64_t>(emptyTable(m_file, cols, timeColumn).rowBytes(), 1);
    const int64_t most = m_flat ? std::max<int64_t>(1, detail::tableLimit() / (4 * row))
                                : std::numeric_limits<int64_t>::max();
    const int32_t groups = carquet_reader_num_row_groups(m_file.reader);
    for(int32_t rg = 0; rg < groups; rg++)
    {
      carquet_row_group_metadata_t md{};
      if(carquet_reader_row_group_metadata(m_file.reader, rg, &md) != CARQUET_OK
         || md.num_rows < 0)
      {
        error = QObject::tr("Parquet: invalid row group %1").arg(rg);
        return false;
      }
      for(int64_t first = 0; first < md.num_rows; first += most)
        parts.push_back({rg, first, std::min(most, md.num_rows - first)});
      if(md.num_rows == 0)
        parts.push_back({rg, 0, 0});
    }
    return true;
  }
  std::vector<Part> parts;

protected:
  //! Block @p p: its row group decoded as read() decodes it, or a range of
  //! it as decodeRange() decodes one
  TablePtr decodeBlock(int64_t p, QString& error) const override
  {
    const auto& part = parts[p];
    const int64_t rg = part.group;
    carquet_row_group_metadata_t md{};
    if(carquet_reader_row_group_metadata(m_file.reader, int32_t(rg), &md) != CARQUET_OK
       || md.num_rows < 0)
    {
      error = QObject::tr("Parquet: invalid row group %1").arg(rg);
      return {};
    }
    if(std::size_t(p) >= m_inFileOrder.size())
      m_inFileOrder.resize(std::size_t(p) + 1);
    if(part.first > 0 || part.count < md.num_rows)
    {
      bool sorted{};
      auto table = rows(rg, part.first, part.count, sorted, error);
      m_inFileOrder[p] = table && sorted && table->rows == part.count;
      return table;
    }
    ColumnarTable t = emptyTable(m_file, cols, timeColumn);
    t.reserve(md.num_rows);
    if(!appendRowGroup(
           m_file, int32_t(rg), md.num_rows, md.num_rows, cols, timeColumn,
           TimeFormat::of(recipe), t, m_chunk, error))
      return {};
    // A range of the rows of the file is the same range of the block only
    // when finishing it moves and leaves out none: sorted, every time read
    const bool sorted = recipe.order != RowOrder::Sorted
                        || std::is_sorted(t.time().begin(), t.time().end());
    t.setOrder(recipe.order);
    t.setPart(true);
    auto table = t.finish(recipe.rate, error);
    m_inFileOrder[p] = table && sorted && table->rows == md.num_rows;
    return table;
  }

  //! Rows [from, from + count) of row group @p rg, decoded alone: a chunk of
  //! a row group of a million rows costs its own rows. The column readers stay
  //! where the range ends, for the next one; elsewhere they skip to it by page
  //! headers. Not for columns of lists, whose rows are not their entries.
  TablePtr decodeRange(int64_t p, int64_t from, int64_t count, QString& error) const override
  {
    if(!m_flat || std::size_t(p) >= m_inFileOrder.size() || !m_inFileOrder[p])
      return {};
    bool sorted{};
    return rows(parts[p].group, parts[p].first + from, count, sorted, error);
  }

private:
  //! Rows [from, from + count) of row group @p rg, decoded alone, @p sorted
  //! when they are in time order
  TablePtr rows(int64_t rg, int64_t from, int64_t count, bool& sorted, QString& error) const
  {
    carquet_row_group_metadata_t md{};
    if(carquet_reader_row_group_metadata(m_file.reader, int32_t(rg), &md) != CARQUET_OK
       || md.num_rows < from + count)
    {
      error = QObject::tr("Parquet: invalid row group %1").arg(rg);
      return {};
    }

    // The time column, then the columns read
    auto& cur = m_cursor;
    const std::size_t first = timeColumn >= 0 ? 1 : 0;
    cur.chunks.resize(first + cols.size());
    const auto leafOf = [&](std::size_t k) -> const ParquetLeaf& {
      return m_file.leaves[k < first ? timeColumn : cols[k - first]];
    };
    const bool follows = cur.rg == rg && cur.next == from;
    // Until this range is read: an error leaves the readers anywhere
    cur.rg = -1;
    if(!follows)
    {
      for(std::size_t k = 0; k < cur.chunks.size(); k++)
      {
        const int col = k < first ? timeColumn : cols[k - first];
        if(!m_file.leaves[col].supported)
          continue;
        int64_t n{};
        auto& c = cur.chunks[k];
        if(!c.open(m_file, int32_t(rg), col, md.num_rows, n, error))
          return {};
        if(from > 0 && carquet_column_skip(c.reader.get(), from) != from)
        {
          error = QObject::tr("Parquet: column %1 of row group %2 is short")
                      .arg(col)
                      .arg(rg);
          return {};
        }
      }
    }

    ColumnarTable t = emptyTable(m_file, cols, timeColumn);
    t.reserve(count);
    if(first)
    {
      if(!cur.chunks[0].readNext(leafOf(0), count, error))
        return {};
      appendTimes(
          leafOf(0), cur.chunks[0], count, TimeFormat::of(recipe), t.time(),
          t.timeMissing());
    }
    for(std::size_t k = 0; k < cols.size(); k++)
    {
      const auto& leaf = leafOf(first + k);
      auto& col = t.column(k);
      if(!leaf.supported)
      {
        if(col.info.storage == Storage::Ragged)
          col.offsets.insert(col.offsets.end(), std::size_t(count), col.offsets.back());
        else
          col.gen.resize(col.gen.size() + std::size_t(count));
        continue;
      }
      auto& c = cur.chunks[first + k];
      if(!c.readNext(leaf, count, error))
        return {};
      appendFlat(leaf, c, count, col);
    }
    t.endBatch(count);
    cur.rg = rg;
    cur.next = from + count;
    sorted = recipe.order != RowOrder::Sorted
             || std::is_sorted(t.time().begin(), t.time().end());
    t.setOrder(recipe.order);
    t.setPart(true);
    return t.finish(recipe.rate, error);
  }

  // carquet's reader is not to be shared between threads: used under the
  // lock of the source
  mutable ParquetFile m_file;
  mutable ColumnChunk m_chunk;

  //! Every column read, the time included, has a row per entry
  bool m_flat{};
  //! Per row group: decodeBlock gave its rows as they are in the file
  mutable std::vector<uint8_t> m_inFileOrder;
  //! Where the column readers of decodeRange are
  struct Cursor
  {
    int64_t rg{-1};
    int64_t next{-1};
    //! The time column first, if any, then the columns read
    std::vector<ColumnChunk> chunks;
  };
  mutable Cursor m_cursor;

public:
  void setColumns(std::vector<int> c, int tc)
  {
    cols = std::move(c);
    timeColumn = tc;
    m_flat = tc < 0 || m_file.leaves[tc].maxRep == 0;
    for(int k : cols)
      m_flat = m_flat && (m_file.leaves[k].maxRep == 0 || !m_file.leaves[k].supported);
  }
};

StreamPtr openParquetStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error)
{
  auto src = std::make_shared<ParquetRowSource>();
  if(!src->init(path, error))
    return {};
  const ParquetFile& f = src->parquet();
  const int tc = recipe.timeColumn;
  if(!checkTimeColumn(f, tc, error))
    return {};
  // By time, a row group whose times start before the latest time of those
  // before it cannot be played from the file: their statistics say so before
  // any of them is decoded, where the file has them.
  if(recipe.order == RowOrder::Sorted && tc >= 0 && recipe.maxRows < 0)
  {
    const auto& leaf = f.leaves[tc];
    std::optional<int64_t> latest;
    const int32_t groups = carquet_reader_num_row_groups(f.reader);
    for(int32_t rg = 0; rg < groups; rg++)
    {
      carquet_column_statistics_t st{};
      if(carquet_reader_column_statistics(f.reader, rg, tc, &st) != CARQUET_OK
         || !st.has_min_max)
        break;
      const auto lo = statisticTime(leaf, st.min_value, st.min_value_size, TimeFormat::of(recipe));
      const auto hi = statisticTime(leaf, st.max_value, st.max_value_size, TimeFormat::of(recipe));
      if(!lo || !hi)
        break;
      if(latest && *lo < *latest)
      {
        error = rowsNotInTimeOrder();
        return {};
      }
      latest = std::max(latest.value_or(*hi), *hi);
    }
  }
  src->setColumns(detail::selectedColumns(recipe, int(f.leaves.size())), tc);
  src->recipe = recipe;
  if(!src->split(error))
    return {};
  const int64_t blocks = std::ssize(src->parts);
  return BlockRowSource::index(
      std::move(src), blocks, recipe.maxRows, carquet_reader_num_rows(f.reader), recipe.order,
      progress, error);
}

QString cannotReadParquet(const QString& path)
{
  return QObject::tr("Cannot read %1").arg(path);
}

//! The time of a statistics bound of the time column.
std::optional<int64_t>
statisticTime(const ParquetLeaf& l, const void* v, int32_t size, TimeFormat unit) noexcept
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
    Probe p = detail::probeColumnar(*t, plans, format());
    if(ParquetFile pf; pf.open(f.data, error))
      p.rows = carquet_reader_num_rows(pf.reader);
    return p;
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
      auto a = statisticTime(leaf, st.min_value, st.min_value_size, TimeFormat::of(recipe));
      auto b = statisticTime(leaf, st.max_value, st.max_value_size, TimeFormat::of(recipe));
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
        if(carquet_reader_row_group_metadata(f.reader, rg, &md) != CARQUET_OK)
          return std::nullopt;
        const auto scan = [&](int64_t count) {
          time.clear();
          missing.clear();
          appendTimes(leaf, chunk, count, TimeFormat::of(recipe), time, missing);
          for(std::size_t i = 0; i < time.size(); i++)
            if(!missing[i])
              add(time[i]);
        };
        if(leaf.maxRep > 0)
        {
          if(!chunk.read(f, rg, tc, md.num_rows, md.num_rows, error))
            return std::nullopt;
          scan(md.num_rows);
          continue;
        }
        int64_t n{};
        if(!chunk.open(f, rg, tc, md.num_rows, n, error))
          return std::nullopt;
        const int64_t step = ColumnChunk::windowRows(leaf, detail::tableLimit());
        for(int64_t done = 0; done < md.num_rows;)
        {
          const int64_t m = std::min(step, md.num_rows - done);
          if(!chunk.readNext(leaf, m, error))
            return std::nullopt;
          scan(m);
          done += m;
        }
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
