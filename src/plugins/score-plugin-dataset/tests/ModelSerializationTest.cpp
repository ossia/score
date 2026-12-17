#include <score_test/App.hpp>
#include <score_test/Document.hpp>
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
#include <core/document/DocumentModel.hpp>

#include <ossia/math/safe_math.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Serialization.hpp>
#include <Dataset/Settings/Model.hpp>

#include <catch2/catch_test_macros.hpp>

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
  CHECK(outlets(a) == outlets(b));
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
      const bool small = rows * 5 < jsonArrayCellLimit;
      CHECK(json.contains("\"Block\":[") == small);
      CHECK(json.contains("\"Block\":\"") == !small);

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
    broken("\"Stride\":4", "\"Stride\":5");
    broken("\"Block\":[", "\"Block\":[1,");
    broken("\"Block\":[", "\"Nope\":[");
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
    const auto p = bj.find("\"Block\":\"");
    REQUIRE(p != std::string::npos);
    auto s1 = bj;
    s1.insert(p + 9, "!!");
    CHECK(!deserializeTable(readJson(QByteArray::fromStdString(s1))));
    auto s2 = bj;
    s2.insert(p + 9, "AAAA");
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

      setNonDefaults(proc);
      CHECK(
          outlets(proc)
          == std::vector<OutletInfo>{
              {1004, "label"},
              {1000, "speed"},
              {1002, "spectrum"},
              {1003, "meta"},
              {ProcessModel::rowOutletId, "Row"},
              {ProcessModel::flagsOutletId, "Flags"}});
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
