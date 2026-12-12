// A Scenario held by another process (here a Nodal node) instead of an
// interval: root interval > Nodal > Scenario > interval. Musical metrics,
// quantization and time offsets are looked up through the extra level, and
// "play from here" on an interval of that scenario starts it.

#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/ContextMenu/PlayFromIntervalInScenario.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/plugins/UuidKey.hpp>

#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
const QString nodalUuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");
const QString scenarioUuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");

struct nested
{
  Nodal::Model* nodal{};
  Scenario::ProcessModel* scenario{};
  Scenario::IntervalModel* first{};
  Scenario::IntervalModel* second{};
};

//! A Nodal process in the root interval, holding a Scenario with two boxes.
nested makeNested(score::Document& doc)
{
  const auto& dctx = doc.context();
  nested n;
  n.nodal = qobject_cast<Nodal::Model*>(score::test::add_process(doc, nodalUuid, {}));
  REQUIRE(n.nodal);

  CommandDispatcher<> disp{dctx.commandStack};
  auto create = new Scenario::Command::AddChildProcess{
      *n.nodal, UuidKey<Process::ProcessModel>::fromString(scenarioUuid),
      {}, QPointF{}, Id<Process::ProcessModel>{1}};
  const auto nodeId = create->processId();
  disp.submit(create);
  n.scenario = qobject_cast<Scenario::ProcessModel*>(&n.nodal->nodes.at(nodeId));
  REQUIRE(n.scenario);

  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
  n.first = &m.createBox(*n.scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(2000), 0.2);
  n.second = &m.createBox(*n.scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(4000), 0.6);
  m.commit();
  return n;
}
}

TEST_CASE(
    "Intervals of a scenario held by a process find the intervals above it",
    "[integration][scenario][nested]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto n = makeNested(*doc);
    auto& root = score::test::base_interval(*doc);

    REQUIRE(Scenario::closestParentInterval(n.scenario) == &root);

    root.setHasTimeSignature(true);
    auto musical = Scenario::closestParentWithMusicalMetrics(n.second);
    CHECK(musical.parent == &root);
    CHECK(musical.delta == n.second->date());

    root.setQuantizationRate(1.);
    auto quant = Scenario::closestParentWithQuantification(n.second);
    CHECK(quant.parent == &root);
    CHECK(quant.delta == n.second->date());

    CHECK(Scenario::timeDelta(n.second, &root) == n.second->date());
  });
}

TEST_CASE(
    "Play from here on an interval of a scenario held by a process",
    "[integration][scenario][nested][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto n = makeNested(*doc);
    auto& root = score::test::base_interval(*doc);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());

    // What the "play from here" context menu runs on the scenario's parent.
    Execution::PlayFromIntervalScenarioPruner prune{
        *n.scenario, *n.second, TimeVal::zero()};
    REQUIRE_NOTHROW(prune(plug.context(), *plug.baseScenario()));
    score::test::run_exec(plug);

    auto comp = score::findComponent<Execution::ScenarioComponent>(n.scenario->components());
    REQUIRE(comp);
    const auto& running = comp->intervals();
    CHECK(running.find(n.second->id()) != running.end());
    CHECK(running.find(n.first->id()) == running.end());

    plug.clear();
  });
}
