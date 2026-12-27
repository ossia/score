// The rows of the Objects panel are the processes that they show.
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Merge/MergeEvents.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMimeData>
#include <QTimer>
#include <QTreeView>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace
{
using Processes = std::vector<const Process::ProcessModel*>;

QTreeView& objectsOf(const score::GUIApplicationContext& ctx)
{
  for(auto& panel : ctx.panels())
    if(panel.defaultPanelStatus().prettyName == QObject::tr("Objects"))
      if(auto tree = panel.widget()->findChild<QTreeView*>())
        return *tree;
  FAIL("no Objects panel");
  std::abort();
}

Process::ProcessModel* processOf(const QModelIndex& index)
{
  return qobject_cast<Process::ProcessModel*>(
      static_cast<QObject*>(index.internalPointer()));
}

//! The rows with a process, as the view has them
std::vector<QModelIndex> rowsOf(const QTreeView& tree)
{
  std::vector<QModelIndex> rows;
  for(auto idx = tree.model()->index(0, 0, {}); idx.isValid(); idx = tree.indexBelow(idx))
    if(processOf(idx))
      rows.push_back(idx);
  return rows;
}

template <typename Map>
Processes orderOf(const Map& map)
{
  Processes res;
  for(const auto& p : map)
    res.push_back(&p);
  return res;
}

//! The view paints what the model has at a row, and acts on what it keeps for it.
void checkRows(const QTreeView& tree, const Processes& expected)
{
  const auto rows = rowsOf(tree);
  REQUIRE(rows.size() == expected.size());
  for(std::size_t i = 0; i < rows.size(); i++)
  {
    INFO("row " << i);
    CHECK(processOf(rows[i]) == expected[i]);
    const auto painted = tree.model()->index(rows[i].row(), 0, rows[i].parent());
    CHECK(processOf(painted) == expected[i]);
    // Where a click finds it
    CHECK(processOf(tree.indexAt(tree.visualRect(rows[i]).center())) == expected[i]);
  }
}

//! Uses the menu of a row
void withMenu(QTreeView& tree, const QModelIndex& row, const std::function<void(QMenu&)>& use)
{
  int menus = 0;
  QTimer closer;
  QObject::connect(&closer, &QTimer::timeout, &tree, [&] {
    if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
    {
      menus++;
      closer.stop();
      use(*menu);
      menu->close();
    }
  });
  closer.start(1);
  const auto pos = tree.visualRect(row).center();
  QContextMenuEvent ev{
      QContextMenuEvent::Mouse, pos, tree.viewport()->mapToGlobal(pos)};
  QApplication::sendEvent(tree.viewport(), &ev);
  score::test::settle();
  CHECK(menus == 1);
}

void choose(QMenu& menu, const QString& text)
{
  for(auto* action : menu.actions())
    if(action->text() == text)
      return action->trigger();
  FAIL_CHECK("no action " << text.toStdString());
}

//! Calls f with the processes of an interval, then of a state, once three are in the
//! panel. move puts a process before another one, or at the end.
template <typename F>
void withOwners(F f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::settle();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto& scenario = score::test::base_scenario(*doc);
    const auto key = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
    auto& tree = objectsOf(ctx);

    SECTION("in an interval")
    {
      auto& interval = score::test::base_interval(*doc);
      while(interval.processes.size() < 3)
        disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
            interval, key, QString{}, QPointF{});
      doc->context().selectionStack.pushNewSelection({&interval});
      score::test::settle();
      f(*doc, tree, interval.processes, [&](const auto* next, const auto& moved) {
        disp.submit<Scenario::Command::PutProcessBefore>(
            interval, next ? std::optional{next->id()} : std::nullopt, moved.id());
      });
    }

    SECTION("in a state")
    {
      auto& state = scenario.state(scenario.startEvent().states().front());
      while(state.stateProcesses.size() < 3)
        disp.submit<Scenario::Command::AddStateProcessToState>(state, key);
      doc->context().selectionStack.pushNewSelection({&state});
      score::test::settle();
      f(*doc, tree, state.stateProcesses, [&](const auto* next, const auto& moved) {
        disp.submit<Scenario::Command::PutStateProcessBefore>(
            state, next ? std::optional{next->id()} : std::nullopt, moved.id());
      });
    }
  });
}
}

TEST_CASE("The Objects panel follows the order of the processes", "[integration][objects][gui]")
{
  withOwners([](score::Document& doc, QTreeView& tree, auto& processes, const auto& move) {
    auto& stack = doc.commandStack();
    const auto before = orderOf(processes);
    REQUIRE(before.size() == 3);
    const auto a = before[0], b = before[1], c = before[2];
    checkRows(tree, before);

    move(a, *b);
    checkRows(tree, {b, a, c});
    stack.undo();
    checkRows(tree, before);
    stack.redo();
    checkRows(tree, {b, a, c});
    stack.undo();

    move(static_cast<decltype(a)>(nullptr), *a);
    checkRows(tree, {b, c, a});
    stack.undo();
    checkRows(tree, before);
  });
}

TEST_CASE(
    "The Objects panel keeps what is selected and folded when the order changes",
    "[integration][objects][gui]")
{
  withOwners([](score::Document& doc, QTreeView& tree, auto& processes, const auto& move) {
    auto& stack = doc.commandStack();
    auto& selection = doc.context().selectionStack;
    const auto before = orderOf(processes);
    REQUIRE(before.size() == 3);

    const auto isSelected = [&] {
      const auto current = selection.currentSelection();
      return current.size() == 1 && current.contains(before[1]);
    };
    tree.setCurrentIndex(rowsOf(tree)[1]);
    score::test::settle();
    REQUIRE(isSelected());

    // Showing the time sync of a state instead of the state loses the current row
    const bool hasCurrent = tree.currentIndex().isValid();
    const auto checkSelected = [&] {
      CHECK(isSelected());
      const auto rows = tree.selectionModel()->selectedRows();
      REQUIRE(rows.size() == 1);
      CHECK(processOf(rows[0]) == before[1]);
      if(hasCurrent)
        CHECK(processOf(tree.currentIndex()) == before[1]);
    };
    checkSelected();
    move(before[0], *before[1]);
    checkSelected();
    stack.undo();
    checkSelected();
    stack.redo();
    checkSelected();

    const auto owner = [&] { return rowsOf(tree)[0].parent(); };
    CHECK(tree.isExpanded(owner()));
    const QPersistentModelIndex folded = owner();
    const auto object = folded.internalPointer();
    tree.collapse(folded);
    CHECK(rowsOf(tree).empty());
    stack.undo();
    score::test::settle();
    CHECK(rowsOf(tree).empty());

    // Unfolded again, it stays so
    for(auto idx = tree.model()->index(0, 0, {}); idx.isValid(); idx = tree.indexBelow(idx))
      if(idx.internalPointer() == object)
      {
        tree.expand(idx);
        break;
      }
    checkRows(tree, before);
    stack.redo();
    score::test::settle();
    checkRows(tree, {before[1], before[0], before[2]});
  });
}

TEST_CASE(
    "The menu of the Objects panel removes the process of its row",
    "[integration][objects][menus][gui]")
{
  if(!score::test::popups_open_on_synthesized_input())
    SKIP("this platform opens no popup for synthesized input");
  withOwners([](score::Document& doc, QTreeView& tree, auto& processes, const auto& move) {
    auto& stack = doc.commandStack();
    const auto before = orderOf(processes);
    REQUIRE(before.size() == 3);
    const auto a = before[0], b = before[1], c = before[2];
    move(a, *b);
    stack.undo();
    stack.redo();
    stack.undo();

    const auto owner = dynamic_cast<IdentifiedObjectAbstract*>(
        static_cast<QObject*>(rowsOf(tree)[0].parent().internalPointer()));
    REQUIRE(owner);
    withMenu(tree, rowsOf(tree)[0], [](QMenu& menu) { choose(menu, "Remove"); });
    CHECK(orderOf(processes) == Processes{b, c});
    // A scenario that is destroyed clears the selection
    doc.context().selectionStack.pushNewSelection({owner});
    score::test::settle();
    checkRows(tree, {b, c});

    // The process of the menu is removed while the menu is open
    const auto index = stack.currentIndex();
    withMenu(tree, rowsOf(tree)[1], [&](QMenu& menu) {
      while(stack.canUndo())
        stack.undo();
      choose(menu, "Remove");
    });
    CHECK(stack.currentIndex() < index);
    CHECK(!stack.canUndo());
    CHECK(stack.canRedo());
  });
}

TEST_CASE(
    "A process is dropped before the first one in the Objects panel",
    "[integration][objects][drop][gui]")
{
  withOwners([](score::Document& doc, QTreeView& tree, auto& processes, const auto&) {
    auto& stack = doc.commandStack();
    const auto before = orderOf(processes);
    REQUIRE(before.size() == 3);
    const auto a = before[0], b = before[1], c = before[2];
    auto& model = *tree.model();
    const auto rows = rowsOf(tree);
    const std::unique_ptr<QMimeData> mime{model.mimeData({rows[2]})};
    REQUIRE(mime);

    const auto owner = rows[0].parent();
    CHECK(!model.canDropMimeData(mime.get(), Qt::MoveAction, -1, -1, owner));
    REQUIRE(model.canDropMimeData(mime.get(), Qt::MoveAction, 0, 0, owner));
    REQUIRE(model.dropMimeData(mime.get(), Qt::MoveAction, 0, 0, owner));
    checkRows(tree, {c, a, b});
    stack.undo();
    checkRows(tree, before);

    // Before itself
    const std::unique_ptr<QMimeData> first{model.mimeData({rowsOf(tree)[0]})};
    REQUIRE(first);
    CHECK(!model.canDropMimeData(
        first.get(), Qt::MoveAction, 0, 0, rowsOf(tree)[0].parent()));
  });
}

TEST_CASE("The Objects panel shows merged objects once", "[integration][objects][gui]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto& scenario = score::test::base_scenario(*doc);
    auto& tree = objectsOf(ctx);

    // Two events on a sync, and one on another
    const auto create = [&](int seconds, double y) {
      auto* cmd = new Scenario::Command::CreateTimeSync_Event_State{
          scenario, TimeVal::fromMsecs(1000 * seconds), y};
      const auto id = cmd->createdEvent();
      disp.submit(cmd);
      return id;
    };
    const auto first = create(1, 0.2);
    disp.submit(new Scenario::Command::CreateEvent_State{
        scenario, scenario.events.at(first).timeSync(), 0.4});
    const auto other = create(3, 0.8);
    auto& state = scenario.state(scenario.events.at(other).states().front());

    // The other one selected by its event, then by its state
    for(const bool byState : {false, true})
    {
      INFO(byState);
      Selection sel{&scenario.events.at(first)};
      if(byState)
        sel.append(&state);
      else
        sel.append(&scenario.events.at(other));
      doc->context().selectionStack.pushNewSelection(sel);
      score::test::settle();
      disp.submit(new Scenario::Command::MergeEvents{scenario, first, other});
      score::test::settle();

      std::vector<const void*> rows;
      for(auto idx = tree.model()->index(0, 0, {}); idx.isValid() && rows.size() < 20;
          idx = tree.indexBelow(idx))
        rows.push_back(idx.internalPointer());
      // The sync, its two events and the three states
      CHECK(rows.size() == 6);
      CHECK(std::ranges::count(rows, static_cast<const void*>(&state)) == 1);
      doc->commandStack().undo();
      score::test::settle();
    }
  });
}

TEST_CASE("The Objects panel shows the new name of an object", "[integration][objects][gui]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::settle();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto& scenario = score::test::base_scenario(*doc);
    auto& tree = objectsOf(ctx);
    const auto key = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();

    // The rows that are told to be painted again
    std::vector<const void*> changed;
    const auto con = QObject::connect(
        tree.model(), &QAbstractItemModel::dataChanged, tree.model(),
        [&](const QModelIndex& from, const QModelIndex& to) {
      for(int i = from.row(); i <= to.row(); i++)
        changed.push_back(from.siblingAtRow(i).internalPointer());
    });

    const auto rename = [&](auto& object, const QString& name) {
      INFO(name.toStdString());
      changed.clear();
      object.metadata().setName(name);
      score::test::settle();
      CHECK(changed == std::vector<const void*>{&object});
      QModelIndex row;
      for(auto idx = tree.model()->index(0, 0, {}); idx.isValid();
          idx = tree.indexBelow(idx))
        if(idx.internalPointer() == &object)
          row = idx;
      REQUIRE(row.isValid());
      CHECK(row.data().toString() == object.metadata().getName());
      CHECK(object.metadata().getName() == name);
    };

    auto& interval = score::test::base_interval(*doc);
    disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
        interval, key, QString{}, QPointF{});
    doc->context().selectionStack.pushNewSelection({&interval});
    score::test::settle();
    rename(interval, "NewInterval");
    for(auto& proc : interval.processes)
      rename(proc, QStringLiteral("NewProcess%1").arg(proc.id().val()));

    auto& event = scenario.startEvent();
    auto& sync = scenario.timeSyncs.at(event.timeSync());
    auto& state = scenario.state(event.states().front());
    sync.setActive(true);
    disp.submit<Scenario::Command::AddStateProcessToState>(state, key);
    doc->context().selectionStack.pushNewSelection({&state});
    score::test::settle();
    rename(sync, "NewSync");
    rename(event, "NewEvent");
    rename(state, "NewState");
    rename(*state.stateProcesses.begin(), "NewStateProcess");

    // Not shown anymore
    changed.clear();
    interval.metadata().setName("Other");
    CHECK(changed.empty());
    QObject::disconnect(con);
  });
}

TEST_CASE("The Objects panel scrolls to what is selected elsewhere", "[integration][objects][gui][selection]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& interval = score::test::base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    while(interval.processes.size() < 60)
      disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
          interval, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{},
          QPointF{});
    auto& tree = objectsOf(ctx);
    auto& stack = doc->context().selectionStack;
    // In the panel of the tests there is no room for one row
    tree.setFixedSize(300, 200);
    stack.pushNewSelection({&interval});
    score::test::settle();
    const auto processes = orderOf(interval.processes);
    for(const auto p : {processes.back(), processes.front(), processes[40]})
    {
      stack.pushNewSelection({const_cast<Process::ProcessModel*>(p)});
      score::test::settle();
      const auto rows = rowsOf(tree);
      const auto row = std::ranges::find(rows, p, &processOf);
      REQUIRE(row != rows.end());
      const auto view = tree.viewport()->rect();
      const auto place = tree.visualRect(*row);
      CAPTURE(view.width(), view.height(), place.x(), place.y(), place.width());
      REQUIRE(view.height() > place.height());
      CHECK(place.top() >= 0);
      CHECK(place.bottom() <= view.bottom());
    }
  });
}
