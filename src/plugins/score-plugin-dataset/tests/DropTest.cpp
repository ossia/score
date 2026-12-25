// A data file dropped on the timeline, through score's drop handlers with
// every plug-in of the build loaded: one Dataset reads it, as the import
// dialog or the settings say.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QAbstractItemView>
#include <QDir>
#include <QFile>
#include <QGroupBox>
#include <QFileInfo>
#include <QMessageBox>
#include <QAbstractButton>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QLoggingCategory>
#include <QMimeData>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QPointer>
#include <QProgressDialog>
#include <QUrl>

#include <ossia/network/dataspace/dataspace.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/DropHandler.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Readers/JSONDataReader.hpp>
#include <Dataset/Readers/NPYReader.hpp>
#if defined(SCORE_DATASET_ARROW)
#include <Dataset/Readers/ArrowIpc.hpp>
#endif
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <functional>
#include <new>
#include <stdexcept>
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
        // Still reading the file: answered once it shows it
        if(auto* d = qobject_cast<ImportDialog*>(w); d && !d->ready() && d->readError().isEmpty())
          return;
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

//! A file as @p r reads it, but over the memory budget: the dialog does not
//! read its rows, and estimates them
struct OverBudget final : Reader
{
  SCORE_CONCRETE("0a6f1d63-2b8e-4c55-9e1a-7f3b2d48c901")
public:
  explicit OverBudget(const Reader& r)
      : r{r}
  {
  }
  const Reader& r;
  QString format() const noexcept override { return r.format(); }
  QSet<QString> extensions() const noexcept override { return r.extensions(); }
  std::optional<Probe> probe(const QString& p, QString& e) const override
  {
    return r.probe(p, e);
  }
  std::optional<Probe> reprobe(const QString& p, const Recipe& h, QString& e) const override
  {
    return r.reprobe(p, h, e);
  }
  ParseSettings parseSettings() const noexcept override { return r.parseSettings(); }
  std::optional<int64_t> timeSpan(const QString& p, const Recipe& rec) const override
  {
    return r.timeSpan(p, rec);
  }
  int64_t memoryEstimate(const QString&, const Recipe&) const override
  {
    return int64_t(1) << 40;
  }
  TablePtr read(const QString& p, const Recipe& rec, Progress& pr, QString& e) const override
  {
    return r.read(p, rec, pr, e);
  }
};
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

// 157 years of daily rows, as NOAA's Central Park temperatures: past about
// 52 years a time is infinite, and a box that long broke the scenario's
// invariants as it was created.
TEST_CASE("Dataset drop: data of a century and more makes a finite box", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());
    auto* doc = project_document(ctx, project);
    setDropSettings(ctx, false, false);
    DialogAnswer none{[](QWidget& w) { w.close(); }};

    // 31, 91 and 157 years. Over 292 years the span is not known in
    // nanoseconds: the box has the default length then
    for(const char* last : {"1900-01-01", "1960-01-01", "2026-12-11"})
    {
      INFO(last);
      const QString file = project + "/" + QString::fromLatin1(last) + ".csv";
      write_file(file, QByteArray("time,x\n1869-01-01,1\n") + last + ",2\n");

      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file)});
      const auto drops = ctx.interfaces<Process::ProcessDropHandlerList>().getDrop(
          mime, doc->context());
      REQUIRE(drops.size() == 1);
      REQUIRE(drops.front().duration);
      const TimeVal d = *drops.front().duration;
      CHECK(d > TimeVal::zero());
      // Finite where it ends, dropped decades into the timeline
      CHECK_FALSE((d + TimeVal::fromMsecs(30. * 365 * 86'400'000)).infinite());
    }
    // Shorter spans are as long as the data
    {
      const QString file = project + "/short.csv";
      write_file(file, "time,x\n2000-01-01,1\n2010-01-01,2\n");
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file)});
      const auto drops = ctx.interfaces<Process::ProcessDropHandlerList>().getDrop(
          mime, doc->context());
      REQUIRE(drops.size() == 1);
      REQUIRE(drops.front().duration);
      CHECK(
          std::abs(drops.front().duration->msec() - 3653. * 86'400'000.) < 1.);
    }
    CHECK_FALSE(none.asked);
  });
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

// A CSV file larger than the windows its reader reads the span from, at its
// ends, and not in time order: the box lasts what the dialog read and showed
TEST_CASE("Dataset drop: the box lasts the span the dialog read from the rows", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    // Its earliest time in the middle, where the reader does not look
    const QString file = canonical(dir.path()) + "/middle.csv";
    std::string text = "time,x\n";
    for(int i = 0; i < 30000; i++)
      text += std::to_string(i == 15000 ? 0 : 1000 + i) + ",5\n";
    REQUIRE(text.size() > 3 * 65536);
    write_file(file, QByteArray::fromStdString(text));
    CSVReader reader;
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    // What the file's ends say: from 1000 s, not 0
    CHECK(reader.timeSpan(file, r) == int64_t(29'999) * 1'000'000'000);

    setDropSettings(ctx, true, false);
    std::optional<double> shown;
    bool estimated = true;
    DialogAnswer answer{[&](QWidget& w) {
      auto* d = expectDialog<ImportDialog>(w);
      if(!d)
        return;
      waitFor([&] { return !d->busy(); });
      const auto s = d->summary();
      shown = s.seconds;
      estimated = s.secondsEstimated;
      d->accept();
    }};
    const auto res = drop(*doc, file);
    CHECK(answer.asked);
    CHECK_FALSE(estimated);
    REQUIRE(shown);
    CHECK(std::abs(*shown - 30'999.) < 1e-3);
    REQUIRE(res.datasets == 1);
    REQUIRE(res.duration);
    CHECK(std::abs(res.duration->sec() - *shown) < 1e-3);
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
        hintShown = label->isVisibleTo(d);
        offered = unit->findData(int(TimeUnit::SampleIndex)) >= 0;
        rateBefore = rate->isVisibleTo(d);
        unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
        rateAfter = rate->isVisibleTo(d);
        rate->setValue(10.);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      CHECK(offered);
      CHECK(hintShown);
      CHECK(hint.contains("sample indices"));
      // Seconds need no rate, it is not shown; sample indices do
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
        rateEnabled = rate->isVisibleTo(d) && rate->isEnabled();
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
        auto* storage = d->findChild<Segmented*>("storage");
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
        storage->button(1)->click();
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

TEST_CASE("Dataset drop: the dialog offers the groups the names suggest", "[dataset][drop][groups]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/motion.csv";
    write_file(
        file,
        "time,pos_x (m),pos_y (m),pos_z (m),label\n0,1,2,3,a\n0.5,2,3,4,b\n1,3,4,5,c\n");

    for(const bool take : {false, true})
    {
      INFO("taken: " << take);
      setDropSettings(ctx, true, false);
      QString offer, label;
      bool checked = true;
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = expectDialog<ImportDialog>(w);
        if(!d)
          return;
        auto* groups = d->findChild<QCheckBox*>("groups");
        if(!groups)
        {
          d->reject();
          return;
        }
        offer = groups->isVisible() ? groups->toolTip() : QString{};
        label = groups->text();
        checked = groups->isChecked();
        groups->setChecked(take);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      INFO(offer.toStdString());
      // Offered, not taken unless asked
      CHECK(offer == QStringLiteral("Group pos (pos_x, pos_y, pos_z)"));
      CHECK(label == QStringLiteral("Group by name"));
      CHECK_FALSE(checked);
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      REQUIRE(waitFor([&] { return ready(proc); }));
      QStringList names;
      for(auto* o : proc.outlets())
        names.push_back(o->name());
      if(take)
      {
        CHECK(names == QStringList{"pos", "label"});
        REQUIRE(proc.groups().size() == 1);
        CHECK(proc.groups()[0].unit == "position.cart3D");
        CHECK(proc.outlets()[0]->unit().get() == ossia::unit_t{ossia::cartesian_3d_u{}});
      }
      else
      {
        CHECK(names == QStringList{"pos_x", "pos_y", "pos_z", "label"});
        CHECK(proc.groups().empty());
      }
    }

    // Without the dialog: no group
    setDropSettings(ctx, false, false);
    const auto res = drop(*doc, file);
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->groups().empty());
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
      // Probed again on a worker
      waitFor([&] { return !d->busy(); });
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

  ParseSettings parseSettings() const noexcept override { return {.header = true}; }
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
    const auto probed = [&] { return waitFor([&] { return !d.busy(); }); };
    part->setCurrentIndex(1);
    REQUIRE(probed());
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
    REQUIRE(probed());
    CHECK(reader.reprobes == 2);
    CHECK(part->currentText() == "b");
    CHECK(d.recipe().sheetOrDataset == "b");
    CHECK(items(*time) == QStringList{"None", "time", "y", "z"});

    // A table that cannot be read: the dialog stays on the one it shows
    part->setCurrentIndex(2);
    REQUIRE(probed());
    CHECK(reader.reprobes == 3);
    CHECK(part->currentText() == "b");
    CHECK(d.recipe().sheetOrDataset == "b");
    CHECK(items(*time) == QStringList{"None", "time", "y", "z"});
  });
}

// Which of many datasets is the data is seldom in its name alone: each says
// what it holds, and the recipe still names it by its path.
TEST_CASE("Dataset import dialog: each table says what it holds", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    TablesReader reader;
    Probe p = TablesReader::of("b");
    p.partDetails = {
        QStringLiteral("32 rows, uint32"), QStringLiteral("131,072 rows × 2 columns, float64"),
        QString{}};
    CHECK(partLabel(p, 0) == "a (32 rows, uint32)");
    CHECK(partLabel(p, 2) == "broken");
    CHECK(partLabel(p, 3).isEmpty());

    ImportDialog d{reader, QStringLiteral("/nowhere/file.two"), p, false};
    auto* part = d.findChild<QComboBox*>("part");
    REQUIRE(part);
    CHECK(
        items(*part)
        == QStringList{"a (32 rows, uint32)", "b (131,072 rows × 2 columns, float64)", "broken"});
    CHECK(part->currentIndex() == 1);
    CHECK(d.recipe().sheetOrDataset == "b");

    part->setCurrentIndex(0);
    REQUIRE(waitFor([&] { return !d.busy(); }));
    CHECK(d.recipe().sheetOrDataset == "a");
    // A table that cannot be read: back to the one shown, by its path
    part->setCurrentIndex(2);
    REQUIRE(waitFor([&] { return !d.busy(); }));
    CHECK(part->currentIndex() == 0);
    CHECK(d.recipe().sheetOrDataset == "a");
  });
}

namespace
{
//! Probes and time spans that wait until released: a sheet read whole, a
//! file another read holds.
struct SlowReader final : Reader
{
  SCORE_CONCRETE("2a7d0c55-9e1b-4d7f-8f3a-6c2b9d4e1f07")
public:
  mutable std::atomic_int reprobes{}, spans{};
  mutable std::atomic_bool released{};

  QString format() const noexcept override { return QStringLiteral("slow"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("slow")}; }
  //! Reads that ended
  mutable std::atomic_int returned{};
  void stall() const
  {
    while(!released)
      QThread::msleep(1);
    returned++;
  }

  ParseSettings parseSettings() const noexcept override { return {.skipRows = true}; }
  std::optional<Probe> probe(const QString&, QString&) const override { return of(0); }
  std::optional<Probe>
  reprobe(const QString&, const Recipe& hint, QString&) const override
  {
    reprobes++;
    stall();
    return of(hint.skipRows);
  }
  std::optional<int64_t> timeSpan(const QString&, const Recipe&) const override
  {
    spans++;
    stall();
    return 7'000'000'000;
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    return {};
  }

  static Probe of(int skip)
  {
    Probe p;
    p.suggested.format = QStringLiteral("slow");
    p.suggested.skipRows = skip;
    p.suggested.timeColumn = 0;
    p.names = {"t", "x"};
    p.preview = {{"1", "2"}, {"2", "4"}};
    return p;
  }
};
}

namespace
{
//! The queued calls delivered to an object
struct MetaCallCounter final : QObject
{
  explicit MetaCallCounter(QObject* target)
      : target{target}
  {
    target->installEventFilter(this);
  }
  ~MetaCallCounter() { target->removeEventFilter(this); }
  bool eventFilter(QObject* o, QEvent* e) override
  {
    if(o == target && e->type() == QEvent::MetaCall)
      count++;
    return false;
  }
  QObject* target{};
  int count{};
};
}

TEST_CASE(
    "Dataset import dialog: a slow file does not hold the dialog", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    SlowReader reader;
    const QString path = QStringLiteral("/nowhere/file.slow");
    {
      auto d = std::make_unique<ImportDialog>(reader, path, SlowReader::of(0), false);
      // The time span is read on a worker
      REQUIRE(waitFor([&] { return reader.spans == 1; }));
      CHECK(d->busy());
      auto* skip = d->findChild<QSpinBox*>("skipRows");
      auto* buttons = d->findChild<QDialogButtonBox*>();
      REQUIRE(skip);
      REQUIRE(buttons);
      auto* ok = buttons->button(QDialogButtonBox::Ok);

      // Spun while the file is not read: not waited for, read once at a time
      QElapsedTimer t;
      t.start();
      for(int i = 1; i <= 5; i++)
        skip->setValue(i);
      CHECK(t.elapsed() < 500);
      REQUIRE(waitFor([&] { return reader.reprobes == 1; }));
      CHECK(!ok->isEnabled());
      // Its summary meanwhile: the times of the preview
      CHECK(d->summary().last == 2.);

      reader.released = true;
      REQUIRE(waitFor([&] { return !d->busy(); }));
      // The first settings, then the last ones only
      CHECK(reader.reprobes == 2);
      CHECK(d->recipe().skipRows == 5);
      CHECK(ok->isEnabled());
      // The span read for the settings shown
      CHECK(d->summary().last == 8.);
      CHECK(reader.spans == 2);
      // A column unchecked: the span is not read again
      d->findChild<QListWidget*>("columns")->item(1)->setCheckState(Qt::Unchecked);
      d->findChild<QListWidget*>("columns")->item(1)->setCheckState(Qt::Checked);
      score::test::run_events_for(50);
      CHECK(reader.spans == 2);
    }

    // Closed while its file is read: the results are dropped, and not even
    // posted. Posted to the application, a job ending as it is destroyed
    // races with ~QCoreApplication (TSan: postEvent against
    // ~QAbstractEventDispatcher).
    reader.released = false;
    reader.reprobes = 0;
    reader.spans = 0;
    const int returned = reader.returned;
    {
      auto d = std::make_unique<ImportDialog>(reader, path, SlowReader::of(0), false);
      d->findChild<QSpinBox*>("skipRows")->setValue(3);
      REQUIRE(waitFor([&] { return reader.reprobes == 1 && reader.spans == 1; }));
    }
    MetaCallCounter toApp{qApp};
    reader.released = true;
    REQUIRE(waitFor([&] { return reader.returned == returned + 2; }));
    score::test::run_events_for(200);
    CHECK(toApp.count == 0);
  });
}

namespace
{
//! Two rows after its header: skipping more cannot be read, as a sheet
//! whose rows are all skipped.
struct ShortReader final : Reader
{
  SCORE_CONCRETE("b6c1f1f0-58a2-4d8e-9c55-0e7a4a3d2c19")
public:
  QString format() const noexcept override { return QStringLiteral("short"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("short")}; }
  ParseSettings parseSettings() const noexcept override { return {.skipRows = true}; }

  std::optional<Probe> probe(const QString&, QString&) const override { return of(0); }
  std::optional<Probe>
  reprobe(const QString&, const Recipe& hint, QString& error) const override
  {
    if(hint.skipRows >= 2)
    {
      error = QStringLiteral("Sheet 1 has no cells.");
      return std::nullopt;
    }
    return of(hint.skipRows);
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    return {};
  }

  static Probe of(int skip)
  {
    Probe p;
    p.suggested.format = QStringLiteral("short");
    p.suggested.skipRows = skip;
    p.suggested.timeColumn = 0;
    p.names = {"t", "x"};
    for(int r = skip; r < 2; r++)
      p.preview.push_back({std::to_string(r), std::to_string(10 * r)});
    return p;
  }
};
}

TEST_CASE("Dataset import dialog: settings that cannot be read are not imported", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    ShortReader reader;
    ImportDialog d{reader, QStringLiteral("/nowhere/file.short"), ShortReader::of(0), false};
    auto* skip = d.findChild<QSpinBox*>("skipRows");
    auto* label = d.findChild<QLabel*>("summaryWarning");
    auto* buttons = d.findChild<QDialogButtonBox*>();
    auto* preview = d.findChild<QTableWidget*>("preview");
    REQUIRE(skip);
    REQUIRE(label);
    REQUIRE(buttons);
    REQUIRE(preview);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    const auto probed = [&] { return waitFor([&] { return !d.busy(); }); };
    REQUIRE(probed());
    CHECK(ok->isEnabled());

    // One row skipped: read, shown, can be imported
    skip->setValue(1);
    REQUIRE(probed());
    CHECK(preview->rowCount() == 1);
    CHECK(ok->isEnabled());

    // Past the last row: the preview is still that of one row skipped, which
    // is not what OK would import; the reason is said
    skip->setValue(5);
    REQUIRE(probed());
    CHECK(preview->rowCount() == 1);
    CHECK(d.recipe().skipRows == 5);
    CHECK_FALSE(ok->isEnabled());
    INFO(label->text().toStdString());
    CHECK(label->text().contains(QStringLiteral("Sheet 1 has no cells.")));

    // Back to settings that read
    skip->setValue(0);
    REQUIRE(probed());
    CHECK(preview->rowCount() == 2);
    CHECK(ok->isEnabled());
    CHECK_FALSE(label->text().contains(QStringLiteral("no cells")));
  });
}

// The dialog offers the settings the reader reads files with, and only
// those: what it previews with them is what is read.
TEST_CASE("Dataset import dialog: only the settings the reader reads", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto dialog = [&](const Reader& reader, const QString& name, const QByteArray& bytes) {
      const QString file = canonical(dir.path()) + "/" + name;
      write_file(file, bytes);
      QString error;
      auto probe = reader.probe(file, error);
      INFO(error.toStdString());
      REQUIRE(probe);
      auto d = std::make_unique<ImportDialog>(reader, file, std::move(*probe), false);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      return std::make_pair(std::move(d), file);
    };
    const auto offered = [](ImportDialog& d, const char* name) {
      auto* w = d.findChild<QWidget*>(name);
      return w && w->isVisibleTo(&d);
    };

    SECTION("CSV: delimiter, header, skipped rows")
    {
      CSVReader reader;
      auto [d, file] = dialog(reader, "t.csv", "t,x\n0,1\n1,2\n");
      CHECK(offered(*d, "delimiter"));
      CHECK(offered(*d, "header"));
      CHECK(offered(*d, "skipRows"));
    }

    SECTION("JSON: the header of an array of arrays, previewed as read")
    {
      JSONDataReader reader;
      auto [d, file] = dialog(reader, "rows.json", R"([["t", "x"], [0, 2], [1, 3]])");
      CHECK_FALSE(offered(*d, "delimiter"));
      CHECK(offered(*d, "header"));
      CHECK_FALSE(offered(*d, "skipRows"));

      auto* preview = d->findChild<QTableWidget*>("preview");
      REQUIRE(preview);
      d->findChild<QCheckBox*>("header")->setChecked(false);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      REQUIRE(preview->columnCount() == 2);
      REQUIRE(preview->rowCount() == 3);
      CHECK(preview->horizontalHeaderItem(0)->text().startsWith("col0"));
      CHECK(preview->item(0, 0)->text() == "t");
      // What OK imports, every row a row: "t" is not a time
      auto* time = d->findChild<QComboBox*>("timeColumn");
      time->setCurrentIndex(time->findData(-1));
      const Recipe r = d->recipe();
      CHECK_FALSE(r.header);
      Progress progress;
      QString error;
      auto t = reader.read(file, r, progress, error);
      REQUIRE(t);
      CHECK(t->rows == 3);
      REQUIRE(!t->columns.empty());
      CHECK(t->columns.back().name == "col1");
      // The dialog reads its new time column with the reader of this section
      REQUIRE(waitFor([&] { return !d->busy(); }));
    }

    SECTION("NPY: nothing to parse")
    {
      NPYReader reader;
      QByteArray npy{"\x93NUMPY\x01\x00", 8};
      QByteArray header = "{'descr': '<f4', 'fortran_order': False, 'shape': (3, 2), }";
      while((10 + header.size() + 1) % 64 != 0)
        header += ' ';
      header += '\n';
      npy += char(header.size() & 0xff);
      npy += char(header.size() >> 8);
      npy += header;
      for(float v : {0.f, 1.f, 1.f, 2.f, 2.f, 3.f})
        npy.append(reinterpret_cast<const char*>(&v), sizeof(v));
      auto [d, file] = dialog(reader, "m.npy", npy);
      CHECK_FALSE(offered(*d, "delimiter"));
      CHECK_FALSE(offered(*d, "header"));
      CHECK_FALSE(offered(*d, "skipRows"));
    }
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

      // Counted without reading them, when the file is not a stream: more
      // than the rows of the probe
      const auto* reader = ctx.interfaces<ReaderList>().forPath(file);
      REQUIRE(reader);
      QString error;
      const auto probe = reader->probe(file, error);
      REQUIRE(probe);
      CHECK(probe->preview.size() == 64);
      CHECK(probe->rows == (name.endsWith(".arrows") ? -1 : 300));
    }
  });
}

TEST_CASE("Dataset import dialog: opens at once, the file read on a worker", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    CSVReader reader;
    const QString file = canonical(dir.path()) + "/sensors.csv";
    write_file(file, "time,x,y\n0,1,10\n0.5,2,20\n1.5,3,30\n");

    ImportDialog d{reader, file, false};
    // Before the event loop turns: open, reading, nothing to accept
    CHECK_FALSE(d.ready());
    CHECK(d.busy());
    auto* reading = d.findChild<QWidget*>("reading");
    REQUIRE(reading);
    CHECK(d.findChild<QLabel*>("readingText")->text() == "Reading sensors.csv...");
    CHECK(d.findChild<QTableWidget*>("preview") == nullptr);
    d.hideStorage();

    REQUIRE(waitFor([&] { return d.ready(); }));
    auto* preview = d.findChild<QTableWidget*>("preview");
    REQUIRE(preview);
    CHECK(preview->rowCount() == 3);
    CHECK(d.recipe().timeColumn == 0);
    CHECK_FALSE(d.findChild<QWidget*>("storage")->isVisibleTo(&d));
    CHECK_FALSE(d.findChild<QWidget*>("remember")->isVisibleTo(&d));
    CHECK(d.findChild<QWidget*>("reading") == nullptr);

    // A file that cannot be read: why, in the dialog
    const QString empty = canonical(dir.path()) + "/empty.csv";
    write_file(empty, "");
    ImportDialog e{reader, empty, false};
    REQUIRE(waitFor([&] { return !e.busy(); }));
    CHECK_FALSE(e.ready());
    CHECK_FALSE(e.readError().isEmpty());
    CHECK(e.findChild<QLabel*>("readingText")->text().contains("Could not import empty.csv"));
    // As a message box: small, a warning icon, Close
    CHECK(e.width() < 600);
    CHECK(e.height() < 300);
    CHECK_FALSE(e.findChild<QLabel*>("readingIcon")->isHidden());
    auto* close = e.findChild<QDialogButtonBox*>("readingButtons");
    REQUIRE(close);
    CHECK(close->standardButtons() == QDialogButtonBox::Close);
  });
}

TEST_CASE("Dataset import dialog: the preview's headers and the summary line", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    CSVReader reader;
    const auto open = [&](const QString& name, const QByteArray& contents) {
      const QString file = canonical(dir.path()) + "/" + name;
      write_file(file, contents);
      QString error;
      auto probe = reader.probe(file, error);
      REQUIRE(probe);
      auto d = std::make_unique<ImportDialog>(reader, file, std::move(*probe), false);
      // The time span is read on a worker
      REQUIRE(waitFor([&] { return !d->busy(); }));
      return d;
    };

    SECTION("malformed rows: a warning under the summary")
    {
      auto d = open("bad.csv", "time,x\n0,1\n0.5,\"2\n1,3\n");
      auto* summary = d->findChild<QLabel*>("summaryWarning");
      REQUIRE(summary);
      CHECK(summary->text().contains("Row 3: unclosed quote"));
    }
    SECTION("name, unit and type in the headers; the time column marked")
    {
      auto d = open("units.csv", "time,temperature (°C),state\n0,21.5,idle\n0.5,22,walking\n1,22.5,idle\n");
      auto* preview = d->findChild<QTableWidget*>("preview");
      REQUIRE(preview);
      REQUIRE(preview->columnCount() == 3);
      INFO(preview->horizontalHeaderItem(1)->text().toStdString());
      CHECK(preview->horizontalHeaderItem(1)->text() == QStringLiteral("temperature (°C)"));
      CHECK(preview->horizontalHeaderItem(1)->toolTip() == QStringLiteral("float"));
      CHECK(preview->horizontalHeaderItem(2)->text() == QStringLiteral("state"));
      CHECK(preview->horizontalHeaderItem(2)->toolTip() == QStringLiteral("string"));
      CHECK(preview->horizontalHeaderItem(0)->font().bold());
      CHECK_FALSE(preview->horizontalHeaderItem(1)->font().bold());
      CHECK(preview->item(0, 0)->background().style() != Qt::NoBrush);
      CHECK(preview->item(0, 1)->background().style() == Qt::NoBrush);
      // Another time column: the mark moves
      auto* time = d->findChild<QComboBox*>("timeColumn");
      time->setCurrentIndex(time->findData(-1));
      CHECK_FALSE(preview->horizontalHeaderItem(0)->font().bold());
      CHECK(preview->item(0, 0)->background().style() == Qt::NoBrush);
    }

    SECTION("a unit ossia has: its name there")
    {
      auto d = open("wind.csv", "time,wind (m s-1),gust [km/h],temp (degC)\n0,1,2,3\n1,2,3,4\n");
      auto* preview = d->findChild<QTableWidget*>("preview");
      REQUIRE(preview);
      REQUIRE(preview->columnCount() == 4);
      CHECK(preview->horizontalHeaderItem(1)->text() == QStringLiteral("wind (m/s)"));
      CHECK(preview->horizontalHeaderItem(2)->text() == QStringLiteral("gust (km/h)"));
      CHECK(preview->horizontalHeaderItem(3)->text() == QStringLiteral("temp (degC)"));
      CHECK(preview->horizontalHeaderItem(3)->toolTip() == QStringLiteral("int"));
    }

    SECTION("the time scale: what the box lasts, live, next to it; at a rate, the rate")
    {
      // 2 days of data, every 6 hours
      QByteArray text = "time,x\n";
      for(int i = 0; i <= 8; i++)
        text += QByteArray::number(i * 21600) + ",1\n";
      auto d = open("days.csv", text);
      auto* result = d->findChild<QLabel*>("scaleResult");
      auto* duration = d->findChild<QLabel*>("resultDuration");
      auto* order = d->findChild<QComboBox*>("order");
      auto* data = d->findChild<QSpinBox*>("scaleData");
      auto* score = d->findChild<QSpinBox*>("scaleScore");
      auto* scoreUnit = d->findChild<QComboBox*>("scaleScoreUnit");
      auto* warning = d->findChild<QLabel*>("summaryWarning");
      auto* rate = d->findChild<QDoubleSpinBox*>("rate");
      auto* rateResult = d->findChild<QLabel*>("rateResult");
      auto* scale = d->findChild<QWidget*>("scale");
      REQUIRE(result);
      REQUIRE(duration);
      REQUIRE(order);
      REQUIRE(data);
      REQUIRE(score);
      REQUIRE(scoreUnit);
      REQUIRE(warning);
      REQUIRE(rate);
      REQUIRE(rateResult);
      REQUIRE(scale);
      const QColor warn = score::Skin::instance().Warn1.color();
      const auto warned
          = [&](QLabel* l) { return l->palette().color(QPalette::WindowText) == warn; };
      // Days, 1:1: 48 h is unlikely in score, said in the warning colour and
      // in the tooltip; no line of its own
      CHECK(d->timeScale() == TimeScale{1, ScaleUnit::Day, 1, ScaleUnit::Day});
      CHECK(result->text() == "2 d 0 h");
      CHECK(duration->text() == "2 d 0 h");
      CHECK(warned(result));
      CHECK(warned(duration));
      CHECK(result->toolTip().endsWith("check the time unit and the scale"));
      CHECK_FALSE(warning->isVisibleTo(d.get()));
      // A day in 30 s: a minute
      scoreUnit->setCurrentIndex(scoreUnit->findData(int(ScaleUnit::Second)));
      score->setValue(30);
      CHECK(d->timeScale() == TimeScale{1, ScaleUnit::Day, 30, ScaleUnit::Second});
      CHECK(result->text() == "60 s");
      CHECK(duration->text() == "60 s");
      CHECK_FALSE(warned(result));
      CHECK(result->toolTip() == "Duration in score");
      // Over an hour in score
      scoreUnit->setCurrentIndex(scoreUnit->findData(int(ScaleUnit::Hour)));
      CHECK(result->text() == "2 d 12 h");
      CHECK(warned(result));
      // Two days in 30 hours
      data->setValue(2);
      CHECK(result->text() == "30 h 0 min");
      // The units, once chosen, stay as the settings change
      auto* unit = d->findChild<QComboBox*>("timeUnit");
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Milliseconds)));
      REQUIRE(waitFor([&] { return !d->busy(); }));
      CHECK(d->timeScale() == TimeScale{2, ScaleUnit::Day, 30, ScaleUnit::Hour});
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Seconds)));
      REQUIRE(waitFor([&] { return !d->busy(); }));

      // By row number, at 1 row/s: the rate says how long the 9 rows last,
      // 8 s, next to it; no scale, which is 1:1
      order->setCurrentIndex(order->findData(int(RowOrder::RowNumber)));
      REQUIRE(waitFor([&] { return !d->busy(); }));
      CHECK_FALSE(scale->isVisibleTo(d.get()));
      CHECK(rate->isVisibleTo(d.get()));
      CHECK(rateResult->isVisibleTo(d.get()));
      CHECK(d->timeScale() == TimeScale{});
      CHECK(rateResult->text() == "8 s");
      CHECK(duration->text() == "8 s");
      rate->setValue(4.);
      CHECK(rateResult->text() == "2 s");
      CHECK(duration->text() == "2 s");
      CHECK(d->importedSpan() == 2'000'000'000);
      // Back to By time: the scale as it was
      order->setCurrentIndex(order->findData(int(RowOrder::Sorted)));
      REQUIRE(waitFor([&] { return !d->busy(); }));
      CHECK(scale->isVisibleTo(d.get()));
      CHECK_FALSE(rate->isVisibleTo(d.get()));
      CHECK(d->timeScale() == TimeScale{2, ScaleUnit::Day, 30, ScaleUnit::Hour});
    }

    SECTION("rows, columns, times and duration")
    {
      auto d = open("sensors.csv", "time,x,y\n0.01,1,10\n20,2,20\n45,3,30\n");
      const auto s = d->summary();
      CHECK(s.rows == 3);
      CHECK_FALSE(s.estimated);
      CHECK(s.columns == 2);
      REQUIRE(s.first);
      REQUIRE(s.last);
      CHECK(*s.first == 0.01);
      CHECK(std::abs(*s.last - 45.) < 1e-9);
      CHECK_FALSE(s.warning);
      INFO(s.text.toStdString());
      // The data: its format, columns, rows, times and how often they come
      CHECK(s.text
            == QStringLiteral("CSV · 3 columns · 3 rows · 0.01 to 45 s (44.99 s) · 1 row every 25 s"));
      auto* label = d->findChild<QLabel*>("summary");
      REQUIRE(label);
      CHECK(label->text() == s.text);
      // The import: what the box lasts, the columns and rows
      CHECK(d->findChild<QLabel*>("resultDuration")->text() == "44.99 s");
      CHECK(d->findChild<QLabel*>("resultColumns")->text() == "2");
      CHECK(d->findChild<QLabel*>("resultRows")->text() == "3");

      // A column fewer: imported, not in the file
      d->findChild<QListWidget*>("columns")->item(2)->setCheckState(Qt::Unchecked);
      CHECK(d->summary().columns == 1);
      CHECK(d->findChild<QLabel*>("resultColumns")->text() == "1");
      CHECK(label->text().contains("3 columns"));

      // Milliseconds: 45 ms, too short to be right
      auto* unit = d->findChild<QComboBox*>("timeUnit");
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Milliseconds)));
      REQUIRE(waitFor([&] { return !d->busy(); }));
      CHECK(d->summary().warning);
      auto* result = d->findChild<QLabel*>("scaleResult");
      CHECK(result->text() == QStringLiteral("0.04499 s"));
      CHECK(result->toolTip().contains("check the time unit"));
      // Not a line of its own: that line is for what prevents Ok
      CHECK_FALSE(d->findChild<QLabel*>("summaryWarning")->isVisibleTo(d.get()));
      CHECK(label->text() == d->summary().text);
    }

    SECTION("dates, then no time column: times from 0 at the rate, not dates")
    {
      auto d = open(
          "dates.csv",
          "time,x\n2024-03-01T12:00:00Z,1\n2024-03-01T12:00:01Z,2\n2024-03-01T12:00:02Z,3\n");
      auto* time = d->findChild<QComboBox*>("timeColumn");
      auto* unit = d->findChild<QComboBox*>("timeUnit");
      auto* rate = d->findChild<QDoubleSpinBox*>("rate");
      auto* label = d->findChild<QLabel*>("summary");
      REQUIRE(time);
      REQUIRE(unit);
      REQUIRE(rate);
      REQUIRE(label);
      REQUIRE(unit->currentData().toInt() == int(TimeUnit::Iso8601));
      INFO(label->text().toStdString());
      CHECK(label->text().contains(
          QStringLiteral("2024-03-01 12:00:00 to 2024-03-01 12:00:02 (2 s) · 1 row every 1 s")));

      time->setCurrentIndex(time->findData(-1));
      rate->setValue(2.);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      // The unit, hidden, is still the one of the dates
      CHECK(unit->currentData().toInt() == int(TimeUnit::Iso8601));
      const auto s = d->summary();
      INFO(s.text.toStdString());
      REQUIRE(s.first);
      REQUIRE(s.last);
      CHECK(*s.first == 0.);
      CHECK(*s.last == 1.);
      // Rows at a rate have no times of their own
      CHECK(s.text == QStringLiteral("CSV · 2 columns · 3 rows"));
      CHECK(label->text() == s.text);
      CHECK(d->findChild<QLabel*>("rateResult")->text() == "1 s");
    }

    SECTION("two centuries at 1:1: the box stops at the longest, and says so")
    {
      QByteArray csv = "time,x\n";
      for(int y = 1800; y <= 2000; y += 10)
        csv += QByteArray::number(y) + "-01-01," + QByteArray::number(y) + "\n";
      auto d = open("centuries.csv", csv);
      const auto s = d->summary();
      CHECK(s.boxCapped);
      INFO(s.durationText.toStdString());
      CHECK(s.durationText.contains(" years "));
      CHECK(s.boxText.startsWith("12 years"));
      // The box's length, apart from the duration
      auto* box = d->findChild<QLabel*>("resultBox");
      REQUIRE(box);
      CHECK(box->text() == s.boxText);
      CHECK(d->findChild<QLabel*>("resultDuration")->text() == s.durationText);
      CHECK(d->findChild<QLabel*>("scaleResult")->toolTip().endsWith("box " + s.boxText));
    }

    SECTION("newest first, over the budget: the dates of the preview are an estimate")
    {
      QByteArray csv = "time,x\n";
      for(int i = 20000; i-- > 0;)
        csv += QByteArray::number(i) + "," + QByteArray::number(i % 7) + "\n";
      const QString file = canonical(dir.path()) + "/newest.csv";
      write_file(file, csv);
      OverBudget big{reader};
      QString error;
      auto probe = big.probe(file, error);
      REQUIRE(probe);
      ImportDialog d{big, file, std::move(*probe), false};
      REQUIRE(waitFor([&] { return !d.busy(); }));
      INFO(d.summary().text.toStdString());
      CHECK(d.summary().text.contains(" · about "));
      CHECK(d.findChild<QLabel*>("resultDuration")->text().startsWith("about "));
    }

    SECTION("sample indices at 48 kHz: a sliver, said as a warning")
    {
      auto d = open("indices.csv", "t,x\n1,1\n2,2\n3,3\n13,13\n14,14\n18,18\n19,19\n20,20\n22,22\n");
      auto* unit = d->findChild<QComboBox*>("timeUnit");
      auto* rate = d->findChild<QDoubleSpinBox*>("rate");
      auto* label = d->findChild<QLabel*>("summary");
      REQUIRE(unit);
      REQUIRE(rate);
      REQUIRE(label);
      unit->setCurrentIndex(unit->findData(int(TimeUnit::SampleIndex)));
      rate->setValue(48000.);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      auto s = d->summary();
      REQUIRE(s.first);
      REQUIRE(s.last);
      CHECK(std::abs(*s.last - *s.first - 21. / 48000.) < 1e-9);
      CHECK(s.warning);
      CHECK(s.text.contains("48000 samples/s"));
      auto* warning = d->findChild<QLabel*>("scaleResult");
      REQUIRE(warning);
      CHECK(warning->toolTip().endsWith(QStringLiteral("check the rate")));
      // At 10 per second: 2.1 s, fine
      rate->setValue(10.);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      s = d->summary();
      CHECK_FALSE(s.warning);
      CHECK(std::abs(*s.last - *s.first - 2.1) < 1e-9);
      CHECK(warning->toolTip() == "Duration in score");

      // Over an hour: also unlikely
      unit->setCurrentIndex(unit->findData(int(TimeUnit::Seconds)));
      rate->setValue(1.);
      auto* time = d->findChild<QComboBox*>("timeColumn");
      time->setCurrentIndex(time->findData(-1));
      rate->setValue(0.001);
      REQUIRE(waitFor([&] { return !d->busy(); }));
      s = d->summary();
      // 9 rows at a row per 1000 s
      CHECK(*s.last == 8000.);
      CHECK(s.warning);
    }

    SECTION("a file longer than the preview: rows read, or estimated over the budget")
    {
      QByteArray csv = "time,x\n";
      for(int i = 0; i < 20000; i++)
        csv += QByteArray::number(i * 0.01, 'f', 2) + "," + QByteArray::number(i % 7) + "\n";
      {
        // The memory budget holds it: its rows and times are read
        auto d = open("long.csv", csv);
        const auto s = d->summary();
        CHECK_FALSE(s.estimated);
        CHECK(s.rows == 20000);
        REQUIRE(s.last);
        CHECK(std::abs(*s.last - 199.99) < 1e-6);
        CHECK(s.text.contains(QStringLiteral(" · 20000 rows · ")));
        CHECK(d->findChild<QLabel*>("resultRows")->text() == "20000");
        CHECK(d->findChild<QLabel*>("resultDuration")->text() == "3 min 19 s");
      }
      // Over it: estimated from the preview
      OverBudget big{reader};
      const QString file = canonical(dir.path()) + "/long.csv";
      QString error;
      auto probe = big.probe(file, error);
      REQUIRE(probe);
      ImportDialog d{big, file, std::move(*probe), false};
      REQUIRE(waitFor([&] { return !d.busy(); }));
      const auto s = d.summary();
      CHECK(s.estimated);
      CHECK(s.rows > 15000);
      CHECK(s.rows < 25000);
      REQUIRE(s.last);
      // The end read from the end of the file
      CHECK(std::abs(*s.last - 199.99) < 1e-6);
      CHECK(s.text.contains(QStringLiteral(" · about ")));
      CHECK(d.findChild<QLabel*>("resultRows")->text().startsWith("about "));
    }

    if(const auto dir = qEnvironmentVariable("DATASET_DIALOG_SHOTS"); !dir.isEmpty())
    {
      // The dialog as a sensor log and as sample indices at 48 kHz show it
      for(bool samples : {false, true})
      {
        QByteArray csv = samples ? "sample" : "time";
        csv += ",temperature (°C),humidity (%),pressure (hPa),light (lux),battery (V),state\n";
        for(int i = 0; i < 5000; i++)
        {
          const double x = i;
          csv += (samples ? QByteArray::number(i * 3) : QByteArray::number(0.0118 + i * 0.016, 'g', 6))
                 + "," + QByteArray::number(21. + 2.5 * std::sin(x / 800.), 'f', 3) + ","
                 + QByteArray::number(45. + 8. * std::sin(x / 1300.), 'f', 2) + ","
                 + QByteArray::number(1013. + 1.5 * std::sin(x / 2000.), 'f', 2) + ","
                 + QByteArray::number(300. + 280. * std::sin(x / 700.), 'f', 1) + ","
                 + QByteArray::number(4.15 - 0.5 * x / 5000., 'f', 4) + ","
                 + (i / 400 % 3 == 0 ? "idle" : i / 400 % 3 == 1 ? "walking" : "running") + "\n";
        }
        auto d = open(samples ? "sample_log.csv" : "sensor_log.csv", csv);
        if(samples)
          d->findChild<QDoubleSpinBox*>("rate")->setValue(48000.);
        d->resize(900, 640);
        d->show();
        QCoreApplication::processEvents();
        d->grab().save(dir + (samples ? "/import_samples.png" : "/import.png"));
        d->close();
      }
    }

    SECTION("two parts, the data and the import; the rate only where it applies")
    {
      auto d = open("g.csv", "time,x\n0,1\n1,2\n");
      auto* rate = d->findChild<QDoubleSpinBox*>("rate");
      auto* header = d->findChild<QCheckBox*>("header");
      auto* skip = d->findChild<QSpinBox*>("skipRows");
      auto* delimiter = d->findChild<QComboBox*>("delimiter");
      auto* data = d->findChild<QGroupBox*>("data");
      auto* import = d->findChild<QGroupBox*>("import");
      REQUIRE(rate);
      REQUIRE(header);
      REQUIRE(skip);
      REQUIRE(delimiter);
      REQUIRE(data);
      REQUIRE(import);
      d->show();
      CHECK_FALSE(rate->isVisibleTo(d.get()));
      // How the file reads with the data, above; what is made of it below
      for(QWidget* w :
          {(QWidget*)header, (QWidget*)skip, (QWidget*)delimiter,
           d->findChild<QWidget*>("timeColumn"), d->findChild<QWidget*>("preview"),
           d->findChild<QWidget*>("summary")})
        CHECK(data->isAncestorOf(w));
      auto* order = d->findChild<QComboBox*>("order");
      auto* storage = d->findChild<QWidget*>("storage");
      for(QWidget* w :
          {(QWidget*)order, storage, d->findChild<QWidget*>("scale"),
           d->findChild<QWidget*>("columns"), d->findChild<QWidget*>("result")})
        CHECK(import->isAncestorOf(w));
      CHECK(data->mapTo(d.get(), QPoint{}).y() < import->mapTo(d.get(), QPoint{}).y());
      // The settings in one column
      CHECK(storage->mapTo(d.get(), QPoint{}).x() == order->mapTo(d.get(), QPoint{}).x());
      // The result next to them
      CHECK(d->findChild<QWidget*>("result")->mapTo(d.get(), QPoint{}).x()
            > order->mapTo(d.get(), QPoint{}).x() + order->width());
      d->hideStorage();
      CHECK_FALSE(storage->isVisible());
      d->close();
    }
  });
}

namespace
{
//! A file whose probe is quick and whose size and time span take long:
//! they wait until released (or 5 s), noting the thread they run on.
struct SlowSpanReader final : Reader
{
  SCORE_CONCRETE("4d9b6a20-8f1e-4c37-a5d2-1b7e9f3c6a85")
public:
  static inline std::atomic_bool released{};
  static inline std::atomic_bool timedOut{};
  static inline std::atomic<QThread*> spanThread{};
  static inline std::atomic<QThread*> sizeThread{};

  QString format() const noexcept override { return QStringLiteral("slowspan"); }
  QSet<QString> extensions() const noexcept override
  {
    return {QStringLiteral("slowspan")};
  }
  std::optional<Probe> probe(const QString&, QString&) const override
  {
    Probe p;
    p.names = {"t", "x"};
    p.types = {ossia::val_type::FLOAT, ossia::val_type::FLOAT};
    p.preview = {{"0", "1"}, {"2.5", "2"}};
    p.suggested.format = format();
    p.suggested.timeColumn = 0;
    return p;
  }
  static void hold()
  {
    QElapsedTimer t;
    t.start();
    while(!released && t.elapsed() < 5000)
      QThread::msleep(1);
    timedOut = timedOut || !released;
  }
  std::optional<int64_t> timeSpan(const QString&, const Recipe&) const override
  {
    spanThread = QThread::currentThread();
    hold();
    return 2'500'000'000LL;
  }
  int64_t memoryEstimate(const QString&, const Recipe&) const override
  {
    sizeThread = QThread::currentThread();
    hold();
    return 64;
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    TableBuilder b{1};
    b.setName(0, "x");
    b.time(0);
    b.number(0, 1, false);
    b.endRow();
    b.time(2'500'000'000LL);
    b.number(0, 2, false);
    b.endRow();
    return b.finalize();
  }
};
}

// The size of a file to embed and its time span (the box's length) are read
// on a worker: the window goes on, says "Reading…" when it lasts, and the box
// gets the span.
TEST_CASE("Dataset drop: JSON Lines, their rows estimated from their lines", "[dataset][drop][jsonl]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = canonical(dir.path());

    SECTION("dropped: a Dataset of its lines, as long as they are")
    {
      auto* doc = project_document(ctx, project);
      const QString file = project + "/data/sensors.jsonl";
      write_file(
          file, "{\"time\": 0.25, \"x\": 1}\n\n{\"time\": 0.75, \"x\": 2, \"y\": 5}\r\n"
                "{\"time\": 1.75, \"x\": 3}\n");
      setDropSettings(ctx, false, false);
      DialogAnswer none{[](QWidget& w) { w.close(); }};
      const auto res = drop(*doc, file);
      CHECK_FALSE(none.asked);
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      CHECK(proc.recipe().format == "json");
      CHECK(proc.recipe().timeColumn == 0);
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(1500));
      REQUIRE(waitFor([&] { return ready(proc); }));
      CHECK(proc.table()->rows == 3);
      REQUIRE(proc.table()->columns.size() == 2);
      CHECK(proc.table()->columns[1].name == "y");
    }

    SECTION("in the import dialog: about as many rows as lines")
    {
      QByteArray lines;
      for(int i = 0; i < 20000; i++)
        lines += "{\"time\": " + QByteArray::number(i * 0.01, 'f', 2) + ", \"x\": "
                 + QByteArray::number(i % 7) + ", \"label\": \"sensor\"}\n";
      const QString file = project + "/long.ndjson";
      write_file(file, lines);
      JSONDataReader reader;
      QString error;
      auto probe = reader.probe(file, error);
      INFO(error.toStdString());
      REQUIRE(probe);
      {
        // Within the memory budget: read, counted
        ImportDialog d{reader, file, *probe, false};
        REQUIRE(waitFor([&] { return !d.busy(); }));
        const auto s = d.summary();
        CHECK_FALSE(s.estimated);
        CHECK(s.rows == 20000);
      }
      OverBudget big{reader};
      ImportDialog d{big, file, std::move(*probe), false};
      REQUIRE(waitFor([&] { return !d.busy(); }));
      const auto s = d.summary();
      CHECK(s.estimated);
      CHECK(s.rows > 19000);
      CHECK(s.rows < 21000);
      REQUIRE(s.last);
      // The end read from the end of the file
      CHECK(std::abs(*s.last - 199.99) < 1e-6);
      CHECK(s.text.contains(QStringLiteral(" · about ")));
    }
  });
}

TEST_CASE("Dataset drop: the size and time span of the file are read on a worker", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("slowspan")))
      readers.insert(std::make_unique<SlowSpanReader>());
    SlowSpanReader::released = false;
    SlowSpanReader::timedOut = false;

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/long.slowspan";
    write_file(file, "x");
    setDropSettings(ctx, false, true);

    // Runs on the GUI while the worker holds the span: the GUI turns
    QString shown;
    bool turned = false;
    // The progress shows after a delay, longer on a loaded machine
    QElapsedTimer since;
    since.start();
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, [&] {
      turned = true;
      for(auto* w : QApplication::topLevelWidgets())
        if(auto* p = qobject_cast<QProgressDialog*>(w); p && p->isVisible())
          shown = p->labelText();
      if(shown.isEmpty() && since.elapsed() < 4000)
        return;
      poll.stop();
      SlowSpanReader::released = true;
    });
    poll.start();
    const auto res = drop(*doc, file);
    CHECK(turned);
    CHECK_FALSE(SlowSpanReader::timedOut);
    CHECK(shown == "Reading long.slowspan...");
    CHECK(SlowSpanReader::spanThread.load() != QThread::currentThread());
    CHECK(SlowSpanReader::sizeThread.load() != QThread::currentThread());
    REQUIRE(res.datasets == 1);
    REQUIRE(res.duration);
    CHECK(*res.duration == TimeVal::fromMsecs(2500));
    CHECK(res.dataset->storage() == StorageMode::Embedded);
    REQUIRE(waitFor([&] { return ready(*res.dataset); }));
    CHECK(res.dataset->table()->rows == 2);
  });
}

namespace
{
//! Probes that wait until released (or 5 s).
struct HeldProbeReader final : Reader
{
  SCORE_CONCRETE("9a3e5c71-2b8d-4f60-a1c4-7d0e6b9f2a38")
public:
  static inline std::atomic_bool released{};
  static inline std::atomic_bool timedOut{};

  QString format() const noexcept override { return QStringLiteral("heldprobe"); }
  QSet<QString> extensions() const noexcept override
  {
    return {QStringLiteral("heldprobe")};
  }
  std::optional<Probe> probe(const QString&, QString&) const override
  {
    QElapsedTimer t;
    t.start();
    while(!released && t.elapsed() < 5000)
      QThread::msleep(1);
    timedOut = timedOut || !released;
    Probe p;
    p.names = {"x"};
    p.preview = {{"1"}};
    p.suggested.format = format();
    return p;
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString& e) const override
  {
    e = QStringLiteral("not read in this test");
    return {};
  }
};
}

// A file dropped on a Dataset's node is probed on a worker; the process
// removed meanwhile, the drop does nothing.
TEST_CASE("Dataset drop on a node: the process gone during the probe, nothing done", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("heldprobe")))
      readers.insert(std::make_unique<HeldProbeReader>());
    HeldProbeReader::released = false;
    HeldProbeReader::timedOut = false;

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, false, false);
    const QString file = canonical(dir.path()) + "/late.heldprobe";
    write_file(file, "x");
    auto* proc = dynamic_cast<ProcessModel*>(
        add_process(*doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
    REQUIRE(proc);
    QPointer<ProcessModel> alive = proc;
    auto& stack = doc->commandStack();
    const auto id = proc->id();

    // While the probe is out, the process is removed: then the probe ends
    QTimer::singleShot(100, [&] {
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{base_interval(*doc), id});
      HeldProbeReader::released = true;
    });
    const int before = stack.currentIndex();
    NodeDropHandler{}.drop(
        *proc, score::FilePath{file, file, "late.heldprobe", "late"}, doc->context());
    CHECK_FALSE(alive);
    CHECK_FALSE(HeldProbeReader::timedOut);
    // The removal only
    CHECK(stack.currentIndex() == before + 1);
  });
}

// Without the import dialog, a file with a time column plays by time,
// whatever its size: no question is asked, no size decides.
TEST_CASE("Dataset drop: a file plays by time whatever its size, unasked", "[dataset][drop][order]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, false, false);
    QByteArray text = "time,x\n";
    // Fractional seconds: the unit is not asked
    for(int i = 0; i < 100'000; i++)
      text += QByteArray::number(i % 1000 == 999 ? i - 500 : i) + ".5,1234567\n";
    const QString big = canonical(dir.path()) + "/big.csv";
    write_file(big, text);
    REQUIRE(QFileInfo{big}.size() > (int64_t(1) << 20));
    const QString smallFile = canonical(dir.path()) + "/small.csv";
    write_file(smallFile, "time,x\n0.5,1\n2.5,2\n1.5,3\n");

    for(const auto& file : {big, smallFile})
    {
      INFO(file.toStdString());
      bool asked = false;
      QTimer none;
      none.setInterval(5);
      QObject::connect(&none, &QTimer::timeout, [&] {
        if(auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
        {
          asked = true;
          box->close();
        }
      });
      none.start();
      const auto res = drop(*doc, file);
      score::test::run_events_for(50);
      CHECK_FALSE(asked);
      REQUIRE(res.datasets == 1);
      CHECK(res.dataset->recipe().order == RowOrder::Sorted);
      REQUIRE(waitFor([&] { return ready(*res.dataset); }));
      const auto& time = res.dataset->table()->time;
      CHECK(std::is_sorted(time.begin(), time.end()));
    }
  });
}

// With the import dialog, the order of the rows is its Order combo, By time
// to start with whatever the size of the file, in the only window.
TEST_CASE("Dataset drop: the import dialog asks the order, in the only window", "[dataset][drop][order]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, true, false);
    QByteArray text = "time,x\n";
    for(int i = 0; i < 100'000; i++)
      text += QByteArray::number(i % 1000 == 999 ? i - 500 : i) + ".5,1234567\n";
    const QString big = canonical(dir.path()) + "/big.csv";
    write_file(big, text);
    REQUIRE(QFileInfo{big}.size() > (int64_t(1) << 20));
    const QString smallFile = canonical(dir.path()) + "/small.csv";
    write_file(smallFile, "time,x\n0.5,1\n2.5,2\n1.5,3\n");

    // Every window a drop opens; the dialog answered with @p order, or left
    // as it opens when nullopt
    struct Windows
    {
      QTimer timer;
      QList<QPointer<QWidget>> seen;
      int questions{};
      std::optional<RowOrder> shown;
      bool orderVisible{}, unitVisible{}, rateVisible{};
      QString summary;
      explicit Windows(std::optional<RowOrder> order)
      {
        timer.setInterval(5);
        QObject::connect(&timer, &QTimer::timeout, [this, order] {
          auto* w = QApplication::activeModalWidget();
          if(!w || seen.contains(w))
            return;
          if(auto* d = qobject_cast<ImportDialog*>(w); d && (!d->ready() || d->busy()))
            return;
          seen.push_back(w);
          if(auto* box = qobject_cast<QMessageBox*>(w))
          {
            questions++;
            box->close();
            return;
          }
          auto* d = qobject_cast<ImportDialog*>(w);
          if(!d)
            return;
          auto* combo = d->findChild<QComboBox*>("order");
          if(!combo)
          {
            d->reject();
            return;
          }
          shown = RowOrder(combo->currentData().toInt());
          orderVisible = combo->isVisibleTo(d);
          summary = d->findChild<QLabel*>("summary")->text();
          if(order)
            combo->setCurrentIndex(combo->findData(int(*order)));
          unitVisible = d->findChild<QWidget*>("timeUnit")->isVisibleTo(d);
          rateVisible = d->findChild<QWidget*>("rate")->isVisibleTo(d);
          d->accept();
        });
        timer.start();
      }
    };

    for(const auto order :
        {std::optional<RowOrder>{}, std::optional{RowOrder::Sorted},
         std::optional{RowOrder::AsStored}, std::optional{RowOrder::RowNumber}})
    {
      INFO("chosen: " << (order ? int(*order) : -1));
      auto& stack = doc->commandStack();
      const int before = stack.currentIndex();
      const auto boxes = mainScenario(*doc)->intervals.size();
      Windows windows{order};
      const auto res = drop(*doc, big);
      score::test::run_events_for(50);
      // The dialog only: no question after it, no progress for this size
      CHECK(windows.seen.size() == 1);
      CHECK(windows.questions == 0);
      CHECK(windows.orderVisible);
      // By time, as for any file; the size is not said
      CHECK(windows.shown == RowOrder::Sorted);
      INFO(windows.summary.toStdString());
      CHECK(windows.summary.contains(" · 100000 rows"));
      // By row number the time is a column: no unit, a rate
      CHECK(windows.unitVisible == (order != RowOrder::RowNumber));
      CHECK(windows.rateVisible == (order == RowOrder::RowNumber));
      REQUIRE(res.datasets == 1);
      const RowOrder expected = order.value_or(RowOrder::Sorted);
      CHECK(res.dataset->recipe().order == expected);
      REQUIRE(waitFor([&] { return ready(*res.dataset); }));
      CHECK(res.dataset->table()->rows == 100'000);
      if(expected == RowOrder::Sorted)
        CHECK(res.dataset->table()->time[999] > res.dataset->table()->time[998]);
      else if(expected == RowOrder::AsStored)
        CHECK(res.dataset->table()->time[999] == res.dataset->table()->time[998]);
      else
        CHECK(res.dataset->table()->time.empty());

      // One step: undone, no box
      CHECK(stack.currentIndex() == before + 1);
      stack.undo();
      CHECK(mainScenario(*doc)->intervals.size() == boxes);
    }

    // A small file: by time too
    Windows windows{std::nullopt};
    const auto res = drop(*doc, smallFile);
    score::test::run_events_for(50);
    CHECK(windows.seen.size() == 1);
    CHECK(windows.questions == 0);
    CHECK(windows.shown == RowOrder::Sorted);
    CHECK(windows.summary.contains(" · 3 rows"));
    REQUIRE(res.datasets == 1);
    CHECK(res.dataset->recipe().order == RowOrder::Sorted);
  });
}

// A drop with the dialog, a linked default, a small file: exactly one window.
TEST_CASE("Dataset drop: a drop opens one window at most", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/sensors.csv";
    write_file(file, "time,x,y\n0,1,10\n0.5,2,20\n1.5,3,30\n");
    for(const bool dialog : {true, false})
      for(const bool embed : {false, true})
      {
        INFO("dialog " << dialog << ", embedded " << embed);
        setDropSettings(ctx, dialog, embed);
        QList<QPointer<QWidget>> seen;
        int dialogs = 0;
        QTimer timer;
        timer.setInterval(5);
        QObject::connect(&timer, &QTimer::timeout, [&] {
          auto* w = QApplication::activeModalWidget();
          if(!w || seen.contains(w))
            return;
          if(auto* d = qobject_cast<ImportDialog*>(w); d && (!d->ready() || d->busy()))
            return;
          seen.push_back(w);
          dialogs += qobject_cast<ImportDialog*>(w) != nullptr;
          if(auto* d = qobject_cast<QDialog*>(w))
            d->accept();
        });
        timer.start();
        const auto res = drop(*doc, file);
        score::test::run_events_for(50);
        CHECK(seen.size() == (dialog ? 1 : 0));
        CHECK(dialogs == (dialog ? 1 : 0));
        REQUIRE(res.datasets == 1);
        CHECK(res.dataset->storage() == (embed ? StorageMode::Embedded : StorageMode::Reference));
      }
  });
}

// With DATASET_SCREEN_DIR set: every window a drop opens, in turn, saved
// there; each answered with its default (OK, or the default button).
TEST_CASE("Dataset drop: the windows of a drop, as screenshots", "[dataset][drop][screens]")
{
  const QByteArray env = qgetenv("DATASET_SCREEN_DIR");
  if(env.isEmpty())
    return;
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    const QString out = QString::fromUtf8(env);
    QDir{}.mkpath(out);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, true, false);

    // Each window once, as shown, then its default answer
    struct Shots
    {
      QTimer timer;
      QPointer<QWidget> last;
      QStringList names;
      Shots(const QString& out, const QString& prefix)
      {
        timer.setInterval(20);
        QObject::connect(&timer, &QTimer::timeout, [this, out, prefix] {
          auto* w = QApplication::activeModalWidget();
          if(!w || w == last || qobject_cast<QProgressDialog*>(w))
            return;
          if(auto* d = qobject_cast<ImportDialog*>(w); d && (!d->ready() || d->busy()))
            return;
          last = w;
          QCoreApplication::processEvents();
          const QString name = prefix + "-" + QString::number(names.size() + 1);
          names.push_back(name);
          w->grab().save(out + "/" + name + ".png");
          if(auto* box = qobject_cast<QMessageBox*>(w))
          {
            if(auto* b = box->defaultButton())
              b->click();
            else
              box->close();
          }
          else if(auto* d = qobject_cast<QDialog*>(w))
            d->accept();
        });
        timer.start();
      }
    };

    const QString csv = canonical(dir.path()) + "/sensors.csv";
    {
      QByteArray text = "time,speed (m/s),angle (deg),x,y,z\n";
      for(int i = 0; i < 200; i++)
        text += QByteArray::number(i * 0.05) + "," + QByteArray::number(i % 7) + ","
                + QByteArray::number(i % 90) + ",1,2,3\n";
      write_file(csv, text);
    }
    {
      Shots s{out, "import-csv"};
      drop(*doc, csv);
    }

    const QString big = canonical(dir.path()) + "/large.csv";
    {
      QByteArray text = "time,x\n";
      for(int i = 0; i < 100'000; i++)
        text += QByteArray::number(i) + ".5,1234567\n";
      write_file(big, text);
    }
    {
      Shots s{out, "import-large"};
      drop(*doc, big);
    }

    // A Dataset whose table is embedded gets another file
    {
      auto* proc = dynamic_cast<ProcessModel*>(
          add_process(*doc, QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a"), {}));
      REQUIRE(proc);
      Recipe r;
      r.format = "csv";
      r.timeColumn = 0;
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new SetRecipe{*proc, r});
      disp.submit(new SetSource{*proc, csv});
      REQUIRE(waitFor([&] { return ready(*proc); }));
      disp.submit(new SetStorage{*proc, StorageMode::Embedded});
      const QString other = canonical(dir.path()) + "/other.csv";
      write_file(other, "time,a,b\n0,1,2\n0.5,3,4\n1,5,6\n");
      Shots s{out, "import-embedded"};
      NodeDropHandler{}.drop(
          *proc, score::FilePath{other, other, "other.csv", "other"}, doc->context());
    }
  });
}

namespace
{
//! A file whose span is not known before it is read, as JSON over 1 MiB, and
//! whose read waits until released (or 5 s).
struct HeldReadReader final : Reader
{
  SCORE_CONCRETE("2b7e5c1a-94d3-4f08-b6a2-7c3e1d9f0a54")
public:
  static inline std::atomic_bool released{};
  static inline std::atomic_int reads{};

  QString format() const noexcept override { return QStringLiteral("heldread"); }
  QSet<QString> extensions() const noexcept override
  {
    return {QStringLiteral("heldread")};
  }
  std::optional<Probe> probe(const QString&, QString&) const override
  {
    Probe p;
    p.names = {"t", "x"};
    p.types = {ossia::val_type::FLOAT, ossia::val_type::FLOAT};
    p.preview = {{"0", "1"}, {"60", "2"}};
    p.suggested.format = format();
    p.suggested.timeColumn = 0;
    return p;
  }
  std::optional<int64_t> timeSpan(const QString&, const Recipe&) const override
  {
    return std::nullopt;
  }
  //! Its columns are known at once; its rows only once released
  std::optional<ColumnList>
  columns(const QString&, const Recipe&, QString&) const override
  {
    ColumnInfo x;
    x.name = "x";
    return ColumnList{x};
  }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    QElapsedTimer t;
    t.start();
    while(!released && t.elapsed() < 5000)
      QThread::msleep(1);
    reads++;
    TableBuilder b{1};
    b.setName(0, "x");
    for(int i = 0; i < 3; i++)
    {
      b.time(int64_t(i) * 3600 * 1'000'000'000LL);
      b.number(0, i, false);
      b.endRow();
    }
    return b.finalize();
  }
};

Scenario::IntervalModel& boxOf(const ProcessModel& p)
{
  auto* box = qobject_cast<Scenario::IntervalModel*>(p.parent());
  REQUIRE(box);
  return *box;
}
}

// Everything undoable: a drop is one step, made once what it needs is known.
// The read that ends after it never resizes the box nor adds a step, whatever
// the user did meanwhile; a file whose span needs the whole file keeps the
// default length.
TEST_CASE("Dataset drop: the read ending later changes neither the box nor the undo steps", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("heldread")))
      readers.insert(std::make_unique<HeldReadReader>());
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/hours.heldread";
    write_file(file, "x");
    setDropSettings(ctx, false, false);
    DialogAnswer none{[](QWidget& w) { w.close(); }};

    SECTION("the read ends after the drop")
    {
      HeldReadReader::released = false;
      HeldReadReader::reads = 0;
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      auto& stack = doc->commandStack();
      const auto res = drop(*doc, file);
      REQUIRE(res.datasets == 1);
      // No span before the read: the default length
      CHECK_FALSE(res.duration);
      auto& proc = *res.dataset;
      const int steps = stack.currentIndex();
      const TimeVal length = boxOf(proc).duration.defaultDuration();
      CHECK(proc.status() == ProcessModel::Status::Loading);
      // Its outlets come with its step, not with the read
      REQUIRE(proc.outlets().size() == 1);
      CHECK(proc.outlets()[0]->name() == "x");
      auto* outlet = proc.outlets()[0];

      HeldReadReader::released = true;
      REQUIRE(waitFor([&] { return ready(proc); }));
      REQUIRE(proc.outlets().size() == 1);
      CHECK(proc.outlets()[0] == outlet);
      // Two hours of data, the box as it was
      CHECK(proc.table()->time.back() == 2 * 3600 * 1'000'000'000LL);
      CHECK(boxOf(proc).duration.defaultDuration() == length);
      CHECK(stack.currentIndex() == steps);
      score::test::run_events_for(100);
      CHECK(stack.currentIndex() == steps);
    }
    SECTION("the box removed while it is read")
    {
      HeldReadReader::released = false;
      HeldReadReader::reads = 0;
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      auto& stack = doc->commandStack();
      const int before = stack.currentIndex();
      const auto res = drop(*doc, file);
      REQUIRE(res.datasets == 1);
      CHECK(stack.currentIndex() == before + 1);
      stack.undo();
      CHECK(stack.currentIndex() == before);
      HeldReadReader::released = true;
      REQUIRE(waitFor([&] { return HeldReadReader::reads >= 1; }));
      score::test::run_events_for(200);
      // Nothing came back, nothing was added
      CHECK(stack.currentIndex() == before);
      CHECK(stack.canRedo());
      stack.redo();
      CHECK(stack.currentIndex() == before + 1);
    }
    SECTION("a JSON file over 1 MiB: the default length, kept once read")
    {
      // Seven days of rows, every 30 s: the span needs the whole file
      QByteArray text = "[";
      for(int i = 0; i < 7 * 24 * 120; i++)
        text += (i ? ",\n" : "") + QByteArray("{\"time\":")
                + QByteArray::number(1700000000000LL + int64_t(i) * 30000)
                + ",\"flux\":1.25e-6,\"energy\":\"0.1-0.8nm\"}";
      text += "]";
      const QString json = canonical(dir.path()) + "/xrays.json";
      write_file(json, text);
      REQUIRE(QFileInfo{json}.size() > (1 << 20));
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      auto& stack = doc->commandStack();
      const auto res = drop(*doc, json);
      REQUIRE(res.datasets == 1);
      CHECK(res.dataset->recipe().timeColumn == 0);
      CHECK_FALSE(res.duration);
      const int steps = stack.currentIndex();
      const TimeVal length = boxOf(*res.dataset).duration.defaultDuration();
      REQUIRE(waitFor([&] { return ready(*res.dataset); }));
      CHECK(res.dataset->table()->rows == 7 * 24 * 120);
      CHECK(boxOf(*res.dataset).duration.defaultDuration() == length);
      CHECK(stack.currentIndex() == steps);
    }
    CHECK_FALSE(none.asked);
  });
}

namespace
{
//! With DATASET_SCREEN_DIR set, @p w saved there as @p name.png, as shown.
void dialogShot(QWidget& w, const QString& name)
{
  const QByteArray env = qgetenv("DATASET_SCREEN_DIR");
  if(env.isEmpty())
    return;
  QDir{}.mkpath(QString::fromUtf8(env));
  w.resize(900, 640);
  w.show();
  QCoreApplication::processEvents();
  w.grab().save(QString::fromUtf8(env) + "/" + name + ".png");
  w.hide();
}
}

// Ok is enabled only when the settings shown can be imported; otherwise the
// line under the preview says why.
TEST_CASE("Dataset import dialog: why Ok is disabled is said under the preview", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto open = [&](const char* name, const char* text) {
      const QString file = canonical(dir.path()) + "/" + name;
      write_file(file, text);
      CSVReader reader;
      QString error;
      auto probe = reader.probe(file, error);
      REQUIRE(probe);
      return std::make_pair(file, std::move(*probe));
    };
    const auto check = [](ImportDialog& d, const QString& expected) {
      REQUIRE(waitFor([&] { return !d.busy(); }));
      auto* ok = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
      auto* label = d.findChild<QLabel*>("summaryWarning");
      REQUIRE(ok);
      REQUIRE(label);
      INFO(label->text().toStdString());
      // Disabled exactly when there is a reason, and the reason is shown
      CHECK(ok->isEnabled() == d.whyNotAccepted().isEmpty());
      if(expected.isEmpty())
      {
        CHECK(ok->isEnabled());
        return;
      }
      CHECK_FALSE(ok->isEnabled());
      CHECK(label->isVisibleTo(&d));
      CHECK(label->text().contains(expected));
    };

    CSVReader reader;
    SECTION("no column")
    {
      auto [file, probe] = open("two.csv", "time,x,y\n0,1,2\n1,2,3\n");
      ImportDialog d{reader, file, probe, false};
      check(d, {});
      auto* columns = d.findChild<QListWidget*>("columns");
      columns->item(1)->setCheckState(Qt::Unchecked);
      columns->item(2)->setCheckState(Qt::Unchecked);
      check(d, "No column checked besides the time column");
      dialogShot(d, "import-ok-disabled-no-column");
      auto* time = d.findChild<QComboBox*>("timeColumn");
      time->setCurrentIndex(time->findData(-1));
      for(int i = 0; i < columns->count(); i++)
        columns->item(i)->setCheckState(Qt::Unchecked);
      check(d, "No column checked");
      columns->item(1)->setCheckState(Qt::Checked);
      check(d, {});
    }
    SECTION("the only column, as the time")
    {
      // Never suggested: it would leave nothing to play
      auto [file, probe] = open("one.csv", "time\n0\n1\n2\n");
      CHECK(probe.suggested.timeColumn == -1);
      ImportDialog d{reader, file, probe, false};
      check(d, {});
      auto* time = d.findChild<QComboBox*>("timeColumn");
      time->setCurrentIndex(time->findData(0));
      check(d, "The time column is the only column");
      dialogShot(d, "import-ok-disabled-only-column");
      time->setCurrentIndex(time->findData(-1));
      check(d, {});
    }
    SECTION("more rows skipped than the file has")
    {
      auto [file, probe] = open("short.csv", "time,x\n0,1\n1,2\n");
      ImportDialog d{reader, file, probe, false};
      check(d, {});
      d.findChild<QSpinBox*>("skipRows")->setValue(10);
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK_FALSE(d.whyNotAccepted().isEmpty());
      check(d, d.whyNotAccepted());
      dialogShot(d, "import-ok-disabled-skip-rows");
      d.findChild<QSpinBox*>("skipRows")->setValue(0);
      check(d, {});
    }
  });
}

// The order in the import dialog: the four orders and "Last row first",
// which By time does not take; a file written newest first, its times from
// the earliest.
TEST_CASE("Dataset import dialog: the order and the last row first", "[dataset][drop][order]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/newest.csv";
    write_file(file, "time,x\n1700000100,3\n1700000050,2\n1700000000,1\n");
    CSVReader reader;
    QString error;
    auto probe = reader.probe(file, error);
    REQUIRE(probe);
    CHECK(probe->suggested.timeUnit == TimeUnit::EpochSeconds);
    ImportDialog d{reader, file, *probe, false};
    REQUIRE(waitFor([&] { return !d.busy(); }));
    auto* order = d.findChild<QComboBox*>("order");
    auto* reverse = d.findChild<QCheckBox*>("reverseRows");
    REQUIRE(order);
    REQUIRE(reverse);
    CHECK(items(*order)
          == QStringList{
              "By time", "File order, late rows at once", "File order, late rows skipped",
              "File order, at the rate"});
    CHECK(d.recipe().order == RowOrder::Sorted);
    CHECK_FALSE(reverse->isEnabled());
    // Newest first: from the earliest time, as long as the span
    {
      const auto s = d.summary();
      REQUIRE(s.first);
      REQUIRE(s.last);
      CHECK(*s.first == 1700000000.);
      CHECK(*s.last == 1700000100.);
      CHECK_FALSE(s.warning);
    }
    order->setCurrentIndex(order->findData(int(RowOrder::SkipLate)));
    CHECK(reverse->isEnabled());
    reverse->setChecked(true);
    CHECK(d.recipe().order == RowOrder::SkipLateReversed);
    dialogShot(d, "import-order-last-row-first");
    if(!qgetenv("DATASET_SCREEN_DIR").isEmpty())
    {
      d.resize(900, 640);
      d.show();
      order->showPopup();
      QCoreApplication::processEvents();
      order->view()->window()->grab().save(
          QString::fromUtf8(qgetenv("DATASET_SCREEN_DIR")) + "/import-order-choices.png");
      order->hidePopup();
      d.hide();
    }
    order->setCurrentIndex(order->findData(int(RowOrder::RowNumber)));
    CHECK(d.recipe().order == RowOrder::RowNumberReversed);
    order->setCurrentIndex(order->findData(int(RowOrder::Sorted)));
    CHECK(d.recipe().order == RowOrder::Sorted);
    CHECK_FALSE(reverse->isChecked());
    CHECK_FALSE(reverse->isEnabled());
  });
}

namespace
{
//! A file of times larger than any memory budget, of a format that streams
//! or not.
struct LargeReader final : Reader
{
  SCORE_CONCRETE("5e2c9a17-6d3b-4f81-b0e4-8a1f7c2d9b63")
public:
  bool streams{true};
  int64_t estimate{int64_t(1) << 40};

  QString format() const noexcept override { return QStringLiteral("large"); }
  QSet<QString> extensions() const noexcept override { return {QStringLiteral("large")}; }
  std::optional<Probe> probe(const QString&, QString&) const override { return of(); }
  std::optional<int64_t> timeSpan(const QString&, const Recipe&) const override
  {
    return 2'000'000'000;
  }
  int64_t memoryEstimate(const QString&, const Recipe&) const override { return estimate; }
  bool canStream() const noexcept override { return streams; }
  TablePtr read(const QString&, const Recipe&, Progress&, QString&) const override
  {
    return {};
  }

  static Probe of()
  {
    Probe p;
    p.suggested.format = QStringLiteral("large");
    p.suggested.timeColumn = 0;
    p.suggested.timeUnit = TimeUnit::Seconds;
    p.names = {"t", "x"};
    p.preview = {{"0", "1"}, {"1", "2"}, {"2", "3"}};
    return p;
  }
};
}

// Rows the dialog cannot count, as in a large Parquet file, whose span the
// reader gives: the import lasts that span, as the drop's box, rather than
// the default length
TEST_CASE("Dataset import dialog: rows not counted, the span the reader gives", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // Larger than what the preview holds, of a format that says no row size
    const QString path = canonical(dir.path()) + "/file.large";
    write_file(path, QByteArray(128 * 1024, 'x'));
    LargeReader reader;
    Probe p = LargeReader::of();
    p.preview.clear();
    for(int i = 0; i < 64; i++)
      p.preview.push_back({std::to_string(i) + ".5", "1"});
    ImportDialog d{reader, path, p, false};
    d.show();
    REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
    const auto s = d.summary();
    CHECK(s.rows == -1);
    CHECK(s.importedRows == -1);
    // 2 s from the reader, at 1:1
    REQUIRE(s.spanNs);
    CHECK(*s.spanNs == 2'000'000'000);
    REQUIRE(s.seconds);
    CHECK(std::abs(*s.seconds - 2.) < 1e-9);
    CHECK(s.durationText == "2 s");
    CHECK(d.findChild<QLabel*>("resultDuration")->text() == "2 s");
    CHECK(d.importedSpan() == int64_t(2'000'000'000));
    d.close();
  });
}

// By time sorts the rows; a file over the memory budget is played from disk
// only if they are in time order already, which is not known before it is
// indexed. The dialog says so next to Order, and changes nothing.
TEST_CASE(
    "Dataset import dialog: By time on a file over the memory budget says what it means",
    "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    LargeReader reader;
    const QString path = QStringLiteral("/nowhere/file.large");
    {
      ImportDialog d{reader, path, LargeReader::of(), false};
      REQUIRE(waitFor([&] { return !d.busy(); }));
      auto* note = d.findChild<QLabel*>("orderNote");
      auto* order = d.findChild<QComboBox*>("order");
      REQUIRE(note);
      REQUIRE(order);
      CHECK(order->currentData().toInt() == int(RowOrder::Sorted));
      CHECK(note->isVisibleTo(&d));
      CHECK(note->text().contains("played from disk if already in time order"));
      CHECK(note->toolTip().contains("File order always plays from disk"));
      // Nothing is loaded whole unasked: refused, File order or the editor
      CHECK(note->toolTip().contains("By time refuses a file whose rows are not in time order"));
      CHECK(!note->toolTip().contains("load the whole file. "));
      // A fact, in the text's colour: not a warning
      CHECK(note->palette().color(QPalette::WindowText)
            != score::Skin::instance().Warn1.color());
      dialogShot(d, "import-order-over-budget");
      // Said, not done: By time is still what is imported
      CHECK(d.recipe().order == RowOrder::Sorted);

      // File order: nothing to say; back to By time, said again
      order->setCurrentIndex(order->findData(int(RowOrder::AsStored)));
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK(!note->isVisibleTo(&d));
      CHECK(d.recipe().order == RowOrder::AsStored);
      order->setCurrentIndex(order->findData(int(RowOrder::Sorted)));
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK(note->isVisibleTo(&d));
    }

    // Within the budget, or a format that is never played from disk: no note
    for(const auto& [streams, estimate] :
        {std::pair{true, int64_t(1024)}, std::pair{false, int64_t(1) << 40}})
    {
      INFO("streams " << streams << ", " << estimate << " bytes");
      reader.streams = streams;
      reader.estimate = estimate;
      ImportDialog d{reader, path, LargeReader::of(), false};
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK(!d.findChild<QLabel*>("orderNote")->isVisibleTo(&d));
    }
  });
}

// The import dialog of monthly rows: "1 month of data in 1 second" on the
// calendar is 12 s for the 12 months of 2024, from the first date the
// preview shows; on the average months, a little more.
TEST_CASE("Dataset import dialog: months on the calendar", "[dataset][drop][scale]")
{
  run_in_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("monthly.csv");
    {
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("time,x\n");
      for(int k = 0; k < 13; k++)
        f.write(QStringLiteral("%1-%2-01,%3\n")
                    .arg(2024 + k / 12)
                    .arg(k % 12 + 1, 2, 10, QChar('0'))
                    .arg(k)
                    .toUtf8());
    }
    CSVReader reader;
    QString error;
    auto probe = reader.probe(path, error);
    REQUIRE(probe);
    ImportDialog d{reader, path, *probe, false};
    REQUIRE(waitFor([&] { return !d.busy(); }));
    auto* calendar = d.findChild<QCheckBox*>("scaleCalendar");
    auto* dataUnit = d.findChild<QComboBox*>("scaleDataUnit");
    auto* scoreUnit = d.findChild<QComboBox*>("scaleScoreUnit");
    auto* result = d.findChild<QLabel*>("scaleResult");
    REQUIRE(calendar);
    REQUIRE(dataUnit);
    REQUIRE(scoreUnit);
    REQUIRE(result);
    dataUnit->setCurrentIndex(dataUnit->findData(int(ScaleUnit::Month)));
    scoreUnit->setCurrentIndex(scoreUnit->findData(int(ScaleUnit::Second)));
    REQUIRE(waitFor([&] { return !d.busy(); }));
    CHECK(!calendar->isHidden());
    CHECK(calendar->isEnabled());
    CHECK(result->text() == "12.02 s");
    calendar->click();
    CHECK(d.timeScale().calendar);
    CHECK(result->text() == "12 s");
    using namespace Dataset::calendar;
    CHECK(d.firstTime() == daysFromCivil(2024, 1, 1) * 86'400 * int64_t(1'000'000'000));
    // The box the drop makes: the same
    const int64_t last = std::llround(*d.summary().last * 1e9);
    CHECK(scoreDuration(*d.firstTime(), last - *d.firstTime(),
                        Calendar::Months, d.timeScale())
          == TimeVal{ossia::time_value{12 * int64_t(705'600'000)}});
    dialogShot(d, "import-scale-calendar");
  });
}

// Rows from a row to a row, chosen in the dialog: the process plays those
// (its range), the box lasts what they last; one undo step with the drop.
TEST_CASE("Dataset drop: some rows only, in the process and the box, one step", "[dataset][drop][range]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, true, false);
    QByteArray csv = "time,x\n";
    for(int i = 0; i <= 100; i++)
      csv += QByteArray::number(i) + "," + QByteArray::number(i * 2) + "\n";
    const QString file = canonical(dir.path()) + "/timed.csv";
    write_file(file, csv);

    DialogAnswer answer{[&](QWidget& w) {
      auto* d = expectDialog<ImportDialog>(w);
      if(!d)
        return;
      auto* from = d->findChild<QSpinBox*>("rowFrom");
      auto* to = d->findChild<QSpinBox*>("rowTo");
      if(!from || !to)
      {
        d->reject();
        return;
      }
      to->setValue(51);
      from->setValue(11);
      d->accept();
    }};
    auto& stack = doc->commandStack();
    const int before = stack.currentIndex();
    const auto boxes = mainScenario(*doc)->intervals.size();
    const auto res = drop(*doc, file);
    CHECK(answer.asked);
    REQUIRE(res.datasets == 1);
    auto& proc = *res.dataset;
    CHECK(proc.range() == RowRange{10, 50});
    REQUIRE(res.duration);
    CHECK(*res.duration == TimeVal::fromMsecs(40000.));
    REQUIRE(waitFor([&] { return ready(proc); }));
    // The rows play from row 11 to row 51: as long as the box
    CHECK(proc.scaledDuration() == TimeVal::fromMsecs(40000.));

    CHECK(stack.currentIndex() == before + 1);
    stack.undo();
    CHECK(mainScenario(*doc)->intervals.size() == boxes);
    stack.redo();
    REQUIRE(mainScenario(*doc)->intervals.size() == boxes + 1);
    bool found = false;
    for(auto& itv : mainScenario(*doc)->intervals)
      for(auto& p : itv.processes)
        if(auto* d = qobject_cast<ProcessModel*>(&p))
        {
          found = true;
          CHECK(d->range() == RowRange{10, 50});
        }
    CHECK(found);
  });
}

// The drop, not only the dialog: the process counts months or years on the
// calendar, and the box ends with its last date.
TEST_CASE("Dataset drop: months and years on the calendar, in the process and the box", "[dataset][drop][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, true, false);
    // From March: neither the months nor the years, one of them of 366
    // days, are of the average length
    for(auto unit : {ScaleUnit::Month, ScaleUnit::Year})
    {
      const bool months = unit == ScaleUnit::Month;
      INFO((months ? "months" : "years"));
      QByteArray csv = "time,x\n";
      for(int k = 0; k <= 3; k++)
        csv += (months ? QStringLiteral("2023-%1-01,%2\n").arg(k + 3, 2, 10, QChar('0')).arg(k)
                       : QStringLiteral("%1-01-01,%2\n").arg(2023 + k).arg(k))
                   .toUtf8();
      const QString file = canonical(dir.path()) + (months ? "/monthly.csv" : "/yearly.csv");
      write_file(file, csv);
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = expectDialog<ImportDialog>(w);
        if(!d)
          return;
        auto* calendar = d->findChild<QCheckBox*>("scaleCalendar");
        auto* dataUnit = d->findChild<QComboBox*>("scaleDataUnit");
        auto* scoreUnit = d->findChild<QComboBox*>("scaleScoreUnit");
        if(!calendar || !dataUnit || !scoreUnit)
        {
          d->reject();
          return;
        }
        dataUnit->setCurrentIndex(dataUnit->findData(int(unit)));
        scoreUnit->setCurrentIndex(scoreUnit->findData(int(ScaleUnit::Second)));
        calendar->setChecked(true);
        d->accept();
      }};
      const auto res = drop(*doc, file);
      CHECK(answer.asked);
      REQUIRE(res.datasets == 1);
      CHECK(res.dataset->timeScale().calendar);
      REQUIRE(res.duration);
      CHECK(*res.duration == TimeVal::fromMsecs(3000.));
      REQUIRE(waitFor([&] { return ready(*res.dataset); }));
      CHECK(res.dataset->scaledDuration() == TimeVal::fromMsecs(3000.));
    }
  });
}

// What is chosen against what the dialog suggested is what the process reads.
TEST_CASE("Dataset drop: another delimiter and late rows skipped, in the table", "[dataset][drop][order]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    setDropSettings(ctx, true, false);
    const QString file = canonical(dir.path()) + "/both.csv";
    write_file(file, "time,a;b\n0,2;3\n2,5;6\n1,8;9\n3,1;1\n");
    int suggested = 0;
    DialogAnswer answer{[&](QWidget& w) {
      auto* d = expectDialog<ImportDialog>(w);
      if(!d)
        return;
      auto* delimiter = d->findChild<QComboBox*>("delimiter");
      auto* time = d->findChild<QComboBox*>("timeColumn");
      auto* order = d->findChild<QComboBox*>("order");
      if(!delimiter || !time || !order)
      {
        d->reject();
        return;
      }
      suggested = delimiter->currentData().toInt();
      delimiter->setCurrentIndex(delimiter->findData(int(',')));
      if(!waitFor([&] { return !d->busy() && time->findText("time") >= 0; }))
      {
        d->reject();
        return;
      }
      time->setCurrentIndex(time->findText("time"));
      order->setCurrentIndex(order->findData(int(RowOrder::SkipLate)));
      waitFor([&] { return !d->busy(); });
      d->accept();
    }};
    const auto res = drop(*doc, file);
    CHECK(answer.asked);
    CHECK(suggested == ';');
    REQUIRE(res.datasets == 1);
    REQUIRE(waitFor([&] { return ready(*res.dataset); }));
    const auto& t = *res.dataset->table();
    CHECK(res.dataset->recipe().delimiter == ',');
    CHECK(res.dataset->recipe().order == RowOrder::SkipLate);
    REQUIRE(t.columns.size() == 1);
    CHECK(t.columns[0].name == "a;b");
    CHECK(t.time == std::vector<int64_t>{0, 2'000'000'000, 3'000'000'000});
    CHECK(t.value(0, 1) == ossia::value{std::string("5;6")});
    CHECK(t.lateRows == 1);
    REQUIRE(res.duration);
    CHECK(*res.duration == TimeVal::fromMsecs(3000.));
  });
}

namespace
{
//! A reader whose time span or read throws, as an allocation that fails would
struct ThrowingReader final : Reader
{
  SCORE_CONCRETE("4d7c2a91-6e3b-4f85-b0d2-8a1f5c3e7b64")
public:
  static inline std::atomic_bool throwSpan{};

  QString format() const noexcept override { return QStringLiteral("throwing"); }
  QSet<QString> extensions() const noexcept override
  {
    return {QStringLiteral("throwing")};
  }
  std::optional<Probe> probe(const QString&, QString&) const override
  {
    Probe p;
    p.names = {"time", "x"};
    p.preview = {{"0", "1"}};
    p.suggested.format = format();
    p.suggested.timeColumn = 0;
    return p;
  }
  std::optional<int64_t> timeSpan(const QString&, const Recipe&) const override
  {
    if(throwSpan)
      throw std::runtime_error("the span broke");
    return int64_t(1'000'000'000);
  }
  int64_t memoryEstimate(const QString&, const Recipe&) const override { return 16; }
  //! The rows the drop reads for the outlets; the whole file, never
  TablePtr read(const QString&, const Recipe& r, Progress&, QString&) const override
  {
    if(r.maxRows < 0)
      throw std::bad_alloc{};
    TableBuilder b{1};
    b.setName(0, "x");
    b.time(0);
    b.number(0, 1., false);
    b.endRow();
    return b.finalize();
  }
};
}

TEST_CASE("Dataset drop: a read that throws ends with an error and not a wait", "[dataset][drop]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& readers = const_cast<ReaderList&>(ctx.interfaces<ReaderList>());
    if(!readers.forFormat(QStringLiteral("throwing")))
      readers.insert(std::make_unique<ThrowingReader>());
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    const QString file = canonical(dir.path()) + "/broken.throwing";
    write_file(file, "x");
    setDropSettings(ctx, false, false);

    SECTION("measured on a worker for the drop: no drop, and why")
    {
      ThrowingReader::throwSpan = true;
      QString shown;
      DialogAnswer close{[&](QWidget& w) {
        if(auto* box = qobject_cast<QMessageBox*>(&w))
          shown = box->text();
        w.close();
      }};
      Dropped res;
      QStringList warned;
      {
        Warnings w;
        res = drop(*doc, file);
        warned = w.list;
      }
      ThrowingReader::throwSpan = false;
      INFO(warned.join(QStringLiteral("\n")).toStdString());
      CHECK(res.datasets == 0);
      // Once, about the file; the platform may warn about the message box too
      const auto about = warned.filter(QStringLiteral("broken.throwing"));
      REQUIRE(about.size() == 1);
      CHECK(about[0].contains("the span broke"));
      CHECK(shown.contains("broken.throwing"));
      CHECK(shown.contains("the span broke"));
    }

    SECTION("read by the process: an error, and saving does not wait for it")
    {
      const auto res = drop(*doc, file);
      REQUIRE(res.datasets == 1);
      auto& proc = *res.dataset;
      REQUIRE(waitFor([&] { return proc.status() != ProcessModel::Status::Loading; }));
      CHECK(proc.status() == ProcessModel::Status::Error);
      CHECK(proc.loadError().contains("broken.throwing"));
      CHECK(proc.loadError().contains("Not enough memory"));
      CHECK(ctx.docManager.saveDocumentAs(*doc, dir.path() + "/saved.score"));
    }
  });
}
