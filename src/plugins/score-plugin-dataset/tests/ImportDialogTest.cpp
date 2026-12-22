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
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScreen>
#include <QSpinBox>
#include <QThread>

#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <functional>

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
    ImportDialog::Summary s;
    QObject::connect(&timer, &QTimer::timeout, [&] {
      auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
      if(!d || !d->ready() || d->busy())
        return;
      timer.stop();
      d->findChild<QDoubleSpinBox*>("rate")->setValue(1000.);
      s = d->summary();
      d->accept();
    });
    timer.start();
    const auto drops = datasetDrops(dropsOf(doc->context(), f));
    settings.setMemoryBudget(budget);
    CHECK(s.rows == rows);
    CHECK_FALSE(s.estimated);
    CHECK(s.durationText.startsWith("6 min"));
    REQUIRE(drops.size() == 1);
    REQUIRE(drops[0].duration);
    CHECK(*drops[0].duration == TimeVal::fromMsecs(400'000.));
  });
}
