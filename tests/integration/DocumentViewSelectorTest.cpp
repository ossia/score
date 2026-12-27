// Each document's header has a Timeline | Nodes selector, before the views
// its processes open (code editors, custom UIs). It shows the mode of that
// document's displayed interval, also when another document or another view
// is shown, and the View menu's Timeline / Nodes act on the current document.

#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/CentralViewStack.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAction>
#include <QFontMetrics>
#include <QPointer>
#include <QTabBar>
#include <QToolBar>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

namespace
{
Scenario::ScenarioDocumentPresenter& presenter(score::Document& doc)
{
  auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
      doc);
  REQUIRE(p);
  return *p;
}

score::CentralViewStack& views(score::Document& doc)
{
  REQUIRE(doc.view());
  return doc.view()->centralViews();
}

QTabBar& selector(score::Document& doc)
{
  auto bar = views(doc).findChild<QTabBar*>("CentralViewTabs");
  REQUIRE(bar);
  return *bar;
}

//! A click on an entry, as the mouse does it
void click(QTabBar& bar, int index)
{
  score::test::mouseClick(bar, bar.tabRect(index).center());
  score::test::settle();
}

template <typename Tag>
QAction& action(const score::GUIApplicationContext& ctx)
{
  auto act = ctx.actions.action<Tag>().action();
  REQUIRE(act);
  return *act;
}

void show(score::Document& doc)
{
  QWidget* w = doc.view()->widget();
  w->window()->resize(1400, 900);
  w->window()->show();
  score::test::settle();
}
}

TEST_CASE("Timeline | Nodes in the document's header", "[integration][gui][views]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    show(*doc);
    auto& p = presenter(*doc);
    auto& bar = selector(*doc);

    // Always shown, even with no other view: it is the only way to switch
    REQUIRE(bar.count() == 2);
    CHECK(bar.isVisible());
    CHECK(bar.tabText(0) == "Timeline");
    CHECK(bar.tabText(1) == "Nodes");
    CHECK(bar.currentIndex() == 0);
    CHECK(!p.isNodal());

    SECTION("The modes are never elided, even in a narrow window")
    {
      doc->view()->widget()->window()->resize(700, 600);
      score::test::settle();
      QFont bold = bar.font();
      bold.setBold(true);
      for(int i = 0; i < 2; i++)
        CHECK(
            bar.tabRect(i).width()
            >= QFontMetrics{bold}.horizontalAdvance(bar.tabText(i)));
    }

    SECTION("A view's tab is whole while the header has room left of the modes")
    {
      // Room for it, whatever the panels beside it have to say
      doc->view()->widget()->window()->resize(1800, 900);
      score::test::settle();
      auto code = new QWidget;
      views(*doc).addView(code, "A rather long editor's name");
      views(*doc).showView(code);
      score::test::settle();
      REQUIRE(bar.count() == 3);
      // The modes move left of the centre for it, not over the address
      const QWidget* row = bar.parentWidget();
      REQUIRE(row);
      // Its whole name, in the bold of what is shown
      QFont bold = bar.font();
      bold.setBold(true);
      CHECK(bar.tabRect(2).width() > QFontMetrics{bold}.horizontalAdvance(bar.tabText(2)));
      CHECK(bar.geometry().right() <= row->width());
      views(*doc).removeView(code);
      delete code;
      score::test::settle();
    }

    SECTION("Clicking an entry switches the view")
    {
      click(bar, 1);
      CHECK(p.isNodal());
      CHECK(bar.currentIndex() == 1);
      CHECK(
          p.displayedInterval().viewMode() == Scenario::IntervalModel::ViewMode::Nodal);
      CHECK(action<Actions::NodesView>(ctx).isChecked());

      click(bar, 0);
      CHECK(!p.isNodal());
      CHECK(bar.currentIndex() == 0);
      CHECK(action<Actions::TimelineView>(ctx).isChecked());
    }

    SECTION("From a process shown alone, both views of its interval can be asked for")
    {
      auto& itv = score::test::base_interval(*doc);
      const auto add = [&](const char* name) -> Process::ProcessModel& {
        const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
        const auto it = ossia::find_if(
            factories, [&](auto& f) { return f.prettyName() == name; });
        REQUIRE(it != factories.end());
        CommandDispatcher<>{doc->context().commandStack}
            .submit<Scenario::Command::AddOnlyProcessToInterval>(
                itv, it->concreteKey(), it->customConstructionData(), QPointF{});
        const auto p = ossia::find_if(itv.processes, [&](auto& proc) {
          return proc.concreteKey() == it->concreteKey();
        });
        REQUIRE(p != itv.processes.end());
        return *p;
      };
      auto& column = p.view().timelineTools();
      for(const char* name : {"Automation (float)", "Nodal"})
      {
        INFO(name);
        auto& proc = add(name);
        const bool nodes = proc.asHost();
        for(int entry : {0, 1, 0})
        {
          p.setDisplayedProcess(&proc);
          score::test::settle();
          REQUIRE(p.displayedProcess() == &proc);
          CHECK(column.isVisible() == !nodes);
          CHECK(p.view().zoomTools().isVisible());

          // Its type is the only entry
          CHECK(bar.count() == 1);
          CHECK(bar.tabText(0) == name);
          click(bar, 0);
          CHECK(p.displayedProcess() == &proc);

          (entry == 0 ? action<Actions::TimelineView>(ctx) : action<Actions::NodesView>(ctx))
              .trigger();
          score::test::settle();
          CHECK(!p.displayedProcess());
          CHECK(bar.count() == 2);
          CHECK(p.isNodal() == (entry == 1));
          CHECK(bar.currentIndex() == entry);
          CHECK(column.isVisible() == (entry == 0));
          CHECK(p.view().zoomTools().isVisible());
        }
      }

      // The skin's change lays out what is shown, which stays
      p.setDisplayedProcess(&add("Nodal"));
      score::test::settle();
      const auto shown = p.displayedProcess();
      score::Skin::instance().changed();
      score::test::run_events_for(500);
      CHECK(p.displayedProcess() == shown);
      CHECK(!column.isVisible());
    }

    SECTION("The View menu and the scripts switch it, and the selector follows")
    {
      // Ctrl+1 and Ctrl+2, and as AZERTY keyboards type them, with Shift; the
      // one the keyboard types first
      const auto timeline = action<Actions::TimelineView>(ctx).shortcuts();
      const auto nodes = action<Actions::NodesView>(ctx).shortcuts();
      CHECK(timeline.contains(QKeySequence("Ctrl+1")));
      CHECK(timeline.contains(QKeySequence("Ctrl+Shift+1")));
      CHECK(nodes.contains(QKeySequence("Ctrl+2")));
      CHECK(nodes.contains(QKeySequence("Ctrl+Shift+2")));
      // Switching has none of its own
      CHECK(action<Actions::SwitchView>(ctx).shortcut().isEmpty());

      action<Actions::NodesView>(ctx).trigger();
      score::test::settle();
      CHECK(p.isNodal());
      CHECK(bar.currentIndex() == 1);

      action<Actions::SwitchView>(ctx).trigger();
      score::test::settle();
      CHECK(!p.isNodal());
      CHECK(bar.currentIndex() == 0);

      // What the JS view context calls
      p.setNodalMode(true);
      score::test::settle();
      CHECK(bar.currentIndex() == 1);
      CHECK(action<Actions::NodesView>(ctx).isChecked());
    }

    SECTION("Opening a box shows it in the mode it was left in")
    {
      auto& scenar = score::test::base_scenario(*doc);
      auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
      const auto id = create->createdInterval();
      CommandDispatcher<>{doc->context().commandStack}.submit(create);
      auto& box = scenar.interval(id);
      box.setViewMode(Scenario::IntervalModel::ViewMode::Nodal);
      auto& root = p.displayedInterval();

      p.setDisplayedInterval(&box);
      score::test::settle();
      CHECK(p.isNodal());
      CHECK(bar.currentIndex() == 1);

      p.setDisplayedInterval(&root);
      score::test::settle();
      CHECK(!p.isNodal());
      CHECK(bar.currentIndex() == 0);
    }

    SECTION("Another view keeps the mode the score comes back in")
    {
      click(bar, 1);
      REQUIRE(p.isNodal());

      QPointer<QWidget> code = new QWidget;
      code->setAttribute(Qt::WA_DeleteOnClose);
      views(*doc).addView(code, "Code");
      views(*doc).showView(code);
      score::test::settle();
      REQUIRE(bar.count() == 3);
      CHECK(bar.currentIndex() == 2);
      CHECK(views(*doc).currentView() == code);
      CHECK(views(*doc).mainViewMode() == 1);

      // The View menu brings the score back too, as a click does
      action<Actions::NodesView>(ctx).trigger();
      score::test::settle();
      CHECK(views(*doc).currentView() == views(*doc).mainView());
      CHECK(p.isNodal());
      views(*doc).showView(code);
      score::test::settle();
      REQUIRE(views(*doc).currentView() == code);

      // Back to the score in the mode picked, not the one it was in
      click(bar, 0);
      CHECK(views(*doc).currentView() == views(*doc).mainView());
      CHECK(!p.isNodal());
      CHECK(bar.currentIndex() == 0);

      // Closing the view shown brings the score back as it was
      views(*doc).showView(code);
      score::test::settle();
      bar.tabCloseRequested(2);
      score::test::settle();
      CHECK(!code);
      CHECK(bar.count() == 2);
      CHECK(views(*doc).currentView() == views(*doc).mainView());
      CHECK(bar.currentIndex() == 0);
      CHECK(!p.isNodal());
    }
  });
}

TEST_CASE("Each document keeps its own view", "[integration][gui][views]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto a = score::test::new_document(ctx);
    auto b = score::test::new_document(ctx);
    REQUIRE(a);
    REQUIRE(b);
    show(*b);

    ctx.docManager.setCurrentDocument(ctx, a);
    score::test::settle();
    action<Actions::NodesView>(ctx).trigger();
    score::test::settle();
    CHECK(presenter(*a).isNodal());
    CHECK(!presenter(*b).isNodal());
    CHECK(selector(*a).currentIndex() == 1);
    CHECK(selector(*b).currentIndex() == 0);

    // The View menu follows the current document
    ctx.docManager.setCurrentDocument(ctx, b);
    score::test::settle();
    CHECK(action<Actions::TimelineView>(ctx).isChecked());
    click(selector(*b), 1);
    click(selector(*b), 0);
    CHECK(presenter(*a).isNodal());
    CHECK(!presenter(*b).isNodal());

    ctx.docManager.setCurrentDocument(ctx, a);
    score::test::settle();
    CHECK(action<Actions::NodesView>(ctx).isChecked());
  });
}

TEST_CASE(
    "An interval opens in time when something in it is, as nodes otherwise, and then as "
    "it was left",
    "[integration][gui][views]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    show(*doc);
    auto& p = presenter(*doc);
    auto& root = p.displayedInterval();
    auto& scenar = score::test::base_scenario(*doc);
    // An automation, and a filter of values
    const UuidKey<Process::ProcessModel> automation{
        "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"};
    const UuidKey<Process::ProcessModel> filter{"ae84e8b6-74ff-4259-aeeb-305d95cdfcab"};
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(filter))
      SKIP("not built");
    const auto box = [&](std::initializer_list<UuidKey<Process::ProcessModel>> keys) -> auto& {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.2);
      auto& itv
          = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(8000), 0.2});
      for(const auto& key : keys)
        REQUIRE(m.createProcessInNewSlot(itv, key, {}));
      m.commit();
      return itv;
    };
    const auto opens = [&](Scenario::IntervalModel& itv) {
      p.setDisplayedInterval(&itv);
      score::test::settle();
      const bool res = p.isNodal();
      p.setDisplayedInterval(&root);
      score::test::settle();
      return res;
    };
    auto& inTime = box({automation});
    auto& both = box({filter, automation});
    auto& effects = box({filter});
    CHECK(!opens(inTime));
    CHECK(!opens(both));
    CHECK(opens(effects));
    CHECK(!opens(root));

    // Opened, it is not decided yet
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      REQUIRE(m.createProcessInNewSlot(effects, automation, {}));
      m.commit();
    }
    CHECK(!opens(effects));

    // Chosen, it is
    p.setDisplayedInterval(&inTime);
    p.setNodalMode(true);
    score::test::settle();
    p.setDisplayedInterval(&root);
    CHECK(opens(inTime));
    p.setDisplayedInterval(&inTime);
    p.setNodalMode(false);
    score::test::settle();
    p.setDisplayedInterval(&root);
    CHECK(!opens(inTime));
  });
}
