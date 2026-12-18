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
#include <QElapsedTimer>
#include <QPointer>
#include <QSettings>

#include <Dataset/Editor.hpp>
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
