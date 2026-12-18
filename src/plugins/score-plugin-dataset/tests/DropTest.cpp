// A data file dropped on the timeline, through score's drop handlers with
// every plug-in of the build loaded: one Dataset reads it, as the import
// dialog or the settings say.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QLoggingCategory>
#include <QMimeData>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#if defined(SCORE_DATASET_ARROW)
#include <Dataset/Readers/ArrowIpc.hpp>
#endif
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <functional>
#include <utility>
#include <vector>

using namespace score::test;
using namespace Dataset;

namespace
{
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

Scenario::ProcessModel* mainScenario(score::Document& doc)
{
  for(auto& p : base_interval(doc).processes)
    if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
      return s;
  return nullptr;
}

struct Dropped
{
  //! The drops of every handler that took the file
  int drops{};
  //! The Dataset among them, set up as its drop says
  ProcessModel* dataset{};
  int datasets{};
  std::optional<TimeVal> duration;
};

//! `file` dropped in an empty spot of the main scenario, as one undo step:
//! each drop's process in a new box.
Dropped drop(score::Document& doc, const QString& file)
{
  auto* scenario = mainScenario(doc);
  REQUIRE(scenario);

  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(file)});
  const auto& handlers = doc.context().app.interfaces<Process::ProcessDropHandlerList>();
  auto drops = handlers.getDrop(mime, doc.context());

  Dropped res;
  res.drops = int(drops.size());
  if(drops.empty())
    return res;

  const auto datasetKey = Metadata<ConcreteKey_k, ProcessModel>::get();
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  for(auto& d : drops)
  {
    const TimeVal length = d.duration.value_or(TimeVal::fromMsecs(5000));
    auto& box
        = m.createBox(*scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(1000) + length, 0.1);
    auto* p = m.createProcessInNewSlot(box, d.creation);
    REQUIRE(p);
    score::Dispatcher_T disp{m};
    if(d.setup)
      d.setup(*p, disp);
    if(d.creation.key == datasetKey)
    {
      res.datasets++;
      res.dataset = qobject_cast<ProcessModel*>(p);
      res.duration = d.duration;
    }
  }
  m.commit();
  return res;
}

//! Calls `answer` with the next modal dialog once it is open, from inside its
//! event loop. It runs inside the drop handler, which is noexcept: no REQUIRE.
struct DialogAnswer
{
  QTimer timer;
  bool asked = false;

  explicit DialogAnswer(std::function<void(QWidget&)> answer)
  {
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this, answer = std::move(answer)] {
      if(auto* w = QApplication::activeModalWidget())
      {
        timer.stop();
        asked = true;
        answer(*w);
      }
    });
    timer.start();
  }
};

//! `w` as a T, or nothing after closing it
template <typename T>
T* expectDialog(QWidget& w)
{
  auto* d = qobject_cast<T*>(&w);
  CHECK(d);
  if(!d)
    w.close();
  return d;
}

void setDropSettings(const score::GUIApplicationContext& ctx, bool dialog, bool embed)
{
  auto& s = ctx.settings<Settings::Model>();
  s.setShowImportDialog(dialog);
  s.setDropStorage(embed ? Settings::DropStorages{}.embed : Settings::DropStorages{}.reference);
}

bool ready(const ProcessModel& p)
{
  return p.status() == ProcessModel::Status::Ready && p.table();
}
}

TEST_CASE("Dataset drop: without the dialog, the file is referenced", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());
    auto* doc = project_document(ctx, project);
    const QString file = project + "/data/sensors.csv";
    write_file(file, "time,x,y\n0,1,10\n0.5,2,20\n1.5,3,30\n");

    setDropSettings(ctx, false, false);
    DialogAnswer none{[](QWidget& w) { w.close(); }};
    const auto res = drop(*doc, file);
    CHECK_FALSE(none.asked);
    // Only the Dataset: no other plug-in loaded claims the file too
    CHECK(res.drops == 1);
    REQUIRE(res.datasets == 1);
    REQUIRE(res.dataset);
    auto& proc = *res.dataset;

    // Relative to the project, read with what the probe found
    CHECK(proc.source() == score::relativizeFilePath(file, doc->context()));
    CHECK(proc.source() != file);
    CHECK(proc.storage() == StorageMode::Reference);
    CHECK(proc.recipe().format == "csv");
    CHECK(proc.recipe().delimiter == ',');
    CHECK(proc.recipe().header);
    CHECK(proc.recipe().timeColumn == 0);
    CHECK(proc.recipe().timeUnit == TimeUnit::Seconds);
    CHECK(proc.recipe().columns.empty());

    // As long as the data: 1.5 s
    REQUIRE(res.duration);
    CHECK(*res.duration == TimeVal::fromMsecs(1500));

    REQUIRE(waitFor([&] { return ready(proc); }));
    CHECK(proc.table()->rows == 3);
    REQUIRE(proc.table()->columns.size() == 2);
    CHECK(proc.table()->columns[0].name == "x");
    CHECK(proc.table()->columns[1].name == "y");
    CHECK(proc.outlets().size() == 2);

    // One undo step for the whole drop
    const auto id = proc.id();
    auto& stack = doc->commandStack();
    stack.undo();
    for(auto& itv : mainScenario(*doc)->intervals)
      for(auto& p : itv.processes)
        CHECK(p.id() != id);
  });
}

namespace
{
//! The warnings logged while it lives, whatever the logging rules of the
//! environment say (they may silence everything).
struct Warnings
{
  static inline QStringList* current{};
  static inline QLoggingCategory::CategoryFilter previousFilter{};
  QStringList list;
  QtMessageHandler previous{};
  Warnings()
  {
    current = &list;
    previousFilter = QLoggingCategory::installFilter([](QLoggingCategory* c) {
      if(previousFilter)
        previousFilter(c);
      if(qstrcmp(c->categoryName(), "default") == 0)
        c->setEnabled(QtWarningMsg, true);
    });
    previous = qInstallMessageHandler([](QtMsgType t, const QMessageLogContext&, const QString& m) {
      if(t == QtWarningMsg && current)
        current->push_back(m);
    });
  }
  ~Warnings()
  {
    qInstallMessageHandler(previous);
    QLoggingCategory::installFilter(previousFilter);
    current = nullptr;
  }
};

//! About 2 MB of CSV, times in seconds
void writeBigCsv(const QString& file)
{
  QByteArray csv = "time,x\n";
  for(int i = 0; i < 160'000; i++)
    csv += QByteArray::number(i) + ".5," + QByteArray::number(i % 97) + "\n";
  write_file(file, csv);
}
}

TEST_CASE("Dataset drop: a file too large to embed is linked, and says so", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());
    auto* doc = project_document(ctx, project);
    const QString file = project + "/big.csv";
    writeBigCsv(file);

    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);
    setDropSettings(ctx, false, true);
    Dropped res;
    QStringList warned;
    {
      Warnings w;
      res = drop(*doc, file);
      warned = w.list;
    }
    REQUIRE(res.dataset);
    auto& proc = *res.dataset;
    CHECK(proc.storage() == StorageMode::Reference);
    REQUIRE(warned.size() == 1);
    CHECK(warned[0].contains("big.csv"));
    CHECK(warned[0].contains("linked"));
    REQUIRE(waitFor([&] { return ready(proc); }));
    settings.setMemoryBudget(budget);
    setDropSettings(ctx, false, false);
    // Played from the file, which the document names
    CHECK(proc.stream());
  });
}

TEST_CASE("Dataset drop: saving while the table to embed is read waits for it", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());
    auto* doc = project_document(ctx, project);
    const QString file = project + "/sensors.csv";
    write_file(file, "time,x\n0,1\n0.5,2\n1.5,3\n");

    setDropSettings(ctx, false, true);
    const auto res = drop(*doc, file);
    setDropSettings(ctx, false, false);
    REQUIRE(res.dataset);
    auto& proc = *res.dataset;
    CHECK(proc.storage() == StorageMode::Embedded);
    // The read ends through the event loop, which has not turned yet
    REQUIRE(proc.status() == ProcessModel::Status::Loading);

    const QString saved = project + "/saved.score";
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, saved));
    CHECK(ready(proc));
    QFile f{saved};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray json = f.readAll();
    // The table is in the file: it no longer needs the CSV
    CHECK(json.contains("\"Table\""));
    CHECK(json.contains("\"Storage\":1"));
  });
}

TEST_CASE("Dataset drop: rows at a rate have no duration", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/values.csv";
    write_file(file, "a,b\n1,2\n3,4\n");

    setDropSettings(ctx, false, false);
    const auto res = drop(*doc, file);
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->recipe().timeColumn == -1);
    CHECK_FALSE(res.duration);
  });
}

// The box is as long as the rows read: the end of the first 64 KiB the span
// reads cuts a time, "10" of "1005460.5", which is not a row.
TEST_CASE("Dataset drop: the box lasts as long as the rows of a large CSV file", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/cut.csv";
    std::string big = "time,xxxxxxxx\n";
    for(int i = 0; i < 10000; i++)
      big += std::to_string(1'000'000 + i) + ".5,5\n";
    REQUIRE(big.substr(65536 - 2, 2) == "10");
    write_file(file, QByteArray::fromStdString(big));

    setDropSettings(ctx, false, false);
    const auto res = drop(*doc, file);
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->recipe().timeColumn == 0);
    CHECK(res.dataset->recipe().timeUnit == TimeUnit::Seconds);
    REQUIRE(res.duration);
    CHECK(*res.duration == TimeVal::fromMsecs(9'999'000));
  });
}

TEST_CASE("Dataset drop: whole-number times ask for their unit", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    // Seconds? Milliseconds? The dialog asks even when it is turned off
    const QString file = canonical(dir.path()) + "/ticks.csv";
    write_file(file, "t,x\n0,1\n10,2\n20,3\n");

    setDropSettings(ctx, false, false);
    QString unit;
    DialogAnswer answer{[&](QWidget& w) {
      if(auto* d = expectDialog<ImportDialog>(w))
      {
        if(auto* c = d->findChild<QComboBox*>("timeUnit"))
          unit = c->currentText();
        d->accept();
      }
    }};
    const auto res = drop(*doc, file);
    CHECK(answer.asked);
    CHECK(unit == timeUnitName(TimeUnit::Seconds));
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->recipe().timeColumn == 0);
  });
}

TEST_CASE("Dataset drop: sample indices, at the rate the dialog asks", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, false, false);

    SECTION("whole numbers with gaps: sample indices are offered")
    {
      const QString file = canonical(dir.path()) + "/indices.csv";
      write_file(file, "t,x\n1,1\n2,2\n3,3\n13,13\n14,14\n18,18\n19,19\n20,20\n22,22\n");
      QString hint;
      bool hintShown{}, rateBefore{true}, rateAfter{}, offered{};
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = expectDialog<ImportDialog>(w);
        if(!d)
          return;
        auto* unit = d->findChild<QComboBox*>("timeUnit");
        auto* rate = d->findChild<QDoubleSpinBox*>("rate");
        auto* label = d->findChild<QLabel*>("timeUnitHint");
        if(!unit || !rate || !label)
        {
          d->reject();
          return;
        }
        hint = label->text();
        hintShown = !label->isHidden();
        offered = unit->findData(int(TimeUnit::SampleIndex)) >= 0;
        rateBefore = rate->isEnabled();
        unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
        rateAfter = rate->isEnabled();
        rate->setValue(10.);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      CHECK(offered);
      CHECK(hintShown);
      CHECK(hint.contains("sample indices"));
      // Seconds need no rate; sample indices do
      CHECK_FALSE(rateBefore);
      CHECK(rateAfter);
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      CHECK(proc.recipe().timeUnit == TimeUnit::SampleIndex);
      CHECK(proc.recipe().rate == 10.);
      // From index 1 to 22 at 10 Hz
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(2100));
      REQUIRE(waitFor([&] { return ready(proc); }));
      REQUIRE(proc.table()->rows == 9);
      CHECK(proc.table()->time[3] == 1'300'000'000);
    }

    SECTION("a column named so: the unit is known, the rate is asked")
    {
      const QString file = canonical(dir.path()) + "/named.csv";
      write_file(file, "sample,x\n0,1\n480,2\n");
      int unitShown{-1};
      bool rateEnabled{};
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = expectDialog<ImportDialog>(w);
        if(!d)
          return;
        auto* unit = d->findChild<QComboBox*>("timeUnit");
        auto* rate = d->findChild<QDoubleSpinBox*>("rate");
        if(!unit || !rate)
        {
          d->reject();
          return;
        }
        unitShown = unit->currentData().toInt();
        rateEnabled = rate->isEnabled();
        rate->setValue(48000.);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      CHECK(unitShown == int(TimeUnit::SampleIndex));
      CHECK(rateEnabled);
      REQUIRE(res.datasets == 1);
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(10));
    }
  });
}

TEST_CASE("Dataset drop: the import dialog decides", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());
    auto* doc = project_document(ctx, project);
    const QString file = project + "/sensors.csv";
    write_file(file, "time,x,y,label\n0,1,10,a\n0.5,2,20,b\n1.5,3,30,c\n");

    setDropSettings(ctx, true, false);

    SECTION("accepted, in milliseconds, embedded, remembered")
    {
      QStringList timeColumns;
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = expectDialog<ImportDialog>(w);
        if(!d)
          return;
        auto* time = d->findChild<QComboBox*>("timeColumn");
        auto* unit = d->findChild<QComboBox*>("timeUnit");
        auto* storage = d->findChild<QComboBox*>("storage");
        auto* remember = d->findChild<QCheckBox*>("remember");
        auto* columns = d->findChild<QListWidget*>("columns");
        if(!time || !unit || !storage || !remember || !columns)
        {
          d->reject();
          return;
        }
        for(int i = 0; i < time->count(); i++)
          timeColumns.push_back(time->itemText(i));
        // As the probe suggested: reference, seconds
        CHECK(storage->currentIndex() == 0);
        CHECK(unit->currentData().toInt() == int(TimeUnit::Seconds));
        unit->setCurrentIndex(unit->findData(int(TimeUnit::Milliseconds)));
        storage->setCurrentIndex(1);
        remember->setChecked(true);
        // Without the text column
        columns->item(3)->setCheckState(Qt::Unchecked);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      CHECK(timeColumns == QStringList{"None", "time", "x", "y", "label"});
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      CHECK(proc.recipe().timeUnit == TimeUnit::Milliseconds);
      CHECK(proc.recipe().columns == std::vector<int>{1, 2});
      CHECK(proc.storage() == StorageMode::Embedded);
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(1.5));
      CHECK(ctx.settings<Settings::Model>().getDropStorage() == "Embedded");

      // The table read from the file is the one embedded
      REQUIRE(waitFor([&] { return ready(proc); }));
      CHECK(proc.storage() == StorageMode::Embedded);
      REQUIRE(proc.table()->columns.size() == 2);
      CHECK(proc.table()->time.back() == 1'500'000);

      // and the document keeps it: the file can go
      REQUIRE(QFile::remove(file));
      const QByteArray json = save_as_json(*doc);
      CHECK(json.contains("\"Table\""));
      auto* loaded = reload_via_json(ctx, *doc);
      REQUIRE(loaded);
      ProcessModel* copy{};
      for(auto& itv : mainScenario(*loaded)->intervals)
        for(auto& p : itv.processes)
          if(auto d = qobject_cast<ProcessModel*>(&p))
            copy = d;
      REQUIRE(copy);
      CHECK(copy->storage() == StorageMode::Embedded);
      REQUIRE(copy->table());
      CHECK(sameContents(*copy->table(), *proc.table()));
      // No read of the missing file replaces it
      waitFor([] { return false; }, 100);
      CHECK(copy->status() == ProcessModel::Status::Ready);
      CHECK(copy->table()->rows == 3);
    }

    SECTION("cancelled")
    {
      DialogAnswer answer{[](QWidget& w) {
        if(auto* d = expectDialog<ImportDialog>(w))
          d->reject();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      CHECK(res.datasets == 0);
      // The setting is untouched
      CHECK(ctx.settings<Settings::Model>().getDropStorage() == "Linked");
    }
  });
}

TEST_CASE("Dataset drop: the dialog probes again with the header changed", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/two.csv";
    write_file(file, "# comment\ntime;v\n0;1\n1;2\n");

    setDropSettings(ctx, true, false);
    QStringList before, after;
    DialogAnswer answer{[&](QWidget& w) {
      auto* d = expectDialog<ImportDialog>(w);
      if(!d)
        return;
      auto* time = d->findChild<QComboBox*>("timeColumn");
      auto* skip = d->findChild<QSpinBox*>("skipRows");
      if(!time || !skip)
      {
        d->reject();
        return;
      }
      for(int i = 0; i < time->count(); i++)
        before.push_back(time->itemText(i));
      skip->setValue(1);
      for(int i = 0; i < time->count(); i++)
        after.push_back(time->itemText(i));
      time->setCurrentIndex(1);
      d->accept();
    }};
    const auto res = drop(*doc, file);
    CHECK(answer.asked);
    CHECK(after == QStringList{"None", "time", "v"});
    CHECK(before != after);
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->recipe().skipRows == 1);
    CHECK(res.dataset->recipe().delimiter == ';');
    CHECK(res.dataset->recipe().timeColumn == 0);
    REQUIRE(waitFor([&] { return ready(*res.dataset); }));
    CHECK(res.dataset->table()->rows == 2);
  });
}

namespace
{
//! A file of tables: "a" has one column; "b" a time column and two more;
//! "broken" cannot be read.
struct TablesReader final : Reader
{
  SCORE_CONCRETE("6f0d4b8e-3c51-4f7a-a2c9-1d5e8b7f3a60")
public:
  mutable int reprobes{};

  QString format() const noexcept override { return QStringLiteral("two"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("two")}; }

  std::optional<Probe> probe(const QString&, QString&) const override { return of("a"); }
  std::optional<Probe>
  reprobe(const QString&, const Recipe& hint, QString& error) const override
  {
    reprobes++;
    if(hint.sheetOrDataset == "broken")
    {
      error = QStringLiteral("broken");
      return std::nullopt;
    }
    return of(hint.sheetOrDataset);
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    return {};
  }

  static Probe of(const QString& part)
  {
    Probe p;
    p.parts = {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("broken")};
    p.suggested.format = QStringLiteral("two");
    p.suggested.sheetOrDataset = part;
    if(part == "b")
    {
      p.names = {"time", "y", "z"};
      p.preview = {{"0.5", "1", "2"}, {"1.5", "3", "4"}};
      p.suggested.timeColumn = 0;
      p.suggested.timeUnit = TimeUnit::Seconds;
    }
    else
    {
      p.names = {"x"};
      p.preview = {{"1"}, {"2"}};
    }
    return p;
  }
};

QStringList items(const QComboBox& c)
{
  QStringList res;
  for(int i = 0; i < c.count(); i++)
    res.push_back(c.itemText(i));
  return res;
}
}

TEST_CASE("Dataset import dialog: a file of several tables reads the one chosen", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    TablesReader reader;
    ImportDialog d{reader, QStringLiteral("/nowhere/file.two"), TablesReader::of("a"), false};
    auto* part = d.findChild<QComboBox*>("part");
    auto* time = d.findChild<QComboBox*>("timeColumn");
    auto* columns = d.findChild<QListWidget*>("columns");
    REQUIRE(part);
    REQUIRE(time);
    REQUIRE(columns);
    CHECK(items(*part) == QStringList{"a", "b", "broken"});
    CHECK(part->currentText() == "a");
    CHECK(items(*time) == QStringList{"None", "x"});
    CHECK(d.recipe().sheetOrDataset == "a");

    // Another table: its own columns and the time column its probe suggests
    part->setCurrentIndex(1);
    CHECK(reader.reprobes == 1);
    CHECK(items(*time) == QStringList{"None", "time", "y", "z"});
    CHECK(time->currentData().toInt() == 0);
    CHECK(columns->count() == 3);
    const Recipe r = d.recipe();
    CHECK(r.sheetOrDataset == "b");
    CHECK(r.timeColumn == 0);
    CHECK(r.columns.empty());

    // Probed again for another setting, it stays on the table chosen
    d.findChild<QCheckBox*>("header")->setChecked(false);
    CHECK(reader.reprobes == 2);
    CHECK(part->currentText() == "b");
    CHECK(d.recipe().sheetOrDataset == "b");
    CHECK(items(*time) == QStringList{"None", "time", "y", "z"});

    // A table that cannot be read: the dialog stays on the one it shows
    part->setCurrentIndex(2);
    CHECK(reader.reprobes == 3);
    CHECK(part->currentText() == "b");
    CHECK(d.recipe().sheetOrDataset == "b");
    CHECK(items(*time) == QStringList{"None", "time", "y", "z"});
  });
}

TEST_CASE("Dataset import dialog: a file of one table has no table to choose", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/one.csv";
    write_file(file, "time,x\n0,1\n0.5,2\n");
    CSVReader reader;
    QString error;
    auto probe = reader.probe(file, error);
    REQUIRE(probe);
    CHECK(probe->parts.empty());
    ImportDialog d{reader, file, std::move(*probe), false};
    CHECK_FALSE(d.findChild<QComboBox*>("part"));
    CHECK(d.recipe().sheetOrDataset.isEmpty());
  });
}

TEST_CASE("Dataset drop: Feather and Parquet files read with their own types", "[dataset][drop]")
{
  std::vector<std::pair<QString, QString>> files;
#if defined(SCORE_DATASET_ARROW)
  files.emplace_back(
      detail::arrowHasLZ4() ? "table_lz4.feather" : "table_uncompressed.feather",
      "arrow");
  files.emplace_back("table.arrows", "arrow");
#endif
#if defined(SCORE_DATASET_PARQUET)
  files.emplace_back("pyarrow_snappy.parquet", "parquet");
  files.emplace_back("polars_zstd.parquet", "parquet");
#endif
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    for(const auto& [name, format] : files)
    {
      INFO(name.toStdString());
      QTemporaryDir dir;
      REQUIRE(dir.isValid());
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      const QString file = canonical(dir.path()) + "/" + name;
      REQUIRE(QFile::copy(QStringLiteral(DATASET_COLUMNAR_FIXTURES "/") + name, file));

      // The timestamp column has a unit of its own: nothing to ask
      setDropSettings(ctx, false, false);
      DialogAnswer none{[](QWidget& w) { w.close(); }};
      const auto res = drop(*doc, file);
      CHECK_FALSE(none.asked);
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      CHECK(proc.recipe().format == format);
      CHECK(proc.recipe().timeColumn == 0);
      CHECK(proc.recipe().timeUnit == TimeUnit::EpochMilliseconds);
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(2990));

      REQUIRE(waitFor([&] { return ready(proc); }));
      const auto& t = *proc.table();
      CHECK(t.rows == 300);
      REQUIRE(t.columns.size() >= 7);
      CHECK(t.columns[0].name == "x");
      CHECK(t.columns[5].name == "vec");
      CHECK(t.columns[5].type == ossia::val_type::VEC3F);
      CHECK(t.columns[6].storage == Storage::Ragged);
      CHECK(t.time.size() == 300);
      CHECK(proc.outlets().size() == t.columns.size());
    }
  });
}
