// A snippet of the library dragged to a scenario, a box or what holds processes: added,
// or with Ctrl what is asked.

#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessTreeView.hpp>
#include <Library/ProcessWidget.hpp>
#include <Library/Snippet.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Library/SlotLibraryHandler.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QUrl>

#include <functional>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>

namespace
{
using score::test::settle;
const UuidKey<Process::ProcessModel> automation{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"};
const UuidKey<Process::ProcessModel> nodal_key{"f5678806-c431-45c5-ae3a-fae5183380fb"};

struct Fixture
{
  score::Document& doc;
  Scenario::ProcessModel& scenario{score::test::base_scenario(doc)};
  Scenario::ScenarioDocumentPresenter& pres{
      *score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)};
  QGraphicsView& gv{pres.view().view()};
  QTemporaryDir dir;
  QMimeData mime;

  explicit Fixture(score::Document& d)
      : doc{d}
  {
    gv.window()->resize(1400, 900);
    settle();
  }

  Scenario::IntervalModel& box(double y, int processes)
  {
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenario, scenario.startEvent().id(), y);
    auto& itv = m.createIntervalAfter(scenario, from.id(), {TimeVal::fromMsecs(4000), y});
    for(int i = 0; i < processes; i++)
      REQUIRE(m.createProcessInNewSlot(itv, automation, {}));
    m.showRack(itv);
    m.commit();
    settle();
    return itv;
  }

  //! A box with two processes, saved in the library
  void snippet()
  {
    auto& itv = box(0.8, 2);
    itv.selection.set(true);
    JSONReader r;
    Scenario::copySelectedScenarioElements(r, scenario);
    itv.selection.set(false);
    const auto file
        = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Two", nullptr);
    REQUIRE(file);
    doc.commandStack().undo();
    settle();
    mime.setUrls({QUrl::fromLocalFile(*file)});
  }

  void drop(QPointF scenePos)
  {
    const auto at = gv.mapFromScene(scenePos);
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &enter);
    QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &move);
    QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &ev);
    score::test::run_events_for(100);
  }

  //! Without Ctrl nothing is asked; with it, each entry, and none of them
  template <typename Count>
  void check(QPointF at, const QStringList& entries, int before, int added, Count count)
  {
    REQUIRE(count() == before);
    auto& stack = doc.commandStack();
    const auto undone = [&](int steps) {
      CHECK(stack.currentIndex() == steps + 1);
      stack.undo();
      settle();
      CHECK(count() == before);
    };
    const int steps = stack.currentIndex();
    {
      score::test::MenuDriver menu;
      menu.answer = [](QMenu& m) { score::test::press_escape(m); };
      drop(at);
      CHECK(menu.shown == 0);
    }
    CHECK(count() == before + added);
    undone(steps);

    if(!score::test::popups_open_on_synthesized_input())
      return;
    const auto withCtrl = [&](const QString& entry) {
      const score::test::HeldCtrl ctrl;
      score::test::MenuDriver menu;
      menu.answer = [&](QMenu& m) {
        entry.isEmpty() ? score::test::press_escape(m) : score::test::click(m, entry);
      };
      drop(at);
      CHECK(menu.shown == 1);
      CHECK(menu.items == entries);
    };
    withCtrl({});
    CHECK(count() == before);
    CHECK(stack.currentIndex() == steps);
    withCtrl(entries[0]);
    CHECK(count() == before + added);
    undone(steps);
    withCtrl(entries[1]);
    CHECK(count() == added);
    undone(steps);
    stack.redo();
    settle();
    CHECK(count() == added);
    stack.undo();
    settle();
    CHECK(count() == before);
  }
};
}

TEST_CASE("A snippet dropped in a scenario", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    f.box(0.1, 1);

    const Scenario::ScenarioPresenter* sp{};
    for(auto* item : f.gv.scene()->items())
      if(item->type() == Scenario::ScenarioView::Type)
        if(auto p = static_cast<const Scenario::ScenarioView*>(item)->presenter();
           p && &p->model() == &f.scenario)
          sp = p;
    REQUIRE(sp);
    const auto& view = sp->view();
    const QPointF at = view.mapToScene(
        {view.boundingRect().width() * 0.7, view.boundingRect().height() * 0.8});
    f.check(
        at, {"Add its content to this one", "Replace the content of this one"}, 1, 1,
        [&] { return int(f.scenario.intervals.size()); });
  });
}

TEST_CASE("A snippet dropped in the nodes of an interval", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    auto& itv = f.box(0.1, 1);
    f.pres.setDisplayedInterval(&itv);
    f.pres.setNodalMode(true);
    score::test::run_events_for(300);
    const QPointF at = f.gv.mapToScene(QPoint{60, f.gv.viewport()->height() - 60});
    f.check(
        at, {"Add it inside", "Replace the content of this one"}, 1, 2,
        [&] { return int(itv.processes.size()); });
  });
}

TEST_CASE("A snippet dropped in a Nodal, and on its node", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(nodal_key))
      SKIP("Nodal not built");
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    Process::ProcessModel* nodal{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      nodal = m.createProcessInNewSlot(score::test::base_interval(*doc), nodal_key, {});
      REQUIRE(nodal);
      REQUIRE(m.createChildProcess(*nodal, automation, {}, {}));
      m.commit();
    }
    const auto count = [&] {
      int n = 0;
      for(const auto& p : std::as_const(*nodal->asHost()).childProcesses())
        n += !Process::ownedByHost(p);
      return n;
    };
    const QStringList entries{"Add it inside", "Replace the content of this one"};

    SECTION("In what it shows")
    {
      f.pres.setDisplayedProcess(nodal);
      score::test::run_events_for(300);
      const QPointF at = f.gv.mapToScene(QPoint{80, f.gv.viewport()->height() - 80});
      f.check(at, entries, 1, 2, count);
    }
    SECTION("On the title of its node")
    {
      f.pres.setNodalMode(true);
      score::test::run_events_for(300);
      const Process::NodeItem* node{};
      for(auto* item : f.gv.scene()->items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == nodal)
          node = n;
      REQUIRE(node);
      f.check(node->mapToScene(node->nameRect().center()), entries, 1, 2, count);
    }
  });
}

TEST_CASE("A snippet can be dragged with Ctrl held", "[integration][snippets][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto panel = ctx.findPanel<Library::ProcessPanel>();
    REQUIRE(panel);
    auto& widget = panel->processWidget();
    auto& model = widget.processModel();
    if(auto e = Scenario::snippetEntry("/somewhere/packages/user/snippets/Kick.scenario"))
      model.publish(std::move(*e));
    settle();
    auto& view = widget.processView();
    view.expandAll();
    QModelIndex found;
    const std::function<void(const QModelIndex&)> find = [&](const QModelIndex& parent) {
      for(int i = 0; i < view.model()->rowCount(parent) && !found.isValid(); i++)
      {
        const auto idx = view.model()->index(i, 0, parent);
        if(idx.data().toString() == "Kick")
          found = idx;
        find(idx);
      }
    };
    find({});
    REQUIRE(found.isValid());
    view.setCurrentIndex(found);
    view.scrollTo(found);
    settle();
    REQUIRE(view.selectionModel()->isSelected(found));
    const QPointF at = view.visualRect(found).center();
    for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
      QMouseEvent ev{type, at, view.viewport()->mapToGlobal(at), Qt::LeftButton,
                     type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                     Qt::ControlModifier};
      QApplication::sendEvent(view.viewport(), &ev);
      CHECK(view.selectionModel()->isSelected(found));
    }
  });
}
