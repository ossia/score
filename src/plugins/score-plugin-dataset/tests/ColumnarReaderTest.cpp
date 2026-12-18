// The Feather / Arrow IPC and Parquet readers on files written by pyarrow and
// polars (tests/data/columnar, made by generate.py there): every codec, the
// type of each column, nulls, the time column, and damaged files.

#include <Dataset/Reader.hpp>
#include <Dataset/Table.hpp>
#if defined(SCORE_DATASET_ARROW)
#include <Dataset/Readers/ArrowIpc.hpp>
#include <Dataset/Readers/ArrowReader.hpp>
#endif
#if defined(SCORE_DATASET_PARQUET)
#include <Dataset/Readers/ParquetReader.hpp>
#endif

#include <ossia/math/safe_math.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#if defined(__linux__)
#include <dlfcn.h>
#endif

#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace Dataset;

namespace
{
constexpr int64_t rows = 300;
// 2024-01-01T00:00:00Z
constexpr int64_t t0 = 1'704'067'200'000'000'000;

QString fixture(const char* name)
{
  return QStringLiteral(DATASET_COLUMNAR_FIXTURES "/") + QString::fromUtf8(name);
}

std::string bytesOf(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  const auto b = f.readAll();
  return std::string(b.data(), std::size_t(b.size()));
}

//! Not "isnan": libc++ 23 declares a global ::isnan(float) as well
bool isMissing(float f)
{
  return ossia::safe_isnan(f);
}

int column(const Table& t, std::string_view name)
{
  for(std::size_t i = 0; i < t.columns.size(); i++)
    if(t.columns[i].name == name)
      return int(i);
  FAIL("no column " << name);
  return -1;
}

TablePtr readWith(const Reader& reader, const QString& path, const Recipe& r)
{
  Progress p;
  QString error;
  auto t = reader.read(path, r, p, error);
  INFO(path.toStdString() << ": " << error.toStdString());
  REQUIRE(t);
  REQUIRE(t->valid());
  return t;
}

//! The rows generate.py writes, read with the time column the probe suggests
void checkTable(const Table& t, bool withStruct)
{
  REQUIRE(t.rows == rows);
  REQUIRE(std::ssize(t.time) == rows);
  CHECK(t.time[0] == t0);
  CHECK(t.time[1] == t0 + 10'000'000);
  CHECK(t.time[rows - 1] == t0 + (rows - 1) * 10'000'000);
  REQUIRE(t.columns.size() == (withStruct ? 8u : 7u));

  // Floats, a null as NaN: also past the first record batch of 128 rows
  const int x = column(t, "x");
  CHECK(t.columns[x].storage == Storage::Numeric);
  CHECK(t.columns[x].type == ossia::val_type::FLOAT);
  CHECK(t.numeric(x, 2)[0] == 1.f);
  CHECK(isMissing(t.numeric(x, 3)[0]));
  CHECK(t.numeric(x, 200)[0] == 100.f);
  CHECK(isMissing(t.numeric(x, 297)[0]));
  int64_t nulls = 0;
  for(int i = 0; i < rows; i++)
    nulls += i % 7 == 3;
  CHECK(t.columns[x].nonFinite == nulls);

  const int n = column(t, "n");
  CHECK(t.columns[n].type == ossia::val_type::INT);
  CHECK(t.value(n, 0) == ossia::value{-100});
  CHECK(t.value(n, 299) == ossia::value{199});

  // Beyond int32: emitted as floats
  const int big = column(t, "big");
  CHECK(t.columns[big].type == ossia::val_type::FLOAT);
  CHECK(t.numeric(big, 0)[0] == float(3'000'000'000));

  const int flag = column(t, "flag");
  CHECK(t.columns[flag].type == ossia::val_type::BOOL);
  CHECK(t.value(flag, 0) == ossia::value{true});
  CHECK(t.value(flag, 129) == ossia::value{false});

  // Text: generic
  const int label = column(t, "label");
  REQUIRE(t.columns[label].storage == Storage::Generic);
  CHECK(t.columns[label].type == ossia::val_type::STRING);
  CHECK(t.any(label, 0) == ossia::value{std::string("s0")});
  CHECK(t.any(label, 131) == ossia::value{std::string("s1")});
  CHECK_FALSE(t.any(label, 5).valid());

  // Fixed-size lists of 3: vec3f, a null list as NaN
  const int vec = column(t, "vec");
  REQUIRE(t.columns[vec].storage == Storage::Numeric);
  CHECK(t.columns[vec].width == 3);
  CHECK(t.columns[vec].type == ossia::val_type::VEC3F);
  CHECK(t.value(vec, 1) == ossia::value{ossia::vec3f{1.f, 1.5f, -1.f}});
  CHECK(t.value(vec, 140) == ossia::value{ossia::vec3f{140.f, 140.5f, -140.f}});
  CHECK(isMissing(t.numeric(vec, 6)[0]));
  CHECK_FALSE(t.value(vec, 6).valid());

  // Lists of any length: ragged, a null list as an empty one
  const int samples = column(t, "samples");
  REQUIRE(t.columns[samples].storage == Storage::Ragged);
  CHECK(t.columns[samples].type == ossia::val_type::LIST);
  CHECK(t.list(samples, 3).size() == 3);
  CHECK(t.list(samples, 3)[2] == 3.f);
  CHECK(t.list(samples, 1).size() == 1);
  CHECK(t.list(samples, 2).empty());
  CHECK(t.list(samples, 4).empty());
  CHECK(t.list(samples, 203).size() == 3);
  CHECK(t.list(samples, 203)[0] == 203.f);

  if(withStruct)
  {
    // Structs: maps
    const int meta = column(t, "meta");
    REQUIRE(t.columns[meta].storage == Storage::Generic);
    CHECK(t.columns[meta].type == ossia::val_type::MAP);
    ossia::value_map_type m;
    m.emplace_back("a", 130);
    m.emplace_back("b", std::string("m1"));
    CHECK(t.any(meta, 130) == ossia::value{m});
  }
}

void checkProbe(const Reader& reader, const QString& path, bool withStruct)
{
  QString error;
  auto p = reader.probe(path, error);
  INFO(path.toStdString() << ": " << error.toStdString());
  REQUIRE(p);
  CHECK(p->suggested.format == reader.format());
  REQUIRE(p->names.size() == (withStruct ? 9u : 8u));
  CHECK(p->names[0] == "time");
  CHECK(p->names[7] == "samples");
  CHECK(p->preview.size() == 64);
  CHECK(p->preview[0][0] == "2024-01-01T00:00:00Z");
  CHECK(p->preview[1][0] == "2024-01-01T00:00:00.01Z");
  CHECK(p->preview[1][1] == "0.5");
  CHECK(p->preview[3][1].empty());
  // The timestamp is the time column, in the unit of its type: no question
  CHECK(p->suggested.timeColumn == 0);
  CHECK(p->suggested.timeUnit == TimeUnit::EpochMilliseconds);
  CHECK_FALSE(p->timeUnitAmbiguous);

  checkTable(*readWith(reader, path, p->suggested), withStruct);
  CHECK(reader.timeSpan(path, p->suggested) == (rows - 1) * 10'000'000);
}

//! Truncated and bit-flipped copies: an error or a table, never a crash
template <typename Read>
void damage(const std::string& good, Read&& read)
{
  int failures = 0;
  for(std::size_t len = 0; len < good.size(); len += 1 + good.size() / 97)
  {
    QString error;
    auto t = read(std::string_view(good).substr(0, len), error);
    if(!t)
    {
      CHECK_FALSE(error.isEmpty());
      failures++;
    }
  }
  CHECK(failures > 0);

  std::string bad = good;
  for(std::size_t i = 0; i < good.size(); i += 1 + good.size() / 211)
  {
    bad[i] = char(bad[i] ^ 0x5a);
    QString error;
    auto t = read(bad, error);
    CHECK((t || !error.isEmpty()));
    if(t)
      CHECK(t->valid());
    bad[i] = good[i];
  }
}
}

#if defined(SCORE_DATASET_ARROW)
namespace
{
//! The Feather fixtures, and the codec each needs when this build lacks it.
struct FeatherFixture
{
  const char* file;
  const char* missingCodec;
};

std::vector<FeatherFixture> featherFixtures()
{
  return {
      {"table_uncompressed.feather", nullptr},
      {"table_lz4.feather", detail::arrowHasLZ4() ? nullptr : "LZ4"},
      {"table_zstd.feather", detail::arrowHasZstd() ? nullptr : "ZSTD"},
      {"table.arrows", nullptr}};
}
}

TEST_CASE("Feather files of every codec, and the stream format", "[dataset][arrow]")
{
  ArrowReader reader;
  CHECK(reader.extensions().contains("feather"));
  CHECK(reader.extensions().contains("arrows"));
  for(const auto& [f, missingCodec] : featherFixtures())
  {
    DYNAMIC_SECTION(f)
    {
      if(!missingCodec)
      {
        checkProbe(reader, fixture(f), true);
      }
      else
      {
        // A codec this build does not have: refused, and named
        const QString expected
            = QStringLiteral(
                  "The file is compressed with %1, which this build of score "
                  "cannot decompress")
                  .arg(QLatin1String(missingCodec));
        QString error;
        CHECK_FALSE(reader.probe(fixture(f), error));
        CHECK(error == expected);
        Progress p;
        error.clear();
        CHECK_FALSE(reader.read(fixture(f), {}, p, error));
        CHECK(error == expected);
      }
    }
  }
}

TEST_CASE("Feather recipe: columns, maximum rows, numbers as the time", "[dataset][arrow]")
{
  ArrowReader reader;
  const auto path = fixture(
      detail::arrowHasZstd() ? "table_zstd.feather" : "table_uncompressed.feather");

  Recipe r;
  r.format = "arrow";
  r.columns = {1, 6};
  r.maxRows = 10;
  r.rate = 50.;
  auto t = readWith(reader, path, r);
  CHECK(t->rows == 10);
  CHECK(t->time.empty());
  CHECK(t->rate == 50.);
  REQUIRE(t->columns.size() == 2);
  CHECK(t->columns[0].name == "x");
  CHECK(t->columns[1].name == "vec");

  // "n" as the time, in seconds: -100 s, -99 s, ...
  r = {};
  r.timeColumn = 2;
  r.timeUnit = TimeUnit::Seconds;
  t = readWith(reader, path, r);
  REQUIRE(t->time.size() == rows);
  CHECK(t->time[0] == -100'000'000'000);
  CHECK(t->time[1] == -99'000'000'000);
  CHECK(t->columns.size() == 8);

  // Text cannot be read as numbers of seconds: no row has a time
  r.timeColumn = 5;
  Progress p;
  QString error;
  CHECK_FALSE(reader.read(path, r, p, error));
  CHECK_FALSE(error.isEmpty());
}

TEST_CASE("Feather: dictionary-encoded text", "[dataset][arrow]")
{
  ArrowReader reader;
  Recipe r;
  auto t = readWith(reader, fixture("dictionary.feather"), r);
  REQUIRE(t->rows == 6);
  const int kind = column(*t, "kind");
  CHECK(t->columns[kind].type == ossia::val_type::STRING);
  CHECK(t->any(kind, 0) == ossia::value{std::string("a")});
  CHECK(t->any(kind, 4) == ossia::value{std::string("c")});
  CHECK_FALSE(t->any(kind, 3).valid());
}

TEST_CASE("Feather: reading stops when cancelled", "[dataset][arrow]")
{
  ArrowReader reader;
  Progress p;
  p.cancel = true;
  QString error;
  CHECK_FALSE(reader.read(
      fixture(
          detail::arrowHasLZ4() ? "table_lz4.feather" : "table_uncompressed.feather"),
      {}, p, error));
  CHECK(error == "Cancelled");
}

TEST_CASE("Feather: damaged and foreign files", "[dataset][arrow]")
{
  auto read = [](std::string_view data, QString& error) {
    Progress p;
    Recipe r;
    r.timeColumn = 0;
    return ArrowReader::readData(data, r, p, error);
  };
  for(const auto& [f, missingCodec] : featherFixtures())
  {
    if(missingCodec)
      continue;
    DYNAMIC_SECTION(f)
    {
      damage(bytesOf(fixture(f)), read);
    }
  }

  QString error;
  CHECK_FALSE(read("time,x\n0,1\n", error));
  CHECK_FALSE(error.isEmpty());
  error.clear();
  CHECK_FALSE(read(std::string_view("FEA1\0\0\0\0\0\0\0\0", 12), error));
  CHECK(error.contains("Feather version 1"));

  ArrowReader reader;
  error.clear();
  CHECK_FALSE(reader.probe(fixture("does-not-exist.feather"), error));
  CHECK_FALSE(error.isEmpty());
}
#endif

#if defined(SCORE_DATASET_PARQUET)
TEST_CASE("Parquet files of every codec, from pyarrow and polars", "[dataset][parquet]")
{
  ParquetReader reader;
  CHECK(reader.extensions().contains("parquet"));
  CHECK(reader.extensions().contains("pq"));
  for(const char* f :
      {"pyarrow_none.parquet", "pyarrow_snappy.parquet", "pyarrow_zstd.parquet",
       "pyarrow_gzip.parquet", "pyarrow_lz4.parquet", "polars_uncompressed.parquet",
       "polars_snappy.parquet", "polars_zstd.parquet", "polars_gzip.parquet",
       "polars_lz4.parquet"})
  {
    DYNAMIC_SECTION(f)
    {
      checkProbe(reader, fixture(f), false);
    }
  }
}

TEST_CASE("Parquet recipe: columns, maximum rows, numbers as the time", "[dataset][parquet]")
{
  ParquetReader reader;
  const auto path = fixture("pyarrow_zstd.parquet");

  // Past the first row group of 128 rows
  Recipe r;
  r.format = "parquet";
  r.columns = {1, 7};
  r.maxRows = 150;
  auto t = readWith(reader, path, r);
  CHECK(t->rows == 150);
  CHECK(t->time.empty());
  REQUIRE(t->columns.size() == 2);
  CHECK(t->columns[0].name == "x");
  CHECK(t->columns[1].name == "samples");
  CHECK(t->list(1, 143).size() == 3);
  CHECK(t->list(1, 143)[1] == 143.f);

  // "n" as the time, in milliseconds
  r = {};
  r.timeColumn = 2;
  r.timeUnit = TimeUnit::Milliseconds;
  t = readWith(reader, path, r);
  REQUIRE(t->time.size() == rows);
  CHECK(t->time[0] == -100'000'000);
  CHECK(reader.timeSpan(path, r) == 299'000'000);

  // A list cannot be the time
  r.timeColumn = 7;
  Progress p;
  QString error;
  CHECK_FALSE(reader.read(path, r, p, error));
  CHECK_FALSE(error.isEmpty());
}

TEST_CASE("Parquet: reading stops when cancelled", "[dataset][parquet]")
{
  ParquetReader reader;
  Progress p;
  p.cancel = true;
  QString error;
  CHECK_FALSE(reader.read(fixture("pyarrow_snappy.parquet"), {}, p, error));
  CHECK(error == "Cancelled");
}

TEST_CASE("Parquet: damaged and foreign files", "[dataset][parquet]")
{
  auto read = [](std::string_view data, QString& error) {
    Progress p;
    Recipe r;
    r.timeColumn = 0;
    return ParquetReader::readData(data, r, p, error);
  };
  for(const char* f : {"pyarrow_none.parquet", "pyarrow_snappy.parquet",
                       "polars_zstd.parquet", "pyarrow_gzip.parquet", "pyarrow_lz4.parquet"})
  {
    DYNAMIC_SECTION(f)
    {
      damage(bytesOf(fixture(f)), read);
    }
  }

  QString error;
  CHECK_FALSE(read("PAR1 not really PAR1", error));
  CHECK_FALSE(error.isEmpty());
  error.clear();
  CHECK_FALSE(read(bytesOf(fixture("table_lz4.feather")), error));
  CHECK(error == "Not a Parquet file");
}

// Every byte of the footer, where the schema is, damaged in turn: the
// repetition, physical and logical types and time units carquet copies from it
// can then be any number, which the reader checks before using them as enums
// (UBSan: "load of value 2438, which is not a valid value for type
// carquet_field_repetition_t").
TEST_CASE("Parquet: a damaged schema is read as numbers, not as enums", "[dataset][parquet]")
{
  auto read = [](std::string_view data, QString& error) {
    Progress p;
    Recipe r;
    r.timeColumn = 0;
    return ParquetReader::readData(data, r, p, error);
  };
  const std::string good = bytesOf(fixture("pyarrow_none.parquet"));
  int32_t footerLen{};
  std::memcpy(&footerLen, good.data() + good.size() - 8, 4);
  REQUIRE(footerLen > 0);
  REQUIRE(std::size_t(footerLen) + 12 <= good.size());

  std::string bad = good;
  int tables = 0;
  for(std::size_t i = good.size() - 8 - footerLen; i < good.size() - 8; i++)
  {
    for(char x : {char(0x5a), char(0xff)})
    {
      bad[i] = char(good[i] ^ x);
      QString error;
      auto t = read(bad, error);
      CHECK((t || !error.isEmpty()));
      if(t)
      {
        CHECK(t->valid());
        tables++;
      }
    }
    bad[i] = good[i];
  }
  // Most damage in names and statistics still reads
  CHECK(tables > 0);
}
#endif

#if defined(__linux__) && (defined(SCORE_DATASET_ARROW) || defined(SCORE_DATASET_PARQUET))
// zstd, linked statically for the Arrow and Parquet codecs, stays inside the
// plug-in: threedim's libspz exports its own copy, and two exported copies in
// one process are an ODR violation (ASan: odr-violation on
// g_ZSTD_threading_useless_symbol).
TEST_CASE("Columnar files: the plug-in does not export its zstd", "[dataset]")
{
#if defined(SCORE_DATASET_ARROW)
  const void* inPlugin = reinterpret_cast<const void*>(&detail::arrowHasZstd);
#else
  const void* inPlugin = reinterpret_cast<const void*>(&ParquetReader::readData);
#endif
  Dl_info info{};
  REQUIRE(dladdr(inPlugin, &info) != 0);
  REQUIRE(info.dli_fname);
  const std::string_view file{info.dli_fname};
  if(!file.ends_with(".so"))
    SKIP("The plug-in is linked in the executable: " << file);
  void* lib = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
  REQUIRE(lib);
  for(const char* sym : {"ZSTD_compress", "ZSTD_compressBound", "ZSTD_createCCtx",
                         "g_ZSTD_threading_useless_symbol"})
  {
    // Found, it can only be another library's: Qt may link the system's zstd
    INFO(sym);
    Dl_info where{};
    void* p = dlsym(lib, sym);
    CHECK((!p || (dladdr(p, &where) != 0 && where.dli_fname
                  && std::string_view{where.dli_fname} != file)));
  }
  dlclose(lib);
}
#endif
