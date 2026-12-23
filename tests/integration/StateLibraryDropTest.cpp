// What is dragged from a state of the timeline, dropped in the file view of the
// user library.

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/selection/SelectionStack.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>

#include <Library/LibraryInterface.hpp>

#include <QDir>
#include <QMimeData>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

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
