#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/graphics/Envelope.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/Editor.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Node.hpp>
#include <Dataset/Plot.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Readers/MappedFile.hpp>
#include <Dataset/Readers/NPYReader.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/StreamWindow.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#if defined(SCORE_DATASET_PARQUET)
#include <Dataset/Readers/ParquetReader.hpp>
#include <carquet/carquet.h>
#endif

#include "AllocCounter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <thread>

#if defined(__linux__)
#include <unistd.h>
#endif

using namespace Dataset;

namespace
{
constexpr int64_t flicksPerSecond = 705'600'000;
constexpr int sampleRate = 48000;
constexpr int64_t flicksPerSample = flicksPerSecond / sampleRate;
constexpr int bufferSize = 512;
//! One row per millisecond: a row every 48 samples, exactly.
constexpr int64_t samplesPerRow = 48;

// The generated data. Row r: time r ms, a = (r % 100000) / 2, b = r % 977 - 400.
// (a, b) gives r back: 100000 × 977 is more than the rows.
float aOf(int64_t r)
{
  return float(r % 100000) * 0.5f;
}
int bOf(int64_t r)
{
  return int(r % 977) - 400;
}
int64_t rowOf(float a, int b)
{
  const int64_t base = int64_t(a * 2.f);
  for(int64_t k = 0; k < 1000; k++)
  {
    const int64_t r = base + 100000 * k;
    if(bOf(r) == b)
      return r;
  }
  return -1;
}

//! On the disk of the build tree, not a tmpfs; removed with the object.
QString scratchDir()
{
  return QStringLiteral(DATASET_STREAM_SCRATCH);
}

void writeCsv(const QString& path, int64_t rows)
{
  std::ofstream f{path.toStdString(), std::ios::binary};
  REQUIRE(f.good());
  std::string buf;
  buf.reserve(1 << 20);
  buf += "t_ms,a,b\n";
  char tmp[64];
  for(int64_t r = 0; r < rows; r++)
  {
    auto put = [&](auto v) {
      auto [p, ec] = std::to_chars(tmp, tmp + sizeof(tmp), v);
      buf.append(tmp, p);
    };
    put(r);
    buf += ',';
    put(aOf(r));
    buf += ',';
    put(bOf(r));
    buf += '\n';
    if(buf.size() > (1 << 20) - 128)
    {
      f.write(buf.data(), buf.size());
      buf.clear();
    }
  }
  f.write(buf.data(), buf.size());
  REQUIRE(f.good());
}

Recipe csvRecipe()
{
  Recipe r;
  r.format = QStringLiteral("csv");
  r.delimiter = ',';
  r.header = true;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Milliseconds;
  return r;
}

#if defined(SCORE_DATASET_PARQUET)
void writeParquet(const QString& path, int64_t rows, int64_t groupRows)
{
  carquet_error_t err = CARQUET_ERROR_INIT;
  carquet_schema_t* schema = carquet_schema_create(&err);
  REQUIRE(schema);
  REQUIRE(
      carquet_schema_add_column(
          schema, "t_ns", CARQUET_PHYSICAL_INT64, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
      == CARQUET_OK);
  REQUIRE(
      carquet_schema_add_column(
          schema, "a", CARQUET_PHYSICAL_FLOAT, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
      == CARQUET_OK);
  REQUIRE(
      carquet_schema_add_column(
          schema, "b", CARQUET_PHYSICAL_INT32, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
      == CARQUET_OK);
  carquet_writer_options_t opts;
  carquet_writer_options_init(&opts);
  opts.compression = CARQUET_COMPRESSION_UNCOMPRESSED;
  opts.row_group_size = int64_t(1) << 40;
  carquet_writer_t* w
      = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
  REQUIRE(w);

  std::vector<int64_t> t(groupRows);
  std::vector<float> a(groupRows);
  std::vector<int32_t> b(groupRows);
  for(int64_t first = 0; first < rows; first += groupRows)
  {
    const int64_t n = std::min(groupRows, rows - first);
    for(int64_t i = 0; i < n; i++)
    {
      const int64_t r = first + i;
      t[i] = r * 1'000'000;
      a[i] = aOf(r);
      b[i] = bOf(r);
    }
    if(first > 0)
      REQUIRE(carquet_writer_new_row_group(w) == CARQUET_OK);
    REQUIRE(carquet_writer_write_batch(w, 0, t.data(), n, nullptr, nullptr) == CARQUET_OK);
    REQUIRE(carquet_writer_write_batch(w, 1, a.data(), n, nullptr, nullptr) == CARQUET_OK);
    REQUIRE(carquet_writer_write_batch(w, 2, b.data(), n, nullptr, nullptr) == CARQUET_OK);
  }
  REQUIRE(carquet_writer_close(w) == CARQUET_OK);
  carquet_schema_free(schema);
}

Recipe parquetRecipe()
{
  Recipe r;
  r.format = QStringLiteral("parquet");
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Nanoseconds;
  return r;
}
#endif

int64_t residentBytes()
{
#if defined(__linux__)
  FILE* f = std::fopen("/proc/self/statm", "r");
  if(!f)
    return -1;
  long size{}, resident{};
  const int n = std::fscanf(f, "%ld %ld", &size, &resident);
  std::fclose(f);
  return n == 2 ? int64_t(resident) * sysconf(_SC_PAGESIZE) : -1;
#else
  return -1;
#endif
}

double seconds(std::chrono::steady_clock::duration d)
{
  return std::chrono::duration<double>(d).count();
}

//! The big files, written once for every test of the run.
struct BigFiles
{
  static constexpr int64_t rows = 10'000'000;
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  QString csv;
  QString parquet;

  static BigFiles& instance()
  {
    static BigFiles f;
    return f;
  }

private:
  BigFiles()
  {
    REQUIRE(dir.isValid());
    csv = dir.filePath(QStringLiteral("big.csv"));
    writeCsv(csv, rows);
#if defined(SCORE_DATASET_PARQUET)
    parquet = dir.filePath(QStringLiteral("big.parquet"));
    writeParquet(parquet, rows, 1 << 17);
#endif
  }
};

/// Running the node ///
struct Fixture
{
  ossia::execution_state st;
  Fixture()
  {
    st.sampleRate = sampleRate;
    st.bufferSize = bufferSize;
    st.modelToSamplesRatio = double(sampleRate) / flicksPerSecond;
    st.samplesToModelRatio = double(flicksPerSecond) / sampleRate;
  }
  static ossia::token_request tick(int64_t prevSample, int64_t dateSample)
  {
    return {
        ossia::time_value{prevSample * flicksPerSample},
        ossia::time_value{dateSample * flicksPerSample},
        // No parent duration: the rows play at their own pace, at the
        // samples their times give, whatever the ticks before
        ossia::time_value{0},
        ossia::time_value{0},
        1.,
        ossia::time_signature{4, 4},
        120.};
  }
  static void clear(dataset_node& n)
  {
    for(auto* o : n.root_outputs())
      o->target<ossia::value_port>()->clear();
  }
  void run(dataset_node& n, const ossia::token_request& t)
  {
    static_cast<ossia::graph_node&>(n).run(t, ossia::exec_state_facade{&st});
  }
  static const auto& out(dataset_node& n, int i)
  {
    return n.root_outputs()[i]->target<ossia::value_port>()->get_data();
  }
};

std::shared_ptr<dataset_node>
streamNode(std::shared_ptr<StreamWindow> w)
{
  const std::vector<NodeOutput> outs{{NodeOutput::Column, 0}, {NodeOutput::Column, 1}};
  return std::make_shared<dataset_node>(
      nullptr, outs, Timing::FollowsParent, RowRange{}, NodeParams{}, 1.f, false, bufferSize,
      std::move(w));
}

//! The rows a tick wrote: each must be the row whose time is its sample, with
//! both columns. Returns how many, -1 on a mismatch.
int64_t checkTick(dataset_node& n, int64_t tickStart)
{
  const auto& a = Fixture::out(n, 0);
  const auto& b = Fixture::out(n, 1);
  if(a.size() != b.size())
    return -1;
  for(std::size_t i = 0; i < a.size(); i++)
  {
    if(a[i].timestamp != b[i].timestamp)
      return -1;
    const int64_t r = rowOf(ossia::convert<float>(a[i].value), ossia::convert<int>(b[i].value));
    if(r < 0 || r * samplesPerRow != tickStart + a[i].timestamp)
    {
      UNSCOPED_INFO(
          "row " << r << " at " << tickStart + a[i].timestamp << " instead of "
                 << r * samplesPerRow);
      return -1;
    }
    if(b[i].value.get_type() != ossia::val_type::INT)
      return -1;
  }
  return int64_t(a.size());
}

//! The rows of a tick from @p s, as they are in the data.
int64_t expectedRows(int64_t s)
{
  // Rows at samples [s, s + 512)
  return (s + bufferSize - 1) / samplesPerRow - (s + samplesPerRow - 1) / samplesPerRow + 1;
}

struct RunTimes
{
  std::vector<double> runs;
  void report(const char* what)
  {
    if(runs.empty())
      return;
    std::sort(runs.begin(), runs.end());
    std::printf(
        "%s: node.run over %zu ticks: median %.2f µs, p99 %.2f µs, max %.2f µs\n", what,
        runs.size(), runs[runs.size() / 2] * 1e6, runs[runs.size() * 99 / 100] * 1e6,
        runs.back() * 1e6);
  }
};

/**
 * Plays @p w through a node: from the start, at the pace of a 512-frame
 * buffer at 48 kHz, then after a jump to 90 % of the data. Every row is
 * checked at its sample; misses only right after the jump.
 */
void playThrough(std::shared_ptr<StreamWindow> w, const char* what)
{
  auto n = streamNode(w);
  Fixture f;
  using clock = std::chrono::steady_clock;
  const auto period = std::chrono::microseconds(1'000'000 * bufferSize / sampleRate);

  // The window starts filling around the first row when it is made
  REQUIRE(waitForRow(*w, 0, 10000));

  RunTimes timing;
  timing.runs.reserve(400);
  int allocations = 0;
  int64_t s = 0;
  auto next = clock::now();
  // 4 s: across several chunks of 1024 rows
  for(int k = 0; k < 375; k++, s += bufferSize)
  {
    Fixture::clear(*n);
    const auto t = Fixture::tick(s, s + bufferSize);
    const auto t0 = clock::now();
    {
      alloc_counter::scope count;
      f.run(*n, t);
      allocations += count.allocations();
    }
    timing.runs.push_back(seconds(clock::now() - t0));
    REQUIRE(checkTick(*n, s) == expectedRows(s));
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(allocations == 0);
  CHECK(n->misses() == 0);
  CHECK(w->misses() == 0);
  timing.report(what);

  // A jump to where nothing is loaded: no row is played until its chunk is
  const int64_t jumpRow = BigFiles::rows * 9 / 10 + 123;
  s = jumpRow * samplesPerRow + 7;
  int ticks = 0;
  bool recovered = false;
  next = clock::now();
  for(; ticks < 100 && !recovered; ticks++, s += bufferSize)
  {
    Fixture::clear(*n);
    // The first tick of the jump starts elsewhere than the last one ended
    f.run(*n, Fixture::tick(s, s + bufferSize));
    const auto rows = checkTick(*n, s);
    REQUIRE(rows >= 0);
    // Rows not loaded are skipped; those played are at their sample
    recovered = rows == expectedRows(s);
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(recovered);
  CHECK(n->misses() > 0);
  std::printf(
      "%s: after a jump, %d tick(s) without rows, %lld rows missed, chunk filled %.2f ms "
      "after asked for\n",
      what, ticks - 1, (long long)n->misses(), double(w->lastLatencyNs()) * 1e-6);

  // And plays on without missing anything
  const int64_t missed = n->misses();
  allocations = 0;
  for(int k = 0; k < 100; k++, s += bufferSize)
  {
    Fixture::clear(*n);
    {
      alloc_counter::scope count;
      f.run(*n, Fixture::tick(s, s + bufferSize));
      allocations += count.allocations();
    }
    REQUIRE(checkTick(*n, s) == expectedRows(s));
    next += period;
    std::this_thread::sleep_until(next);
  }
  CHECK(n->misses() == missed);
  CHECK(allocations == 0);
}

void requireSameColumns(const Table& stream, const Table& full)
{
  REQUIRE(stream.columns.size() == full.columns.size());
  for(std::size_t c = 0; c < full.columns.size(); c++)
  {
    const auto& a = stream.columns[c];
    const auto& b = full.columns[c];
    INFO("column " << b.name);
    CHECK(a.name == b.name);
    CHECK(a.unit == b.unit);
    CHECK(a.storage == b.storage);
    CHECK(a.type == b.type);
    CHECK(a.width == b.width);
    CHECK(a.offset == b.offset);
    CHECK(a.min == b.min);
    CHECK(a.max == b.max);
    CHECK(a.nonFinite == b.nonFinite);
    CHECK(std::abs(a.mean - b.mean) <= 1e-9 * std::max(1., std::abs(b.mean)));
  }
}

//! Rows read by ranges, of every size and place, are those of the full table.
void requireSameRows(const Stream& s, const Table& full)
{
  REQUIRE(s.schema.rows == full.rows);
  CHECK(s.schema.time.get() == full.time.get());
  Table chunk;
  const int64_t n = full.rows;
  const int64_t ranges[][2]{
      {0, std::min<int64_t>(n, 10)}, {0, n}, {n / 3, std::min<int64_t>(n - n / 3, 1500)},
      {n - 1, 1}, {std::max<int64_t>(0, n - 2049), std::min<int64_t>(n, 2049)}};
  for(auto [first, count] : ranges)
  {
    INFO("rows " << first << " + " << count);
    QString error;
    REQUIRE(s.source->read(first, count, chunk, error));
    REQUIRE(chunk.rows == count);
    for(int64_t r = 0; r < count; r++)
      for(std::size_t c = 0; c < full.columns.size(); c++)
      {
        const auto& info = full.columns[c];
        switch(info.storage)
        {
          case Storage::Numeric: {
            const auto x = chunk.numeric(c, r), y = full.numeric(c, first + r);
            REQUIRE(x.size() == y.size());
            REQUIRE(std::memcmp(x.data(), y.data(), x.size_bytes()) == 0);
            break;
          }
          case Storage::Ragged: {
            const auto x = chunk.list(c, r), y = full.list(c, first + r);
            REQUIRE(std::ranges::equal(x, y));
            break;
          }
          case Storage::Generic:
            REQUIRE(chunk.any(c, r) == full.any(c, first + r));
            break;
        }
      }
  }
}

//! The overview of the stream is the lowest and highest value of the full
//! table in each bucket, as a pyramid over all its rows gives them.
void requireOverview(const Stream& s, const Table& full)
{
  const auto& ov = s.overview;
  REQUIRE(ov.rows == full.rows);
  const int64_t B = ov.bucketRows;
  REQUIRE(ov.buckets() == (full.rows + B - 1) / B);
  for(std::size_t c = 0; c < full.columns.size(); c++)
  {
    const auto& info = full.columns[c];
    if(info.storage != Storage::Numeric)
    {
      CHECK(ov.firstSeries[c] < 0);
      continue;
    }
    for(uint32_t k = 0; k < info.width; k++)
    {
      const auto& series = ov.series[ov.firstSeries[c] + k];
      score::MinMaxPyramid pyramid;
      pyramid.build(std::size_t(full.rows), [&](std::size_t r) {
        return full.numeric(c, int64_t(r))[k];
      });
      for(int64_t b = 0; b < ov.buckets(); b++)
      {
        const auto first = std::size_t(b * B);
        const auto last = std::size_t(std::min(full.rows, (b + 1) * B));
        bool any = false, all = true;
        float lo{}, hi{};
        for(auto r = first; r < last; r++)
        {
          const float v = full.numeric(c, int64_t(r))[k];
          if(!ossia::safe_isfinite(v))
          {
            all = false;
            continue;
          }
          lo = any ? std::min(lo, v) : v;
          hi = any ? std::max(hi, v) : v;
          any = true;
        }
        INFO("column " << info.name << "." << k << ", bucket " << b);
        if(!any)
        {
          CHECK(ossia::safe_isnan(series.min[b]));
          continue;
        }
        REQUIRE(series.min[b] == lo);
        REQUIRE(series.max[b] == hi);
        // Where nothing is missing, as a pyramid over all the rows has it
        if(all)
        {
          const auto [plo, phi] = pyramid.range(first, last);
          REQUIRE(series.min[b] == plo);
          REQUIRE(series.max[b] == phi);
        }
      }
    }
  }
}

template <typename F>
bool waitFor(F&& pred, int ms = 20000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}
}

TEST_CASE("Dataset stream: a CSV file streamed reads as it loads", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("small.csv"));
  {
    // A time column, numbers with holes, text, numbers that turn to text,
    // rows without a time, blank lines, a column never set
    std::ofstream f{path.toStdString(), std::ios::binary};
    f << "time,x,label,mixed,empty\n";
    for(int r = 0; r < 70000; r++)
    {
      if(r % 5000 == 17)
        f << "\n";
      if(r % 7919 == 3)
      {
        f << "nope," << r << ",x,1,\n";
        continue;
      }
      f << r * 0.001 << ',';
      if(r % 13 != 0)
        f << r * 0.25;
      f << ",row" << (r % 7) << ',';
      if(r == 40000)
        f << "text";
      else if(r % 3 == 0)
        f << r;
      f << ",\n";
    }
  }
  CSVReader reader;
  Recipe r;
  r.format = QStringLiteral("csv");
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Seconds;
  Progress p;
  QString error;
  auto full = reader.read(path, r, p, error);
  REQUIRE(full);
  auto s = reader.openStream(path, r, p, error);
  INFO(error.toStdString());
  REQUIRE(s);
  requireSameColumns(s->schema, *full);
  requireSameRows(*s, *full);
  requireOverview(*s, *full);
  // 70000 rows in at most 2 × 32768 buckets
  CHECK(s->overview.bucketRows == 2);

  SECTION("Rows out of time order are not streamed")
  {
    const QString unsorted = dir.filePath(QStringLiteral("unsorted.csv"));
    std::ofstream f{unsorted.toStdString(), std::ios::binary};
    f << "time,x\n1,1\n0,2\n";
    f.close();
    QString e;
    CHECK(!reader.openStream(unsorted, r, p, e));
    CHECK(e.contains(QStringLiteral("time order")));
  }

  SECTION("An infinity among whole numbers: floats, as when read whole")
  {
    const QString inf = dir.filePath(QStringLiteral("inf.csv"));
    std::ofstream f{inf.toStdString(), std::ios::binary};
    f << "time,x\n0,1\n1,inf\n2,3\n";
    f.close();
    QString e;
    auto whole = reader.read(inf, r, p, e);
    REQUIRE(whole);
    auto streamed = reader.openStream(inf, r, p, e);
    REQUIRE(streamed);
    CHECK(whole->columns[0].type == ossia::val_type::FLOAT);
    CHECK(streamed->schema.columns[0].type == ossia::val_type::FLOAT);
  }
}

TEST_CASE("Dataset stream: a NPY file streamed reads as it loads", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("small.npy"));
  {
    const int rows = 50000, cols = 3;
    std::string header = "{'descr': '<f8', 'fortran_order': False, 'shape': (50000, 3), }";
    while((10 + header.size() + 1) % 64 != 0)
      header += ' ';
    header += '\n';
    std::string data = "\x93NUMPY";
    data += char(1);
    data += char(0);
    data += char(header.size() & 0xff);
    data += char(header.size() >> 8);
    data += header;
    for(int i = 0; i < rows; i++)
      for(int c = 0; c < cols; c++)
      {
        const double v = c == 0 ? i * 0.01 : (c == 1 ? i % 100 : std::sin(i * 0.1));
        data.append(reinterpret_cast<const char*>(&v), sizeof(v));
      }
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(data.data(), data.size());
  }
  NPYReader reader;
  Recipe r;
  r.format = QStringLiteral("npy");
  r.timeColumn = 0;
  Progress p;
  QString error;
  auto full = reader.read(path, r, p, error);
  REQUIRE(full);
  auto s = reader.openStream(path, r, p, error);
  REQUIRE(s);
  CHECK(reader.memoryEstimate(path, r) == 50000 * (2 * 4 + 8));
  requireSameColumns(s->schema, *full);
  requireSameRows(*s, *full);
  requireOverview(*s, *full);
}

#if defined(SCORE_DATASET_PARQUET)
// Row groups of seconds [0, 1], [20, 21], [2, 3]: valid data, its rows not in
// time order. The span is that of the table read, 21 s, with or without the
// statistics of the row groups.
TEST_CASE("Dataset stream: the time span of a Parquet file not in time order", "[dataset][stream]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const std::vector<std::vector<int64_t>> groups{{0, 1}, {20, 21}, {2, 3}};
  ParquetReader reader;
  for(const bool statistics : {true, false})
  {
    INFO("statistics: " << statistics);
    const QString path = dir.filePath(statistics ? "stats.parquet" : "nostats.parquet");
    carquet_error_t err = CARQUET_ERROR_INIT;
    carquet_schema_t* schema = carquet_schema_create(&err);
    REQUIRE(schema);
    REQUIRE(
        carquet_schema_add_column(
            schema, "t_ns", CARQUET_PHYSICAL_INT64, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
        == CARQUET_OK);
    REQUIRE(
        carquet_schema_add_column(
            schema, "a", CARQUET_PHYSICAL_FLOAT, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
        == CARQUET_OK);
    carquet_writer_options_t opts;
    carquet_writer_options_init(&opts);
    opts.compression = CARQUET_COMPRESSION_UNCOMPRESSED;
    opts.row_group_size = int64_t(1) << 40;
    opts.write_statistics = statistics;
    carquet_writer_t* w = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
    REQUIRE(w);
    for(std::size_t g = 0; g < groups.size(); g++)
    {
      std::vector<int64_t> t;
      std::vector<float> a;
      for(int64_t s : groups[g])
      {
        t.push_back(s * 1'000'000'000);
        a.push_back(float(s));
      }
      if(g > 0)
        REQUIRE(carquet_writer_new_row_group(w) == CARQUET_OK);
      REQUIRE(carquet_writer_write_batch(w, 0, t.data(), 2, nullptr, nullptr) == CARQUET_OK);
      REQUIRE(carquet_writer_write_batch(w, 1, a.data(), 2, nullptr, nullptr) == CARQUET_OK);
    }
    REQUIRE(carquet_writer_close(w) == CARQUET_OK);
    carquet_schema_free(schema);

    Progress p;
    QString error;
    auto t = reader.read(path, parquetRecipe(), p, error);
    INFO(error.toStdString());
    REQUIRE(t);
    REQUIRE(t->rows == 6);
    CHECK(t->time.back() - t->time.front() == 21'000'000'000);
    CHECK(reader.timeSpan(path, parquetRecipe()) == std::optional<int64_t>{21'000'000'000});
  }
}

TEST_CASE("Dataset stream: a Parquet file streamed reads as it loads", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("small.parquet"));
  // Row groups of a size that a range of rows straddles
  writeParquet(path, 100000, 7000);
  ParquetReader reader;
  Progress p;
  QString error;
  auto full = reader.read(path, parquetRecipe(), p, error);
  REQUIRE(full);
  auto s = reader.openStream(path, parquetRecipe(), p, error);
  INFO(error.toStdString());
  REQUIRE(s);
  CHECK(reader.memoryEstimate(path, parquetRecipe()) == 100000 * (2 * 4 + 8));
  requireSameColumns(s->schema, *full);
  requireSameRows(*s, *full);
  requireOverview(*s, *full);
}
#endif

TEST_CASE("Dataset stream: the chunks wanted around the cursor", "[dataset][stream]")
{
  using W = StreamWindow;
  W::Request r;
  r.row = 2500;
  r.dir = 1;
  // Forward: this one, two ahead, one behind
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{2000, 3000, 4000, 1000});
  // Backward: the other way
  r.dir = -1;
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{2000, 1000, 0, 3000});
  // Fast: all ahead
  r.dir = 1;
  r.rowsPerSecond = 10000;
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{2000, 3000, 4000, 5000});
  // At the end of a loop: its start next
  r.rowsPerSecond = 0;
  r.row = 9500;
  r.loopFirst = 0;
  r.loopLast = 9999;
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{9000, 0, 8000, -1});
  // A loop that does not start at a chunk
  r.loopFirst = 4321;
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{9000, 4000, 8000, -1});
  // The end of the table
  r.loopFirst = r.loopLast = -1;
  CHECK(W::wanted(r, 10000, 1000) == W::Wanted{9000, 8000, -1, -1});
}

TEST_CASE("Dataset stream: a large CSV file plays from its file", "[dataset][stream][large]")
{
  auto& files = BigFiles::instance();
  const auto fileBytes = QFileInfo{files.csv}.size();
  const int64_t rssBefore = residentBytes();

  CSVReader reader;
  Progress p;
  QString error;
  const auto t0 = std::chrono::steady_clock::now();
  auto s = reader.openStream(files.csv, csvRecipe(), p, error);
  const double indexing = seconds(std::chrono::steady_clock::now() - t0);
  INFO(error.toStdString());
  REQUIRE(s);
  std::printf(
      "CSV: %.0f MB indexed in %.2f s: %.0f MB/s\n", double(fileBytes) / 1e6, indexing,
      double(fileBytes) / 1e6 / indexing);
  REQUIRE(s->schema.rows == BigFiles::rows);
  REQUIRE(s->schema.columns.size() == 2);
  CHECK(s->schema.columns[0].type == ossia::val_type::FLOAT);
  CHECK(s->schema.columns[1].type == ossia::val_type::INT);
  CHECK(s->schema.columns[0].max == 49999.5f);
  CHECK(s->schema.columns[1].min == -400.f);
  CHECK(s->schema.columns[1].max == 576.f);
  CHECK(s->schema.time.back() == (BigFiles::rows - 1) * 1'000'000);

  playThrough(StreamWindow::create(s, 1024), "CSV");

  // What stays: the times, 8 bytes a row, the index and overview, the
  // window. A full load would add 8 bytes a row and its builder's copies.
  const int64_t rssAfter = residentBytes();
  if(rssBefore > 0 && rssAfter > 0)
  {
    const int64_t grown = rssAfter - rssBefore;
    std::printf(
        "CSV: resident memory grew by %.0f MB for a %.0f MB file, times %.0f MB\n",
        double(grown) / 1e6, double(fileBytes) / 1e6, BigFiles::rows * 8 / 1e6);
    CHECK(grown < BigFiles::rows * 8 + (int64_t(64) << 20));
    CHECK(grown < fileBytes / 2);
  }
}

#if defined(SCORE_DATASET_PARQUET)
TEST_CASE(
    "Dataset stream: a large Parquet file plays from its file", "[dataset][stream][large]")
{
  auto& files = BigFiles::instance();
  const auto fileBytes = QFileInfo{files.parquet}.size();
  ParquetReader reader;
  CHECK(reader.memoryEstimate(files.parquet, parquetRecipe()) == BigFiles::rows * 16);
  Progress p;
  QString error;
  const auto t0 = std::chrono::steady_clock::now();
  auto s = reader.openStream(files.parquet, parquetRecipe(), p, error);
  const double indexing = seconds(std::chrono::steady_clock::now() - t0);
  INFO(error.toStdString());
  REQUIRE(s);
  std::printf(
      "Parquet: %.0f MB indexed in %.2f s: %.0f MB/s\n", double(fileBytes) / 1e6, indexing,
      double(fileBytes) / 1e6 / indexing);
  REQUIRE(s->schema.rows == BigFiles::rows);
  CHECK(s->schema.columns[1].type == ossia::val_type::INT);
  playThrough(StreamWindow::create(s, 1024), "Parquet");
}
#endif

TEST_CASE(
    "Dataset stream: a file over the memory budget is streamed by the process",
    "[dataset][stream][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("medium.csv"));
    // About 11 MB
    constexpr int64_t rows = 500'000;
    writeCsv(path, rows);

    auto& settings = ctx.settings<Dataset::Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setRecipe(csvRecipe());
    proc->setSource(path);
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    REQUIRE(proc->stream());
    CHECK(proc->stream()->schema.rows == rows);
    // The columns, without rows: two outlets
    REQUIRE(proc->table());
    CHECK(proc->table()->rows == 0);
    CHECK(proc->table()->valid());
    CHECK(proc->outlets().size() == 2);

    // The layer draws the overview of every row
    LanePlot plot;
    plot.build(proc->stream(), proc->range(), proc->outputColumns());
    CHECK(plot.laneCount() == 2);
    CHECK(plot.dataNs() == (rows - 1) * 1'000'000);

    // Played: the node of the executor reads from a window of the stream
    {
      proc->setTiming(Dataset::Timing::FollowsParent);
      auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
      plug.reload(true, score::test::base_interval(*doc));
      score::test::run_exec(plug);
      REQUIRE(plug.baseScenario());
      auto& es = *plug.contextData()->execState;
      es.bufferSize = bufferSize;
      es.sampleRate = sampleRate;
      es.modelToSamplesRatio = double(sampleRate) / flicksPerSecond;
      auto& procs = plug.baseScenario()->baseInterval().processes();
      auto it = procs.find(proc->id());
      REQUIRE(it != procs.end());
      auto n = std::dynamic_pointer_cast<dataset_node>(it->second->node);
      REQUIRE(n);
      REQUIRE(n->window());
      CHECK(n->window()->stream() == proc->stream());
      REQUIRE(waitForRow(*n->window(), 0, 10000));
      for(int64_t s = 0; s < 4096; s += bufferSize)
      {
        Fixture::clear(*n);
        static_cast<ossia::graph_node&>(*n).run(
            Fixture::tick(s, s + bufferSize), ossia::exec_state_facade{&es});
        REQUIRE(checkTick(*n, s) == expectedRows(s));
      }
      plug.clear();
    }

    // Not made into automations
    const auto conv = convertToAutomations(*proc, doc->context());
    CHECK(conv.created.empty());
    CHECK(!conv.refused.isEmpty());

    // The editor reads the rows shown by pages, and edits nothing
    {
      Editor editor{*proc, doc->context(), nullptr};
      auto& m = editor.tableModel();
      REQUIRE(m.rowCount() == rows);
      const auto cell = [&](int64_t row, int col) {
        return m.data(m.index(int(row), col), Qt::DisplayRole).toString();
      };
      for(int64_t row : {int64_t(0), int64_t(123'456), rows - 1})
      {
        INFO("row " << row);
        // The time is always there
        CHECK(cell(row, 0) == QString::number(double(row * 1'000'000) * 1e-6, 'g', 15));
        (void)cell(row, 1);
        REQUIRE(waitFor([&] { return cell(row, 1) != QStringLiteral("..."); }));
        CHECK(cell(row, 1).toFloat() == aOf(row));
        CHECK(cell(row, 2).toInt() == bOf(row));
        // Its page is kept: the rows next to it are there at once
        if(row + 1 < rows)
          CHECK(cell(row + 1, 2).toInt() == bOf(row + 1));
      }
      CHECK(m.pendingPages() == 0);
      CHECK(!(m.flags(m.index(5, 1)) & Qt::ItemIsEditable));
      CHECK(!editor.editCell(5, 0, QStringLiteral("3")));
      editor.setFilter(QStringLiteral("a > 3"));
      CHECK(m.rowCount() == rows);
    }

    // Under the budget: read whole
    settings.setMemoryBudget(1024);
    proc->reload();
    REQUIRE(waitFor([&] {
      return proc->status() == ProcessModel::Status::Ready && !proc->stream()
             && proc->table() && proc->table()->rows == rows;
    }));
    settings.setMemoryBudget(budget);
  });
}

TEST_CASE(
    "Dataset stream: a file over the budget that cannot be streamed is read whole only when asked",
    "[dataset][stream][app]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
    REQUIRE(dir.isValid());
    // About 1.6 MB of JSON: no reader streams JSON
    const QString path = dir.filePath(QStringLiteral("big.json"));
    {
      QByteArray json = "[";
      for(int i = 0; i < 40'000; i++)
        json += (i ? "," : "") + QByteArray{"{\"time\":"} + QByteArray::number(i)
                + ".5,\"value\":" + QByteArray::number(i % 97) + ",\"pad\":\"xxxx\"}";
      json += "]";
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(json);
    }
    auto& settings = ctx.settings<Dataset::Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    proc->setRecipe(r);
    proc->setSource(path);
    REQUIRE(waitFor([&] { return proc->status() != ProcessModel::Status::Loading; }));
    // Not read silently: an error that says why, with the size
    CHECK(proc->status() == ProcessModel::Status::Error);
    CHECK(!proc->table());
    CHECK(proc->wholeFileSize() > 1'000'000);
    CHECK(proc->loadError().contains("memory budget"));

    // Asked for: read whole, and again on a reload of the same file
    proc->loadWholeFile();
    REQUIRE(waitFor([&] { return proc->status() != ProcessModel::Status::Loading; }));
    REQUIRE(proc->status() == ProcessModel::Status::Ready);
    CHECK(!proc->stream());
    REQUIRE(proc->table());
    CHECK(proc->table()->rows == 40'000);
    CHECK(proc->wholeFileSize() == 0);
    proc->reload();
    REQUIRE(waitFor([&] { return proc->status() != ProcessModel::Status::Loading; }));
    CHECK(proc->status() == ProcessModel::Status::Ready);

    // Another file: asked again
    proc->setSource(path + QStringLiteral(".copy"));
    QFile::copy(path, path + QStringLiteral(".copy"));
    proc->reload();
    REQUIRE(waitFor([&] { return proc->status() != ProcessModel::Status::Loading; }));
    CHECK(proc->status() == ProcessModel::Status::Error);
    settings.setMemoryBudget(budget);
  });
}

namespace
{
//! Rows of one column read from memory; which chunks were read.
struct LoggedSource final : RowSource
{
  TablePtr table;
  int64_t chunkRows{};
  mutable std::array<std::atomic<int>, 128> reads{};
  bool read(int64_t first, int64_t count, Table& out, QString&) const override
  {
    reads[std::size_t(first / chunkRows)]++;
    prepareChunk(*table, count, out);
    return true;
  }
};
}

TEST_CASE(
    "Dataset stream: the prefetch thread reads what one request asks for",
    "[dataset][stream]")
{
  // 100 chunks of 64 rows
  constexpr int64_t n = 64;
  TableBuilder b{1};
  b.setName(0, "x");
  for(int64_t r = 0; r < 100 * n; r++)
  {
    b.time(r * 1'000'000);
    b.number(0, float(r), false);
    b.endRow();
  }
  auto src = std::make_shared<LoggedSource>();
  src->table = b.finalize();
  src->chunkRows = n;
  auto s = std::make_shared<Stream>();
  s->source = src;
  s->schema = *src->table;
  for(auto& blk : s->schema.numericBlocks)
    blk = std::vector<float>{};

  // Two requests the audio thread alternates as fast as it can: forward from
  // the start, and backward in a loop around chunk 50. A request made of the
  // parts of both (chunk 50 forward) wants chunks 52 and 53, which neither
  // of them wants.
  StreamWindow::Request a;
  a.row = 0;
  a.dir = 1;
  StreamWindow::Request back;
  back.row = 50 * n;
  back.dir = -1;
  back.loopFirst = 40 * n;
  back.loopLast = 60 * n - 1;
  const auto wa = StreamWindow::wanted(a, 100 * n, n);
  const auto wb = StreamWindow::wanted(back, 100 * n, n);
  const auto wantedByOne = [&](int64_t chunk) {
    return std::ranges::count(wa, chunk * n) + std::ranges::count(wb, chunk * n) > 0;
  };
  REQUIRE(!wantedByOne(52));

  auto w = StreamWindow::create(s, n, 2);
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  for(int64_t k = 0; std::chrono::steady_clock::now() < until; k++)
    w->update(k % 2 ? back : a);
  // Let the prefetch thread finish the requests made
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  int64_t total = 0;
  for(int64_t c = 0; c < 100; c++)
  {
    const int count = src->reads[c].load();
    total += count;
    if(count > 0 && !wantedByOne(c))
      UNSCOPED_INFO("chunk " << c << " read " << count << " times");
    CHECK((count == 0 || wantedByOne(c)));
  }
  CHECK(total > 100);
  w.reset();
}

#if defined(SCORE_DATASET_PARQUET)
// A probe shows 64 rows: it decodes and allocates for those, not for the
// whole row group they are in.
TEST_CASE("Dataset Parquet: a probe allocates for the rows it shows", "[dataset][parquet]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("group.parquet"));
  constexpr int64_t rows = 1'000'000;
  writeParquet(path, rows, rows);

  ParquetReader reader;
  QString error;
  std::optional<Probe> p;
  std::size_t largest{};
  {
    // What the decoding allocates: the file mapped, not read into memory as
    // a file under the in-memory limit is
    detail::setInMemoryFileLimit(0);
    alloc_counter::scope count;
    p = reader.probe(path, error);
    largest = count.largestAllocation();
  }
  detail::setInMemoryFileLimit(detail::defaultInMemoryFileLimit);
  INFO(error.toStdString());
  REQUIRE(p);
  CHECK(p->preview.size() == 64);
  CHECK(p->preview[63][0] == "63000000");
  // A row group's int64 column is 8 MB
  CHECK(largest < std::size_t(1) << 20);

  // Read whole, the same rows
  Progress progress;
  auto t = reader.read(path, p->suggested, progress, error);
  REQUIRE(t);
  CHECK(t->rows == rows);
}
#endif

namespace
{
//! A stream of @p columns numeric columns and @p rows rows, read from
//! @p source.
StreamPtr wideStream(int64_t columns, int64_t rows, std::shared_ptr<const RowSource> source)
{
  auto s = std::make_shared<Stream>();
  s->source = std::move(source);
  s->schema.rows = rows;
  s->schema.columns.resize(std::size_t(columns));
  for(int64_t c = 0; c < columns; c++)
    s->schema.columns[c].name = "c" + std::to_string(c);
  assignOffsets(s->schema.columns);
  return s;
}

struct FailingSource final : RowSource
{
  mutable std::atomic<int> reads{0};
  bool read(int64_t, int64_t, Table&, QString&) const override
  {
    reads++;
    return false;
  }
};
}

// A wide table's overview shares one budget between its series, and a chunk
// of its rows is about 4 MiB, however wide a row is.
TEST_CASE("Dataset stream: a wide table is held within its budgets", "[dataset][stream]")
{
  constexpr int64_t columns = 65536;
  std::vector<ColumnInfo> info(columns);
  assignOffsets(info);
  std::size_t bytes{};
  {
    alloc_counter::scope count;
    StreamStats stats{info};
    bytes = count.allocatedBytes();
  }
  CHECK(bytes < std::size_t(256) << 20);

  // The overview is still drawn, with fewer buckets
  StreamStats stats{info};
  for(int r = 0; r < 200; r++)
  {
    for(int64_t c = 0; c < columns; c++)
      stats.number(c, 0, float(r));
    stats.endRow();
  }
  Overview ov;
  stats.finish(info, ov);
  CHECK(ov.rows == 200);
  REQUIRE(ov.series.size() == columns);
  CHECK(ov.buckets() > 1);
  CHECK(ov.series[0].max.back() == 199.f);

  auto source = std::make_shared<FailingSource>();
  auto w = StreamWindow::create(wideStream(columns, 100'000, source));
  CHECK(w->chunkRows() * wideStream(columns, 1, source)->rowBytes() <= int64_t(4) << 20);
  w.reset();

  // Narrow rows: chunks of many rows, as before
  auto narrow = StreamWindow::create(wideStream(3, 100'000, source));
  CHECK(narrow->chunkRows() >= 1024);
}

namespace
{
//! Rows from memory, or an exception.
struct ThrowingSource final : RowSource
{
  mutable std::atomic<int> reads{0};
  bool read(int64_t, int64_t, Table&, QString&) const override
  {
    reads++;
    throw std::runtime_error("the disk went away");
  }
};

struct MemorySource final : RowSource
{
  TablePtr table;
  bool read(int64_t first, int64_t count, Table& out, QString&) const override
  {
    prepareChunk(*table, count, out);
    auto& v = out.numericBlocks[0].mut();
    for(int64_t r = 0; r < count; r++)
      v[r] = table->numericBlocks[0][first + r];
    return true;
  }
};
}

// The prefetch thread serves every streamed table: a source that throws
// fails its own reads, which are asked for again later, not at every wake-up,
// while the other tables go on playing.
TEST_CASE("Dataset stream: a source that throws fails only its own reads", "[dataset][stream]")
{
  TableBuilder b{1};
  b.setName(0, "x");
  for(int64_t r = 0; r < 10'000; r++)
  {
    b.number(0, float(r), false);
    b.endRow();
  }
  auto good = std::make_shared<MemorySource>();
  good->table = b.finalize();
  auto goodStream = std::make_shared<Stream>();
  goodStream->source = good;
  goodStream->schema = *good->table;
  for(auto& blk : goodStream->schema.numericBlocks)
    blk = std::vector<float>{};

  auto bad = std::make_shared<ThrowingSource>();
  auto badWindow = StreamWindow::create(wideStream(1, 10'000, bad), 1000);
  auto goodWindow = StreamWindow::create(goodStream, 1000);

  // The other table plays through
  for(int64_t row : {0, 2500, 5000, 9999})
  {
    INFO(row);
    REQUIRE(waitForRow(*goodWindow, row, 5000));
    CHECK(goodWindow->rows().numeric(0, row)[0] == float(row));
  }

  // The throwing one reports it, and is not read in a loop
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
  while(std::chrono::steady_clock::now() < until)
  {
    StreamWindow::Request r;
    badWindow->update(r);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(badWindow->failed());
  CHECK(badWindow->error() == "the disk went away");
  CHECK(bad->reads.load() >= 2);
  CHECK(bad->reads.load() <= 8);
  CHECK(badWindow->failures() == bad->reads.load());
  CHECK_FALSE(goodWindow->failed());
}

namespace
{
//! Truncated in place: the bytes at the end of a mapping of the old length
//! are no longer the file's.
void truncate(const QString& path, qint64 size)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadWrite));
  REQUIRE(f.resize(size));
}

void requireTruncatedReadFails(const Stream& s)
{
  Table out;
  QString error;
  CHECK_FALSE(s.source->read(s.schema.rows - 10, 10, out, error));
  CHECK(error == "The file changed since it was indexed");
}
}

// A streamed file is read again while it plays; rewritten in place meanwhile
// (a script saving it again), it is shorter: a read fails, it does not fault
// on pages that the file no longer has.
TEST_CASE("Dataset stream: a CSV file truncated while it plays", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("t.csv"));
  writeCsv(path, 200'000);
  Progress p;
  QString error;
  auto s = CSVReader{}.openStream(path, csvRecipe(), p, error);
  REQUIRE(s);
  Table out;
  REQUIRE(s->source->read(150'000, 10, out, error));
  CHECK(out.numericBlocks[0][0] == aOf(150'000));
  truncate(path, 4096);
  requireTruncatedReadFails(*s);
}

TEST_CASE("Dataset stream: a NPY file truncated while it plays", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("t.npy"));
  constexpr int rows = 200'000;
  {
    std::string header = "{'descr': '<f8', 'fortran_order': False, 'shape': (200000, 2), }";
    while((10 + header.size() + 1) % 64 != 0)
      header += ' ';
    header += '\n';
    std::string data = "\x93NUMPY";
    data += char(1);
    data += char(0);
    data += char(header.size() & 0xff);
    data += char(header.size() >> 8);
    data += header;
    for(int i = 0; i < rows; i++)
      for(double v : {i * 0.01, double(i % 100)})
        data.append(reinterpret_cast<const char*>(&v), sizeof(v));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(data.data(), data.size());
  }
  Recipe r;
  r.format = QStringLiteral("npy");
  r.timeColumn = 0;
  Progress p;
  QString error;
  auto s = NPYReader{}.openStream(path, r, p, error);
  REQUIRE(s);
  Table out;
  REQUIRE(s->source->read(150'000, 10, out, error));
  CHECK(out.numericBlocks[0][3] == float(150'003 % 100));
  truncate(path, 4096);
  requireTruncatedReadFails(*s);
}
