// Mute and solo of an interval: undoable, saved with the document, and a solo
// silences the buses it does not involve.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/MakeBus.hpp>
#include <Scenario/Commands/Interval/MoveProcess.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Interval/SetMuteSolo.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Deletions/ClearInterval.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Explorer/Settings/ExplorerModel.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>

#include <score_test/PlayedBy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace
{
Scenario::ScenarioDocumentModel& scenarioDoc(score::Document& doc)
{
  return static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate());
}

Scenario::IntervalModel& addInterval(
    score::Document& doc, const Scenario::ProcessModel& scenario, int start_ms,
    double y)
{
  CommandDispatcher<> disp{doc.context().commandStack};
  auto* start = new Scenario::Command::CreateTimeSync_Event_State{
      scenario, TimeVal::fromMsecs(start_ms), y};
  disp.submit(start);
  auto* itv = new Scenario::Command::CreateInterval_State_Event_TimeSync{
      scenario, start->createdState(), TimeVal::fromMsecs(start_ms + 3000), y, false};
  disp.submit(itv);
  return scenario.intervals.at(itv->createdInterval());
}

Scenario::ProcessModel& addScenario(score::Document& doc, Scenario::IntervalModel& itv)
{
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& sc = m.createProcess<Scenario::ProcessModel>(itv, QString{}, QPointF{});
  m.commit();
  return sc;
}

void makeBus(score::Document& doc, const Scenario::IntervalModel& itv)
{
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit<Scenario::Command::SetBus>(scenarioDoc(doc), itv, true);
}

void moveEnd(
    score::Document& doc, const Scenario::ProcessModel& scenario,
    const Scenario::IntervalModel& itv, int end_ms)
{
  CommandDispatcher<>{doc.context().commandStack}
      .submit<Scenario::Command::MoveEventMeta>(
          scenario, Scenario::endEvent(itv, scenario).id(), TimeVal::fromMsecs(end_ms),
          0.2, ExpandMode::Scale, LockMode::Free);
}

//! Whether the running execution hears the interval.
bool plays(const Scenario::ProcessModel& scenario, const Id<Scenario::IntervalModel>& id)
{
  auto comp = score::findComponent<Execution::ScenarioComponent>(scenario.components());
  REQUIRE(comp);
  const auto& itv = comp->intervals().at(id)->OSSIAInterval();
  REQUIRE(itv);
  return !itv->node->muted();
}

void solo(score::Document& doc, const Scenario::IntervalModel& itv, bool b)
{
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit<Scenario::Command::SetIntervalSoloed>(itv, b);
}

QByteArray saveAsJson(score::Document& doc)
{
  JSONReader w;
  doc.saveAsJson(w);
  return w.toByteArray();
}

score::Document* loadJson(const score::GUIApplicationContext& ctx, QByteArray bytes)
{
  auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
  auto doc = ctx.docManager.loadDocument(
      ctx, QStringLiteral("mute-solo.score"), std::move(bytes), JSONObject::type(),
      *delegates.begin());
  QApplication::processEvents();
  return doc;
}
}

TEST_CASE("Muting an interval is undoable and saved", "[integration][interval][mute]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& itv = addInterval(*doc, scenario, 1000, 0.3);
    const auto id = itv.id();

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::SetIntervalMuted>(itv, true);
    CHECK(itv.muted());
    CHECK(itv.executionState() == Scenario::IntervalExecutionState::Muted);

    auto& stack = doc->commandStack();
    stack.undo();
    CHECK(!itv.muted());
    stack.redo();
    CHECK(itv.muted());

    disp.submit<Scenario::Command::SetIntervalSoloed>(itv, true);
    CHECK(itv.soloed());

    auto* loaded = loadJson(ctx, saveAsJson(*doc));
    REQUIRE(loaded);
    auto& lroot = scenarioDoc(*loaded).baseInterval();
    auto& lscenario = static_cast<Scenario::ProcessModel&>(*lroot.processes.begin());
    auto& litv = lscenario.intervals.at(id);
    CHECK(litv.muted());
    CHECK(litv.soloed());
    CHECK(!lroot.muted());
    CHECK(!lroot.soloed());
  });
}

TEST_CASE("A live mute plays but is not saved", "[integration][interval][mute]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& itv = addInterval(*doc, scenario, 1000, 0.3);
    const auto id = itv.id();
    CommandDispatcher<> disp{doc->context().commandStack};

    SECTION("it is neither the saved value nor a command")
    {
      const auto index = doc->commandStack().currentIndex();
      itv.setLiveMuted(true);
      CHECK(itv.effectivelyMuted());
      CHECK(itv.executionState() == Scenario::IntervalExecutionState::Muted);
      CHECK(!itv.muted());
      CHECK(doc->commandStack().currentIndex() == index);
      CHECK(!saveAsJson(*doc).contains("\"Muted\""));
    }

    SECTION("the end of the execution brings the saved value back")
    {
      itv.setExecuting(true);
      itv.setLiveMuted(true);
      itv.setExecuting(false);
      CHECK(!itv.liveMuted());

      itv.setLiveMuted(true);
      itv.reset();
      CHECK(!itv.liveMuted());

      disp.submit<Scenario::Command::SetIntervalMuted>(itv, true);
      itv.setLiveMuted(false);
      CHECK(!itv.effectivelyMuted());
      itv.reset();
      CHECK(itv.liveMuted());
    }

    SECTION("an edit wins over it, also when the saved value stays the same")
    {
      itv.setLiveMuted(true);
      disp.submit<Scenario::Command::SetIntervalMuted>(itv, false);
      CHECK(!itv.liveMuted());
      disp.submit<Scenario::Command::SetIntervalMuted>(itv, true);
      CHECK(itv.liveMuted());
      doc->commandStack().undo();
      CHECK(!itv.liveMuted());
    }

    SECTION("a mute button that only brings the live one back is no edit")
    {
      const auto index = doc->commandStack().currentIndex();
      itv.setLiveMuted(true);
      Scenario::toggleMute(itv, false, doc->context().commandStack);
      CHECK(!itv.liveMuted());
      CHECK(doc->commandStack().currentIndex() == index);
      Scenario::toggleMute(itv, true, doc->context().commandStack);
      CHECK(itv.muted());
      CHECK(itv.liveMuted());
      CHECK(doc->commandStack().currentIndex() == index + 1);
    }

    SECTION("it starts from the saved value")
    {
      disp.submit<Scenario::Command::SetIntervalMuted>(itv, true);
      itv.setLiveMuted(false);
      auto* loaded = loadJson(ctx, saveAsJson(*doc));
      REQUIRE(loaded);
      auto& lscenario = static_cast<Scenario::ProcessModel&>(
          *scenarioDoc(*loaded).baseInterval().processes.begin());
      CHECK(lscenario.intervals.at(id).liveMuted());
    }

    SECTION("the execution follows it")
    {
      auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
      plug.reload(true, root);
      score::test::run_exec(plug);
      CHECK(plays(scenario, id));
      itv.setLiveMuted(true);
      score::test::run_exec(plug);
      CHECK(!plays(scenario, id));
      itv.setLiveMuted(false);
      score::test::run_exec(plug);
      CHECK(plays(scenario, id));
      plug.clear();
    }

    SECTION("it is what the local tree writes")
    {
      auto& settings = ctx.settings<Explorer::Settings::Model>();
      const bool localTree = settings.getLocalTree();
      settings.setLocalTree(true);
      score::test::settle();

      ossia::net::parameter_base* muted{};
      auto& dev = doc->context().plugin<LocalTree::DocumentPlugin>().device();
      for(auto* child : dev.get_root_node().children_copy())
        if(auto* node = ossia::net::find_node(*child, "muted"))
          muted = node->get_parameter();
      REQUIRE(muted);

      const auto index = doc->commandStack().currentIndex();
      muted->push_value(true);
      score::test::settle();
      CHECK(root.liveMuted());
      CHECK(!root.muted());
      CHECK(doc->commandStack().currentIndex() == index);

      root.reset();
      score::test::settle();
      CHECK(muted->value() == ossia::value{false});
      settings.setLocalTree(localTree);
      score::test::settle();
    }
  });
}

TEST_CASE("A solo silences the buses it does not involve", "[integration][interval][solo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sdoc = scenarioDoc(*doc);
    auto& root = sdoc.baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());

    // a and b side by side at the root; c inside a.
    auto& a = addInterval(*doc, scenario, 1000, 0.2);
    auto& b = addInterval(*doc, scenario, 1000, 0.6);
    auto& inner = addScenario(*doc, a);
    auto& c = addInterval(*doc, inner, 500, 0.4);
    for(auto* itv : {&a, &b, &c})
      makeBus(*doc, *itv);

    auto silenced = [&] {
      return std::array{a.soloMuted(), b.soloMuted(), c.soloMuted()};
    };
    CHECK(silenced() == std::array{false, false, false});

    SECTION("a solo silences the other buses")
    {
      solo(*doc, b, true);
      CHECK(silenced() == std::array{true, false, true});
      CHECK(a.effectivelyMuted());
      CHECK(!a.muted());
      CHECK(a.executionState() == Scenario::IntervalExecutionState::Muted);

      solo(*doc, b, false);
      CHECK(silenced() == std::array{false, false, false});
    }

    SECTION("a bus holding a soloed bus stays heard")
    {
      solo(*doc, c, true);
      CHECK(silenced() == std::array{false, true, false});
    }

    SECTION("a bus inside a soloed bus stays heard")
    {
      solo(*doc, a, true);
      CHECK(silenced() == std::array{false, true, false});
    }

    SECTION("a solo is heard once loaded")
    {
      solo(*doc, b, true);
      const auto a_id = a.id();
      const auto b_id = b.id();
      auto* loaded = loadJson(ctx, saveAsJson(*doc));
      REQUIRE(loaded);
      auto& lscenario = static_cast<Scenario::ProcessModel&>(
          *scenarioDoc(*loaded).baseInterval().processes.begin());
      auto& la = lscenario.intervals.at(a_id);
      auto& lb = lscenario.intervals.at(b_id);
      CHECK(la.soloMuted());
      CHECK(!lb.soloMuted());
      solo(*loaded, lb, false);
      CHECK(!la.soloMuted());
    }

    SECTION("undoing a solo lifts the silence")
    {
      solo(*doc, b, true);
      doc->commandStack().undo();
      CHECK(silenced() == std::array{false, false, false});
    }

    SECTION("undoing a move does not let a silenced bus through")
    {
      solo(*doc, c, true);
      REQUIRE(b.soloMuted());
      moveEnd(*doc, scenario, a, 6000);
      int changes = 0;
      QObject context;
      QObject::connect(
          &b, &Scenario::IntervalModel::soloMutedChanged, &context,
          [&](bool) { changes++; });
      doc->commandStack().undo();
      CHECK(b.soloMuted());
      CHECK(changes == 0);
    }

    SECTION("nothing is saved for objects without a bus")
    {
      auto& other = addInterval(*doc, scenario, 1000, 0.8);
      CHECK(Scenario::saveBuses({&other}, doc->context()).capacity() == 0);
      CHECK(Scenario::saveBuses({}, doc->context()).capacity() == 0);
      CHECK(Scenario::saveBuses({&a}, doc->context()).size() == 3);
    }

    SECTION("a bus that stops being a bus is heard again")
    {
      solo(*doc, b, true);
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit<Scenario::Command::SetBus>(sdoc, a, false);
      CHECK(!a.soloMuted());
      CHECK(c.soloMuted());
    }
  });
}

TEST_CASE("A solo holds in a running execution", "[integration][interval][solo][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& a = addInterval(*doc, scenario, 1000, 0.2);
    auto& b = addInterval(*doc, scenario, 1000, 0.6);
    auto& inner = addScenario(*doc, a);
    const auto a_id = a.id();
    const auto b_id = b.id();
    const auto inner_id = inner.id();
    const auto c_id = addInterval(*doc, inner, 500, 0.4).id();
    makeBus(*doc, b);
    makeBus(*doc, inner.intervals.at(c_id));
    solo(*doc, b, true);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    // Undoing a move or a removal makes another c.
    const auto c_plays = [&] {
      auto& holder = static_cast<Scenario::ProcessModel&>(
          scenario.intervals.at(a_id).processes.at(inner_id));
      return plays(holder, c_id);
    };
    CHECK(plays(scenario, b_id));
    CHECK(!c_plays());

    solo(*doc, b, false);
    score::test::run_exec(plug);
    CHECK(c_plays());
    solo(*doc, b, true);
    score::test::run_exec(plug);
    CHECK(!c_plays());
    doc->commandStack().undo();
    score::test::run_exec(plug);
    CHECK(c_plays());
    doc->commandStack().redo();
    score::test::run_exec(plug);
    CHECK(!c_plays());

    moveEnd(*doc, scenario, a, 6000);
    score::test::run_exec(plug);
    CHECK(!c_plays());

    // Before the queue runs: it is published muted, not muted afterwards.
    const auto check_undo = [&] {
      doc->commandStack().undo();
      CHECK(!c_plays());
      score::test::run_exec(plug);
      CHECK(!c_plays());
      CHECK(plays(scenario, b_id));
    };
    check_undo();

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveProcessFromInterval{a, inner_id});
    score::test::run_exec(plug);
    check_undo();

    disp.submit(new Scenario::Command::ClearInterval{a});
    score::test::run_exec(plug);
    check_undo();

    Selection sel;
    sel.append(a);
    disp.submit(new Scenario::Command::RemoveSelection{scenario, sel});
    score::test::run_exec(plug);
    check_undo();

    solo(*doc, b, false);
    score::test::run_exec(plug);
    CHECK(c_plays());
    plug.clear();
  });
}

TEST_CASE("A node added to a muted patch is muted", "[integration][nodal][mute][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& a = addInterval(
        *doc, static_cast<Scenario::ProcessModel&>(*root.processes.begin()), 1000, 0.2);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& patch = m.createProcess<Nodal::Model>(a, QString{}, QPointF{});
    m.commit();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    patch.setMuted(true);
    score::test::run_exec(plug);

    auto* factory = ctx.interfaces<Process::ProcessFactoryList>().get(
        Metadata<ConcreteKey_k, Scenario::ProcessModel>::get());
    REQUIRE(factory);
    auto* child = factory->make(
        patch.duration(), {}, Id<Process::ProcessModel>{1}, doc->context(), &patch);
    patch.nodes.add(child);
    score::test::run_exec(plug);

    Execution::ProcessComponent* comp{};
    for(auto* c : child->components())
      if(auto* p = dynamic_cast<Execution::ProcessComponent*>(c))
        comp = p;
    REQUIRE(comp);
    REQUIRE(comp->node);
    CHECK(!comp->OSSIAProcess().unmuted());
    CHECK(comp->node->muted());

    patch.setMuted(false);
    score::test::run_exec(plug);
    CHECK(comp->OSSIAProcess().unmuted());
    CHECK(!comp->node->muted());
    plug.clear();
  });
}

TEST_CASE("A muted patch that comes back is muted", "[integration][nodal][mute][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& a = addInterval(
        *doc, static_cast<Scenario::ProcessModel&>(*root.processes.begin()), 1000, 0.2);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& patch = m.createProcess<Nodal::Model>(a, QString{}, QPointF{});
    m.commit();
    const auto patch_id = patch.id();

    auto* factory = ctx.interfaces<Process::ProcessFactoryList>().get(
        Metadata<ConcreteKey_k, Scenario::ProcessModel>::get());
    REQUIRE(factory);
    for(int i : {1, 2})
      patch.nodes.add(factory->make(
          patch.duration(), {}, Id<Process::ProcessModel>{i}, doc->context(), &patch));
    patch.setMuted(true);

    const auto component = [](const Process::ProcessModel& proc) {
      Execution::ProcessComponent* comp{};
      for(auto* c : proc.components())
        if(auto* p = dynamic_cast<Execution::ProcessComponent*>(c))
          comp = p;
      REQUIRE(comp);
      return comp;
    };

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{a, patch_id});
    score::test::run_exec(plug);

    doc->commandStack().undo();
    auto& back = static_cast<Nodal::Model&>(a.processes.at(patch_id));
    // The execution thread may already be adding the nodes: it mutes them too.
    CHECK(component(back)->OSSIAProcess().unmuted());
    score::test::run_exec(plug);
    CHECK(!component(back)->OSSIAProcess().unmuted());
    REQUIRE(score::test::added_in(back.nodes) == 2);
    for(const auto& node : back.nodes)
      CHECK(!component(node)->OSSIAProcess().unmuted());
    plug.clear();
  });
}

TEST_CASE(
    "A group moved out of a soloed one is silenced before it plays",
    "[integration][interval][solo][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& a = addInterval(*doc, scenario, 1000, 0.2);
    auto& b = addInterval(*doc, scenario, 1000, 0.6);
    auto& inner = addScenario(*doc, a);
    const auto inner_id = inner.id();
    const auto c_id = addInterval(*doc, inner, 500, 0.4).id();
    makeBus(*doc, a);
    makeBus(*doc, inner.intervals.at(c_id));
    solo(*doc, a, true);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    CHECK(plays(inner, c_id));

    auto* move = new Scenario::Command::MoveProcess{a, b, inner_id};
    const auto moved_id = move->newProcessId();
    CommandDispatcher<>{doc->context().commandStack}.submit(move);
    // Before the queue runs: it is published muted, not muted afterwards.
    const auto& moved
        = static_cast<Scenario::ProcessModel&>(b.processes.at(moved_id));
    CHECK(!plays(moved, c_id));
    score::test::run_exec(plug);
    CHECK(!plays(moved, c_id));

    doc->commandStack().undo();
    const auto& back
        = static_cast<Scenario::ProcessModel&>(a.processes.at(inner_id));
    CHECK(plays(back, c_id));
    score::test::run_exec(plug);
    CHECK(plays(back, c_id));
    plug.clear();
  });
}

TEST_CASE("A group removed from the score comes back as one", "[integration][interval][solo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sdoc = scenarioDoc(*doc);
    auto& scenario = static_cast<Scenario::ProcessModel&>(
        *sdoc.baseInterval().processes.begin());
    auto& a = addInterval(*doc, scenario, 1000, 0.2);
    auto& b = addInterval(*doc, scenario, 1000, 0.6);
    auto& inner = addScenario(*doc, a);
    auto& c = addInterval(*doc, inner, 500, 0.4);
    const auto a_id = a.id();
    const auto c_id = c.id();
    const auto inner_id = inner.id();
    for(auto* itv : {&a, &b, &c})
      makeBus(*doc, *itv);
    solo(*doc, c, true);
    REQUIRE(b.soloMuted());

    CommandDispatcher<> disp{doc->context().commandStack};
    auto check_back = [&] {
      CHECK(!b.soloMuted());
      REQUIRE(sdoc.busIntervals.size() < 3);
      doc->commandStack().undo();
      REQUIRE(sdoc.busIntervals.size() == 3);
      auto& a2 = scenario.intervals.at(a_id);
      auto& c2 = static_cast<Scenario::ProcessModel&>(a2.processes.at(inner_id))
                     .intervals.at(c_id);
      const std::vector<const Scenario::IntervalModel*> order{&a2, &b, &c2};
      CHECK(std::ranges::equal(sdoc.busIntervals, order));
      CHECK(c2.soloed());
      CHECK(b.soloMuted());
      doc->commandStack().redo();
      CHECK(!b.soloMuted());
    };

    SECTION("with the interval")
    {
      Selection sel;
      sel.append(a);
      disp.submit(new Scenario::Command::RemoveSelection{scenario, sel});
      check_back();
    }
    SECTION("with the scenario that holds it")
    {
      disp.submit(new Scenario::Command::RemoveProcessFromInterval{a, inner_id});
      check_back();
    }
    SECTION("with the content of its parent")
    {
      disp.submit(new Scenario::Command::ClearInterval{a});
      check_back();
    }
  });
}

TEST_CASE(
    "The groups of a patch come back when a preset is undone",
    "[integration][nodal][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sdoc = scenarioDoc(*doc);
    auto& a = addInterval(
        *doc,
        static_cast<Scenario::ProcessModel&>(*sdoc.baseInterval().processes.begin()),
        1000, 0.2);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& patch = m.createProcess<Nodal::Model>(a, QString{}, QPointF{});
    m.commit();

    auto* factory = ctx.interfaces<Process::ProcessFactoryList>().get(
        Metadata<ConcreteKey_k, Scenario::ProcessModel>::get());
    REQUIRE(factory);
    const Id<Process::ProcessModel> node_id{1};
    patch.nodes.add(
        factory->make(patch.duration(), {}, node_id, doc->context(), &patch));
    auto& c = addInterval(
        *doc, static_cast<Scenario::ProcessModel&>(patch.nodes.at(node_id)), 500, 0.4);
    const auto c_id = c.id();
    makeBus(*doc, a);
    makeBus(*doc, c);
    solo(*doc, c, true);
    REQUIRE(sdoc.busIntervals.size() == 2);

    const auto preset = static_cast<const Process::ProcessModel&>(patch).savePreset();
    // With other children than the patch has, the preset makes them again
    patch.nodes.add(factory->make(
        patch.duration(), {}, Id<Process::ProcessModel>{2}, doc->context(), &patch));
    auto* load = ctx.interfaces<Process::LoadPresetCommandFactoryList>().make(
        &Process::LoadPresetCommandFactory::make, patch, preset, doc->context());
    REQUIRE(load);
    CommandDispatcher<>{doc->context().commandStack}.submit(load);
    // The child that the preset has too is kept
    CHECK(score::test::added_in(patch.nodes) == 1);
    CHECK(sdoc.busIntervals.size() == 2);

    doc->commandStack().undo();
    REQUIRE(sdoc.busIntervals.size() == 2);
    auto& back = static_cast<Scenario::ProcessModel&>(patch.nodes.at(node_id))
                     .intervals.at(c_id);
    CHECK(sdoc.busIntervals[1] == &back);
    CHECK(back.soloed());
  });
}

TEST_CASE(
    "The groups of several nodes keep their order when the nodes come back",
    "[integration][nodal][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sdoc = scenarioDoc(*doc);
    auto& a = addInterval(
        *doc,
        static_cast<Scenario::ProcessModel&>(*sdoc.baseInterval().processes.begin()),
        1000, 0.2);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& patch = m.createProcess<Nodal::Model>(a, QString{}, QPointF{});
    m.commit();

    auto* factory = ctx.interfaces<Process::ProcessFactoryList>().get(
        Metadata<ConcreteKey_k, Scenario::ProcessModel>::get());
    REQUIRE(factory);
    // The groups of the first node are around the one of the second.
    std::array<Id<Process::ProcessModel>, 2> nodes{
        Id<Process::ProcessModel>{1}, Id<Process::ProcessModel>{2}};
    std::array<std::pair<int, Id<Scenario::IntervalModel>>, 3> groups;
    for(const auto& id : nodes)
      patch.nodes.add(factory->make(patch.duration(), {}, id, doc->context(), &patch));
    auto node = [&](int i) -> Scenario::ProcessModel& {
      return static_cast<Scenario::ProcessModel&>(patch.nodes.at(nodes[i]));
    };
    for(int i = 0; i < 3; i++)
    {
      auto& itv = addInterval(*doc, node(i % 2), 500, 0.2 + 0.2 * i);
      groups[i] = {i % 2, itv.id()};
      makeBus(*doc, itv);
    }
    makeBus(*doc, a);

    MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> disp{
        doc->context().commandStack};
    for(const auto& id : nodes)
      disp.submit(new Scenario::Command::RemoveChildProcess{patch, patch.nodes.at(id)});
    disp.commit();
    REQUIRE(sdoc.busIntervals.size() == 1);

    doc->commandStack().undo();
    REQUIRE(sdoc.busIntervals.size() == 4);
    for(int i = 0; i < 3; i++)
      CHECK(sdoc.busIntervals[i] == &node(groups[i].first).intervals.at(groups[i].second));
    CHECK(sdoc.busIntervals[3] == &a);
  });
}

TEST_CASE("A group that stops being one is not soloed", "[integration][interval][solo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sdoc = scenarioDoc(*doc);
    auto& scenario = static_cast<Scenario::ProcessModel&>(
        *sdoc.baseInterval().processes.begin());
    auto& a = addInterval(*doc, scenario, 1000, 0.2);
    auto& b = addInterval(*doc, scenario, 1000, 0.6);
    makeBus(*doc, a);
    makeBus(*doc, b);
    solo(*doc, a, true);
    REQUIRE(b.soloMuted());

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::SetBus>(sdoc, a, false);
    CHECK(!a.soloed());
    CHECK(!b.soloMuted());

    doc->commandStack().undo();
    CHECK(a.soloed());
    CHECK(b.soloMuted());
  });
}

TEST_CASE("An interval's upmix is one undoable step and is saved", "[integration][interval][upmix]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = scenarioDoc(*doc).baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& itv = addInterval(*doc, scenario, 1000, 0.3);
    const auto id = itv.id();
    auto& out = *itv.outlet;

    // No signal shows the new value of one with the old value of the other.
    std::vector<std::pair<int, int>> seen;
    const auto see = [&] { seen.emplace_back(out.upmixMode(), out.upmixChannels()); };
    QObject::connect(&out, &Process::AudioOutlet::upmixModeChanged, &out, see);
    QObject::connect(&out, &Process::AudioOutlet::upmixChannelsChanged, &out, see);
    int edits = 0;
    QObject::connect(&out, &Process::AudioOutlet::upmixChanged, &out, [&] { edits++; });
    const auto only_saw = [&](std::pair<int, int> v) {
      return !seen.empty() && std::ranges::all_of(seen, [&](const auto& s) { return s == v; });
    };

    const auto index = doc->commandStack().currentIndex();
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetUpmix>(out, 1, 2);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    CHECK(out.upmixMode() == 1);
    CHECK(out.upmixChannels() == 2);
    CHECK(only_saw({1, 2}));
    CHECK(edits == 1);

    seen.clear();
    doc->commandStack().undo();
    CHECK(out.upmixMode() == 0);
    CHECK(out.upmixChannels() == 0);
    CHECK(only_saw({0, 0}));
    CHECK(edits == 2);
    doc->commandStack().redo();
    CHECK(out.upmixChannels() == 2);

    auto* loaded = loadJson(ctx, saveAsJson(*doc));
    REQUIRE(loaded);
    auto& lroot = scenarioDoc(*loaded).baseInterval();
    auto& lscenario = static_cast<Scenario::ProcessModel&>(*lroot.processes.begin());
    auto& lout = *lscenario.intervals.at(id).outlet;
    CHECK(lout.upmixMode() == 1);
    CHECK(lout.upmixChannels() == 2);

    lout.setUpmixMode(7);
    CHECK(lout.upmixMode() == 0);
    lout.setUpmixChannels(-1);
    CHECK(lout.upmixChannels() == 0);
    lout.setUpmixChannels(1 << 20);
    CHECK(lout.upmixChannels() == 1024);
  });
}
