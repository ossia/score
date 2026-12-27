#include <Dataset/NumberText.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Readers/JSONDataReader.hpp>
#include <Dataset/Readers/MappedFile.hpp>
#include <Dataset/Readers/NPYReader.hpp>
#include <Dataset/Table.hpp>
#include <Dataset/Stream.hpp>

#include <ossia/math/safe_math.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <ossia/detail/disable_fpe.hpp>
#include <ossia/detail/from_chars.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>

#include <charconv>
#include <chrono>
#include <cfenv>
#include <cmath>
#include <cstring>
#include <random>
#include <limits>
#include <string>

using namespace Dataset;

namespace
{
TablePtr csv(std::string_view text, const Recipe& r = {})
{
  Progress p;
  QString err;
  auto t = CSVReader::readData(text, r, p, err);
  INFO(err.toStdString());
  REQUIRE(t);
  REQUIRE(t->valid());
  return t;
}

TablePtr json(std::string_view text, const Recipe& r = {})
{
  Progress p;
  QString err;
  auto t = JSONDataReader::readData(text, r, p, err);
  INFO(err.toStdString());
  REQUIRE(t);
  REQUIRE(t->valid());
  return t;
}

float num(const Table& t, std::size_t col, int64_t row, std::size_t k = 0)
{
  REQUIRE(t.columns[col].storage == Storage::Numeric);
  return t.numeric(col, row)[k];
}

//! Not "isnan": libc++ 23 declares a global ::isnan(float) as well
bool isMissing(float f)
{
  return ossia::safe_isnan(f);
}

QString writeFile(QTemporaryDir& dir, const char* name, std::string_view bytes)
{
  const QString path = dir.filePath(QString::fromUtf8(name));
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes.data(), bytes.size()) == qint64(bytes.size()));
  return path;
}

std::string npy(std::string_view descr, std::string_view shape, std::string_view data,
                int version = 1, bool fortran = false)
{
  std::string dict = "{'descr': '" + std::string(descr) + "', 'fortran_order': "
                     + (fortran ? "True" : "False") + ", 'shape': "
                     + std::string(shape) + ", }";
  const std::size_t prefix = version == 1 ? 10 : 12;
  while((prefix + dict.size() + 1) % 64 != 0)
    dict += ' ';
  dict += '\n';

  std::string out = "\x93NUMPY";
  out += char(version);
  out += char(0);
  const uint32_t len = dict.size();
  if(version == 1)
  {
    out += char(len & 0xff);
    out += char(len >> 8);
  }
  else
  {
    out.append(reinterpret_cast<const char*>(&len), 4);
  }
  out += dict;
  out += data;
  return out;
}

template <typename T>
std::string bytes(std::initializer_list<T> v)
{
  std::string s;
  for(T t : v)
    s.append(reinterpret_cast<const char*>(&t), sizeof(T));
  return s;
}
}

TEST_CASE("CSV with a header: names, types and values", "[dataset][csv]")
{
  auto t = csv("a,b,c\n1,2.5,x\n3,4,y\n");
  REQUIRE(t->rows == 2);
  REQUIRE(t->columns.size() == 3);
  CHECK(t->columns[0].name == "a");
  CHECK(t->columns[0].type == ossia::val_type::INT);
  CHECK(t->columns[1].type == ossia::val_type::FLOAT);
  CHECK(num(*t, 0, 1) == 3.f);
  CHECK(num(*t, 1, 0) == 2.5f);
  REQUIRE(t->columns[2].storage == Storage::Generic);
  CHECK(t->columns[2].type == ossia::val_type::STRING);
  CHECK(t->any(2, 1) == ossia::value{std::string("y")});
  CHECK(t->time.empty());
  CHECK(t->numericBlocks.size() == 2);
}

TEST_CASE("A data file up to the limit is read into memory: shortened meanwhile, it is still read", "[dataset][file]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("data.csv");
  std::string contents;
  for(int i = 0; i < 100'000; i++)
    contents += std::to_string(i) + "," + std::to_string(i % 7) + "\n";
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(contents.data(), qint64(contents.size()));
  }
  CHECK(detail::defaultInMemoryFileLimit == int64_t(64) << 20);
  REQUIRE(detail::inMemoryFileLimit() == detail::defaultInMemoryFileLimit);

  {
    detail::MappedFile f{path};
    REQUIRE(f.ok);
    CHECK_FALSE(f.mapped());
    // Another program shortens it: a mapped page past the new end would fault
    QFile{path}.resize(0);
    CHECK(f.data == contents);
    f.release(0, f.data.size());
    CHECK(f.data == contents);
  }

  // Above the limit: mapped, as before
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(contents.data(), qint64(contents.size()));
  }
  detail::setInMemoryFileLimit(1024);
  {
    detail::MappedFile f{path};
    REQUIRE(f.ok);
    CHECK(f.mapped());
    CHECK(f.data == contents);
  }
  detail::setInMemoryFileLimit(detail::defaultInMemoryFileLimit);

  // Read whole, the readers give the same table
  Progress p;
  QString err;
  Recipe r;
  r.header = false;
  auto t = CSVReader{}.read(path, r, p, err);
  REQUIRE(t);
  CHECK(t->rows == 100'000);
}

TEST_CASE("CSV delimiters are detected", "[dataset][csv]")
{
  CHECK(detectDelimiter("a,b,c\n1,2,3\n") == ',');
  CHECK(detectDelimiter("a;b;c\n1,5;2,5;3\n") == ';');
  CHECK(detectDelimiter("a\tb\n1\t2\n") == '\t');
  CHECK(detectDelimiter("a|b\n1|2\n") == '|');
  CHECK(detectDelimiter("\"x,y\";b\n\"1,2\";3\n") == ';');

  SECTION("semicolons and decimal commas")
  {
    auto t = csv("x;y\n1,5;2\n-0,25;3\n");
    REQUIRE(t->columns.size() == 2);
    CHECK(num(*t, 0, 0) == 1.5f);
    CHECK(num(*t, 0, 1) == -0.25f);
    CHECK(t->columns[0].type == ossia::val_type::FLOAT);
  }
  SECTION("tabs")
  {
    auto t = csv("x\ty\n1\t2\n");
    REQUIRE(t->columns.size() == 2);
    CHECK(num(*t, 1, 0) == 2.f);
  }
  SECTION("explicit delimiter")
  {
    Recipe r;
    r.delimiter = '|';
    auto t = csv("x|y,z\n1|2,5\n", r);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[1].name == "y,z");
  }
  SECTION("columns aligned with spaces, as instruments export them")
  {
    const std::string_view text = "   time    left   right  \n"
                                  "  0.00   12.5   -3     \n"
                                  "  0.01    9.25   4.5\n"
                                  "\n"
                                  "  0.02   11 \t  5\r\n";
    CHECK(detectDelimiter(text) == ' ');
    auto t = csv(text);
    REQUIRE(t->columns.size() == 3);
    CHECK(t->columns[0].name == "time");
    CHECK(t->columns[2].name == "right");
    REQUIRE(t->rows == 3);
    CHECK(num(*t, 1, 0) == 12.5f);
    CHECK(num(*t, 2, 0) == -3.f);
    CHECK(num(*t, 1, 1) == 9.25f);
    CHECK(num(*t, 0, 2) == 0.02f);
    CHECK(num(*t, 2, 2) == 5.f);
  }
  SECTION("tabs win over spaces when both split the rows")
  {
    CHECK(detectDelimiter("0\t1.5\t2\n0.01\t1.6\t2.1\n") == '\t');
    CHECK(detectDelimiter("t\tleft foot\n0\t1\n1\t2\n") == '\t');
    CHECK(detectDelimiter("1, 2, 3\n4, 5, 6\n") == ',');
  }
  SECTION("phrases are not split on their spaces")
  {
    CHECK(detectDelimiter("name\nJohn Smith\nAda Lovelace\n") == ',');
  }
  SECTION("the space tokenizer")
  {
    CsvTokenizer tok{"  a  \"b c\"\t d  \n\n x", ' '};
    std::vector<std::string_view> f;
    REQUIRE(tok.next(f));
    REQUIRE(f.size() == 3);
    CHECK(f[0] == "a");
    CHECK(f[1] == "b c");
    CHECK(f[2] == "d");
    REQUIRE(tok.next(f));
    CHECK(f.size() == 1);
    CHECK(f[0].empty());
    REQUIRE(tok.next(f));
    REQUIRE(f.size() == 1);
    CHECK(f[0] == "x");
    CHECK_FALSE(tok.next(f));
  }
}

TEST_CASE("CSV quotes, doubled quotes, CRLF and BOM", "[dataset][csv]")
{
  const std::string_view text
      = "\xEF\xBB\xBFname,\"value\",note\r\n"
        "\"a, b\",1,\"he said \"\"hi\"\"\"\r\n"
        "\"multi\nline\",2,plain\r\n";
  auto t = csv(text);
  REQUIRE(t->rows == 2);
  REQUIRE(t->columns.size() == 3);
  CHECK(t->columns[0].name == "name");
  CHECK(t->columns[1].name == "value");
  CHECK(t->any(0, 0) == ossia::value{std::string("a, b")});
  CHECK(t->any(0, 1) == ossia::value{std::string("multi\nline")});
  CHECK(t->any(2, 0) == ossia::value{std::string("he said \"hi\"")});
  CHECK(t->any(2, 1) == ossia::value{std::string("plain")});
  CHECK(num(*t, 1, 1) == 2.f);

  SECTION("tokenizer")
  {
    CsvTokenizer tok{"a,\"b\"\"c\",\n\"x\"\r\ny", ','};
    std::vector<std::string_view> f;
    REQUIRE(tok.next(f));
    REQUIRE(f.size() == 3);
    CHECK(f[0] == "a");
    CHECK(f[1] == "b\"c");
    CHECK(f[2] == "");
    REQUIRE(tok.next(f));
    REQUIRE(f.size() == 1);
    CHECK(f[0] == "x");
    REQUIRE(tok.next(f));
    CHECK(f[0] == "y");
    CHECK(!tok.next(f));
  }
}

TEST_CASE("CSV records that are not as they should be: read, counted, the first named", "[dataset][csv]")
{
  SECTION("more fields than the columns")
  {
    // The columns are those of the first 64 records; records 72 and 74 (the
    // header is record 1) have more fields
    std::string text = "t,a,b\n";
    for(int i = 0; i < 80; i++)
      text += std::to_string(i) + ",1,2" + (i == 70 ? ",99" : i == 72 ? ",99,98" : "") + "\n";
    auto t = csv(text);
    CHECK(t->rows == 80);
    CHECK(t->columns.size() == 3);
    CHECK(t->malformed.count == 2);
    CHECK(t->malformed.first == 72);
    CHECK_FALSE(t->malformed.unterminatedQuote);
    CHECK(malformedText(t->malformed).contains("row 72"));

    // The probe reads the first records only: none of them
    QString err;
    auto p = CSVReader::probeData(text, err);
    REQUIRE(p);
    CHECK(p->malformed.count == 0);

    // The rows skipped count as records
    Recipe r;
    r.skipRows = 1;
    auto s = csv("# exported\n" + text, r);
    CHECK(s->malformed.first == 73);
  }
  SECTION("a quote never closed")
  {
    const std::string_view text = "t,a,b\n0,1,2\n1,\"open,3\n2,3,4\n";
    auto t = csv(text);
    // The rest of the file is the last cell of record 3
    CHECK(t->rows == 2);
    CHECK(t->malformed.count == 1);
    CHECK(t->malformed.first == 3);
    CHECK(t->malformed.unterminatedQuote);
    CHECK(malformedText(t->malformed).contains("unclosed quote"));
    QString err;
    auto p = CSVReader::probeData(text, err);
    REQUIRE(p);
    CHECK(p->malformed == t->malformed);
  }
  SECTION("none")
  {
    auto t = csv("t,a\n0,1\n1,\"2\"\n");
    CHECK(t->malformed.count == 0);
    CHECK(t->malformed.first == -1);
    CHECK(malformedText(t->malformed).isEmpty());
  }
}

TEST_CASE("CSV header detection and missing cells", "[dataset][csv]")
{
  SECTION("no header: detected by the probe")
  {
    QString err;
    auto p = CSVReader::probeData("1,2\n3,4\n", err);
    REQUIRE(p);
    CHECK(!p->suggested.header);
    CHECK(p->names == std::vector<std::string>{"col0", "col1"});
    CHECK(p->preview.size() == 2);
    auto t = csv("1,2\n3,4\n", p->suggested);
    REQUIRE(t->rows == 2);
    CHECK(t->columns[0].name == "col0");
    CHECK(t->columns[1].name == "col1");
    CHECK(num(*t, 0, 0) == 1.f);
  }
  SECTION("forced header off")
  {
    Recipe r;
    r.header = false;
    auto t = csv("x,y\n1,2\n", r);
    REQUIRE(t->rows == 2);
    CHECK(t->columns[0].storage == Storage::Generic);
    CHECK(t->any(0, 0) == ossia::value{std::string("x")});
    // "y" then 2: a column is demoted by itself, keeping its earlier cells
    CHECK(t->any(1, 1) == ossia::value{2});
  }
  SECTION("empty cells and markers are NaN")
  {
    auto t = csv("a,b\n1,\n,NA\n3,4\n5\n");
    REQUIRE(t->rows == 4);
    CHECK(num(*t, 0, 0) == 1.f);
    CHECK(isMissing(num(*t, 0, 1)));
    CHECK(isMissing(num(*t, 1, 0)));
    CHECK(isMissing(num(*t, 1, 1)));
    CHECK(num(*t, 1, 2) == 4.f);
    CHECK(isMissing(num(*t, 1, 3)));
    CHECK(t->columns[1].nonFinite == 3);
    CHECK(t->columns[0].nonFinite == 1);
    CHECK(t->columns[0].min == 1.f);
    CHECK(t->columns[0].max == 5.f);
    CHECK(t->columns[0].mean == 3.);
  }
  SECTION("units in the header")
  {
    auto t = csv("speed (m/s),t [ms]\n1,2\n");
    CHECK(t->columns[0].name == "speed");
    CHECK(t->columns[0].unit == "m/s");
    CHECK(t->columns[1].name == "t");
    CHECK(t->columns[1].unit == "ms");
  }
  SECTION("blank lines are skipped")
  {
    auto t = csv("a\n1\n\n2\n\n");
    CHECK(t->rows == 2);
  }
}

TEST_CASE("CSV recipe: time column, skip, selection, max rows, rate", "[dataset][csv]")
{
  const std::string_view text = "# comment\ntime,x,y,label\n0.5,1,10,a\n0,2,20,b\n1,3,30,c\n";
  Recipe r;
  r.skipRows = 1;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;
  auto t = csv(text, r);
  REQUIRE(t->rows == 3);
  REQUIRE(t->columns.size() == 3);
  CHECK(t->columns[0].name == "x");
  // Sorted by time, the cells move with their row
  REQUIRE(t->time == std::vector<int64_t>{0, 500'000'000, 1'000'000'000});
  CHECK(num(*t, 0, 0) == 2.f);
  CHECK(num(*t, 0, 1) == 1.f);
  CHECK(num(*t, 1, 1) == 10.f);
  CHECK(t->any(2, 0) == ossia::value{std::string("b")});
  CHECK(t->any(2, 1) == ossia::value{std::string("a")});

  SECTION("selection and max rows")
  {
    r.columns = {2, 0, 9};
    r.maxRows = 2;
    auto s = csv(text, r);
    REQUIRE(s->columns.size() == 1);
    CHECK(s->columns[0].name == "y");
    CHECK(s->rows == 2);
  }
  SECTION("rate")
  {
    Recipe rr;
    rr.skipRows = 1;
    rr.rate = 100.;
    auto s = csv(text, rr);
    CHECK(s->time.empty());
    CHECK(s->rate == 100.);
    CHECK(s->columns.size() == 4);
  }
  SECTION("ISO dates")
  {
    Recipe ri;
    ri.timeColumn = 0;
    ri.timeUnit = TimeUnit::Iso8601;
    auto s = csv("date,v\n2024-02-29,1\n2024-03-01T12:30:00.5+02:00,2\n", ri);
    REQUIRE(s->time.size() == 2);
    CHECK(s->time[0] == int64_t(1709164800) * 1'000'000'000);
    CHECK(s->time[1] == int64_t(1709289000500000000));
  }
  SECTION("rows without a time are dropped")
  {
    Recipe ri;
    ri.timeColumn = 0;
    auto s = csv("t,v\n1,1\nnope,2\n,3\n2,4\n", ri);
    REQUIRE(s->rows == 2);
    CHECK(num(*s, 0, 1) == 4.f);
  }
  SECTION("no row with a time is an error")
  {
    Recipe ri;
    ri.timeColumn = 1;
    Progress p;
    QString err;
    CHECK(!CSVReader::readData("t,v\n1,a\n", ri, p, err));
    CHECK(!err.isEmpty());
  }
}

TEST_CASE("CSV probe", "[dataset][csv]")
{
  QString err;
  auto p = CSVReader::probeData("timestamp;value;name\n1700000000;1,5;a\n1700000001;2;b\n", err);
  REQUIRE(p);
  CHECK(p->suggested.format == "csv");
  CHECK(p->suggested.delimiter == ';');
  CHECK(p->suggested.header);
  CHECK(p->names == std::vector<std::string>{"timestamp", "value", "name"});
  CHECK(p->types[0] == ossia::val_type::INT);
  CHECK(p->types[1] == ossia::val_type::FLOAT);
  CHECK(p->types[2] == ossia::val_type::STRING);
  REQUIRE(p->preview.size() == 2);
  CHECK(p->preview[1][2] == "b");
  CHECK(p->suggested.timeColumn == 0);
  CHECK(p->suggested.timeUnit == TimeUnit::EpochSeconds);

  SECTION("probe is bounded")
  {
    std::string big = "a,b\n";
    for(int i = 0; i < 100000; i++)
      big += std::to_string(i) + "," + std::to_string(i * 2) + "\n";
    auto pb = CSVReader::probeData(big, err);
    REQUIRE(pb);
    CHECK(pb->preview.size() == 64);
  }
  SECTION("the units of the header, for the import dialog")
  {
    auto pu = CSVReader::probeData("t (ms),speed [m/s],label\n0,1,a\n", err);
    REQUIRE(pu);
    CHECK(pu->names == std::vector<std::string>{"t", "speed", "label"});
    CHECK(pu->units == std::vector<std::string>{"ms", "m/s", ""});
  }
  SECTION("first column of dates")
  {
    auto pd = CSVReader::probeData("when,v\n2024-01-01T00:00:00Z,1\n", err);
    REQUIRE(pd);
    CHECK(pd->suggested.timeColumn == 0);
    CHECK(pd->suggested.timeUnit == TimeUnit::Iso8601);
  }
}

// RTE's eco2mix: "Date" holds the day of rows a quarter of an hour apart,
// "Date - Heure" their times; both named like a time column. The finest is
// suggested: by "Date" 96 rows would share each time.
TEST_CASE("The time column suggested is the finest of those named so", "[dataset][csv]")
{
  QString err;
  const std::string_view csv
      = "Nature;Date;Heure;Date - Heure;Consommation (MW)\n"
        "temps reel;2026-11-01;00:15;2026-11-01T00:15:00+01:00;48907\n"
        "temps reel;2026-11-01;00:30;2026-11-01T00:30:00+01:00;47887\n"
        "temps reel;2026-11-01;00:45;2026-11-01T00:45:00+01:00;47100\n";
  auto p = CSVReader::probeData(csv, err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == 3);
  CHECK(p->suggested.timeUnit == TimeUnit::Iso8601);
  // As fine: the first
  auto same = CSVReader::probeData("time,t,x\n0,0,1\n1,1,2\n", err);
  REQUIRE(same);
  CHECK(same->suggested.timeColumn == 0);
}

// Environment Canada's hourly weather: "Time (LST)" holds times of day, the
// dates are in "Date/Time (LST)". A column named like a time whose cells are
// none is not suggested: the file could not be read with it.
TEST_CASE("The time column suggested holds times", "[dataset][csv][json]")
{
  QString err;
  const std::string_view csv = "\"Station\",\"Date/Time (LST)\",\"Time (LST)\",\"Temp\"\n"
                               "\"YUL\",\"2024-01-01 00:00\",\"00:00\",\"-3.1\"\n"
                               "\"YUL\",\"2024-01-01 01:00\",\"01:00\",\"-3.4\"\n";
  auto p = CSVReader::probeData(csv, err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == 1);
  CHECK(p->suggested.timeUnit == TimeUnit::Iso8601);
  Progress progress;
  auto t = CSVReader::readData(csv, p->suggested, progress, err);
  INFO(err.toStdString());
  REQUIRE(t);
  CHECK(t->rows == 2);
  CHECK(t->time[1] - t->time[0] == 3'600'000'000'000);

  // Nothing else: no time column rather than one that is not read
  auto none = CSVReader::probeData("time,v\n00:00,1\n01:00,2\n", err);
  REQUIRE(none);
  CHECK(none->suggested.timeColumn == -1);
  REQUIRE(CSVReader::readData("time,v\n00:00,1\n01:00,2\n", none->suggested, progress, err));

  // The same in the probe of the other readers
  const std::string_view json
      = R"([{"time":"00:00","when":"2024-01-01T00:00:00Z","v":1},)"
        R"({"time":"01:00","when":"2024-01-01T01:00:00Z","v":2}])";
  Recipe all;
  all.format = "json";
  all.timeColumn = -1;
  auto jt = JSONDataReader::readData(json, all, progress, err);
  REQUIRE(jt);
  const auto jp = detail::probeFromTable(*jt, "json");
  CHECK(jp.suggested.timeColumn == 1);
  CHECK(jp.suggested.timeUnit == TimeUnit::Iso8601);
}

TEST_CASE("CSV probe: what the import dialog has to ask", "[dataset][csv]")
{
  QString err;
  // Epoch magnitudes and fractional seconds decide; whole numbers do not
  auto epoch = CSVReader::probeData("time,v\n1700000000,1\n1700000001,2\n", err);
  REQUIRE(epoch);
  CHECK_FALSE(epoch->timeUnitAmbiguous);
  auto seconds = CSVReader::probeData("time,v\n0,1\n0.5,2\n", err);
  REQUIRE(seconds);
  CHECK_FALSE(seconds->timeUnitAmbiguous);
  auto named = CSVReader::probeData("t (ms),v\n0,1\n10,2\n", err);
  REQUIRE(named);
  CHECK(named->suggested.timeUnit == TimeUnit::Milliseconds);
  CHECK_FALSE(named->timeUnitAmbiguous);
  auto ticks = CSVReader::probeData("t,v\n0,1\n10,2\n", err);
  REQUIRE(ticks);
  CHECK(ticks->suggested.timeUnit == TimeUnit::Seconds);
  CHECK(ticks->timeUnitAmbiguous);

  // A first row of text over columns of text could be data
  auto text = CSVReader::probeData("a,b\nx,y\nz,w\n", err);
  REQUIRE(text);
  CHECK(text->suggested.header);
  CHECK(text->headerAmbiguous);
  CHECK_FALSE(seconds->headerAmbiguous);
}

TEST_CASE("CSV probe with the dialog's settings", "[dataset][csv]")
{
  QString err;
  const std::string_view data = "# exported\ntime;v\n0;1,5\n1;2\n";
  Recipe hint;
  hint.delimiter = ';';
  hint.skipRows = 1;
  auto p = CSVReader::probeData(data, err, &hint);
  REQUIRE(p);
  CHECK(p->names == std::vector<std::string>{"time", "v"});
  CHECK(p->suggested.skipRows == 1);
  REQUIRE(p->preview.size() == 2);
  CHECK(p->preview[0][1] == "1,5");
  CHECK(p->suggested.timeColumn == 0);

  hint.header = false;
  auto raw = CSVReader::probeData(data, err, &hint);
  REQUIRE(raw);
  CHECK_FALSE(raw->suggested.header);
  REQUIRE(raw->preview.size() == 3);
  CHECK(raw->preview[0][0] == "time");
}

TEST_CASE("CSV time span from the ends of the file", "[dataset][csv]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  // Larger than the two windows read: the middle is never parsed
  std::string big = "x,time\n";
  for(int i = 0; i < 50000; i++)
    big += std::to_string(i % 7) + "," + std::to_string(2 + i * 0.01) + "\n";
  REQUIRE(big.size() > 4 * 64 * 1024);
  const auto path = writeFile(dir, "big.csv", big);

  CSVReader reader;
  Recipe r;
  r.timeColumn = 1;
  r.timeUnit = TimeUnit::Seconds;
  auto span = reader.timeSpan(path, r);
  REQUIRE(span);
  CHECK(std::abs(*span - int64_t(49999) * 10'000'000) < 1000);

  r.timeUnit = TimeUnit::Milliseconds;
  span = reader.timeSpan(path, r);
  REQUIRE(span);
  CHECK(std::abs(*span - int64_t(49999) * 10'000) < 10);

  r.timeColumn = -1;
  CHECK_FALSE(reader.timeSpan(path, r));

  // A small file, by the default of a reader: read whole
  const auto smallFile = writeFile(dir, "small.json", R"([{"t":1,"v":2},{"t":4,"v":3}])");
  JSONDataReader json;
  Recipe rj;
  rj.timeColumn = 0;
  span = json.timeSpan(smallFile, rj);
  REQUIRE(span);
  CHECK(*span == 3'000'000'000);
}

// The span the drop gives the box is that of the rows read: not the header,
// whose time cell can be a number, nor the rows past the limit, nor a row the
// end of the first window cuts.
TEST_CASE("CSV time span of the rows read", "[dataset][csv]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  CSVReader reader;
  const auto spanOfRead = [&](const QString& path, const Recipe& r) {
    Progress p;
    QString err;
    auto t = reader.read(path, r, p, err);
    REQUIRE(t);
    REQUIRE(!t->time.empty());
    return t->time.back() - t->time.front();
  };

  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;
  r.header = true;
  r.delimiter = ',';
  const auto smallFile = writeFile(dir, "header.csv", "1000,v\n0,1\n1,2\n2,3\n");
  CHECK(spanOfRead(smallFile, r) == 2'000'000'000);
  CHECK(reader.timeSpan(smallFile, r) == 2'000'000'000);
  r.maxRows = 2;
  CHECK(spanOfRead(smallFile, r) == 1'000'000'000);
  CHECK(reader.timeSpan(smallFile, r) == 1'000'000'000);
  r.maxRows = -1;
  r.skipRows = 1;
  r.header = false;
  CHECK(reader.timeSpan(smallFile, r) == spanOfRead(smallFile, r));

  // 10000 rows of 10 bytes after a header of 14: the first window of 64 KiB
  // ends with the first two digits of a time, "10"
  std::string big = "time,xxxxxxxx\n";
  for(int i = 0; i < 10000; i++)
    big += std::to_string(1'000'000 + i) + ",5\n";
  REQUIRE(big.substr(65536 - 2, 2) == "10");
  const auto path = writeFile(dir, "cut.csv", big);
  Recipe rb;
  rb.timeColumn = 0;
  rb.timeUnit = TimeUnit::Seconds;
  rb.header = true;
  rb.delimiter = ',';
  CHECK(reader.timeSpan(path, rb) == int64_t(9999) * 1'000'000'000);
  CHECK(reader.timeSpan(path, rb) == spanOfRead(path, rb));
  // A limit within the first window: exact; past it, not known from the ends
  rb.maxRows = 100;
  CHECK(reader.timeSpan(path, rb) == int64_t(99) * 1'000'000'000);
  rb.maxRows = 9000;
  CHECK_FALSE(reader.timeSpan(path, rb));
}

// Two times that each fit in int64 nanoseconds can be more than 2^63 apart:
// the span is not known rather than wrapped around.
TEST_CASE("Time spans that int64 nanoseconds cannot hold", "[dataset][time]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Nanoseconds;
  r.header = true;
  r.delimiter = ',';
  const auto path = writeFile(
      dir, "far.csv", "t,v\n-5000000000000000000,1\n5000000000000000000,2\n");
  CHECK_FALSE(CSVReader{}.timeSpan(path, r));
  CHECK(detail::spanBetween(-5'000'000'000'000'000'000, 5'000'000'000'000'000'000)
        == std::nullopt);
  CHECK(detail::spanBetween(-5, 5) == 10);
  CHECK(
      detail::spanBetween(0, std::numeric_limits<int64_t>::max())
      == std::numeric_limits<int64_t>::max());

  // A small file read whole by the default of a reader
  const auto json = writeFile(
      dir, "far.json", R"([{"t":-5000000000000000000,"v":1},{"t":5000000000000000000,"v":2}])");
  CHECK_FALSE(JSONDataReader{}.timeSpan(json, r));
}

TEST_CASE("CSV malformed and truncated input", "[dataset][csv]")
{
  Progress p;
  QString err;
  CHECK(!CSVReader::readData("", {}, p, err));
  CHECK(!err.isEmpty());
  err.clear();
  CHECK(!CSVReader::readData("\xEF\xBB\xBF \r\n", {}, p, err));
  CHECK(!err.isEmpty());

  // Unterminated quote: the rest is one field
  auto t = csv("a,b\n1,\"open\n2,3\n");
  REQUIRE(t->rows == 1);
  CHECK(t->any(1, 0) == ossia::value{std::string("open\n2,3\n")});

  // A cut in the middle of a row
  auto c = csv("a,b,c\n1,2,3\n4,5");
  REQUIRE(c->rows == 2);
  CHECK(num(*c, 1, 1) == 5.f);
  CHECK(isMissing(num(*c, 2, 1)));

  Recipe r;
  r.timeColumn = 7;
  err.clear();
  CHECK(!CSVReader::readData("a,b\n1,2\n", r, p, err));
  CHECK(!err.isEmpty());

  CSVReader reader;
  err.clear();
  CHECK(!reader.read("/nonexistent/dir/file.csv", {}, p, err));
  CHECK(!err.isEmpty());
  err.clear();
  CHECK(!reader.probe("/nonexistent/dir/file.csv", err));
  CHECK(!err.isEmpty());
}

TEST_CASE("CSV reading stops when cancelled", "[dataset][csv]")
{
  std::string big = "a\n";
  for(int i = 0; i < 20000; i++)
    big += std::to_string(i) + "\n";
  Progress p;
  p.cancel = true;
  QString err;
  CHECK(!CSVReader::readData(big, {}, p, err));
  CHECK(err == "Cancelled");

  Progress ok;
  auto t = CSVReader::readData(big, {}, ok, err);
  REQUIRE(t);
  CHECK(t->rows == 20000);
  CHECK(ok.done.load() == ok.total.load());
  CHECK(ok.total.load() == int64_t(big.size()));
}

TEST_CASE("CSV from a file", "[dataset][csv]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = writeFile(dir, "data.tsv", "t\tx\n0\t1\n0.5\t2\n");
  CSVReader reader;
  CHECK(reader.extensions().contains("tsv"));
  QString err;
  auto probe = reader.probe(path, err);
  REQUIRE(probe);
  CHECK(probe->suggested.delimiter == '\t');
  CHECK(probe->suggested.timeColumn == 0);
  CHECK(probe->suggested.timeUnit == TimeUnit::Seconds);

  Progress p;
  auto t = reader.read(path, probe->suggested, p, err);
  REQUIRE(t);
  CHECK(t->time == std::vector<int64_t>{0, 500'000'000});
  REQUIRE(t->columns.size() == 1);
  CHECK(num(*t, 0, 1) == 2.f);
}

TEST_CASE("Time units and parsing", "[dataset][time]")
{
  bool ambiguous{};
  std::vector<std::string> cells;

  cells = {"1700000000", "1700000001"};
  CHECK(suggestTimeUnit("t", cells, &ambiguous) == TimeUnit::EpochSeconds);
  CHECK(!ambiguous);
  cells = {"1700000000000", "1700000000100"};
  CHECK(suggestTimeUnit("t", cells) == TimeUnit::EpochMilliseconds);
  cells = {"1700000000000000", "1700000000000100"};
  CHECK(suggestTimeUnit("t", cells) == TimeUnit::EpochMicroseconds);
  cells = {"1700000000000000000", "1700000000000000100"};
  CHECK(suggestTimeUnit("t", cells) == TimeUnit::EpochNanoseconds);
  cells = {"2024-01-01", "2024-01-02T10:00:00Z"};
  CHECK(suggestTimeUnit("date", cells) == TimeUnit::Iso8601);
  // Newest first: a clock too
  cells = {"1700000001", "1700000000"};
  CHECK(suggestTimeUnit("t", cells, &ambiguous) == TimeUnit::EpochSeconds);
  CHECK(!ambiguous);
  // Neither increasing nor decreasing: not a clock
  cells = {"1700000001", "1700000000", "1700000002"};
  CHECK(suggestTimeUnit("t", cells, &ambiguous) == TimeUnit::Seconds);
  CHECK(ambiguous);
  cells = {"0", "10", "20"};
  CHECK(suggestTimeUnit("t_ms", cells, &ambiguous) == TimeUnit::Milliseconds);
  CHECK(!ambiguous);
  CHECK(suggestTimeUnit("time (us)", cells) == TimeUnit::Microseconds);
  CHECK(suggestTimeUnit("Time[ns]", cells) == TimeUnit::Nanoseconds);
  CHECK(suggestTimeUnit("time", cells, &ambiguous) == TimeUnit::Seconds);
  CHECK(ambiguous);
  // "timestamps" ends with "ms" but is not in milliseconds
  CHECK(suggestTimeUnit("timestamps", cells) == TimeUnit::Seconds);

  CHECK(looksLikeTimeColumn("Time"));
  CHECK(looksLikeTimeColumn("timestamp"));
  CHECK(looksLikeTimeColumn("t"));
  CHECK(looksLikeTimeColumn("time (s)"));
  CHECK(!looksLikeTimeColumn("temperature"));

  CHECK(parseIso8601("1970-01-01T00:00:00Z") == 0);
  CHECK(parseIso8601("2001-09-09T01:46:40") == int64_t(1'000'000'000) * 1'000'000'000);
  CHECK(parseIso8601("2001-09-09 03:46:40+02:00") == int64_t(1'000'000'000) * 1'000'000'000);
  CHECK(parseIso8601("2001-09-09T01:46:40.123456789Z")
        == int64_t(1'000'000'000) * 1'000'000'000 + 123456789);
  CHECK(parseIso8601("1969-12-31T23:59:59Z") == -1'000'000'000);
  CHECK(!parseIso8601("2023-02-29"));
  CHECK(!parseIso8601("2024-13-01"));
  CHECK(!parseIso8601("2024-01-01T25:00"));
  CHECK(!parseIso8601("2024-01-01X"));
  CHECK(!parseIso8601("hello"));

  CHECK(parseTime("1.5", TimeUnit::Seconds) == 1'500'000'000);
  CHECK(parseTime("250", TimeUnit::Milliseconds) == 250'000'000);
  CHECK(parseTime("1700000000123456789", TimeUnit::EpochNanoseconds)
        == 1700000000123456789);
  CHECK(parseTime("3", TimeUnit::Microseconds) == 3000);
  CHECK(!parseTime("1e300", TimeUnit::Seconds));
  CHECK(!parseTime("9223372036854775807", TimeUnit::Seconds));
  CHECK(!parseTime("", TimeUnit::Seconds));
  CHECK(!parseTime("nan", TimeUnit::Seconds));

  double d{};
  bool integral{};
  CHECK(parseNumber(" +12 ", d, integral));
  CHECK((d == 12. && integral));
  CHECK(parseNumber("1e3", d, integral));
  CHECK((d == 1000. && !integral));
  CHECK(!parseNumber("12abc", d, integral));
  CHECK(!parseNumber("", d, integral));

  CHECK(sanitizeColumnName("speed (m/s)", 0) == "speed_m_s");
  CHECK(sanitizeColumnName("  ", 3) == "col3");
  CHECK(sanitizeColumnName("a/b#c", 0) == "a_b_c");
}

TEST_CASE("Sample indices: a time column counting samples at a rate", "[dataset][time]")
{
  // Index / rate, exact to the nanosecond for whole-number rates
  const TimeFormat at10{TimeUnit::SampleIndex, 10.};
  CHECK(toNanoseconds(int64_t(13), at10) == 1'300'000'000);
  CHECK(toNanoseconds(int64_t(1), TimeFormat{TimeUnit::SampleIndex, 48000.}) == 20'833);
  CHECK(toNanoseconds(int64_t(2), TimeFormat{TimeUnit::SampleIndex, 48000.}) == 41'667);
  // A year of samples at 48 kHz: past what a double holds exactly
  const int64_t year = int64_t(48000) * 86400 * 365;
  CHECK(
      toNanoseconds(year + 1, TimeFormat{TimeUnit::SampleIndex, 48000.})
      == int64_t(86400) * 365 * 1'000'000'000 + 20'833);
  CHECK(toNanoseconds(2.5, TimeFormat{TimeUnit::SampleIndex, 4.}) == 625'000'000);
  CHECK(toNanoseconds(int64_t(3), TimeFormat{TimeUnit::SampleIndex, 0.5}) == 6'000'000'000);
  CHECK(parseTime(" 13 ", at10) == 1'300'000'000);
  // No rate: no time, rather than a wrong one
  CHECK(!toNanoseconds(int64_t(13), TimeUnit::SampleIndex));
  CHECK(!toNanoseconds(int64_t(13), TimeFormat{TimeUnit::SampleIndex, 0.}));
  CHECK(!toNanoseconds(int64_t(13), TimeFormat{TimeUnit::SampleIndex, -10.}));
  CHECK(!parseTime("13", TimeFormat{
                             TimeUnit::SampleIndex,
                             std::numeric_limits<double>::infinity()}));
  CHECK(!toNanoseconds(std::numeric_limits<int64_t>::max(), at10));
  // The whole seconds fit, and the rest of the last one does or does not
  CHECK(toNanoseconds(int64_t(92'233'720'368), at10) == 9'223'372'036'800'000'000);
  CHECK(!toNanoseconds(int64_t(92'233'720'369), at10));
  CHECK(toNanoseconds(int64_t(-92'233'720'368), at10) == -9'223'372'036'800'000'000);
  CHECK(!toNanoseconds(int64_t(-92'233'720'369), at10));
  CHECK(!isAbsolute(TimeUnit::SampleIndex));

  // Halves away from zero, before and after the first sample
  const auto at = [](int64_t v, double rate) {
    return toNanoseconds(v, TimeFormat{TimeUnit::SampleIndex, rate});
  };
  CHECK(at(-13, 10.) == -1'300'000'000);
  CHECK(at(-1, 48000.) == -20'833);
  CHECK(at(-2, 48000.) == -41'667);
  CHECK(at(2, 3.) == 666'666'667);
  CHECK(at(-2, 3.) == -666'666'667);
  CHECK(at(1, 2e9) == 1);
  CHECK(at(-1, 2e9) == -1);
  CHECK(at(3, 2e9) == 2);
  // Rates at which the rest of a second, in nanoseconds, does not fit 64 bits
  CHECK(at(int64_t(9e18) - 1, 9e18) == 1'000'000'000);
  CHECK(at(int64_t(45e17), 9e18) == 500'000'000);
  CHECK(at(-int64_t(45e17), 9e18) == -500'000'000);
  CHECK(at(std::numeric_limits<int64_t>::max(), 9.2e18) == 1'002'540'439);
  CHECK(at(std::numeric_limits<int64_t>::min(), 9.2e18) == -1'002'540'439);
  CHECK(!at(std::numeric_limits<int64_t>::min(), 1.));
  CHECK(at(std::numeric_limits<int64_t>::min() / 1'000'000'000, 1.)
        == std::numeric_limits<int64_t>::min() / 1'000'000'000 * 1'000'000'000);

#if defined(__SIZEOF_INT128__) && !defined(_MSC_VER)
  // The same as 128-bit integers give, where they link
  {
    uint64_t seed = 0x9e3779b97f4a7c15u;
    const auto next = [&] {
      seed ^= seed << 13;
      seed ^= seed >> 7;
      seed ^= seed << 17;
      return seed;
    };
    for(double rate : {1., 3., 7., 10., 44100., 48000., 96000., 1'000'000'007., 2e9,
                       18'446'744'074., 123'456'789'012'345., 9e18, 9.2e18})
    {
      const __int128 r = int64_t(rate);
      for(int i = 0; i < 20000; i++)
      {
        int64_t v = int64_t(next());
        if(i % 4 == 1)
          v %= int64_t(1) << 40;
        else if(i % 4 == 2)
          v = i - 10000;
        const __int128 n = __int128(v) * 1'000'000'000;
        const __int128 q = (n >= 0 ? n + r / 2 : n - r / 2) / r;
        const bool fits = q <= std::numeric_limits<int64_t>::max()
                          && q >= std::numeric_limits<int64_t>::min();
        INFO(v << " at " << rate);
        const auto got = at(v, rate);
        REQUIRE(bool(got) == fits);
        if(fits)
          REQUIRE(*got == int64_t(q));
      }
    }
  }
#endif

  // Irregular indices: the holes are time where nothing was recorded, not
  // missing rows
  const std::string_view text = "t,x\n0,0\n1,1\n2,2\n3,3\n13,13\n14,14\n18,18\n22,22\n";
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::SampleIndex;
  r.rate = 10.;
  auto t = csv(text, r);
  REQUIRE(t->rows == 8);
  REQUIRE(
      t->time
      == std::vector<int64_t>{
          0, 100'000'000, 200'000'000, 300'000'000, 1'300'000'000, 1'400'000'000,
          1'800'000'000, 2'200'000'000});
  CHECK(num(*t, 0, 4) == 13.f);
  // The same file at another rate
  r.rate = 1000.;
  CHECK(csv(text, r)->time[4] == 13'000'000);
  // Through the other readers of numbers
  CHECK(
      json(R"([{"t":0,"x":1},{"t":13,"x":2}])", r)->time
      == std::vector<int64_t>{0, 13'000'000});
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  CHECK(CSVReader{}.timeSpan(writeFile(dir, "idx.csv", text), r) == 22'000'000);

  // What the import dialog offers
  std::vector<std::string> cells{"1", "2", "3", "13", "14", "18", "19", "20", "22"};
  CHECK(looksLikeSampleIndex(cells));
  bool ambiguous{};
  CHECK(suggestTimeUnit("t", cells, &ambiguous) == TimeUnit::Seconds);
  CHECK(ambiguous);
  CHECK(detail::timeUnitAmbiguous("t", cells));
  for(auto bad : std::vector<std::vector<std::string>>{
          {"0", "0.5", "1"}, {"-1", "0", "1"}, {"3", "2"}, {"1", "1"}, {"5"},
          {"1700000000", "1700000001"}, {"a", "b"}})
  {
    INFO(bad.front());
    CHECK_FALSE(looksLikeSampleIndex(bad));
  }
  CHECK(looksLikeSampleIndex(std::vector<std::string>{"0", "NA", "4"}));

  // Named so
  CHECK(suggestTimeUnit("sample", cells, &ambiguous) == TimeUnit::SampleIndex);
  CHECK(!ambiguous);
  CHECK(suggestTimeUnit("sample_index", cells) == TimeUnit::SampleIndex);
  CHECK(suggestTimeUnit("frame idx", cells) == TimeUnit::SampleIndex);
  CHECK(looksLikeTimeColumn("sample_index"));
  CHECK(looksLikeTimeColumn("Sample"));
  QString err;
  auto named = CSVReader::probeData("sample,v\n1,1\n13,2\n", err);
  REQUIRE(named);
  CHECK(named->suggested.timeColumn == 0);
  CHECK(named->suggested.timeUnit == TimeUnit::SampleIndex);
  CHECK_FALSE(named->timeUnitAmbiguous);
}

// A unit in the column's name is the unit of its numbers: their size only
// tells a date since the epoch from a time since the start.
TEST_CASE("Time unit named in the column", "[dataset][time]")
{
  bool ambiguous{};
  std::vector<std::string> cells{"500000000", "600000000"};
  CHECK(suggestTimeUnit("time_ns", cells, &ambiguous) == TimeUnit::Nanoseconds);
  CHECK_FALSE(ambiguous);
  CHECK(suggestTimeUnit("time (us)", cells) == TimeUnit::Microseconds);
  CHECK(suggestTimeUnit("t_ms", cells) == TimeUnit::Milliseconds);
  CHECK(suggestTimeUnit("sample", cells) == TimeUnit::SampleIndex);
  // Without a unit in the name, the size decides as before
  CHECK(suggestTimeUnit("t", cells) == TimeUnit::EpochSeconds);

  cells = {"1700000000000", "1700000000100"};
  CHECK(suggestTimeUnit("t_ms", cells) == TimeUnit::EpochMilliseconds);
  CHECK(suggestTimeUnit("time_ns", cells) == TimeUnit::Nanoseconds);
  cells = {"1700000000", "1700000001"};
  CHECK(suggestTimeUnit("time_s", cells) == TimeUnit::EpochSeconds);
  CHECK(suggestTimeUnit("time_ms", cells) == TimeUnit::Milliseconds);
  cells = {"1700000000000000000", "1700000000000000100"};
  CHECK(suggestTimeUnit("Time[ns]", cells) == TimeUnit::EpochNanoseconds);

  // What a CSV file's probe suggests, and the time read with it
  QString err;
  auto p = CSVReader::probeData("time_ns,v\n500000000,1\n600000000,2\n", err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == 0);
  CHECK(p->suggested.timeUnit == TimeUnit::Nanoseconds);
  CHECK(csv("time_ns,v\n500000000,1\n600000000,2\n", p->suggested)->time
        == std::vector<int64_t>{500'000'000, 600'000'000});
}

// NOAA's tides as an object of arrays: the first 64 KiB of the file hold only
// the beginning of its first column. The probe, which the import dialog lists
// the columns from, has them all.
TEST_CASE("JSON: an object of arrays larger than a probe has all its columns", "[dataset][json]")
{
  std::string text = "{\"meta\": {";
  for(int i = 0; i < 100; i++)
    text += (i ? ",\"k" : "\"k") + std::to_string(i) + "\": " + std::to_string(i);
  text += "}, \"time\": [";
  constexpr int rows = 20000;
  for(int i = 0; i < rows; i++)
    text += (i ? ",\"2024-01-01T00:00:" : "\"2024-01-01T00:00:") + std::string(i % 60 < 10 ? "0" : "")
            + std::to_string(i % 60) + "Z\"";
  text += "], \"level\": [";
  for(int i = 0; i < rows; i++)
    text += (i ? "," : "") + (i % 3 == 0 ? std::string("null") : std::to_string(i));
  text += "], \"sigma\": [";
  for(int i = 0; i < rows; i++)
    text += i ? ",null" : "null";
  text += "]}";
  REQUIRE(text.size() > detail::probe_bytes * 2);

  QTemporaryDir dir;
  const QString path = writeFile(dir, "columns.json", text);
  JSONDataReader reader;
  QString err;
  auto p = reader.probe(path, err);
  INFO(err.toStdString());
  REQUIRE(p);
  CHECK(p->names == std::vector<std::string>{"time", "level", "sigma"});
  CHECK(p->preview.size() == 64);
  CHECK(p->suggested.timeColumn == 0);
  CHECK(p->suggested.timeUnit == TimeUnit::Iso8601);
  CHECK(p->preview[1][1] == "1");

  // As the import dialog reads it: its columns, all the rows
  Recipe r = p->suggested;
  r.columns = {1, 2};
  Progress progress;
  auto t = reader.read(path, r, progress, err);
  REQUIRE(t);
  CHECK(t->rows == rows);
  CHECK(t->columns.size() == 2);
}

TEST_CASE("JSON: array of objects", "[dataset][json]")
{
  auto t = json(R"([
    {"t": 0, "x": 1, "on": true, "pos": [1, 2, 3], "meta": {"k": "v", "n": 2}},
    {"t": 1, "x": 2.5, "on": false, "pos": [4, 5, 6], "meta": null, "extra": "e"},
    {"x": null, "t": 2, "pos": [7, 8, 9]}
  ])");
  REQUIRE(t->rows == 3);
  REQUIRE(t->columns.size() == 6);
  CHECK(t->columns[0].name == "t");
  CHECK(t->columns[5].name == "extra");

  CHECK(t->columns[1].type == ossia::val_type::FLOAT);
  CHECK(isMissing(num(*t, 1, 2)));

  CHECK(t->columns[2].type == ossia::val_type::BOOL);
  CHECK(num(*t, 2, 0) == 1.f);
  CHECK(isMissing(num(*t, 2, 2)));
  CHECK(t->value(2, 0) == ossia::value{true});

  CHECK(t->columns[3].storage == Storage::Numeric);
  CHECK(t->columns[3].width == 3);
  CHECK(t->columns[3].type == ossia::val_type::VEC3F);
  CHECK(num(*t, 3, 2, 2) == 9.f);
  CHECK(t->value(3, 1) == ossia::value{ossia::vec3f{4, 5, 6}});

  REQUIRE(t->columns[4].storage == Storage::Generic);
  CHECK(t->columns[4].type == ossia::val_type::MAP);
  ossia::value_map_type m;
  m.emplace_back("k", std::string("v"));
  m.emplace_back("n", 2);
  CHECK(t->any(4, 0) == ossia::value{m});
  CHECK(!t->any(4, 1).valid());
  CHECK(t->columns[4].nonFinite == 2);

  SECTION("time column")
  {
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    auto s = json(R"([{"t": 10, "x": 1}, {"t": 5, "x": 2}])", r);
    CHECK(s->time == std::vector<int64_t>{5'000'000, 10'000'000});
    CHECK(num(*s, 0, 0) == 2.f);
  }
}

TEST_CASE("JSON: object of arrays, array of arrays, array of values", "[dataset][json]")
{
  SECTION("object of arrays")
  {
    auto t = json(R"({"time": [0, 1, 2], "v": [1, 2], "name": "ignored"})");
    REQUIRE(t->columns.size() == 2);
    REQUIRE(t->rows == 3);
    CHECK(isMissing(num(*t, 1, 2)));
    CHECK(t->columns[0].type == ossia::val_type::INT);
  }
  SECTION("array of arrays with a header")
  {
    auto t = json(R"([["a", "b"], [1, 2], [3, 4, 5]])");
    REQUIRE(t->rows == 2);
    REQUIRE(t->columns.size() == 3);
    CHECK(t->columns[0].name == "a");
    CHECK(t->columns[2].name == "col2");
    CHECK(num(*t, 2, 1) == 5.f);
  }
  SECTION("array of arrays without a header")
  {
    auto t = json(R"([[1, 2], [3, 4]])");
    REQUIRE(t->rows == 2);
    CHECK(t->columns[0].name == "col0");
  }
  SECTION("array of values")
  {
    auto t = json(R"([1, 2, "three"])");
    REQUIRE(t->columns.size() == 1);
    CHECK(t->columns[0].name == "value");
    REQUIRE(t->columns[0].storage == Storage::Generic);
    CHECK(t->any(0, 0) == ossia::value{1});
    CHECK(t->any(0, 2) == ossia::value{std::string("three")});
  }
}

TEST_CASE("JSON: ragged and mixed lists", "[dataset][json]")
{
  auto t = json(R"([
    {"l": [1, 2]}, {"l": [3]}, {"l": null}, {"l": [4, 5, 6, 7]},
    {"m": [1, "a"]}, {"m": [2]}
  ])");
  REQUIRE(t->rows == 6);
  REQUIRE(t->columns[0].storage == Storage::Ragged);
  const auto& r = t->ragged[t->columns[0].offset];
  CHECK(r.offsets == std::vector<uint64_t>{0, 2, 3, 3, 7, 7, 7});
  CHECK(r.values == std::vector<float>{1, 2, 3, 4, 5, 6, 7});
  CHECK(t->list(0, 3).size() == 4);
  CHECK(t->columns[0].type == ossia::val_type::LIST);

  REQUIRE(t->columns[1].storage == Storage::Generic);
  CHECK(t->any(1, 4) == ossia::value{std::vector<ossia::value>{1, std::string("a")}});
  CHECK(t->any(1, 5) == ossia::value{std::vector<ossia::value>{2.f}});
}

// A byte order mark: the probe that lets the drop through reads the file as
// the read does (rapidjson's parse of a buffer of known length skips it).
TEST_CASE("JSON with a byte order mark", "[dataset][json]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = writeFile(dir, "bom.json", "\xEF\xBB\xBF[{\"t\":0,\"x\":1},{\"t\":2,\"x\":3}]");
  JSONDataReader reader;
  QString err;
  auto p = reader.probe(path, err);
  INFO(err.toStdString());
  REQUIRE(p);
  CHECK(p->names == std::vector<std::string>{"t", "x"});
  CHECK(p->suggested.timeColumn == 0);
  Progress progress;
  auto t = reader.read(path, p->suggested, progress, err);
  REQUIRE(t);
  CHECK(t->time == std::vector<int64_t>{0, 2'000'000'000});

  // Longer than the probe reads
  std::string big = "\xEF\xBB\xBF[";
  for(int i = 0; i < 10000; i++)
    big += (i ? "," : "") + std::string(R"({"t":)") + std::to_string(i) + R"(,"x":1})";
  big += "]";
  REQUIRE(big.size() > 64 * 1024);
  p = reader.probe(writeFile(dir, "bigbom.json", big), err);
  INFO(err.toStdString());
  REQUIRE(p);
  CHECK(p->preview.size() == 64);
}

// Times with a fraction parsed to the nearest double, as score reads its
// documents: the default parsing of numbers is off by one unit in the last
// place for some of them, hundreds of nanoseconds for a date in seconds.
TEST_CASE("JSON times with a fraction are exact", "[dataset][json]")
{
  std::string text = "[";
  std::vector<int64_t> expected;
  char buf[64];
  for(int i = 0; i < 2000; i++)
  {
    const double v = 1'700'000'000. + i * 0.123456789012345;
    const std::string_view s{buf, std::size_t(detail::shortestText(buf, v) - buf)};
    double back{};
    (void)ossia::from_chars(s.data(), s.data() + s.size(), back);
    REQUIRE(back == v);
    expected.push_back(*toNanoseconds(back, TimeUnit::EpochSeconds));
    text += (i ? "," : "") + std::string(R"({"t":)") + std::string(s) + R"(,"x":1})";
  }
  text += "]";
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::EpochSeconds;
  auto t = json(text, r);
  int wrong = 0;
  for(int i = 0; i < 2000; i++)
    wrong += t->time[i] != expected[i];
  CHECK(wrong == 0);
}

// The depth of a document is the file's to choose: a parse that recurses
// once per level runs out of stack, on the GUI thread for the probe.
TEST_CASE("JSON nested deeper than a stack holds", "[dataset][json]")
{
  constexpr int depth = 300'000;
  std::string deep(depth, '[');
  deep += "1";
  deep.append(depth, ']');
  Progress p;
  QString err;
  auto t = JSONDataReader::readData(deep, {}, p, err);
  CHECK((t || !err.isEmpty()));
  if(t)
  {
    REQUIRE(t->valid());
    CHECK(t->rows == 1);
  }

  // The probe of a longer file: its first 64 KiB, closed
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  std::string probe(50'000, '[');
  for(int i = 0; i < 10'000; i++)
    probe += "1,";
  probe += "1";
  probe.append(50'000, ']');
  err.clear();
  auto pr = JSONDataReader{}.probe(writeFile(dir, "deep.json", probe), err);
  CHECK((pr || !err.isEmpty()));

  // Within a cell, as deep as a few levels: kept
  t = json(R"([{"t":0,"m":[[[1]],{"a":[2]}]}])");
  REQUIRE(t->columns.size() == 2);
  const auto m = t->value(1, 0);
  REQUIRE(m.get_type() == ossia::val_type::LIST);
  const auto& l = *m.target<std::vector<ossia::value>>();
  REQUIRE(l.size() == 2);
  CHECK(l[0] == ossia::value{std::vector<ossia::value>{std::vector<ossia::value>{1}}});
  CHECK(l[1].get_type() == ossia::val_type::MAP);
}

// One key in each object of an array: as many columns as rows, every row a
// cell of each. Refused past a number of cells, before any is made.
TEST_CASE("JSON objects of a different key each", "[dataset][json]")
{
  const auto document = [](int n) {
    std::string s = "[";
    for(int i = 0; i < n; i++)
      s += (i ? "," : "") + std::string(R"({"t":)") + std::to_string(i) + R"(,"k)"
           + std::to_string(i) + R"(":1})";
    s += "]";
    return s;
  };
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;

  // Under the limit: read
  auto t = json(document(200), r);
  CHECK(t->rows == 200);
  CHECK(t->columns.size() == 200);
  CHECK(t->value(37, 37) == ossia::value{1});
  CHECK(!t->value(37, 38).valid());

  // 17000 × 17000 cells: refused at once
  Progress p;
  QString err;
  const auto big = document(17'000);
  const auto t0 = std::chrono::steady_clock::now();
  auto refused = JSONDataReader::readData(big, r, p, err);
  const auto elapsed = std::chrono::steady_clock::now() - t0;
  CHECK_FALSE(refused);
  CHECK(err.contains("too many cells"));
  CHECK(elapsed < std::chrono::seconds(5));
}

TEST_CASE("JSON: malformed input and probe", "[dataset][json]")
{
  Progress p;
  QString err;
  CHECK(!JSONDataReader::readData("[{\"a\": 1}, ", {}, p, err));
  CHECK(err.contains("Invalid JSON"));
  err.clear();
  CHECK(!JSONDataReader::readData("42", {}, p, err));
  CHECK(!err.isEmpty());
  err.clear();
  CHECK(!JSONDataReader::readData("{\"a\": 1}", {}, p, err));
  CHECK(!err.isEmpty());
  err.clear();
  CHECK(!JSONDataReader::readData("", {}, p, err));
  CHECK(!err.isEmpty());

  // A probe of a long file reads its first 64 KiB
  QTemporaryDir dir;
  std::string big = "[";
  for(int i = 0; i < 20000; i++)
    big += (i ? "," : "") + std::string(R"({"time": )") + std::to_string(i)
           + R"(, "v": [1, 2], "s": "a,b]}"})";
  big += "]";
  REQUIRE(big.size() > 64 * 1024);
  const auto path = writeFile(dir, "big.json", big);
  JSONDataReader reader;
  auto probe = reader.probe(path, err);
  INFO(err.toStdString());
  REQUIRE(probe);
  CHECK(probe->names == std::vector<std::string>{"time", "v", "s"});
  CHECK(probe->preview.size() == 64);
  CHECK(probe->preview[3][1] == "[1, 2]");
  CHECK(probe->preview[3][2] == "a,b]}");
  CHECK(probe->suggested.timeColumn == 0);

  auto t = reader.read(path, probe->suggested, p, err);
  REQUIRE(t);
  CHECK(t->rows == 20000);
  CHECK(t->time.back() == int64_t(19999) * 1'000'000'000);
}

// The import dialog unchecks Header for an array of arrays: its preview and
// the table read are both of the first array as a row.
TEST_CASE("JSON probe with the dialog's header", "[dataset][json]")
{
  QTemporaryDir dir;
  const auto path = writeFile(dir, "rows.json", R"([["t", "x"], [0, 2], [1, 3]])");
  JSONDataReader reader;
  QString err;
  Recipe hint;
  hint.format = "json";
  for(const bool header : {true, false})
  {
    INFO("header: " << header);
    hint.header = header;
    auto p = reader.reprobe(path, hint, err);
    INFO(err.toStdString());
    REQUIRE(p);
    CHECK(p->suggested.header == header);
    const auto names = header ? std::vector<std::string>{"t", "x"}
                              : std::vector<std::string>{"col0", "col1"};
    CHECK(p->names == names);
    REQUIRE(p->preview.size() == (header ? 2u : 3u));
    if(!header)
      CHECK(p->preview[0] == std::vector<std::string>{"t", "x"});

    // What is read with the settings of the preview is what it shows
    Recipe r = p->suggested;
    r.timeColumn = -1;
    Progress progress;
    auto t = reader.read(path, r, progress, err);
    REQUIRE(t);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[0].name == names[0]);
    CHECK(t->columns[1].name == names[1]);
    CHECK(t->rows == std::ssize(p->preview));
  }
}

TablePtr jsonl(std::string_view text, const Recipe& r = {})
{
  Progress p;
  QString err;
  auto t = JSONDataReader::readLines(text, r, p, err);
  INFO(err.toStdString());
  REQUIRE(t);
  REQUIRE(t->valid());
  return t;
}

TEST_CASE("JSON Lines: the extensions, one row per line", "[dataset][json][jsonl]")
{
  JSONDataReader reader;
  CHECK(reader.extensions().contains("jsonl"));
  CHECK(reader.extensions().contains("ndjson"));
  CHECK(JSONDataReader::isLines("/a/b.JSONL"));
  CHECK(JSONDataReader::isLines("b.ndjson"));
  CHECK_FALSE(JSONDataReader::isLines("b.json"));

  SECTION("objects: a column per key, in the order they first appear")
  {
    auto t = jsonl("{\"t\": 0, \"x\": 1, \"name\": \"a\"}\n"
                   "{\"t\": 1, \"name\": \"b\", \"pos\": [1, 2]}\n"
                   "{\"x\": 3, \"t\": 2, \"pos\": [3, 4]}\n");
    REQUIRE(t->rows == 3);
    REQUIRE(t->columns.size() == 4);
    CHECK(t->columns[0].name == "t");
    CHECK(t->columns[1].name == "x");
    CHECK(t->columns[2].name == "name");
    CHECK(t->columns[3].name == "pos");
    CHECK(num(*t, 1, 0) == 1.f);
    // A missing key is a missing cell
    CHECK(isMissing(num(*t, 1, 1)));
    CHECK(num(*t, 1, 2) == 3.f);
    CHECK(t->any(2, 1) == ossia::value{std::string("b")});
    CHECK(!t->any(2, 2).valid());
    CHECK(t->columns[3].width == 2);
    CHECK(isMissing(num(*t, 3, 0)));
    CHECK(num(*t, 3, 2, 1) == 4.f);
  }
  SECTION("arrays: a column per position, the first line the names")
  {
    auto t = jsonl("[\"t\", \"x\"]\n[0, 2]\n[1, 3, 9]\n");
    REQUIRE(t->rows == 2);
    REQUIRE(t->columns.size() == 3);
    CHECK(t->columns[0].name == "t");
    CHECK(t->columns[1].name == "x");
    CHECK(t->columns[2].name == "col2");
    CHECK(isMissing(num(*t, 2, 0)));
    CHECK(num(*t, 2, 1) == 9.f);

    Recipe r;
    r.header = false;
    auto n = jsonl("[\"t\", \"x\"]\n[0, 2]\n", r);
    REQUIRE(n->rows == 2);
    CHECK(n->columns[0].name == "col0");
    CHECK(n->any(0, 0) == ossia::value{std::string("t")});
  }
  SECTION("values: one column")
  {
    auto t = jsonl("1\n2.5\n\"three\"\nnull\n");
    REQUIRE(t->rows == 4);
    REQUIRE(t->columns.size() == 1);
    CHECK(t->columns[0].name == "value");
    CHECK(t->any(0, 2) == ossia::value{std::string("three")});
    CHECK(!t->any(0, 3).valid());
  }
  SECTION("blank lines skipped, CRLF, a byte order mark, no final line break")
  {
    auto t = jsonl("\xEF\xBB\xBF{\"t\": 0, \"x\": 1}\r\n\r\n   \n"
                   "{\"t\": 0.5, \"x\": 2}\r\n\t\r\n{\"t\": 1, \"x\": 3}");
    REQUIRE(t->rows == 3);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[0].name == "t");
    CHECK(num(*t, 1, 2) == 3.f);
  }
  SECTION("a time column")
  {
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    auto t = jsonl("{\"t\": 10, \"x\": 1}\n{\"x\": 7}\n{\"t\": 5, \"x\": 2}\n", r);
    // The row without a time is not played
    REQUIRE(t->rows == 2);
    CHECK(t->time == std::vector<int64_t>{5'000'000, 10'000'000});
    CHECK(num(*t, 0, 0) == 2.f);
  }
  SECTION("the columns chosen, and the first rows")
  {
    Recipe r;
    r.columns = {2};
    r.maxRows = 2;
    auto t = jsonl("{\"a\": 1, \"b\": 2, \"c\": 3}\n{\"a\": 4, \"b\": 5, \"c\": 6}\n"
                   "{\"a\": 7, \"b\": 8, \"c\": 9}\n", r);
    REQUIRE(t->rows == 2);
    REQUIRE(t->columns.size() == 1);
    CHECK(t->columns[0].name == "c");
    CHECK(num(*t, 0, 1) == 6.f);
  }
}

TEST_CASE("JSON Lines: a line that is not JSON is named", "[dataset][json][jsonl]")
{
  Progress p;
  QString err;
  CHECK_FALSE(JSONDataReader::readLines("{\"a\": 1}\n\n{\"a\": 2,\n{\"a\": 3}\n", {}, p, err));
  INFO(err.toStdString());
  CHECK(err.startsWith("Invalid JSON on line 3"));

  // Two values on one line are not one line of JSON
  err.clear();
  CHECK_FALSE(JSONDataReader::readLines("{\"a\": 1} {\"a\": 2}\n", {}, p, err));
  CHECK(err.startsWith("Invalid JSON on line 1"));

  err.clear();
  CHECK_FALSE(JSONDataReader::readLines(" \r\n\n", {}, p, err));
  CHECK(!err.isEmpty());

  // The probe says it as well
  err.clear();
  CHECK_FALSE(JSONDataReader::probeLines("[1, 2]\n[3, \n", err));
  CHECK(err.startsWith("Invalid JSON on line 2"));
}

TEST_CASE("JSON Lines: a probe, a file read line by line and its span", "[dataset][json][jsonl]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  JSONDataReader reader;
  QString err;

  SECTION("a small file: the time column suggested, every row probed")
  {
    const auto path = writeFile(
        dir, "small.ndjson",
        "{\"value\": 3, \"time\": \"2024-01-01T00:00:00Z\"}\n"
        "{\"value\": 4, \"time\": \"2024-01-01T00:00:02Z\"}\n");
    auto probe = reader.probe(path, err);
    INFO(err.toStdString());
    REQUIRE(probe);
    CHECK(probe->suggested.format == "json");
    CHECK(probe->names == std::vector<std::string>{"value", "time"});
    CHECK(probe->suggested.timeColumn == 1);
    CHECK(probe->suggested.timeUnit == TimeUnit::Iso8601);
    CHECK(probe->preview.size() == 2);
    CHECK(probe->bytesPerRow > 40.);
    CHECK(reader.timeSpan(path, probe->suggested) == int64_t(2'000'000'000));
  }

  SECTION("a large file")
  {
    // Columns that appear after the probed lines are read too
    std::string big;
    constexpr int rows = 300'000;
    big.reserve(rows * 48);
    for(int i = 0; i < rows; i++)
    {
      big += "{\"time\": " + std::to_string(i) + ", \"v\": [1, " + std::to_string(i % 7)
             + "]";
      if(i == rows / 2)
        big += ", \"late\": \"x\"";
      big += "}\r\n";
    }
    REQUIRE(big.size() > 64 * 1024);
    const auto path = writeFile(dir, "big.jsonl", big);

    auto probe = reader.probe(path, err);
    INFO(err.toStdString());
    REQUIRE(probe);
    CHECK(probe->names == std::vector<std::string>{"time", "v"});
    CHECK(probe->preview.size() == 64);
    CHECK(probe->suggested.timeColumn == 0);
    // About the size of a line: the rows of the file estimated from it
    const double estimate = double(big.size()) / probe->bytesPerRow;
    CHECK(estimate > rows * 0.75);
    CHECK(estimate < rows * 1.25);

    // From the first and the last lines
    CHECK(reader.timeSpan(path, probe->suggested) == int64_t(rows - 1) * 1'000'000'000);

    Progress progress;
    auto t = reader.read(path, probe->suggested, progress, err);
    REQUIRE(t);
    CHECK(t->rows == rows);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[0].name == "v");
    CHECK(t->columns[1].name == "late");
    CHECK(t->any(1, rows / 2) == ossia::value{std::string("x")});
    CHECK(num(*t, 0, 12, 1) == 5.f);
    CHECK(t->time.back() == int64_t(rows - 1) * 1'000'000'000);
    CHECK(progress.done == progress.total);

    progress.cancel = true;
    CHECK_FALSE(reader.read(path, probe->suggested, progress, err));
    CHECK(err == "Cancelled");
  }

  SECTION("a first line longer than the probe's window is read whole")
  {
    std::string first = "{\"t\": 0, \"s\": \"" + std::string(100'000, 'a') + "\"}\n";
    const auto path = writeFile(dir, "long.jsonl", first + "{\"t\": 1, \"s\": \"b\"}\n");
    auto probe = reader.probe(path, err);
    INFO(err.toStdString());
    REQUIRE(probe);
    CHECK(probe->names == std::vector<std::string>{"t", "s"});
    CHECK(probe->preview.size() == 1);
  }

  SECTION("arrays with the dialog's header")
  {
    const auto path = writeFile(dir, "rows.jsonl", "[\"t\", \"x\"]\n[0, 2]\n[1, 3]\n");
    Recipe hint;
    hint.format = "json";
    for(const bool header : {true, false})
    {
      INFO("header: " << header);
      hint.header = header;
      auto p = reader.reprobe(path, hint, err);
      REQUIRE(p);
      CHECK(p->suggested.header == header);
      REQUIRE(p->preview.size() == (header ? 2u : 3u));
      Recipe r = p->suggested;
      r.timeColumn = -1;
      Progress progress;
      auto t = reader.read(path, r, progress, err);
      REQUIRE(t);
      CHECK(t->rows == std::ssize(p->preview));
    }
  }
}

TEST_CASE("NPY arrays", "[dataset][npy]")
{
  QTemporaryDir dir;
  NPYReader reader;
  Progress p;
  QString err;

  SECTION("2D float32, version 1")
  {
    const auto path = writeFile(
        dir, "a.npy", npy("<f4", "(3, 2)", bytes<float>({0.f, 1.f, 0.5f, 2.f, 1.f, 3.f})));
    auto t = reader.read(path, {}, p, err);
    INFO(err.toStdString());
    REQUIRE(t);
    REQUIRE(t->rows == 3);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[1].name == "col1");
    CHECK(num(*t, 1, 2) == 3.f);

    Recipe r;
    r.timeColumn = 0;
    auto s = reader.read(path, r, p, err);
    REQUIRE(s);
    CHECK(s->time == std::vector<int64_t>{0, 500'000'000, 1'000'000'000});
    REQUIRE(s->columns.size() == 1);

    auto probe = reader.probe(path, err);
    REQUIRE(probe);
    CHECK(probe->preview.size() == 3);
    CHECK(probe->preview[1][0] == "0.5");
  }
  SECTION("1D int64, version 2, exact epoch nanoseconds")
  {
    const auto path = writeFile(
        dir, "b.npy",
        npy("<i8", "(2,)", bytes<int64_t>({1700000000123456789, 1700000000123456790}), 2));
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::EpochNanoseconds;
    auto t = reader.read(path, r, p, err);
    REQUIRE(t);
    CHECK(t->time == std::vector<int64_t>{1700000000123456789, 1700000000123456790});

    auto v = reader.read(path, {}, p, err);
    REQUIRE(v);
    CHECK(v->columns[0].name == "value");
    CHECK(v->columns[0].type == ossia::val_type::FLOAT);
  }
  SECTION("other types, version 3")
  {
    auto t = reader.read(
        writeFile(dir, "c.npy", npy("|b1", "(3,)", std::string("\x01\x00\x01", 3), 3)),
        {}, p, err);
    REQUIRE(t);
    CHECK(t->columns[0].type == ossia::val_type::BOOL);
    CHECK(t->value(0, 1) == ossia::value{false});

    auto u = reader.read(
        writeFile(dir, "d.npy", npy("<u2", "(2,)", bytes<uint16_t>({65535, 7}))), {}, p,
        err);
    REQUIRE(u);
    CHECK(u->columns[0].type == ossia::val_type::INT);
    CHECK(num(*u, 0, 0) == 65535.f);

    auto d = reader.read(
        writeFile(dir, "e.npy", npy("<f8", "(1,)", bytes<double>({0.1}))), {}, p, err);
    REQUIRE(d);
    CHECK(num(*d, 0, 0) == 0.1f);
  }
  SECTION("errors")
  {
    auto bad = [&](const char* name, const std::string& content) {
      err.clear();
      CHECK(!reader.read(writeFile(dir, name, content), {}, p, err));
      CHECK(!err.isEmpty());
      err.clear();
      CHECK(!reader.probe(dir.filePath(name), err));
      CHECK(!err.isEmpty());
    };
    bad("be.npy", npy(">f8", "(1,)", bytes<double>({1.})));
    bad("fortran.npy", npy("<f4", "(1, 1)", bytes<float>({1.f}), 1, true));
    bad("3d.npy", npy("<f4", "(1, 1, 1)", bytes<float>({1.f})));
    bad("short.npy", npy("<f4", "(4,)", bytes<float>({1.f})));
    bad("type.npy", npy("<c8", "(1,)", bytes<float>({1.f, 2.f})));
    bad("struct.npy", npy("V8", "(1,)", bytes<float>({1.f, 2.f})));
    bad("magic.npy", "not a numpy file at all");
    bad("header.npy", std::string("\x93NUMPY\x01\x00\xff\x00{", 11));
    bad("empty.npy", "");
    std::string huge = npy("<f4", "(9223372036854775807, 4)", "");
    bad("huge.npy", huge);
  }
}

// An int column holds its numbers as floats: 2147483647 is stored as 2^31,
// which no int holds. Played, shown and converted, it is the nearest int;
// an infinity makes the column one of floats, as no int holds it either.
TEST_CASE("Integer columns: numbers past what an int holds", "[dataset][table]")
{
  constexpr int imax = std::numeric_limits<int32_t>::max();
  constexpr int imin = std::numeric_limits<int32_t>::min();
  constexpr float inf = std::numeric_limits<float>::infinity();
  const auto asInt = [](float f) {
    return numericValue(std::span<const float>{&f, 1}, ossia::val_type::INT);
  };
  CHECK(asInt(7.f) == ossia::value{7});
  CHECK(asInt(-7.f) == ossia::value{-7});
  CHECK(asInt(2147483520.f) == ossia::value{2147483520});
  CHECK(asInt(2147483648.f) == ossia::value{imax});
  CHECK(asInt(-2147483648.f) == ossia::value{imin});
  CHECK(asInt(1e10f) == ossia::value{imax});
  CHECK(asInt(-1e10f) == ossia::value{imin});
  CHECK(asInt(inf) == ossia::value{imax});
  CHECK(asInt(-inf) == ossia::value{imin});

  auto t = csv("x\n1\n2147483647\n-2147483647\n");
  REQUIRE(t->columns[0].type == ossia::val_type::INT);
  // Exact: float32 does not hold them, the column keeps them as they are
  CHECK(t->value(0, 1) == ossia::value{imax});
  CHECK(t->value(0, 2) == ossia::value{imin + 1});

  t = json(R"([{"x":1},{"x":2147483647}])");
  REQUIRE(t->columns[0].type == ossia::val_type::INT);
  CHECK(t->value(0, 1) == ossia::value{imax});

  for(std::string_view text : {"x\n1\ninf\n2\n", "x\n1\n-inf\n2\n"})
  {
    INFO(text);
    t = csv(text);
    CHECK(t->columns[0].type == ossia::val_type::FLOAT);
    CHECK(ossia::safe_isinf(num(*t, 0, 1)));
    CHECK(t->value(0, 2) == ossia::value{2.f});
  }

  TableBuilder b{1};
  b.number(0, 3., true);
  b.endRow();
  b.number(0, -std::numeric_limits<double>::infinity(), false);
  b.endRow();
  t = b.finalize();
  CHECK(t->columns[0].type == ossia::val_type::FLOAT);
}

TEST_CASE("TableBuilder demotes a column by itself", "[dataset][table]")
{
  TableBuilder b{3};
  b.number(0, 1, true);
  b.number(1, 2, false);
  b.list(2, std::vector<float>{1, 2});
  b.endRow();
  b.missing(0);
  b.text(1, "x");
  b.list(2, std::vector<float>{3});
  b.endRow();
  b.endRow();
  auto t = b.finalize();
  REQUIRE(t->valid());
  CHECK(t->rows == 3);
  CHECK(t->columns[0].storage == Storage::Numeric);
  CHECK(t->columns[0].offset == 0);
  CHECK(t->numericBlocks.size() == 1);
  REQUIRE(t->columns[1].storage == Storage::Generic);
  CHECK(t->any(1, 0) == ossia::value{2.f});
  CHECK(t->any(1, 1) == ossia::value{std::string("x")});
  CHECK(!t->any(1, 2).valid());
  REQUIRE(t->columns[2].storage == Storage::Ragged);
  CHECK(t->ragged[0].offsets == std::vector<uint64_t>{0, 2, 3, 3});

  auto copy = std::make_shared<Table>(*t);
  CHECK(sameContents(*t, *copy));
  copy->numericBlocks[0].mut()[0] = 2.f;
  CHECK(!sameContents(*t, *copy));
  // The copy changed, the original did not
  CHECK(t->numeric(0, 0)[0] == 1.f);
  copy->numericBlocks[0].mut()[0] = 1.f;
  copy->ragged[0].offsets.mut()[1] = 5;
  CHECK(!copy->valid());
}

// A float column of NaN and infinities only: a float column, read whole and
// streamed, the infinities kept.
TEST_CASE("NPY: a float column without a finite value stays a float column", "[dataset][npy]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const float inf = std::numeric_limits<float>::infinity();
  for(const auto& [name, file] :
      {std::pair{"f4.npy", npy("<f4", "(3,)", bytes<float>({std::nanf(""), inf, -inf}))},
       std::pair{"f8.npy", npy("<f8", "(3,)", bytes<double>({std::nan(""), double(inf), -double(inf)}))}})
  {
    INFO(name);
    const QString path = writeFile(dir, name, file);
    NPYReader reader;
    Recipe r;
    r.format = "npy";
    r.timeColumn = -1;
    Progress p;
    QString err;
    auto t = reader.read(path, r, p, err);
    INFO(err.toStdString());
    REQUIRE(t);
    CHECK(t->columns[0].type == ossia::val_type::FLOAT);
    auto s = reader.openStream(path, r, p, err);
    REQUIRE(s);
    CHECK(s->schema.columns[0].type == ossia::val_type::FLOAT);
    Table chunk;
    REQUIRE(s->source->read(0, 3, chunk, err));
    CHECK(isMissing(chunk.numeric(0, 0)[0]));
    CHECK(chunk.numeric(0, 1)[0] == inf);
    CHECK(chunk.numeric(0, 2)[0] == -inf);
    CHECK(chunk.value(0, 1) == ossia::value{inf});
  }
}

// A header of 9,000 names over 20,000 rows of one field: a file of 90 KiB
// whose rows, read whole, are 9,000 cells each. Its estimate counts them, a
// whole read past the budget is refused, and it plays from the file.
TEST_CASE("CSV: a wide header over short rows counts its cells", "[dataset][csv][limits]")
{
  constexpr int columns = 9000, rows = 20000;
  std::string text;
  text.reserve(columns * 8 + rows * 2);
  for(int c = 0; c < columns; c++)
  {
    if(c)
      text += ',';
    text += 'c';
    text += std::to_string(c);
  }
  text += '\n';
  for(int r = 0; r < rows; r++)
    text += "1\n";
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = writeFile(dir, "wide.csv", text);

  struct Budget
  {
    Budget() { detail::setMemoryBudget(int64_t(16) << 20); }
    ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
  } budget;
  CSVReader reader;
  Recipe r;
  r.format = "csv";
  r.timeColumn = -1;
  const int64_t estimate = reader.memoryEstimate(path, r);
  INFO("estimate " << estimate);
  CHECK(estimate >= int64_t(columns) * rows * int64_t(sizeof(float)));
  Progress progress;
  QString error;
  CHECK(!reader.read(path, r, progress, error));
  INFO(error.toStdString());
  CHECK(error.contains("budget"));

  error.clear();
  auto s = reader.openStream(path, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(s);
  CHECK(std::ssize(s->schema.columns) == columns);
  CHECK(s->schema.rows == rows);
  Table chunk;
  REQUIRE(s->source->read(10, 2, chunk, error));
  CHECK(chunk.numeric(0, 0)[0] == 1.f);
  CHECK(isMissing(chunk.numeric(1, 0)[0]));
}

// Each row a key of its own holding a list of 256 numbers: 137 KiB of JSON
// lines, and every other row a row without that list, as wide as it. 256
// columns of 256 rows of 256 floats are 64 MiB once read, all the columns
// together, each alone under any limit of cells: refused past a budget of
// 16 MiB, read under the default one.
TEST_CASE("JSON: lists of keys of their own count all the columns against the budget", "[dataset][json][limits]")
{
  struct Budget
  {
    Budget() { detail::setMemoryBudget(int64_t(16) << 20); }
    ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
  };
  constexpr int n = 256;
  std::string lines, objects = "[";
  for(int r = 0; r < n; r++)
  {
    std::string row = "{\"k" + std::to_string(r) + "\":[";
    for(int i = 0; i < n; i++)
      row += i ? ",1" : "1";
    row += "]}";
    lines += row + "\n";
    objects += (r ? "," : "") + row;
  }
  objects += "]";
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto write = [&](const char* name, const std::string& text) {
    const QString path = dir.filePath(QString::fromUtf8(name));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.data(), qint64(text.size()));
    return path;
  };
  const QString jsonl = write("lists.jsonl", lines), json = write("lists.json", objects);
  JSONDataReader reader;
  Recipe r;
  r.timeColumn = -1;
  for(const QString& path : {jsonl, json})
  {
    INFO(path.toStdString());
    Progress progress;
    QString error;
    {
      Budget budget;
      CHECK(!reader.read(path, r, progress, error));
      INFO(error.toStdString());
      CHECK(error.contains("memory budget"));
    }
    error.clear();
    auto t = reader.read(path, r, progress, error);
    INFO(error.toStdString());
    REQUIRE(t);
    CHECK(t->rows == n);
    REQUIRE(std::ssize(t->columns) == n);
    CHECK(t->columns[7].width == uint32_t(n));
    CHECK(t->numeric(7, 7)[0] == 1.f);
    CHECK(ossia::safe_isnan(t->numeric(7, 8)[0]));
  }
}

// A file whose third row goes back in time, read by each reader in memory
// with each order: sorted (rows moved), as stored (rows in their order, the
// play times never going back), by row number (no time; the time column a
// column, first).
TEST_CASE("The order of the rows: sorted, as stored, by row number", "[dataset][order]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const std::vector<std::pair<const char*, std::function<TablePtr(const Recipe&)>>> readers{
      {"csv",
       [](const Recipe& r) { return csv("t,x\n0,10\n2,20\n1,30\n3,40\n", r); }},
      {"json",
       [](const Recipe& r) {
         return json(R"([{"t":0,"x":10},{"t":2,"x":20},{"t":1,"x":30},{"t":3,"x":40}])", r);
       }},
      {"npy", [&](const Recipe& r) {
         const QString path = writeFile(
             dir, "order.npy",
             npy("<f8", "(4, 2)", bytes<double>({0, 10, 2, 20, 1, 30, 3, 40})));
         NPYReader reader;
         Progress p;
         QString err;
         auto t = reader.read(path, r, p, err);
         INFO(err.toStdString());
         REQUIRE(t);
         return t;
       }}};
  constexpr int64_t s = 1'000'000'000;
  for(const auto& [name, read] : readers)
  {
    INFO(name);
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Seconds;
    r.rate = 4.;

    auto sorted = read(r);
    CHECK(sorted->time == std::vector<int64_t>{0, s, 2 * s, 3 * s});
    CHECK(num(*sorted, 0, 1) == 30.f);
    CHECK(num(*sorted, 0, 2) == 20.f);

    r.order = RowOrder::AsStored;
    auto stored = read(r);
    REQUIRE(stored->valid());
    CHECK(stored->time == std::vector<int64_t>{0, 2 * s, 2 * s, 3 * s});
    for(int i = 0; i < 4; i++)
      CHECK(num(*stored, 0, i) == float(10 * (i + 1)));

    r.order = RowOrder::RowNumber;
    auto byRow = read(readRecipe(r));
    REQUIRE(byRow->valid());
    CHECK(byRow->time.empty());
    CHECK(byRow->rate == 4.);
    REQUIRE(byRow->columns.size() == 2);
    CHECK(byRow->columns[timeColumnInTable(r)].name == (name == std::string_view{"npy"} ? "col0" : "t"));
    const float times[]{0, 2, 1, 3};
    for(int i = 0; i < 4; i++)
    {
      CHECK(num(*byRow, 0, i) == times[i]);
      CHECK(num(*byRow, 1, i) == float(10 * (i + 1)));
    }
  }
}

TEST_CASE("Compact and partial dates", "[dataset][time]")
{
  const auto iso = [](const char* s) {
    auto v = parseIso8601(s);
    REQUIRE(v);
    return *v;
  };
  // Digits only: YYYYMMDD, YYYYMMDDHH, YYYYMMDDHHMM, YYYYMMDDHHMMSS
  CHECK(parseCompactDate("18690101") == iso("1869-01-01"));
  CHECK(parseCompactDate(" 20240229 ") == iso("2024-02-29"));
  CHECK(parseCompactDate("2016010100") == iso("2016-01-01T00:00:00Z"));
  CHECK(parseCompactDate("2016010113") == iso("2016-01-01T13:00:00Z"));
  CHECK(parseCompactDate("201601011230") == iso("2016-01-01T12:30:00Z"));
  CHECK(parseCompactDate("20160101123045") == iso("2016-01-01T12:30:45Z"));
  for(const char* bad :
      {"20161301", "20160230", "20230229", "20160100", "2016010124", "201601011260",
       "20160101123061", "201601", "2016011", "123", "09990101", "2016-01-01",
       "2016010a", "", "201601010"})
  {
    INFO(bad);
    CHECK(!parseCompactDate(bad));
  }

  // Shorter ISO dates: from their first day
  CHECK(parseIso8601("1749-01") == iso("1749-01-01"));
  CHECK(parseIso8601("1749-12") == iso("1749-12-01"));
  CHECK(parseIso8601("1749") == iso("1749-01-01"));
  CHECK(!parseIso8601("1749-13"));
  CHECK(!parseIso8601("1749-1"));
  CHECK(!parseIso8601("174"));
  CHECK(!parseIso8601("17490"));

  // As numbers and as text, in the time unit of compact dates
  const TimeFormat compact{TimeUnit::CompactDate};
  CHECK(parseTime("18690101", compact) == iso("1869-01-01"));
  CHECK(toNanoseconds(int64_t(18690101), compact) == iso("1869-01-01"));
  CHECK(toNanoseconds(2016010100., compact) == iso("2016-01-01T00:00:00Z"));
  CHECK(!toNanoseconds(18690101.5, compact));
  CHECK(!toNanoseconds(int64_t(-18690101), compact));
  CHECK(!parseTime("1.5", compact));
  CHECK(isAbsolute(TimeUnit::CompactDate));
  // As text, "1749" read as an ISO date
  CHECK(parseTime("1749", TimeUnit::Iso8601) == iso("1749-01-01"));

  bool ambiguous{};
  std::vector<std::string> cells{"18690101", "18690102", "NA", "18690104"};
  CHECK(suggestTimeUnit("DATE", cells, &ambiguous) == TimeUnit::CompactDate);
  CHECK(!ambiguous);
  // Over 1e8 too, where Unix seconds would be suggested
  cells = {"2016010100", "2016010200", "2016010300"};
  CHECK(suggestTimeUnit("timestamp", cells, &ambiguous) == TimeUnit::CompactDate);
  CHECK(!ambiguous);
  // Every cell, of one length
  cells = {"20160101", "20161301"};
  CHECK(suggestTimeUnit("date", cells) != TimeUnit::CompactDate);
  cells = {"20160101", "2016010200"};
  CHECK(suggestTimeUnit("date", cells) != TimeUnit::CompactDate);
  // Unix seconds that look like a date by chance in one cell, not in all
  cells = {"1712010100", "1712013700", "1712017300"};
  CHECK(suggestTimeUnit("t", cells) == TimeUnit::EpochSeconds);
  // A unit in the name says it
  cells = {"20160101", "20160102"};
  CHECK(suggestTimeUnit("t_s", cells) == TimeUnit::Seconds);
  // Year-month
  cells = {"1749-01", "1749-02"};
  CHECK(suggestTimeUnit("time-tag", cells) == TimeUnit::Iso8601);
  // Years: dates as text in the file, numbers otherwise
  cells = {"1749", "1750"};
  CHECK(suggestTimeUnit("year", cells, &ambiguous, true) == TimeUnit::Iso8601);
  CHECK(suggestTimeUnit("year", cells, &ambiguous) == TimeUnit::Seconds);
  CHECK(ambiguous);

  Progress progress;
  QString err;
  SECTION("CSV: YYYYMMDD numbers, NOAA GHCN")
  {
    const std::string_view text = "STATION,DATE,TMAX\nUSW1,18690101,2.8\nUSW1,18690102,3.1\n";
    auto p = CSVReader::probeData(text, err);
    REQUIRE(p);
    CHECK(p->suggested.timeColumn == 1);
    CHECK(p->suggested.timeUnit == TimeUnit::CompactDate);
    CHECK(!p->timeUnitAmbiguous);
    auto t = CSVReader::readData(text, p->suggested, progress, err);
    REQUIRE(t);
    REQUIRE(t->time.size() == 2);
    CHECK(t->time[0] == iso("1869-01-01"));
    CHECK(t->time[1] - t->time[0] == int64_t(86400) * 1'000'000'000);
  }
  SECTION("JSON: YYYYMMDDHH text, Wikipedia page views")
  {
    const std::string_view text
        = R"([{"timestamp":"2016010100","views":5},{"timestamp":"2016010200","views":7}])";
    Recipe all;
    all.timeColumn = -1;
    auto whole = JSONDataReader::readData(text, all, progress, err);
    REQUIRE(whole);
    const auto p = detail::probeFromTable(*whole, "json");
    CHECK(p.suggested.timeColumn == 0);
    CHECK(p.suggested.timeUnit == TimeUnit::CompactDate);
    auto t = json(text, p.suggested);
    REQUIRE(t->time.size() == 2);
    CHECK(t->time[0] == iso("2016-01-01T00:00:00Z"));
    CHECK(t->time[1] - t->time[0] == int64_t(86400) * 1'000'000'000);
  }
  SECTION("JSON: YYYY-MM text, solar cycle")
  {
    const std::string_view text
        = R"([{"time-tag":"1749-01","ssn":96.7},{"time-tag":"1749-02","ssn":104.3}])";
    Recipe all;
    all.timeColumn = -1;
    auto whole = JSONDataReader::readData(text, all, progress, err);
    REQUIRE(whole);
    const auto p = detail::probeFromTable(*whole, "json");
    CHECK(p.suggested.timeColumn == 0);
    CHECK(p.suggested.timeUnit == TimeUnit::Iso8601);
    auto t = json(text, p.suggested);
    REQUIRE(t->time.size() == 2);
    CHECK(t->time[0] == iso("1749-01-01"));
    CHECK(t->time[1] == iso("1749-02-01"));
  }
  SECTION("JSON: years as text are dates, years as numbers are not")
  {
    Recipe all;
    all.timeColumn = -1;
    auto text = JSONDataReader::readData(
        R"([{"v":1,"year":"1749"},{"v":2,"year":"1750"}])", all, progress, err);
    REQUIRE(text);
    auto p = detail::probeFromTable(*text, "json");
    CHECK(p.suggested.timeColumn == 1);
    CHECK(p.suggested.timeUnit == TimeUnit::Iso8601);
    CHECK(!p.timeUnitAmbiguous);
    auto t = json(R"([{"v":1,"year":"1749"},{"v":2,"year":"1750"}])", p.suggested);
    REQUIRE(t->time.size() == 2);
    CHECK(t->time[1] == iso("1750-01-01"));

    auto numbers = JSONDataReader::readData(
        R"([{"v":1,"year":1749},{"v":2,"year":1750}])", all, progress, err);
    REQUIRE(numbers);
    CHECK(detail::probeFromTable(*numbers, "json").suggested.timeColumn == -1);
  }
}

TEST_CASE("Newest first: a time column decreasing is one", "[dataset][time][order]")
{
  const std::string_view text
      = "time,x\n1700000100,3\n1700000050,2\n1700000000,1\n";
  QString err;
  auto p = CSVReader::probeData(text, err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == 0);
  CHECK(p->suggested.timeUnit == TimeUnit::EpochSeconds);
  CHECK(!p->timeUnitAmbiguous);
  constexpr int64_t s = 1'000'000'000;

  // By time: earliest first
  auto sorted = csv(text, p->suggested);
  CHECK(sorted->time == std::vector<int64_t>{1700000000 * s, 1700000050 * s, 1700000100 * s});
  CHECK(num(*sorted, 0, 0) == 1.f);
  // Last row first, at the file's times: the same, read in the file's order
  Recipe r = p->suggested;
  r.order = RowOrder::AsStoredReversed;
  auto reversed = csv(text, r);
  CHECK(reversed->time == sorted->time);
  for(int i = 0; i < 3; i++)
    CHECK(num(*reversed, 0, i) == float(i + 1));
  // First row first: every row late but the first, played at once
  r.order = RowOrder::AsStored;
  auto stored = csv(text, r);
  CHECK(stored->time == std::vector<int64_t>(3, 1700000100 * s));
}

TEST_CASE("The only column is never suggested as the time column", "[dataset][time]")
{
  QString err;
  auto p = CSVReader::probeData("time\n0\n1\n2\n", err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == -1);
  p = CSVReader::probeData("date\n2024-01-01\n2024-01-02\n", err);
  REQUIRE(p);
  CHECK(p->suggested.timeColumn == -1);

  Progress progress;
  Recipe all;
  all.timeColumn = -1;
  auto t = JSONDataReader::readData(R"([{"time":"2024-01-01"},{"time":"2024-01-02"}])", all, progress, err);
  REQUIRE(t);
  CHECK(detail::probeFromTable(*t, "json").suggested.timeColumn == -1);
  // With another column, it is
  t = JSONDataReader::readData(
      R"([{"time":"2024-01-01","x":1},{"time":"2024-01-02","x":2}])", all, progress, err);
  REQUIRE(t);
  CHECK(detail::probeFromTable(*t, "json").suggested.timeColumn == 0);
}

// The file of the test above, and one written newest first, in the orders
// that leave late rows out or play the last row first.
TEST_CASE("The order of the rows: late rows skipped, last row first", "[dataset][order]")
{
  static_assert(withReversed(RowOrder::Sorted, true) == RowOrder::Sorted);
  static_assert(withReversed(RowOrder::AsStored, true) == RowOrder::AsStoredReversed);
  static_assert(withReversed(RowOrder::SkipLateReversed, false) == RowOrder::SkipLate);
  static_assert(forwardOrder(RowOrder::RowNumberReversed) == RowOrder::RowNumber);
  static_assert(atRate(RowOrder::RowNumberReversed) && !atRate(RowOrder::SkipLate));
  static_assert(streamable(RowOrder::AsStored) && !streamable(RowOrder::SkipLate)
                && !streamable(RowOrder::AsStoredReversed));

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto npyRead = [&](const char* name, std::initializer_list<double> v, const Recipe& r) {
    const QString path = writeFile(dir, name, npy("<f8", "(4, 2)", bytes<double>(v)));
    NPYReader reader;
    Progress p;
    QString err;
    auto t = reader.read(path, r, p, err);
    INFO(err.toStdString());
    REQUIRE(t);
    REQUIRE(t->valid());
    return t;
  };
  // t, x: 0 10, 2 20, 1 30, 3 40
  const std::vector<std::pair<const char*, std::function<TablePtr(const Recipe&)>>> readers{
      {"csv", [](const Recipe& r) { return csv("t,x\n0,10\n2,20\n1,30\n3,40\n", r); }},
      {"json",
       [](const Recipe& r) {
         return json(R"([{"t":0,"x":10},{"t":2,"x":20},{"t":1,"x":30},{"t":3,"x":40}])", r);
       }},
      {"npy", [&](const Recipe& r) {
         return npyRead("late.npy", {0, 10, 2, 20, 1, 30, 3, 40}, r);
       }}};
  constexpr int64_t s = 1'000'000'000;
  const auto xs = [](const Table& t, std::size_t col = 0) {
    std::vector<float> v;
    for(int64_t i = 0; i < t.rows; i++)
      v.push_back(num(t, col, i));
    return v;
  };
  for(const auto& [name, read] : readers)
  {
    INFO(name);
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Seconds;
    r.rate = 4.;

    r.order = RowOrder::SkipLate;
    auto skip = read(r);
    CHECK(skip->time == std::vector<int64_t>{0, 2 * s, 3 * s});
    CHECK(xs(*skip) == std::vector<float>{10, 20, 40});
    CHECK(skip->lateRows == 1);

    // 40 at 3 s, then 30, 20 and 10 earlier: at once
    r.order = RowOrder::AsStoredReversed;
    auto rev = read(r);
    CHECK(rev->time == std::vector<int64_t>(4, 3 * s));
    CHECK(xs(*rev) == std::vector<float>{40, 30, 20, 10});
    CHECK(rev->lateRows == 0);

    r.order = RowOrder::SkipLateReversed;
    auto revSkip = read(r);
    CHECK(revSkip->time == std::vector<int64_t>{3 * s});
    CHECK(xs(*revSkip) == std::vector<float>{40});
    CHECK(revSkip->lateRows == 3);

    // At the rate, last row first; the time column a column
    r.order = RowOrder::RowNumberReversed;
    auto byRow = read(readRecipe(r));
    CHECK(byRow->time.empty());
    REQUIRE(byRow->columns.size() == 2);
    CHECK(xs(*byRow, 0) == std::vector<float>{3, 1, 2, 0});
    CHECK(xs(*byRow, 1) == std::vector<float>{40, 30, 20, 10});
  }

  // Newest first, one row out of place
  const std::string_view newest = "t,x\n3,40\n2,30\n2.5,35\n0,10\n";
  Recipe r;
  r.timeColumn = 0;
  r.order = RowOrder::AsStoredReversed;
  auto rev = csv(newest, r);
  CHECK(rev->time == std::vector<int64_t>{0, 2'500'000'000, 2'500'000'000, 3 * s});
  CHECK(xs(*rev) == std::vector<float>{10, 35, 30, 40});
  r.order = RowOrder::SkipLateReversed;
  auto skip = csv(newest, r);
  CHECK(skip->time == std::vector<int64_t>{0, 2'500'000'000, 3 * s});
  CHECK(xs(*skip) == std::vector<float>{10, 35, 40});
  CHECK(skip->lateRows == 1);
  // Generic and ragged columns follow their rows
  auto mixed = json(
      R"([{"t":2,"s":"b","l":[1,2]},{"t":1,"s":"a","l":[3]},{"t":3,"s":"c","l":[]}])", r);
  REQUIRE(mixed->rows == 1);
  CHECK(mixed->value(0, 0) == ossia::value{std::string("c")});
  CHECK(mixed->list(1, 0).empty());
  r.order = RowOrder::AsStoredReversed;
  mixed = json(
      R"([{"t":2,"s":"b","l":[1,2]},{"t":1,"s":"a","l":[3]},{"t":3,"s":"c","l":[]}])", r);
  REQUIRE(mixed->rows == 3);
  CHECK(mixed->value(0, 0) == ossia::value{std::string("c")});
  CHECK(mixed->value(0, 2) == ossia::value{std::string("b")});
  CHECK(mixed->list(1, 2).size() == 2);
  CHECK(mixed->list(1, 1).size() == 1);

  // Not played from the file: refused, with a reason the process tells
  const QString path = writeFile(dir, "late.csv", "t,x\n0,10\n2,20\n1,30\n3,40\n");
  for(auto order : {RowOrder::SkipLate, RowOrder::AsStoredReversed, RowOrder::RowNumberReversed})
  {
    Recipe sr;
    sr.format = "csv";
    sr.timeColumn = 0;
    sr.order = order;
    CSVReader reader;
    Progress p;
    QString err;
    CHECK(!reader.openStream(path, readRecipe(sr), p, err));
    CHECK(err == orderNotStreamable());
  }
  {
    Recipe sr;
    sr.format = "csv";
    sr.timeColumn = 0;
    sr.order = RowOrder::AsStored;
    CSVReader reader;
    Progress p;
    QString err;
    CHECK(reader.openStream(path, sr, p, err));
  }
}

TEST_CASE("Integers float32 does not hold are kept exactly", "[dataset][table][exact]")
{
  constexpr int imax = std::numeric_limits<int32_t>::max();
  SECTION("Built: an exact block only for such columns")
  {
    TableBuilder b{4};
    const double big[]{1., 1539435366., std::nan(""), 1539435367.};
    for(double v : big)
    {
      if(ossia::safe_isnan(v))
        b.missing(0);
      else
        b.number(0, v, true);
      b.number(1, 7., true);
      b.number(2, v == 1. ? 4000000000. : 3., true);
      b.number(3, v == 1. ? 1.5 : 1539435366., v != 1.);
      b.endRow();
    }
    auto t = b.finalize();
    REQUIRE(t->valid());
    REQUIRE(t->columns[0].exact >= 0);
    CHECK(t->columns[0].type == ossia::val_type::INT);
    CHECK(t->value(0, 1) == ossia::value{1539435366});
    CHECK(t->value(0, 3) == ossia::value{1539435367});
    CHECK(!t->value(0, 2).valid());
    CHECK(*t->exact(0, 2) == missingInteger);
    // The floats are still there, rounded
    CHECK(num(*t, 0, 1) == float(1539435366.));
    CHECK(detail::cellText(*t, 0, 1) == "1539435366");
    CHECK(detail::cellText(*t, 0, 2).empty());
    // Small integers: floats only
    CHECK(t->columns[1].exact == -1);
    // Past an int: exact, sent as the nearest float
    REQUIRE(t->columns[2].exact >= 0);
    CHECK(t->columns[2].type == ossia::val_type::FLOAT);
    CHECK(t->value(2, 0) == ossia::value{4000000000.f});
    CHECK(detail::cellText(*t, 2, 0) == "4000000000");
    // A fraction: floats
    CHECK(t->columns[3].exact == -1);
    CHECK(t->exactBlocks.size() == 2);
  }
  SECTION("Read: the PhysioNet timestamps of the samples")
  {
    for(auto t : {csv("ts,x\n1539435366,1\n1539435367,2\n"),
                  json(R"([{"ts":1539435366,"x":1},{"ts":1539435367,"x":2}])")})
    {
      REQUIRE(t->columns[0].exact >= 0);
      // float32 makes both 1539435392
      CHECK(t->value(0, 0) == ossia::value{1539435366});
      CHECK(t->value(0, 1) == ossia::value{1539435367});
    }
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = writeFile(
        dir, "ids.npy", npy("<i8", "(2,)", bytes<int64_t>({1539435366, 9007199254740993})));
    NPYReader reader;
    Progress p;
    QString err;
    auto t = reader.read(path, {}, p, err);
    INFO(err.toStdString());
    REQUIRE(t);
    REQUIRE(t->columns[0].exact >= 0);
    CHECK(detail::cellText(*t, 0, 0) == "1539435366");
    // Past 2^53, where a double holds every other integer only: as written
    CHECK(*t->exact(0, 1) == 9007199254740993);
    CHECK(detail::cellText(*t, 0, 1) == "9007199254740993");
    for(auto j : {json(R"([{"id":9007199254740993},{"id":-9007199254740993}])"),
                  jsonl("{\"id\":9007199254740993}\n{\"id\":-9007199254740993}\n")})
    {
      REQUIRE(j->columns[0].exact >= 0);
      CHECK(*j->exact(0, 0) == 9007199254740993);
      CHECK(*j->exact(0, 1) == -9007199254740993);
    }
  }
  SECTION("NPY past 2^53, read whole and streamed: the same integers")
  {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    constexpr int64_t big = (int64_t(1) << 53) + 1;
    const int64_t ids[]{big, big + 2, -big};
    const QString path = writeFile(
        dir, "big.npy", npy("<i8", "(3, 2)", bytes<int64_t>({0, ids[0], 1, ids[1], 2, ids[2]})));
    Recipe r;
    r.format = QStringLiteral("npy");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    NPYReader reader;
    Progress p;
    QString err;
    auto full = reader.read(path, r, p, err);
    INFO(err.toStdString());
    REQUIRE(full);
    REQUIRE(full->columns[0].exact >= 0);
    auto s = reader.openStream(path, r, p, err);
    REQUIRE(s);
    Table chunk;
    REQUIRE(s->source->read(0, 3, chunk, err));
    REQUIRE(chunk.columns[0].exact >= 0);
    for(int row = 0; row < 3; row++)
    {
      INFO("row " << row);
      CHECK(*full->exact(0, row) == ids[row]);
      CHECK(*chunk.exact(0, row) == ids[row]);
    }
  }
  SECTION("CSV past 2^53, read whole and streamed: the integers as written")
  {
    // A double makes both 9007199254740992
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("ids.csv");
    {
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("t,id\n0,9007199254740992\n1,9007199254740993\n2,-9007199254740993\n");
    }
    const int64_t ids[]{9007199254740992, 9007199254740993, -9007199254740993};
    Recipe r;
    r.format = QStringLiteral("csv");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    CSVReader reader;
    Progress p;
    QString err;
    auto full = reader.read(path, r, p, err);
    INFO(err.toStdString());
    REQUIRE(full);
    REQUIRE(full->columns[0].exact >= 0);
    auto s = reader.openStream(path, r, p, err);
    REQUIRE(s);
    Table chunk;
    REQUIRE(s->source->read(0, 3, chunk, err));
    REQUIRE(chunk.columns[0].exact >= 0);
    for(int row = 0; row < 3; row++)
    {
      INFO("row " << row);
      CHECK(*full->exact(0, row) == ids[row]);
      CHECK(*chunk.exact(0, row) == ids[row]);
      CHECK(detail::cellText(*full, 0, row) == std::to_string(ids[row]));
    }
  }
  SECTION("CSV at the ends of int64, read whole and streamed")
  {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("ends.csv");
    {
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(
          "t,max,min\n0,9223372036854775807,-9223372036854775808\n1,9007199254740993,1\n");
    }
    Recipe r;
    r.format = QStringLiteral("csv");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Milliseconds;
    CSVReader reader;
    Progress p;
    QString err;
    auto full = reader.read(path, r, p, err);
    INFO(err.toStdString());
    REQUIRE(full);
    auto s = reader.openStream(path, r, p, err);
    REQUIRE(s);
    Table chunk;
    REQUIRE(s->source->read(0, 2, chunk, err));

    // INT64_MAX: exact, whole and streamed
    const int64_t maxes[]{INT64_MAX, 9007199254740993};
    REQUIRE(full->columns[0].exact >= 0);
    REQUIRE(chunk.columns[0].exact >= 0);
    for(int row = 0; row < 2; row++)
    {
      INFO("row " << row);
      CHECK(*full->exact(0, row) == maxes[row]);
      CHECK(*chunk.exact(0, row) == maxes[row]);
    }
    CHECK(detail::cellText(*full, 0, 0) == "9223372036854775807");

    // INT64_MIN, the mark of a missing integer: a number, not a missing cell
    for(const Table* t : std::array<const Table*, 2>{full.get(), &chunk})
    {
      CHECK(!t->exact(1, 0));
      const ossia::value v = t->value(1, 0);
      REQUIRE(v.valid());
      const float* f = v.target<float>();
      REQUIRE(f);
      CHECK(*f == -9.223372036854775808e18f);
    }
    CHECK(!detail::cellText(*full, 1, 0).empty());
  }
  SECTION("Rows reordered, kept with their exact values")
  {
    Recipe r;
    r.timeColumn = 0;
    r.order = RowOrder::Sorted;
    auto t = csv("t,id\n2,1539435367\n1,1539435366\n3,7\n", r);
    REQUIRE(t->columns[0].exact >= 0);
    CHECK(t->value(0, 0) == ossia::value{1539435366});
    CHECK(t->value(0, 1) == ossia::value{1539435367});
    CHECK(t->value(0, 2) == ossia::value{7});
    r.order = RowOrder::SkipLateReversed;
    t = csv("t,id\n2,1539435367\n1,1539435366\n3,7\n", r);
    REQUIRE(t->rows == 1);
    CHECK(t->value(0, 0) == ossia::value{7});
  }
  SECTION("Demoted to text: the values as exact as an int holds")
  {
    auto t = csv("id\n1539435366\nabc\n");
    REQUIRE(t->columns[0].storage == Storage::Generic);
    CHECK(t->any(0, 0) == ossia::value{1539435366});
  }
  SECTION("Validity and comparison")
  {
    auto t = csv("id\n1539435366\n2\n");
    REQUIRE(t->valid());
    auto copy = std::make_shared<Table>(*t);
    CHECK(sameContents(*t, *copy));
    copy->exactBlocks[0].mut()[1] = 3;
    CHECK(!sameContents(*t, *copy));
    copy->exactBlocks[0].mut().push_back(4);
    CHECK(!copy->valid());
    copy = std::make_shared<Table>(*t);
    copy->columns[0].exact = 1;
    CHECK(!copy->valid());
    copy = std::make_shared<Table>(*t);
    copy->exactBlocks.push_back(std::vector<int64_t>{1, 2});
    CHECK(!copy->valid());
  }
  CHECK(exactValue(int64_t(imax) + 1, ossia::val_type::INT) == ossia::value{2147483648.f});
  CHECK(exactValue(missingInteger, ossia::val_type::INT) == ossia::value{});
}

TEST_CASE("CSV times with a decimal comma", "[dataset][csv][time]")
{
  Recipe r;
  r.delimiter = ';';
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;
  const std::string_view text = "t;x\n0;1\n0,5;2\n1;3\n1,5;4\n";
  auto t = csv(text, r);
  REQUIRE(t->rows == 4);
  CHECK(t->time[1] == 500'000'000);
  CHECK(t->time[3] == 1'500'000'000);
  CHECK(num(*t, 0, 1) == 2.f);

  // The same file streamed, and its span
  QTemporaryDir dir;
  const auto path = writeFile(dir, "comma.csv", text);
  Progress p;
  QString e;
  auto s = CSVReader{}.openStream(path, r, p, e);
  INFO(e.toStdString());
  REQUIRE(s);
  REQUIRE(s->schema.rows == 4);
  CHECK(s->schema.time.get() == t->time.get());
  Table out;
  REQUIRE(s->source->read(0, 4, out, e));
  CHECK(num(out, 0, 1) == 2.f);
  CHECK(num(out, 0, 3) == 4.f);
  CHECK(CSVReader{}.timeSpan(path, r) == std::optional<int64_t>{1'500'000'000});

  // Named and suggested as the time
  auto probe = CSVReader::probeData("t;x\n0,0;1\n0,1;2\n", e);
  REQUIRE(probe);
  CHECK(probe->suggested.timeColumn == 0);

  // Separated by commas, "0,5" cannot be one cell: a quoted one is no number
  Recipe comma;
  comma.delimiter = ',';
  comma.timeColumn = 0;
  comma.timeUnit = TimeUnit::Seconds;
  CHECK(csv("t,x\n0,1\n\"0,5\",2\n1,3\n", comma)->rows == 2);
}

TEST_CASE("CSV without a header: decimal commas and dates are data", "[dataset][csv]")
{
  for(std::string_view s :
      {"1,5;2,5\n3,5;4,5\n", "2024-01-01,1.0\n2024-01-02,2.0\n"})
  {
    CAPTURE(s);
    QString e;
    auto p = CSVReader::probeData(s, e);
    REQUIRE(p);
    CHECK(!p->suggested.header);
    CHECK(csv(s, p->suggested)->rows == 2);
  }
  // Years, as the names of columns, stay data; words are names
  QString e;
  auto p = CSVReader::probeData("date,x\n2024-01-01,1.0\n", e);
  REQUIRE(p);
  CHECK(p->suggested.header);
}

TEST_CASE("CSV probe of a file: a row the window cuts is left out", "[dataset][csv]")
{
  QTemporaryDir dir;
  QString e;
  SECTION("A quoted cell cut is not an unclosed quote")
  {
    std::string s = "n,b\n";
    for(int i = 0; i < 100; i++)
      s += std::to_string(i) + ",\"" + std::string(2000, 'x') + "\"\n";
    const auto path = writeFile(dir, "long.csv", s);
    auto p = CSVReader{}.probe(path, e);
    REQUIRE(p);
    CHECK(p->malformed.count == 0);
    CHECK(p->preview.back().back().size() == 2000);
    auto again = CSVReader{}.reprobe(path, p->suggested, e);
    REQUIRE(again);
    CHECK(again->malformed.count == 0);
  }
  SECTION("A number cut does not make its column text")
  {
    std::string s = "a,b\n";
    while(s.size() < 200'000)
    {
      std::string pad(2000, 'x');
      // The window ends after the "-"
      if(s.size() < 65536 && s.size() + pad.size() + 6 > 65536)
        pad.assign(65536 - s.size() - 2, 'x');
      s += pad + ",-1.5\n";
    }
    REQUIRE(s[65535] == '-');
    auto p = CSVReader{}.probe(writeFile(dir, "cut.csv", s), e);
    REQUIRE(p);
    CHECK(p->types[1] == ossia::val_type::FLOAT);
  }
  SECTION("A file of one row larger than the window is shown")
  {
    auto p = CSVReader{}.probe(
        writeFile(dir, "one.csv", "a,b\n" + std::string(100'000, 'x') + ",1\n"), e);
    CHECK(p);
  }
}

TEST_CASE("A streamed CSV with a row limit reads its rows only", "[dataset][csv]")
{
  QTemporaryDir dir;
  std::string s = "t,x\n";
  for(int i = 0; i < 200'000; i++)
    s += std::to_string(i) + ",1\n";
  const auto path = writeFile(dir, "limit.csv", s);
  Recipe r;
  r.timeColumn = 0;
  r.maxRows = 10;
  Progress p;
  QString e;
  auto st = CSVReader{}.openStream(path, r, p, e);
  REQUIRE(st);
  REQUIRE(st->schema.rows == 10);
  // Cut far past the last row used
  QFile f{path};
  REQUIRE(f.resize(500'000));
  Table out;
  CHECK(st->source->read(0, 10, out, e));
  CHECK(num(out, 0, 9) == 1.f);
}

TEST_CASE("A streamed CSV counts its malformed records", "[dataset][csv]")
{
  QTemporaryDir dir;
  // Past the rows the number of columns is taken from
  std::string text = "a,b\n";
  for(int i = 0; i < 100; i++)
    text += "1,2\n";
  const auto path = writeFile(dir, "bad.csv", text + "3,4,5\n6,7\n8,\"open\n9,1\n");
  Recipe r;
  Progress p;
  QString e;
  auto whole = CSVReader{}.read(path, r, p, e);
  REQUIRE(whole);
  REQUIRE(whole->malformed.count == 2);
  auto s = CSVReader{}.openStream(path, r, p, e);
  REQUIRE(s);
  CHECK(s->schema.malformed == whole->malformed);
}

TEST_CASE("JSON: lists of one number keep their fraction", "[dataset][json]")
{
  for(std::string_view s : {R"([{"v":[1.5]},{"v":[2.5]}])", R"({"v":[[1.5],[2.5]]})"})
  {
    CAPTURE(s);
    auto t = json(s);
    CHECK(t->columns[0].type == ossia::val_type::FLOAT);
    CHECK(t->value(0, 0) == ossia::value{1.5f});
    CHECK(t->value(0, 1) == ossia::value{2.5f});
  }
  // Past int32: the float
  CHECK(json(R"([{"v":[3e9]},{"v":[-3e9]}])")->value(0, 0) == ossia::value{3e9f});
}

TEST_CASE("JSON: a wide list and many rows without it are refused", "[dataset][json]")
{
  // 200 KB of text that would take 40 000 × 40 000 floats, 6 GB
  std::string s = R"([{"v":[0)";
  for(int i = 1; i < 40'000; i++)
    s += ",0";
  s += "]}";
  for(int i = 0; i < 40'000; i++)
    s += ",{}";
  s += "]";
  Progress p;
  QString e;
  CHECK(!JSONDataReader::readData(s, {}, p, e));
  CHECK(!e.isEmpty());
}

TEST_CASE("NPY: a row without a time is left out of the stream too", "[dataset][npy]")
{
  QTemporaryDir dir;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const auto path = writeFile(
      dir, "nan.npy",
      npy("<f8", "(4, 2)", bytes<double>({0., 1., 1., 2., nan, 3., 3., 4.})));
  for(auto order : {RowOrder::Sorted, RowOrder::AsStored})
  {
    Recipe r;
    r.timeColumn = 0;
    r.order = order;
    Progress p;
    QString e;
    auto t = NPYReader{}.read(path, r, p, e);
    REQUIRE(t);
    REQUIRE(t->rows == 3);
    auto s = NPYReader{}.openStream(path, r, p, e);
    // Not streamed: at least for its true reason, which reading it in the
    // order of the file does not change
    if(!s)
      CHECK(e.contains("time"));
    CHECK(e != rowsNotInTimeOrder());
  }
}

TEST_CASE("A column name is not cut inside a character", "[dataset]")
{
  // The 32nd byte is the first of a two-byte character
  const auto s = sanitizeColumnName(
      "Temp\xC3\xA9rature ext\xC3\xA9rieure mesur\xC3\xA9\xC3\xA9\xC3\xA9", 0);
  CHECK(s.size() <= 32);
  CHECK(!QString::fromStdString(s).contains(QChar(0xFFFD)));
}

// A quoted field of 24 MB, its quotes doubled, in a file of two rows: past a
// budget of 16 MiB the record is refused before its text is copied; under
// the default budget it is read.
TEST_CASE("CSV: a record past the budget is refused before it is copied", "[dataset][csv][limits]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("long-field.csv");
  constexpr int n = 12'000'000;
  {
    std::string text = "time,label\n0,\"";
    text.reserve(2 * n + 64);
    for(int i = 0; i < n; i++)
      text += "x\"\"";
    text += "\"\n1,short\n";
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.data(), qint64(text.size()));
  }
  CSVReader reader;
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;
  Progress progress;
  QString error;
  {
    struct Budget
    {
      Budget() { detail::setMemoryBudget(int64_t(16) << 20); }
      ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
    } budget;
    CHECK(!reader.read(path, r, progress, error));
    INFO(error.toStdString());
    CHECK(error.contains("record 2"));
    CHECK(error.contains("memory budget"));
  }
  error.clear();
  auto t = reader.read(path, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(t);
  REQUIRE(t->rows == 2);
  const auto v = t->value(0, 0);
  REQUIRE(v.target<std::string>());
  CHECK(v.target<std::string>()->size() == std::size_t(2 * n));
}

// JSON lines whose row 100 has a key of its own holding arrays nested a
// million deep: its columns are found and the file read, the keys scanned
// without recursion as the lines are parsed, not the stack overflowed.
TEST_CASE("JSON lines: a late key nested a million deep is no overflow", "[dataset][json][limits]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("deep.jsonl");
  {
    constexpr int depth = 1'000'000;
    std::string text;
    for(int r = 0; r < 150; r++)
    {
      text += "{\"t\":" + std::to_string(r) + ",\"a\":" + std::to_string(r);
      if(r == 100)
        text += ",\"deep\":" + std::string(depth, '[') + std::string(depth, ']');
      text += "}\n";
    }
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.data(), qint64(text.size()));
  }
  JSONDataReader reader;
  Recipe r;
  r.timeColumn = 0;
  r.maxRows = 64;
  QString error;
  const auto cols = reader.columns(path, r, error);
  INFO(error.toStdString());
  REQUIRE(cols);
  REQUIRE(cols->size() == 2u);
  CHECK((*cols)[1].name == "deep");

  r.maxRows = -1;
  Progress progress;
  auto t = reader.read(path, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(t);
  CHECK(t->rows == 150);
}

// A document of one row, a list of 4 Mi zeros: 8 MB of text, 128 MB once
// parsed (its values and the stack of the parser). Past a budget of 16 MiB
// it is refused before it is parsed, its estimate saying so, as is a line
// of JSON lines the same; under the default budget both are read.
TEST_CASE("JSON: a document past the budget once parsed is refused before it is", "[dataset][json][limits]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  constexpr int n = 4 << 20;
  std::string zeros;
  zeros.reserve(2 * n);
  for(int i = 0; i < n; i++)
    zeros += i ? ",0" : "0";
  const auto write = [&](const char* name, const std::string& text) {
    const QString path = dir.filePath(QString::fromUtf8(name));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.data(), qint64(text.size()));
    return path;
  };
  const QString json = write("zeros.json", "[[" + zeros + "]]");
  const QString lines = write("zeros.jsonl", "[" + zeros + "]\n");
  JSONDataReader reader;
  Recipe r;
  r.timeColumn = -1;
  for(const QString& path : {json, lines})
  {
    INFO(path.toStdString());
    Progress progress;
    QString error;
    {
      struct Budget
      {
        Budget() { detail::setMemoryBudget(int64_t(16) << 20); }
        ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
      } budget;
      if(path == json)
        CHECK(reader.memoryEstimate(path, r) > int64_t(16) << 20);
      CHECK(!reader.read(path, r, progress, error));
      INFO(error.toStdString());
      CHECK(error.contains("once parsed"));
      CHECK(error.contains("memory budget"));
    }
    error.clear();
    auto t = reader.read(path, r, progress, error);
    INFO(error.toStdString());
    REQUIRE(t);
    CHECK(t->rows == 1);
  }
}

// A float or a double as text: as std::to_chars writes it, which Apple's
// library does not have before macOS 13.3. Also as score runs, with
// denormals flushed to zero (ossia::disable_fpe()), where a subnormal
// compares equal to 0.
TEST_CASE("Numbers are written as std::to_chars writes them", "[dataset][text]")
{
  const bool flushed = GENERATE(false, true);
  INFO((flushed ? "denormals flushed" : "default floating-point mode"));
  struct Mode
  {
    std::fenv_t env{};
    explicit Mode(bool flush)
    {
      std::fegetenv(&env);
      // Not what a -ffast-math start may have set already
      if(flush)
        ossia::disable_fpe();
      else
        ossia::reset_default_fpu_state();
    }
    ~Mode() { std::fesetenv(&env); }
  } mode{flushed};

  const auto text = [](auto v) {
    char buf[32];
    return std::string(buf, detail::shortestText(buf, v));
  };
  CHECK(text(0.f) == "0");
  CHECK(text(-0.f) == "-0");
  CHECK(text(0.0) == "0");
  CHECK(text(-0.0) == "-0");
  CHECK(text(0.1f) == "0.1");
  CHECK(text(1.5f) == "1.5");
  CHECK(text(-2.25f) == "-2.25");
  CHECK(text(100.f) == "100");
  // The digits of its exact value, 123456792
  CHECK(text(123456789.f) == "123456792");
  CHECK(text(1e10f) == "1e+10");
  CHECK(text(1e-5f) == "1e-05");
  CHECK(text(0.00012f) == "0.00012");
  CHECK(text(3.4028235e38f) == "3.4028235e+38");
  CHECK(text(0.1) == "0.1");
  CHECK(text(1e100) == "1e+100");
  CHECK(text(1.7976931348623157e308) == "1.7976931348623157e+308");
  CHECK(text(1'700'000'000.123456789) == "1700000000.1234567");
  // Subnormal: from their bits, not 0 when flushed
  const auto fromBits = [](auto bits) {
    std::conditional_t<sizeof(bits) == 4, float, double> v;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
  };
  CHECK(text(fromBits(uint32_t{1})) == "1e-45");
  CHECK(text(fromBits(uint32_t{0x80000001})) == "-1e-45");
  CHECK(text(fromBits(uint32_t{0x0001'16C2})) == "1e-40");
  CHECK(text(fromBits(uint64_t{1})) == "5e-324");
  CHECK(text(fromBits(uint64_t{0x8000'0000'0000'0001})) == "-5e-324");

#if defined(__GLIBCXX__)
  // Against the standard library where it has them, over random bits; not
  // subnormals, which it reads as 0 when they are flushed
  std::mt19937_64 rng{20261226};
  const auto same = [&](auto v) {
    char a[64], b[64];
    const auto r = std::to_chars(a, a + sizeof(a), v);
    const std::string_view std{a, std::size_t(r.ptr - a)};
    const std::string_view ours{b, std::size_t(detail::shortestText(b, v) - b)};
    if(std != ours)
    {
      UNSCOPED_INFO(std << " / " << ours);
      return false;
    }
    return true;
  };
  int differ = 0;
  for(int i = 0; i < 1'000'000; i++)
  {
    const uint64_t r = rng();
    const auto r32 = uint32_t(r);
    const bool fNormal = ((r32 >> 23) & 0xff) != 0 && ((r32 >> 23) & 0xff) != 0xff;
    const bool dNormal = ((r >> 52) & 0x7ff) != 0 && ((r >> 52) & 0x7ff) != 0x7ff;
    if(fNormal)
      differ += !same(fromBits(r32));
    if(dNormal)
      differ += !same(fromBits(r));
  }
  CHECK(differ == 0);
#endif
}

// The text of a cell, as the grid, the import preview and the clipboard show
// it: a subnormal float as it is, with denormals flushed as score runs.
TEST_CASE("The text of a cell keeps a subnormal number with denormals flushed", "[dataset][text]")
{
  float subnormal;
  const uint32_t bits = 1;
  std::memcpy(&subnormal, &bits, sizeof(subnormal));
  // Stored as a float: a double narrowed with denormals flushed, as a
  // -ffast-math program may start, would already be 0
  const float half = 0.5f;
  TableBuilder b{1};
  b.setName(0, "x");
  b.list(0, std::span{&subnormal, 1});
  b.endRow();
  b.list(0, std::span{&half, 1});
  b.endRow();
  const auto t = b.finalize();
  REQUIRE(t);

  // A whole number of a generic cell keeps its digits, past those of a float
  TableBuilder g{1};
  g.setName(0, "v");
  g.value(0, ossia::value{16'777'217});
  g.endRow();
  const auto generic = g.finalize();
  REQUIRE(generic);

  struct Flushed
  {
    std::fenv_t env{};
    Flushed()
    {
      std::fegetenv(&env);
      ossia::disable_fpe();
    }
    ~Flushed() { std::fesetenv(&env); }
  } flushed;
  CHECK(detail::cellText(*t, 0, 0) == "1e-45");
  CHECK(detail::cellText(*t, 0, 1) == "0.5");
  CHECK(detail::cellText(*generic, 0, 0) == "16777217");
}
