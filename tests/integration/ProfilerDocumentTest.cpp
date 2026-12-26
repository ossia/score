// The measures of a playing document: which process each executed node stands
// for, what the process headers show, and the profiler panel.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/Profiler/Profiler.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <Nodal/Commands.hpp>
#include <Nodal/Process.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <QCheckBox>
#include <QTreeWidget>

#include <catch2/catch_test_macros.hpp>

#include <functional>

namespace
{
const QString nodalUuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");

Process::ProcessModel& addAutomation(score::Document& doc)
{
  auto* proc = score::test::add_process(
      doc,
      QString::fromLatin1(score::uuids::toByteArray(
          Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
      {});
  REQUIRE(proc);
  return *proc;
}

Execution::DocumentPlugin& play(score::Document& doc)
{
  auto& plug = doc.context().plugin<Execution::DocumentPlugin>();
  plug.reload(true, score::test::base_interval(doc));
  score::test::run_exec(plug);
  return plug;
}

std::shared_ptr<Execution::ProcessComponent>
component(Execution::DocumentPlugin& plug, const Process::ProcessModel& proc)
{
  auto& procs = plug.baseScenario()->baseInterval().processes();
  auto it = procs.find(proc.id());
  REQUIRE(it != procs.end());
  REQUIRE(it->second);
  REQUIRE(it->second->node);
  return it->second;
}

void pushAudio(Execution::Profiler& profiler, const Process::ProcessModel& proc)
{
  const char node{};
  Execution::AudioBenchReport r;
  r.reserve(1);
  r.add(reinterpret_cast<const ossia::graph_node*>(&node), 1'000'000);
  r.ticks = 1;
  r.tickSum = 1'000'000;
  r.budgetNs = 5'000'000.;
  profiler.pushAudio(r, [&](const ossia::graph_node*) { return &proc; });
}
}

TEST_CASE(
    "a node keeps its process while it is registered, and only then",
    "[integration][execution][profiler]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = addAutomation(*doc);
    auto& plug = play(*doc);
    auto& setup = plug.contextData()->setupContext;
    auto comp = component(plug, proc);
    const auto first = comp->node;
    REQUIRE(setup.proc_map.contains(first.get()));
    CHECK(setup.proc_map.at(first.get()) == &proc);

    // What a process that rebuilds its ports does
    {
      Execution::Transaction t{plug.context()};
      setup.unregister_node_soft(proc.inlets(), proc.outlets(), first, t);
      t.run_all();
      score::test::run_exec(plug);
    }
    CHECK(setup.proc_map.contains(first.get()));

    // A new node the running process does not have yet
    auto second = std::make_shared<ossia::nodes::forward_node>();
    {
      Execution::Transaction t{plug.context()};
      setup.register_node(proc, second, t);
      t.run_all();
      score::test::run_exec(plug);
    }
    comp->node = second;
    REQUIRE(setup.proc_map.contains(second.get()));
    comp->cleanup();
    score::test::run_exec(plug);
    CHECK_FALSE(setup.proc_map.contains(first.get()));
    CHECK_FALSE(setup.proc_map.contains(second.get()));

    plug.clear();
  });
}

TEST_CASE(
    "the nodes of a nodal process are measured as their own processes",
    "[integration][execution][profiler][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* nodal
        = qobject_cast<Nodal::Model*>(score::test::add_process(*doc, nodalUuid, {}));
    REQUIRE(nodal);
    const Id<Process::ProcessModel> childId{1};
    CommandDispatcher<>{doc->context().commandStack}.submit(new Nodal::CreateNode{
        *nodal, QPointF{}, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
        childId});
    const Process::ProcessModel* child = &nodal->nodes.at(childId);

    auto& plug = play(*doc);
    bool found = false;
    for(const auto& [node, p] : plug.contextData()->setupContext.proc_map)
      found |= p == child;
    CHECK(found);
    plug.clear();
  });
}

TEST_CASE(
    "the last measures of a playback reach the profiler when it stops",
    "[integration][execution][profiler]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Execution::Settings::Model>();
    const bool bench = settings.getBench();
    settings.setBench(true);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = addAutomation(*doc);
    auto& plug = play(*doc);
    REQUIRE(plug.benchChannel());
    auto* r = plug.benchChannel()->current();
    REQUIRE(r);
    r->add(component(plug, proc)->node.get(), 1'000'000);
    r->ticks = 1;
    r->tickSum = 1'000'000;
    r->budgetNs = 5'000'000.;
    plug.benchChannel()->publish();
    plug.clear();

    bool found = false;
    for(const auto& [key, e] : plug.profiler().entries())
      found |= e.process == &proc && !e.audioNs.empty();
    CHECK(found);
    settings.setBench(bench);
  });
}

TEST_CASE(
    "the headers only show costs while they are asked for",
    "[integration][execution][profiler]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = addAutomation(*doc);
    auto& profiler
        = doc->context().plugin<Execution::DocumentPlugin>().profiler();
    int changes = 0;
    QObject::connect(
        &proc, &Process::ProcessModel::benchmarkLabelChanged, &proc, [&] { changes++; });

    profiler.setLabelsShown(true);
    pushAudio(profiler, proc);
    CHECK_FALSE(proc.benchmarkLabel().isEmpty());
    CHECK(changes == 1);

    profiler.setLabelsShown(false);
    CHECK(proc.benchmarkLabel().isEmpty());
    pushAudio(profiler, proc);
    CHECK(proc.benchmarkLabel().isEmpty());
    CHECK(changes == 2);

    // A label something else removed comes back
    profiler.setLabelsShown(true);
    pushAudio(profiler, proc);
    proc.setBenchmarkLabel({});
    score::test::run_events_for(300);
    pushAudio(profiler, proc);
    CHECK_FALSE(proc.benchmarkLabel().isEmpty());
  });
}

TEST_CASE(
    "the profiler panel sums its groups and selects the process clicked",
    "[integration][execution][profiler][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& proc = addAutomation(*doc);
    pushAudio(doc->context().plugin<Execution::DocumentPlugin>().profiler(), proc);

    QWidget* panel{};
    for(auto& p : ctx.panels())
      if(p.defaultPanelStatus().prettyName == QStringLiteral("Profiler"))
        panel = p.widget();
    REQUIRE(panel);

    // Its row of controls does not set the minimum width of the main window
    CHECK(panel->minimumWidth() > 0);
    CHECK(panel->minimumWidth() < panel->minimumSizeHint().width());

    // "Selected only", on and off, refreshes a hidden panel
    auto boxes = panel->findChildren<QCheckBox*>();
    REQUIRE(boxes.size() == 2);
    boxes[1]->toggle();
    boxes[1]->toggle();

    QTreeWidget* tree{};
    for(auto* t : panel->findChildren<QTreeWidget*>())
      if(t->columnCount() == 7)
        tree = t;
    REQUIRE(tree);
    REQUIRE(tree->topLevelItemCount() == 1);
    auto* group = tree->topLevelItem(0);
    CHECK(group->text(2) == QStringLiteral("1000.0"));
    while(group->childCount() > 0 && group->child(0)->childCount() > 0)
      group = group->child(0);
    REQUIRE(group->childCount() == 1);

    doc->context().selectionStack.clear();
    tree->itemClicked(group->child(0), 0);
    QCoreApplication::processEvents();
    CHECK(proc.selection.get());
  });
}
