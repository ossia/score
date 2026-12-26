// A data file dragged onto the node of a Dataset in the nodal view, or onto
// its layer on the timeline: its new source, read as the probe or the import
// dialog says, in one undo step.

#include <Process/Dataflow/NodeItem.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QGraphicsScene>
#include <QPointer>
#include <QTemporaryDir>
#include <QComboBox>
#include <QTimer>
#include <QMessageBox>
#include <QAbstractButton>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

using namespace Dataset;
using score::test::settle;

namespace
{
QStringList columnNames(const ProcessModel& p)
{
  QStringList res;
  if(auto t = p.table())
    for(auto& c : t->columns)
      res.push_back(QString::fromStdString(c.name));
  return res;
}

bool ready(const ProcessModel& p)
{
  return p.status() == ProcessModel::Status::Ready && p.table();
}

struct NodalDataset
{
  score::Document* doc{};
  Scenario::IntervalModel* itv{};
  ProcessModel* proc{};
  Scenario::ScenarioDocumentPresenter* pr{};
  QTemporaryDir dir;
  QString first;

  //! On the timeline, its box shows its layer, unless `nodal`
  explicit NodalDataset(const score::GUIApplicationContext& app, bool nodal = true)
  {
    REQUIRE(dir.isValid());
    doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& s = app.settings<Settings::Model>();
    s.setShowImportDialog(false);
    s.setDropStorage(Settings::DropStorages{}.reference);

    auto& scenar = score::test::base_scenario(*doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{ctx.commandStack}.submit(create);
    itv = &scenar.interval(id);

    first = file("first.csv", "time,x,y\n0,1,10\n0.5,2,20\n");
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto* p = m.createProcessInNewSlot(
        *itv, Metadata<ConcreteKey_k, ProcessModel>::get(), {}, QPointF{100., 100.});
    REQUIRE(p);
    proc = qobject_cast<ProcessModel*>(p);
    REQUIRE(proc);
    score::Dispatcher_T disp{m};
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    disp.submit(new SetRecipe{*proc, r});
    disp.submit(new SetSource{*proc, score::relativizeFilePath(first, ctx)});
    m.commit();
    REQUIRE(score::test::wait_until([&] { return ready(*proc); }));
    REQUIRE(columnNames(*proc) == QStringList{"x", "y"});

    pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    if(nodal)
    {
      pr->setDisplayedInterval(itv);
      pr->setNodalMode(true);
    }
    score::test::run_events_for(200);
  }

  QString file(const QString& name, const QByteArray& content)
  {
    const QString path = score::test::canonical(dir.path()) + "/" + name;
    score::test::write_file(path, content);
    return path;
  }

  QGraphicsView& view() { return pr->view().view(); }
  int undoSteps() const { return doc->commandStack().currentIndex(); }

  //! A point of the node that only the node takes drops at
  QPointF nodeBody()
  {
    auto& scene = pr->view().scene();
    Process::NodeItem* node{};
    for(auto* item : scene.items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
        node = n;
    REQUIRE(node);
    const QRectF r = node->sceneBoundingRect();
    for(qreal y = r.top() + 3.; y < r.bottom(); y += 4.)
      for(qreal x = r.left() + 3.; x < r.right(); x += 4.)
        for(auto* item : scene.items(QPointF{x, y}))
          if(item->isEnabled() && item->acceptDrops())
          {
            if(item == node)
              return {x, y};
            break;
          }
    FAIL("no point of the node takes drops itself");
    return {};
  }

  //! A point of its layer on the timeline where the layer is what is under the
  //! cursor
  QPointF layerBody()
  {
    auto& scene = pr->view().scene();
    for(auto* item : scene.items())
    {
      auto* layer = dynamic_cast<Dataset::LayerView*>(item);
      if(!layer)
        continue;
      const QRectF r = layer->sceneBoundingRect();
      for(qreal y = r.top() + 3.; y < r.bottom(); y += 4.)
        for(qreal x = r.left() + 3.; x < r.right(); x += 4.)
          for(auto* under : scene.items(QPointF{x, y}))
            if(under->isEnabled() && under->acceptDrops())
            {
              if(under == layer)
                return {x, y};
              break;
            }
    }
    FAIL("no point of the layer is under the cursor");
    return {};
  }
};
}

TEST_CASE(
    "A data file dragged from Dolphin onto a Dataset is its source, on its node or its "
    "layer",
    "[dataset][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const bool nodal = GENERATE(true, false);
    INFO(
        (nodal ? "its node in the nodal view" : "its layer in its box on the timeline"));
    NodalDataset t{app, nodal};
    QPointer<ProcessModel> alive = t.proc;
    auto& scenar = score::test::base_scenario(*t.doc);
    const auto boxes = scenar.intervals.size();
    const auto processes = t.itv->processes.size();
    const int before = t.undoSteps();
    const QString oldSource = t.proc->source();
    const QPointF at = nodal ? t.nodeBody() : t.layerBody();

    const QString second = t.file("second.csv", "a;b;c\n1;2;3\n4;5;6\n7;8;9\n");
    CHECK(score::test::dragFromDolphin(t.view(), at, second).accepted);
    REQUIRE(score::test::wait_until([&] {
      return t.proc->source() == score::relativizeFilePath(second, t.doc->context())
             && ready(*t.proc) && columnNames(*t.proc).size() == 3;
    }));
    // The same process: no new Dataset next to it, nor a new box
    REQUIRE(alive);
    CHECK(t.itv->processes.size() == processes);
    CHECK(scenar.intervals.size() == boxes);
    CHECK(columnNames(*t.proc) == QStringList{"a", "b", "c"});
    CHECK(t.undoSteps() == before + 1);

    t.doc->commandStack().undo();
    REQUIRE(score::test::wait_until([&] {
      return t.proc->source() == oldSource && ready(*t.proc)
             && columnNames(*t.proc) == QStringList{"x", "y"};
    }));
    CHECK(t.undoSteps() == before);

    // A file no reader takes is for what is under the layer, as before; the
    // node refuses it
    const QString other = t.file("notes.xyz123", "hello");
    score::test::dragFromDolphin(t.view(), at, other, true);
    settle();
    REQUIRE(alive);
    CHECK(t.proc->source() == oldSource);
    CHECK(t.itv->processes.size() == processes);
    CHECK(scenar.intervals.size() == boxes);
    CHECK(t.undoSteps() == before);
  });
}

TEST_CASE("A data file dropped on a Dataset node is its source", "[dataset][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    NodalDataset t{app};
    QPointer<ProcessModel> alive = t.proc;
    const auto processes = t.itv->processes.size();
    const int before = t.undoSteps();
    const QString oldSource = t.proc->source();

    SECTION("another table: read with its own recipe, in one undo step")
    {
      const QString second = t.file("second.csv", "a;b;c\n1;2;3\n4;5;6\n7;8;9\n");
      CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {second}).accepted);
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == score::relativizeFilePath(second, t.doc->context())
               && ready(*t.proc) && columnNames(*t.proc).size() == 3;
      }));
      // The node is the same process, not a new Dataset in its place
      REQUIRE(alive);
      CHECK(t.itv->processes.size() == processes);
      CHECK(t.proc->recipe().delimiter == ';');
      CHECK(t.proc->recipe().timeColumn == -1);
      CHECK(columnNames(*t.proc) == QStringList{"a", "b", "c"});
      CHECK(t.proc->outlets().size() == 3);
      CHECK(t.proc->table()->rows == 3);
      CHECK(t.undoSteps() == before + 1);

      t.doc->commandStack().undo();
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == oldSource && ready(*t.proc)
               && columnNames(*t.proc) == QStringList{"x", "y"};
      }));
      CHECK(t.proc->recipe().timeColumn == 0);
      CHECK(t.proc->outlets().size() == 2);
      CHECK(t.undoSteps() == before);
    }

    SECTION("an embedded table: asked, the new file linked or embedded, the table back on undo")
    {
      CommandDispatcher<>{t.doc->context().commandStack}.submit(
          new SetStorage{*t.proc, StorageMode::Embedded});
      // For new Datasets only: this one asks
      app.settings<Settings::Model>().setDropStorage(Settings::DropStorages{}.embed);
      const int embedded = t.undoSteps();
      const bool embedToo = GENERATE(false, true);
      INFO("embedded too: " << embedToo);
      bool asked = false;
      QTimer answer;
      answer.setInterval(10);
      QObject::connect(&answer, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if(!box)
          return;
        answer.stop();
        asked = true;
        if(auto* b = box->findChild<QAbstractButton*>(embedToo ? "embedNewFile" : "linkNewFile"))
          b->click();
      });
      answer.start();
      const QString second = t.file("second.csv", "a;b;c\n1;2;3\n4;5;6\n7;8;9\n");
      CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {second}).accepted);
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == score::relativizeFilePath(second, t.doc->context())
               && ready(*t.proc) && columnNames(*t.proc).size() == 3;
      }));
      CHECK(asked);
      CHECK(t.proc->storage() == (embedToo ? StorageMode::Embedded : StorageMode::Reference));
      CHECK(t.proc->embedsTable() == embedToo);
      CHECK(t.undoSteps() == embedded + 1);

      // The table embedded before comes back, not a read of the old file
      QFile::remove(t.first);
      t.doc->commandStack().undo();
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == oldSource && ready(*t.proc)
               && columnNames(*t.proc) == QStringList{"x", "y"};
      }));
      CHECK(t.proc->storage() == StorageMode::Embedded);
      CHECK(t.proc->table()->rows == 2);
    }

    SECTION("an embedded table, with the import dialog: its Storage asks, no other window")
    {
      CommandDispatcher<>{t.doc->context().commandStack}.submit(
          new SetStorage{*t.proc, StorageMode::Embedded});
      app.settings<Settings::Model>().setShowImportDialog(true);
      // The default of new Datasets, not of this one
      app.settings<Settings::Model>().setDropStorage(Settings::DropStorages{}.reference);
      const int embedded = t.undoSteps();
      const bool embedToo = GENERATE(false, true);
      INFO("embedded too: " << embedToo);
      // Every window the drop opens, and what the dialog showed
      QList<QPointer<QWidget>> windows;
      int questions = 0;
      bool storageShown = false, rememberShown = true;
      int storageAtOpen = -1;
      QTimer timer;
      timer.setInterval(10);
      QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* w = QApplication::activeModalWidget();
        if(!w || windows.contains(w))
          return;
        windows.push_back(w);
        if(auto* box = qobject_cast<QMessageBox*>(w))
        {
          questions++;
          box->close();
          return;
        }
        auto* d = qobject_cast<ImportDialog*>(w);
        if(!d)
          return;
        // Answered once it shows the file
        if(!score::test::wait_until([&] { return d->ready() && !d->busy(); }, 5000))
          return;
        auto* storage = d->findChild<Segmented*>("storage");
        auto* remember = d->findChild<QWidget*>("remember");
        storageShown = storage && storage->isVisibleTo(d);
        rememberShown = remember && remember->isVisibleTo(d);
        if(storage)
        {
          storageAtOpen = storage->currentIndex();
          storage->button(embedToo ? 1 : 0)->click();
        }
        d->accept();
      });
      timer.start();
      const QString second = t.file("second.csv", "a;b;c\n1;2;3\n4;5;6\n7;8;9\n");
      CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {second}).accepted);
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == score::relativizeFilePath(second, t.doc->context())
               && ready(*t.proc) && columnNames(*t.proc).size() == 3;
      }));
      settle();
      // One window, the dialog; the storage in it, as the process's now
      CHECK(windows.size() == 1);
      CHECK(questions == 0);
      CHECK(storageShown);
      CHECK_FALSE(rememberShown);
      CHECK(storageAtOpen == 1);
      CHECK(t.proc->storage() == (embedToo ? StorageMode::Embedded : StorageMode::Reference));
      CHECK(t.proc->embedsTable() == embedToo);
      CHECK(t.undoSteps() == embedded + 1);
      // The setting of new Datasets is untouched
      CHECK(app.settings<Settings::Model>().getDropStorage() == Settings::DropStorages{}.reference);

      // The table embedded before comes back
      QFile::remove(t.first);
      t.doc->commandStack().undo();
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == oldSource && ready(*t.proc)
               && columnNames(*t.proc) == QStringList{"x", "y"};
      }));
      CHECK(t.proc->storage() == StorageMode::Embedded);
      CHECK(t.proc->table()->rows == 2);
      app.settings<Settings::Model>().setShowImportDialog(false);
    }

    SECTION("with the import dialog: the process's scale and interpolation to start with, "
            "those chosen in the same step")
    {
      CommandDispatcher<> disp{t.doc->context().commandStack};
      const TimeScale scale{1, ScaleUnit::Minute, 2, ScaleUnit::Second};
      disp.submit(new SetTimeScale{*t.proc, scale});
      disp.submit(new SetInterpolation{*t.proc, Interpolation::Cubic});
      const int set = t.undoSteps();
      app.settings<Settings::Model>().setShowImportDialog(true);
      std::optional<TimeScale> shownScale;
      std::optional<Interpolation> shownInterpolation;
      QTimer timer;
      timer.setInterval(10);
      QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
        if(!d || !d->ready() || d->busy())
          return;
        timer.stop();
        shownScale = d->timeScale();
        shownInterpolation = d->interpolation();
        auto* interp = d->findChild<QComboBox*>("interpolation");
        interp->setCurrentIndex(interp->findData(int(Interpolation::Linear)));
        d->accept();
      });
      timer.start();
      // With times: rows at a rate would have their rate, at 1:1, rather
      // than a scale
      const QString second
          = t.file("second.csv", "time;a;b;c\n0;1;2;3\n1;4;5;6\n2;7;8;9\n");
      CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {second}).accepted);
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == score::relativizeFilePath(second, t.doc->context())
               && ready(*t.proc) && columnNames(*t.proc).size() == 3;
      }));
      CHECK(shownScale == scale);
      CHECK(shownInterpolation == Interpolation::Cubic);
      CHECK(t.proc->interpolation() == Interpolation::Linear);
      CHECK(t.proc->timeScale() == scale);
      CHECK(t.undoSteps() == set + 1);
      t.doc->commandStack().undo();
      CHECK(t.proc->interpolation() == Interpolation::Cubic);
      REQUIRE(score::test::wait_until([&] {
        return t.proc->source() == oldSource && ready(*t.proc);
      }));
      app.settings<Settings::Model>().setShowImportDialog(false);
    }

    SECTION("a file no reader takes: refused, nothing changes")
    {
      const QString other = t.file("notes.xyz123", "hello");
      CHECK_FALSE(score::test::dragFiles(t.view(), t.nodeBody(), {other}, true).accepted);
      settle();
      REQUIRE(alive);
      CHECK(t.proc->source() == oldSource);
      CHECK(t.itv->processes.size() == processes);
      CHECK(t.undoSteps() == before);
    }

    SECTION("the groups taken in the dialog: in the same step; not taken, those of the process stay")
    {
      const QString motion
          = t.file("motion.csv", "time,pos_x,pos_y,pos_z\n0,1,2,3\n0.5,2,3,4\n1,3,4,5\n");
      app.settings<Settings::Model>().setShowImportDialog(true);
      const ColumnGroups before = t.proc->groups();
      for(const bool take : {false, true})
      {
        INFO("taken: " << take);
        const int steps = t.undoSteps();
        bool offered = false;
        QTimer timer;
        timer.setInterval(10);
        QObject::connect(&timer, &QTimer::timeout, [&] {
          auto* d = qobject_cast<ImportDialog*>(QApplication::activeModalWidget());
          if(!d || !d->ready())
            return;
          timer.stop();
          auto* groups = d->findChild<QCheckBox*>("groups");
          offered = groups && groups->isVisibleTo(d);
          if(groups)
            groups->setChecked(take);
          d->accept();
        });
        timer.start();
        CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {motion}).accepted);
        REQUIRE(score::test::wait_until([&] {
          return t.proc->source() == score::relativizeFilePath(motion, t.doc->context())
                 && ready(*t.proc) && columnNames(*t.proc).size() == 3;
        }));
        CHECK(offered);
        CHECK(t.undoSteps() == steps + 1);
        QStringList outlets;
        for(auto* o : t.proc->outlets())
          outlets.push_back(o->name());
        if(take)
        {
          REQUIRE(t.proc->groups().size() == 1);
          CHECK(t.proc->groups()[0].members == std::vector<std::string>{"pos_x", "pos_y", "pos_z"});
          CHECK(outlets == QStringList{"pos"});
          // Undone: the old file, without the groups
          t.doc->commandStack().undo();
          REQUIRE(score::test::wait_until([&] {
            return t.proc->source() == oldSource && ready(*t.proc)
                   && columnNames(*t.proc) == QStringList{"x", "y"};
          }));
          CHECK(t.proc->groups() == before);
        }
        else
        {
          CHECK(t.proc->groups() == before);
          CHECK(outlets == QStringList{"pos_x", "pos_y", "pos_z"});
          t.doc->commandStack().undo();
          REQUIRE(score::test::wait_until([&] {
            return t.proc->source() == oldSource && ready(*t.proc);
          }));
        }
      }
      app.settings<Settings::Model>().setShowImportDialog(false);
    }

    SECTION("a file the probe cannot decide asks; cancelling changes nothing")
    {
      // Whole-number times: seconds or milliseconds is the user's to say
      const QString ticks = t.file("ticks.csv", "t,x\n0,1\n10,2\n20,3\n");
      bool asked = false;
      bool storageShown = true;
      QTimer timer;
      timer.setInterval(10);
      QObject::connect(&timer, &QTimer::timeout, [&] {
        if(auto* w = QApplication::activeModalWidget())
        {
          if(auto* d = qobject_cast<ImportDialog*>(w); d && !d->ready())
            return;
          asked = qobject_cast<ImportDialog*>(w) != nullptr;
          // The file is referenced, as in the inspector: not asked
          if(auto* storage = w->findChild<QWidget*>("storage"))
            storageShown = storage->isVisibleTo(w);
          timer.stop();
          w->close();
        }
      });
      timer.start();
      CHECK(score::test::dragFiles(t.view(), t.nodeBody(), {ticks}).accepted);
      REQUIRE(score::test::wait_until([&] { return asked; }, 5000));
      CHECK_FALSE(storageShown);
      settle();
      REQUIRE(alive);
      CHECK(t.proc->source() == oldSource);
      CHECK(t.undoSteps() == before);
    }
  });
}
