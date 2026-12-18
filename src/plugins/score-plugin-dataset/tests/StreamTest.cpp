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
#include <QFileInfo>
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

#if defined(SCORE_DATASET_ARROW)
#include <Dataset/Readers/ArrowIpc.hpp>
#include <Dataset/Readers/ArrowReader.hpp>
#include <nanoarrow/nanoarrow.h>
#include <nanoarrow/nanoarrow_ipc.h>
#endif

#include "AllocCounter.hpp"

#include <algorithm>
#include <random>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <thread>
#include <tuple>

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

#if defined(SCORE_DATASET_ARROW)
//! An Arrow IPC file of the generated rows, t_ns / a / b, by record batches
//! of @p batchRows, written with nanoarrow.
void writeArrow(const QString& path, int64_t rows, int64_t batchRows, bool lz4)
{
  ArrowError err{};
  ArrowSchema schema{};
  ArrowSchemaInit(&schema);
  REQUIRE(ArrowSchemaSetTypeStruct(&schema, 3) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetType(schema.children[0], NANOARROW_TYPE_INT64) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetName(schema.children[0], "t_ns") == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetType(schema.children[1], NANOARROW_TYPE_FLOAT) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetName(schema.children[1], "a") == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetType(schema.children[2], NANOARROW_TYPE_INT32) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetName(schema.children[2], "b") == NANOARROW_OK);

  FILE* f = std::fopen(path.toStdString().c_str(), "wb");
  REQUIRE(f);
  ArrowIpcOutputStream out{};
  REQUIRE(ArrowIpcOutputStreamInitFile(&out, f, 1) == NANOARROW_OK);
  ArrowIpcWriter w{};
  REQUIRE(ArrowIpcWriterInit(&w, &out) == NANOARROW_OK);
  if(lz4)
    REQUIRE(
        ArrowIpcWriterSetCompression(
            &w, NANOARROW_IPC_COMPRESSION_TYPE_LZ4_FRAME,
            NANOARROW_IPC_COMPRESSION_LEVEL_DEFAULT, &err)
        == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterStartFile(&w, &err) == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterWriteSchema(&w, &schema, &err) == NANOARROW_OK);

  ArrowArrayView view{};
  REQUIRE(ArrowArrayViewInitFromSchema(&view, &schema, &err) == NANOARROW_OK);
  for(int64_t first = 0; first < rows; first += batchRows)
  {
    const int64_t n = std::min(batchRows, rows - first);
    ArrowArray a{};
    REQUIRE(ArrowArrayInitFromSchema(&a, &schema, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayStartAppending(&a) == NANOARROW_OK);
    REQUIRE(ArrowArrayReserve(&a, n) == NANOARROW_OK);
    for(int64_t i = 0; i < n; i++)
    {
      const int64_t r = first + i;
      ArrowArrayAppendInt(a.children[0], r * 1'000'000);
      ArrowArrayAppendDouble(a.children[1], aOf(r));
      ArrowArrayAppendInt(a.children[2], bOf(r));
      ArrowArrayFinishElement(&a);
    }
    REQUIRE(ArrowArrayFinishBuildingDefault(&a, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayViewSetArray(&view, &a, &err) == NANOARROW_OK);
    REQUIRE(ArrowIpcWriterWriteArrayView(&w, &view, &err) == NANOARROW_OK);
    a.release(&a);
  }
  REQUIRE(ArrowIpcWriterFinalizeFile(&w, &err) == NANOARROW_OK);
  ArrowArrayViewReset(&view);
  ArrowIpcWriterReset(&w);
  schema.release(&schema);
}

Recipe arrowRecipe()
{
  Recipe r;
  r.format = QStringLiteral("arrow");
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::Nanoseconds;
  return r;
}

QString columnarFixture(const char* name)
{
  return QStringLiteral(DATASET_COLUMNAR_FIXTURES "/") + QString::fromUtf8(name);
}
#endif

#if defined(SCORE_DATASET_PARQUET)
namespace
{
//! A Parquet file of one row: a list "samples" of @p n floats, all 1,
//! compressed with ZSTD when it can be: a few bytes on disk
void writeOneLongList(const QString& path, int64_t n)
{
  carquet_error_t err = CARQUET_ERROR_INIT;
  carquet_schema_t* schema = carquet_schema_create(&err);
  REQUIRE(schema);
  REQUIRE(
      carquet_schema_add_list(
          schema, "samples", CARQUET_PHYSICAL_FLOAT, nullptr, CARQUET_REPETITION_OPTIONAL,
          0, 0)
      >= 0);
  carquet_writer_options_t opts;
  carquet_writer_options_init(&opts);
  opts.compression = CARQUET_COMPRESSION_ZSTD;
  carquet_writer_t* w = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
  if(!w)
  {
    opts.compression = CARQUET_COMPRESSION_UNCOMPRESSED;
    err = CARQUET_ERROR_INIT;
    w = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
  }
  REQUIRE(w);
  const std::vector<float> values(std::size_t(n), 1.f);
  const int32_t offsets[]{0, int32_t(n)};
  REQUIRE(
      carquet_writer_write_list_column(w, 0, 1, offsets, nullptr, values.data(), nullptr, &err)
      == CARQUET_OK);
  REQUIRE(carquet_writer_close(w) == CARQUET_OK);
  carquet_schema_free(schema);
}
}

// The entries of a list are the file's to say, up to 2^31 for one row: a
// row group whose lists decode past the memory budget is refused before
// anything is sized for them, when probed and when read; under the budget
// the same file loads.
TEST_CASE(
    "Dataset stream: a Parquet list said to hold more than the memory budget is refused",
    "[dataset][stream][parquet][limits]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-limits-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("long-list.parquet"));
  constexpr int64_t n = int64_t(1) << 20;
  writeOneLongList(path, n);

  Recipe r;
  r.format = QStringLiteral("parquet");
  r.timeColumn = -1;
  ParquetReader reader;
  Progress progress;
  QString error;
  {
    // A budget of 1 MiB: 2^20 floats and their two levels are 8 MiB decoded
    struct Budget
    {
      Budget() { detail::setMemoryBudget(int64_t(1) << 20); }
      ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
    } budget;
    const auto refused = [&](const QString& e) {
      INFO(e.toStdString());
      CHECK(e.contains(QString::number(n)));
      CHECK(e.contains(QString::number(int64_t(1) << 20)));
      CHECK(e.contains(QStringLiteral("budget")));
    };
    CHECK(!reader.probe(path, error));
    refused(error);
    error.clear();
    CHECK(!reader.read(path, r, progress, error));
    refused(error);
    // Asked for whole: read, past the budget
    detail::TableLimit whole{detail::maxDecodedBatch};
    error.clear();
    auto w = reader.read(path, r, progress, error);
    INFO(error.toStdString());
    REQUIRE(w);
    CHECK(w->rows == 1);
  }

  // The default budget: read, its row a list of 2^20 values
  error.clear();
  auto t = reader.read(path, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(t);
  REQUIRE(t->rows == 1);
  REQUIRE(t->columns.size() == 1u);
  CHECK(std::ssize(t->list(0, 0)) == n);
}
#endif

#if defined(SCORE_DATASET_ARROW)
namespace
{
//! An Arrow IPC file of one float column "x" of @p rows random values, by
//! record batches of @p batchRows, compressed with ZSTD
void writeRandomFloats(const QString& path, int64_t rows, int64_t batchRows)
{
  ArrowError err{};
  ArrowSchema schema{};
  ArrowSchemaInit(&schema);
  REQUIRE(ArrowSchemaSetTypeStruct(&schema, 1) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetType(schema.children[0], NANOARROW_TYPE_FLOAT) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetName(schema.children[0], "x") == NANOARROW_OK);
  FILE* f = std::fopen(path.toStdString().c_str(), "wb");
  REQUIRE(f);
  ArrowIpcOutputStream out{};
  REQUIRE(ArrowIpcOutputStreamInitFile(&out, f, 1) == NANOARROW_OK);
  ArrowIpcWriter w{};
  REQUIRE(ArrowIpcWriterInit(&w, &out) == NANOARROW_OK);
  REQUIRE(
      ArrowIpcWriterSetCompression(
          &w, NANOARROW_IPC_COMPRESSION_TYPE_ZSTD, NANOARROW_IPC_COMPRESSION_LEVEL_DEFAULT,
          &err)
      == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterStartFile(&w, &err) == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterWriteSchema(&w, &schema, &err) == NANOARROW_OK);
  ArrowArrayView view{};
  REQUIRE(ArrowArrayViewInitFromSchema(&view, &schema, &err) == NANOARROW_OK);
  std::mt19937 gen{42};
  std::uniform_real_distribution<float> dist{-1.f, 1.f};
  for(int64_t first = 0; first < rows; first += batchRows)
  {
    const int64_t n = std::min(batchRows, rows - first);
    ArrowArray a{};
    REQUIRE(ArrowArrayInitFromSchema(&a, &schema, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayStartAppending(&a) == NANOARROW_OK);
    REQUIRE(ArrowArrayReserve(&a, n) == NANOARROW_OK);
    for(int64_t i = 0; i < n; i++)
    {
      ArrowArrayAppendDouble(a.children[0], dist(gen));
      ArrowArrayFinishElement(&a);
    }
    REQUIRE(ArrowArrayFinishBuildingDefault(&a, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayViewSetArray(&view, &a, &err) == NANOARROW_OK);
    REQUIRE(ArrowIpcWriterWriteArrayView(&w, &view, &err) == NANOARROW_OK);
    a.release(&a);
  }
  REQUIRE(ArrowIpcWriterFinalizeFile(&w, &err) == NANOARROW_OK);
  ArrowArrayViewReset(&view);
  ArrowIpcWriterReset(&w);
  schema.release(&schema);
}

QByteArray bytesOfFile(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}

void writeBytes(const QString& path, const QByteArray& b)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  REQUIRE(f.write(b) == b.size());
}
}

// The length heading each compressed buffer is the file's to say, up to
// ZSTD's ratio of the bytes after it: a record batch that says it holds more
// than the memory budget is refused before anything is allocated for it,
// when the file is probed and when it is read.
TEST_CASE(
    "Dataset stream: a record batch said to hold more than the memory budget is refused",
    "[dataset][stream][arrow][limits]")
{
  if(!detail::arrowHasZstd())
    return;
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-limits-XXXXXX")};
  REQUIRE(dir.isValid());
  // The default memory budget
  constexpr int64_t limit = int64_t(1024) << 20;

  // 64 Ki random floats hardly compress: 256 KiB of ZSTD, which may say up
  // to 8 GiB; it says 4 GiB
  const QString path = dir.filePath(QStringLiteral("random.arrow"));
  writeRandomFloats(path, 65536, 65536);
  QByteArray bytes = bytesOfFile(path);
  constexpr int64_t floats = 65536 * 4, declared = int64_t(4) << 30;
  int patched = 0;
  for(qsizetype at = bytes.indexOf(QByteArrayView("\x28\xb5\x2f\xfd", 4)); at >= 8;
      at = bytes.indexOf(QByteArrayView("\x28\xb5\x2f\xfd", 4), at + 1))
  {
    int64_t len{};
    std::memcpy(&len, bytes.constData() + at - 8, 8);
    if(len != floats)
      continue;
    std::memcpy(bytes.data() + at - 8, &declared, 8);
    patched++;
  }
  REQUIRE(patched == 1);
  const QString hostile = dir.filePath(QStringLiteral("hostile.arrow"));
  writeBytes(hostile, bytes);

  ArrowReader reader;
  const auto refused = [&](const QString& error) {
    INFO(error.toStdString());
    CHECK(error.contains(QString::number(declared)));
    CHECK(error.contains(QString::number(limit)));
  };
  QString error;
  CHECK(!reader.probe(hostile, error));
  refused(error);
  Recipe r;
  r.format = QStringLiteral("arrow");
  r.timeColumn = -1;
  Progress progress;
  error.clear();
  CHECK(!reader.read(hostile, r, progress, error));
  refused(error);

  // 64 MiB of floats, under the budget: read
  const QString large = dir.filePath(QStringLiteral("large.arrow"));
  writeRandomFloats(large, int64_t(16) << 20, int64_t(1) << 20);
  error.clear();
  auto t = reader.read(large, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(t);
  CHECK(t->rows == int64_t(16) << 20);

  // Past a budget of 2 MiB each batch of 4 MiB is refused; asked for whole,
  // the file is read
  struct Budget
  {
    Budget() { detail::setMemoryBudget(int64_t(2) << 20); }
    ~Budget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
  } budget;
  error.clear();
  CHECK(!reader.read(large, r, progress, error));
  CHECK(error.contains("memory budget"));
  detail::TableLimit whole{detail::maxDecodedBatch};
  error.clear();
  auto w = reader.read(large, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(w);
  CHECK(w->rows == int64_t(16) << 20);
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
  QString arrow;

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
#if defined(SCORE_DATASET_ARROW)
    arrow = dir.filePath(QStringLiteral("big.arrow"));
    writeArrow(arrow, rows, 1 << 17, false);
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
    if(info.storage == Storage::Generic)
    {
      CHECK(ov.firstSeries[c] < 0);
      continue;
    }
    if(info.storage == Storage::Ragged)
    {
      // One series: the mean of the finite values of each list
      REQUIRE(ov.firstSeries[c] >= 0);
      const auto& series = ov.series[ov.firstSeries[c]];
      for(int64_t b = 0; b < ov.buckets(); b++)
      {
        bool any = false;
        float lo{}, hi{};
        for(int64_t r = b * B; r < std::min(full.rows, (b + 1) * B); r++)
        {
          double sum = 0.;
          int64_t n = 0;
          for(float f : full.list(c, r))
            if(ossia::safe_isfinite(f))
            {
              sum += f;
              n++;
            }
          if(n == 0)
            continue;
          const float mean = float(sum / double(n));
          lo = any ? std::min(lo, mean) : mean;
          hi = any ? std::max(hi, mean) : mean;
          any = true;
        }
        INFO("column " << info.name << ", bucket " << b);
        if(!any)
        {
          CHECK(ossia::safe_isnan(series.min[b]));
          continue;
        }
        REQUIRE(series.min[b] == lo);
        REQUIRE(series.max[b] == hi);
      }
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

#if defined(SCORE_DATASET_ARROW)
// Record batches of seconds [0, 1], [20, 21], [2, 3]: valid data, its rows not
// in time order. The span is that of the table read, 21 s.
TEST_CASE("Dataset stream: the time span of an Arrow IPC file not in time order", "[dataset][stream]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("unsorted.arrow");
  {
    ArrowError err{};
    ArrowSchema schema{};
    ArrowSchemaInit(&schema);
    REQUIRE(ArrowSchemaSetTypeStruct(&schema, 2) == NANOARROW_OK);
    REQUIRE(ArrowSchemaSetType(schema.children[0], NANOARROW_TYPE_INT64) == NANOARROW_OK);
    REQUIRE(ArrowSchemaSetName(schema.children[0], "t_ns") == NANOARROW_OK);
    REQUIRE(ArrowSchemaSetType(schema.children[1], NANOARROW_TYPE_FLOAT) == NANOARROW_OK);
    REQUIRE(ArrowSchemaSetName(schema.children[1], "a") == NANOARROW_OK);
    FILE* f = std::fopen(path.toStdString().c_str(), "wb");
    REQUIRE(f);
    ArrowIpcOutputStream out{};
    REQUIRE(ArrowIpcOutputStreamInitFile(&out, f, 1) == NANOARROW_OK);
    ArrowIpcWriter w{};
    REQUIRE(ArrowIpcWriterInit(&w, &out) == NANOARROW_OK);
    REQUIRE(ArrowIpcWriterStartFile(&w, &err) == NANOARROW_OK);
    REQUIRE(ArrowIpcWriterWriteSchema(&w, &schema, &err) == NANOARROW_OK);
    ArrowArrayView view{};
    REQUIRE(ArrowArrayViewInitFromSchema(&view, &schema, &err) == NANOARROW_OK);
    for(const auto& batch : {std::vector<int64_t>{0, 1}, {20, 21}, {2, 3}})
    {
      ArrowArray a{};
      REQUIRE(ArrowArrayInitFromSchema(&a, &schema, &err) == NANOARROW_OK);
      REQUIRE(ArrowArrayStartAppending(&a) == NANOARROW_OK);
      for(int64_t s : batch)
      {
        ArrowArrayAppendInt(a.children[0], s * 1'000'000'000);
        ArrowArrayAppendDouble(a.children[1], double(s));
        ArrowArrayFinishElement(&a);
      }
      REQUIRE(ArrowArrayFinishBuildingDefault(&a, &err) == NANOARROW_OK);
      REQUIRE(ArrowArrayViewSetArray(&view, &a, &err) == NANOARROW_OK);
      REQUIRE(ArrowIpcWriterWriteArrayView(&w, &view, &err) == NANOARROW_OK);
      a.release(&a);
    }
    REQUIRE(ArrowIpcWriterFinalizeFile(&w, &err) == NANOARROW_OK);
    ArrowArrayViewReset(&view);
    ArrowIpcWriterReset(&w);
    schema.release(&schema);
  }

  ArrowReader reader;
  Progress p;
  QString error;
  auto t = reader.read(path, arrowRecipe(), p, error);
  INFO(error.toStdString());
  REQUIRE(t);
  REQUIRE(t->rows == 6);
  CHECK(t->time.back() - t->time.front() == 21'000'000'000);
  CHECK(reader.timeSpan(path, arrowRecipe()) == std::optional<int64_t>{21'000'000'000});
}

TEST_CASE(
    "Dataset stream: Arrow IPC files streamed read as they load", "[dataset][stream]")
{
  ArrowReader reader;
  Progress p;
  QString error;
  auto same = [&](const QString& path, const Recipe& r) {
    INFO(path.toStdString());
    auto full = reader.read(path, r, p, error);
    INFO(error.toStdString());
    REQUIRE(full);
    auto s = reader.openStream(path, r, p, error);
    INFO(error.toStdString());
    REQUIRE(s);
    requireSameColumns(s->schema, *full);
    requireSameRows(*s, *full);
    requireOverview(*s, *full);
    return s;
  };

  SECTION("pyarrow's files: every type, nulls, 3 record batches, each codec")
  {
    // Timestamps as the time, then numbers, integers past int32, booleans,
    // text, fixed lists, lists, structs
    Recipe r;
    r.format = QStringLiteral("arrow");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::EpochMilliseconds;
    for(const auto& [f, decodable] :
        {std::pair{"table_uncompressed.feather", true},
         std::pair{"table_lz4.feather", detail::arrowHasLZ4()},
         std::pair{"table_zstd.feather", detail::arrowHasZstd()}})
    {
      if(!decodable)
        continue;
      auto s = same(columnarFixture(f), r);
      CHECK(s->schema.rows == 300);
      // Text, lists and structs count more than four bytes a row: checked
      // against what the table holds in the columnar reader test
      CHECK(reader.memoryEstimate(columnarFixture(f), r) > 300 * (8 * 4 + 8));
    }
    // Without a time column, some columns
    Recipe c;
    c.format = QStringLiteral("arrow");
    c.columns = {1, 6, 7};
    same(
        columnarFixture(
            detail::arrowHasLZ4() ? "table_lz4.feather" : "table_uncompressed.feather"),
        c);
  }

  SECTION("Batches that ranges straddle, uncompressed and LZ4")
  {
    QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
    REQUIRE(dir.isValid());
    for(bool lz4 : {false, true})
    {
      if(lz4 && !detail::arrowHasLZ4())
        continue;
      const QString path = dir.filePath(lz4 ? QStringLiteral("small_lz4.arrow")
                                            : QStringLiteral("small.arrow"));
      writeArrow(path, 100000, 7000, lz4);
      same(path, arrowRecipe());
      CHECK(reader.memoryEstimate(path, arrowRecipe()) == 100000 * (2 * 4 + 8));
    }
  }

  SECTION("Read in order: streams and dictionaries are loaded whole")
  {
    Recipe r;
    r.format = QStringLiteral("arrow");
    for(const char* f : {"table.arrows", "dictionary.feather"})
    {
      INFO(f);
      error.clear();
      CHECK(!reader.openStream(columnarFixture(f), r, p, error));
      CHECK(error.contains(QStringLiteral("read in order")));
      CHECK(reader.memoryEstimate(columnarFixture(f), r)
            == QFileInfo{columnarFixture(f)}.size());
    }
  }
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

#if defined(SCORE_DATASET_ARROW)
TEST_CASE(
    "Dataset stream: a large Arrow IPC file plays from its file", "[dataset][stream][large]")
{
  auto& files = BigFiles::instance();
  const auto fileBytes = QFileInfo{files.arrow}.size();
  ArrowReader reader;
  CHECK(reader.memoryEstimate(files.arrow, arrowRecipe()) == BigFiles::rows * 16);
  Progress p;
  QString error;
  const auto t0 = std::chrono::steady_clock::now();
  auto s = reader.openStream(files.arrow, arrowRecipe(), p, error);
  const double indexing = seconds(std::chrono::steady_clock::now() - t0);
  INFO(error.toStdString());
  REQUIRE(s);
  std::printf(
      "Arrow: %.0f MB indexed in %.2f s: %.0f MB/s\n", double(fileBytes) / 1e6, indexing,
      double(fileBytes) / 1e6 / indexing);
  REQUIRE(s->schema.rows == BigFiles::rows);
  CHECK(s->schema.columns[1].type == ossia::val_type::INT);
  CHECK(s->schema.time.back() == (BigFiles::rows - 1) * 1'000'000);
  playThrough(StreamWindow::create(s, 1024), "Arrow");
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

namespace
{
//! Blocks of 100 rows of one numeric column; after indexing, decoded with
//! another layout, as a file rewritten in place gives.
struct ChangingSource final : BlockRowSource
{
  mutable std::atomic<bool> changed{false};
  uint32_t widthAfter{2};
  Storage storageAfter{Storage::Numeric};

protected:
  TablePtr decodeBlock(int64_t b, QString&) const override
  {
    const bool c = changed.load();
    TableBuilder t{1};
    std::vector<float> v(c ? widthAfter : 1);
    for(int r = 0; r < 100; r++)
    {
      t.time((b * 100 + r) * 1'000'000);
      if(c && storageAfter == Storage::Generic)
        t.text(0, "x");
      else if(c)
        t.list(0, v);
      else
        t.number(0, float(b * 100 + r), false);
      t.endRow();
    }
    return t.finalize();
  }
};
}

// A block decoded again is copied by the layout the file was indexed with:
// another layout is a file that changed, not cells to copy.
TEST_CASE("Dataset stream: a block decoded with another layout", "[dataset][stream]")
{
  for(const auto storage : {Storage::Numeric, Storage::Generic})
  {
    auto src = std::make_shared<ChangingSource>();
    src->widthAfter = 64;
    src->storageAfter = storage;
    Progress p;
    QString error;
    auto s = BlockRowSource::index(src, 4, -1, 400, p, error);
    REQUIRE(s);
    Table out;
    REQUIRE(s->source->read(250, 20, out, error));
    CHECK(out.numericBlocks[0][5] == 255.f);
    src->changed = true;
    // Block 2 is cached: block 0 is decoded again
    Table out2;
    error.clear();
    CHECK_FALSE(s->source->read(10, 20, out2, error));
    CHECK(error == "The file changed since it was indexed");
  }
}

#if defined(SCORE_DATASET_PARQUET)
TEST_CASE("Dataset stream: a Parquet file truncated while it plays", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("t.parquet"));
  writeParquet(path, 200'000, 20'000);
  Progress p;
  QString error;
  auto s = ParquetReader{}.openStream(path, parquetRecipe(), p, error);
  INFO(error.toStdString());
  REQUIRE(s);
  Table out;
  REQUIRE(s->source->read(150'000, 10, out, error));
  CHECK(out.numericBlocks[0][0] == aOf(150'000));
  truncate(path, 4096);
  Table out2;
  error.clear();
  CHECK_FALSE(s->source->read(s->schema.rows - 10, 10, out2, error));
  CHECK_FALSE(error.isEmpty());
}
#endif

#if defined(SCORE_DATASET_ARROW)
TEST_CASE("Dataset stream: an Arrow IPC file truncated while it plays", "[dataset][stream]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-stream-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("t.arrow"));
  writeArrow(path, 200'000, 20'000, false);
  Progress p;
  QString error;
  auto s = ArrowReader{}.openStream(path, arrowRecipe(), p, error);
  INFO(error.toStdString());
  REQUIRE(s);
  Table out;
  REQUIRE(s->source->read(150'000, 10, out, error));
  CHECK(out.numericBlocks[0][0] == aOf(150'000));
  truncate(path, 4096);
  requireTruncatedReadFails(*s);
}
#endif

#if defined(SCORE_DATASET_ARROW)
// The footer of a file says where each record batch is: offset, metadata
// length and body length, each in range, their sum wrapping past 2^64 to a
// few bytes. The batch is out of the file: refused before it is read.
TEST_CASE("Dataset Arrow: record batches the footer puts out of the file", "[dataset][arrow]")
{
  QFile in{columnarFixture("table_uncompressed.feather")};
  REQUIRE(in.open(QIODevice::ReadOnly));
  const QByteArray good = in.readAll();

  // Where block 0 is described in the footer
  ArrowIpcDecoder dec{};
  ArrowError err{};
  REQUIRE(ArrowIpcDecoderInit(&dec) == NANOARROW_OK);
  const ArrowBufferView all{{good.constData()}, good.size()};
  REQUIRE(ArrowIpcDecoderVerifyFooter(&dec, all, &err) == NANOARROW_OK);
  REQUIRE(ArrowIpcDecoderDecodeFooter(&dec, all, &err) == NANOARROW_OK);
  REQUIRE(dec.footer->record_batch_blocks.size_bytes >= int64_t(sizeof(ArrowIpcFileBlock)));
  const auto block0 = *reinterpret_cast<const ArrowIpcFileBlock*>(
      dec.footer->record_batch_blocks.data);
  ArrowIpcDecoderReset(&dec);
  char pattern[12];
  std::memcpy(pattern, &block0.offset, 8);
  std::memcpy(pattern + 8, &block0.metadata_length, 4);
  const auto at = good.lastIndexOf(QByteArray(pattern, 12));
  REQUIRE(at > 0);

  const auto patched = [&](int64_t offset, int32_t meta, int64_t body) {
    QByteArray b = good;
    std::memcpy(b.data() + at, &offset, 8);
    std::memcpy(b.data() + at + 8, &meta, 4);
    std::memcpy(b.data() + at + 16, &body, 8);
    return b;
  };
  constexpr int64_t max = std::numeric_limits<int64_t>::max();
  for(const auto& [offset, meta, body] : std::vector<std::tuple<int64_t, int32_t, int64_t>>{
          {max, 16, max},
          {max - 4, 8, max - 4},
          {8, block0.metadata_length, max},
          {int64_t(good.size()) + 8, 8, 0}})
  {
    INFO(offset << " " << meta << " " << body);
    const auto b = patched(offset, meta, body);
    Progress p;
    QString error;
    Recipe r;
    CHECK_FALSE(ArrowReader::readData(std::string_view(b.constData(), b.size()), r, p, error));
    CHECK(error.contains("outside of the file"));
  }
}
#endif

#if defined(SCORE_DATASET_PARQUET)
namespace
{
struct SmallBudget
{
  SmallBudget() { detail::setMemoryBudget(int64_t(16) << 20); }
  ~SmallBudget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
};
}

// A list column of 4096 rows, the first a list of 4096 numbers and the
// others empty: 32 KiB of entries, 64 MiB once each row is as wide as the
// first. Past a budget of 16 MiB it stays a column of lists.
TEST_CASE("Dataset stream: Parquet lists all as long as one are lists past the budget", "[dataset][stream][parquet][limits]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-limits-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("one-wide.parquet"));
  constexpr int32_t n = 4096;
  {
    carquet_error_t err = CARQUET_ERROR_INIT;
    carquet_schema_t* schema = carquet_schema_create(&err);
    REQUIRE(schema);
    REQUIRE(
        carquet_schema_add_list(
            schema, "samples", CARQUET_PHYSICAL_FLOAT, nullptr, CARQUET_REPETITION_OPTIONAL,
            0, 0)
        >= 0);
    carquet_writer_options_t opts;
    carquet_writer_options_init(&opts);
    carquet_writer_t* w = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
    REQUIRE(w);
    const std::vector<float> values(std::size_t(n), 1.f);
    std::vector<int32_t> offsets(std::size_t(n) + 1, n);
    offsets[0] = 0;
    REQUIRE(
        carquet_writer_write_list_column(w, 0, n, offsets.data(), nullptr, values.data(), nullptr, &err)
        == CARQUET_OK);
    REQUIRE(carquet_writer_close(w) == CARQUET_OK);
    carquet_schema_free(schema);
  }
  Recipe r;
  r.format = QStringLiteral("parquet");
  r.timeColumn = -1;
  ParquetReader reader;
  Progress progress;
  QString error;
  {
    SmallBudget budget;
    auto t = reader.read(path, r, progress, error);
    INFO(error.toStdString());
    REQUIRE(t);
    REQUIRE(t->rows == n);
    REQUIRE(t->columns[0].storage == Storage::Ragged);
    CHECK(std::ssize(t->list(0, 0)) == n);
    CHECK(t->list(0, 1).empty());
  }
  auto t = reader.read(path, r, progress, error);
  REQUIRE(t);
  CHECK(t->columns[0].storage == Storage::Numeric);
  CHECK(t->columns[0].width == uint32_t(n));
}

// A text of 32 KiB that a dictionary repeats in 2048 rows: 64 MiB once read,
// a few KiB in the file. Refused past a budget of 16 MiB, read under the
// default one.
TEST_CASE("Dataset stream: a Parquet text repeated by its dictionary counts each row against the budget", "[dataset][stream][parquet][limits]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-limits-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("repeated.parquet"));
  constexpr int64_t n = 2048;
  std::string text(32768, 'x');
  {
    carquet_error_t err = CARQUET_ERROR_INIT;
    carquet_schema_t* schema = carquet_schema_create(&err);
    REQUIRE(schema);
    REQUIRE(
        carquet_schema_add_column(
            schema, "label", CARQUET_PHYSICAL_BYTE_ARRAY, nullptr, CARQUET_REPETITION_REQUIRED, 0, 0)
        == CARQUET_OK);
    carquet_writer_options_t opts;
    carquet_writer_options_init(&opts);
    carquet_writer_t* w = carquet_writer_create(path.toStdString().c_str(), schema, &opts, &err);
    REQUIRE(w);
    REQUIRE(carquet_writer_set_column_encoding(w, 0, CARQUET_ENCODING_RLE_DICTIONARY) == CARQUET_OK);
    std::vector<carquet_byte_array_t> cells(
        std::size_t(n), carquet_byte_array_t{reinterpret_cast<uint8_t*>(text.data()), int32_t(text.size())});
    REQUIRE(carquet_writer_write_batch(w, 0, cells.data(), n, nullptr, nullptr) == CARQUET_OK);
    REQUIRE(carquet_writer_close(w) == CARQUET_OK);
    carquet_schema_free(schema);
  }
  CHECK(QFileInfo{path}.size() < int64_t(1) << 20);
  Recipe r;
  r.format = QStringLiteral("parquet");
  r.timeColumn = -1;
  ParquetReader reader;
  Progress progress;
  QString error;
  {
    SmallBudget budget;
    CHECK(!reader.read(path, r, progress, error));
    INFO(error.toStdString());
    CHECK(error.contains("memory budget"));
  }
  error.clear();
  auto t = reader.read(path, r, progress, error);
  INFO(error.toStdString());
  REQUIRE(t);
  CHECK(t->rows == n);
  CHECK(t->value(0, n - 1) == ossia::value{text});
}
#endif

#if defined(SCORE_DATASET_ARROW)
namespace
{
struct SmallArrowBudget
{
  SmallArrowBudget() { detail::setMemoryBudget(int64_t(16) << 20); }
  ~SmallArrowBudget() { detail::setMemoryBudget(detail::defaultMemoryBudget); }
};

//! An Arrow IPC file of a text column "label": @p batches record batches of
//! @p rows rows of @p text, LZ4 compressed; or, with @p dictionary, one
//! batch whose rows all point to @p text in its dictionary
void writeTexts(
    const QString& path, const std::string& text, int64_t rows, int batches, bool dictionary)
{
  ArrowError err{};
  ArrowSchema schema{};
  ArrowSchemaInit(&schema);
  REQUIRE(ArrowSchemaSetTypeStruct(&schema, 1) == NANOARROW_OK);
  REQUIRE(ArrowSchemaSetName(schema.children[0], "label") == NANOARROW_OK);
  if(dictionary)
  {
    REQUIRE(ArrowSchemaSetType(schema.children[0], NANOARROW_TYPE_INT32) == NANOARROW_OK);
    REQUIRE(ArrowSchemaAllocateDictionary(schema.children[0]) == NANOARROW_OK);
    REQUIRE(ArrowSchemaInitFromType(schema.children[0]->dictionary, NANOARROW_TYPE_STRING) == NANOARROW_OK);
  }
  else
    REQUIRE(ArrowSchemaSetType(schema.children[0], NANOARROW_TYPE_STRING) == NANOARROW_OK);

  FILE* f = std::fopen(path.toStdString().c_str(), "wb");
  REQUIRE(f);
  ArrowIpcOutputStream out{};
  REQUIRE(ArrowIpcOutputStreamInitFile(&out, f, 1) == NANOARROW_OK);
  ArrowIpcWriter w{};
  REQUIRE(ArrowIpcWriterInit(&w, &out) == NANOARROW_OK);
  if(!dictionary)
    REQUIRE(
        ArrowIpcWriterSetCompression(
            &w, NANOARROW_IPC_COMPRESSION_TYPE_LZ4_FRAME,
            NANOARROW_IPC_COMPRESSION_LEVEL_DEFAULT, &err)
        == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterStartFile(&w, &err) == NANOARROW_OK);
  REQUIRE(ArrowIpcWriterWriteSchema(&w, &schema, &err) == NANOARROW_OK);
  ArrowArrayView view{};
  REQUIRE(ArrowArrayViewInitFromSchema(&view, &schema, &err) == NANOARROW_OK);
  const ArrowStringView sv{text.data(), int64_t(text.size())};
  for(int b = 0; b < batches; b++)
  {
    ArrowArray a{};
    REQUIRE(ArrowArrayInitFromSchema(&a, &schema, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayStartAppending(&a) == NANOARROW_OK);
    if(dictionary)
      REQUIRE(ArrowArrayAppendString(a.children[0]->dictionary, sv) == NANOARROW_OK);
    for(int64_t i = 0; i < rows; i++)
    {
      if(dictionary)
        REQUIRE(ArrowArrayAppendInt(a.children[0], 0) == NANOARROW_OK);
      else
        REQUIRE(ArrowArrayAppendString(a.children[0], sv) == NANOARROW_OK);
      REQUIRE(ArrowArrayFinishElement(&a) == NANOARROW_OK);
    }
    REQUIRE(ArrowArrayFinishBuildingDefault(&a, &err) == NANOARROW_OK);
    REQUIRE(ArrowArrayViewSetArray(&view, &a, &err) == NANOARROW_OK);
    if(dictionary)
      REQUIRE(ArrowIpcWriterWriteArrayViewWithDictionaries(&w, &view, &err) == NANOARROW_OK);
    else
      REQUIRE(ArrowIpcWriterWriteArrayView(&w, &view, &err) == NANOARROW_OK);
    a.release(&a);
  }
  REQUIRE(ArrowIpcWriterFinalizeFile(&w, &err) == NANOARROW_OK);
  ArrowArrayViewReset(&view);
  ArrowIpcWriterReset(&w);
  schema.release(&schema);
}
}

// Texts of 24 KiB: 4 record batches each of 6 MiB once decompressed, each
// under a budget of 16 MiB, 24 MiB all together; and one batch whose 2048
// rows a dictionary of one text of 32 KiB fills, 64 MiB once read. Refused
// past a budget of 16 MiB, read under the default one.
TEST_CASE("Dataset stream: Arrow texts count all their batches and their dictionary's repeats against the budget", "[dataset][stream][arrow][limits]")
{
  QTemporaryDir dir{scratchDir() + QStringLiteral("/dataset-limits-XXXXXX")};
  REQUIRE(dir.isValid());
  const QString batches = dir.filePath(QStringLiteral("batches.arrow"));
  const QString dictionary = dir.filePath(QStringLiteral("dictionary.arrow"));
  writeTexts(batches, std::string(24576, 'x'), 256, 4, false);
  writeTexts(dictionary, std::string(32768, 'y'), 2048, 1, true);
  CHECK(QFileInfo{batches}.size() < int64_t(4) << 20);
  CHECK(QFileInfo{dictionary}.size() < int64_t(1) << 20);

  Recipe r;
  r.format = QStringLiteral("arrow");
  r.timeColumn = -1;
  ArrowReader reader;
  for(const auto& [path, rows] : {std::pair{batches, int64_t(1024)}, std::pair{dictionary, int64_t(2048)}})
  {
    INFO(path.toStdString());
    Progress progress;
    QString error;
    {
      SmallArrowBudget budget;
      CHECK(!reader.read(path, r, progress, error));
      INFO(error.toStdString());
      CHECK(error.contains("memory budget"));
    }
    error.clear();
    auto t = reader.read(path, r, progress, error);
    INFO(error.toStdString());
    REQUIRE(t);
    CHECK(t->rows == rows);
    CHECK(t->value(0, rows - 1).get_type() == ossia::val_type::STRING);
  }
}
#endif
