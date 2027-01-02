// Values written into a published control, stopped, playing and recorded

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ProcessState.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Application/ScenarioEditionSettings.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Nodal/Process.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Commands/TimeSync/SetAutoTrigger.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/CommandData.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/plugins/UuidKey.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

#include <catch2/catch_all.hpp>

#include "../unit/AllocCounter.hpp"

#include <thread>

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");
const QString js_uuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");

using score::test::control_named;
using score::test::process_events;
using score::test::published;
using score::test::push_from_thread;
using score::test::wait_past_burst;
using score::test::wait_until;

struct Playback
{
  Execution::DocumentPlugin& plug;
  score::Document& doc;
  explicit Playback(score::Document& d)
      : plug{d.context().plugin<Execution::DocumentPlugin>()}
      , doc{d}
  {
    plug.reload(true, score::test::base_interval(d));
    run();
  }
  void run() { score::test::run_exec(plug); }

  ossia::time_interval& root()
  {
    return *plug.baseScenario()->baseInterval().OSSIAInterval();
  }
  //! Plays `ms` in buffers of 10 ms, without an audio engine.
  void play(int ms)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    if(!root().running())
      root().start_and_tick();
    for(; ms > 0; ms -= 10)
    {
      plug.runAllCommands();
      root().tick(
          ossia::time_value{int64_t(10 * ossia::flicks_per_millisecond<double>)},
          ossia::token_request{});
    }
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
  void stop()
  {
    plug.clear();
    process_events();
  }
};

Scenario::EditionSettings& editionSettings(const score::GUIApplicationContext& ctx)
{
  return ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().editionSettings();
}

//! The audio engine the application starts with is up: its start resets what
//! executes.
void wait_for_engine()
{
  wait_until([] { return false; }, 1000);
}

//! Long enough for the interface to show what the execution did
void let_show()
{
  wait_until([] { return false; }, 100);
}

//! A box from the start of the scenario, that lasts a second or more, then one
//! that waits for the latched trigger between them.
struct LatchedFixture
{
  score::Document* doc{};
  Scenario::ProcessModel* scenario{};
  Scenario::IntervalModel* before{};
  Scenario::IntervalModel* after{};
  Scenario::TimeSyncModel* sync{};

  explicit LatchedFixture(const score::GUIApplicationContext& ctx)
      : doc{score::test::new_document(ctx)}
      , scenario{&score::test::base_scenario(*doc)}
  {
    const auto& dctx = doc->context();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    before = &m.createIntervalAfter(
        *scenario, scenario->startEvent().states().front(),
        Scenario::Point{TimeVal::fromMsecs(1000), 0.2});
    after = &m.createIntervalAfter(
        *scenario, before->endState(), Scenario::Point{TimeVal::fromMsecs(9000), 0.2});
    m.commit();
    sync = &Scenario::startTimeSync(*after, *scenario);

    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit<Scenario::Command::SetTimeSyncIsActive>(*sync, true);
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(*sync, true);
    before->duration.setMaxInfinite(true);
    score::test::base_interval(*doc).setQuantizationRate(0.);
    wait_for_engine();
  }

  static bool running(const Scenario::ProcessModel& s, const Scenario::IntervalModel& itv)
  {
    auto comp = score::findComponent<Execution::ScenarioComponent>(s.components());
    REQUIRE(comp);
    return comp->intervals().at(itv.id())->OSSIAInterval()->running();
  }
  bool afterRuns() const { return running(*scenario, *after); }
  bool pending() const { return sync->pendingTrigger(); }
};

struct Fixture
{
  score::Document* doc{};
  Process::ProcessModel* proc{};
  Process::ControlInlet* amount{};
  Process::ControlInlet* beta{};
  explicit Fixture(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    amount = &control_named(*proc, QStringLiteral("Amount"));
    beta = &control_named(*proc, QStringLiteral("Beta (1e only)"));
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Process::SetProcessScriptable>(*proc, true);
    disp.submit<Process::SetValue>(*amount, ossia::value{0.2f});
    disp.submit<Process::SetValue>(*beta, ossia::value{1.f});
    process_events();
  }
  const score::DocumentContext& ctx() const { return doc->context(); }
  ossia::net::parameter_base& amountParam() const
  {
    return published(ctx(), LocalTree::scriptableAddress(*amount));
  }
  ossia::net::parameter_base& betaParam() const
  {
    return published(ctx(), LocalTree::scriptableAddress(*beta));
  }
  int commands() const { return doc->commandStack().currentIndex(); }
};
}

TEST_CASE(
    "while playing, a write into a published control only drives the execution",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    std::optional<ossia::value> shown;
    auto showing = QObject::connect(
        f.amount, &Process::ControlInlet::executionValueChanged, f.amount,
        [&](const ossia::value& v) { shown = v; });
    const int before = f.commands();

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(shown == ossia::value{0.9f});
    REQUIRE(f.amountParam().value() == ossia::value{0.9f});
    REQUIRE(f.commands() == before);

    // Editing the control while playing still reaches the execution
    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::SetValue>(
        *f.amount, ossia::value{0.4f});
    REQUIRE(f.amountParam().value() == ossia::value{0.4f});

    // After stop, the parameter holds the control's value
    push_from_thread(f.amountParam(), ossia::value{0.8f});
    play.stop();
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.4f});
    REQUIRE(f.amountParam().value() == ossia::value{0.4f});
    REQUIRE(f.commands() == before + 1);
    QObject::disconnect(showing);
  });
}

TEST_CASE(
    "with Record playback on, the controls keep what playback wrote, as one edit",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(true);
    Fixture f{ctx};
    const int before = f.commands();

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    push_from_thread(f.amountParam(), ossia::value{0.7f});
    push_from_thread(f.betaParam(), ossia::value{5.f});
    REQUIRE(f.amount->value() == ossia::value{0.7f});
    REQUIRE(f.beta->value() == ossia::value{5.f});
    REQUIRE(f.commands() == before);

    play.stop();
    REQUIRE(f.commands() == before + 1);
    REQUIRE(f.amount->value() == ossia::value{0.7f});

    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
    REQUIRE(f.amountParam().value() == ossia::value{0.2f});
    f.doc->commandStack().redo();
    REQUIRE(f.amount->value() == ossia::value{0.7f});
    REQUIRE(f.beta->value() == ossia::value{5.f});

    Playback again{*f.doc};
    again.stop();
    REQUIRE(f.commands() == before + 1);
    editionSettings(ctx).setRecordPlayback(false);
  });
}

TEST_CASE(
    "without Record playback, what playback wrote can be kept afterwards, as one edit",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    auto& tree = f.ctx().plugin<LocalTree::DocumentPlugin>();
    int changes = 0;
    auto counting = QObject::connect(
        &tree, &LocalTree::ScriptableTreeBase::playedValuesChanged, &tree,
        [&] { changes++; });
    const int before = f.commands();
    REQUIRE(!tree.hasPlayedValues());

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    push_from_thread(f.amountParam(), ossia::value{0.7f});
    push_from_thread(f.betaParam(), ossia::value{5.f});
    REQUIRE(tree.hasPlayedValues());
    REQUIRE(changes == 1);
    play.stop();
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(tree.hasPlayedValues());
    REQUIRE(f.commands() == before);

    tree.keepPlayedValues();
    REQUIRE(!tree.hasPlayedValues());
    REQUIRE(changes == 2);
    REQUIRE(f.commands() == before + 1);
    REQUIRE(f.amount->value() == ossia::value{0.7f});
    REQUIRE(f.beta->value() == ossia::value{5.f});
    REQUIRE(f.amountParam().value() == ossia::value{0.7f});

    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
    f.doc->commandStack().redo();
    REQUIRE(f.amount->value() == ossia::value{0.7f});
    REQUIRE(f.beta->value() == ossia::value{5.f});

    tree.keepPlayedValues();
    REQUIRE(f.commands() == before + 1);

    // A new run clears the values played by the previous one
    Playback second{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.3f});
    second.stop();
    REQUIRE(tree.hasPlayedValues());
    Playback third{*f.doc};
    REQUIRE(!tree.hasPlayedValues());
    third.stop();

    // Keep while still playing
    Playback fourth{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.5f});
    tree.keepPlayedValues();
    REQUIRE(f.amount->value() == ossia::value{0.5f});
    REQUIRE(f.amountParam().value() == ossia::value{0.5f});
    fourth.stop();
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.5f});
    REQUIRE(f.commands() == before + 2);
    QObject::disconnect(counting);
  });
}

TEST_CASE(
    "turning Record playback on while playing records what follows only",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    const int before = f.commands();

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    push_from_thread(f.betaParam(), ossia::value{5.f});
    REQUIRE(f.amount->value() == ossia::value{0.2f});

    editionSettings(ctx).setRecordPlayback(true);
    push_from_thread(f.amountParam(), ossia::value{0.6f});
    REQUIRE(f.amount->value() == ossia::value{0.6f});
    play.stop();
    editionSettings(ctx).setRecordPlayback(false);

    REQUIRE(f.commands() == before + 1);
    REQUIRE(f.amount->value() == ossia::value{0.6f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
    REQUIRE(f.betaParam().value() == ossia::value{1.f});
    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
  });
}

TEST_CASE(
    "while stopped, a burst of writes into a published control is one edit",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    const int before = f.commands();

    for(float v : {0.3f, 0.4f, 0.5f})
      push_from_thread(f.amountParam(), ossia::value{v});
    REQUIRE(f.amount->value() == ossia::value{0.5f});
    REQUIRE(wait_until([&] { return f.commands() == before + 1; }));

    push_from_thread(f.amountParam(), ossia::value{0.6f});
    REQUIRE(wait_until([&] { return f.commands() == before + 2; }));

    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.5f});
    REQUIRE(f.amountParam().value() == ossia::value{0.5f});
    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});

    push_from_thread(f.amountParam(), ossia::value{0.2f});
    wait_past_burst();
    REQUIRE(f.commands() == before);
  });
}

TEST_CASE(
    "while playing, the state of a process still applies to the process",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto js = qobject_cast<JS::ProcessModel*>(score::test::add_process(*doc, js_uuid, {}));
    REQUIRE(js);
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit(new JS::EditScript{
        *js, JS::QmlSource{QStringLiteral(R"_(import Score
Script {
  FloatSlider { objectName: "level"; min: 0; max: 10; init: 1 }
  tick: function(token, state) { }
})_"),
                           {}},
        dctx});
    disp.submit<Process::SetProcessScriptable>(*js, true);
    const JS::JSState steps{{QStringLiteral("step"), ossia::value{3}}};
    js->setState(steps);
    const auto saved = Process::stateBeyondControls(*js);
    js->setState({});
    process_events();

    Playback play{*doc};
    push_from_thread(published(dctx, LocalTree::scriptableStateAddress(*js)), saved.toStdString());
    REQUIRE(js->state() == steps);
    play.stop();
  });
}

TEST_CASE(
    "the Record playback mode is one setting for every document",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = editionSettings(ctx);
    settings.setRecordPlayback(false);
    int changes = 0;
    auto c = QObject::connect(
        &settings, &Scenario::EditionSettings::recordPlaybackChanged, &settings,
        [&](bool) { changes++; });
    settings.setRecordPlayback(true);
    settings.setRecordPlayback(true);
    REQUIRE(settings.recordPlayback());
    REQUIRE(changes == 1);

    Fixture f{ctx};
    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    REQUIRE(f.amount->value() == ossia::value{0.9f});
    play.stop();
    settings.setRecordPlayback(false);
    QObject::disconnect(c);
  });
}

namespace
{
void putInState(Fixture& f, Scenario::StateModel& state)
{
  CommandDispatcher<>{f.ctx().commandStack}.submit<Scenario::Command::AddMessagesToState>(
      state,
      State::MessageList{
          {State::AddressAccessor{LocalTree::scriptableAddress(*f.amount)}, 0.9f},
          {State::AddressAccessor{LocalTree::scriptableAddress(*f.beta)}, 5.f}});
}
}

TEST_CASE(
    "the end state sent at stop leaves the controls alone, unless recording",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    putInState(f, score::test::end_state(*f.doc));
    auto& tree = f.ctx().plugin<LocalTree::DocumentPlugin>();
    const int before = f.commands();

    // Recall the stop state, as stopping does
    auto stop = [&](Playback& play) {
      tree.beginRecall(LocalTree::Recall::Stop);
      play.plug.playStopState();
      play.stop();
      tree.endRecall(LocalTree::Recall::Stop);
      wait_past_burst();
    };

    {
      Playback play{*f.doc};
      stop(play);
    }
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
    REQUIRE(f.amountParam().value() == ossia::value{0.2f});
    REQUIRE(f.commands() == before);

    editionSettings(ctx).setRecordPlayback(true);
    {
      Playback play{*f.doc};
      stop(play);
    }
    editionSettings(ctx).setRecordPlayback(false);
    REQUIRE(f.amount->value() == ossia::value{0.9f});
    REQUIRE(f.beta->value() == ossia::value{5.f});
    REQUIRE(f.commands() == before + 1);
    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
  });
}

TEST_CASE(
    "a state played while stopped sets the controls as one edit",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    putInState(f, score::test::start_state(*f.doc));
    auto& exec = f.ctx().plugin<Execution::DocumentPlugin>();
    const int before = f.commands();

    // Recall the start state, as "Play (States)" and reinitializing do
    {
      LocalTree::StateRecall recall{f.ctx(), exec};
      exec.playStartState();
    }
    REQUIRE(wait_until([&] { return f.commands() == before + 1; }));
    REQUIRE(f.amount->value() == ossia::value{0.9f});
    REQUIRE(f.beta->value() == ossia::value{5.f});
    wait_past_burst();
    REQUIRE(f.commands() == before + 1);

    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.beta->value() == ossia::value{1.f});
    f.doc->commandStack().redo();
    REQUIRE(f.amount->value() == ossia::value{0.9f});

    // While playing, recalling a state adds no command
    Playback play{*f.doc};
    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::SetValue>(
        *f.amount, ossia::value{0.2f});
    const int playing = f.commands();
    {
      LocalTree::StateRecall recall{f.ctx(), exec};
      exec.playStartState();
    }
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.commands() == playing);
    play.stop();
  });
}

TEST_CASE(
    "a flood of values from another thread reaches the control as its latest",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    const int before = f.commands();
    auto& p = f.amountParam();
    std::thread{[&] {
      for(int i = 1; i <= 2000; i++)
        p.push_value(float(i) / 2000.f);
    }}.join();
    REQUIRE(wait_until([&] { return f.commands() == before + 1; }));
    REQUIRE(f.amount->value() == ossia::value{1.f});
    wait_past_burst();
    REQUIRE(f.commands() == before + 1);
    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
  });
}

namespace
{
ossia::net::parameter_base* boundParameter(Playback& play, Process::Inlet& port)
{
  auto& setup = play.plug.context().setup;
  auto it = setup.inlets.find(&port);
  if(it == setup.inlets.end())
    return nullptr;
  auto p = it->second.second->address.target<ossia::net::parameter_base*>();
  return p ? *p : nullptr;
}

bool anyRetired(const score::DocumentContext& ctx)
{
  bool found = false;
  auto visit = [&](auto& self, const ossia::net::node_base& n) -> void {
    if(n.get_name().find("(retired)") != std::string::npos)
      found = true;
    for(auto& child : n.children())
      self(self, *child);
  };
  visit(visit, ctx.plugin<LocalTree::DocumentPlugin>().device().get_root_node());
  return found;
}
}

TEST_CASE(
    "a text that plays in a text field is no edit, nor is the end of the play",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto js = qobject_cast<JS::ProcessModel*>(score::test::add_process(*doc, js_uuid, {}));
    REQUIRE(js);
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit(new JS::EditScript{
        *js, JS::QmlSource{QStringLiteral(R"_(import Score
Script {
  LineEdit { objectName: "words"; text: "init" }
  tick: function(token, state) { }
})_"),
                           {}},
        dctx});
    disp.submit<Process::SetProcessScriptable>(*js, true);
    auto* words = qobject_cast<Process::LineEdit*>(
        &control_named(*js, QStringLiteral("words")));
    REQUIRE(words);

    // A text document gives a non-breaking space back as a space
    const ossia::value saved{std::string{"100\u00a0Hz"}};
    disp.submit<Process::SetValue>(*words, saved);
    process_events();
    auto& param = published(dctx, LocalTree::scriptableAddress(*words));
    const auto steps = doc->commandStack().size();

    QObject context;
    const std::unique_ptr<score::QGraphicsLineEdit> item{
        WidgetFactory::LineEdit::make_item(*words, *words, dctx, nullptr, &context)};

    Playback play{*doc};
    process_events();
    play.run();
    push_from_thread(param, ossia::value{std::string{"plain"}});
    CHECK(item->toPlainText() == "plain");
    push_from_thread(param, ossia::value{std::string{"200\u00a0Hz"}});
    CHECK(item->toPlainText() == "200 Hz");
    CHECK(doc->commandStack().size() == steps);
    CHECK(words->value() == saved);

    play.stop();
    score::test::base_interval(*doc).reset();
    process_events();
    CHECK(item->toPlainText() == "100 Hz");
    CHECK(doc->commandStack().size() == steps);
    CHECK(words->value() == saved);
  });
}

TEST_CASE(
    "a process removed and brought back by undo while playing keeps its parameters",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    auto& itv = score::test::base_interval(*f.doc);
    const auto procId = f.proc->id();
    const auto addr = LocalTree::scriptableAddress(*f.amount);
    auto* original = &f.amountParam();
    const auto stateAddr = LocalTree::scriptableStateAddress(*f.proc);

    Playback play{*f.doc};
    REQUIRE(boundParameter(play, *f.amount) == original);

    CommandDispatcher<>{f.ctx().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{itv, procId});
    play.run();
    process_events();
    REQUIRE(!LocalTree::published(addr, f.ctx()).value_or(false));

    f.doc->commandStack().undo();
    play.run();
    process_events();
    play.run();

    // Same parameter object as before, which the running execution still uses
    auto& proc = itv.processes.at(procId);
    auto& amount = control_named(proc, QStringLiteral("Amount"));
    REQUIRE(LocalTree::scriptableAddress(amount) == addr);
    REQUIRE(&published(f.ctx(), addr) == original);
    REQUIRE(LocalTree::scriptableStateAddress(proc) == stateAddr);
    REQUIRE(boundParameter(play, amount) == original);

    // and values written to it reach the process
    std::optional<ossia::value> shown;
    auto showing = QObject::connect(
        &amount, &Process::ControlInlet::executionValueChanged, &amount,
        [&](const ossia::value& v) { shown = v; });
    push_from_thread(*original, ossia::value{0.9f});
    REQUIRE(shown == ossia::value{0.9f});
    QObject::disconnect(showing);

    f.doc->commandStack().redo();
    play.run();
    process_events();
    f.doc->commandStack().undo();
    play.run();
    process_events();
    play.run();
    REQUIRE(&published(f.ctx(), addr) == original);
    REQUIRE(boundParameter(play, control_named(itv.processes.at(procId), QStringLiteral("Amount")))
            == original);

    play.stop();
    REQUIRE(!anyRetired(f.ctx()));
  });
}

TEST_CASE(
    "a nodal child removed while playing leaves the graph, and comes back by undo",
    "[integration][scriptable][playback][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto nodal = qobject_cast<Nodal::Model*>(score::test::add_process(
        *doc, QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb"), {}));
    REQUIRE(nodal);
    CommandDispatcher<> disp{dctx.commandStack};
    auto create = new Scenario::Command::AddChildProcess{
      *nodal, UuidKey<Process::ProcessModel>{score::uuids::string_generator::compute("bf603921-5a48-4aa5-9bc1-48a762be6467")},
      {}, QPointF{}, Id<Process::ProcessModel>{1}};
    const auto childId = create->processId();
    disp.submit(create);
    auto& child = nodal->nodes.at(childId);
    disp.submit<Process::RenameProcess>(child, QStringLiteral("inner"));
    disp.submit<Process::SetProcessScriptable>(child, true);
    process_events();
    const auto addr = LocalTree::scriptableAddress(control_named(child, QStringLiteral("Amount")));
    REQUIRE(addr.isSet());
    auto* original = &published(dctx, addr);

    Playback play{*doc};
    process_events();
    play.run();
    auto& amount = control_named(child, QStringLiteral("Amount"));
    REQUIRE(boundParameter(play, amount) == original);
    auto graphNode = play.plug.context().setup.inlets.at(&amount).first;
    auto inGraph = [&](const ossia::graph_node* n) {
      return ossia::contains(play.plug.context().execGraph->get_nodes(), n);
    };
    REQUIRE(inGraph(graphNode.get()));

    disp.submit(new Scenario::Command::RemoveChildProcess{*nodal, child});
    play.run();
    process_events();
    play.run();
    REQUIRE(!inGraph(graphNode.get()));

    doc->commandStack().undo();
    play.run();
    process_events();
    play.run();
    auto& back = control_named(nodal->nodes.at(childId), QStringLiteral("Amount"));
    REQUIRE(&published(dctx, addr) == original);
    REQUIRE(boundParameter(play, back) == original);
    REQUIRE(inGraph(play.plug.context().setup.inlets.at(&back).first.get()));

    play.stop();
    REQUIRE(!anyRetired(dctx));
  });
}

TEST_CASE(
    "while playing, a trigger fired through the namespace reaches the execution directly",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto& sync = *score::test::base_scenario(*doc).timeSyncs.begin();
    CommandDispatcher<>{dctx.commandStack}.submit<Scenario::Command::SetTimeSyncScriptable>(
        sync, true);
    process_events();
    auto& trigger = published(dctx, LocalTree::scriptableAddress(sync));
    auto published = score::findComponent<LocalTree::ScriptableTimeSync>(sync.components());
    REQUIRE(published);
    int viaInterface = 0;
    auto counting = QObject::connect(
        &sync, &Scenario::TimeSyncModel::triggeredByGui, &sync, [&] { viaInterface++; });

    {
      Playback play{*doc};
      process_events();
      REQUIRE(published->execution()->attached());

      // From another thread, the trigger bypasses the user interface
      std::thread{[&] { trigger.push_value(ossia::impulse{}); }}.join();
      process_events();
      REQUIRE(viaInterface == 0);
      play.stop();
    }

    // When stopped, it goes through the user interface
    REQUIRE(!published->execution()->attached());
    std::thread{[&] { trigger.push_value(ossia::impulse{}); }}.join();
    process_events();
    REQUIRE(viaInterface == 1);
    QObject::disconnect(counting);
  });
}

TEST_CASE(
    "while playing, an interval published again keeps its play, stop and state nodes",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    auto& itv = m.createBox(
        score::test::base_scenario(*doc), TimeVal::fromMsecs(1000),
        TimeVal::fromMsecs(2000), 0.2);
    m.commit();
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit<Scenario::Command::SetIntervalScriptable>(itv, true);
    process_events();
    auto published = [&] {
      auto c = score::findComponent<LocalTree::ScriptableInterval>(itv.components());
      REQUIRE(c);
      return c->node();
    };
    auto node = published();
    REQUIRE(node);

    std::optional<std::size_t> listeners;
    auto check = [&] {
      REQUIRE(published() == node);
      std::vector<std::string> names;
      for(auto& c : node->children())
        names.push_back(c->get_name());
      std::sort(names.begin(), names.end());
      REQUIRE(
          names
          == std::vector<std::string>{"play", "progress", "running", "runs", "stop"});
      // Each is listened to as when first published.
      for(auto name : {"play", "stop"})
      {
        const auto n
            = node->find_child(std::string_view{name})->get_parameter()->callback_count();
        if(!listeners)
          listeners = n;
        REQUIRE(n > 0);
        REQUIRE(n == *listeners);
      }
      // What the interval reports reaches the nodes of these names.
      itv.setRunCount(itv.runCount() + 1);
      REQUIRE(
          node->find_child(std::string_view{"runs"})->get_parameter()->value()
          == ossia::value{itv.runCount()});
    };

    Playback play{*doc};
    process_events();
    check();

    disp.submit<Scenario::Command::SetIntervalScriptable>(itv, false);
    process_events();
    disp.submit<Scenario::Command::SetIntervalScriptable>(itv, true);
    process_events();
    check();

    doc->commandStack().undo();
    process_events();
    doc->commandStack().redo();
    process_events();
    check();

    play.stop();
    REQUIRE(!anyRetired(dctx));
  });
}

TEST_CASE(
    "the start of an interval arriving after its end leaves it stopped, with its run",
    "[integration][scenario][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    auto& itv = m.createBox(scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(4000), 0.2);
    m.commit();
    // What a new document posts, a stop among it, is delivered before playing.
    process_events();

    Playback play{*doc};
    process_events();
    auto comp = score::findComponent<Execution::ScenarioComponent>(scenario.components());
    REQUIRE(comp);
    const auto engine = comp->intervals().at(itv.id())->OSSIAInterval().get();
    using ev = ossia::scenario_execution_event;

    // What its views show.
    bool shown = false;
    QObject::connect(
        &itv, &Scenario::IntervalModel::executionEvent, &itv,
        [&](Scenario::IntervalExecutionEvent e) {
      shown = e == Scenario::IntervalExecutionEvent::Playing;
    });

    // In order.
    comp->intervalEvent(engine, ev::started, 1, 10);
    REQUIRE(shown);
    REQUIRE(itv.runCount() == 1);
    comp->intervalEvent(engine, ev::ended, 1, 11);
    REQUIRE(!shown);

    // Its second run started in a tick made on this thread, and ended on the
    // execution thread before the first was delivered: the end comes first.
    comp->intervalEvent(engine, ev::ended, 2, 13);
    comp->intervalEvent(engine, ev::started, 2, 12);
    REQUIRE(!shown);
    REQUIRE(itv.runCount() == 2);

    // A stop older than the start the interval shows does not stop it.
    comp->intervalEvent(engine, ev::started, 3, 15);
    comp->intervalEvent(engine, ev::stopped, 2, 14);
    REQUIRE(shown);
    REQUIRE(itv.runCount() == 3);
    play.stop();
  });
}

TEST_CASE(
    "a trigger asked of a latched sync that is not reached is shown pending until it goes",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    auto& itv = m.createBox(scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(4000), 0.2);
    m.commit();
    auto& sync = Scenario::startTimeSync(itv, scenario);
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit<Scenario::Command::SetTimeSyncIsActive>(sync, true);
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(sync, true);
    wait_for_engine();

    // Stopped, there is nothing to keep it for.
    sync.triggeredByGui();
    REQUIRE(!sync.pendingTrigger());

    Playback play{*doc};
    process_events();
    REQUIRE(!sync.pendingTrigger());

    const auto pending = [&] { return sync.pendingTrigger(); };
    const auto shownLater = [&] {
      play.run();
      let_show();
      return pending();
    };

    // As a click on its trigger in the timeline.
    sync.triggeredByGui();
    play.run();
    REQUIRE(wait_until(pending));

    // Without its latch nothing keeps the request.
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(sync, false);
    REQUIRE(!pending());
    sync.triggeredByGui();
    REQUIRE(!shownLater());

    doc->commandStack().undo();
    REQUIRE(!shownLater());
    sync.triggeredByGui();
    play.run();
    REQUIRE(wait_until(pending));

    play.stop();
    REQUIRE(!sync.pendingTrigger());
  });
}

TEST_CASE(
    "a trigger kept by a latch is shown until the sync uses it",
    "[integration][scriptable][playback][latch]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    LatchedFixture f{ctx};
    Playback play{*f.doc};
    play.play(200);

    f.sync->triggeredByGui();
    play.play(200);
    REQUIRE(wait_until([&] { return f.pending(); }));
    REQUIRE(!f.afterRuns());

    play.play(1000);
    CHECK(f.afterRuns());
    CHECK(wait_until([&] { return !f.pending(); }));
    play.stop();
  });
}

TEST_CASE(
    "a trigger kept by a latch is dropped when the latch is switched off and on again",
    "[integration][scriptable][playback][latch]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    LatchedFixture f{ctx};
    Playback play{*f.doc};
    play.play(200);

    f.sync->triggeredByGui();
    play.play(100);
    REQUIRE(wait_until([&] { return f.pending(); }));

    CommandDispatcher<> disp{f.doc->context().commandStack};
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(*f.sync, false);
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(*f.sync, true);
    play.play(100);
    let_show();
    CHECK(!f.pending());

    // Past the date of the sync: it waits for a trigger
    play.play(1500);
    CHECK(!f.afterRuns());

    f.sync->triggeredByGui();
    play.play(100);
    CHECK(f.afterRuns());
    play.stop();
  });
}

TEST_CASE(
    "a trigger fired early through the namespace is shown as kept by the latch",
    "[integration][scriptable][playback][latch]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    LatchedFixture f{ctx};
    const auto& dctx = f.doc->context();
    CommandDispatcher<>{dctx.commandStack}.submit<Scenario::Command::SetTimeSyncScriptable>(
        *f.sync, true);
    process_events();
    auto& trigger = published(dctx, LocalTree::scriptableAddress(*f.sync));

    Playback play{*f.doc};
    play.play(200);
    std::thread{[&] { trigger.push_value(ossia::impulse{}); }}.join();
    CHECK(wait_until([&] { return f.pending(); }));

    play.play(1500);
    CHECK(f.afterRuns());
    CHECK(wait_until([&] { return !f.pending(); }));
    play.stop();
  });
}

TEST_CASE(
    "a latched start point keeps nothing: its trigger starts and stops what follows",
    "[integration][scriptable][playback][latch]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    auto& box = m.createBox(
        scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(60000), 0.2);
    m.commit();
    auto& sync = Scenario::startTimeSync(box, scenario);
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit<Scenario::Command::SetTimeSyncIsActive>(sync, true);
    disp.submit<Scenario::Command::SetTimeSyncIsStartPoint>(sync, true);
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(sync, true);
    score::test::base_interval(*doc).setQuantizationRate(0.);
    wait_for_engine();

    int shown = 0;
    auto c = QObject::connect(
        &sync, &Scenario::TimeSyncModel::pendingTriggerChanged, &sync,
        [&](bool b) { shown += b; });

    Playback play{*doc};
    play.play(200);
    for(bool runs : {true, false, true})
    {
      sync.triggeredByGui();
      play.play(100);
      let_show();
      CHECK(LatchedFixture::running(scenario, box) == runs);
      CHECK(!sync.pendingTrigger());
    }
    CHECK(shown == 0);
    QObject::disconnect(c);
    play.stop();
  });
}

TEST_CASE(
    "while playing, a cable into a published control wins over what is written to it",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    auto autom = score::test::add_process(
        *f.doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(autom);
    auto& dp = f.ctx().model<Scenario::ScenarioDocumentModel>();
    CommandDispatcher<>{f.ctx().commandStack}.submit(new Dataflow::CreateCable{
        dp, Id<Process::Cable>{4242}, Process::CableType::ImmediateGlutton,
        *autom->outlets()[0], *f.amount});
    process_events();
    REQUIRE(!f.amount->cables().empty());

    std::optional<ossia::value> shown;
    auto showing = QObject::connect(
        f.amount, &Process::ControlInlet::executionValueChanged, f.amount,
        [&](const ossia::value& v) { shown = v; });
    const int before = f.commands();

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    REQUIRE(!shown);
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.commands() == before);

    // Without the cable, the control plays the written value
    f.doc->commandStack().undo();
    process_events();
    REQUIRE(f.amount->cables().empty());
    push_from_thread(f.amountParam(), ossia::value{0.7f});
    REQUIRE(shown == ossia::value{0.7f});
    play.stop();
    QObject::disconnect(showing);
  });
}


TEST_CASE(
    "a write made while playing and received after stop is not an edit",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    const int before = f.commands();

    Playback play{*f.doc};
    // Received by the GUI thread only after the stop
    std::thread{[&] { f.amountParam().push_value(ossia::value{0.9f}); }}.join();
    play.stop();
    wait_past_burst();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
    REQUIRE(f.amountParam().value() == ossia::value{0.2f});
    REQUIRE(f.commands() == before);
  });
}

TEST_CASE(
    "an edit written while stopped is kept when the control is unpublished right after",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const int before = f.commands();

    push_from_thread(f.amountParam(), ossia::value{0.6f});
    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::SetProcessScriptable>(
        *f.proc, false);
    REQUIRE(wait_until([&] { return f.commands() == before + 2; }));
    REQUIRE(f.amount->value() == ossia::value{0.6f});
    REQUIRE(f.commands() == before + 2);

    f.doc->commandStack().undo();
    REQUIRE(f.amount->value() == ossia::value{0.2f});
  });
}

TEST_CASE(
    "a document is modified from the first write of a burst, before its edit is committed",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& stack = f.doc->commandStack();
    stack.markCurrentIndexAsSaved();
    REQUIRE(stack.isAtSavedIndex());
    const int before = f.commands();

    push_from_thread(f.amountParam(), ossia::value{0.6f});
    REQUIRE(f.commands() == before);
    REQUIRE(!stack.isAtSavedIndex());

    REQUIRE(wait_until([&] { return f.commands() == before + 1; }));
    REQUIRE(!stack.isAtSavedIndex());

    stack.undo();
    REQUIRE(stack.isAtSavedIndex());

    // A burst that ends where it started leaves the document as it was
    push_from_thread(f.amountParam(), ossia::value{0.5f});
    push_from_thread(f.amountParam(), ossia::value{0.2f});
    wait_past_burst();
    REQUIRE(f.commands() == before);
    REQUIRE(stack.isAtSavedIndex());
  });
}

TEST_CASE(
    "saving while writes are pending leaves the document saved until they are committed",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& stack = f.doc->commandStack();
    push_from_thread(f.amountParam(), ossia::value{0.6f});
    REQUIRE(!stack.isAtSavedIndex());
    // As a save, or an exit forced without saving
    stack.markCurrentIndexAsSaved();
    CHECK(stack.isAtSavedIndex());

    // The edit is committed after the save
    CHECK(wait_until([&] { return !stack.isAtSavedIndex(); }));
    stack.undo();
    CHECK(stack.isAtSavedIndex());
  });
}

TEST_CASE(
    "undoing during a burst of writes drops the burst rather than overriding the undo",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& stack = f.doc->commandStack();
    const int before = stack.currentIndex();
    push_from_thread(f.amountParam(), ossia::value{0.6f});
    REQUIRE(wait_until([&] { return stack.currentIndex() == before + 1; }));
    const int after = stack.currentIndex();

    push_from_thread(f.amountParam(), ossia::value{0.7f});
    stack.undo();
    wait_past_burst();
    CHECK(stack.currentIndex() == after - 1);
    CHECK(stack.canRedo());
    CHECK(f.amount->value() == ossia::value{0.2f});
  });
}

TEST_CASE(
    "a state gets the messages of a control published while playing",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& end = score::test::end_state(*f.doc);
    CommandDispatcher<>{f.ctx().commandStack}.submit<Scenario::Command::AddMessagesToState>(
        end, State::MessageList{
                 {State::AddressAccessor{LocalTree::scriptableAddress(*f.amount)}, 0.9f}});
    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::SetProcessScriptable>(
        *f.proc, false);
    process_events();

    Playback play{*f.doc};
    auto& node = *play.plug.baseScenario()->endState().node();
    CHECK(node.data.size() == 0);
    CHECK(node.inlets.empty());

    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::SetProcessScriptable>(
        *f.proc, true);
    process_events();
    play.run();
    CHECK(node.data.size() == 0);
    CHECK(node.inlets.size() == 1);
    play.stop();
  });
}

TEST_CASE(
    "while playing, a control with an address of its own ignores writes to its published address",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(false);
    Fixture f{ctx};
    CommandDispatcher<>{f.ctx().commandStack}.submit<Process::ChangePortAddress>(
        *f.amount, *State::parseAddressAccessor("score:/controls/elsewhere"));
    process_events();
    std::optional<ossia::value> shown;
    auto showing = QObject::connect(
        f.amount, &Process::ControlInlet::executionValueChanged, f.amount,
        [&](const ossia::value& v) { shown = v; });

    Playback play{*f.doc};
    push_from_thread(f.amountParam(), ossia::value{0.9f});
    CHECK(!shown);
    play.stop();
    QObject::disconnect(showing);
  });
}

TEST_CASE(
    "the edits made by playback replay from their saved form",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    editionSettings(ctx).setRecordPlayback(true);
    Fixture f{ctx};
    {
      Playback play{*f.doc};
      push_from_thread(f.amountParam(), ossia::value{0.7f});
      play.stop();
    }
    editionSettings(ctx).setRecordPlayback(false);
    REQUIRE(f.amount->value() == ossia::value{0.7f});
    score::test::replay_last_command(*f.doc);
    CHECK(f.amount->value() == ossia::value{0.7f});

    {
      Playback play{*f.doc};
      push_from_thread(f.amountParam(), ossia::value{0.3f});
      play.stop();
    }
    auto& tree = f.ctx().plugin<LocalTree::DocumentPlugin>();
    REQUIRE(tree.hasPlayedValues());
    tree.keepPlayedValues();
    process_events();
    REQUIRE(f.amount->value() == ossia::value{0.3f});
    score::test::replay_last_command(*f.doc);
    CHECK(f.amount->value() == ossia::value{0.3f});
  });
}

TEST_CASE(
    "each run starts with the published conditions false",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& event = *score::test::base_scenario(*f.doc).events.begin();
    CommandDispatcher<>{f.ctx().commandStack}.submit<Scenario::Command::SetEventScriptable>(
        event, true);
    process_events();
    auto& cond = published(f.ctx(), LocalTree::scriptableAddress(event));

    push_from_thread(cond, ossia::value{true});
    REQUIRE(cond.value() == ossia::value{true});
    {
      Playback play{*f.doc};
      process_events();
      CHECK(cond.value() == ossia::value{false});
      push_from_thread(cond, ossia::value{true});
      play.stop();
    }
    {
      Playback play{*f.doc};
      process_events();
      CHECK(cond.value() == ossia::value{false});
      play.stop();
    }
  });
}

// An automation with tween on score:/controls/... starts from the published
// parameter, after another automation has driven the same control: the
// parameter must hold what was played into it.
TEST_CASE(
    "a published control's parameter holds the value played into it",
    "[integration][scriptable][tween]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Playback play{*f.doc};

    push_from_thread(f.amountParam(), ossia::value{0.9f});
    CHECK(ossia::convert<float>(f.amountParam().value()) == Catch::Approx(0.9));
    CHECK(ossia::convert<float>(f.amountParam().fetch_value()) == Catch::Approx(0.9));
    // Not an edit: the document keeps its value
    CHECK(ossia::convert<float>(f.amount->value()) == Catch::Approx(0.2));
    play.stop();
  });
}

TEST_CASE(
    "a play, a stop or a trigger written by the execution does not allocate",
    "[integration][scriptable][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    const auto& dctx = doc->context();
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
    auto& itv
        = m.createBox(scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(4000), 0.2);
    m.commit();
    auto& sync = Scenario::startTimeSync(itv, scenario);
    CommandDispatcher<> disp{dctx.commandStack};
    disp.submit<Scenario::Command::SetTimeSyncIsActive>(sync, true);
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(sync, true);
    disp.submit<Scenario::Command::SetTimeSyncScriptable>(sync, true);
    disp.submit<Scenario::Command::SetIntervalScriptable>(itv, true);
    process_events();

    auto address = LocalTree::scriptableAddress(itv);
    auto member = [&](const char* name) -> ossia::net::parameter_base& {
      auto a = address;
      a.path.push_back(name);
      return published(dctx, a);
    };
    auto& play = member("play");
    auto& stop = member("stop");
    auto& trigger = published(dctx, LocalTree::scriptableAddress(sync));

    auto& hub = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    int stops = 0, starts = 0;
    QObject guard;
    QObject::connect(
        &hub, &Scenario::ScenarioExecution::launchDropped, &guard,
        [&](Scenario::IntervalModel* i) { stops += i == &itv; });
    QObject::connect(
        &hub, &Scenario::ScenarioExecution::playDocument, &guard, [&] { starts++; });

    int allocations = -1;
    auto write = [&](auto&&... params) {
      std::thread{[&] {
        ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
        // The first ones set up what the thread keeps
        (params.push_value(true), ...);
        alloc_counter::scope count;
        (params.push_value(true), ...);
        allocations = count.allocations();
      }}.join();
    };

    Playback run{*doc};
    process_events();
    write(play, stop, trigger);
    CHECK(allocations == 0);
    CHECK(wait_until([&] { return stops >= 2 && sync.pendingTrigger(); }));

    // What the last tick asks does not outlive its execution
    write(play, trigger);
    run.stop();
    wait_past_burst();
    CHECK(starts == 0);
    CHECK(!sync.pendingTrigger());

    // Without its latch, the trigger has nothing to say to the interface
    disp.submit<Scenario::Command::SetTimeSyncLatchTrigger>(sync, false);
    Playback again{*doc};
    process_events();
    write(trigger);
    CHECK(allocations == 0);
    wait_past_burst();
    CHECK(!sync.pendingTrigger());
    again.stop();
  });
}

TEST_CASE(
    "Play from here queues a date, its grid and the tolerance of a late click",
    "[integration][scenario][playback][playIntervalFrom]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& box = m.createIntervalAfter(
        scenario, scenario.startEvent().states().front(),
        Scenario::Point{TimeVal::fromMsecs(9000), 0.2});
    m.commit();
    wait_for_engine();
    Playback play{*doc};
    auto comp = score::findComponent<Execution::ScenarioComponent>(scenario.components());
    REQUIRE(comp);
    auto& interval = *comp->intervals().at(box.id())->OSSIAInterval();
    const auto date = [&] { return interval.get_date().impl; };
    constexpr int64_t ms = ossia::flicks_per_millisecond<int64_t>;
    const auto from = TimeVal::fromMsecs(500);

    SECTION("Without a grid a running box jumps on the execution thread")
    {
      play.play(1990);
      REQUIRE(date() == 1990 * ms);
      comp->playIntervalFrom(box, from);
      CHECK(date() == 1990 * ms);
      play.run();
      CHECK(date() == 500 * ms);
    }
    SECTION("The next bar is ten milliseconds into a thirty millisecond tick")
    {
      play.play(1990);
      REQUIRE(date() == 1990 * ms);
      comp->playIntervalFrom(box, from, 1., 0.05);
      play.run();
      CHECK(date() == 1990 * ms);
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      play.root().tick(ossia::time_value{30 * ms}, ossia::token_request{});
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      CHECK(date() == 520 * ms);
    }
    SECTION("Twenty milliseconds late is within the fifty millisecond tolerance")
    {
      play.play(2020);
      REQUIRE(date() == 2020 * ms);
      comp->playIntervalFrom(box, from, 1., 0.05);
      CHECK(date() == 2020 * ms);
      play.run();
      CHECK(date() == 520 * ms);
    }
    play.stop();
  });
}
