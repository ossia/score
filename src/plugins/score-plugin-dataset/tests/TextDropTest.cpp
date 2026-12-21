// A .txt dropped in the scenario: text exports of measurements are Datasets,
// their delimiter detected (tabs or runs of spaces); a .txt that reads as
// drum patterns is a Pattern or a Dataset, as the user chooses in the menu the
// drop opens. Through the scenario view, with real drop, mouse and key events.
//
// DATASET_SCREEN_DIR: where the menu and the import dialog are saved, with
// the main window shown.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessList.hpp>

#include <Patternist/PatternModel.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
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
#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMainWindow>
#include <QMimeData>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <Dataset/ImportDialog.hpp>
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
