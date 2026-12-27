// The keys of the actions, pressed as the platform presses them: the widget
// that has the focus is asked first, and only what it does not take reaches the
// actions. No key is for two of them, and what types a text keeps its letters.

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Mapping/MappingModel.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessList.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentPresenter.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/CoreActions.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QVBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Process.hpp>

#include <algorithm>
#include <array>
#include <vector>

// What QTest::keyClick calls: the focused object may keep the key, else it is
// for the shortcuts. True when one of them took it.
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(
    QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
    const QString& text = QString(), bool autorep = false, ushort count = 1);

namespace
{
//! Whether an action took it; what none took goes to the focused widget
bool press(Qt::Key key, Qt::KeyboardModifiers mods, const QString& text)
{
  auto* focus = QApplication::focusWidget();
  REQUIRE(focus);
  if(qt_sendShortcutOverrideEvent(focus, 0, key, mods, text))
    return true;
  score::test::keyClick(*focus, key, mods, text);
  return false;
}

template <typename Action_T>
QAction& actionOf(const score::GUIApplicationContext& ctx)
{
  auto* act = ctx.actions.action<Action_T>().action();
  REQUIRE(act);
  return *act;
}

void focusOn(QWidget& w)
{
  w.window()->activateWindow();
  w.setFocus();
  REQUIRE(score::test::wait_until(
      [&] { return w.window()->isActiveWindow() && w.hasFocus(); }));
}

Scenario::IntervalModel& boxWithProcess(score::Document& doc)
{
  auto& itv = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc)
                  .baseInterval();
  REQUIRE(!itv.processes.empty());
  return itv;
}
}

TEST_CASE("No key is for two actions", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::test::new_document(ctx));
    score::test::settle();

    // Those of the main window, whether registered or not
    std::vector<QAction*> actions = [&] {
      const auto l = ctx.mainWindow->findChildren<QAction*>();
      return std::vector<QAction*>(l.begin(), l.end());
    }();
    for(const auto& [key, action] : ctx.actions.get())
      if(auto* act = action.action(); act && !ossia::contains(actions, act))
        actions.push_back(act);

    const auto check = [&](const QAction& mine) {
      INFO(mine.text().toStdString());
      REQUIRE(!mine.shortcuts().isEmpty());
      for(const auto* other : actions)
      {
        if(other == &mine)
          continue;
        for(const auto& key : mine.shortcuts())
        {
          INFO(other->text().toStdString() << " " << key.toString().toStdString());
          CHECK(!other->shortcuts().contains(key));
        }
      }
    };
    check(actionOf<Actions::OpenSettings>(ctx));
    check(*ctx.actions.get().at(score::ActionKey{"StartScreen"}).action());
    check(actionOf<Actions::MergeEvents>(ctx));
    check(actionOf<Actions::PasteElementsAfter>(ctx));
    check(actionOf<Actions::ToggleRacks>(ctx));

    // Those of the documentation
    const auto has = [](const QAction& a, const char* key) {
      INFO(a.text().toStdString());
      CHECK(a.shortcuts().contains(QKeySequence{QString::fromLatin1(key)}));
    };
    has(actionOf<Actions::OpenSettings>(ctx), "Ctrl+,");
    has(*ctx.actions.get().at(score::ActionKey{"StartScreen"}).action(), "Ctrl+Shift+N");
    has(actionOf<Actions::MergeEvents>(ctx), "Ctrl+J");
    has(actionOf<Actions::PasteElementsAfter>(ctx), "Ctrl+Shift+V");
    has(actionOf<Actions::ToggleRacks>(ctx), "H");

    // Decided: Ctrl+1 and Ctrl+2 are enough
    CHECK(actionOf<Actions::SwitchView>(ctx).shortcuts().isEmpty());
    // Ctrl+Alt+, types < on some keyboards, where AltGr is Ctrl+Alt
    CHECK(actionOf<Actions::OpenProjectSettings>(ctx).shortcuts().isEmpty());
  });
}

TEST_CASE("Merging events keeps the earliest", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    // In every order: which one is first in memory is not known
    std::array<int, 3> seconds{1, 2, 3};
    do
    {
      INFO(seconds[0] << " " << seconds[1] << " " << seconds[2]);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& scenario = score::test::base_scenario(*doc);
      Selection sel;
      Id<Scenario::EventModel> earliest;
      for(const int s : seconds)
      {
        auto* cmd = new Scenario::Command::CreateTimeSync_Event_State{
            scenario, TimeVal::fromMsecs(1000 * s), 0.2 * s};
        const auto id = cmd->createdEvent();
        CommandDispatcher<>{doc->context().commandStack}.submit(cmd);
        if(s == 1)
          earliest = id;
        sel.append(&scenario.events.at(id));
      }
      score::SelectionDispatcher{doc->context().selectionStack}.select(sel);
      score::test::settle();

      const auto events = scenario.events.size();
      const int steps = doc->commandStack().currentIndex();
      auto& merge = actionOf<Actions::MergeEvents>(ctx);
      REQUIRE(merge.isEnabled());
      merge.trigger();
      CHECK(doc->commandStack().currentIndex() == steps + 1);
      CHECK(scenario.events.size() == events - 2);
      REQUIRE(scenario.events.find(earliest) != scenario.events.end());
      CHECK(scenario.events.at(earliest).states().size() == 3);
      doc->commandStack().undo();
      CHECK(scenario.events.size() == events);
      CHECK(scenario.events.at(earliest).states().size() == 1);
    } while(std::ranges::next_permutation(seconds).found);
  });
}

TEST_CASE("Conditions of one sync are merged on it", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    // Which of the events of the sync are merged, and whether one of another sync is too
    for(const bool withOther : {false, true})
      for(const std::array<int, 2> merged : {std::array{0, 1}, {0, 2}, {1, 2}})
      {
        INFO(merged[0] << " " << merged[1] << " " << withOther);
        auto* doc = score::test::new_document(ctx);
        REQUIRE(doc);
        auto& scenario = score::test::base_scenario(*doc);
        auto& stack = doc->commandStack();
        CommandDispatcher<> disp{doc->context().commandStack};

        auto* create = new Scenario::Command::CreateTimeSync_Event_State{
            scenario, TimeVal::fromMsecs(1000), 0.2};
        std::vector<Id<Scenario::EventModel>> ids{create->createdEvent()};
        disp.submit(create);
        const auto syncId = scenario.events.at(ids[0]).timeSync();
        auto& sync = scenario.timeSyncs.at(syncId);
        for(const double y : {0.4, 0.6})
        {
          auto* more = new Scenario::Command::CreateEvent_State{scenario, syncId, y};
          ids.push_back(more->createdEvent());
          disp.submit(more);
        }
        for(std::size_t i = 0; i < ids.size(); i++)
        {
          auto condition = State::parseExpression(
              QStringLiteral("%score:/condition% > %1").arg(i));
          REQUIRE(condition);
          disp.submit(new Scenario::Command::SetCondition{
              scenario.events.at(ids[i]), *std::move(condition)});
        }
        auto* another = new Scenario::Command::CreateTimeSync_Event_State{
            scenario, TimeVal::fromMsecs(3000), 0.8};
        const auto otherId = another->createdEvent();
        disp.submit(another);

        struct Event
        {
          Id<Scenario::EventModel> id;
          Id<Scenario::TimeSyncModel> sync;
          TimeVal date;
          std::vector<Id<Scenario::StateModel>> states;
          State::Expression condition;
          bool operator==(const Event&) const = default;
        };
        const auto now = [&] {
          std::vector<Event> res;
          auto all = ids;
          all.push_back(otherId);
          for(const auto& id : all)
            if(const auto* ev = scenario.findEvent(id))
            {
              res.push_back(
                  {id, ev->timeSync(), ev->date(),
                   {ev->states().begin(), ev->states().end()}, ev->condition()});
              for(const auto& state : ev->states())
                CHECK(scenario.states.at(state).eventId() == id);
              CHECK(ossia::contains(scenario.timeSyncs.at(ev->timeSync()).events(), id));
            }
          return res;
        };
        const auto before = now();
        const auto order = sync.events();
        const auto syncs = scenario.timeSyncs.size();

        Selection sel;
        for(const int i : merged)
          sel.append(&scenario.events.at(ids[i]));
        if(withOther)
          sel.append(&scenario.events.at(otherId));
        score::SelectionDispatcher{doc->context().selectionStack}.select(sel);
        score::test::settle();

        const int steps = stack.currentIndex();
        auto& merge = actionOf<Actions::MergeEvents>(ctx);
        REQUIRE(merge.isEnabled());
        merge.trigger();
        score::test::settle();
        CHECK(stack.currentIndex() == steps + 1);

        const auto checkMerged = [&] {
          const auto after = now();
          REQUIRE(after.size() == (withOther ? 2 : 3));
          CHECK(&scenario.timeSyncs.at(syncId) == &sync);
          CHECK(sync.date() == TimeVal::fromMsecs(1000));
          CHECK(sync.events().size() == 2);
          CHECK(scenario.timeSyncs.size() == syncs - (withOther ? 1 : 0));
          std::size_t states{};
          for(const auto& ev : after)
          {
            if(withOther || ev.id != otherId)
              CHECK(ev.sync == syncId);
            states += ev.states.size();
            const auto was = ossia::find_if(
                before, [&](const Event& e) { return e.id == ev.id; });
            CHECK(ev.condition == was->condition);
          }
          CHECK(states == 4);
        };
        checkMerged();
        for(int i = 0; i < 2; i++)
        {
          stack.undo();
          score::test::settle();
          CHECK(now() == before);
          CHECK(scenario.timeSyncs.at(syncId).events() == order);
          CHECK(scenario.timeSyncs.size() == syncs);
          stack.redo();
          score::test::settle();
          checkMerged();
        }
      }
  });
}

TEST_CASE("Copied processes are pasted after what is selected", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    ctx.mainWindow->show();
    auto& dctx = doc->context();
    auto& stack = doc->commandStack();
    auto& scenario = score::test::base_scenario(*doc);

    const auto keyOf = [](const UuidKey<Process::ProcessModel>& key) {
      return QString::fromLatin1(score::uuids::toByteArray(key.impl()));
    };

    // Two processes with a cable between them
    auto& root = score::test::base_interval(*doc);
    auto* first = score::test::add_process(
        *doc, keyOf(Metadata<ConcreteKey_k, Automation::ProcessModel>::get()), {});
    auto* second = score::test::add_process(
        *doc, keyOf(Metadata<ConcreteKey_k, Mapping::ProcessModel>::get()), {});
    REQUIRE(first);
    REQUIRE(second);
    auto& cables = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    CommandDispatcher<>{dctx.commandStack}.submit(new Dataflow::CreateCable{
        cables, Id<Process::Cable>{1}, Process::CableType::ImmediateGlutton,
        *first->outlets()[0], *second->inlets()[0]});
    const auto length = std::max(first->duration(), second->duration());
    REQUIRE(length > TimeVal::zero());

    auto* dot = new Scenario::Command::CreateTimeSync_Event_State{
        scenario, TimeVal::fromMsecs(3000), 0.3};
    const auto state_id = dot->createdState();
    const auto event_id = dot->createdEvent();
    CommandDispatcher<>{dctx.commandStack}.submit(dot);
    auto& state = scenario.states.at(state_id);
    auto& event = scenario.events.at(event_id);
    auto& sync = scenario.timeSyncs.at(event.timeSync());

    score::SelectionDispatcher{dctx.selectionStack}.select(Selection{first, second});
    score::test::settle();
    JSONReader r;
    REQUIRE(Scenario::copySelectedProcesses(r, dctx));
    QApplication::clipboard()->setText(r.toString());

    auto* view = qobject_cast<Scenario::ScenarioDocumentView*>(
        &doc->view()->viewDelegate());
    REQUIRE(view);
    auto& paste = actionOf<Actions::PasteElementsAfter>(ctx);

    const auto selectInCanvas = [&](IdentifiedObjectAbstract& selected) {
      static_cast<Scenario::ScenarioDocumentPresenter&>(
          *doc->presenter()->presenterDelegate())
          .focusFrontProcess();
      score::SelectionDispatcher{dctx.selectionStack}.select(selected);
      score::test::settle();
      focusOn(view->view());
    };
    const auto check = [&](IdentifiedObjectAbstract& selected, bool fromState) {
      selectInCanvas(selected);
      const int steps = stack.currentIndex();
      const auto states = scenario.states.size();
      REQUIRE(scenario.intervals.empty());
      paste.trigger();
      score::test::settle();
      REQUIRE(stack.currentIndex() == steps + 1);
      REQUIRE(scenario.intervals.size() == 1);
      const auto& itv = *scenario.intervals.begin();
      CHECK(&Scenario::startTimeSync(itv, scenario) == &sync);
      CHECK((itv.startState() == state.id()) == fromState);
      CHECK(itv.duration.defaultDuration() == length);
      CHECK(itv.date() == sync.date());
      CHECK(itv.processes.size() == 2);
      CHECK(cables.cables.size() == 2);

      stack.undo();
      CHECK(scenario.intervals.empty());
      CHECK(scenario.states.size() == states);
      CHECK(cables.cables.size() == 1);
      stack.redo();
      CHECK(scenario.intervals.size() == 1);
      CHECK(cables.cables.size() == 2);
      stack.undo();
    };
    check(state, true);
    check(event, false);
    check(sync, false);

    // A second one after the same state: another start, at the same sync
    selectInCanvas(state);
    paste.trigger();
    selectInCanvas(state);
    paste.trigger();
    REQUIRE(scenario.intervals.size() == 2);
    for(const auto& itv : scenario.intervals)
      CHECK(&Scenario::startTimeSync(itv, scenario) == &sync);

    // Nothing to put after
    const int steps = stack.currentIndex();
    for(const char* nothing :
        {"", "{}", R"({"TimeNodes":[],"Comments":[]})", R"({"Processes":[],"Cables":[]})"})
    {
      QApplication::clipboard()->setText(nothing);
      paste.trigger();
    }
    CHECK(stack.currentIndex() == steps);
    CHECK(root.processes.size() >= 2);
  });
}

TEST_CASE("Without a document, the keys do nothing", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(!ctx.documents.currentDocument());
    // As on the start screen, where nothing disabled them yet
    actionOf<Actions::MergeEvents>(ctx).trigger();
    actionOf<Actions::ShowRacks>(ctx).trigger();
    actionOf<Actions::HideRacks>(ctx).trigger();
    actionOf<Actions::ToggleRacks>(ctx).trigger();
    actionOf<Actions::OpenProjectSettings>(ctx).trigger();
    actionOf<Actions::PasteElementsAfter>(ctx).trigger();

    // With one, merging needs something selected in it
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    doc->context().selectionStack.deselect();
    score::test::settle();
    CHECK(!actionOf<Actions::MergeEvents>(ctx).isEnabled());
  });
}

TEST_CASE(
    "H hides and shows the processes of the selected intervals, except where one types",
    "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& win = *ctx.mainWindow;
    win.show();
    score::test::settle();

    auto& itv = boxWithProcess(*doc);
    doc->context().selectionStack.pushNewSelection({&itv});
    score::test::settle();
    REQUIRE(actionOf<Actions::ToggleRacks>(ctx).isEnabled());

    // In the main window, where the shortcuts are
    auto* panel = new QWidget{&win};
    auto* lay = new QVBoxLayout{panel};
    auto* line = new QLineEdit;
    auto* code = new QPlainTextEdit;
    auto* number = new QSpinBox;
    auto* scene = new QGraphicsScene{panel};
    auto* view = new QGraphicsView{scene};
    auto* inScene = new QLineEdit;
    auto* text = scene->addText({});
    text->setTextInteractionFlags(Qt::TextEditorInteraction);
    auto* proxy = scene->addWidget(inScene);
    proxy->setPos(0, 50);
    auto* plain = new QWidget;
    plain->setFocusPolicy(Qt::StrongFocus);
    for(QWidget* w :
        std::initializer_list<QWidget*>{line, code, number, view, plain})
      lay->addWidget(w);
    panel->resize(300, 400);
    panel->show();

    int asked = 0;
    QObject::connect(
        &actionOf<Actions::ToggleRacks>(ctx), &QAction::triggered, panel,
        [&] { asked++; });

    const auto typeIn = [&] {
      CHECK(!press(Qt::Key_H, Qt::NoModifier, "h"));
      CHECK(!press(Qt::Key_H, Qt::ShiftModifier, "H"));
      score::test::settle();
      CHECK(asked == 0);
    };

    focusOn(*line);
    typeIn();
    CHECK(line->text() == "hH");

    focusOn(*code);
    typeIn();
    CHECK(code->toPlainText() == "hH");

    focusOn(*number);
    typeIn();

    focusOn(*view);
    scene->setFocusItem(text);
    typeIn();
    CHECK(text->toPlainText() == "hH");
    scene->setFocusItem(proxy);
    inScene->setFocus();
    typeIn();
    CHECK(inScene->text() == "hH");
    scene->clearFocus();

    // Elsewhere it is for the interval
    focusOn(*plain);
    itv.setSmallViewVisible(true);
    CHECK(press(Qt::Key_H, Qt::NoModifier, "h"));
    score::test::settle();
    CHECK(!itv.smallViewVisible());
    // Free: it isolates the selection in other software
    CHECK(!press(Qt::Key_H, Qt::ShiftModifier, "H"));
    score::test::settle();
    CHECK(!itv.smallViewVisible());
    CHECK(press(Qt::Key_H, Qt::NoModifier, "h"));
    score::test::settle();
    CHECK(itv.smallViewVisible());

    // Another window of the application, such as a video output, keeps it
    QWidget other;
    auto* inside = new QWidget{&other};
    inside->setFocusPolicy(Qt::StrongFocus);
    other.show();
    focusOn(*inside);
    CHECK(!press(Qt::Key_H, Qt::NoModifier, "h"));
    CHECK(itv.smallViewVisible());

    delete panel;
  });
}
