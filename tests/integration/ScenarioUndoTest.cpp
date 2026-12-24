// Integration test for the command / undo-redo API on the scenario model.
// Adds a process to the document's base interval, then checks that undo and
// redo restore the process count exactly.
//
// This uses run_in_gui_app (GUI stack, window hidden): undoing removes the
// process, which prunes the selection through the document presenter — only
// valid when the GUI stack exists. Needs a display (X11 / Xvfb).

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

#include <Process/ProcessList.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QPointF>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

TEST_CASE("Adding a process to the base interval is undoable", "[integration][command][undo][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto& scenario_dm
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
    auto& interval = scenario_dm.baseInterval();

    // A specific, dependency-light core process (Automation); an arbitrary
    // factory may require construction data and crash when instantiated blank.
    auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    auto* factory = factories.get(UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f")));
    REQUIRE(factory != nullptr);

    const auto initial = interval.processes.size();

    score::CommandStack& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
        interval, factory->concreteKey(), factory->customConstructionData(), QPointF{});

    CHECK(interval.processes.size() == initial + 1);

    REQUIRE(stack.canUndo());
    stack.undo();
    CHECK(interval.processes.size() == initial);

    REQUIRE(stack.canRedo());
    stack.redo();
    CHECK(interval.processes.size() == initial + 1);
  });
}

namespace
{
//! Three processes put in another order, undone and redone.
template <typename Processes, typename Move>
void checkReorder(score::CommandStack& stack, const Processes& processes, const Move& move)
{
  using Ids = std::vector<Id<Process::ProcessModel>>;
  const auto order = [&] {
    Ids ids;
    for(auto& p : processes)
      ids.push_back(p.id());
    return ids;
  };
  const Ids before = order();
  REQUIRE(before.size() == 3);
  const auto a = before[0], b = before[1], c = before[2];

  const auto check = [&](std::optional<Id<Process::ProcessModel>> next,
                         Id<Process::ProcessModel> moved, const Ids& expected) {
    move(next, moved);
    CHECK(order() == expected);
    stack.undo();
    CHECK(order() == before);
    stack.redo();
    CHECK(order() == expected);
    stack.undo();
    CHECK(order() == before);
  };
  check(a, c, {c, a, b});
  check(a, b, {b, a, c});
  check(c, a, {b, a, c});
  check(std::nullopt, a, {b, c, a});
}
}

TEST_CASE(
    "Undoing a change of the order of the processes puts them back",
    "[integration][command][undo][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto& scenario = score::test::base_scenario(*doc);
    const auto scenarioKey = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();

    SECTION("in an interval")
    {
      auto& interval
          = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
                .baseInterval();
      while(interval.processes.size() < 3)
        disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
            interval, scenarioKey, QString{}, QPointF{});
      checkReorder(stack, interval.processes, [&](auto next, auto moved) {
        disp.submit<Scenario::Command::PutProcessBefore>(interval, next, moved);
      });
    }

    SECTION("in a state")
    {
      auto& state = scenario.state(scenario.startEvent().states().front());
      for(int i = 0; i < 3; i++)
        disp.submit<Scenario::Command::AddStateProcessToState>(state, scenarioKey);
      checkReorder(stack, state.stateProcesses, [&](auto next, auto moved) {
        disp.submit<Scenario::Command::PutStateProcessBefore>(state, next, moved);
      });
    }
  });
}
