#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessList.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <core/document/Document.hpp>
#include <core/command/CommandStack.hpp>
#include <score/application/ApplicationComponents.hpp>
#include <score/command/CommandData.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/math/safe_math.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QIODevice>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Serialization.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/Units.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <rapidjson/stringbuffer.h>
#include <tuple>
#include <rapidjson/writer.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <thread>
#include <cstring>

using namespace Dataset;

namespace
{
//! Every tier: a float column with NaN and infinities, a vec3, a ragged list
//! column, a map column and a text column, with a time column.
TablePtr makeTable(int rows)
{
  TableBuilder b{5};
  b.setName(0, "speed");
  b.setUnit(0, "m/s");
  b.setName(1, "pos");
  b.setName(2, "spectrum");
  b.setName(3, "meta");
  b.setName(4, "label");
  b.reserve(rows);
  std::vector<float> list;
  for(int r = 0; r < rows; r++)
  {
    b.time(int64_t(r) * 10'000'000 + 1'700'000'000'000'000'000);
    if(r % 7 == 3)
      b.missing(0);
    else if(r == 1)
      b.number(0, std::numeric_limits<double>::infinity(), false);
    else if(r == 2)
      b.number(0, -std::numeric_limits<double>::infinity(), false);
    else
      b.number(0, 0.1 * r + 1. / 3., false);

    const float p[3]{float(r), r * 0.5f, -r / 3.f};
    b.list(1, p);

    list.clear();
    for(int k = 0; k < (r % 5); k++)
      list.push_back(r + k / 7.f);
    b.list(2, list);

    ossia::value_map_type m;
    m.emplace_back("index", r);
    m.emplace_back("name", std::string("row ") + std::to_string(r));
    m.emplace_back("nested", std::vector<ossia::value>{1.5f, std::string("x")});
    if(r % 4 == 0)
      b.missing(3);
    else
      b.value(3, std::move(m));

    b.text(4, r % 2 ? "odd" : "even");
    b.endRow();
  }
  return b.finalize();
}

void checkTiers(const Table& t)
{
  REQUIRE(t.columns.size() == 5);
  CHECK(t.columns[0].storage == Storage::Numeric);
  CHECK(t.columns[1].storage == Storage::Numeric);
  CHECK(t.columns[1].type == ossia::val_type::VEC3F);
  CHECK(t.columns[2].storage == Storage::Ragged);
  CHECK(t.columns[3].storage == Storage::Generic);
  CHECK(t.columns[3].type == ossia::val_type::MAP);
  CHECK(t.columns[4].storage == Storage::Generic);
  CHECK(t.columns[4].type == ossia::val_type::STRING);
}

template <typename F>
bool waitFor(F&& pred, int ms = 10000)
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

struct OutletInfo
{
  int id;
  QString name;
  bool operator==(const OutletInfo&) const = default;
};

std::vector<OutletInfo> outlets(const Process::ProcessModel& p)
{
  std::vector<OutletInfo> o;
  for(auto* out : p.outlets())
    o.push_back({out->id().val(), out->name()});
  return o;
}

//! The unit each outlet declares, as ossia writes it
std::vector<QString> outletUnits(const Process::ProcessModel& p)
{
  std::vector<QString> u;
  for(auto* out : p.outlets())
  {
    const auto& unit = out->unit().get();
    const auto t = unit ? ossia::get_pretty_unit_text(unit) : std::string_view{};
    u.push_back(QString::fromUtf8(t.data(), qsizetype(t.size())));
  }
  return u;
}

void checkProperties(const ProcessModel& a, const ProcessModel& b)
{
  CHECK(a.source() == b.source());
  CHECK(a.recipe() == b.recipe());
  CHECK(a.storage() == b.storage());
  CHECK(a.timing() == b.timing());
  CHECK(a.interpolation() == b.interpolation());
  CHECK(a.missing() == b.missing());
  CHECK(a.selectedColumns() == b.selectedColumns());
  CHECK(a.rowOutput() == b.rowOutput());
  CHECK(a.range() == b.range());
  CHECK(a.maxEventsPerTick() == b.maxEventsPerTick());
  CHECK(a.viewMode() == b.viewMode());
  CHECK(a.stripDelta() == b.stripDelta());
  CHECK(a.editorReading() == b.editorReading());
  CHECK(a.timeOutput() == b.timeOutput());
  CHECK(a.rowIndexOutput() == b.rowIndexOutput());
  CHECK(outlets(a) == outlets(b));
  // Not saved with the ports: declared again on load
  CHECK(outletUnits(a) == outletUnits(b));
  CHECK(a.speed().id().val() == ProcessModel::speedId);
  CHECK(b.speed().id().val() == ProcessModel::speedId);
  CHECK(b.loop().id().val() == ProcessModel::loopId);
  CHECK(b.position().id().val() == ProcessModel::positionId);
}

void setNonDefaults(ProcessModel& p)
{
  Recipe r;
  r.format = "csv";
  r.delimiter = ';';
  r.header = true;
  r.skipRows = 2;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::EpochMilliseconds;
  r.rate = 25.;
  r.columns = {3, 1};
  r.maxRows = 1000;
  p.setRecipe(r);
  p.setTiming(Timing::Internal);
  p.setInterpolation(Interpolation::Cubic);
  p.setMissing(MissingPolicy::Flag);
  p.setRowOutput(RowOutput::Map);
  p.setRange({3, 17});
  p.setMaxEventsPerTick(4);
  p.setViewMode(ViewMode::Rows);
  p.setStripDelta(true);
  // Apart from the layer's
  p.setEditorReading({ViewMode::Strip, false});
  p.setTimeOutput(TimeOutput::Seconds);
  p.setRowIndexOutput(true);
  p.setSelectedColumns({4, 0, 2, 3});
}

QByteArray processJson(const Process::ProcessModel& p)
{
  JSONReader reader;
  reader.readFrom(p);
  return reader.toByteArray();
}

ProcessModel* fromJson(const QByteArray& json, const score::DocumentContext& ctx, QObject* owner)
{
  const rapidjson::Document jdoc = readJson(json);
  JSONWriter writer{jdoc};
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  return dynamic_cast<ProcessModel*>(deserialize_interface(pl, writer, ctx, owner));
}

ProcessModel* fromBytes(const QByteArray& bytes, const score::DocumentContext& ctx, QObject* owner)
{
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  return dynamic_cast<ProcessModel*>(
      deserialize_interface(pl, DataStream::Deserializer{bytes}, ctx, owner));
}
}

TEST_CASE("Dataset table encodings round trip bit for bit", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(int rows : {0, 9, 2000})
    {
      INFO("rows: " << rows);
      auto t = makeTable(rows);
      REQUIRE(t->valid());
      if(rows > 0)
        checkTiers(*t);

      // JSON: arrays below the cell limit, base64 above
      JSONReader r;
      serializeTable(r, *t);
      const QByteArray json = r.toByteArray();
      const bool asArrays = rows * 5 < jsonArrayCellLimit;
      CHECK(json.contains("\"Numeric\":[[") == asArrays);
      CHECK(json.contains("\"Numeric\":[\"") == !asArrays);

      const auto doc = readJson(json);
      auto back = deserializeTable(doc);
      REQUIRE(back);
      CHECK(back->time == t->time);
      CHECK(back->columns == t->columns);
      CHECK(back->ragged == t->ragged);
      CHECK(back->generic == t->generic);
      CHECK(sameContents(*t, *back));

      // DataStream
      QByteArray bytes;
      {
        DataStreamReader w{&bytes};
        serializeTable(w, *t);
      }
      DataStreamWriter rd{bytes};
      auto back2 = deserializeTable(rd);
      REQUIRE(back2);
      CHECK(sameContents(*t, *back2));
    }

    // A NaN and the infinities in the JSON arrays
    auto t = makeTable(9);
    JSONReader r;
    serializeTable(r, *t);
    auto back = deserializeTable(readJson(r.toByteArray()));
    REQUIRE(back);
    CHECK(ossia::safe_isnan(back->numeric(0, 3)[0]));
    CHECK(back->numeric(0, 1)[0] == std::numeric_limits<float>::infinity());
    CHECK(back->numeric(0, 2)[0] == -std::numeric_limits<float>::infinity());
    CHECK(back->numeric(0, 5)[0] == float(0.5 + 1. / 3.));
    ossia::value_map_type m;
    m.emplace_back("index", 5);
    m.emplace_back("name", std::string("row 5"));
    m.emplace_back("nested", std::vector<ossia::value>{1.5f, std::string("x")});
    CHECK(back->any(3, 5) == ossia::value{m});
    CHECK(!back->any(3, 4).valid());
    CHECK(back->list(2, 4).size() == 4);
  });
}

namespace
{
//! Keeps what is written; a large write as its size, first and last bytes,
//! after checking that the bytes between are zeros.
class Recorder final : public QIODevice
{
public:
  struct Segment
  {
    QByteArray bytes;
    qint64 size{};
  };
  std::vector<Segment> segments;
  qint64 total{};
  bool zeros{true};
  static constexpr qint64 edge = 16;

  Recorder() { open(QIODevice::WriteOnly | QIODevice::Unbuffered); }

  //! The recorded stream, played back.
  class Player;

protected:
  qint64 readData(char*, qint64) override { return -1; }
  qint64 writeData(const char* d, qint64 n) override
  {
    total += n;
    if(n <= 4 * edge)
    {
      if(segments.empty() || segments.back().size)
        segments.emplace_back();
      segments.back().bytes.append(d, n);
      return n;
    }
    static const std::vector<char> zero(1 << 16);
    for(qint64 at = edge; at < n - edge && zeros;)
    {
      const qint64 k = std::min<qint64>(zero.size(), n - edge - at);
      zeros = std::memcmp(d + at, zero.data(), k) == 0;
      at += k;
    }
    Segment s;
    s.size = n;
    s.bytes.append(d, edge);
    s.bytes.append(d + n - edge, edge);
    segments.push_back(std::move(s));
    return n;
  }
};

class Recorder::Player final : public QIODevice
{
public:
  explicit Player(const Recorder& r)
      : m_rec{r}
  {
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
  }
  qint64 size() const override { return m_rec.total; }

protected:
  qint64 writeData(const char*, qint64) override { return -1; }
  qint64 readData(char* out, qint64 n) override
  {
    qint64 at = pos(), done = 0;
    qint64 start = 0;
    for(const auto& s : m_rec.segments)
    {
      const qint64 len = s.size ? s.size : s.bytes.size();
      if(at < start + len && done < n)
      {
        const qint64 off = at - start;
        const qint64 k = std::min(len - off, n - done);
        if(!s.size)
          std::memcpy(out + done, s.bytes.constData() + off, k);
        else
        {
          std::memset(out + done, 0, k);
          for(qint64 i = 0; i < k; i++)
          {
            const qint64 b = off + i;
            if(b < edge)
              out[done + i] = s.bytes[b];
            else if(b >= len - edge)
              out[done + i] = s.bytes[edge + (b - (len - edge))];
            else
              i = std::max(i, len - edge - off - 1);
          }
        }
        done += k;
        at += k;
      }
      start += len;
    }
    return done;
  }

private:
  const Recorder& m_rec;
};
}

// A numeric block of 2 GiB is written whole and read back: its size does not
// go through an int. 64-bit only: such a block does not fit a 32-bit process.
TEST_CASE(
    "Dataset table: a block of 2 GiB through the binary format",
    "[dataset][serialization][large]")
{
  if constexpr(sizeof(void*) < 8)
    return;
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    constexpr int64_t rows = int64_t(1) << 29;
    Recorder rec;
    {
      auto t = std::make_shared<Table>();
      t->rows = rows;
      t->rate = 1.;
      ColumnInfo c;
      c.name = "big";
      c.storage = Storage::Numeric;
      c.type = ossia::val_type::FLOAT;
      c.width = 1;
      t->columns.push_back(c);
      std::vector<float> v(rows);
      v.front() = 1.5f;
      v.back() = -2.5f;
      t->numericBlocks.emplace_back(std::move(v));
      REQUIRE(t->valid());

      DataStreamReader w{&rec};
      serializeTable(w, *t);
      CHECK(w.stream().stream.status() == QDataStream::Ok);
    }
    CHECK(rec.zeros);
    REQUIRE(rec.total > rows * qint64(sizeof(float)));

    Recorder::Player play{rec};
    DataStreamWriter r{&play};
    auto back = deserializeTable(r);
    REQUIRE(back);
    REQUIRE(back->rows == rows);
    REQUIRE(back->numericBlocks.size() == 1);
    const auto& b = back->numericBlocks[0].get();
    REQUIRE(int64_t(b.size()) == rows);
    CHECK(b.front() == 1.5f);
    CHECK(b.back() == -2.5f);
    CHECK(b[rows / 2] == 0.f);
    CHECK(b[rows - 2] == 0.f);
  });
}

TEST_CASE("Dataset table: malformed documents give no table", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto t = makeTable(9);
    JSONReader r;
    serializeTable(r, *t);
    const std::string json = r.toByteArray().toStdString();

    auto broken = [&](std::string_view from, std::string_view to) {
      auto s = json;
      const auto p = s.find(from);
      REQUIRE(p != std::string::npos);
      s.replace(p, from.size(), to);
      CHECK(!deserializeTable(readJson(QByteArray::fromStdString(s))));
    };
    broken("\"Rows\":9", "\"Rows\":10");
    broken("\"Rows\":9", "\"Rows\":-1");
    broken("\"Rows\":9", "\"Rows\":\"9\"");
    broken("\"Numeric\":[[", "\"Numeric\":[[1,");
    broken("\"Numeric\":[[", "\"Numeric\":[[],[");
    broken("\"Numeric\":[", "\"Nope\":[");
    broken("\"Offsets\":[0", "\"Offsets\":[1");
    broken("\"Columns\":[", "\"Columns\":{},\"X\":[");
    broken("\"Storage\":2", "\"Storage\":7");
    broken("\"Type\":9", "\"Type\":42");
    broken("\"Offset\":0", "\"Offset\":3");
    broken("\"Generic\":[[", "\"Generic\":[[1,");

    CHECK(!deserializeTable(readJson("[]")));
    CHECK(!deserializeTable(readJson("{}")));

    // Base64 that is not base64, or not a whole number of floats
    auto big = makeTable(2000);
    JSONReader rb;
    serializeTable(rb, *big);
    std::string bj = rb.toByteArray().toStdString();
    const auto p = bj.find("\"Numeric\":[\"");
    REQUIRE(p != std::string::npos);
    auto s1 = bj;
    s1.insert(p + 12, "!!");
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(s1))));
    auto s2 = bj;
    s2.insert(p + 12, "AAAA");
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(s2))));

    // Truncated binary data. Not past the generic values: score's value
    // deserializer checks delimiters itself, and stops in the debugger.
    QByteArray bytes;
    {
      DataStreamReader w{&bytes};
      serializeTable(w, *big);
    }
    REQUIRE(bytes.size() > 50000);
    for(int cut : {4, 20, 1000, 30000})
    {
      DataStreamWriter rd{bytes.left(cut)};
      CHECK(!deserializeTable(rd));
    }
  });
}

// Rows and widths are the document's to choose: 2^62 rows of 4 floats is 2^64
// floats, which wraps to the size of an empty block. A table with such
// sizes gives rows backed by nothing; it is not loaded, also in a process.
TEST_CASE("Dataset table: sizes that wrap give no table", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const std::string wraps
        = R"({"Rows":4611686018427387904,"Rate":1.0,"Columns":[)"
          R"({"Name":"p","Unit":"","Storage":0,"Type":4,"Width":4,"Offset":0}],)"
          R"("Numeric":[[]],"Ragged":[],"Generic":[]})";
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(wraps))));

    // The same table with its 2 rows: loads
    const std::string fine
        = R"({"Rows":2,"Rate":1.0,"Columns":[)"
          R"({"Name":"p","Unit":"","Storage":0,"Type":4,"Width":4,"Offset":0}],)"
          R"("Numeric":[[1,2,3,4,5,6,7,8]],"Ragged":[],"Generic":[]})";
    auto t = deserializeTable(readJson(QByteArray::fromStdString(fine)));
    REQUIRE(t);
    CHECK(t->value(0, 1) == ossia::value{ossia::vec4f{5.f, 6.f, 7.f, 8.f}});

    // A ragged column of as many rows as an int64 holds: rows + 1 offsets
    const std::string ragged
        = R"({"Rows":9223372036854775807,"Rate":1.0,"Columns":[)"
          R"({"Name":"l","Unit":"","Storage":1,"Type":8,"Width":0,"Offset":0}],)"
          R"("Numeric":[],"Ragged":[{"Values":[],"Offsets":[0]}],"Generic":[]})";
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(ragged))));

    // A width the type does not have: vec3 of 2 floats, int of 2
    const auto typed = [](int type, int width, std::string_view values) {
      return R"({"Rows":1,"Rate":1.0,"Columns":[{"Name":"p","Unit":"","Storage":0,"Type":)"
             + std::to_string(type) + R"(,"Width":)" + std::to_string(width)
             + R"(,"Offset":0}],"Numeric":[[)" + std::string(values)
             + R"(]],"Ragged":[],"Generic":[]})";
    };
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(typed(3, 2, "1,2")))));
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(typed(1, 2, "1,2")))));
    CHECK(deserializeTable(readJson(QByteArray::fromStdString(typed(2, 2, "1,2")))));
    CHECK(deserializeTable(readJson(QByteArray::fromStdString(typed(8, 5, "1,2,3,4,5")))));

    // In an embedded process
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(deserializeTable(readJson(QByteArray::fromStdString(fine))));
    REQUIRE(proc.table());
    std::string json = processJson(proc).toStdString();
    const auto from = json.find(R"("Rows":2,)");
    REQUIRE(from != std::string::npos);
    const auto to = json.find(R"("Ragged")", from);
    REQUIRE(to != std::string::npos);
    json.replace(from, to - from, wraps.substr(1, wraps.find(R"("Ragged")") - 1));
    auto clone = fromJson(QByteArray::fromStdString(json), doc->context(), owner);
    REQUIRE(clone);
    CHECK(!clone->table());
    CHECK(clone->storage() == StorageMode::Embedded);
    delete clone;
  });
}

// Numeric columns side by side in one row-major block ("Stride", "Block") was
// the layout of an intermediate version that no release saved: such a table
// is not read.
TEST_CASE(
    "Dataset table: numeric columns not in blocks of their own give no table",
    "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const std::string columns
        = R"([{"Name":"a","Unit":"s","Storage":0,"Type":0,"Width":1,"Offset":0},)"
          R"({"Name":"v","Unit":"","Storage":0,"Type":2,"Width":2,"Offset":1}])";
    const std::string json = R"({"Rows":2,"Rate":1.0,"Stride":3,"Time":[0,10],"Columns":)"
                             + columns
                             + R"(,"Block":[0.5,1,2,1.5,3,4],"Ragged":[],"Generic":[]})";
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(json))));

    // The same table in the current layout is read
    const std::string current
        = R"({"Rows":2,"Rate":1.0,"Time":[0,10],"Columns":)" + columns
          + R"(,"Numeric":[[0.5,1.5],[1,2,3,4]],"Ragged":[],"Generic":[]})";
    auto t = deserializeTable(readJson(QByteArray::fromStdString(current)));
    REQUIRE(t);
    CHECK(t->value(1, 1) == ossia::value{ossia::vec2f{3.f, 4.f}});
  });
}

TEST_CASE("Dataset process: the Max gap control, saved and added to older documents", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    CHECK(proc.maxGap().value() == ossia::value{4096});
    proc.maxGap().setValue(12);

    std::unique_ptr<ProcessModel> back{fromJson(processJson(proc), dc, owner)};
    REQUIRE(back);
    CHECK(back->maxGap().value() == ossia::value{12});
    std::unique_ptr<ProcessModel> back2{
        fromBytes(score::marshall<DataStream>(static_cast<Process::ProcessModel&>(proc)), dc, owner)};
    REQUIRE(back2);
    CHECK(back2->maxGap().value() == ossia::value{12});

    // Saved before it existed: Speed, Loop and Position only
    rapidjson::Document old = readJson(processJson(proc));
    auto& inlets = old["Inlets"];
    REQUIRE(inlets.IsArray());
    REQUIRE(inlets.Size() == 4);
    inlets.PopBack();
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
    old.Accept(wr);
    std::unique_ptr<ProcessModel> older{
        fromJson(QByteArray{buf.GetString(), qsizetype(buf.GetSize())}, dc, owner)};
    REQUIRE(older);
    REQUIRE(older->inlets().size() == 4);
    CHECK(older->inlets()[3] == &older->maxGap());
    CHECK(older->maxGap().value() == ossia::value{4096});
  });
}

TEST_CASE("Dataset process: the editor's reading, saved, and that of older documents", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    CHECK(proc.editorReading() == Reading{});
    proc.setViewMode(ViewMode::Rows);
    proc.setEditorReading({ViewMode::Strip, true});
    // Never Rows: the editor's grid is the rows
    {
      ProcessModel other{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{2}, owner};
      other.setEditorReading({ViewMode::Rows, false});
      CHECK(other.editorReading() == Reading{});
    }

    std::unique_ptr<ProcessModel> json{fromJson(processJson(proc), dc, owner)};
    REQUIRE(json);
    CHECK(json->editorReading() == Reading{ViewMode::Strip, true});
    CHECK(json->viewMode() == ViewMode::Rows);
    std::unique_ptr<ProcessModel> bytes{
        fromBytes(score::marshall<DataStream>(static_cast<Process::ProcessModel&>(proc)), dc, owner)};
    REQUIRE(bytes);
    CHECK(bytes->editorReading() == Reading{ViewMode::Strip, true});

    // Saved when the editor followed the layer: the layer's reading, as shown
    // then; Rows was Curves in the editor
    for(auto [mode, delta, expected] :
        {std::tuple{ViewMode::Strip, true, Reading{ViewMode::Strip, true}},
         std::tuple{ViewMode::Rows, false, Reading{}}})
    {
      proc.setViewMode(mode);
      proc.setStripDelta(delta);
      rapidjson::Document old = readJson(processJson(proc));
      old.RemoveMember("EditorViewMode");
      old.RemoveMember("EditorStripDelta");
      rapidjson::StringBuffer buf;
      rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
      old.Accept(wr);
      std::unique_ptr<ProcessModel> older{
          fromJson(QByteArray{buf.GetString(), qsizetype(buf.GetSize())}, dc, owner)};
      REQUIRE(older);
      CHECK(older->editorReading() == expected);
    }
  });
}

TEST_CASE("Dataset process: embedded table round trip", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    for(int rows : {9, 2000})
    {
      INFO("rows: " << rows);
      ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
      CHECK(proc.outlets().empty());
      proc.setStorage(StorageMode::Embedded);
      auto table = makeTable(rows);
      proc.setTable(table);

      // One outlet per column, ids from the column index, OSC-friendly names
      CHECK(
          outlets(proc)
          == std::vector<OutletInfo>{
              {1000, "speed"}, {1001, "pos"}, {1002, "spectrum"}, {1003, "meta"},
              {1004, "label"}});
      CHECK(proc.outlets()[0]->description().contains("m/s"));
      // The speed in m/s converts to the unit of what it is sent to
      CHECK(
          outletUnits(proc)
          == std::vector<QString>{"speed.m/s", {}, {}, {}, {}});

      setNonDefaults(proc);
      CHECK(
          outlets(proc)
          == std::vector<OutletInfo>{
              {1004, "label"},
              {1000, "speed"},
              {1002, "spectrum"},
              {1003, "meta"},
              {ProcessModel::rowOutletId, "Row"},
              {ProcessModel::flagsOutletId, "Flags"},
              {ProcessModel::timeOutletId, "Time"},
              {ProcessModel::rowIndexOutletId, "Index"}});
      CHECK(
          outletUnits(proc)
          == std::vector<QString>{{}, "speed.m/s", {}, {}, {}, {}, "time.second", {}});
      // The recipe changed, but an embedded table is not read again
      CHECK(proc.status() == ProcessModel::Status::Ready);
      CHECK(proc.table() == table);

      const Process::ProcessModel& base = proc;

      {
        const QByteArray json = processJson(base);
        CHECK(json.contains("\"Table\""));
        auto clone = fromJson(json, doc->context(), owner);
        REQUIRE(clone);
        checkProperties(proc, *clone);
        REQUIRE(clone->table());
        CHECK(sameContents(*table, *clone->table()));
        CHECK(clone->status() == ProcessModel::Status::Ready);
        CHECK(processJson(*clone) == json);
        delete clone;
      }
      {
        const QByteArray bytes = score::marshall<DataStream>(base);
        auto clone = fromBytes(bytes, doc->context(), owner);
        REQUIRE(clone);
        checkProperties(proc, *clone);
        REQUIRE(clone->table());
        CHECK(sameContents(*table, *clone->table()));
        const Process::ProcessModel& clone_base = *clone;
        CHECK(score::marshall<DataStream>(clone_base) == bytes);
        delete clone;
      }
    }
  });
}

TEST_CASE("Dataset process: a recipe of sample indices is kept", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(makeTable(9));
    Recipe r = proc.recipe();
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::SampleIndex;
    r.rate = 44100.;
    proc.setRecipe(r);

    const Process::ProcessModel& base = proc;
    const QByteArray json = processJson(base);
    auto a = fromJson(json, doc->context(), owner);
    REQUIRE(a);
    CHECK(a->recipe().timeUnit == TimeUnit::SampleIndex);
    CHECK(a->recipe().rate == 44100.);
    delete a;

    auto b = fromBytes(score::marshall<DataStream>(base), doc->context(), owner);
    REQUIRE(b);
    CHECK(b->recipe() == r);
    delete b;
  });
}

// The order of the rows is saved with the recipe; a document saved before it
// was a choice has no "Order": sorted, as its table was read.
TEST_CASE("Dataset process: the order of the rows is saved; older documents sorted", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    for(int o = 0; o <= int(lastRowOrder); o++)
    {
      const auto order = RowOrder(o);
      INFO("order " << int(order));
      ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
      proc.setStorage(StorageMode::Embedded);
      proc.setTable(makeTable(9));
      Recipe r = proc.recipe();
      r.timeColumn = 0;
      r.order = order;
      proc.setRecipe(r);

      const Process::ProcessModel& base = proc;
      const QByteArray json = processJson(base);
      const QByteArray key = QByteArray{"\"Order\":"} + QByteArray::number(int(order));
      CHECK(json.contains(key));
      auto a = fromJson(json, doc->context(), owner);
      REQUIRE(a);
      CHECK(a->recipe() == r);
      delete a;
      auto b = fromBytes(score::marshall<DataStream>(base), doc->context(), owner);
      REQUIRE(b);
      CHECK(b->recipe() == r);
      delete b;

      // Saved before: no order, sorted
      QByteArray older = json;
      older.replace(key, "\"Older\":0");
      REQUIRE(!older.contains("\"Order\""));
      auto c = fromJson(older, doc->context(), owner);
      REQUIRE(c);
      CHECK(c->recipe().order == RowOrder::Sorted);
      CHECK(c->recipe().timeColumn == 0);
      delete c;
    }
  });
}

// Under RowNumber the reader reads the time column as a column, first when
// the columns are listed, and no time.
TEST_CASE("Dataset recipe: read by row number", "[dataset][serialization]")
{
  Recipe r;
  r.timeColumn = 2;
  CHECK(readRecipe(r) == r);
  CHECK(timeColumnInTable(r) == -1);
  r.order = RowOrder::AsStored;
  CHECK(readRecipe(r) == r);
  r.order = RowOrder::RowNumber;
  Recipe read = readRecipe(r);
  CHECK(read.timeColumn == -1);
  CHECK(read.columns.empty());
  CHECK(timeColumnInTable(r) == 2);
  r.columns = {4, 0};
  read = readRecipe(r);
  CHECK(read.columns == std::vector<int>{2, 4, 0});
  CHECK(timeColumnInTable(r) == 0);
  r.timeColumn = -1;
  CHECK(readRecipe(r) == r);
  CHECK(timeColumnInTable(r) == -1);
}

TEST_CASE("Dataset process: referenced file reloads", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("data.csv");
    score::test::write_file(
        path, "time,x,name\n0,1.5,a\n0.25,2,b\n0.5,,c\n0.75,4.25,d\n");

    Recipe recipe;
    recipe.format = "csv";
    recipe.timeColumn = 0;
    recipe.timeUnit = TimeUnit::Seconds;

    Progress progress;
    QString error;
    const auto expected = CSVReader{}.read(path, recipe, progress, error);
    REQUIRE(expected);

    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setRecipe(recipe);
    proc.setSource(path);
    CHECK(proc.status() == ProcessModel::Status::Loading);
    REQUIRE(waitFor([&] { return proc.status() == ProcessModel::Status::Ready; }));
    REQUIRE(proc.table());
    CHECK(sameContents(*expected, *proc.table()));
    CHECK(outlets(proc) == std::vector<OutletInfo>{{1000, "x"}, {1001, "name"}});

    proc.setSelectedColumns({1});
    proc.setRange({1, 2});
    CHECK(outlets(proc) == std::vector<OutletInfo>{{1001, "name"}});

    const Process::ProcessModel& base = proc;
    auto check_clone = [&](ProcessModel* clone) {
      REQUIRE(clone);
      // The ports come with the document, before the file is read again
      CHECK(outlets(*clone) == outlets(proc));
      CHECK(!clone->table());
      REQUIRE(waitFor([&] { return clone->status() == ProcessModel::Status::Ready; }));
      REQUIRE(clone->table());
      CHECK(sameContents(*expected, *clone->table()));
      checkProperties(proc, *clone);
    };

    {
      const QByteArray json = processJson(base);
      CHECK(!json.contains("\"Table\""));
      auto clone = fromJson(json, doc->context(), owner);
      check_clone(clone);
      delete clone;
    }
    {
      auto clone = fromBytes(score::marshall<DataStream>(base), doc->context(), owner);
      check_clone(clone);
      delete clone;
    }

    // A file that is gone is an error, not a crash
    ProcessModel missing{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{2}, owner};
    missing.setSource(dir.filePath("nope.csv"));
    REQUIRE(waitFor([&] { return missing.status() == ProcessModel::Status::Error; }));
    CHECK(!missing.loadError().isEmpty());
    CHECK(!missing.table());

    // A reload that is overtaken by another one does not install its table
    ProcessModel twice{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{3}, owner};
    twice.setSource(path);
    const QString other = dir.filePath("other.csv");
    score::test::write_file(other, "a\n1\n2\n3\n");
    twice.setSource(other);
    REQUIRE(waitFor([&] { return twice.status() == ProcessModel::Status::Ready; }));
    QCoreApplication::processEvents();
    REQUIRE(twice.table());
    CHECK(twice.table()->rows == 3);
    CHECK(twice.table()->columns.size() == 1);
  });
}

namespace
{
//! Reads that wait until released, then give one row whatever was asked:
//! a read that ends after the process moved on.
struct HeldReader final : Reader
{
  SCORE_CONCRETE("c4f0e2a7-1b9d-4f3e-8a2c-6d5e7f9a0b31")
public:
  static inline std::atomic_bool released{};
  static inline std::atomic_bool honourCancel{};
  static inline std::atomic_int started{};
  static inline std::atomic_int ended{};

  QString format() const noexcept override { return QStringLiteral("held"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("held")}; }
  std::optional<Probe> probe(const QString&, QString& error) const override
  {
    error = QStringLiteral("not probed in this test");
    return {};
  }
  TablePtr read(const QString&, const Recipe&, Progress& progress, QString& error)
      const override
  {
    started++;
    while(!released)
      QThread::msleep(1);
    TablePtr t;
    if(honourCancel && progress.cancelled())
      error = QStringLiteral("Cancelled");
    else
    {
      TableBuilder b{1};
      b.setName(0, "held");
      b.number(0, 42., true);
      b.endRow();
      t = b.finalize();
    }
    ended++;
    return t;
  }
};

void registerHeldReader(const score::GUIApplicationContext& ctx)
{
  auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
  if(!readers.forFormat(QStringLiteral("held")))
    readers.insert(std::make_unique<HeldReader>());
}

//! The read of `file` started by `start`, held; then `then`, then released:
//! what the read gave has been delivered to the process.
template <typename Start, typename Then>
void overtake(Start start, Then then)
{
  HeldReader::released = false;
  const int started = HeldReader::started;
  const int ended = HeldReader::ended;
  start();
  REQUIRE(waitFor([&] { return HeldReader::started == started + 1; }));
  then();
  HeldReader::released = true;
  REQUIRE(waitFor([&] { return HeldReader::ended == ended + 1; }));
  // Its result is posted to the GUI thread
  for(int i = 0; i < 20; i++)
  {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
}
}

// The read of a file the process no longer reads is not installed: not when
// the source is cleared (the undo of a first file chosen), nor when a file
// that no reader takes is chosen. A cleared source leaves no table, as the
// document saved then would, and does not stay Loading.
TEST_CASE(
    "Dataset process: a read overtaken by a clear or another file is not installed",
    "[dataset][serialization][async]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerHeldReader(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.filePath("data.held");
    score::test::write_file(file, "x");

    for(bool honour : {false, true})
    {
      INFO("the read sees its cancel: " << honour);
      HeldReader::honourCancel = honour;
      ProcessModel p{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
      overtake([&] { p.setSource(file); }, [&] {
        CHECK(p.status() == ProcessModel::Status::Loading);
        p.setSource(QString{});
      });
      CHECK(!p.table());
      CHECK(p.status() == ProcessModel::Status::Empty);
      CHECK(p.outlets().empty());

      // Then a file with a table, then one no reader takes: the error
      // stays, the table of the file overtaken does not come
      overtake([&] { p.setSource(file); }, [] {});
      REQUIRE(p.table());
      REQUIRE(p.table()->rows == 1);
      const TablePtr before = p.table();
      overtake([&] { p.setSource(dir.filePath("other.held")); }, [&] {
        p.setSource(dir.filePath("data.nothing"));
        CHECK(p.status() == ProcessModel::Status::Error);
      });
      CHECK(p.status() == ProcessModel::Status::Error);
      CHECK(p.table() == before);
    }
  });
}

TEST_CASE("Dataset process: malformed process document", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(makeTable(9));
    std::string json = processJson(proc).toStdString();

    auto edit = [&](std::string_view from, std::string_view to) {
      auto s = json;
      const auto p = s.find(from);
      REQUIRE(p != std::string::npos);
      s.replace(p, from.size(), to);
      return QByteArray::fromStdString(s);
    };

    // A table that does not hold together is dropped; the rest loads
    auto clone = fromJson(edit("\"Rows\":9", "\"Rows\":12"), doc->context(), owner);
    REQUIRE(clone);
    CHECK(!clone->table());
    CHECK(clone->storage() == StorageMode::Embedded);
    CHECK(outlets(*clone) == outlets(proc));
    delete clone;

    // Values out of range fall back to the defaults
    clone = fromJson(
        edit("\"Timing\":0", "\"Timing\":99"), doc->context(), owner);
    REQUIRE(clone);
    CHECK(clone->timing() == Timing::FollowsParent);
    REQUIRE(clone->table());
    delete clone;

    clone = fromJson(edit("\"Recipe\":{", "\"Recipe\":[],\"X\":{"), doc->context(), owner);
    REQUIRE(clone);
    CHECK(clone->recipe() == Recipe{});
    delete clone;
  });
}

TEST_CASE("Dataset process in a document: save and load", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);

    // Through the commands, as the inspector will
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    CHECK(proc->storage() == StorageMode::Embedded);
    auto table = makeTable(50);
    proc->setTable(table);
    disp.submit(new SetSelectedColumns{*proc, std::vector<int>{3, 2}, doc->context()});
    disp.submit(new SetRowOutput{*proc, RowOutput::List, doc->context()});
    CHECK(
        outlets(*proc)
        == std::vector<OutletInfo>{
            {1003, "meta"}, {1002, "spectrum"}, {ProcessModel::rowOutletId, "Row"}});
    doc->commandStack().undo();
    CHECK(proc->rowOutput() == RowOutput::None);
    CHECK(outlets(*proc) == std::vector<OutletInfo>{{1003, "meta"}, {1002, "spectrum"}});
    doc->commandStack().redo();
    CHECK(proc->rowOutput() == RowOutput::List);

    // The Time and Index outlets, one step each, after the others
    disp.submit(new SetTimeOutput{*proc, TimeOutput::Milliseconds, doc->context()});
    disp.submit(new SetRowIndexOutput{*proc, true, doc->context()});
    CHECK(
        outlets(*proc)
        == std::vector<OutletInfo>{
            {1003, "meta"},
            {1002, "spectrum"},
            {ProcessModel::rowOutletId, "Row"},
            {ProcessModel::timeOutletId, "Time"},
            {ProcessModel::rowIndexOutletId, "Index"}});
    CHECK(outletUnits(*proc) == std::vector<QString>{{}, {}, {}, "time.ms", {}});
    disp.submit(new SetTimeOutput{*proc, TimeOutput::Seconds, doc->context()});
    CHECK(outletUnits(*proc) == std::vector<QString>{{}, {}, {}, "time.second", {}});
    doc->commandStack().undo();
    CHECK(outletUnits(*proc) == std::vector<QString>{{}, {}, {}, "time.ms", {}});
    doc->commandStack().undo();
    CHECK(!proc->rowIndexOutput());
    CHECK(outlets(*proc).size() == 4);
    doc->commandStack().redo();
    CHECK(proc->rowIndexOutput());

    // How the layer shows it: saved, one undo step each
    CHECK(proc->viewMode() == ViewMode::Curves);
    CHECK(!proc->stripDelta());
    disp.submit(new SetViewMode{*proc, ViewMode::Strip});
    disp.submit(new SetStripDelta{*proc, true});
    CHECK(proc->viewMode() == ViewMode::Strip);
    doc->commandStack().undo();
    CHECK(!proc->stripDelta());
    CHECK(proc->viewMode() == ViewMode::Strip);
    doc->commandStack().undo();
    CHECK(proc->viewMode() == ViewMode::Curves);
    doc->commandStack().redo();
    doc->commandStack().redo();
    CHECK(proc->viewMode() == ViewMode::Strip);
    CHECK(proc->stripDelta());

    auto find = [](score::Document& d) -> ProcessModel* {
      for(auto& p : score::test::base_interval(d).processes)
        if(auto dp = dynamic_cast<ProcessModel*>(&p))
          return dp;
      return nullptr;
    };

    for(auto* reloaded :
        {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(reloaded);
      auto* back = find(*reloaded);
      REQUIRE(back);
      checkProperties(*proc, *back);
      REQUIRE(back->table());
      CHECK(sameContents(*table, *back->table()));
    }
  });
}

// Embedding keeps the table it embedded: redone after the file was read again
// (Reload, outside the history), and replayed as the command is saved for
// crash recovery on a process whose file is still being read.
TEST_CASE(
    "Dataset process: embedding keeps the table it embedded, through undo and redo",
    "[dataset][serialization][storage]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.filePath("data.csv");
    score::test::write_file(file, "time,x\n0,1\n1,2\n");

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{*proc, r});
    disp.submit(new SetSource{*proc, file});
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    const TablePtr embedded = proc->table();
    REQUIRE(embedded);
    REQUIRE(embedded->value(0, 1) == ossia::value{2});

    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    CHECK(proc->table() == embedded);
    const QByteArray saved = doc->commandStack().command(doc->commandStack().currentIndex() - 1)->serialize();
    doc->commandStack().undo();
    CHECK(proc->storage() == StorageMode::Reference);

    // The file changes and is read again
    score::test::write_file(file, "time,x\n0,1\n1,7\n");
    proc->reload();
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    REQUIRE(proc->table()->value(0, 1) == ossia::value{7});

    doc->commandStack().redo();
    CHECK(proc->storage() == StorageMode::Embedded);
    CHECK(proc->table() == embedded);
    doc->commandStack().undo();
    proc->reload();
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    REQUIRE(proc->table()->value(0, 1) == ossia::value{7});

    // Replayed from what was saved, while the file is being read
    proc->reload();
    REQUIRE(proc->status() == ProcessModel::Status::Loading);
    SetStorage replayed;
    replayed.deserialize(saved);
    replayed.redo(doc->context());
    CHECK(proc->storage() == StorageMode::Embedded);
    REQUIRE(proc->table());
    CHECK(sameContents(*proc->table(), *embedded));
    score::test::run_events_for(200);
    CHECK(proc->status() == ProcessModel::Status::Ready);
    REQUIRE(proc->table());
    CHECK(sameContents(*proc->table(), *embedded));
  });
}

// The file of an embedded process chosen again, read otherwise (the rows last
// first): read again, its new table embedded, saved, and undone as one step.
TEST_CASE(
    "Dataset process: the file of an embedded process chosen again is read again",
    "[dataset][serialization][storage]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.filePath("data.csv");
    score::test::write_file(file, "time,x\n0,1\n1,2\n2,3\n");

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    r.order = RowOrder::AsStored;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{*proc, r});
    disp.submit(new SetSource{*proc, file});
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    REQUIRE(proc->storage() == StorageMode::Embedded);
    const auto xs = [](const ProcessModel& p) {
      std::vector<ossia::value> v;
      for(int64_t row = 0; row < p.table()->rows; row++)
        v.push_back(p.table()->value(0, row));
      return v;
    };
    const std::vector<ossia::value> stored{1, 2, 3}, reversed{3, 2, 1};
    REQUIRE(xs(*proc) == stored);
    // A unit of the user's, over the file's none
    disp.submit(new SetColumnUnit{*proc, "x", std::string{"km/h"}});
    REQUIRE(proc->table()->columns[0].unit == "km/h");

    Recipe last = r;
    last.order = RowOrder::AsStoredReversed;
    changeFile(*proc, doc->context(), proc->source(), last, true);
    REQUIRE(waitFor([&] { return proc->status() == ProcessModel::Status::Ready; }));
    CHECK(proc->storage() == StorageMode::Embedded);
    CHECK(proc->recipe().order == RowOrder::AsStoredReversed);
    REQUIRE(proc->table());
    CHECK(xs(*proc) == reversed);

    const auto find = [](score::Document& d) -> ProcessModel* {
      for(auto& p : score::test::base_interval(d).processes)
        if(auto dp = dynamic_cast<ProcessModel*>(&p))
          return dp;
      return nullptr;
    };
    for(auto* reloaded :
        {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(reloaded);
      auto* back = find(*reloaded);
      REQUIRE(back);
      REQUIRE(waitFor([&] { return back->status() != ProcessModel::Status::Loading; }));
      CHECK(back->storage() == StorageMode::Embedded);
      REQUIRE(back->table());
      CHECK(xs(*back) == reversed);
    }

    doc->commandStack().undo();
    REQUIRE(waitFor([&] { return proc->status() != ProcessModel::Status::Loading; }));
    CHECK(proc->recipe().order == RowOrder::AsStored);
    CHECK(proc->storage() == StorageMode::Embedded);
    CHECK(xs(*proc) == stored);
    // The file changes before the redo: what was embedded comes back
    score::test::write_file(file, "time,x\n0,7\n1,8\n2,9\n");
    doc->commandStack().redo();
    // At once, and no read left in flight to replace it
    CHECK(proc->status() == ProcessModel::Status::Ready);
    CHECK(proc->storage() == StorageMode::Embedded);
    REQUIRE(proc->table());
    CHECK(xs(*proc) == reversed);
    // The user's unit over the file's, which stays what the file has
    CHECK(proc->table()->columns[0].unit == "km/h");
    CHECK(proc->readUnit(0).empty());
  });
}

// One gesture that changes the outlets tells it once: the executor builds its
// node once, the layer its view once.
TEST_CASE(
    "Dataset process: an outlet command notifies its outlets once",
    "[dataset][serialization][outlets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTable(makeTable(10));
    int notified = 0;
    QObject::connect(
        proc, &Process::ProcessModel::outletsChanged, proc, [&] { notified++; });
    auto& dc = doc->context();
    CommandDispatcher<> disp{dc.commandStack};
    auto& stack = doc->commandStack();

    const auto once = [&](auto&& what) {
      notified = 0;
      what();
      CHECK(notified == 1);
    };
    once([&] { disp.submit(new SetTimeOutput{*proc, TimeOutput::Seconds, dc}); });
    once([&] { stack.undo(); });
    once([&] { stack.redo(); });
    once([&] { disp.submit(new SetSelectedColumns{*proc, std::vector<int>{2, 0}, dc}); });
    once([&] { stack.undo(); });
    once([&] { disp.submit(new SetRowOutput{*proc, RowOutput::List, dc}); });
    once([&] { disp.submit(new SetMissing{*proc, MissingPolicy::Flag, dc}); });
    // The unit of the Time outlet changes, not the outlets: still once
    once([&] { disp.submit(new SetTimeOutput{*proc, TimeOutput::Milliseconds, dc}); });
    CHECK(proc->outlets().size() == 8);
  });
}

TEST_CASE("Dataset settings defaults", "[dataset][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& s = ctx.settings<Dataset::Settings::Model>();
    CHECK(s.getDropStorage() == "Linked");
    CHECK(!s.embedOnDrop());
    s.setDropStorage("Embedded");
    CHECK(s.embedOnDrop());
    s.setDropStorage("Linked");
  });
}

// Settings written by earlier builds, "Reference" and "Embed", read as
// Linked and Embedded, and written back so
TEST_CASE("Dataset settings: the storage values of earlier builds", "[dataset][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    for(const auto& [old, now] :
        {std::pair{QStringLiteral("Reference"), QStringLiteral("Linked")},
         std::pair{QStringLiteral("Embed"), QStringLiteral("Embedded")}})
    {
      QSettings set{dir.path() + "/" + old + ".ini", QSettings::IniFormat};
      set.setValue("Dataset/DropStorage", old);
      Dataset::Settings::Model m{{}, set, ctx};
      CHECK(m.getDropStorage() == now);
      CHECK(m.embedOnDrop() == (now == "Embedded"));
      CHECK(set.value("Dataset/DropStorage").toString() == now);
    }
  });
}

TEST_CASE("Dataset process: column groups are saved", "[dataset][serialization][groups]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};

    TableBuilder b{4};
    for(auto [c, name] : {std::pair{0, "x"}, {1, "y"}, {2, "z"}, {3, "w"}})
      b.setName(c, name);
    for(int r = 0; r < 4; r++)
    {
      b.time(r * 1'000'000);
      for(int c = 0; c < 4; c++)
        b.number(c, r * 0.1 + c * 0.01, false);
      b.endRow();
    }
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(b.finalize());
    // A quaternion, and a group by hand of what is left: none; then a plain
    // vector of two of them by hand
    const ColumnGroups groups{
        {"q", {"x", "y", "z", "w"}, "orientation.quaternion"},
        {"pair", {"x", "y"}, ""}};
    proc.setGroups(groups);
    // The second group shares columns with the first: left out
    CHECK(outlets(proc) == std::vector<OutletInfo>{{ProcessModel::groupOutletId(0), "q"}});
    CHECK(outletUnits(proc) == std::vector<QString>{"orientation.quaternion"});

    const Process::ProcessModel& base = proc;
    {
      const QByteArray json = processJson(base);
      CHECK(json.contains("\"Groups\""));
      auto clone = fromJson(json, doc->context(), owner);
      REQUIRE(clone);
      CHECK(clone->groups() == groups);
      checkProperties(proc, *clone);
      CHECK(processJson(*clone) == json);
      delete clone;
    }
    {
      const QByteArray bytes = score::marshall<DataStream>(base);
      auto clone = fromBytes(bytes, doc->context(), owner);
      REQUIRE(clone);
      CHECK(clone->groups() == groups);
      checkProperties(proc, *clone);
      delete clone;
    }

    // A group of more than four columns: one outlet, saved and read back
    {
      ProcessModel wide{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{2}, owner};
      wide.setStorage(StorageMode::Embedded);
      TableBuilder w{6};
      for(int c = 0; c < 6; c++)
        w.setName(c, std::string(1, char('a' + c)));
      for(int r = 0; r < 2; r++)
      {
        for(int c = 0; c < 6; c++)
          w.number(c, r + c, false);
        w.endRow();
      }
      wide.setTable(w.finalize());
      const ColumnGroups six{{"all", {"f", "e", "d", "c", "b", "a"}, ""}};
      wide.setGroups(six);
      CHECK(outlets(wide) == std::vector<OutletInfo>{{ProcessModel::groupOutletId(0), "all"}});
      const Process::ProcessModel& wbase = wide;
      auto j = fromJson(processJson(wbase), doc->context(), owner);
      REQUIRE(j);
      CHECK(j->groups() == six);
      delete j;
      auto d = fromBytes(score::marshall<DataStream>(wbase), doc->context(), owner);
      REQUIRE(d);
      CHECK(d->groups() == six);
      delete d;
    }

    // Malformed groups in a document are left out, not half read
    {
      QByteArray json = processJson(base);
      json.replace("\"orientation.quaternion\"", "42");
      json.replace("\"pair\"", "[]");
      auto clone = fromJson(json, doc->context(), owner);
      REQUIRE(clone);
      REQUIRE(clone->groups().size() == 1);
      CHECK(clone->groups()[0].name == "q");
      CHECK(clone->groups()[0].unit.empty());
      delete clone;
    }
  });
}

TEST_CASE("Dataset process: grouping is one undo step", "[dataset][serialization][groups]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    TableBuilder b{3};
    for(auto [c, name] : {std::pair{0, "r"}, {1, "g"}, {2, "b"}})
      b.setName(c, name);
    for(int r = 0; r < 4; r++)
    {
      for(int c = 0; c < 3; c++)
        b.number(c, 0.25 * r, false);
      b.endRow();
    }
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    proc->setTable(b.finalize());
    CHECK(outlets(*proc).size() == 3);

    const auto suggested = suggestGroups(proc->table()->columns);
    REQUIRE(suggested.size() == 1);
    CHECK(suggested[0].unit == "color.rgb");
    disp.submit(new SetGroups{*proc, suggested, doc->context()});
    CHECK(outlets(*proc) == std::vector<OutletInfo>{{ProcessModel::groupOutletId(0), "color"}});
    CHECK(outletUnits(*proc) == std::vector<QString>{"color.rgb"});
    doc->commandStack().undo();
    CHECK(proc->groups().empty());
    CHECK(outlets(*proc) == std::vector<OutletInfo>{{1000, "r"}, {1001, "g"}, {1002, "b"}});
    doc->commandStack().redo();
    CHECK(proc->groups() == suggested);
  });
}

// Integers float32 does not hold, embedded: saved exactly in both encodings,
// as JSON arrays and as base64.
TEST_CASE("Dataset table: exact integers round trip", "[dataset][serialization][exact]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(int rows : {3, 5000})
    {
      INFO("rows: " << rows);
      TableBuilder b{2};
      b.setName(0, "id");
      b.setName(1, "x");
      for(int r = 0; r < rows; r++)
      {
        b.time(int64_t(r) * 1'000'000);
        if(r == 1)
          b.missing(0);
        else
          b.number(0, 1539435366. + r, true);
        b.number(1, r * 0.5, false);
        b.endRow();
      }
      auto t = b.finalize();
      REQUIRE(t->columns[0].exact == 0);

      JSONReader r;
      serializeTable(r, *t);
      const QByteArray json = r.toByteArray();
      CHECK(json.contains("\"Exact\":0"));
      auto back = deserializeTable(readJson(json));
      REQUIRE(back);
      CHECK(sameContents(*t, *back));
      CHECK(back->value(0, 2) == ossia::value{1539435368});
      CHECK(!back->value(0, 1).valid());

      QByteArray bytes;
      {
        DataStreamReader w{&bytes};
        serializeTable(w, *t);
      }
      DataStreamWriter rd{bytes};
      auto back2 = deserializeTable(rd);
      REQUIRE(back2);
      CHECK(sameContents(*t, *back2));
      CHECK(back2->value(0, rows - 1) == ossia::value{int(1539435366 + rows - 1)});
    }
    // An exact column whose block is missing: no table
    TableBuilder b{1};
    b.number(0, 1539435366., true);
    b.endRow();
    auto t = b.finalize();
    JSONReader r;
    serializeTable(r, *t);
    QByteArray json = r.toByteArray();
    json.replace("\"Exact\":[", "\"Other\":[");
    CHECK(!deserializeTable(readJson(json)));
  });
}

TEST_CASE("Dataset process: the Time outlet as in the file is saved", "[dataset][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    proc.setTimeOutput(TimeOutput::Raw);
    const Process::ProcessModel& base = proc;
    const QByteArray json = processJson(base);
    CHECK(json.contains("\"TimeOutput\":3"));
    auto a = fromJson(json, doc->context(), owner);
    REQUIRE(a);
    CHECK(a->timeOutput() == TimeOutput::Raw);
    delete a;
    auto b = fromBytes(score::marshall<DataStream>(base), doc->context(), owner);
    REQUIRE(b);
    CHECK(b->timeOutput() == TimeOutput::Raw);
    delete b;
  });
}

TEST_CASE("Dataset process: the time scale is saved, one undo step; older documents 1:1", "[dataset][serialization][scale]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    CHECK(proc.timeScale() == TimeScale{});
    CHECK(proc.timeScale().identity());

    const TimeScale dayInMinute{1, ScaleUnit::Day, 1, ScaleUnit::Minute};
    CHECK(dayInMinute.ratio() == Catch::Approx(1. / 1440.));
    // std::chrono's year and month
    CHECK(TimeScale{1, ScaleUnit::Year, 1, ScaleUnit::Second}.ratio()
          == Catch::Approx(1. / 31'556'952.));
    CHECK(TimeScale{12, ScaleUnit::Month, 1, ScaleUnit::Year}.identity());
    CHECK(TimeScale{7, ScaleUnit::Day, 1, ScaleUnit::Week}.identity());

    // One step, undone: a process of the document
    {
      auto* inDoc = dynamic_cast<ProcessModel*>(score::test::add_process(
          *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
      REQUIRE(inDoc);
      auto& stack = doc->commandStack();
      const int before = stack.currentIndex();
      CommandDispatcher<>{dc.commandStack}.submit(new SetTimeScale{*inDoc, dayInMinute});
      CHECK(inDoc->timeScale() == dayInMinute);
      CHECK(stack.currentIndex() == before + 1);
      stack.undo();
      CHECK(inDoc->timeScale() == TimeScale{});
      stack.redo();
      CHECK(inDoc->timeScale() == dayInMinute);
    }

    const TimeScale scale{3, ScaleUnit::Week, 250, ScaleUnit::Millisecond};
    proc.setTimeScale(scale);
    const QByteArray json = processJson(proc);
    CHECK(json.contains(
        R"("TimeScale":{"Data":3,"DataUnit":5,"Score":250,"ScoreUnit":0,"Calendar":false})"));
    std::unique_ptr<ProcessModel> a{fromJson(json, dc, owner)};
    REQUIRE(a);
    CHECK(a->timeScale() == scale);
    std::unique_ptr<ProcessModel> b{fromBytes(
        score::marshall<DataStream>(static_cast<Process::ProcessModel&>(proc)), dc, owner)};
    REQUIRE(b);
    CHECK(b->timeScale() == scale);

    // Saved by an earlier build: no scale, 1:1. Out of range: 1 of seconds.
    rapidjson::Document old = readJson(json);
    old.RemoveMember("TimeScale");
    const auto write = [](const rapidjson::Document& d) {
      rapidjson::StringBuffer buf;
      rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
      d.Accept(wr);
      return QByteArray{buf.GetString(), qsizetype(buf.GetSize())};
    };
    std::unique_ptr<ProcessModel> older{fromJson(write(old), dc, owner)};
    REQUIRE(older);
    CHECK(older->timeScale() == TimeScale{});

    rapidjson::Document bad = readJson(json);
    bad["TimeScale"]["Data"].SetInt(0);
    bad["TimeScale"]["DataUnit"].SetInt(42);
    bad["TimeScale"]["Score"].SetInt64(2'000'000'000);
    std::unique_ptr<ProcessModel> wrong{fromJson(write(bad), dc, owner)};
    REQUIRE(wrong);
    CHECK(wrong->timeScale().data == 1);
    CHECK(wrong->timeScale().dataUnit == ScaleUnit::Second);
    CHECK(wrong->timeScale().score == 1);
    CHECK(wrong->timeScale().scoreUnit == ScaleUnit::Millisecond);
  });
}

// Months on the calendar: saved and loaded, JSON and binary; documents saved
// before the option play the average months.
TEST_CASE("Dataset process: months on the calendar are saved", "[dataset][serialization][scale]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    const TimeScale scale{1, ScaleUnit::Month, 2, ScaleUnit::Second, true};
    proc.setTimeScale(scale);
    const QByteArray json = processJson(proc);
    CHECK(json.contains(
        R"("TimeScale":{"Data":1,"DataUnit":6,"Score":2,"ScoreUnit":1,"Calendar":true})"));
    std::unique_ptr<ProcessModel> a{fromJson(json, dc, owner)};
    REQUIRE(a);
    CHECK(a->timeScale() == scale);
    std::unique_ptr<ProcessModel> b{fromBytes(
        score::marshall<DataStream>(static_cast<Process::ProcessModel&>(proc)), dc, owner)};
    REQUIRE(b);
    CHECK(b->timeScale() == scale);

    rapidjson::Document old = readJson(json);
    old["TimeScale"].RemoveMember("Calendar");
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
    old.Accept(wr);
    std::unique_ptr<ProcessModel> older{
        fromJson(QByteArray{buf.GetString(), qsizetype(buf.GetSize())}, dc, owner)};
    REQUIRE(older);
    CHECK(!older->timeScale().calendar);
    CHECK(older->timeScale().dataUnit == ScaleUnit::Month);
  });
}

TEST_CASE(
    "Dataset: a document closed with a large table does not free it on the GUI thread",
    "[dataset][model]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // Freeing the cells of millions of rows takes most of a second: whoever
    // gives up the table last frees it, here the process
    TableBuilder b{2};
    b.setName(0, "a");
    b.setName(1, "b");
    for(int64_t r = 0; r < 1000; r++)
    {
      b.time(r * 1'000'000);
      b.number(0, float(r), false);
      b.text(1, "row " + std::to_string(r));
      b.endRow();
    }
    std::atomic<std::thread::id> freedOn{};
    std::atomic_bool freed{};
    auto built = b.finalize();
    TablePtr table{new Table{*built}, [&](const Table* t) {
      freedOn = std::this_thread::get_id();
      delete t;
      freed = true;
    }};
    built.reset();

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<Dataset::ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    proc->setStorage(Dataset::StorageMode::Embedded);
    proc->setTable(std::move(table));
    REQUIRE(proc->table());

    ctx.docManager.forceCloseDocument(ctx, *doc);
    REQUIRE(score::test::wait_until([&] { return freed.load(); }, 30000));
    CHECK(freedOn.load() != std::this_thread::get_id());
  });
}

// The rows chosen at import: saved and loaded, JSON and binary; documents
// saved without them play every row.
TEST_CASE("Dataset process: the row range is saved; older documents play every row", "[dataset][serialization][range]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    QObject* owner = new QObject{&doc->model()};
    ProcessModel proc{TimeVal::fromMsecs(1000.), Id<Process::ProcessModel>{1}, owner};
    CHECK(proc.range() == RowRange{});

    proc.setRange(RowRange{10, 50});
    const QByteArray json = processJson(proc);
    CHECK(json.contains(R"("Range":[10,50])"));
    std::unique_ptr<ProcessModel> a{fromJson(json, dc, owner)};
    REQUIRE(a);
    CHECK(a->range() == RowRange{10, 50});
    std::unique_ptr<ProcessModel> b{fromBytes(
        score::marshall<DataStream>(static_cast<Process::ProcessModel&>(proc)), dc, owner)};
    REQUIRE(b);
    CHECK(b->range() == RowRange{10, 50});

    // Saved without it: every row
    rapidjson::Document old = readJson(json);
    old.RemoveMember("Range");
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
    old.Accept(wr);
    std::unique_ptr<ProcessModel> older{
        fromJson(QByteArray{buf.GetString(), qsizetype(buf.GetSize())}, dc, owner)};
    REQUIRE(older);
    CHECK(older->range() == RowRange{});
  });
}

// A document restored after a crash redoes its commands from the bytes they
// were saved as. Each command of the process, made again from those bytes,
// does and undoes what it did.
TEST_CASE("Dataset process: every command, replayed from its saved form", "[dataset][serialization][commands]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    const auto make = [&] {
      auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(
          *doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
      REQUIRE(proc);
      return proc;
    };
    const auto text = [](const ProcessModel& p) { return score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(p)).toStdString(); };
    const auto loaded = [&](ProcessModel& p) {
      REQUIRE(waitFor([&] { return p.status() != ProcessModel::Status::Loading; }));
    };
    int commands = 0;
    // Does it; replays it from its bytes; undoes and redoes the replayed one
    const auto check = [&](const char* name, ProcessModel& p, auto submit) {
      INFO(name);
      loaded(p);
      const auto before = text(p);
      const auto step = doc->commandStack().currentIndex();
      submit();
      loaded(p);
      REQUIRE(doc->commandStack().currentIndex() == step + 1);
      const auto after = text(p);
      CHECK(after != before);
      {
        auto& stack = doc->commandStack();
        const score::CommandData data{*stack.command(stack.currentIndex() - 1)};
        stack.undo();
        loaded(p);
        CHECK(text(p) == before);
        std::unique_ptr<score::Command> copy{dc.app.components.instantiateUndoCommand(data)};
        REQUIRE(copy);
        copy->redo(dc);
        stack.push(copy.release());
      }
      loaded(p);
      CHECK(text(p) == after);
      doc->commandStack().undo();
      loaded(p);
      CHECK(text(p) == before);
      doc->commandStack().redo();
      loaded(p);
      CHECK(text(p) == after);
      commands++;
    };
    CommandDispatcher<> disp{dc.commandStack};
    const auto set = [&](score::Command* c) { return [&disp, c] { disp.submit(c); }; };

    {
      auto& p = *make();
      p.setStorage(StorageMode::Embedded);
      TableBuilder b{4};
      const char* names[]{"x", "y", "z", "n"};
      for(int c = 0; c < 4; c++)
        b.setName(c, names[c]);
      for(int r = 0; r < 6; r++)
      {
        b.time(int64_t(r) * 1'000'000'000);
        for(int c = 0; c < 4; c++)
          b.number(c, r * 10 + c, c == 3);
        b.endRow();
      }
      p.setTable(b.finalize());

      check("SetTiming", p, set(new SetTiming{p, Timing::Internal}));
      check("SetTimeScale", p, set(new SetTimeScale{
                                   p, TimeScale{3, ScaleUnit::Month, 7, ScaleUnit::Minute, true}}));
      check("SetInterpolation", p, set(new SetInterpolation{p, Interpolation::Cubic}));
      check("SetRange", p, set(new SetRange{p, RowRange{1, 4}}));
      check("SetMaxEventsPerTick", p, set(new SetMaxEventsPerTick{p, 1234}));
      check("SetViewMode", p, set(new SetViewMode{p, ViewMode::Rows}));
      check("SetStripDelta", p, set(new SetStripDelta{p, true}));
      check("SetReading", p, set(new SetReading{p, Reading{ViewMode::Curves, false}}));
      check("SetEditorReading", p, set(new SetEditorReading{p, Reading{ViewMode::Strip, true}}));
      check("SetColumnUnit", p, set(new SetColumnUnit{p, "x", std::string{"cm"}}));
      check("SetGroups", p, set(new SetGroups{p, {{"pos", {"x", "y", "z"}, "position.cart3D"}}, dc}));
      check("SetGroups, none", p, set(new SetGroups{p, {}, dc}));
      check("SetMissing", p, set(new SetMissing{p, MissingPolicy::Flag, dc}));
      check("SetRowOutput", p, set(new SetRowOutput{p, RowOutput::Map, dc}));
      check("SetTimeOutput", p, set(new SetTimeOutput{p, TimeOutput::Seconds, dc}));
      check("SetRowIndexOutput", p, set(new SetRowIndexOutput{p, true, dc}));
      check("SetSelectedColumns", p, set(new SetSelectedColumns{p, std::vector<int>{3, 0}, dc}));
      GpuOutput g;
      g.kind = GpuOutputKind::Buffer;
      g.name = "Buffer";
      g.packing = GpuPacking::Tight;
      g.extent = GpuExtent::From;
      g.windowRows = 77;
      g.fields.push_back({"xy", GpuSemantic::Custom,
                          {{GpuSource::Column, "x", -1, 0, 0.f}, {GpuSource::Constant, "", -1, 0, 2.5f}},
                          GpuScalar::F32, 0});
      check("SetGpuOutputs", p, set(new SetGpuOutputs{p, {g}, dc}));
      check("EditCell", p, set(new EditCell{p, 2, 1, Cell{{42.f}, {}, {}}}));
      CHECK(p.table()->value(1, 2) == ossia::value{42.f});
    }
    {
      const QString one = dir.filePath("one.csv"), two = dir.filePath("two.csv");
      score::test::write_file(one, "time,a,b\n0,1,2\n1,3,4\n2,5,6\n");
      score::test::write_file(two, "time;c\n0;7\n1;8\n");
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      r.timeUnit = TimeUnit::Seconds;
      auto& p = *make();
      check("SetRecipe", p, set(new SetRecipe{p, r}));
      const QString other = dir.filePath("other.csv");
      score::test::write_file(other, "time,a,d,e\n0,1,2,3\n");
      p.setSource(other);
      check("SetSource", p, set(new SetSource{p, one}));
      REQUIRE(p.table());
      REQUIRE(p.table()->rows == 3);
      check("ChangeRowOrder", p, [&] { changeRowOrder(p, dc, RowOrder::RowNumber, "time"); });
      check("SetStorage", p, set(new SetStorage{p, StorageMode::Embedded}));
      Recipe r2 = r;
      r2.delimiter = ';';
      const TimeScale scale{1, ScaleUnit::Hour, 2, ScaleUnit::Second};
      const RowRange range{0, 0};
      check("ChangeFile", p, [&] {
        changeFile(p, dc, two, r2, false, nullptr, &scale, nullptr, &range);
      });
      CHECK(p.storage() == StorageMode::Reference);
      REQUIRE(p.table());
      CHECK(p.table()->value(0, 1) == ossia::value{8});

      // A linked table edited: embedded, then edited, as one step
      check("EmbedAndEditCells", p, [&] {
        const int columns[]{0};
        CellRange cells = cellsOf(*p.table(), 1, 1, columns);
        REQUIRE(cells.columns.size() == 1);
        cells.columns[0].floats = {9.f};
        cells.columns[0].integers.clear();
        CHECK(submitCells(p, dc.commandStack, cells, [] { return true; }).isEmpty());
      });
    }
    CHECK(commands == 25);
  });
}
