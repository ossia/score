// The import dialog of a data file, shown on screen as a drop shows it.

#include <Process/Drop/ProcessDropHandler.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QApplication>
#include <QLabel>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScreen>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QThread>

#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/RowRangeEdit.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <new>

using namespace Dataset;

namespace
{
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

//! Calls `answer` with the import dialog of the next drop once it shows
//! the file, from inside its event loop
struct DialogAnswer
{
  QTimer timer;
  bool asked = false;

  explicit DialogAnswer(std::function<void(ImportDialog&)> answer)
  {
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this, answer = std::move(answer)] {
      auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
      if(!d || !d->ready() || d->busy())
        return;
      timer.stop();
      asked = true;
      answer(*d);
    });
    timer.start();
  }
};

//! The drops `file` makes, the import dialog shown
std::vector<Process::ProcessDropHandler::ProcessDrop>
dropsOf(const score::DocumentContext& ctx, const QString& file)
{
  ctx.app.settings<Settings::Model>().setShowImportDialog(true);
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(file)});
  return ctx.app.interfaces<Process::ProcessDropHandlerList>().getDrop(mime, ctx);
}

//! Those of a Dataset: other handlers may take a CSV too
std::vector<Process::ProcessDropHandler::ProcessDrop>
datasetDrops(std::vector<Process::ProcessDropHandler::ProcessDrop> drops)
{
  std::erase_if(drops, [](const auto& d) {
    return d.creation.key != Metadata<ConcreteKey_k, ProcessModel>::get();
  });
  return drops;
}

//! A CSV of `rows` rows of x and y, without a time column
QString untimed(const QTemporaryDir& dir, int rows)
{
  QByteArray csv = "x,y\n";
  for(int i = 0; i < rows; i++)
    csv += QByteArray::number(i) + "," + QByteArray::number(i % 5) + "\n";
  const QString file = dir.path() + "/untimed.csv";
  score::test::write_file(file, csv);
  return file;
}
}

// Rows without times last what their rate says: the rate is the one control
// for it, with the duration written next to it and in the result, and the
// box of the drop is as long.
TEST_CASE("Dataset import dialog: the rate says how long rows without times last", "[dataset][import]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = untimed(dir, 101);
    CSVReader reader;
    ImportDialog d{reader, file, false};
    d.show();
    REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
    auto* rate = d.findChild<QDoubleSpinBox*>("rate");
    auto* rateResult = d.findChild<QLabel*>("rateResult");
    auto* duration = d.findChild<QLabel*>("resultDuration");
    auto* rows = d.findChild<QLabel*>("resultRows");
    auto* columns = d.findChild<QLabel*>("resultColumns");
    auto* scale = d.findChild<QWidget*>("scale");
    REQUIRE(rate);
    REQUIRE(rateResult);
    REQUIRE(duration);
    REQUIRE(rows);
    REQUIRE(columns);
    REQUIRE(scale);
    // One control: the rate, its result right of it
    CHECK(rate->isVisible());
    CHECK(rateResult->isVisible());
    CHECK_FALSE(scale->isVisible());
    CHECK(rateResult->mapTo(&d, QPoint{}).x() > rate->mapTo(&d, QPoint{}).x() + rate->width() - 1);
    CHECK(rows->text() == "101");
    CHECK(columns->text() == "2");

    // 100 rows a second: the 101 rows last a second
    rate->setValue(100.);
    CHECK(rateResult->text() == "1 s");
    CHECK(duration->text() == "1 s");
    // 10 a second: ten
    rate->setValue(10.);
    CHECK(rateResult->text() == "10 s");
    CHECK(duration->text() == "10 s");
    CHECK(d.timeScale() == TimeScale{});
    d.close();

    // The drop: a box of those 10 s
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    DialogAnswer answer{[](ImportDialog& d) {
      d.findChild<QDoubleSpinBox*>("rate")->setValue(10.);
      d.accept();
    }};
    const auto drops = datasetDrops(dropsOf(doc->context(), file));
    CHECK(answer.asked);
    REQUIRE(drops.size() == 1);
    REQUIRE(drops[0].duration);
    CHECK(*drops[0].duration == TimeVal::fromMsecs(10000.));
  });
}

// From a row to a row: the rows imported and what they last follow, in the
// result and next to the scale or the rate; the drop's box is as long.
TEST_CASE("Dataset import dialog: up to a row, the rows and the duration follow", "[dataset][import][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // 101 rows a second apart
    QByteArray csv = "time,x\n";
    for(int i = 0; i <= 100; i++)
      csv += QByteArray::number(i) + "," + QByteArray::number(i * 2) + "\n";
    const QString file = dir.path() + "/timed.csv";
    score::test::write_file(file, csv);
    CSVReader reader;
    {
      ImportDialog d{reader, file, false};
      d.show();
      REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
      auto* from = d.findChild<QSpinBox*>("rowFrom");
      auto* to = d.findChild<QSpinBox*>("rowTo");
      auto* rows = d.findChild<QLabel*>("resultRows");
      auto* result = d.findChild<QLabel*>("scaleResult");
      auto* duration = d.findChild<QLabel*>("resultDuration");
      REQUIRE(from);
      REQUIRE(to);
      REQUIRE(rows);
      REQUIRE(result);
      REQUIRE(duration);
      // All of them to start with
      CHECK(from->value() == 1);
      CHECK(to->value() == 101);
      CHECK(rows->text() == "101");
      CHECK(result->text() == "100 s");
      CHECK(d.rowRange() == RowRange{});
      // Up to row 51: 51 rows, 50 s
      to->setValue(51);
      CHECK(rows->text() == "51");
      CHECK(result->text() == "50 s");
      CHECK(duration->text() == "50 s");
      // From row 11: 41 rows, 40 s, from 10 s
      from->setValue(11);
      CHECK(rows->text() == "41");
      CHECK(result->text() == "40 s");
      CHECK(d.rowRange() == RowRange{10, 50});
      CHECK(d.importedSpan() == 40'000'000'000);
      CHECK(d.firstTime() == 10'000'000'000);
      // Each bounds the other
      CHECK(from->maximum() == 51);
      CHECK(to->minimum() == 11);
      // Up to the last row again: to the end
      to->setValue(101);
      CHECK(d.rowRange() == RowRange{10, -1});
      CHECK(rows->text() == "91");
      d.close();
    }
    {
      // At a rate: 10 rows a second, up to row 51 of 101: 5 s
      const QString untimedFile = untimed(dir, 101);
      ImportDialog d{reader, untimedFile, false};
      d.show();
      REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
      d.findChild<QDoubleSpinBox*>("rate")->setValue(10.);
      d.findChild<QSpinBox*>("rowTo")->setValue(51);
      CHECK(d.findChild<QLabel*>("rateResult")->text() == "5 s");
      CHECK(d.findChild<QLabel*>("resultRows")->text() == "51");
      d.close();
    }

    // The drop: a box of the 40 s of rows 11 to 51
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    DialogAnswer answer{[](ImportDialog& d) {
      d.findChild<QSpinBox*>("rowTo")->setValue(51);
      d.findChild<QSpinBox*>("rowFrom")->setValue(11);
      d.accept();
    }};
    const auto drops = datasetDrops(dropsOf(doc->context(), file));
    CHECK(answer.asked);
    REQUIRE(drops.size() == 1);
    REQUIRE(drops[0].duration);
    CHECK(*drops[0].duration == TimeVal::fromMsecs(40000.));
  });
}

// Import as a Dataset or as automations: the storage is a Dataset's only;
// a file for a Dataset that is there is its source, never automations.
TEST_CASE("Dataset import dialog: import as automations", "[dataset][import][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = untimed(dir, 10);
    CSVReader reader;
    ImportDialog d{reader, file, false};
    d.show();
    REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
    auto* as = d.findChild<Segmented*>("importAs");
    auto* storage = d.findChild<QWidget*>("storage");
    REQUIRE(as);
    REQUIRE(storage);
    CHECK(as->isVisible());
    CHECK(as->currentIndex() == 0);
    CHECK_FALSE(d.importAsAutomations());
    CHECK(storage->isVisible());
    as->button(1)->click();
    CHECK(d.importAsAutomations());
    CHECK_FALSE(storage->isVisible());
    as->button(0)->click();
    CHECK_FALSE(d.importAsAutomations());
    CHECK(storage->isVisible());

    // Where the automations go: shown for automations only, a slot each to
    // start with
    auto* slots = d.findChild<Segmented*>("automationSlots");
    REQUIRE(slots);
    CHECK_FALSE(slots->isVisible());
    as->button(1)->click();
    CHECK(slots->isVisible());
    CHECK(slots->currentIndex() == 0);
    CHECK(d.automationSlots() == AutomationSlots::Each);
    slots->button(1)->click();
    CHECK(d.automationSlots() == AutomationSlots::One);
    slots->button(0)->click();
    CHECK(d.automationSlots() == AutomationSlots::Each);
    as->button(0)->click();
    CHECK_FALSE(slots->isVisible());

    // Automations have no cubic segment: Cubic is not offered for them
    auto* interpolation = d.findChild<QComboBox*>("interpolation");
    REQUIRE(interpolation);
    const int cubic = interpolation->findData(int(Interpolation::Cubic));
    const auto* items = qobject_cast<QStandardItemModel*>(interpolation->model());
    REQUIRE(items);
    interpolation->setCurrentIndex(cubic);
    CHECK(d.interpolation() == Interpolation::Cubic);
    as->button(1)->click();
    CHECK(d.interpolation() == Interpolation::Linear);
    CHECK_FALSE(items->item(cubic)->isEnabled());
    as->button(0)->click();
    CHECK(items->item(cubic)->isEnabled());
    interpolation->setCurrentIndex(cubic);
    CHECK(d.interpolation() == Interpolation::Cubic);

    as->button(1)->click();
    d.hideImportAs();
    CHECK_FALSE(as->isVisible());
    CHECK_FALSE(slots->isVisible());
    CHECK_FALSE(d.importAsAutomations());
    d.close();
  });
}

// Long column names, sheet names and many suggested groups: every widget
// stays as wide as the dialog lets it, which stays narrower than the screen.
TEST_CASE("Dataset import dialog: as wide as the screen at most, whatever the names", "[dataset][import]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // 30 groups of x y z of long names
    QByteArray header = "time";
    QByteArray row = "0";
    for(int g = 0; g < 30; g++)
      for(const char* c : {"x", "y", "z"})
      {
        header += ",a very long name of a sensor that says much about itself number "
                  + QByteArray::number(g) + "_" + c;
        row += ",1";
      }
    const QString file = dir.path() + "/long-names.csv";
    score::test::write_file(file, header + "\n" + row + "\n" + row.replace("0,", "1,") + "\n");
    const int screen = QApplication::primaryScreen()->availableGeometry().width();
    const auto check = [&](const Reader& reader, const QString& path) {
      INFO(path.toStdString());
      ImportDialog d{reader, path, false};
      d.show();
      REQUIRE(waitFor([&] { return (d.ready() && !d.busy()) || !d.readError().isEmpty(); }));
      QCoreApplication::processEvents();
      CHECK(d.minimumSizeHint().width() < 1000);
      CHECK(d.width() < screen);
      CHECK(d.frameGeometry().width() < screen);
      d.close();
    };
    CSVReader csv;
    check(csv, file);
    {
      // The scale's units: "milliseconds" whole, the count past 1
      QByteArray timed = "time,x\n0,1\n0.002,2\n";
      const QString ms = dir.path() + "/ms.csv";
      score::test::write_file(ms, timed);
      ImportDialog d{csv, ms, false};
      d.show();
      REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
      auto* count = d.findChild<QSpinBox*>("scaleScore");
      auto* unit = d.findChild<QComboBox*>("scaleScoreUnit");
      REQUIRE(count);
      REQUIRE(unit);
      count->setValue(2);
      unit->setCurrentIndex(unit->findData(int(ScaleUnit::Millisecond)));
      QCoreApplication::processEvents();
      CHECK(unit->currentText() == "milliseconds");
      CHECK(unit->width() > unit->fontMetrics().horizontalAdvance("milliseconds") + 16);
      d.close();
    }
    // The file that made the dialog wider than the screen
    const QString samples = qEnvironmentVariable("SCORE_DATASET_SAMPLES");
    const QString steo = samples + "/xlsx/eia_steo_short_term_energy_outlook_monthly.xlsx";
    if(!samples.isEmpty() && QFileInfo::exists(steo))
      if(auto* xlsx = ctx.interfaces<ReaderList>().forPath(steo))
        check(*xlsx, steo);
  });
}

// With SCORE_DATASET_SAMPLES and DATASET_SCREEN_DIR set: the dialog of
// sample files of every format, shown and saved there as it opens, with its
// width in widths.txt.
TEST_CASE("Dataset import dialog: sample files, as screenshots", "[dataset][import][screens]")
{
  const QString samples = qEnvironmentVariable("SCORE_DATASET_SAMPLES");
  const QString out = qEnvironmentVariable("DATASET_SCREEN_DIR");
  if(samples.isEmpty() || out.isEmpty())
    return;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    QDir{}.mkpath(out);
    QFile widths{out + "/widths.txt"};
    REQUIRE(widths.open(QIODevice::WriteOnly | QIODevice::Text));
    struct Shot
    {
      QString file;
      //! Ends with "-at-100": rows at 100 per second, in file order when
      //! there is a time column
      QString name;
    };
    const Shot shots[]{
        {"xlsx/eia_steo_short_term_energy_outlook_monthly.xlsx", "eia-steo"},
        {"xlsx/eia_mer_t07_02b_electricity_net_generation.xlsx", "eia-mer"},
        {"csv/eccc_montreal_yul_hourly_2024-01.csv", "eccc-hourly"},
        {"csv/noaa_tides_sanfrancisco_hourly_2024.csv", "noaa-tides"},
        {"csv/co2_mauna_loa_monthly.csv", "co2-monthly"},
        {"csv/physionet_exam_stress_S1_midterm1_ACC.csv", "stress-acc-at-100"},
        {"npy/physionet_exam_stress_S1_midterm1_ACC_int8.npy", "npy-at-100"},
        {"csv/owid_energy_data.csv", "owid-energy"},
        {"parquet/noaa_ghcnd_central_park_USW00094728_TMAX_snappy.parquet", "ghcnd-parquet"},
        {"hdf5/gwosc_GW150914_H-H1_GWOSC_4KHZ_R1-1126259447-32.hdf5", "gwosc-hdf5"},
        {"netcdf/noaa_gml_co2_spo_surface-insitu_1_ccgg_MonthlyData.nc", "co2-netcdf"},
        {"json/noaa_swpc_goes_xrays_7day.json", "goes-json"},
        {"arrow/usgs_earthquakes_all_month_uncompressed.feather", "quakes-feather"},
        {"csv/rte_eco2mix_france_realtime.csv", "rte-eco2mix"},
        {"csv/nasa_exoplanets_pscomppars.tsv", "exoplanets"},
        {"npy/physionet_gaitpdb_GaPt03_01_float64.npy", "gait-npy"},
    };
    const int screen = QApplication::primaryScreen()->availableGeometry().width();
    for(const auto& s : shots)
    {
      const QString path = samples + "/" + s.file;
      if(!QFileInfo::exists(path))
        continue;
      const Reader* reader = ctx.interfaces<ReaderList>().forPath(path);
      if(!reader)
        continue;
      ImportDialog d{*reader, path, false};
      d.show();
      REQUIRE(waitFor([&] { return (d.ready() && !d.busy()) || !d.readError().isEmpty(); }));
      if(s.name.endsWith("-at-100"))
      {
        if(auto* order = d.findChild<QComboBox*>("order"); order && order->isVisible())
          order->setCurrentIndex(order->findData(int(RowOrder::RowNumber)));
        if(auto* rate = d.findChild<QDoubleSpinBox*>("rate"))
          rate->setValue(100.);
      }
      waitFor([&] { return !d.busy(); });
      QCoreApplication::processEvents();
      d.grab().save(out + "/" + s.name + ".png");
      widths.write(QStringLiteral("%1 width %2 minimum %3 screen %4\n")
                       .arg(s.name)
                       .arg(d.width())
                       .arg(d.minimumSizeHint().width())
                       .arg(screen)
                       .toUtf8());
      d.close();
    }
  });
}

// Rows of a file too large to read in the dialog, at a rate: their count is
// in the file, so the box lasts as long as they do. It used to get the
// default length, all the rows played over it.
TEST_CASE("Dataset drop: a file over the memory budget, at a rate, lasts its rows", "[dataset][import][rows]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rows = 400'001;
    QByteArray npy{"\x93NUMPY\x01\x00", 8};
    QByteArray header
        = "{'descr': '|i1', 'fortran_order': False, 'shape': (" + QByteArray::number(rows)
          + ",), }";
    while((10 + header.size() + 1) % 64 != 0)
      header += ' ';
    header += '\n';
    npy += char(header.size() & 0xff);
    npy += char(header.size() >> 8);
    npy += header;
    npy += QByteArray(rows, '\x05');
    const QString f = dir.path() + "/large.npy";
    score::test::write_file(f, npy);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);

    QTimer timer;
    timer.setInterval(5);
    ImportDialog::Summary s, ranged;
    QObject::connect(&timer, &QTimer::timeout, [&] {
      auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
      if(!d || !d->ready() || d->busy())
        return;
      timer.stop();
      d->findChild<QDoubleSpinBox*>("rate")->setValue(1000.);
      s = d->summary();
      // Some of its rows, 2 001 of them: 2 000 steps
      auto* from = d->findChild<QSpinBox*>("rowFrom");
      auto* to = d->findChild<QSpinBox*>("rowTo");
      const int last = to->value();
      from->setValue(1001);
      to->setValue(3001);
      ranged = d->summary();
      from->setValue(1);
      to->setValue(last);
      d->accept();
    });
    timer.start();
    const auto drops = datasetDrops(dropsOf(doc->context(), f));
    settings.setMemoryBudget(budget);
    CHECK(ranged.importedRows == 2001);
    REQUIRE(ranged.seconds);
    CHECK(*ranged.seconds == 2.);
    CHECK(s.rows == rows);
    CHECK_FALSE(s.estimated);
    CHECK(s.durationText.startsWith("6 min"));
    // 400 000 steps between 400 001 rows
    REQUIRE(s.seconds);
    CHECK(*s.seconds == 400.);
    REQUIRE(s.spanNs);
    CHECK(*s.spanNs == 400'000'000'000);
    REQUIRE(drops.size() == 1);
    REQUIRE(drops[0].duration);
    CHECK(*drops[0].duration == TimeVal::fromMsecs(400'000.));
  });
}

// The rows chosen are those imported, whatever the dialog reads again
// meanwhile, and up to the end can be asked again.
TEST_CASE("Dataset import dialog: the rows chosen stay chosen", "[dataset][import][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // The first rows long, the others short: estimated from its first ones,
    // the file has far fewer rows
    QByteArray csv = "time,x\n";
    for(int i = 0; i < 64; i++)
      csv += QByteArray::number(i) + "," + QByteArray(600, '1').prepend("0.") + "\n";
    for(int i = 64; i < 20000; i++)
      csv += QByteArray::number(i) + ",1\n";
    const QString file = dir.path() + "/uneven.csv";
    score::test::write_file(file, csv);
    CSVReader reader;
    ImportDialog d{reader, file, false};
    d.show();
    REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
    auto* from = d.findChild<QSpinBox*>("rowFrom");
    auto* to = d.findChild<QSpinBox*>("rowTo");
    auto* unit = d.findChild<QComboBox*>("timeUnit");
    REQUIRE(from);
    REQUIRE(to);
    REQUIRE(unit);
    REQUIRE(to->value() == 20000);
    to->setValue(12000);
    from->setValue(11000);
    REQUIRE(d.rowRange() == RowRange{10999, 11999});
    unit->setCurrentIndex(unit->findData(int(TimeUnit::Milliseconds)));
    REQUIRE(d.busy());
    CHECK(d.rowRange() == RowRange{10999, 11999});
    REQUIRE(waitFor([&] { return !d.busy(); }));
    CHECK(d.rowRange() == RowRange{10999, 11999});
    CHECK(from->value() == 11000);
    CHECK(to->value() == 12000);
    d.close();
  });
}

TEST_CASE("Dataset row range: the end of an estimated count", "[dataset][import][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    RowRangeEdit e;
    auto* from = e.findChild<QSpinBox*>("rowFrom");
    auto* to = e.findChild<QSpinBox*>("rowTo");
    REQUIRE(from);
    REQUIRE(to);
    e.setRows(1000, true);
    CHECK(to->value() == 1000);
    CHECK(e.value() == RowRange{});
    to->setValue(10);
    CHECK(e.value() == RowRange{0, 9});
    // The count shown is the end, though it is an estimate
    to->setValue(1000);
    CHECK(e.value() == RowRange{});
    // There may be more rows than estimated
    to->setValue(1200);
    CHECK(e.value() == RowRange{0, 1199});
    // Counted: fewer, all of them
    e.setRows(1100, false);
    CHECK(to->value() == 1100);
    CHECK(e.value() == RowRange{});
  });
}

TEST_CASE("Dataset import dialog: settings that make nothing are not accepted", "[dataset][import]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = [&](const char* name, const QByteArray& csv) {
      const QString f = dir.path() + "/" + name;
      score::test::write_file(f, csv);
      return f;
    };
    CSVReader reader;
    {
      // No column holds numbers: no automation
      const auto f = file("text.csv", "time,label\n0,a\n1,b\n");
      ImportDialog d{reader, f, false};
      d.show();
      REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
      auto* as = d.findChild<Segmented*>("importAs");
      auto* ok = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
      REQUIRE(as);
      CHECK(ok->isEnabled());
      as->button(1)->click();
      CHECK_FALSE(ok->isEnabled());
      CHECK(d.whyNotAccepted().contains("number"));
      as->button(0)->click();
      CHECK(ok->isEnabled());
      d.close();
    }
    {
      // A time column of no time: the Dataset could not be read
      const auto f = file("labels.csv", "label,x\na,1\nb,2\n");
      ImportDialog d{reader, f, false};
      d.show();
      REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
      auto* time = d.findChild<QComboBox*>("timeColumn");
      auto* ok = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
      REQUIRE(time);
      CHECK(ok->isEnabled());
      time->setCurrentIndex(time->findData(0));
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK_FALSE(ok->isEnabled());
      CHECK(d.whyNotAccepted().contains("time"));
      time->setCurrentIndex(time->findData(-1));
      REQUIRE(waitFor([&] { return !d.busy(); }));
      CHECK(ok->isEnabled());
      d.close();
    }
  });
}

TEST_CASE("Dataset import dialog: the columns counted are the outlets made", "[dataset][import][order]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString f = dir.path() + "/xy.csv";
    score::test::write_file(f, "time,x,y\n0,1,2\n1,2,3\n2,3,4\n");
    CSVReader reader;
    ImportDialog d{reader, f, false};
    d.show();
    REQUIRE(waitFor([&] { return d.ready() && !d.busy(); }));
    auto* order = d.findChild<QComboBox*>("order");
    auto* columns = d.findChild<QLabel*>("resultColumns");
    REQUIRE(order);
    REQUIRE(columns);
    CHECK(columns->text() == "2");
    order->setCurrentIndex(order->findData(int(RowOrder::RowNumber)));
    REQUIRE(waitFor([&] { return !d.busy(); }));
    Progress p;
    QString e;
    const auto t = reader.read(f, readRecipe(d.recipe()), p, e);
    REQUIRE(t);
    CHECK(columns->text() == QString::number(t->columns.size()));
    d.close();
  });
}

TEST_CASE("Dataset import dialog: one row lasts no time, the box its default", "[dataset][import][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString f = dir.path() + "/xy.csv";
    score::test::write_file(f, "time,x\n0,1\n1,2\n2,3\n");
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QString shown;
    DialogAnswer answer{[&](ImportDialog& d) {
      d.findChild<QSpinBox*>("rowTo")->setValue(2);
      d.findChild<QSpinBox*>("rowFrom")->setValue(2);
      shown = d.findChild<QLabel*>("resultDuration")->text();
      d.accept();
    }};
    const auto drops = datasetDrops(dropsOf(doc->context(), f));
    REQUIRE(drops.size() == 1);
    CHECK(!drops[0].duration);
    CHECK(shown == "Default length");
  });
}

// Rows of a file the dialog has not read: the box is still as long as they
// are, not in proportion to their count.
TEST_CASE("Dataset drop: the box of some rows is as long as they are", "[dataset][import][range]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // A second apart, then one an hour later
    QByteArray csv = "time,x\n";
    for(int i = 0; i <= 50; i++)
      csv += QByteArray::number(i) + "," + QByteArray::number(i) + "\n";
    csv += "3650,1\n";
    const QString f = dir.path() + "/gap.csv";
    score::test::write_file(f, csv);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    // Accepted at once, before the rows are read
    QTimer timer;
    timer.setInterval(0);
    bool early = false;
    QObject::connect(&timer, &QTimer::timeout, [&] {
      auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
      if(!d || !d->ready())
        return;
      timer.stop();
      early = d->busy();
      d->findChild<QSpinBox*>("rowTo")->setValue(51);
      d->accept();
    });
    timer.start();
    const auto drops = datasetDrops(dropsOf(doc->context(), f));
    settings.setMemoryBudget(budget);
    REQUIRE(drops.size() == 1);
    INFO("accepted before the rows were read: " << early);
    REQUIRE(drops[0].duration);
    CHECK(*drops[0].duration == TimeVal::fromMsecs(50000.));
  });
}

namespace
{
//! A CSV reader whose time span takes 300 ms. Its storage outlives it: a call
//! after its destruction is told, not undefined.
struct SlowSpanCsv final : Reader
{
  SCORE_CONCRETE("6b1f0e47-93c2-4a8d-b5e6-2c7d9f14a053")
public:
  static inline std::atomic_int inside{};
  static inline std::atomic_int insideWhenDestroyed{-1};
  static inline std::atomic_bool destroyed{};
  static inline std::atomic_bool usedAfter{};
  alignas(std::max_align_t) static inline std::byte storage[512];

  static void* operator new(std::size_t n)
  {
    if(n > sizeof(storage))
      throw std::bad_alloc{};
    return storage;
  }
  // Destroyed: made again in place, for the calls that would come after
  static void operator delete(void* p) noexcept
  {
    destroyed = true;
    ::new(p) SlowSpanCsv;
  }
  ~SlowSpanCsv() override
  {
    if(!destroyed)
      insideWhenDestroyed = inside.load();
  }

  QString format() const noexcept override { return csv().format(); }
  QSet<QString> extensions() const noexcept override { return csv().extensions(); }
  std::optional<Probe> probe(const QString& p, QString& e) const override
  {
    used();
    return csv().probe(p, e);
  }
  std::optional<int64_t> timeSpan(const QString& p, const Recipe& r) const override
  {
    used();
    inside++;
    // Measures until the readers close: what the test waits for
    for(int i = 0; i < 10'000 && !detail::readersClosing(); i++)
      QThread::msleep(1);
    auto s = csv().timeSpan(p, r);
    inside--;
    return s;
  }
  int64_t memoryEstimate(const QString& p, const Recipe& r) const override
  {
    used();
    return csv().memoryEstimate(p, r);
  }
  TablePtr read(const QString& p, const Recipe& r, Progress& pr, QString& e) const override
  {
    used();
    return csv().read(p, r, pr, e);
  }

private:
  static const CSVReader& csv()
  {
    static const CSVReader r;
    return r;
  }
  static void used() noexcept
  {
    if(destroyed)
      usedAfter = true;
  }
};
}

namespace
{
//! A CSV reader whose probe or time span throws
struct ThrowingCsv final : Reader
{
  SCORE_CONCRETE("0e4b9c71-2d6a-4f38-9b15-7c3e8a2f6d40")
public:
  static inline std::atomic_bool throwProbe{}, throwSpan{};

  QString format() const noexcept override { return csv.format(); }
  QSet<QString> extensions() const noexcept override { return csv.extensions(); }
  std::optional<Probe> probe(const QString& p, QString& e) const override
  {
    if(throwProbe)
      throw std::runtime_error("the probe broke");
    return csv.probe(p, e);
  }
  std::optional<int64_t> timeSpan(const QString& p, const Recipe& r) const override
  {
    if(throwSpan)
      throw std::runtime_error("the span broke");
    return csv.timeSpan(p, r);
  }
  int64_t memoryEstimate(const QString& p, const Recipe& r) const override
  {
    return csv.memoryEstimate(p, r);
  }
  TablePtr read(const QString& p, const Recipe& r, Progress& pr, QString& e) const override
  {
    return csv.read(p, r, pr, e);
  }

private:
  CSVReader csv;
};
}

// What a reader throws in a job of the dialog is a failure it shows: the
// dialog never waits for a reply that does not come.
TEST_CASE("Dataset import dialog: a reader that throws ends the dialog's wait", "[dataset][import]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/timed.csv";
    score::test::write_file(file, "time,x\n0,1\n0.5,2\n1.5,3\n");
    ThrowingCsv reader;

    SECTION("its probe")
    {
      ThrowingCsv::throwProbe = true;
      ImportDialog d{reader, file, false};
      d.show();
      const bool ended = waitFor([&] { return !d.busy(); }, 5000);
      ThrowingCsv::throwProbe = false;
      REQUIRE(ended);
      CHECK_FALSE(d.ready());
      CHECK(d.readError().contains("the probe broke"));
    }
    SECTION("the time span it measures")
    {
      ThrowingCsv::throwSpan = true;
      ImportDialog d{reader, file, false};
      d.show();
      const bool ended = waitFor([&] { return d.ready() && !d.busy(); }, 5000);
      ThrowingCsv::throwSpan = false;
      REQUIRE(ended);
    }
  });
}

// At quit the readers go with the presenter, before the task pool stops: a
// measure of the import dialog still running keeps its reader until it ends.
TEST_CASE("Dataset import dialog: a reader outlives the jobs that use it", "[dataset][import]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = dir.path() + "/timed.csv";
    score::test::write_file(file, "time,x\n0,1\n0.5,2\n1.5,3\n");
    QString error;
    auto probe = CSVReader{}.probe(file, error);
    REQUIRE(probe);
    REQUIRE(probe->suggested.timeColumn == 0);

    auto readers = std::make_unique<ReaderList>();
    readers->insert(std::unique_ptr<Reader>(new SlowSpanCsv));
    const Reader* reader = readers->forFormat(QStringLiteral("csv"));
    REQUIRE(reader);
    {
      ImportDialog d{*reader, file, std::move(*probe), false};
      REQUIRE(waitFor([] { return SlowSpanCsv::inside > 0; }, 5000));
      // Cancelled while it measures
      d.reject();
    }
    // Waits for the job, which ends its measure as the readers close
    readers.reset();
    CHECK(SlowSpanCsv::insideWhenDestroyed == 0);
    // The job has ended: it used the reader before only
    CHECK(SlowSpanCsv::inside == 0);
    CHECK_FALSE(SlowSpanCsv::usedAfter);
  });
}
