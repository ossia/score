// A .txt dropped in the scenario: text exports of measurements are Datasets,
// their delimiter detected (tabs or runs of spaces); a .txt that reads as
// drum patterns is a Pattern or a Dataset, as the user chooses in the menu the
// drop opens; a data file dropped with a time scale makes a box as long as its
// span at that scale. Through the scenario view, with real drop, mouse and key
// events.
//
// DATASET_SCREEN_DIR: where the menu and the import dialog are saved, with
// the main window shown.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessList.hpp>

#include <Automation/AutomationModel.hpp>
#include <Patternist/PatternModel.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QCursor>
#include <QDateTime>
#include <QLabel>
#include <QTimeZone>
#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMainWindow>
#include <QMimeData>
#include <QScreen>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <Dataset/ImportDialog.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>

using namespace score::test;

namespace
{
const QByteArray patterns = "BD x---x---x---x---\nSD ----x-------x---\nCH x-x-x-x-x-x-x-x-\n";

QString write_file(const QString& path, const QByteArray& data)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(data) == data.size());
  return path;
}

score::FilePath file_path(const QString& f)
{
  const QFileInfo i{f};
  return {.absolute = f, .relative = f, .filename = i.fileName(), .basename = i.baseName()};
}

struct Rig
{
  const score::GUIApplicationContext& ctx;
  score::Document* doc{};
  Scenario::ProcessModel* scenario{};
  Scenario::ScenarioPresenter* pres{};
  int intervals{};
  int index{};
  QString screens = qEnvironmentVariable("DATASET_SCREEN_DIR");

  explicit Rig(const score::GUIApplicationContext& ctx)
      : ctx{ctx}
  {
    doc = new_document(ctx);
    REQUIRE(doc);
    auto& root
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    scenario = &static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    if(!screens.isEmpty() && ctx.mainWindow)
    {
      QDir{}.mkpath(screens);
      ctx.mainWindow->resize(1280, 800);
      ctx.mainWindow->move(0, 0);
      ctx.mainWindow->show();
      settle(20);
    }
    QApplication::processEvents();
    static_cast<Scenario::ScenarioDocumentPresenter&>(
        *doc->presenter()->presenterDelegate())
        .focusFrontProcess();
    pres = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
               .focusedPresenter();
    REQUIRE(pres);
    REQUIRE(&pres->model() == scenario);
    intervals = int(scenario->intervals.size());
    index = doc->commandStack().currentIndex();
  }

  //! `files` dropped at `pos` of the scenario view, with the mouse there
  void drop(const QStringList& files, QPointF pos = {300., 60.})
  {
    QMimeData mime;
    QList<QUrl> urls;
    for(const auto& f : files)
      urls.push_back(QUrl::fromLocalFile(f));
    mime.setUrls(urls);

    auto& view = pres->view();
    if(auto* gv = view.scene()->views().value(0))
      QCursor::setPos(gv->viewport()->mapToGlobal(gv->mapFromScene(view.mapToScene(pos))));

    QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
    ev.setPos(pos);
    ev.setScenePos(view.mapToScene(pos));
    ev.setMimeData(&mime);
    ev.setPossibleActions(Qt::CopyAction);
    ev.setProposedAction(Qt::CopyAction);
    view.scene()->sendEvent(&view, &ev);
    settle();
  }

  std::vector<Process::ProcessModel*> made() const
  {
    std::vector<Process::ProcessModel*> res;
    for(auto& itv : scenario->intervals)
      for(auto& p : itv.processes)
        res.push_back(&p);
    return res;
  }

  //! The whole screen, popups included, when screenshots are asked for
  void shoot(const QString& name) const
  {
    if(screens.isEmpty())
      return;
    QCoreApplication::processEvents();
    if(auto* s = QGuiApplication::primaryScreen())
      s->grabWindow(0).save(screens + "/" + name + ".png");
  }
};

//! Answers the next modal dialog once it shows the file. Runs inside the
//! drop, which is noexcept: no REQUIRE.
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
        if(auto* d = qobject_cast<Dataset::ImportDialog*>(w);
           d && ((!d->ready() && d->readError().isEmpty()) || d->busy()))
          return;
        timer.stop();
        asked = true;
        answer(*w);
      }
    });
    timer.start();
  }
};

void setImportDialog(const score::GUIApplicationContext& ctx, bool shown)
{
  auto& s = ctx.settings<Dataset::Settings::Model>();
  s.setShowImportDialog(shown);
  s.setDropStorage(Dataset::Settings::DropStorages{}.reference);
}
}

TEST_CASE(
    "A .txt of patterns is a Pattern or a Dataset, as chosen in the menu of the drop",
    "[dataset][drop][choice][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, false);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString groove = write_file(dir.filePath("groove.txt"), patterns);

    const auto patternKey = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    const auto datasetKey = Metadata<ConcreteKey_k, Dataset::ProcessModel>::get();
    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const QString patternName = factories.get(patternKey)->prettyName();
    const QString datasetName = factories.get(datasetKey)->prettyName();
    REQUIRE(
        ctx.interfaces<Process::ProcessDropHandlerList>().candidates(file_path(groove)).size()
        == 2);

    SECTION("Dataset")
    {
      MenuDriver menus;
      menus.before = [&](QMenu&) { rig.shoot("drop-txt-menu"); };
      menus.answer = [&](QMenu& m) { click(m, datasetName); };
      // Text in every row: whether the first is a header, the import dialog
      // asks
      DialogAnswer dialog{[](QWidget& w) {
        if(auto* d = qobject_cast<QDialog*>(&w))
          d->accept();
        else
          w.close();
      }};
      rig.drop({groove});
      CHECK(dialog.asked);
      CHECK(menus.shown == 1);
      CHECK(menus.title == "Import the .txt file as");
      CHECK(menus.items == QStringList{datasetName, patternName});
      const auto made = rig.made();
      REQUIRE(made.size() == 1);
      CHECK(made.front()->concreteKey() == datasetKey);
      CHECK(rig.doc->commandStack().currentIndex() == rig.index + 1);
    }

    SECTION("Pattern")
    {
      MenuDriver menus;
      menus.answer = [&](QMenu& m) { click(m, patternName); };
      rig.drop({groove});
      CHECK(menus.shown == 1);
      const auto made = rig.made();
      REQUIRE(made.size() == 1);
      REQUIRE(made.front()->concreteKey() == patternKey);
      auto& pat = static_cast<Patternist::ProcessModel&>(*made.front());
      REQUIRE(!pat.patterns().empty());
      CHECK(pat.patterns().front().lanes.size() == 3);
    }

    SECTION("Escape")
    {
      MenuDriver menus;
      menus.answer = [](QMenu& m) { press_escape(m); };
      rig.drop({groove});
      CHECK(menus.shown == 1);
      CHECK(int(rig.scenario->intervals.size()) == rig.intervals);
      CHECK(rig.doc->commandStack().currentIndex() == rig.index);
    }
  });
}

TEST_CASE(
    "A .txt of measurements is a Dataset at once, its delimiter detected",
    "[dataset][drop][choice][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, true);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    struct Case
    {
      QString file;
      QString delimiter;
      //! In the file
      int columns{};
      int64_t rows{};
      QString screen;
      //! The time column the probe suggests, which is not a column of values
      int timeColumn{-1};
    };
    std::vector<Case> cases;

    {
      QByteArray text = "   time    left   right\n";
      for(int i = 0; i < 50; i++)
        text += "  " + QByteArray::number(i * 0.01, 'f', 2) + "   "
                + QByteArray::number(10 + i % 7) + "    " + QByteArray::number(-i) + "\n";
      cases.push_back(
          {write_file(dir.filePath("aligned.txt"), text), "Spaces", 3, 50,
           "drop-txt-spaces-dialog", 0});
    }
    if(const QString samples = qEnvironmentVariable("SCORE_DATASET_SAMPLES");
       !samples.isEmpty())
    {
      // PhysioNet gaitpdb GaPt03_01: 19 columns of numbers, tabs, no header
      const QString gait = samples + "/csv/physionet_gaitpdb_GaPt03_01.txt";
      if(QFileInfo::exists(gait))
        cases.push_back({gait, "Tab", 19, 12119, "drop-txt-gait-dialog"});
    }
    else
    {
      WARN("SCORE_DATASET_SAMPLES unset: the gait sample is not dropped");
    }

    for(const auto& c : cases)
    {
      DYNAMIC_SECTION(QFileInfo{c.file}.fileName().toStdString())
      {
        MenuDriver menus;
        QString delimiter;
        int columns = -1;
        DialogAnswer answer{[&](QWidget& w) {
          auto* d = qobject_cast<Dataset::ImportDialog*>(&w);
          CHECK(d);
          if(!d)
          {
            w.close();
            return;
          }
          if(auto* combo = d->findChild<QComboBox*>("delimiter"))
            delimiter = combo->currentText();
          columns = int(d->probe().names.size());
          rig.shoot(c.screen);
          d->accept();
        }};
        rig.drop({c.file});
        CHECK(menus.shown == 0);
        CHECK(answer.asked);
        CHECK(delimiter == c.delimiter);
        CHECK(columns == c.columns);
        const auto made = rig.made();
        REQUIRE(made.size() == 1);
        auto* ds = qobject_cast<Dataset::ProcessModel*>(made.front());
        REQUIRE(ds);
        REQUIRE(wait_until([&] { return ds->status() == Dataset::ProcessModel::Status::Ready && ds->table(); }, 60000));
        CHECK(ds->recipe().timeColumn == c.timeColumn);
        CHECK(int(ds->table()->columns.size()) == c.columns - (c.timeColumn >= 0 ? 1 : 0));
        CHECK(ds->table()->rows == c.rows);
      }
    }
  });
}

// The time scale chosen in the import dialog makes the box of the drop: the
// box lasts the span of the file at that scale, the process keeps the scale
// and the interpolation chosen there, one undo step for all of it. Through the
// scenario view.
TEST_CASE(
    "A data file dropped with a time scale makes a box as long as its span at the scale",
    "[dataset][drop][scale][interpolation][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, true);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    struct Case
    {
      QString file;
      QString screen;
    };
    std::vector<Case> cases;
    {
      // A month of hourly rows, as weather stations publish them: 743 h
      QByteArray text = "time,temperature\n";
      const QDateTime start{QDate{2024, 1, 1}, QTime{0, 0}, QTimeZone::utc()};
      for(int h = 0; h < 744; h++)
        text += start.addSecs(h * 3600).toString(Qt::ISODate).toUtf8() + ","
                + QByteArray::number(-5. + (h % 24) * 0.5) + "\n";
      cases.push_back({write_file(dir.filePath("hourly.csv"), text), {}});
    }
    if(const QString samples = qEnvironmentVariable("SCORE_DATASET_SAMPLES");
       !samples.isEmpty())
    {
      // Environment Canada, Montréal-Trudeau, January 2024, hourly
      const QString eccc = samples + "/csv/eccc_montreal_yul_hourly_2024-01.csv";
      if(QFileInfo::exists(eccc))
        cases.push_back({eccc, "drop-scale-eccc"});
    }
    else
    {
      WARN("SCORE_DATASET_SAMPLES unset: the ECCC sample is not dropped");
    }

    const Dataset::TimeScale dayInMinute{
        1, Dataset::ScaleUnit::Day, 1, Dataset::ScaleUnit::Minute};
    for(const auto& c : cases)
    {
      DYNAMIC_SECTION(QFileInfo{c.file}.fileName().toStdString())
      {
        const auto& screens = rig.screens;
        Dataset::TimeScale preset;
        std::optional<Dataset::Interpolation> presetInterpolation;
        QString before, after;
        DialogAnswer answer{[&](QWidget& w) {
          auto* d = qobject_cast<Dataset::ImportDialog*>(&w);
          if(!d)
          {
            w.close();
            return;
          }
          preset = d->timeScale();
          presetInterpolation = d->interpolation();
          // Hourly rows: a value in every buffer rather than once an hour
          auto* interp = d->findChild<QComboBox*>("interpolation");
          interp->setCurrentIndex(interp->findData(int(Dataset::Interpolation::Linear)));
          before = d->findChild<QLabel*>("scaleResult")->text();
          if(!screens.isEmpty() && !c.screen.isEmpty())
            d->grab().save(screens + "/" + c.screen + "-1to1.png");
          // The minute, in score
          auto* unit = d->findChild<QComboBox*>("scaleScoreUnit");
          unit->setCurrentIndex(unit->findData(int(Dataset::ScaleUnit::Minute)));
          after = d->findChild<QLabel*>("scaleResult")->text();
          if(!screens.isEmpty() && !c.screen.isEmpty())
            d->grab().save(screens + "/" + c.screen + "-day-in-minute.png");
          d->accept();
        }};
        rig.drop({c.file});
        REQUIRE(answer.asked);
        // A month counted in days, 1:1 to start with
        CHECK(preset == Dataset::TimeScale{1, Dataset::ScaleUnit::Day, 1, Dataset::ScaleUnit::Day});
        // A new process's
        CHECK(presetInterpolation == Dataset::Interpolation::Step);
        INFO(before.toStdString() << " / " << after.toStdString());
        // 743 h: 30 d 23 h, then 743 / 24 min
        CHECK(before == "30 d 23 h");
        CHECK(after == "30 min 57 s");

        const auto made = rig.made();
        REQUIRE(made.size() == 1);
        auto* ds = qobject_cast<Dataset::ProcessModel*>(made.front());
        REQUIRE(ds);
        CHECK(ds->timeScale() == dayInMinute);
        CHECK(ds->interpolation() == Dataset::Interpolation::Linear);
        auto* itv = qobject_cast<Scenario::IntervalModel*>(ds->parent());
        REQUIRE(itv);
        // The span of the file at the scale: 743 h in 743 / 1440 days
        const TimeVal expected = Dataset::scoreDuration(int64_t(743) * 3600'000'000'000, dayInMinute);
        CHECK(itv->duration.defaultDuration() == expected);
        CHECK(std::abs(itv->duration.defaultDuration().msec() - 743. / 24. * 60'000.) < 1.);
        // The same as the rows read
        REQUIRE(wait_until(
            [&] { return ds->status() == Dataset::ProcessModel::Status::Ready && ds->table(); },
            60000));
        const auto& t = ds->table()->time;
        REQUIRE(t.size() == 744);
        CHECK(Dataset::scoreDuration(t.back() - t.front(), dayInMinute) == expected);
        CHECK(ds->scaledDuration() == expected);

        // One step: undone, no box and no Dataset
        CHECK(rig.doc->commandStack().currentIndex() == rig.index + 1);
        rig.doc->commandStack().undo();
        settle();
        CHECK(int(rig.scenario->intervals.size()) == rig.intervals);
        CHECK(rig.made().empty());
        rig.doc->commandStack().redo();
        settle();
        const auto redone = rig.made();
        REQUIRE(redone.size() == 1);
        auto* again = qobject_cast<Dataset::ProcessModel*>(redone.front());
        REQUIRE(again);
        CHECK(again->timeScale() == dayInMinute);
        CHECK(again->interpolation() == Dataset::Interpolation::Linear);
        CHECK(qobject_cast<Scenario::IntervalModel*>(again->parent())->duration.defaultDuration()
              == expected);
        rig.doc->commandStack().undo();
        settle();
      }
    }
  });
}

// "Import as automations" in the import dialog: the drop makes an automation
// per numeric column, as Convert to automations does, in the one box of the
// drop, as long as the rows imported; no Dataset. One undo step. Through the
// scenario view.
TEST_CASE(
    "A data file dropped as automations makes one automation per numeric column",
    "[dataset][drop][automation][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, true);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // a = row, b = 10 + row, label text: rows a second apart, 4 s
    const QString file = write_file(
        dir.filePath("motion.csv"),
        "time,a,b,label\n0,0,10,x\n1,1,11,y\n2,2,12,z\n3,3,13,w\n4,4,14,v\n");

    for(const bool someRows : {false, true})
    {
      INFO("rows 3 to 5 only: " << someRows);
      const auto boxes = rig.scenario->intervals.size();
      const int before = rig.doc->commandStack().currentIndex();
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = qobject_cast<Dataset::ImportDialog*>(&w);
        auto* as = d ? d->findChild<Dataset::Segmented*>("importAs") : nullptr;
        if(!as)
        {
          w.close();
          return;
        }
        as->button(1)->click();
        if(someRows)
          d->findChild<QSpinBox*>("rowFrom")->setValue(3);
        d->accept();
      }};
      rig.drop({file});
      REQUIRE(answer.asked);

      // One box, two automations, a and b; the text has none
      REQUIRE(rig.scenario->intervals.size() == boxes + 1);
      std::vector<Automation::ProcessModel*> made;
      for(auto* p : rig.made())
      {
        CHECK(!qobject_cast<Dataset::ProcessModel*>(p));
        if(auto* a = qobject_cast<Automation::ProcessModel*>(p))
          made.push_back(a);
      }
      REQUIRE(made.size() == 2);
      std::sort(made.begin(), made.end(), [](auto* x, auto* y) {
        return x->metadata().getName() < y->metadata().getName();
      });
      CHECK(made[0]->metadata().getName() == "a");
      CHECK(made[1]->metadata().getName() == "b");
      // As long as the rows: 4 s, or 2 s for rows 3 to 5
      const TimeVal length = TimeVal::fromMsecs(someRows ? 2000. : 4000.);
      auto* box = qobject_cast<Scenario::IntervalModel*>(made[0]->parent());
      REQUIRE(box);
      CHECK(box->duration.defaultDuration() == length);
      for(auto* a : made)
        CHECK(a->duration() == length);
      // A slot each, as Convert to automations makes them
      REQUIRE(box->smallView().size() == 2);
      for(auto& slot : box->smallView())
        CHECK(slot.processes.size() == 1);
      // The values at their rows: Step, each from its row
      const auto value = [](const Automation::ProcessModel& a, double x) {
        auto y = a.curve().valueAt(x);
        REQUIRE(y);
        return a.min() + *y * (a.max() - a.min());
      };
      const int first = someRows ? 2 : 0;
      const int n = someRows ? 3 : 5;
      for(int k = 0; k < n; k++)
      {
        const double x = double(k) / double(n - 1);
        CHECK(std::abs(value(*made[0], x) - double(first + k)) < 1e-4);
        CHECK(std::abs(value(*made[1], x) - double(10 + first + k)) < 1e-4);
      }

      // One step for all of it
      auto& stack = rig.doc->commandStack();
      CHECK(stack.currentIndex() == before + 1);
      stack.undo();
      CHECK(rig.scenario->intervals.size() == boxes);
      stack.redo();
      CHECK(rig.scenario->intervals.size() == boxes + 1);
      int automations = 0;
      for(auto* p : rig.made())
        automations += bool(qobject_cast<Automation::ProcessModel*>(p));
      CHECK(automations == int(made.size()));
      // The next drop starts from none
      stack.undo();
    }
  });
}

// Import as automations, Slots: One each (the default), as Convert to
// automations and the recorder place them, or All in one, drawn over each
// other. The drop places them in the box it makes, in its one undo step;
// undo and redo give back the same slots.
TEST_CASE(
    "A data file dropped as automations goes in a slot each, or all in one",
    "[dataset][drop][automation][slots][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, true);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // a = row, b = 10 + row, c = 20 - row, label text: 4 s
    const QString file = write_file(
        dir.filePath("motion.csv"),
        "time,a,b,c,label\n0,0,10,20,x\n1,1,11,19,y\n2,2,12,18,z\n3,3,13,17,w\n"
        "4,4,14,16,v\n");

    for(const bool allInOne : {false, true})
    {
      INFO("all in one slot: " << allInOne);
      const auto boxes = rig.scenario->intervals.size();
      const int before = rig.doc->commandStack().currentIndex();
      // Read in the dialog, as shown: no REQUIRE inside the drop
      bool hiddenForDataset{}, shownForAutomations{}, eachByDefault{};
      DialogAnswer answer{[&](QWidget& w) {
        auto* d = qobject_cast<Dataset::ImportDialog*>(&w);
        auto* as = d ? d->findChild<Dataset::Segmented*>("importAs") : nullptr;
        auto* slots = d ? d->findChild<Dataset::Segmented*>("automationSlots") : nullptr;
        if(!as || !slots)
        {
          w.close();
          return;
        }
        hiddenForDataset = !slots->isVisible();
        as->button(1)->click();
        shownForAutomations = slots->isVisible();
        eachByDefault = slots->currentIndex() == 0
                        && d->automationSlots() == Dataset::AutomationSlots::Each;
        if(allInOne)
          slots->button(1)->click();
        d->accept();
      }};
      rig.drop({file});
      REQUIRE(answer.asked);
      CHECK(hiddenForDataset);
      CHECK(shownForAutomations);
      CHECK(eachByDefault);

      REQUIRE(rig.scenario->intervals.size() == boxes + 1);
      std::vector<Automation::ProcessModel*> made;
      for(auto* p : rig.made())
        if(auto* a = qobject_cast<Automation::ProcessModel*>(p))
          made.push_back(a);
      REQUIRE(made.size() == 3);
      auto* box = qobject_cast<Scenario::IntervalModel*>(made[0]->parent());
      REQUIRE(box);
      const auto boxId = box->id();
      const auto nameOf = [&](const Id<Process::ProcessModel>& id) {
        return box->processes.at(id).metadata().getName();
      };

      // The slots, and the automations in them by name
      const auto rackOf = [](const Scenario::IntervalModel& itv) {
        std::vector<std::pair<std::vector<Id<Process::ProcessModel>>,
                              std::optional<Id<Process::ProcessModel>>>>
            r;
        for(const auto& s : itv.smallView())
          r.emplace_back(s.processes, s.frontProcess);
        return r;
      };
      const auto rack = rackOf(*box);
      if(allInOne)
      {
        REQUIRE(rack.size() == 1);
        REQUIRE(rack[0].first.size() == 3);
        QStringList names;
        for(const auto& id : rack[0].first)
          names.push_back(nameOf(id));
        CHECK(names == QStringList{"a", "b", "c"});
      }
      else
      {
        REQUIRE(rack.size() == 3);
        QStringList names;
        for(const auto& [procs, front] : rack)
        {
          REQUIRE(procs.size() == 1);
          CHECK(front == procs.front());
          names.push_back(nameOf(procs.front()));
        }
        // In the order of the columns, top to bottom
        CHECK(names == QStringList{"a", "b", "c"});
      }

      // The curves: each value at its row, Step
      const auto checkCurves = [&](const Scenario::IntervalModel& itv) {
        for(auto& p : itv.processes)
        {
          auto* a = qobject_cast<const Automation::ProcessModel*>(&p);
          REQUIRE(a);
          const QString name = a->metadata().getName();
          const auto expected = [&](int row) {
            return name == "a" ? double(row) : name == "b" ? 10. + row : 20. - row;
          };
          CHECK(a->duration() == TimeVal::fromMsecs(4000.));
          for(int row = 0; row < 5; row++)
          {
            auto y = a->curve().valueAt(row / 4.);
            REQUIRE(y);
            CHECK(std::abs(a->min() + *y * (a->max() - a->min()) - expected(row)) < 1e-4);
          }
        }
      };
      checkCurves(*box);

      // One step; undone, no box; redone, the same slots
      auto& stack = rig.doc->commandStack();
      CHECK(stack.currentIndex() == before + 1);
      stack.undo();
      CHECK(rig.scenario->intervals.size() == boxes);
      CHECK(rig.scenario->intervals.find(boxId) == rig.scenario->intervals.end());
      stack.redo();
      REQUIRE(rig.scenario->intervals.size() == boxes + 1);
      REQUIRE(rig.scenario->intervals.find(boxId) != rig.scenario->intervals.end());
      auto* again = &rig.scenario->intervals.at(boxId);
      CHECK(again->processes.size() == 3);
      CHECK(rackOf(*again) == rack);
      checkCurves(*again);
      rig.shoot(allInOne ? "asauto-slots-all-in-one" : "asauto-slots-one-each");
      stack.undo();
    }
  });
}

// Cancelled, the import dialog ends the drop: the file is not read for it,
// and the nodal view does not ask again.
TEST_CASE("An import dialog cancelled ends the drop", "[dataset][drop][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig rig{ctx};
    setImportDialog(ctx, true);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    int asked = 0;
    QTimer timer;
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [&] {
      if(auto* d = qobject_cast<Dataset::ImportDialog*>(QApplication::activeModalWidget());
         d && d->ready())
      {
        asked++;
        d->reject();
      }
    });
    timer.start();

    SECTION("in the nodal view, asked once")
    {
      const QString file = write_file(dir.filePath("a.csv"), "time,a\n0,1\n1,2\n");
      auto& root = *qobject_cast<Scenario::IntervalModel*>(rig.scenario->parent());
      Scenario::NodalIntervalView nodal{
          Scenario::NodalIntervalView::AllItems, root, rig.pres->context().context, nullptr};
      const auto processes = root.processes.size();
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file)});
      nodal.on_drop({10., 10.}, &mime);
      CHECK(asked == 1);
      CHECK(root.processes.size() == processes);
    }
#if defined(__linux__)
    SECTION("the file is not read")
    {
      const QString file = write_file(dir.filePath("large.csv"), "time,a\n0,1\n1,2\n");
      REQUIRE(QFile::resize(file, 600'000'000));
      const auto bytesRead = [] {
        QFile io{"/proc/self/io"};
        REQUIRE(io.open(QIODevice::ReadOnly));
        return io.readLine().split(':').at(1).trimmed().toLongLong();
      };
      const auto before = bytesRead();
      rig.drop({file});
      CHECK(asked == 1);
      CHECK(bytesRead() - before < 100'000'000);
    }
#endif
  });
}
