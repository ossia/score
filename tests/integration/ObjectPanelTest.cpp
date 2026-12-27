// The rows of the Objects panel are the processes that they show.
#include <Process/ProcessList.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/Event/SplitEvent.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/Scenario/Merge/MergeEvents.hpp>
#include <Scenario/Commands/Scenario/Merge/MergeTimeSyncs.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Commands/TimeSync/SplitTimeSync.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/ObjectTree/ObjectItemModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsView>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QTimer>
#include <QToolButton>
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
#include <set>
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

namespace
{
//! Whether the rows are a tree: each object once, under the parent that it names.
//! It ends whatever the model says.
bool isTree(const QAbstractItemModel& model)
{
  std::set<const void*> seen;
  const std::function<bool(const QModelIndex&)> check = [&](const QModelIndex& parent) {
    for(int i = 0, n = model.rowCount(parent); i < n; i++)
    {
      const auto idx = model.index(i, 0, parent);
      if(!idx.isValid() || idx.row() != i || idx.parent() != parent
         || !seen.insert(idx.internalPointer()).second || !check(idx))
        return false;
    }
    return true;
  };
  return check({});
}

using Objects = QList<const IdentifiedObjectAbstract*>;

//! The rows, each with the one it is under
std::vector<std::pair<const void*, const void*>> rowsIn(const QAbstractItemModel& model)
{
  std::vector<std::pair<const void*, const void*>> res;
  const std::function<void(const QModelIndex&)> add = [&](const QModelIndex& parent) {
    for(int i = 0, n = model.rowCount(parent); i < n && res.size() < 1000; i++)
    {
      const auto idx = model.index(i, 0, parent);
      res.emplace_back(idx.internalPointer(), parent.internalPointer());
      add(idx);
    }
  };
  add({});
  return res;
}

//! Whether every row has an object: one that was deleted has no text
bool isAlive(const QAbstractItemModel& model, const QModelIndex& parent = {})
{
  for(int i = 0, n = model.rowCount(parent); i < n; i++)
    if(const auto idx = model.index(i, 0, parent);
       !idx.data().isValid() || !isAlive(model, idx))
      return false;
  return true;
}

//! Whether a model that followed a selection shows what one made now does
bool isUpToDate(
    const QAbstractItemModel& model, const Objects& selected,
    const score::DocumentContext& ctx)
{
  Scenario::ObjectItemModel fresh{ctx, nullptr};
  fresh.setSelected(selected);
  return rowsIn(model) == rowsIn(fresh);
}

//! Syncs with several events, events with several states, some of them linked
struct Syncs
{
  score::Document& doc;
  Scenario::ProcessModel& scenario = score::test::base_scenario(doc);
  CommandDispatcher<> disp{doc.context().commandStack};
  using EventId = Id<Scenario::EventModel>;
  using StateId = Id<Scenario::StateModel>;

  EventId sync(int seconds, double y)
  {
    auto* cmd = new Scenario::Command::CreateTimeSync_Event_State{
        scenario, TimeVal::fromMsecs(1000 * seconds), y};
    const auto id = cmd->createdEvent();
    disp.submit(cmd);
    return id;
  }
  EventId event(const EventId& beside, double y)
  {
    auto* cmd = new Scenario::Command::CreateEvent_State{
        scenario, scenario.events.at(beside).timeSync(), y};
    const auto id = cmd->createdEvent();
    disp.submit(cmd);
    return id;
  }
  void state(const EventId& ev, double y)
  {
    disp.submit(new Scenario::Command::CreateState{scenario, ev, y});
  }
  void link(const StateId& from, const StateId& to)
  {
    disp.submit(new Scenario::Command::CreateInterval{scenario, from, to});
  }
  StateId stateOf(const EventId& ev, int i) const
  {
    return scenario.events.at(ev).states()[i];
  }
  Scenario::TimeSyncModel& syncOf(const EventId& ev) const
  {
    return scenario.timeSyncs.at(scenario.events.at(ev).timeSync());
  }

  // a (3 states) and b on a sync, c and d (2 states) on another, e (2 states) and f alone
  EventId a = sync(1, 0.1), b = event(a, 0.4);
  EventId c = sync(3, 0.1), d = event(c, 0.4);
  EventId e = sync(5, 0.6), f = sync(7, 0.8);

  explicit Syncs(score::Document& d_)
      : doc{d_}
  {
    state(a, 0.2);
    state(a, 0.3);
    state(d, 0.5);
    state(e, 0.7);
    link(stateOf(a, 1), stateOf(c, 0));
    link(stateOf(d, 0), stateOf(e, 0));
  }

  QList<const IdentifiedObjectAbstract*> all() const
  {
    QList<const IdentifiedObjectAbstract*> res{
        &syncOf(a), &syncOf(c), &scenario.events.at(e),
        &scenario.states.at(stateOf(f, 0))};
    for(auto& itv : scenario.intervals)
      res.push_back(&itv);
    return res;
  }

  //! Every kind of selection
  std::vector<Objects> selections() const
  {
    const auto event = [this](const EventId& id) { return &scenario.events.at(id); };
    const auto state = [this](const EventId& id, int i) {
      return &scenario.states.at(stateOf(id, i));
    };
    std::vector<Objects> res{
        all(),
        {&syncOf(a)},
        {&syncOf(c), &syncOf(f)},
        {event(a)},
        {event(b), event(d)},
        {event(e)},
        {event(f)},
        {state(a, 0)},
        {state(a, 2), state(d, 1)},
        {state(b, 0)},
        {state(e, 1), state(f, 0)},
        {state(f, 0), event(f), &syncOf(f)},
        {&*scenario.intervals.begin()},
        {&*scenario.intervals.begin(), state(e, 0), &syncOf(c)}};
    const auto& itv = score::test::base_interval(doc);
    res.push_back({&itv});
    res.push_back({&*itv.processes.begin(), state(a, 1)});
    return res;
  }

  //! Everything that takes children from an object to give them to another one
  std::vector<std::pair<const char*, std::function<score::Command*()>>> commands()
  {
    using namespace Scenario::Command;
    const auto remove = [this](const auto&... objects) {
      Selection sel;
      (sel.append(&objects), ...);
      return new RemoveSelection{scenario, sel};
    };
    return {
        {"split the first state",
         [=, this] { return new SplitEvent{scenario, a, {stateOf(a, 0)}}; }},
        {"split the middle state",
         [=, this] { return new SplitEvent{scenario, a, {stateOf(a, 1)}}; }},
        {"split the last states",
         [=, this] { return new SplitEvent{scenario, a, {stateOf(a, 1), stateOf(a, 2)}}; }},
        {"split the whole event",
         [=, this] { return new SplitWholeEvent{scenario.events.at(a)}; }},
        {"desynchronize the first event",
         [=, this] { return new SplitTimeSync{syncOf(a), {a}}; }},
        {"desynchronize the last event",
         [=, this] { return new SplitTimeSync{syncOf(c), {d}}; }},
        {"desynchronize all", [=, this] { return new SplitWholeSync{syncOf(c)}; }},
        {"merge events of one sync", [=, this] { return new MergeEvents{scenario, a, b}; }},
        {"merge them the other way", [=, this] { return new MergeEvents{scenario, b, a}; }},
        {"merge events of two syncs", [=, this] { return new MergeEvents{scenario, b, f}; }},
        {"merge syncs",
         [=, this] { return new MergeTimeSyncs{scenario, syncOf(f).id(), syncOf(e).id()}; }},
        {"merge syncs of several events",
         [=, this] { return new MergeTimeSyncs{scenario, syncOf(f).id(), syncOf(c).id()}; }},
        {"remove the first state",
         [=, this] { return remove(scenario.states.at(stateOf(a, 0))); }},
        {"remove all the states of an event",
         [=, this] { return remove(scenario.states.at(stateOf(b, 0))); }},
        {"remove all the states of two events",
         [=, this] {
      return remove(
          scenario.states.at(stateOf(d, 0)), scenario.states.at(stateOf(d, 1)),
          scenario.states.at(stateOf(f, 0)));
    }},
        {"remove everything",
         [=, this] {
      Selection sel;
      for(auto* obj : all())
        sel.append(obj);
      return new RemoveSelection{scenario, sel};
    }},
        {"add a state", [=, this] { return new CreateState{scenario, b, 0.45}; }},
        {"add an event",
         [=, this] { return new CreateEvent_State{scenario, syncOf(e).id(), 0.9}; }},
        {"add a process",
         [=, this] {
      return new AddOnlyProcessToInterval{
          *scenario.intervals.begin(),
          Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{}, QPointF{}};
    }},
        {"add a process to a state",
         [=, this] {
      return new AddStateProcessToState{
          scenario.states.at(stateOf(a, 0)),
          Metadata<ConcreteKey_k, Scenario::ProcessModel>::get()};
    }},
        {"remove an event", [=, this] { return remove(scenario.events.at(a)); }},
        {"remove two events",
         [=, this] { return remove(scenario.events.at(a), scenario.events.at(d)); }},
        {"remove a sync", [=, this] { return remove(syncOf(c)); }},
        {"remove intervals", [=, this] {
      Selection sel;
      for(auto& itv : scenario.intervals)
        sel.append(&itv);
      return new RemoveSelection{scenario, sel};
    }}};
  }
};
}

TEST_CASE("The objects are a tree at every moment of a command", "[integration][objects][gui]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Syncs s{*doc};
    doc->context().selectionStack.pushNewSelection({});
    score::test::settle();
    auto& stack = doc->commandStack();

    // Without the panel first: it could follow wrong rows for ever
    bool broken = false;
    for(const auto& [name, make] : s.commands())
    {
      INFO(name);
      Scenario::ObjectItemModel model{doc->context(), nullptr};
      int resets = 0, wrong = 0;
      QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [&] {
        resets++;
        wrong += !isTree(model);
      });
      model.setSelected(s.all());
      std::vector<QPointer<const QObject>> selected;
      for(const auto* obj : s.all())
        selected.emplace_back(obj);
      const auto check = [&](const char* when) {
        INFO(when);
        score::test::settle();
        CHECK(wrong == 0);
        CHECK(isTree(model));
        broken |= wrong > 0 || !isTree(model);
        wrong = 0;
      };
      const auto rows = [&] {
        std::vector<const void*> res;
        const std::function<void(const QModelIndex&)> add = [&](const QModelIndex& p) {
          for(int i = 0, n = model.rowCount(p); i < n && res.size() < 100; i++)
          {
            const auto idx = model.index(i, 0, p);
            res.push_back(idx.internalPointer());
            add(idx);
          }
        };
        add({});
        return res.size();
      };
      const auto before = rows();
      check("before");
      s.disp.submit(make());
      check("done");
      stack.undo();
      check("undone");
      // Everything is there again, unless what was selected was removed: what an undo
      // puts back is another object, which is not selected
      const bool alive = std::ranges::none_of(selected, &QPointer<const QObject>::isNull);
      CHECK((alive || QString{name}.startsWith("remove")));
      if(alive)
        CHECK(rows() == before);
      stack.redo();
      check("redone");
      stack.undo();
      check("undone again");
    }
    REQUIRE_FALSE(broken);

    // Whatever is selected and is done, the rows are those of a model made afterwards
    for(const auto& [name, make] : s.commands())
    {
      INFO(name);
      struct Followed
      {
        Objects selected() const
        {
          Objects res;
          for(const auto& obj : objects)
            if(obj)
              res.push_back(obj);
          return res;
        }
        std::vector<QPointer<const IdentifiedObjectAbstract>> objects;
        std::unique_ptr<Scenario::ObjectItemModel> model;
      };
      std::vector<Followed> all;
      for(const auto& selected : s.selections())
      {
        auto& f = all.emplace_back();
        f.objects.assign(selected.begin(), selected.end());
        f.model = std::make_unique<Scenario::ObjectItemModel>(doc->context(), nullptr);
        f.model->setSelected(selected);
      }
      const auto check = [&](const char* when) {
        INFO(when);
        for(std::size_t i = 0; i < all.size(); i++)
        {
          INFO("selection " << i);
          CHECK(isAlive(*all[i].model));
        }
        score::test::settle();
        for(std::size_t i = 0; i < all.size(); i++)
        {
          INFO("selection " << i);
          CHECK(isTree(*all[i].model));
          CHECK(isUpToDate(*all[i].model, all[i].selected(), doc->context()));
        }
      };
      s.disp.submit(make());
      check("done");
      for(int i = 0; i < 2; i++)
      {
        stack.undo();
        check("undone");
        stack.redo();
        check("redone");
      }
      stack.undo();
      check("undone");
    }

    // An event and its state have the same rows whichever comes first, which depends
    // on where they are in memory
    for(int i = 0; i < 12; i++)
    {
      const auto id = s.sync(20 + i, 0.5);
      const IdentifiedObjectAbstract* event = &s.scenario.events.at(id);
      const IdentifiedObjectAbstract* state = &s.scenario.states.at(s.stateOf(id, 0));
      Scenario::ObjectItemModel model{doc->context(), nullptr};
      model.setSelected(i % 2 ? QList{state, event} : QList{event, state});
      CHECK(isTree(model));
      REQUIRE(model.rowCount({}) == 1);
      const auto top = model.index(0, 0, {});
      CHECK(top.internalPointer() == event);
      REQUIRE(model.rowCount(top) == 1);
      CHECK(model.index(0, 0, top).internalPointer() == state);
    }
    for(int i = 0; i < 12; i++)
      stack.undo();

    // Then with it, and several objects selected
    auto& tree = objectsOf(ctx);
    for(const auto& [name, make] : s.commands())
    {
      INFO(name);
      Selection sel;
      for(auto* obj : s.all())
        sel.append(obj);
      sel.append(&s.scenario.states.at(s.stateOf(s.a, 1)));
      doc->context().selectionStack.pushNewSelection(sel);
      score::test::settle();
      REQUIRE(tree.model()->rowCount() > 3);
      s.disp.submit(make());
      for(int i = 0; i < 2; i++)
      {
        score::test::settle();
        CHECK(isTree(*tree.model()));
        stack.undo();
        score::test::settle();
        CHECK(isTree(*tree.model()));
        if(i == 0)
          stack.redo();
      }
    }

    // Two states, each under its sync: synchronized, the one that stays is still
    // unfolded, and the states highlighted
    {
      auto& kept = s.syncOf(s.e);
      kept.setActive(true);
      s.syncOf(s.f).setActive(true);
      auto& state = s.scenario.states.at(s.stateOf(s.e, 0));
      doc->context().selectionStack.pushNewSelection(
          {&state, &s.scenario.states.at(s.stateOf(s.f, 0))});
      score::test::settle();
      REQUIRE(tree.model()->rowCount() == 2);
      s.disp.submit(new Scenario::Command::MergeTimeSyncs{
          s.scenario, s.syncOf(s.f).id(), kept.id()});
      score::test::settle();
      REQUIRE(tree.model()->rowCount() == 1);
      const auto row = tree.model()->index(0, 0, {});
      REQUIRE(row.internalPointer() == &kept);
      CHECK(tree.isExpanded(row));
      const auto rows = tree.selectionModel()->selectedRows();
      CHECK(rows.size() == 2);
      CHECK(ossia::any_of(
          rows, [&](const QModelIndex& idx) { return idx.internalPointer() == &state; }));
      stack.undo();
      score::test::settle();
      kept.setActive(false);
      s.syncOf(s.f).setActive(false);
    }

    // "Desynchronize" in the inspector of a state: an event of several states is split,
    // then its sync; one of several events only leaves its sync; else both are created
    std::vector<Id<Scenario::StateModel>> states;
    for(const auto& ev : {s.a, s.b, s.d, s.e, s.f})
      for(const auto& id : s.scenario.events.at(ev).states())
        states.push_back(id);
    for(const auto& id : states)
    {
      INFO("state " << id.val());
      doc->context().selectionStack.pushNewSelection({&s.scenario.states.at(id)});
      score::test::settle(5);
      QToolButton* button{};
      for(auto* b : ctx.mainWindow->findChildren<QToolButton*>())
        if(b->toolTip().startsWith("Desynchronize"))
          button = b;
      REQUIRE(button);
      const auto steps = stack.currentIndex();
      button->click();
      CHECK(stack.currentIndex() == steps + 1);
      for(int i = 0; i < 2; i++)
      {
        score::test::settle();
        CHECK(isTree(*tree.model()));
        stack.undo();
        score::test::settle();
        CHECK(isTree(*tree.model()));
        if(i == 0)
          stack.redo();
      }
    }

    // What is pasted, duplicated or put in another scenario
    ctx.mainWindow->show();
    auto& canvas
        = static_cast<Scenario::ScenarioDocumentView&>(doc->view()->viewDelegate()).view();
    Selection everything;
    for(auto* obj : s.all())
      everything.append(obj);
    const Selection link{&*s.scenario.intervals.begin()};
    const auto trigger = [&]<typename Action>(const char* name, const Selection& sel) {
      INFO(name);
      doc->context().selectionStack.pushNewSelection(sel);
      score::test::settle();
      auto& action = *ctx.actions.action<Action>().action();
      // These act on the scenario that has the focus
      score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc)
          ->focusFrontProcess();
      canvas.window()->activateWindow();
      canvas.setFocus();
      REQUIRE(score::test::wait_until([&] { return canvas.hasFocus(); }));
      const auto steps = stack.currentIndex();
      action.trigger();
      score::test::settle();
      CHECK(isTree(*tree.model()));
      CHECK(isUpToDate(
          *tree.model(), doc->context().selectionStack.currentSelection().toList(),
          doc->context()));
      return stack.currentIndex() - steps;
    };
    trigger.operator()<Actions::CopyContent>("copy", everything);
    const int pasted = trigger.operator()<Actions::PasteElementsAfter>("paste", everything);
    const int duplicated = trigger.operator()<Actions::Duplicate>("duplicate", link);
    const int encapsulated = trigger.operator()<Actions::Encapsulate>("encapsulate", link);
    CHECK(pasted == 1);
    CHECK(duplicated == 1);
    CHECK(encapsulated == 1);
    for(int i = pasted + duplicated + encapsulated; i > 0; i--)
    {
      stack.undo();
      score::test::settle();
      CHECK(isTree(*tree.model()));
      CHECK(isUpToDate(
          *tree.model(), doc->context().selectionStack.currentSelection().toList(),
          doc->context()));
    }
  });
}
