// The editor of a Dataset, opened as the process's UI where the user wants
// it (window, side panel, central view), goes with its process: removed,
// undone, or with its document. The Pattern sequencer, whose editor is placed
// the same way, is held to the same rule.

#include <Process/Process.hpp>
#include <Process/UIPlacement.hpp>

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QSettings>
#include <QToolButton>

#include <Dataset/Editor.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
using Process::UIPlacementSettings;

const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");
const QString patternUuid = QStringLiteral("49047204-5c1e-4b54-9f43-2b583f664b2e");

void spin(int ms = 50)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  } while(t.elapsed() < ms);
}

score::View& mainView(const score::GUIApplicationContext& ctx)
{
  auto v = qobject_cast<score::View*>(ctx.mainWindow);
  REQUIRE(v != nullptr);
  return *v;
}

int rightTabCount(const score::GUIApplicationContext& ctx)
{
  return mainView(ctx).rightTabs->actionGroup()->actions().size();
}

struct DefaultsGuard
{
  QSettings s;
  QVariant ui = s.value(UIPlacementSettings::processUIKey);
  ~DefaultsGuard() { s.setValue(UIPlacementSettings::processUIKey, ui); }
};

//! The UI is in the place asked for: a window, a tab of the side panel, a
//! view of the central stack.
void checkPlaced(
    const score::GUIApplicationContext& ctx, score::Document& doc, QWidget* ui,
    const QString& where)
{
  REQUIRE(ui);
  if(where == "Window")
    CHECK(ui->isWindow());
  else if(where == "Side panel")
    CHECK(mainView(ctx).rightTabs->actionFor(ui) != nullptr);
  else
    CHECK(doc.view()->centralViews().viewContaining(ui) == ui);
}

const QStringList placements{"Window", "Side panel", "Central"};
}

TEST_CASE("Removing a Dataset closes its editor", "[dataset][editor][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    DefaultsGuard guard;
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const int tabsBefore = rightTabCount(ctx);

    for(const QString& uuid : {datasetUuid, patternUuid})
    {
      for(const QString& where : placements)
      {
        INFO(uuid.toStdString() << " " << where.toStdString());
        QSettings{}.setValue(UIPlacementSettings::processUIKey, where);

        // Undo of its creation
        {
          auto* proc = score::test::add_process(*doc, uuid, {});
          REQUIRE(proc);
          Process::setupExternalUI(*proc, doc->context(), true);
          spin();
          QPointer<QWidget> ui = proc->externalUI;
          checkPlaced(ctx, *doc, ui, where);

          doc->commandStack().undo();
          spin(100);
          CHECK(!ui);
          CHECK(rightTabCount(ctx) == tabsBefore);
          CHECK(
              doc->view()->centralViews().currentView()
              == doc->view()->centralViews().mainView());
        }

        // Removed by the user, then brought back without its editor
        {
          auto* proc = score::test::add_process(*doc, uuid, {});
          REQUIRE(proc);
          Process::setupExternalUI(*proc, doc->context(), true);
          spin();
          QPointer<QWidget> ui = proc->externalUI;
          checkPlaced(ctx, *doc, ui, where);

          auto& itv = score::test::base_interval(*doc);
          CommandDispatcher<>{doc->context().commandStack}.submit(
              new Scenario::Command::RemoveProcessFromInterval{itv, proc->id()});
          spin(100);
          CHECK(!ui);
          CHECK(rightTabCount(ctx) == tabsBefore);

          doc->commandStack().undo();
          spin();
          auto it = itv.processes.begin();
          REQUIRE(it != itv.processes.end());
          CHECK(it->externalUI == nullptr);
          doc->commandStack().undo();
          spin();
        }
      }
    }
  });
}

TEST_CASE("Closing a document closes the Dataset editors", "[dataset][editor][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    DefaultsGuard guard;
    const int tabsBefore = rightTabCount(ctx);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    std::vector<QPointer<QWidget>> uis;
    for(const QString& uuid : {datasetUuid, patternUuid})
    {
      for(const QString& where : placements)
      {
        QSettings{}.setValue(UIPlacementSettings::processUIKey, where);
        auto* proc = score::test::add_process(*doc, uuid, {});
        REQUIRE(proc);
        Process::setupExternalUI(*proc, doc->context(), true);
        spin();
        REQUIRE(proc->externalUI);
        uis.emplace_back(proc->externalUI);
      }
    }

    score::test::close_all_documents(ctx);
    spin(100);
    for(auto& ui : uis)
      CHECK(!ui);
    CHECK(rightTabCount(ctx) == tabsBefore);
  });
}

namespace
{
//! A press, moves and a release from x0 to x1 across the middle of @p w
void dragAcross(QWidget& w, double x0, double x1)
{
  const double y = w.height() / 2.;
  auto send = [&](QEvent::Type type, double x, Qt::MouseButtons buttons) {
    const QPointF local{x, y};
    QMouseEvent e{type, local, w.mapToGlobal(local), Qt::LeftButton, buttons, Qt::NoModifier};
    QApplication::sendEvent(&w, &e);
  };
  send(QEvent::MouseButtonPress, x0, Qt::LeftButton);
  send(QEvent::MouseMove, (x0 + x1) / 2., Qt::LeftButton);
  send(QEvent::MouseMove, x1, Qt::LeftButton);
  send(QEvent::MouseButtonRelease, x1, Qt::NoButton);
}

//! 11 rows, one per second: x, y and a label
Dataset::TablePtr secondsTable()
{
  Dataset::TableBuilder b{3};
  b.setName(0, "speed");
  b.setUnit(0, "m/s");
  b.setName(1, "angle");
  b.setName(2, "label");
  for(int r = 0; r <= 10; r++)
  {
    b.time(int64_t(r) * 1'000'000'000);
    b.number(0, r * 1.5, false);
    b.number(1, (r * 37) % 90, false);
    b.text(2, "row " + std::to_string(r));
    b.endRow();
  }
  return b.finalize();
}
}

// With DATASET_SCREEN_DIR set: the Data tab of the editor, opened by score as
// the process's window in the real main window, rows chosen on the plot; its
// time-range chip with its close mark, at rest and under the mouse.
TEST_CASE("Dataset editor: the time-range chip and its close mark", "[dataset][editor][screens]")
{
  const QByteArray dir = qgetenv("DATASET_SCREEN_DIR");
  if(dir.isEmpty())
    return;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    DefaultsGuard guard;
    QSettings{}.setValue(UIPlacementSettings::processUIKey, QStringLiteral("Window"));
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* data = dynamic_cast<Dataset::ProcessModel*>(
        score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(data);
    data->setStorage(Dataset::StorageMode::Embedded);
    data->setTable(secondsTable());
    Process::setupExternalUI(*data, doc->context(), true);
    spin(200);
    QPointer<QWidget> window = data->externalUI;
    REQUIRE(window);
    window->resize(1000, 640);
    spin(200);
    // Editor has no Q_OBJECT: found by its type
    auto* editor = dynamic_cast<Dataset::Editor*>(window.data());
    for(auto* w : window->findChildren<QWidget*>())
      if(!editor)
        editor = dynamic_cast<Dataset::Editor*>(w);
    REQUIRE(editor);
    auto* plot = editor->findChild<QWidget*>("plot");
    auto* chip = editor->findChild<QToolButton*>("rangeChip");
    REQUIRE(plot);
    REQUIRE(chip);
    REQUIRE(plot->isVisible());
    dragAcross(*plot, 0.25 * plot->width(), 0.75 * plot->width());
    spin(200);
    REQUIRE(data->range() == Dataset::RowRange{3, 7});
    REQUIRE(chip->isVisible());

    const QString out = QString::fromUtf8(dir);
    QDir{}.mkpath(out);
    const auto shoot = [&](const QString& name) {
      spin(150);
      window->window()->grab().save(out + "/" + name + ".png");
      // The chip and what is beside it, twice as large
      QWidget* bar = chip->parentWidget();
      const QRect around = chip->geometry().adjusted(-240, -6, 80, 6) & bar->rect();
      const QPixmap p = bar->grab(around);
      p.scaled(p.size() * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation)
          .save(out + "/" + name + "-zoom.png");
    };
    auto* chipButton = dynamic_cast<Dataset::ChipButton*>(chip);
    REQUIRE(chipButton);
    CHECK(chipButton->closeMark());
    shoot("chip-close-mark");
    chip->setAttribute(Qt::WA_UnderMouse, true);
    chip->update();
    shoot("chip-close-mark-hover");
    chip->setAttribute(Qt::WA_UnderMouse, false);
  });
}
