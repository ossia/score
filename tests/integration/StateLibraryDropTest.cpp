// What is dragged from a state of the timeline, dropped in the file view of the
// user library.

#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/ProcessMimeSerialization.hpp>

#include <Automation/AutomationModel.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>

#include <Library/LibraryInterface.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

#include <qpa/qwindowsysteminterface.h>

namespace
{
// Only the platform layer writes QGuiApplication::keyboardModifiers()
void holdCtrl(bool held)
{
  const auto mods = held ? Qt::ControlModifier : Qt::NoModifier;
  QWindowSystemInterface::handleKeyEvent(
      nullptr, held ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Control, mods);
  QWindowSystemInterface::flushWindowSystemEvents();
  REQUIRE(QGuiApplication::keyboardModifiers() == mods);
}

State::MessageList message(const QString& name, float value)
{
  return {{State::AddressAccessor{State::Address{"dev", {name}}}, value}};
}

Library::LibraryInterface&
libraryOf(const score::GUIApplicationContext& ctx, const QString& suffix)
{
  for(auto& iface : ctx.interfaces<Library::LibraryInterfaceList>())
    if(iface.acceptedFiles().contains(suffix))
      return iface;
  FAIL("no library for these files");
  std::terminate();
}

//! A folder of the user library, and what is dropped in it
struct Folder
{
  Library::LibraryInterface& library;
  QTemporaryDir dir;

  bool drop(const Scenario::StateModel& state, const score::DocumentContext& ctx)
  {
    JSONReader r;
    Scenario::copyDraggedState(r, state, ctx);
    QMimeData mime;
    mime.setData(score::mime::scenariodata(), r.toByteArray());
    return library.onDrop(mime, -1, -1, QDir{dir.path()});
  }

  //! Its only file, which is then removed
  std::pair<QString, QByteArray> take()
  {
    const auto files = QDir{dir.path()}.entryList(QDir::Files);
    REQUIRE(files.size() == 1);
    QFile f{dir.filePath(files[0])};
    REQUIRE(f.open(QIODevice::ReadOnly));
    auto data = f.readAll();
    f.close();
    REQUIRE(f.remove());
    return {files[0], data};
  }
};
}

TEST_CASE("A state dragged to the user library is saved, selected or not", "[library][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dc};
    auto& box = m.createBox(
        scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(2000), 0.2);
    m.commit();
    auto& start = Scenario::startState(box, scenario);
    auto& end = Scenario::endState(box, scenario);

    Library::LibraryInterface* library{};
    for(auto& iface : ctx.interfaces<Library::LibraryInterfaceList>())
      if(iface.acceptedFiles().contains("cues"))
        library = &iface;
    REQUIRE(library);

    QTemporaryDir dir;
    const auto drop = [&](const QByteArray& data) {
      QMimeData mime;
      mime.setData(score::mime::scenariodata(), data);
      return library->onDrop(mime, -1, -1, QDir{dir.path()});
    };
    const auto files = [&] { return QDir{dir.path()}.entryList(QDir::Files); };
    const auto dragged = [&](const Scenario::StateModel& state) {
      JSONReader r;
      Scenario::copyDraggedState(r, state, dc);
      return r.toByteArray();
    };
    auto& selection = dc.selectionStack;

    // Something else is selected, then nothing is
    for(const Selection& before : {Selection{&box}, Selection{}})
    {
      selection.pushNewSelection(before);
      CHECK(drop(dragged(start)));
      CHECK(selection.currentSelection().size() == 1);
      CHECK(start.selection.get());
    }
    CHECK(files().size() == 2);
    CHECK(files().filter(".cues").size() == 2);

    // Several states go together
    selection.pushNewSelection(Selection{&start, &end});
    CHECK(drop(dragged(start)));
    CHECK(files().filter(".scenario").size() == 1);

    // Processes, or nothing at all: not a file, and no crash
    for(const char* data :
        {R"({"Processes":[],"Cables":[]})", R"({"Intervals":[],"States":[]})",
         R"({"Intervals":1,"States":{}})", "[]", ""})
    {
      INFO(data);
      CHECK_FALSE(drop(data));
    }
    CHECK(files().size() == 3);
  });
}

TEST_CASE("The file of a dragged state has what the state has", "[library][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dc};
    auto& box = m.createBox(
        scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(2000), 0.2);
    auto& other = m.createBox(
        scenario, TimeVal::fromMsecs(4000), TimeVal::fromMsecs(5000), 0.6);
    m.commit();
    auto& start = Scenario::startState(box, scenario);
    auto& end = Scenario::endState(box, scenario);
    auto& elsewhere = Scenario::startState(other, scenario);

    CommandDispatcher<> disp{dc.commandStack};
    disp.submit(new Scenario::Command::AddMessagesToState{start, message("a", 0.25f)});
    disp.submit(new Scenario::Command::AddMessagesToState{end, message("b", 0.5f)});

    Folder folder{libraryOf(ctx, "cues"), {}};
    auto& selection = dc.selectionStack;

    // With Ctrl held, and another state or a box selected: only the dragged one
    for(const Selection& before : {Selection{&elsewhere}, Selection{&other}, Selection{}})
    {
      selection.pushNewSelection(before);
      holdCtrl(true);
      const bool ok = folder.drop(start, dc);
      holdCtrl(false);
      CHECK(ok);
      const auto [name, data] = folder.take();
      CHECK(name.endsWith(".cues"));
      CHECK(fromJson<State::MessageList>(data) == message("a", 0.25f));
    }

    // Both states of the selection, each with its message
    const auto pasted = [&](const QByteArray& data) {
      const auto ids = scenario.states.map().as_vec();
      Scenario::Command::Macro paste{
          new Scenario::Command::AddProcessInNewBoxMacro, dc};
      paste.pasteElements(
          scenario, readJson(data), Scenario::Point{TimeVal::fromMsecs(8000), 0.5});
      paste.commit();
      std::vector<const Scenario::StateModel*> added;
      for(auto& st : scenario.states)
        if(!ossia::contains(ids, &st))
          added.push_back(&st);
      return added;
    };
    {
      selection.pushNewSelection(Selection{&start, &end});
      CHECK(folder.drop(start, dc));
      const auto [name, data] = folder.take();
      CHECK(name.endsWith(".scenario"));
      const auto states = pasted(data);
      REQUIRE(states.size() == 2);
      State::MessageList all;
      for(auto* st : states)
        ossia::insert_at_end(all, Process::flatten(st->messages().rootNode()));
      CHECK(all.size() == 2);
      CHECK(ossia::contains(all, message("a", 0.25f)[0]));
      CHECK(ossia::contains(all, message("b", 0.5f)[0]));
      doc->commandStack().undo();
    }

    // A state with a process keeps it
    disp.submit(new Scenario::Command::AddStateProcessToState{
        start, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), QString{}});
    REQUIRE(start.stateProcesses.size() == 1);
    {
      selection.pushNewSelection({});
      CHECK(folder.drop(start, dc));
      const auto [name, data] = folder.take();
      CHECK(name.endsWith(".scenario"));
      const auto states = pasted(data);
      REQUIRE(states.size() == 1);
      REQUIRE(states[0]->stateProcesses.size() == 1);
      CHECK(qobject_cast<const Automation::ProcessModel*>(
          &*states[0]->stateProcesses.begin()));
      CHECK(
          Process::flatten(states[0]->messages().rootNode()) == message("a", 0.25f));
      doc->commandStack().undo();
    }
  });
}

TEST_CASE("A drop that cannot be written is not accepted", "[library][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    Folder folder{libraryOf(ctx, "cues"), {}};
    auto& library = folder.library;
    const QDir missing{folder.dir.filePath("missing")};

    // A cue, a scenario, messages
    auto& state = *scenario.states.begin();
    JSONReader r;
    Scenario::copyDraggedState(r, state, doc->context());
    QMimeData cue;
    cue.setData(score::mime::scenariodata(), r.toByteArray());
    CHECK(library.onDrop(cue, -1, -1, QDir{folder.dir.path()}));
    CHECK_FALSE(library.onDrop(cue, -1, -1, missing));

    JSONReader whole;
    Scenario::copyWholeScenario(whole, scenario);
    auto twice = readJson(whole.toByteArray());
    auto& states = twice["States"];
    states.PushBack(rapidjson::Value{states[0], twice.GetAllocator()}, twice.GetAllocator());
    QMimeData two;
    two.setData(score::mime::scenariodata(), jsonToByteArray(twice));
    CHECK(library.onDrop(two, -1, -1, QDir{folder.dir.path()}));
    CHECK_FALSE(library.onDrop(two, -1, -1, missing));

    QMimeData messages;
    messages.setData(score::mime::messagelist(), toJson(message("a", 1.f)));
    CHECK(library.onDrop(messages, -1, -1, QDir{folder.dir.path()}));
    CHECK_FALSE(library.onDrop(messages, -1, -1, missing));

    // A process of a slot
    auto& layers = libraryOf(ctx, "layer");
    QMimeData layer;
    layer.setData(
        score::mime::layerdata(),
        R"({"Path":[],"Duration":1,"Process":{"Metadata":{"ScriptingName":"p"}}})");
    CHECK(layers.onDrop(layer, -1, -1, QDir{folder.dir.path()}));
    CHECK_FALSE(layers.onDrop(layer, -1, -1, missing));
  });
}
