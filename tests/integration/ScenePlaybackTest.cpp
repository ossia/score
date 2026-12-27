// Scenes and states while a document plays: what they ask reaches the clock of
// the interval and the inlets of the running processes in the temporal pass, at
// the sample of the state, without the GUI thread.

#include <score_test/PortsProcess.hpp>
#include <Scenario/Commands/Scene/SceneProcessCommands.hpp>
#include <ossia/dataflow/step_pattern_switch.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesModel.hpp>
#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternNode.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval.hpp>
#include <Scenario/Commands/Scenario/DuplicateInterval.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/SnapshotProcess.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/Clock/DefaultClock.hpp>
#include <Execution/ExecutionController.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QGraphicsItem>
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <ossia/dataflow/nodes/effect_lanes.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>
#include <tuple>
#include <utility>

#include "../unit/AllocCounter.hpp"

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Stepper.hpp>

using namespace Scenario::Command;
using score::test::base_interval;
using score::test::control_named;
using score::test::process_events;
using score::test::Stepper;
using values = Stepper::values;

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  REQUIRE(a);
  return *a;
}

struct Piece
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  double rate{};

  explicit Piece(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{score::test::new_document(ctx)}
      , rate(ctx.settings<Audio::Settings::Model>().getRate())
  {
  }

  const score::DocumentContext& ctx() const { return doc->context(); }
  Scenario::IntervalModel& root() const { return base_interval(*doc); }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx().commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }

  Process::ProcessModel& published(const QString& uuid = smooth_uuid)
  {
    auto p = score::test::add_process(*doc, uuid, {});
    REQUIRE(p);
    submit<Process::SetProcessScriptable>(*p, true);
    return *p;
  }

  Id<Process::Scene> scene(Scenario::IntervalModel& itv, const QString& name)
  {
    submit<AddScene>(itv, name);
    return itv.scenes()->scenes.back().id;
  }

  State::AddressAccessor of(const Process::Port& p) const
  {
    auto a = LocalTree::scriptableAddress(p);
    REQUIRE(a.isSet());
    return State::AddressAccessor{a};
  }
  State::AddressAccessor sceneAddress(
      const Scenario::IntervalModel& itv, const QString& member) const
  {
    auto a = LocalTree::scriptableAddress(itv);
    REQUIRE(a.isSet());
    return address(a.toString() + "/scene/" + member);
  }

  //! A state that is reached this many samples after the start
  Scenario::StateModel& state(double sample, double y, State::MessageList messages)
  {
    auto& scenar = score::test::base_scenario(*doc);
    Macro m{new AddProcessInNewBoxMacro, ctx()};
    auto& start = m.createState(scenar, scenar.startEvent().id(), y);
    auto& itv
        = m.createIntervalAfter(scenar, start.id(), {Stepper::samples(sample, rate), y});
    m.commit();
    auto& st = scenar.state(itv.endState());
    submit<AddMessagesToState>(st, std::move(messages));
    return st;
  }
  int commands() const { return doc->commandStack().currentIndex(); }
};

ossia::value val(float f)
{
  return ossia::value{f};
}
}

TEST_CASE(
    "a state reaches the controls of a running process at its sample",
    "[integration][scenes][states]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    auto& amount = control_named(proc, "Amount");
    auto& beta = control_named(proc, "Beta (1e only)");
    // Buffer 1 is 512 to 1023
    p.state(1000, 0.2, {{p.of(amount), 0.25f}, {p.of(beta), 5}});
    p.state(700, 0.4, {{p.of(amount), 0.75f}});

    const auto before = amount.value();
    const int commands = p.commands();
    std::vector<ossia::value> shown;
    QObject::connect(
        &amount, &Process::ControlInlet::executionValueChanged, &amount,
        [&](const ossia::value& v) { shown.push_back(v); });

    Stepper play{*p.doc};
    values got, got_beta;
    play.between = [&] {
      got = play.received(amount);
      got_beta = play.received(beta);
    };
    // The GUI thread does nothing from here on
    play.tick();
    REQUIRE(got.empty());
    play.tick();
    REQUIRE(got == values{{700 - 512, val(0.75f)}, {1000 - 512, val(0.25f)}});
    // Converted to what the control takes
    REQUIRE(got_beta == values{{1000 - 512, val(5.f)}});
    REQUIRE(shown.empty());
    play.tick();
    REQUIRE(got.empty());

    // Later, the interface shows it, and nothing comes back
    play.gui();
    // Once per state, and by the process itself
    REQUIRE(shown.size() >= 2);
    REQUIRE(shown.back() == val(0.25f));
    REQUIRE(amount.value() == before);
    REQUIRE(p.commands() == commands);
    play.tick();
    REQUIRE(got.empty());
    REQUIRE(
        score::test::published(p.ctx(), LocalTree::scriptableAddress(amount)).value()
        == val(0.25f));
  });
}

TEST_CASE(
    "a cable or an address wins over a state, as before",
    "[integration][scenes][states]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& source = p.published();
    auto& proc = p.published();
    auto& amount = control_named(proc, "Amount");
    auto& freq = control_named(proc, "Freq (1e/LP)");
    p.state(1000, 0.2, {{p.of(amount), 0.25f}, {p.of(freq), 10.f}});

    Stepper play{*p.doc};
    play.tick();
    // While it plays: the state is made again without the inlet
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*p.doc);
    p.submit<Dataflow::CreateCable>(
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *source.outlets()[0], amount);
    values got, got_freq;
    play.between = [&] {
      got = play.received(amount);
      got_freq = play.received(freq);
    };
    play.tick();
    REQUIRE(got.empty());
    REQUIRE(got_freq == values{{1000 - 512, val(10.f)}});
  });
}

TEST_CASE(
    "a process removed while playing leaves the states that set it",
    "[integration][scenes][states]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    auto& kept = p.published();
    auto& amount = control_named(kept, "Amount");
    p.state(
        1000, 0.2,
        {{p.of(control_named(proc, "Amount")), 0.25f}, {p.of(amount), 0.5f}});

    Stepper play{*p.doc};
    play.tick();
    p.submit<RemoveProcessFromInterval>(p.root(), proc.id());
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();
    REQUIRE(got == values{{1000 - 512, val(0.5f)}});
    // Back with undo, in a state that waits for it
    p.doc->commandStack().undo();
    process_events();
    play.tick();
    play.gui();
  });
}

TEST_CASE(
    "a state changes the scene, whose own state sets every control on that sample",
    "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    auto& amount = control_named(proc, "Amount");
    auto& beta = control_named(proc, "Beta (1e only)");
    const auto verse = p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    p.submit<SetSceneMessages>(
        p.root(), chorus,
        State::MessageList{{p.of(amount), 0.25f}, {p.of(beta), 5.f}});
    p.submit<SetSceneMessages>(
        p.root(), verse,
        State::MessageList{
            {p.of(amount), 0.75f},
            // Refused: it could go on forever
            {p.sceneAddress(p.root(), "launch"), std::string{"Chorus"}}});
    p.state(1000, 0.2, {{p.sceneAddress(p.root(), "launch"), std::string{"Chorus"}}});
    p.state(1600, 0.4, {{p.sceneAddress(p.root(), "previous"), ossia::impulse{}}});
    const int commands = p.commands();

    Stepper play{*p.doc};
    values got, got_beta;
    play.between = [&] {
      got = play.received(amount);
      got_beta = play.received(beta);
    };
    play.tick();
    REQUIRE(got.empty());
    play.tick();
    REQUIRE(got == values{{1000 - 512, val(0.25f)}});
    REQUIRE(got_beta == values{{1000 - 512, val(5.f)}});
    play.gui();
    REQUIRE(p.root().sceneStatus().running);
    REQUIRE(p.root().sceneStatus().current == chorus);
    REQUIRE(p.root().sceneStatus().asker == Process::SceneAsker::State);
    play.tick();
    REQUIRE(got.empty());
    play.tick();
    REQUIRE(got == values{{1600 - 3 * 512, val(0.75f)}});
    play.tick();
    play.gui();
    REQUIRE(p.root().sceneStatus().current == verse);
    REQUIRE(p.root().sceneStatus().refused == 1);
    REQUIRE(p.commands() == commands);
    play.stop();
    REQUIRE(!p.root().sceneStatus().running);
    REQUIRE(!p.root().sceneStatus().current);
  });
}

TEST_CASE("a snapshot of a process, recalled by a scene", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    std::vector<const Process::ControlInlet*> controls;
    for(auto inlet : proc.inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(inlet))
        controls.push_back(c);
    REQUIRE(controls.size() >= 5);

    const auto scene = p.scene(p.root(), "Preset");
    State::MessageList snapshot;
    for(auto c : controls)
      snapshot.push_back({p.of(*c), c->value()});
    p.submit<SetSceneMessages>(p.root(), scene, snapshot);
    p.state(1000, 0.2, {{p.sceneAddress(p.root(), "launch"), 0}});

    Stepper play{*p.doc};
    play.tick();
    std::vector<values> got;
    play.between = [&] {
      for(auto c : controls)
        got.push_back(play.received(*c));
    };
    play.tick();
    REQUIRE(got.size() == controls.size());
    for(std::size_t i = 0; i < controls.size(); i++)
    {
      INFO(controls[i]->name().toStdString());
      CHECK(got[i] == values{{1000 - 512, controls[i]->value()}});
    }
  });
}

TEST_CASE("scenes launched while playing, from the interface or an address", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& amount = control_named(p.published(), "Amount");
    const auto verse = p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    p.submit<SetSceneMessages>(p.root(), verse, State::MessageList{{p.of(amount), 0.1f}});
    const int commands = p.commands();

    auto param = [&](const QString& member) -> ossia::net::parameter_base& {
      return score::test::published(p.ctx(), p.sceneAddress(p.root(), member).address);
    };

    // Not playing: nothing to launch
    score::test::push_from_thread(param("launch"), std::string{"Verse"});
    REQUIRE(!p.root().sceneStatus().running);

    Stepper play{*p.doc};
    // The first play sets the address of the main output
    const auto json = toJson(p.root());
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();

    Process::SceneRequest r;
    r.scene = 0;
    r.asker = Process::SceneAsker::Interface;
    r.quantization = 0.;
    p.root().sceneRequested(r);
    play.tick();
    REQUIRE(got == values{{0, val(0.1f)}});
    play.gui();
    REQUIRE(p.root().sceneStatus().current == verse);
    REQUIRE(p.root().sceneStatus().asker == Process::SceneAsker::Interface);
    REQUIRE(param("current").value() == ossia::value{std::string{"Verse"}});

    // At the next bar
    p.submit<SetSceneSettings>(p.root(), std::optional{1.}, std::chrono::milliseconds{});
    score::test::push_from_thread(param("next"), ossia::impulse{});
    play.tick();
    play.gui();
    REQUIRE(p.root().sceneStatus().current == verse);
    REQUIRE(p.root().sceneStatus().pending == chorus);
    REQUIRE(p.root().sceneStatus().pendingAsker == Process::SceneAsker::Remote);
    REQUIRE(param("pending").value() == ossia::value{std::string{"Chorus"}});
    for(int i = 0; i < 2 * p.rate / 512 + 1; i++)
      play.tick();
    play.gui();
    REQUIRE(p.root().sceneStatus().current == chorus);
    REQUIRE(!p.root().sceneStatus().pending);

    // One more command than before: the settings
    REQUIRE(p.commands() == commands + 1);
    p.doc->commandStack().undo();
    REQUIRE(toJson(p.root()) == json);
  });
}

TEST_CASE("the late tolerance of the scenes is obeyed as soon as it is changed", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.published();
    const auto verse = p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    const auto tolerance = [&](int ms) {
      p.submit<SetSceneSettings>(
          p.root(), std::optional{1.}, std::chrono::milliseconds{ms});
    };
    tolerance(0);
    Stepper play{*p.doc};
    // Some 100 ms after the bar
    for(int i = 0; i < 0.1 * p.rate / 512; i++)
      play.tick();

    const auto launch = [&](const char* name) {
      Process::SceneRequest r;
      r.scene = std::string{name};
      p.root().sceneRequested(r);
      play.tick();
      play.gui();
      return p.root().sceneStatus();
    };
    auto st = launch("Verse");
    CHECK(!st.current);
    CHECK(st.pending == verse);

    tolerance(500);
    st = launch("Chorus");
    CHECK(st.current == chorus);
    CHECK(!st.pending);

    tolerance(0);
    st = launch("Verse");
    CHECK(st.current == chorus);
    CHECK(st.pending == verse);
  });
}

TEST_CASE("a scene waits for its own quantization, the others for the bar", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.published();
    const auto verse = p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    p.submit<SetSceneSettings>(p.root(), std::optional{1.}, std::chrono::milliseconds{0});
    p.submit<SetSceneLaunch>(p.root(), chorus, std::optional{0.}, std::nullopt);
    Stepper play{*p.doc};
    for(int i = 0; i < 0.1 * p.rate / 512; i++)
      play.tick();
    const auto launch = [&](const char* name) {
      Process::SceneRequest r;
      r.scene = std::string{name};
      p.root().sceneRequested(r);
      play.tick();
      play.gui();
      return p.root().sceneStatus();
    };
    auto st = launch("Verse");
    CHECK(!st.current);
    CHECK(st.pending == verse);
    st = launch("Chorus");
    CHECK(st.current == chorus);
    CHECK(!st.pending);

    // Changed while it plays; the tolerance too
    p.submit<SetSceneLaunch>(p.root(), chorus, std::nullopt, std::nullopt);
    p.submit<SetSceneLaunch>(
        p.root(), verse, std::nullopt, std::chrono::milliseconds{500});
    process_events();
    st = launch("Verse");
    CHECK(st.current == verse);
    st = launch("Chorus");
    CHECK(st.current == verse);
    CHECK(st.pending == chorus);
  });
}

TEST_CASE("scenes edited while playing", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& amount = control_named(p.published(), "Amount");
    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();

    auto launch = [&](const char* name) {
      Process::SceneRequest r;
      r.scene = std::string{name};
      r.quantization = 0.;
      p.root().sceneRequested(r);
      play.tick();
      play.gui();
    };

    const auto verse = p.scene(p.root(), "Verse");
    p.submit<SetSceneMessages>(p.root(), verse, State::MessageList{{p.of(amount), 0.1f}});
    launch("Verse");
    REQUIRE(got == values{{0, val(0.1f)}});
    p.submit<SetSceneMessages>(p.root(), verse, State::MessageList{{p.of(amount), 0.2f}});
    launch("Verse");
    REQUIRE(got == values{{0, val(0.2f)}});
    p.submit<RenameScene>(p.root(), verse, QStringLiteral("Couplet"));
    launch("Couplet");
    REQUIRE(got == values{{0, val(0.2f)}});
    p.submit<RemoveScene>(p.root(), verse);
    play.tick();
    play.gui();
    REQUIRE(!p.root().sceneStatus().running);
    p.doc->commandStack().undo();
    process_events();
    launch("Couplet");
    REQUIRE(got == values{{0, val(0.2f)}});
  });
}

TEST_CASE("changing scene does not allocate in the temporal pass", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    auto& amount = control_named(proc, "Amount");
    auto& beta = control_named(proc, "Beta (1e only)");
    p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    p.submit<SetSceneMessages>(
        p.root(), chorus,
        State::MessageList{{p.of(amount), 0.25f}, {p.of(beta), 5.f}});
    const auto launch = p.sceneAddress(p.root(), "launch");
    p.state(1000, 0.2, {{launch, std::string{"Chorus"}}});
    p.state(3000, 0.4, {{launch, std::string{"Chorus"}}});

    Stepper play{*p.doc};
    int allocations = 0;
    for(int i = 0; i < 8; i++)
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      play.plug.runAllCommands();
      {
        alloc_counter::scope scope;
        play.temporal();
        allocations = scope.allocations();
      }
      // The first change makes what the next ones use
      if(i >= 3)
        CHECK(allocations == 0);
      if(i == 5)
        CHECK(play.received(amount) == values{{3000 - 5 * 512, val(0.25f)}});
      play.graph();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
  });
}

TEST_CASE("closing a document whose scenes play", "[integration][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& amount = control_named(p.published(), "Amount");
    const auto verse = p.scene(p.root(), "Verse");
    p.submit<SetSceneMessages>(p.root(), verse, State::MessageList{{p.of(amount), 0.1f}});
    p.state(1000, 0.2, {{p.sceneAddress(p.root(), "launch"), 0}});
    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();
    CHECK(got.empty());
    play.tick();
    CHECK(got == values{{1000 - 512, val(0.1f)}});
    play.tick();
    ctx.docManager.forceCloseDocument(ctx, *p.doc);
    process_events();
    CHECK_FALSE(play.alive);
    CHECK(ctx.docManager.documents().empty());
  });
}

namespace
{
void follow(
    Piece& p, const Process::Inlet& inlet, const Scenario::IntervalModel& itv,
    std::initializer_list<std::pair<const char*, ossia::value>> values,
    std::optional<ossia::value> otherwise = {})
{
  Process::SceneFollow f;
  f.setScenes(score::IDocument::unsafe_path(itv), *itv.scenes());
  for(const auto& [name, v] : values)
    f.values.insert({itv.scenes()->find(QString::fromLatin1(name))->id, v});
  f.otherwise = std::move(otherwise);
  p.submit<Process::SetSceneFollow>(inlet, std::move(f));
}

void launch(Scenario::IntervalModel& itv, ossia::value scene, double rate = 0.)
{
  Process::SceneRequest r;
  r.scene = std::move(scene);
  r.quantization = rate;
  r.asker = Process::SceneAsker::Interface;
  itv.sceneRequested(r);
}
}

TEST_CASE("a control that follows the scenes shows the value that plays", "[integration][scenes][follow]")
{
  // A knob, and one that maps its value itself
  const auto [uuid, name, played] = GENERATE(
      std::tuple{smooth_uuid, "Amount", 0.12f},
      std::tuple{
          QStringLiteral("8e768065-4c9b-4cb2-aee3-e48a605b05de"), "Cutoff", 8000.f});
  CAPTURE(name);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published(uuid);
    auto& amount = control_named(proc, name);
    p.scene(p.root(), "Verse");
    auto factory = ctx.interfaces<Process::PortFactoryList>().get(amount.concreteKey());
    REQUIRE(factory);
    QObject context;
    const std::unique_ptr<QGraphicsItem> item{
        factory->makeControlItem(amount, p.ctx(), nullptr, &context)};
    REQUIRE(item);
    const auto number = [&] {
      QImage img{40, 60, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QPainter painter{&img};
      const QStyleOptionGraphicsItem opt;
      item->paint(&painter, &opt, nullptr);
      return img.copy(0, 26, 40, 34);
    };
    const auto edited = number();
    const auto shows = [&] {
      Stepper play{*p.doc};
      launch(p.root(), 0);
      play.tick();
      play.gui();
      return number();
    };

    const auto value = amount.value();
    follow(p, amount, p.root(), {{"Verse", played}});
    const int commands = p.commands();
    CHECK(shows() != edited);
    proc.resetExecution();
    CHECK(number() == edited);
    CHECK(amount.value() == value);
    CHECK(p.commands() == commands);

    p.submit<Process::SetSceneFollow>(amount, std::nullopt);
    amount.executionValueChanged(played);
    CHECK(number() == edited);
  });
}

TEST_CASE("three inlets that follow the scene change on one sample", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = control_named(p.published(), "Amount");
    // Not published: it needs no address
    auto other = score::test::add_process(*p.doc, smooth_uuid, {});
    REQUIRE(other);
    auto& b = control_named(*other, "Freq (1e/LP)");
    auto& c = control_named(p.published(), "Beta (1e only)");
    p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    follow(p, a, p.root(), {{"Verse", 0.1f}, {"Chorus", 0.2f}});
    follow(p, b, p.root(), {{"Verse", 10.f}, {"Chorus", 20.f}});
    follow(p, c, p.root(), {{"Verse", 1.f}}, ossia::value{2.f});
    // The state of the scene comes last
    p.submit<SetSceneMessages>(p.root(), chorus, State::MessageList{{p.of(a), 0.9f}});
    p.state(1000, 0.2, {{p.sceneAddress(p.root(), "launch"), std::string{"Chorus"}}});
    const int commands = p.commands();

    Stepper play{*p.doc};
    // The first play sets the address of the main output
    const auto json = toJson(p.root());
    values got[3];
    play.between = [&] {
      got[0] = play.received(a);
      got[1] = play.received(b);
      got[2] = play.received(c);
    };
    launch(p.root(), 0);
    play.tick();
    REQUIRE(got[0] == values{{0, val(0.1f)}});
    REQUIRE(got[1] == values{{0, val(10.f)}});
    REQUIRE(got[2] == values{{0, val(1.f)}});
    play.tick();
    constexpr int at = 1000 - 512;
    REQUIRE(got[0] == values{{at, val(0.2f)}, {at, val(0.9f)}});
    REQUIRE(got[1] == values{{at, val(20.f)}});
    REQUIRE(got[2] == values{{at, val(2.f)}});
    play.tick();
    REQUIRE(got[0].empty());
    REQUIRE(got[1].empty());

    play.gui();
    REQUIRE(p.commands() == commands);
    REQUIRE(toJson(p.root()) == json);
  });
}

TEST_CASE("text and lists follow the scene", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published(QStringLiteral("25c64b87-a44a-4fed-9f60-0a48906fd3ec"));
    auto& text = control_named(proc, "Expression");
    auto& list = *proc.inlets().front();
    REQUIRE(!qobject_cast<Process::ControlInlet*>(&list));
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");
    using vals = std::vector<ossia::value>;
    const std::string longer = "x + " + std::string(3000, '1');
    const ossia::value nested{vals{1, std::string(200, 'a'), vals{0.5f, longer}}};
    const ossia::value other{vals{std::string(500, 'b')}};
    follow(p, text, p.root(), {{"Verse", std::string{"x"}}, {"Chorus", longer}});
    follow(p, list, p.root(), {{"Verse", nested}, {"Chorus", other}});

    Stepper play{*p.doc};
    for(int i = 0; i < 10; i++)
    {
      const int scene = i % 2;
      launch(p.root(), scene);
      values got_text, got_list;
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      play.plug.runAllCommands();
      int allocations = 0;
      {
        alloc_counter::scope scope;
        play.temporal();
        allocations = scope.allocations() + scope.frees();
      }
      got_text = play.received(text);
      got_list = play.received(list);
      play.graph();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      play.gui();
      REQUIRE(got_text == values{{0, ossia::value{scene ? longer : std::string{"x"}}}});
      REQUIRE(got_list == values{{0, scene ? other : nested}});
      REQUIRE(
          score::test::published(p.ctx(), LocalTree::scriptableAddress(text)).value()
          == got_text[0].second);
      if(i >= 3)
        CHECK(allocations == 0);
    }
  });
}

TEST_CASE("a text that follows the scene stays until the interface has it", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    // One reads its address in each buffer, the other when something comes
    const bool script = GENERATE(true, false);
    const bool state = GENERATE(true, false);
    CAPTURE(script, state);
    auto& proc = p.published(
        script ? QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0")
               : QStringLiteral("25c64b87-a44a-4fed-9f60-0a48906fd3ec"));
    if(script)
      p.submit<JS::EditScript>(
          *qobject_cast<JS::ProcessModel*>(&proc),
          JS::QmlSource{
              "import Score\nScript {\n  LineEdit { objectName: \"Expression\" }\n"
              "  tick: function(token, state) { }\n}\n",
              {}},
          p.ctx());
    auto& text = control_named(proc, "Expression");
    const std::string first = "x + " + std::string(100, '1');
    const std::string second = "x + " + std::string(200, '2');
    const std::string third = "x + " + std::string(300, '3');
    p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    follow(p, text, p.root(), {{"Verse", first}, {"Chorus", second}});
    if(state)
      p.submit<SetSceneMessages>(
          p.root(), chorus, State::MessageList{{p.of(text), third}});

    Stepper play{*p.doc};
    const auto inAddress = [&] {
      return score::test::published(p.ctx(), LocalTree::scriptableAddress(text)).value();
    };
    // What the node runs with: its inlet, or else the address
    REQUIRE(play.port(text).is_event != script);
    ossia::value res;
    const auto used = [&] {
      play.between = [&] {
        if(const auto got = play.received(text); !got.empty())
          res = got.back().second;
        else if(script)
          res = inAddress();
      };
      play.tick();
      return res;
    };
    launch(p.root(), 0);
    CHECK(used() == ossia::value{first});
    CHECK(used() == ossia::value{first});
    play.gui();
    CHECK(inAddress() == ossia::value{first});
    CHECK(used() == ossia::value{first});

    const ossia::value expected{state ? third : second};
    launch(p.root(), 1);
    for(int i = 0; i < 4; i++)
      CHECK(used() == expected);
    play.gui();
    CHECK(inAddress() == expected);
    CHECK(used() == expected);

    // Then the address has the last word, as for any other control
    const ossia::value other{std::string{"x * 2"}};
    score::test::published(p.ctx(), LocalTree::scriptableAddress(text)).push_value(other);
    for(int i = 0; i < 3; i++)
    {
      if(script)
        CHECK(used() == other);
      play.gui();
      CHECK(inAddress() == other);
    }
  });
}

TEST_CASE("an inlet follows the scenes around its box, or those of the box if it has its own", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");

    auto& scenar = score::test::base_scenario(*p.doc);
    Macro m{new AddProcessInNewBoxMacro, p.ctx()};
    auto& before = m.createIntervalAfter(
        scenar, scenar.startEvent().states().front(),
        {Stepper::samples(1000, p.rate), 0.3});
    auto& late = m.createIntervalAfter(
        scenar, before.endState(), {Stepper::samples(100000, p.rate), 0.3});
    auto proc = m.createProcess(
        late, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    m.commit();
    REQUIRE(proc);
    auto& amount = control_named(*proc, "Amount");
    const bool own = GENERATE(false, true);
    if(own)
    {
      p.submit<SetSceneLevel>(late, Scenario::SceneLevel::Own);
      p.submit<AddSceneMarker>(
          late, TimeVal::zero(), late.scenes()->scenes.back().id);
    }
    auto& holder = own ? late : p.root();
    follow(p, amount, holder, {{"Verse", 0.1f}, {"Chorus", 0.2f}});

    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    launch(p.root(), 1);
    play.tick();
    REQUIRE(got.empty());
    play.tick();
    // The scene that plays when the box starts
    REQUIRE(got == values{{1000 - 512, val(0.2f)}});
    play.tick();
    REQUIRE(got.empty());
    launch(p.root(), 0);
    play.tick();
    REQUIRE(got == (own ? values{} : values{{0, val(0.1f)}}));
    launch(late, 0);
    play.tick();
    REQUIRE(got == (own ? values{{0, val(0.1f)}} : values{}));
  });
}

TEST_CASE("the table and the scenes are edited while playing", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& amount = control_named(p.published(), "Amount");
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");

    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    launch(p.root(), 1);
    play.tick();
    REQUIRE(got.empty());

    follow(p, amount, p.root(), {{"Verse", 0.1f}, {"Chorus", 0.2f}});
    play.tick();
    REQUIRE(got == values{{0, val(0.2f)}});
    play.tick();
    REQUIRE(got.empty());

    // The next launch uses the new table
    follow(p, amount, p.root(), {{"Verse", 0.3f}, {"Chorus", 0.2f}});
    play.tick();
    launch(p.root(), 0);
    play.tick();
    REQUIRE(got == values{{0, val(0.3f)}});

    // An address does not take over
    p.submit<Process::ChangePortAddress>(amount, address("dev:/foo"));
    launch(p.root(), 1);
    play.tick();
    REQUIRE(got == values{{0, val(0.2f)}});

    std::optional off{*amount.savedSceneFollow()};
    off->enabled = false;
    p.submit<Process::SetSceneFollow>(amount, off);
    launch(p.root(), 0);
    play.tick();
    REQUIRE(got.empty());
    p.doc->commandStack().undo();
    process_events();
    play.tick();
    REQUIRE(got == values{{0, val(0.3f)}});
    launch(p.root(), 1);
    play.tick();

    // The process goes, and the scenes go on
    auto& proc = *safe_cast<Process::ProcessModel*>(amount.parent());
    play.between = {};
    p.submit<RemoveProcessFromInterval>(p.root(), proc.id());
    launch(p.root(), 0);
    play.tick();
    play.gui();
    REQUIRE(p.root().sceneStatus().current == p.root().scenes()->scenes[0].id);
  });
}

namespace
{
template <typename T>
T& sequencer(Piece& p)
{
  auto proc = score::test::add_process(
      *p.doc,
      QString::fromUtf8(
          score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl())),
      {});
  REQUIRE(proc);
  return static_cast<T&>(*proc);
}

template <typename T>
void followThem(Piece& p, const T& m)
{
  REQUIRE(!Scenario::followsScenes(*m.patternSelect));
  Scenario::toggleFollowsScenes(*m.patternSelect, p.ctx());
  REQUIRE(Scenario::followsScenes(*m.patternSelect));
}

//! Two patterns named as the scenes, in the other order
Patternist::ProcessModel& patterns(Piece& p)
{
  auto& m = sequencer<Patternist::ProcessModel>(p);
  auto list = m.patterns();
  list.resize(2, list[0]);
  list[0].name = "Chorus";
  list[1].name = "Verse";
  m.setPatterns(list);
  return m;
}
EffectSequencer::Model& effects(Piece& p)
{
  auto& m = sequencer<EffectSequencer::Model>(p);
  addLane(m, -1, EffectSequencer::laneGraphKey(), {}, p.ctx());
  auto list = m.patterns();
  list.resize(2, list[0]);
  list[0].name = "Chorus";
  list[1].name = "Verse";
  p.submit<EffectSequencer::EditPatterns>(m, list);
  return m;
}

//! The table the menu proposes
void followAsOffered(Piece& p, const Process::Inlet& inlet)
{
  auto& itv = p.root();
  p.submit<Process::SetSceneFollow>(
      inlet,
      Process::makeFollow(inlet, score::IDocument::unsafe_path(itv), *itv.scenes()));
}

Messages::ProcessModel& messages(
    Piece& p, std::vector<std::pair<double, State::Message>> content)
{
  auto proc = score::test::add_process(
      *p.doc, QStringLiteral("6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"), {});
  REQUIRE(proc);
  auto& m = static_cast<Messages::ProcessModel&>(*proc);
  Messages::DatedMessages all;
  for(auto& [sample, msg] : content)
    all.push_back({Stepper::samples(sample, p.rate), std::move(msg), {}});
  p.submit<Messages::EditMessages>(m, Messages::addMessages(m, all));
  return m;
}
}

TEST_CASE(
    "a pattern, effects and a control change with the scene on one sample",
    "[integration][scenes][follow][sequencers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& notes = patterns(p);
    auto& fx = effects(p);
    auto& amount = control_named(p.published(), "Amount");
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");

    // By the names of the patterns, not in order
    followAsOffered(p, *notes.patternSelect);
    followAsOffered(p, *fx.patternSelect);
    const auto values_of = [&](const Process::Inlet& inlet) {
      auto& itv = p.root();
      return Process::resolveFollow(
                 inlet, *inlet.sceneFollow(), score::IDocument::unsafe_path(itv),
                 *itv.scenes())
          .values;
    };
    const auto table = values_of(*notes.patternSelect);
    REQUIRE(table.at(p.root().scenes()->scenes[0].id) == ossia::value{1});
    REQUIRE(table.at(p.root().scenes()->scenes[1].id) == ossia::value{0});
    REQUIRE(values_of(*fx.patternSelect) == table);
    follow(p, amount, p.root(), {{"Verse", 0.1f}, {"Chorus", 0.2f}});
    // They would wait for a bar
    notes.switchQuantification->setValue(1.f);
    fx.quantization->setValue(1.f);

    p.state(1000, 0.2, {{p.sceneAddress(p.root(), "launch"), std::string{"Chorus"}}});
    p.state(2000, 0.4, {{p.sceneAddress(p.root(), "launch"), std::string{"Verse"}}});

    Stepper play{*p.doc};
    const auto node = [&]<typename T>(const Process::Inlet& inlet, T*) {
      auto& inlets = play.plug.context().setup.inlets;
      auto n = dynamic_cast<T*>(
          inlets.at(const_cast<Process::Inlet*>(&inlet)).first.get());
      REQUIRE(n);
      return n;
    };
    const auto& midi
        = node(*notes.patternSelect, (Patternist::pattern_node*)nullptr)->shown;
    const auto& grid
        = node(*fx.patternSelect, (ossia::effect_grid_node*)nullptr)->shown;
    values got[3];
    play.between = [&] {
      got[0] = play.received(*notes.patternSelect);
      got[1] = play.received(*fx.patternSelect);
      got[2] = play.received(amount);
    };
    play.tick();
    play.tick();
    constexpr int at = 1000 - 512;
    CHECK(got[0] == values{{at, ossia::value{0}}});
    CHECK(got[1] == values{{at, ossia::value{0}}});
    CHECK(got[2] == values{{at, val(0.2f)}});
    play.tick();
    play.tick();
    CHECK(got[0] == values{{2000 - 3 * 512, ossia::value{1}}});
    CHECK(got[1] == values{{2000 - 3 * 512, ossia::value{1}}});
    CHECK(got[2] == values{{2000 - 3 * 512, val(0.1f)}});
    play.tick();
    CHECK(midi.pattern == 1);
    CHECK(midi.pending == -1);
    CHECK(grid.pattern == 1);
    CHECK(grid.pending == -1);

    // While it plays: without following, Quantization is for the pattern again
    p.submit<Process::SetSceneFollow>(*notes.patternSelect, std::nullopt);
    p.submit<Process::SetSceneFollow>(*fx.patternSelect, std::nullopt);
    play.tick();
    for(int pattern : {1, 0})
    {
      notes.patternSelect->setValue(pattern);
      fx.patternSelect->setValue(pattern);
    }
    play.tick();
    play.tick();
    CHECK(midi.pattern == 1);
    CHECK(midi.pending == 0);
    CHECK(grid.pattern == 1);
    CHECK(grid.pending == 0);

    // And with it, no more
    p.doc->commandStack().undo();
    p.doc->commandStack().undo();
    process_events();
    launch(p.root(), std::string{"Chorus"});
    play.tick();
    play.tick();
    CHECK(midi.pattern == 0);
    CHECK(grid.pattern == 0);
  });
}

TEMPLATE_TEST_CASE(
    "a sequencer as it is made shows the pattern of the scene that plays",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    for(auto name : {"A", "B"})
      p.scene(p.root(), name);
    REQUIRE(Scenario::followsScenes(*m.patternSelect));
    REQUIRE(m.patterns().size() == 2);
    REQUIRE(Scenario::scenePatterns(*m.patternSelect) == std::vector{0, 1});
    m.showPattern(1);
    {
      Stepper play{*p.doc};
      play.tick();
      play.gui();
      for(int scene : {0, 1, 0, 1})
      {
        CAPTURE(scene);
        launch(p.root(), scene);
        play.tick();
        play.tick();
        play.gui();
        CHECK(m.shownPattern() == scene);
      }
      play.plug.baseScenario()->baseInterval().stop();
    }
    process_events();
    CHECK(m.shownPattern() == m.currentPattern());
  });
}

TEMPLATE_TEST_CASE(
    "a sequencer whose box is over shows that nothing plays, while the score goes on",
    "[integration][scenes][sequencers][controller]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(1. * p.rate, 0.3, {});
    auto& box = scenar.interval(*end.previousInterval());
    Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
    auto proc = macro.createProcessInNewSlot(
        box, Metadata<ConcreteKey_k, TestType>::get(), QString{});
    macro.commit();
    REQUIRE(proc);
    auto& m = static_cast<TestType&>(*proc);
    auto list = m.patterns();
    list.resize(2, list[0]);
    editPatterns(p, m, list);
    int playing = -1;
    if constexpr(std::is_same_v<TestType, EffectSequencer::Model>)
    {
      m.quantization->setValue(0.f);
      QObject::connect(&m, &TestType::playingChanged, &m, [&] {
        playing = m.playing().pattern;
      });
    }
    else
    {
      m.switchQuantification->setValue(0.f);
      QObject::connect(
          &m, &TestType::execPattern, &m, [&](int current, int) { playing = current; });
    }

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    // The second time as well
    for(int run : {0, 1})
    {
      CAPTURE(run);
      exec.request_play_global(true);
      REQUIRE(score::test::spin_until([&] { return box.executing() && playing == 0; }));
      m.askPattern(1);
      REQUIRE(score::test::spin_until([&] { return playing == 1; }, 900));
      CHECK(m.shownPattern() == 1);
      REQUIRE(score::test::spin_until([&] { return !box.executing(); }));
      score::test::spin(200);
      CHECK(p.root().executing());
      CHECK(playing == -1);
      CHECK(m.shownPattern() == m.currentPattern());
      exec.request_stop();
      REQUIRE(score::test::spin_until([&] { return !p.root().executing(); }));
      score::test::spin(100);
    }
  });
}

TEST_CASE(
    "new sequencers play the pattern of the scene",
    "[integration][scenes][follow][sequencers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& notes = patterns(p);
    auto& fx = effects(p);
    // They would wait for a bar
    notes.switchQuantification->setValue(1.f);
    fx.quantization->setValue(1.f);

    using both = std::pair<int, int>;
    both midi;
    Stepper play{*p.doc};
    const auto shown = [&] { return std::pair{notes.shownPattern(), fx.shownPattern()}; };
    const auto plays = [&] { return fx.playing().pattern; };
    QObject::connect(
        &notes, &Patternist::ProcessModel::execPattern, &notes,
        [&](int current, int pending) { midi = {current, pending}; });
    play.tick();
    play.gui();
    CHECK(shown() == both{0, 0});
    CHECK(!Scenario::followsScenes(*notes.patternSelect));

    // Without scenes: the quantization of the sequencer
    notes.setCurrentPattern(1);
    fx.setCurrentPattern(1);
    play.tick();
    play.gui();
    CHECK(plays() == 0);
    CHECK(fx.playing().pending == 1);
    CHECK(midi.first == 0);
    CHECK(midi.second == 1);
    notes.setCurrentPattern(0);
    fx.setCurrentPattern(0);
    play.tick();
    play.gui();

    // With some, added while it plays: with several patterns, only once it is asked
    p.scene(p.root(), "Chorus");
    p.scene(p.root(), "Verse");
    CHECK(!Scenario::followsScenes(*notes.patternSelect));
    CHECK(!Scenario::followsScenes(*fx.patternSelect));
    followThem(p, notes);
    followThem(p, fx);
    play.gui();
    const int commands = p.commands();
    const auto json = toJson(p.root());
    launch(p.root(), 1);
    play.tick();
    play.tick();
    play.gui();
    CHECK(plays() == 1);
    CHECK(shown() == both{1, 1});
    launch(p.root(), 0);
    play.tick();
    play.tick();
    play.gui();
    CHECK(plays() == 0);
    CHECK(shown() == both{0, 0});

    // What is looked at meanwhile is not what plays, nor in the document
    launch(p.root(), 1);
    play.tick();
    play.tick();
    play.gui();
    notes.showPattern(0);
    fx.showPattern(0);
    play.tick();
    play.gui();
    CHECK(shown() == both{0, 0});
    CHECK(plays() == 1);
    CHECK(notes.currentPattern() == 0);
    CHECK(fx.currentPattern() == 0);
    CHECK(p.commands() == commands);
    CHECK(toJson(p.root()) == json);

    CHECK(midi.first == 1);
    // A click on the pattern that the document selects asks for it too, and
    // waits: only the scenes chose when
    notes.askPattern(0);
    fx.askPattern(0);
    play.tick();
    play.gui();
    CHECK(plays() == 1);
    CHECK(fx.playing().pending == 0);
    CHECK(midi.first == 1);
    CHECK(midi.second == 0);
    notes.askPattern(1);
    fx.askPattern(1);
    play.tick();
    play.gui();
    CHECK(fx.playing().pending == -1);
    CHECK(p.commands() == commands);
    CHECK(toJson(p.root()) == json);

    // The names of the patterns do not count
    auto list = fx.patterns();
    list[1].name = "Other";
    list.push_back(list[0]);
    list[2].name = "Verse";
    p.submit<EffectSequencer::EditPatterns>(fx, list);
    play.tick();
    play.tick();
    play.gui();
    CHECK(plays() == 1);

    // Not anymore
    Scenario::toggleFollowsScenes(*fx.patternSelect, p.ctx());
    CHECK(!Scenario::followsScenes(*fx.patternSelect));
    process_events();
    launch(p.root(), 0);
    play.tick();
    play.tick();
    play.gui();
    CHECK(plays() == 1);
    Scenario::toggleFollowsScenes(*fx.patternSelect, p.ctx());
    process_events();
    play.tick();
    play.tick();
    play.gui();
    CHECK(plays() == 0);
  });
}

TEST_CASE("following the scenes is saved, and off in older documents", "[integration][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& notes = patterns(p);
    auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const auto load = [&](const QByteArray& json) {
      const auto doc = readJson(json);
      auto copy = deserialize_interface(
          factories, JSONObject::Deserializer{doc}, p.ctx(), p.doc);
      REQUIRE(copy);
      return std::unique_ptr<Patternist::ProcessModel>{
          safe_cast<Patternist::ProcessModel*>(copy)};
    };
    QByteArray json = toJson(static_cast<const Process::ProcessModel&>(notes));
    {
      const auto copy = load(json);
      REQUIRE(copy->patternSelect->savedSceneFollow());
      CHECK(copy->patternSelect->savedSceneFollow()->automatic);
    }
    const QByteArray follow = "\"SceneFollow\":{\"Automatic\":true}";
    REQUIRE(json.contains(follow));
    json.replace(QByteArray{"," + follow}, QByteArray{});
    CHECK(!json.contains(follow));
    CHECK(!load(json)->patternSelect->savedSceneFollow());
  });
}

TEST_CASE(
    "messages launch a scene and set controls at their own sample",
    "[integration][scenes][messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& proc = p.published();
    auto& amount = control_named(proc, "Amount");
    auto& beta = control_named(proc, "Beta (1e only)");
    auto& freq = control_named(proc, "Freq (1e/LP)");
    p.scene(p.root(), "Verse");
    const auto chorus = p.scene(p.root(), "Chorus");
    follow(p, amount, p.root(), {{"Verse", 0.1f}, {"Chorus", 0.2f}});
    const auto launch = p.sceneAddress(p.root(), "launch");
    auto& m = messages(
        p, {{700, {p.of(beta), 5}},
            {1000, {launch, std::string{"Chorus"}}},
            {1010, {p.of(beta), 6}},
            {1600, {p.sceneAddress(p.root(), "previous"), ossia::impulse{}}},
            {1600, {launch, std::string{"Nothing"}}}});
    const auto before = beta.value();
    const int commands = p.commands();
    std::vector<ossia::value> shown;
    QObject::connect(
        &beta, &Process::ControlInlet::executionValueChanged, &beta,
        [&](const ossia::value& v) { shown.push_back(v); });

    Stepper play{*p.doc};
    values got, got_beta, got_freq;
    play.between = [&] {
      got = play.received(amount);
      got_beta = play.received(beta);
      got_freq = play.received(freq);
    };
    play.tick();
    CHECK(got_beta.empty());
    play.tick();
    CHECK(got_beta == values{{700 - 512, val(5.f)}, {1010 - 512, val(6.f)}});
    CHECK(got == values{{1000 - 512, val(0.2f)}});
    CHECK(shown.empty());
    play.gui();
    CHECK(p.root().sceneStatus().current == chorus);
    REQUIRE(!shown.empty());
    CHECK(shown.back() == val(6.f));
    CHECK(beta.value() == before);
    play.tick();
    CHECK(got_beta.empty());
    play.tick();
    CHECK(got == values{{1600 - 3 * 512, val(0.1f)}});
    CHECK(p.commands() == commands);

    // Edited while it plays
    p.submit<Messages::EditMessages>(
        m, Messages::addMessages(
               m, {{Stepper::samples(4 * 512 + 100, p.rate), {p.of(freq), 10.f}, {}}}));
    play.tick();
    CHECK(got_freq == values{{100, val(10.f)}});
  });
}

TEST_CASE("messages for an inlet with a cable go to the device", "[integration][scenes][messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& source = p.published();
    auto& amount = control_named(p.published(), "Amount");
    messages(p, {{100, {p.of(amount), 0.25f}}, {600, {p.of(amount), 0.5f}}});

    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();
    CHECK(got == values{{100, val(0.25f)}});
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*p.doc);
    p.submit<Dataflow::CreateCable>(
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *source.outlets()[0], amount);
    play.tick();
    CHECK(got.empty());
  });
}

TEST_CASE("messages to controls and scenes do not allocate", "[integration][scenes][messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& amount = control_named(p.published(), "Amount");
    p.scene(p.root(), "Verse");
    const auto launch = p.sceneAddress(p.root(), "launch");
    std::vector<std::pair<double, State::Message>> all;
    for(int i = 0; i < 10; i++)
    {
      all.push_back({i * 512 + 100, {p.of(amount), 0.1f * i}});
      all.push_back({i * 512 + 200, {launch, std::string{"Verse"}}});
    }
    messages(p, all);

    Stepper play{*p.doc};
    for(int i = 0; i < 10; i++)
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      play.plug.runAllCommands();
      int allocations = 0;
      {
        alloc_counter::scope scope;
        play.temporal();
        allocations = scope.allocations();
      }
      if(i >= 3)
        CHECK(allocations == 0);
      CHECK(play.received(amount) == values{{100, val(0.1f * i)}});
      play.graph();
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
  });
}

TEST_CASE(
    "the scenes of the copy of an interval are about what is in the copy",
    "[integration][scenes][paste]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(100000, 0.3, {});
    auto& itv = scenar.interval(*end.previousInterval());
    p.submit<AddOnlyProcessToInterval>(
        itv, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), QString{},
        QPointF{});
    auto& proc = *itv.processes.begin();
    p.submit<Process::SetProcessScriptable>(proc, true);
    auto& amount = control_named(proc, "Amount");
    auto& beta = control_named(proc, "Beta (1e only)");
    const auto verse = p.scene(itv, "Verse");
    p.submit<SetSceneMessages>(itv, verse, State::MessageList{{p.of(amount), 0.25f}});
    Process::SceneFollow follow;
    follow.values.insert({verse, 5.f});
    follow.setScenes(score::IDocument::unsafe_path(itv), *itv.scenes());
    p.submit<Process::SetSceneFollow>(beta, follow);

    auto dup = new DuplicateInterval{scenar, itv};
    const auto id = dup->createdId();
    CommandDispatcher<>{p.ctx().commandStack}.submit(dup);
    process_events();
    auto& copy = scenar.interval(id);
    auto& copied = *copy.processes.begin();
    auto& copied_amount = control_named(copied, "Amount");
    auto& copied_beta = control_named(copied, "Beta (1e only)");

    SECTION("launched")
    {
      Stepper play{*p.doc};
      play.tick();
      values got, original;
      play.between = [&] {
        got = play.received(copied_amount);
        original = play.received(amount);
      };
      Process::SceneRequest r;
      r.scene = ossia::value{0};
      r.quantization = 0.;
      copy.sceneRequested(r);
      play.tick();
      REQUIRE(got == values{{0, val(0.25f)}});
      REQUIRE(original.empty());
      play.between = {};
    }

    SECTION("renamed")
    {
      p.submit<RenameScene>(copy, verse, "Intro");
      REQUIRE(copied_beta.savedSceneFollow());
      const auto f = Process::matchFollow(
          *copied_beta.savedSceneFollow(), score::IDocument::unsafe_path(copy),
          *copy.scenes());
      REQUIRE(f.values.size() == 1);
      REQUIRE(f.values.at(verse) == val(5.f));
      REQUIRE(*beta.savedSceneFollow() == follow);
    }

    SECTION("followed from elsewhere, by the names")
    {
      follow.owner = score::IDocument::unsafe_path(itv);
      copied_beta.setSceneFollow(follow);
      p.submit<RenameScene>(copy, verse, "Intro");
      REQUIRE(
          copied_beta.savedSceneFollow()->isFor(
              score::IDocument::unsafe_path(copy), *copy.scenes()));
      REQUIRE(copied_beta.savedSceneFollow()->values.at(verse) == val(5.f));
      p.submit<DuplicateScene>(copy, verse);
      const auto second = copy.scenes()->scenes[1].id;
      REQUIRE(copied_beta.savedSceneFollow()->values.at(second) == val(5.f));
      p.doc->commandStack().undo();
      p.doc->commandStack().undo();
      REQUIRE(*copied_beta.savedSceneFollow() == follow);
    }

    SECTION("only followers in what is copied")
    {
      REQUIRE(
          Scenario::hasAnchors(
              readJson(score::marshall<JSONObject>(proc).toByteArray())));
    }

    SECTION("pasted in another document")
    {
      p.submit<SetSceneMessages>(
          copy, verse,
          State::MessageList{{p.of(copied_amount), 0.25f}, {p.of(amount), 0.5f}});
      const auto path = score::IDocument::unsafe_path(copy);
      Scenario::remapCopiedAnchors(copy, {.moved = {{path, path}}, .sameDocument = false});
      const auto& messages = copy.scenes()->scenes[0].messages;
      REQUIRE(messages.size() == 2);
      REQUIRE(messages[0].address.address.anchor);
      REQUIRE(!messages[1].address.address.anchor);
    }
  });
}

namespace
{
//! Three scenes that set the same control: 0.1, 0.2, 0.3
struct Marked : Piece
{
  Process::ControlInlet& amount;
  Id<Process::Scene> verse, chorus, bridge;

  explicit Marked(const score::GUIApplicationContext& ctx)
      : Piece{ctx}
      , amount{control_named(published(), "Amount")}
  {
    std::tie(verse, chorus, bridge) = scenes(root());
  }
  std::tuple<Id<Process::Scene>, Id<Process::Scene>, Id<Process::Scene>>
  scenes(Scenario::IntervalModel& itv)
  {
    const auto add = [&](const char* name, float v) {
      const auto id = scene(itv, name);
      submit<SetSceneMessages>(itv, id, State::MessageList{{of(amount), v}});
      return id;
    };
    const auto a = add("Verse", 0.1f);
    const auto b = add("Chorus", 0.2f);
    return {a, b, add("Bridge", 0.3f)};
  }
  void mark(double sample, const Id<Process::Scene>& id)
  {
    submit<AddSceneMarker>(root(), Stepper::samples(sample, rate), id);
  }
};

//! What the control got since the start, by sample
struct Received
{
  Stepper& play;
  const Process::ControlInlet& amount;
  int64_t at{};
  values got;

  Received(Stepper& p, const Process::ControlInlet& a)
      : play{p}
      , amount{a}
  {
    play.between = [this] {
      for(auto& [t, v] : play.received(amount))
        got.emplace_back(at + t, v);
      at += play.frames;
    };
  }
  values take() { return std::exchange(got, {}); }
  static std::string text(const values& v)
  {
    std::string res;
    for(const auto& [t, x] : v)
      res += std::to_string(t) + ": " + ossia::value_to_pretty_string(x) + ", ";
    return res;
  }
  void ticks(int n)
  {
    for(int i = 0; i < n; i++)
      play.tick();
  }
};
}

TEST_CASE("a scene starts by itself on its marker", "[integration][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.submit<SetSceneSettings>(p.root(), std::optional{1.}, std::chrono::milliseconds{});
    p.mark(0, p.verse);
    p.mark(700, p.chorus);
    p.mark(1500, p.bridge);
    const int commands = p.commands();

    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(1);
    CHECK(r.take() == values{{0, val(0.1f)}});
    r.ticks(1);
    CHECK(r.take() == values{{700, val(0.2f)}});
    play.gui();
    CHECK(p.root().sceneStatus().current == p.chorus);
    CHECK(p.root().sceneStatus().asker == Process::SceneAsker::Marker);
    CHECK(Scenario::sceneStatusHelp(p.root()).contains("by a marker"));

    // By hand, then the next marker
    launch(p.root(), 0);
    r.ticks(1);
    CHECK(r.take() == values{{1024, val(0.1f)}, {1500, val(0.3f)}});
    r.ticks(4);
    CHECK(r.take().empty());
    play.gui();
    CHECK(p.root().sceneStatus().current == p.bridge);
    CHECK(p.commands() == commands);
  });
}

TEST_CASE(
    "a state on the sample of a marker wins, and only its scene starts",
    "[integration][scenes][markers][states]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const int sample = GENERATE(512, 700, 1023, 1024);
    CAPTURE(sample);
    Marked p{ctx};
    p.mark(sample, p.chorus);
    p.state(
        sample, 0.3, {{p.sceneAddress(p.root(), "launch"), std::string{"Bridge"}}});
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(5);
    CHECK(r.take() == values{{sample, val(0.3f)}});
    play.gui();
    CHECK(p.root().sceneStatus().current == p.bridge);
  });
}

TEST_CASE("the scene of the last marker after a seek", "[integration][scenes][markers][seek]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(700, p.verse);
    p.mark(5000, p.chorus);
    p.mark(20000, p.bridge);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    // The latest values are sent with an offset, and nothing is with a transport
    const bool by_offset = GENERATE(true, false);
    CAPTURE(by_offset);
    const auto seek = [&](double sample) {
      const auto to = play.plug.context().time(Stepper::samples(sample, p.rate));
      play.plug.context().executionQueue.enqueue(
          [&itv = *play.plug.baseScenario()->baseInterval().OSSIAInterval(), to, by_offset] {
        by_offset ? itv.offset(to) : itv.transport(to);
      });
      r.at = int64_t(sample);
    };
    SECTION("before the first buffer")
    {
      seek(6000);
      r.ticks(3);
      const auto got = r.take();
      REQUIRE(got.size() == by_offset);
      if(by_offset)
        CHECK(got[0].second == val(0.2f));
      play.gui();
      CHECK(p.root().sceneStatus().current == p.chorus);
    }
    SECTION("forward, then back")
    {
      r.ticks(3);
      CHECK(r.take() == values{{700, val(0.1f)}});
      seek(21000);
      r.ticks(2);
      auto got = r.take();
      REQUIRE(got.size() == by_offset);
      if(by_offset)
        CHECK(got[0].second == val(0.3f));
      play.gui();
      CHECK(p.root().sceneStatus().current == p.bridge);
      seek(4000);
      r.ticks(1);
      play.gui();
      CHECK(p.root().sceneStatus().current == p.verse);
      r.ticks(1);
      got = r.take();
      INFO(Received::text(got));
      REQUIRE(got.size() == 1 + by_offset);
      if(by_offset)
        CHECK(got[0].second == val(0.1f));
      CHECK(got.back().second == val(0.2f));
      CHECK(std::abs(got.back().first - 5000) <= 1);
    }
  });
}

TEST_CASE("markers after the default duration play", "[integration][scenes][markers][flexible]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    const bool infinite = GENERATE(true, false);
    CAPTURE(infinite);
    const auto flexible = [&](Scenario::IntervalModel& itv) {
      auto& d = itv.duration;
      d.setRigid(false);
      d.setMaxInfinite(true);
      d.setMinNull(true);
      d.setDefaultDuration(Stepper::samples(1000, p.rate));
      if(!infinite)
      {
        d.setMaxDuration(Stepper::samples(6000, p.rate));
        d.setMaxInfinite(false);
      }
    };
    const auto near = [](int64_t a, int64_t b) { return std::abs(a - b) <= 1; };

    SECTION("in the whole score")
    {
      flexible(p.root());
      p.mark(100, p.verse);
      p.mark(2000, p.chorus);
      p.mark(3500, p.bridge);
      Stepper play{*p.doc};
      Received r{play, p.amount};
      SECTION("as it plays")
      {
        r.ticks(8);
        const auto got = r.take();
        INFO(Received::text(got));
        REQUIRE(got.size() == 3);
        CHECK(near(got[1].first, 2000));
        CHECK(near(got[2].first, 3500));
        play.gui();
        CHECK(p.root().sceneStatus().current == p.bridge);
      }
      SECTION("from there")
      {
        const bool sends = GENERATE(false, true);
        CAPTURE(sends);
        auto& settings = ctx.settings<Execution::Settings::Model>();
        settings.setTransportValueCompilation(sends);
        Execution::DefaultClock{play.plug.context()}.prepareExecution(
            Stepper::samples(2000, p.rate), *play.plug.baseScenario());
        r.ticks(4);
        settings.setTransportValueCompilation(false);
        const auto got = r.take();
        INFO(Received::text(got));
        play.gui();
        CHECK(p.root().sceneStatus().current == p.bridge);
        REQUIRE(!got.empty());
        CHECK(near(got.back().first, 1500));
        CHECK(got.back().second == val(0.3f));
      }
    }
    SECTION("in a box, from there while the score plays")
    {
      auto& scenar = score::test::base_scenario(*p.doc);
      auto& end = p.state(1000, 0.3, {});
      auto& box = scenar.interval(*end.previousInterval());
      const auto [verse, chorus, bridge] = p.scenes(box);
      flexible(box);
      p.submit<AddSceneMarker>(box, Stepper::samples(2000, p.rate), chorus);
      p.submit<AddSceneMarker>(box, Stepper::samples(3500, p.rate), bridge);
      auto& sync = scenar.timeSyncs.at(Scenario::parentTimeSync(end, scenar).id());
      sync.setActive(true);
      sync.setExpression(State::parseExpression(QStringLiteral("{ 0 == 1 }")).value());
      Stepper play{*p.doc};
      Received r{play, p.amount};
      auto comp = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
      REQUIRE(comp);
      SECTION("once it plays")
      {
        r.ticks(1);
      }
      SECTION("once it is stopped")
      {
        r.ticks(1);
        comp->stopInterval(box, {.quantization = 0.});
        r.ticks(1);
        REQUIRE(!comp->intervals().at(box.id())->OSSIAInterval()->running());
      }
      comp->playIntervalFrom(box, Stepper::samples(2500, p.rate));
      r.ticks(1);
      play.gui();
      CHECK(box.sceneStatus().current == chorus);
      r.ticks(2);
      play.gui();
      CHECK(box.sceneStatus().current == bridge);
    }
  });
}

TEST_CASE("a box that loops keeps its markers held", "[integration][scenes][markers][hold][loop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(1000, 0.3, {});
    auto& box = scenar.interval(*end.previousInterval());
    const auto scenes = p.scenes(box);
    p.submit<AddSceneMarker>(box, TimeVal::zero(), std::get<0>(scenes));
    p.submit<AddSceneMarker>(box, Stepper::samples(600, p.rate), std::get<1>(scenes));
    p.submit<CreateInterval>(scenar, box.endState(), box.startState(), true);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(4);
    CHECK(r.take().size() >= 3);
    box.setFollowsMarkers(false);
    box.sceneRequested(
        {.scene = 2, .quantization = 0., .asker = Process::SceneAsker::Interface});
    r.ticks(1);
    CHECK(r.take().back().second == val(0.3f));
    r.ticks(12);
    play.gui();
    const auto got = r.take();
    INFO(Received::text(got));
    CHECK(got.empty());
    CHECK(!box.followsMarkers());
    CHECK(box.sceneStatus().current == std::get<2>(scenes));
  });
}

TEST_CASE("markers are held, and gone back to, from the interface or an address", "[integration][scenes][markers][hold]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(0, p.verse);
    p.mark(3000, p.chorus);
    const auto param = [&](const QString& member) -> ossia::net::parameter_base& {
      return score::test::published(p.ctx(), p.sceneAddress(p.root(), member).address);
    };
    const int commands = p.commands();
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(1);
    play.gui();
    // The first play sets the address of the main output
    const auto json = toJson(p.root());
    const auto status = [&]() -> const Process::SceneStatus& { return p.root().sceneStatus(); };
    CHECK(status().asker == Process::SceneAsker::Marker);
    CHECK(param("hold").value() == ossia::value{false});

    const bool remote = GENERATE(true, false);
    CAPTURE(remote);
    if(remote)
      score::test::push_from_thread(param("hold"), true);
    else
      p.root().setFollowsMarkers(false);
    r.ticks(1);
    play.gui();
    CHECK(!p.root().followsMarkers());
    CHECK(param("hold").value() == ossia::value{true});
    p.root().sceneRequested(
        {.scene = 2, .quantization = 0., .asker = Process::SceneAsker::Interface});
    r.ticks(10);
    play.gui();
    CHECK(status().current == p.bridge);
    CHECK(!p.root().followsMarkers());
    CHECK(r.take().back().second == val(0.3f));

    SECTION("back")
    {
      if(remote)
        score::test::push_from_thread(param("back"), ossia::impulse{});
      else
        p.root().sceneRequested({.kind = Process::SceneRequest::Back});
      r.ticks(2);
      play.gui();
      CHECK(p.root().followsMarkers());
      CHECK(param("hold").value() == ossia::value{false});
      CHECK(status().current == p.chorus);
      CHECK(status().asker == Process::SceneAsker::Marker);
      const auto got = r.take();
      REQUIRE(got.size() == 1);
      CHECK(got[0].second == val(0.2f));
    }
    SECTION("followed again")
    {
      if(remote)
        score::test::push_from_thread(param("hold"), false);
      else
        p.root().setFollowsMarkers(true);
      r.ticks(2);
      play.gui();
      CHECK(p.root().followsMarkers());
      CHECK(status().current == p.bridge);
      CHECK(r.take().empty());
    }
    // Nothing of it is in the document
    CHECK(p.commands() == commands);
    CHECK(toJson(p.root()) == json);
  });
}

TEST_CASE("the markers are turned off before the interval plays, and stay so", "[integration][scenes][markers][hold]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(0, p.verse);
    p.mark(700, p.chorus);
    const auto json = toJson(p.root());
    const auto param = [&](const QString& member) -> ossia::net::parameter_base& {
      return score::test::published(p.ctx(), p.sceneAddress(p.root(), member).address);
    };
    if(GENERATE(true, false))
    {
      score::test::push_from_thread(param("hold"), true);
      process_events();
    }
    else
    {
      Scenario::followMarkers(p.root(), false);
    }
    CHECK(!p.root().followsMarkers());
    CHECK(param("hold").value() == ossia::value{true});
    CHECK(toJson(p.root()) == json);
    for(int run = 0; run < 2; run++)
    {
      Stepper play{*p.doc};
      Received r{play, p.amount};
      r.ticks(4);
      CHECK(r.take().empty());
      play.gui();
      CHECK(!p.root().sceneStatus().current);
    }
    CHECK(!p.root().followsMarkers());
    Scenario::followMarkers(p.root(), true);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(4);
    CHECK(r.take().size() == 2);
  });
}

TEST_CASE("a box is played again from a date at the next beat", "[integration][scenes][markers][quantization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(10. * p.rate, 0.3, {});
    auto& box = scenar.interval(*end.previousInterval());
    const auto [verse, chorus, bridge] = p.scenes(box);
    p.submit<AddSceneMarker>(box, Stepper::samples(4. * p.rate, p.rate), chorus);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(1);
    auto comp = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
    REQUIRE(comp);
    comp->playIntervalFrom(box, Stepper::samples(4. * p.rate, p.rate), 4.);
    r.ticks(2);
    CHECK(r.take().empty());
    // 120 bpm: half a second
    r.ticks(int(0.5 * p.rate / play.frames));
    const auto got = r.take();
    INFO(Received::text(got));
    REQUIRE(got.size() == 1);
    CHECK(std::abs(got[0].first - int64_t(0.5 * p.rate)) <= 1);
    CHECK(got[0].second == val(0.2f));
  });
}

TEST_CASE(
    "a scene of a box that is over waits for its quantization to start it again",
    "[integration][scenes][quantization][controller]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(0.3 * p.rate, 0.3, {});
    auto& box = scenar.interval(*end.previousInterval());
    // What the interval says is not for its scenes
    p.submit<SetSceneSettings>(box, std::optional{1.}, std::chrono::milliseconds{});
    const auto [verse, chorus, bridge] = p.scenes(box);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto now = [&] {
      const auto& d = p.root().duration;
      return d.playPercentage() * d.defaultDuration().msec();
    };
    exec.request_play_global(true);
    REQUIRE(score::test::spin_until([&] { return box.executing(); }));
    REQUIRE(score::test::spin_until([&] { return !box.executing() && now() > 600.; }));

    // Not launched, once it is told not to
    Scenario::launchOrStartScene(box, 2);
    CHECK(box.sceneStatus().pending == bridge);
    score::test::spin(100);
    Scenario::cancelScene(box);
    CHECK(!box.sceneStatus().pending);
    REQUIRE(score::test::spin_until([&] {
      CHECK(!box.executing());
      return now() > 2200.;
    }));

    Scenario::launchOrStartScene(box, 1);
    double started = 0.;
    REQUIRE(score::test::spin_until([&] {
      if(box.executing() && started == 0.)
        started = now();
      return started > 0.;
    }));
    // 120 bpm: the next bar
    CHECK(started > 3950.);
    CHECK(started < 4300.);
    CHECK(score::test::spin_until(
        [&] { return box.sceneStatus().current == chorus; }, 500));
    CHECK(!box.sceneStatus().pending);
    exec.request_stop();
    score::test::spin(100);
  });
}

TEST_CASE(
    "a scene of a box that is still to come waits for it",
    "[integration][scenes][quantization][controller]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& from = p.state(1.3 * p.rate, 0.3, {});
    Macro m{new AddProcessInNewBoxMacro, p.ctx()};
    auto& box = m.createIntervalAfter(
        scenar, from.id(), {Stepper::samples(5. * p.rate, p.rate), 0.3});
    m.commit();
    p.submit<SetSceneSettings>(box, std::optional{1.}, std::chrono::milliseconds{});
    const auto [verse, chorus, bridge] = p.scenes(box);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto now = [&] {
      const auto& d = p.root().duration;
      return d.playPercentage() * d.defaultDuration().msec();
    };
    exec.request_play_global(true);
    REQUIRE(score::test::spin_until([&] { return now() > 300.; }));
    REQUIRE(!box.executing());
    CHECK(Scenario::coming(box) == Scenario::Coming::Later);
    Scenario::launchOrStartScene(box, 1);
    CHECK(box.sceneStatus().pending == chorus);

    // When it comes, neither at once nor at a bar
    REQUIRE(score::test::spin_until([&] {
      CHECK(!box.sceneStatus().current);
      return box.executing();
    }));
    CHECK(now() > 1250.);
    CHECK(now() < 1700.);
    std::optional<Id<Process::Scene>> first;
    REQUIRE(score::test::spin_until([&] {
      first = box.sceneStatus().current;
      return first.has_value();
    }));
    CHECK(first == chorus);
    CHECK(!box.sceneStatus().pending);
    exec.request_stop();
    score::test::spin(100);
  });
}

TEST_CASE("what waits to be played from a marker is told, and can be told not to", "[integration][scenes][markers][quantization]")
{
  const bool fires = GENERATE(true, false);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(0, p.verse);
    p.mark(5. * p.rate, p.chorus);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(2);
    play.gui();
    const auto exec = play.plug.baseScenario()->baseInterval().OSSIAInterval();
    const auto date = p.root().sceneMarkers()[1].date;
    p.root().setWaitingMarker(date);
    p.root().sceneRequested(
        {.scene = 1,
         .quantization = 1.,
         .kind = Process::SceneRequest::Move,
         .asker = Process::SceneAsker::Interface});
    exec->request_transport(play.plug.context().time(date), 1.);
    play.gui();
    CHECK(p.root().waitingMarker() == date);
    r.ticks(2);
    play.gui();
    const auto& status = p.root().sceneStatus();
    CHECK(status.pending == p.chorus);
    CHECK(status.wait);
    CHECK(p.root().waitingMarker() == date);
    r.take();
    // 120 bpm: a bar is two seconds
    const int bar = int(2. * p.rate / play.frames);
    if(fires)
    {
      r.ticks(bar);
      play.gui();
      CHECK(!p.root().sceneStatus().pending);
      CHECK(!p.root().waitingMarker());
      CHECK(p.root().sceneStatus().current == p.chorus);
    }
    else
    {
      Scenario::cancelScene(p.root());
      CHECK(!p.root().waitingMarker());
      r.ticks(bar);
      play.gui();
      CHECK(!p.root().sceneStatus().pending);
      CHECK(p.root().sceneStatus().current == p.verse);
      CHECK(r.take().empty());
    }
  });
}

TEST_CASE("the scene of a marker played from starts, whatever a seek sends", "[integration][scenes][markers][seek]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(700, p.verse);
    // Between two samples too, as those that are dragged
    const double date = GENERATE(5000., 5000.4);
    p.mark(date, p.chorus);
    Stepper play{*p.doc};
    Received r{play, p.amount};
    const bool by_offset = GENERATE(true, false);
    CAPTURE(by_offset, date);
    const auto play_from = [&] {
      const auto to = play.plug.context().time(Stepper::samples(date, p.rate));
      play.plug.context().executionQueue.enqueue(
          [&itv = *play.plug.baseScenario()->baseInterval().OSSIAInterval(), to, by_offset] {
        by_offset ? itv.offset(to) : itv.transport(to);
      });
    };
    if(GENERATE(true, false))
      r.ticks(12);
    r.take();
    play_from();
    r.ticks(3);
    const auto got = r.take();
    INFO(Received::text(got));
    REQUIRE(!got.empty());
    CHECK(got.back().second == val(0.2f));
    play.gui();
    CHECK(p.root().sceneStatus().current == p.chorus);
  });
}

TEST_CASE("an interval started with a scene plays it from its first sample", "[integration][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.mark(0, p.verse);
    p.mark(5000, p.chorus);
    p.root().setSceneStatus(
        {.pending = p.bridge, .pendingAsker = Process::SceneAsker::Interface});
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(1);
    play.gui();
    CHECK(p.root().sceneStatus().current == p.bridge);
    CHECK(p.root().sceneStatus().asker == Process::SceneAsker::Interface);
    CHECK(!p.root().sceneStatus().pending);
    const auto got = r.take();
    INFO(Received::text(got));
    REQUIRE(got.size() == 1);
    CHECK(got[0] == std::pair<int64_t, ossia::value>{0, val(0.3f)});
  });
}

TEST_CASE("markers edited while playing", "[integration][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(2);
    // The first one is added while it plays
    p.mark(1100, p.verse);
    r.ticks(1);
    CHECK(r.take() == values{{1100, val(0.1f)}});
    p.mark(2000, p.chorus);
    p.submit<MoveSceneMarker>(
        p.root(), Stepper::samples(2000, p.rate), Stepper::samples(1700, p.rate));
    r.ticks(1);
    CHECK(r.take() == values{{1700, val(0.2f)}});
    // Behind the playhead: nothing, now nor later
    p.mark(500, p.bridge);
    r.ticks(1);
    CHECK(r.take().empty());
    p.mark(2700, p.bridge);
    p.submit<RemoveScene>(p.root(), p.bridge);
    r.ticks(1);
    CHECK(r.take().empty());
    p.doc->commandStack().undo();
    process_events();
    p.mark(3500, p.bridge);
    p.submit<RemoveSceneMarker>(p.root(), Stepper::samples(3500, p.rate));
    r.ticks(4);
    CHECK(r.take().empty());
  });
}

TEST_CASE(
    "the markers of an interval that ends or starts again",
    "[integration][scenes][markers][loop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(1000, 0.3, {});
    auto& box = scenar.interval(*end.previousInterval());
    const auto [verse, chorus, bridge] = p.scenes(box);
    const auto mark = [&](double sample, const Id<Process::Scene>& id) {
      p.submit<AddSceneMarker>(box, Stepper::samples(sample, p.rate), id);
    };
    mark(100, verse);
    mark(600, chorus);
    mark(1000.5, bridge);
    mark(3000, bridge);

    const bool loops = GENERATE(false, true);
    CAPTURE(loops);
    if(loops)
      p.submit<CreateInterval>(
          scenar, box.endState(), box.startState(), true);

    Stepper play{*p.doc};
    Received r{play, p.amount};
    r.ticks(8);
    const auto got = r.take();
    REQUIRE(got.size() >= 2);
    CHECK(got[0] == values::value_type{100, val(0.1f)});
    CHECK(got[1] == values::value_type{600, val(0.2f)});
    if(!loops)
    {
      CHECK(got.size() == 2);
    }
    else
    {
      REQUIRE(got.size() >= 6);
      for(std::size_t i = 2; i < got.size(); i++)
      {
        CHECK(got[i].second == got[i - 2].second);
        if(i % 2)
          CHECK(std::abs(got[i].first - got[i - 1].first - 500) <= 1);
      }
    }
  });
}

TEST_CASE(
    "a scene launched by hand plays until the next marker",
    "[integration][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Marked p{ctx};
    p.submit<SetSceneSettings>(p.root(), std::optional{0.}, std::chrono::milliseconds{});
    const auto near = [](int64_t a, int64_t b) { return std::abs(a - b) <= 1; };

    SECTION("between two of them")
    {
      p.mark(0, p.verse);
      p.mark(3000, p.chorus);
      Stepper play{*p.doc};
      Received r{play, p.amount};
      r.ticks(1);
      r.take();
      launch(p.root(), 2);
      r.ticks(4);
      CHECK(r.take() == values{{512, val(0.3f)}});
      r.ticks(4);
      CHECK(r.take() == values{{3000, val(0.2f)}});
    }

    SECTION("a seek goes back to the timeline")
    {
      p.mark(0, p.verse);
      p.mark(20000, p.chorus);
      Stepper play{*p.doc};
      Received r{play, p.amount};
      r.ticks(1);
      launch(p.root(), 2);
      r.ticks(1);
      r.take();
      const double to = GENERATE(8000., 21000.);
      const bool by_offset = GENERATE(true, false);
      const auto date = play.plug.context().time(Stepper::samples(to, p.rate));
      play.plug.context().executionQueue.enqueue(
          [&itv = *play.plug.baseScenario()->baseInterval().OSSIAInterval(), date, by_offset] {
        by_offset ? itv.offset(date) : itv.transport(date);
      });
      r.ticks(2);
      const auto got = r.take();
      INFO(Received::text(got));
      REQUIRE(got.size() == by_offset);
      if(by_offset)
        CHECK(got[0].second == (to < 20000. ? val(0.1f) : val(0.2f)));
      play.gui();
      CHECK(p.root().sceneStatus().current == (to < 20000. ? p.verse : p.chorus));
    }

    SECTION("where one is")
    {
      p.mark(0, p.verse);
      p.mark(512, p.chorus);
      p.mark(2000, p.verse);
      Stepper play{*p.doc};
      Received r{play, p.amount};
      r.ticks(1);
      r.take();
      launch(p.root(), 2);
      r.ticks(2);
      CHECK(r.take() == values{{512, val(0.3f)}});
      r.ticks(2);
      CHECK(r.take() == values{{2000, val(0.1f)}});
    }

    SECTION("a loop that goes back over one")
    {
      auto& scenar = score::test::base_scenario(*p.doc);
      auto& end = p.state(3000, 0.3, {});
      auto& box = scenar.interval(*end.previousInterval());
      const auto [verse, chorus, bridge] = p.scenes(box);
      p.submit<SetSceneSettings>(box, std::optional{0.}, std::chrono::milliseconds{});
      p.submit<AddSceneMarker>(box, Stepper::samples(100, p.rate), verse);
      p.submit<CreateInterval>(scenar, box.endState(), box.startState(), true);
      Stepper play{*p.doc};
      Received r{play, p.amount};
      r.ticks(2);
      CHECK(r.take() == values{{100, val(0.1f)}});
      launch(box, 2);
      r.ticks(14);
      const auto got = r.take();
      INFO(Received::text(got));
      REQUIRE(got.size() == 3);
      CHECK(got[0] == values::value_type{1024, val(0.3f)});
      CHECK(got[1].second == val(0.1f));
      CHECK(near(got[1].first, 3100));
      CHECK(got[2].second == val(0.1f));
      CHECK(near(got[2].first, 6100));
    }
  });
}

TEST_CASE("an expression launches a scene as a click does", "[integration][scenes][trigger]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    score::test::OscExplorer osc{p.ctx()};
    auto& itv = p.root();
    auto& amount = control_named(p.published(), "Amount");
    const auto verse = p.scene(itv, "Verse");
    const auto chorus = p.scene(itv, "Chorus");
    const auto parsed = [](const char* t) { return State::parseExpression(QString{t}).value(); };
    p.submit<SetSceneMessages>(itv, verse, State::MessageList{{p.of(amount), 0.1f}});
    p.submit<SetSceneMessages>(itv, chorus, State::MessageList{{p.of(amount), 0.2f}});
    p.submit<SetSceneSettings>(itv, std::optional{0.}, std::chrono::milliseconds{});
    const auto json = toJson(itv);
    p.submit<SetSceneTrigger>(itv, verse, parsed("{ %dev:/pad% > 0.5 }"));
    p.submit<SetSceneTrigger>(itv, chorus, parsed("{ %dev:/count% == 3 }"));

    // Saved
    {
      const auto saved = toJson(itv);
      REQUIRE(saved != json);
      const Process::SceneSettings copy = *itv.scenes();
      CHECK(
          score::unmarshall<Process::SceneSettings>(score::marshall<DataStream>(copy))
          == copy);
      p.doc->commandStack().undo();
      p.doc->commandStack().undo();
      CHECK(toJson(itv) == json);
      p.doc->commandStack().redo();
      p.doc->commandStack().redo();
      CHECK(toJson(itv) == saved);
    }

    osc.send("/pad", 0.f);
    osc.send("/count", 0.f);
    CHECK(itv.triggerStates().empty());

    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    int changes = 0;
    QObject::connect(
        &itv, &Scenario::IntervalModel::triggerStatesChanged, &itv, [&] { changes++; });
    const auto state = [&](const Id<Process::Scene>& id) {
      play.gui();
      REQUIRE(itv.triggerStates().contains(id.val()));
      return itv.triggerStates().at(id.val());
    };
    using enum Process::TriggerState;
    play.tick();
    play.gui();
    CHECK(got.empty());
    CHECK(state(verse) == Armed);
    CHECK(changes == 1);
    play.gui();
    CHECK(changes == 1);

    const int commands = p.commands();
    osc.send("/pad", 0.8f);
    play.tick();
    CHECK(got == values{{0, val(0.1f)}});
    CHECK(state(verse) == Fired);
    CHECK(state(chorus) == Armed);
    CHECK(itv.sceneStatus().current == verse);
    CHECK(itv.sceneStatus().asker == Process::SceneAsker::Trigger);
    CHECK(p.commands() == commands);

    // Once, however long it stays true
    osc.send("/pad", 0.9f);
    play.tick();
    CHECK(got.empty());
    score::test::wait_until([&] { return state(verse) == Armed; }, 2000);
    CHECK(state(verse) == Armed);

    osc.send("/count", 3.f);
    play.tick();
    CHECK(got == values{{0, val(0.2f)}});
    play.gui();
    CHECK(itv.sceneStatus().current == chorus);

    SECTION("at the next bar, the latest one wins")
    {
      p.submit<SetSceneSettings>(itv, std::optional{1.}, std::chrono::milliseconds{});
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got.empty());
      play.gui();
      CHECK(itv.sceneStatus().pending == verse);
      CHECK(itv.sceneStatus().pendingAsker == Process::SceneAsker::Trigger);
      osc.send("/count", 0.f);
      osc.send("/count", 3.f);
      play.tick();
      play.gui();
      CHECK(itv.sceneStatus().pending == chorus);
      std::vector<values> all;
      for(int i = 0; i < 2 * p.rate / 512 + 1; i++)
      {
        play.tick();
        if(!got.empty())
          all.push_back(got);
      }
      REQUIRE(all.size() == 1);
      CHECK(all[0].at(0).second == val(0.2f));
    }

    SECTION("its device is removed, then loaded")
    {
      p.submit<Explorer::Command::Remove>(osc.devices, osc.node({}));
      process_events();
      play.tick();
      CHECK(state(verse) == Broken);
      p.doc->commandStack().undo();
      score::test::settle();
      CHECK(state(verse) == Armed);
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got == values{{0, val(0.1f)}});
    }

    SECTION("turned off and on while it plays")
    {
      p.submit<SetSceneTriggerActive>(itv, verse, false);
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got.empty());
      play.gui();
      CHECK_FALSE(itv.triggerStates().contains(verse.val()));
      p.submit<SetSceneTriggerActive>(itv, verse, true);
      process_events();
      play.tick();
      CHECK(got.empty());
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got == values{{0, val(0.1f)}});
    }

    SECTION("edited while it plays")
    {
      p.submit<SetSceneTrigger>(itv, verse, State::Expression{});
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got.empty());
      play.gui();
      CHECK_FALSE(itv.triggerStates().contains(verse.val()));
      p.doc->commandStack().undo();
      process_events();
      play.tick();
      CHECK(got.empty());
      osc.send("/pad", 0.f);
      osc.send("/pad", 1.f);
      play.tick();
      CHECK(got == values{{0, val(0.1f)}});
      // Another scene and its name change nothing to what waits
      p.submit<RenameScene>(itv, verse, "Intro");
      play.tick();
      CHECK(got.empty());
    }

    play.stop();
    CHECK(itv.triggerStates().empty());
  });
}

TEST_CASE(
    "the triggers of the scenes are followed, replaced and copied",
    "[integration][scenes][trigger]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    score::test::OscExplorer osc{p.ctx()};
    auto& scenar = score::test::base_scenario(*p.doc);
    auto& end = p.state(100000, 0.3, {});
    auto& itv = scenar.interval(*end.previousInterval());
    auto& amount = control_named(p.published(), "Amount");
    p.submit<AddOnlyProcessToInterval>(
        itv, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), QString{},
        QPointF{});
    auto& inside = *itv.processes.begin();
    p.submit<Process::SetProcessScriptable>(inside, true);
    auto& control = control_named(inside, "Amount");
    const auto verse = p.scene(itv, "Verse");
    const auto expression = [](const State::AddressAccessor& a) {
      return State::parseExpression("{ %" + a.address.toString() + "% > 0.5 }").value();
    };
    const auto trigger
        = [&](Scenario::IntervalModel& i) { return i.scenes()->scenes.at(0).trigger; };

    SECTION("a process it reads is renamed")
    {
      p.submit<SetSceneTrigger>(itv, verse, expression(p.of(amount)));
      auto& proc = *static_cast<Process::ProcessModel*>(amount.parent());
      const auto before = p.of(amount).address;
      p.submit<Process::RenameProcess>(proc, QStringLiteral("renamed"));
      const auto after = p.of(amount).address;
      REQUIRE(after != before);
      CHECK(trigger(itv).toString().contains(after.toString()));
      p.doc->commandStack().undo();
      process_events();
      CHECK(trigger(itv).toString().contains(before.toString()));
    }

    SECTION("in the copy of its interval")
    {
      p.submit<SetSceneTrigger>(itv, verse, expression(p.of(control)));
      p.submit<SetSceneSettings>(itv, std::optional{0.}, std::chrono::milliseconds{});
      auto dup = new DuplicateInterval{scenar, itv};
      const auto id = dup->createdId();
      CommandDispatcher<>{p.ctx().commandStack}.submit(dup);
      process_events();
      auto& copy = scenar.interval(id);
      auto& copied = control_named(*copy.processes.begin(), "Amount");
      REQUIRE(p.of(copied).address != p.of(control).address);
      CHECK(trigger(copy).toString().contains(p.of(copied).address.toString()));
      CHECK(trigger(itv).toString().contains(p.of(control).address.toString()));

      Stepper play{*p.doc};
      play.tick();
      score::test::push_from_thread(
          score::test::published(p.ctx(), p.of(copied).address), 0.9f);
      play.tick();
      play.gui();
      CHECK(copy.sceneStatus().current == verse);
      CHECK_FALSE(itv.sceneStatus().current);
    }

    SECTION("found and replaced")
    {
      p.submit<SetSceneTrigger>(itv, verse, expression(address("dev:/pad")));
      p.submit<SetSceneMessages>(
          itv, verse, State::MessageList{{address("dev:/pad/a"), 1.f}});
      const auto before = toJson(itv);
      Scenario::Command::Macro m{new AddProcessInNewBoxMacro, p.ctx()};
      std::vector<QObject*> all{&itv};
      m.findAndReplace(all, address("dev:/pad").address, address("other:/fader").address);
      m.commit();
      CHECK(trigger(itv) == expression(address("other:/fader")));
      CHECK(
          itv.scenes()->scenes[0].messages[0].address.address
          == address("other:/fader/a").address);
      p.doc->commandStack().undo();
      CHECK(toJson(itv) == before);
    }

    SECTION("a duplicated scene has the same trigger")
    {
      p.submit<SetSceneTrigger>(itv, verse, expression(address("dev:/pad")));
      p.submit<DuplicateScene>(itv, verse);
      REQUIRE(itv.scenes()->scenes.size() == 2);
      CHECK(itv.scenes()->scenes[0].trigger.hasChildren());
      CHECK(State::identical(
          itv.scenes()->scenes[1].trigger, itv.scenes()->scenes[0].trigger));
    }
  });
}

namespace
{
using StepId = Id<Process::StepPattern>;

void editPatterns(
    Piece& p, Patternist::ProcessModel& m, std::vector<Patternist::Pattern> list)
{
  p.submit<Patternist::UpdatePatterns>(m, std::move(list));
}
void editPatterns(
    Piece& p, EffectSequencer::Model& m, std::vector<EffectSequencer::Pattern> list)
{
  p.submit<EffectSequencer::EditPatterns>(m, std::move(list));
}

//! Patterns without a name, told apart by their length: 2, 3, 4...
template <typename T>
T& numbered(Piece& p, int count)
{
  auto& m = sequencer<T>(p);
  auto list = m.patterns();
  list.resize(count, list[0]);
  for(int i = 0; i < count; i++)
    list[i].length = 2 + i;
  editPatterns(p, m, list);
  REQUIRE(std::ssize(m.patterns()) == count);
  return m;
}

//! The length of the pattern that each scene plays, 0 if none
template <typename T>
std::vector<int> played(Piece& p, const T& m)
{
  const auto src = Scenario::closestParentWithScenes(m);
  REQUIRE(src);
  const auto& itv = *src.interval;
  const auto table = Process::resolveFollow(
      *m.patternSelect, *m.patternSelect->savedSceneFollow(),
      score::IDocument::unsafe_path(itv), *itv.scenes());
  std::vector<int> res;
  for(const auto& s : itv.scenes()->scenes)
  {
    const auto it = table.values.find(s.id);
    res.push_back(
        it == table.values.end() ? 0
                                 : m.patterns()[ossia::convert<int>(it->second)].length);
  }
  return res;
}

template <typename T>
std::unique_ptr<T> reloaded(Piece& p, const QByteArray& json)
{
  auto& factories = p.app.interfaces<Process::ProcessFactoryList>();
  const auto doc = readJson(json);
  auto copy = deserialize_interface(
      factories, JSONObject::Deserializer{doc}, p.ctx(), &p.root());
  REQUIRE(copy);
  return std::unique_ptr<T>{safe_cast<T*>(copy)};
}

using lengths = std::vector<int>;
}

TEMPLATE_TEST_CASE(
    "a scene that is added, moved or removed changes no other",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    p.scene(itv, "Intro");
    const auto verse = p.scene(itv, "Verse");
    const auto chorus = p.scene(itv, "Chorus");
    const auto sized = [&](std::vector<int> sizes) {
      auto list = m.patterns();
      list.resize(sizes.size(), list[0]);
      for(std::size_t i = 0; i < sizes.size(); i++)
        list[i].length = sizes[i];
      editPatterns(p, m, list);
    };
    sized({2, 3, 4});
    REQUIRE(played(p, m) == lengths{2, 3, 4});

    p.submit<AddScene>(itv, QStringLiteral("Break"), 1);
    CHECK(played(p, m) == lengths{2, 2, 3, 4});
    stack.undo();
    CHECK(played(p, m) == lengths{2, 3, 4});
    p.submit<MoveScene>(itv, chorus, 0);
    CHECK(played(p, m) == lengths{4, 2, 3});
    p.submit<RemoveScene>(itv, verse);
    CHECK(played(p, m) == lengths{4, 2});
    stack.undo();
    CHECK(played(p, m) == lengths{4, 2, 3});
    p.submit<RenameScene>(itv, verse, QStringLiteral("Other"));
    CHECK(played(p, m) == lengths{4, 2, 3});
  });
}

TEMPLATE_TEST_CASE(
    "a new scene has a copy of the pattern of the one before it",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& other = sequencer<TestType>(p);
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    const auto single = m.patterns();
    const auto intro = p.scene(itv, "Intro");
    // The pattern that was there is the one of the first scene
    CHECK(Scenario::followsScenes(*m.patternSelect));
    CHECK(m.patterns() == single);

    const auto verse = p.scene(itv, "Verse");
    REQUIRE(m.patterns().size() == 2);
    REQUIRE(other.patterns().size() == 2);
    CHECK(m.patterns()[0].id != m.patterns()[1].id);
    auto list = m.patterns();
    list[1].length = 9;
    editPatterns(p, m, list);
    CHECK(m.patterns()[0].length == single[0].length);

    // The one that is duplicated, not the last
    const int first = m.patterns()[0].length;
    const int commands = p.commands();
    {
      Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
      REQUIRE(duplicateScene(macro, itv, intro));
      macro.commit();
    }
    CHECK(p.commands() == commands + 1);
    CHECK(played(p, m) == lengths{first, first, 9});
    CHECK(other.patterns().size() == 3);
    const auto after = m.patterns();
    stack.undo();
    CHECK(played(p, m) == lengths{first, 9});
    CHECK(other.patterns().size() == 2);
    stack.redo();
    CHECK(m.patterns() == after);

    // Saved commands, as after a crash
    {
      AddScene cmd{itv, QStringLiteral("Saved"), 1};
      AddScene read;
      read.deserialize(cmd.serialize());
      const auto before = m.patterns();
      read.redo(p.ctx());
      CHECK(played(p, m) == lengths{first, first, first, 9});
      read.undo(p.ctx());
      CHECK(m.patterns() == before);
    }

    // Without scenes: a list, in their order
    p.submit<MoveScene>(itv, verse, 0);
    CHECK(played(p, m) == lengths{9, first, first});
    std::vector<Id<Process::Scene>> all;
    for(const auto& s : itv.scenes()->scenes)
      all.push_back(s.id);
    p.submit<RemoveScene>(itv, all[1]);
    p.submit<RemoveScene>(itv, all[2]);
    CHECK(m.patterns().size() == 1);
    CHECK(m.patterns()[0].length == 9);
    p.submit<RemoveScene>(itv, all[0]);
    CHECK(m.patterns().size() == 1);
    CHECK(!Scenario::followsScenes(*m.patternSelect));
    stack.undo();
    stack.undo();
    stack.undo();
    CHECK(played(p, m) == lengths{9, first, first});
  });
}

TEMPLATE_TEST_CASE(
    "a sequencer has the scenes that its interval plays, unless something sets its pattern",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    p.scene(p.root(), "Intro");
    REQUIRE(Scenario::followsScenes(*m.patternSelect));
    p.submit<Process::ChangePortAddress>(
        *m.patternSelect, State::AddressAccessor{address("dev:/pattern")});
    CHECK(!Scenario::followsScenes(*m.patternSelect));
    p.doc->commandStack().undo();
    CHECK(Scenario::followsScenes(*m.patternSelect));

    auto scenario = score::test::add_process(
        *p.doc, QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9"), {});
    REQUIRE(scenario);
    auto& sc = static_cast<Scenario::ProcessModel&>(*scenario);
    Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
    auto& box = macro.createBox(
        sc, TimeVal::zero(), TimeVal::fromMsecs(1000.), 0.3);
    auto in = macro.createProcessInNewSlot(
        box, Metadata<ConcreteKey_k, TestType>::get(), QString{});
    macro.commit();
    REQUIRE(in);
    auto& inside = static_cast<TestType&>(*in);
    CHECK(Scenario::followsScenes(*inside.patternSelect));
    p.scene(p.root(), "Outro");
    CHECK(inside.patterns().size() == 2);
    CHECK(m.patterns().size() == 2);
    p.submit<SetSceneLevel>(box, Scenario::SceneLevel::Own);
    CHECK(Scenario::followsScenes(*inside.patternSelect));
    p.scene(box, "Own");
    CHECK(inside.patterns().size() == 3);
    CHECK(m.patterns().size() == 2);
    p.scene(p.root(), "Later");
    CHECK(inside.patterns().size() == 3);
    CHECK(m.patterns().size() == 3);
    p.submit<SetSceneLevel>(box, Scenario::SceneLevel::None);
    CHECK(!Scenario::followsScenes(*inside.patternSelect));
  });
}

TEMPLATE_TEST_CASE(
    "the patterns of a sequencer two boxes deeper go with the scenes of each level",
    "[integration][scenes][level][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using enum Scenario::SceneLevel;
    Piece p{ctx};
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
    auto& outer = macro.createBox(
        score::test::base_scenario(*p.doc), TimeVal::zero(), TimeVal::fromMsecs(5000.), 0.3);
    auto& scenario = static_cast<Scenario::ProcessModel&>(*macro.createProcessInNewSlot(
        outer, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{}));
    auto& box
        = macro.createBox(scenario, TimeVal::zero(), TimeVal::fromMsecs(3000.), 0.3);
    auto& m = static_cast<TestType&>(*macro.createProcessInNewSlot(
        box,
        Process::ProcessData{Metadata<ConcreteKey_k, TestType>::get(), QString{}, {}}));
    macro.commit();
    REQUIRE(itv.scenes() == nullptr);
    // None was around: the sequencer gave one to its box
    REQUIRE(box.scenes());
    p.submit<RemoveScene>(box, box.scenes()->scenes[0].id);
    p.submit<SetSceneLevel>(box, Parent);

    const auto intro = p.scene(itv, "Intro");
    const auto verse = p.scene(itv, "Verse");
    REQUIRE(Scenario::followsScenes(*m.patternSelect));
    REQUIRE(m.patterns().size() == 2);
    {
      auto list = m.patterns();
      list[0].length = 2;
      list[1].length = 3;
      editPatterns(p, m, list);
    }
    REQUIRE(played(p, m) == lengths{2, 3});
    p.submit<DuplicateScene>(itv, intro);
    CHECK(played(p, m) == lengths{2, 2, 3});
    stack.undo();
    const auto shared = m.patterns();

    // A new level: the same numbers, until they are for others
    p.submit<SetSceneLevel>(box, Own);
    CHECK(played(p, m) == lengths{2, 3});
    p.submit<RemoveScene>(box, intro);
    CHECK(played(p, m) == lengths{3});
    const auto fill = p.scene(box, "Fill");
    {
      auto list = m.patterns();
      REQUIRE(list.size() == 2);
      list[1].length = 7;
      editPatterns(p, m, list);
    }
    CHECK(played(p, m) == lengths{3, 7});
    const auto bridge = p.scene(itv, "Bridge");
    // Two lists give the same number to different scenes
    REQUIRE(bridge == fill);
    CHECK(played(p, m) == lengths{3, 7});
    p.submit<RenameScene>(itv, verse, QStringLiteral("Couplet"));
    CHECK(played(p, m) == lengths{3, 7});
    stack.undo();
    const auto own = m.patterns();

    p.submit<SetSceneLevel>(box, Parent);
    CHECK(Scenario::followsScenes(*m.patternSelect));
    // "Verse" has its own; "Intro" and "Bridge" have copies, not the one of "Fill"
    CHECK(played(p, m) == lengths{3, 3, 3});
    CHECK(m.patterns().size() == 4);
    stack.undo();
    CHECK(m.patterns() == own);
    CHECK(played(p, m) == lengths{3, 7});
    stack.redo();
    CHECK(played(p, m) == lengths{3, 3, 3});
    // And "Fill" finds its own again
    p.submit<SetSceneLevel>(box, Own);
    CHECK(played(p, m) == lengths{3, 7});
    stack.undo();
    stack.undo();

    p.submit<SetSceneLevel>(box, None);
    CHECK(!Scenario::followsScenes(*m.patternSelect));
    CHECK(m.patterns() == own);
    p.submit<SetSceneLevel>(box, Parent);
    CHECK(Scenario::followsScenes(*m.patternSelect));
    CHECK(played(p, m) == lengths{3, 3, 3});

    while(m.patterns() != shared && stack.canUndo())
      stack.undo();
    CHECK(played(p, m) == lengths{2, 3});
  });
}

TEST_CASE(
    "the level of the scenes changes what an inlet follows, also while playing",
    "[integration][scenes][level][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using enum Scenario::SceneLevel;
    Piece p{ctx};
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");
    auto& scenar = score::test::base_scenario(*p.doc);
    Macro m{new AddProcessInNewBoxMacro, p.ctx()};
    auto& box = m.createIntervalAfter(
        scenar, scenar.startEvent().states().front(),
        {Stepper::samples(100000, p.rate), 0.3});
    auto& nested = static_cast<Scenario::ProcessModel&>(*m.createProcess(
        box, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, {}));
    auto& before = m.createIntervalAfter(
        nested, nested.startEvent().states().front(),
        {Stepper::samples(700, p.rate), 0.3});
    auto& small = m.createIntervalAfter(
        nested, before.endState(), {Stepper::samples(90000, p.rate), 0.3});
    auto proc = m.createProcess(
        small, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    m.commit();
    auto& amount = control_named(*proc, "Amount");
    follow(p, amount, p.root(), {{"Verse", 0.1f}, {"Chorus", 0.2f}});

    Stepper play{*p.doc};
    values got;
    play.between = [&] { got = play.received(amount); };
    play.tick();
    play.tick();
    launch(p.root(), 1);
    play.tick();
    CHECK(got == values{{0, val(0.2f)}});

    p.submit<SetSceneLevel>(box, None);
    launch(p.root(), 0);
    play.tick();
    play.gui();
    play.tick();
    CHECK(got.empty());
    p.doc->commandStack().undo();
    process_events();
    play.tick();
    launch(p.root(), 1);
    play.tick();
    CHECK(got == values{{0, val(0.2f)}});

    p.submit<SetSceneLevel>(box, Own);
    play.tick();
    launch(p.root(), 0);
    play.tick();
    CHECK(got.empty());
    launch(box, 0);
    play.tick();
    CHECK(got == values{{0, val(0.1f)}});
    launch(box, 1);
    play.tick();
    CHECK(got == values{{0, val(0.2f)}});
    p.doc->commandStack().undo();
    process_events();
    play.tick();
    launch(p.root(), 1);
    play.tick();
    launch(p.root(), 0);
    play.tick();
    CHECK(got == values{{0, val(0.1f)}});
    play.gui();
    CHECK(p.root().sceneStatus().current == p.root().scenes()->scenes[0].id);
    CHECK(!box.sceneStatus().running);
  });
}

TEMPLATE_TEST_CASE(
    "the sign at the end of the patterns turns the scenes on and off",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using Part = Scenario::PatternRow::Part;
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    Scenario::PatternRow row{*m.patternSelect, &m};
    row.setGeometry(0., 400.);
    const auto sign = [&] { return row.rect({Part::Power}); };
    // Nothing to follow
    CHECK(sign().isEmpty());

    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    REQUIRE(!sign().isEmpty());
    CHECK(sign().left() >= row.rect({Part::Add}).right());
    CHECK(row.hit(sign().center()) == Scenario::PatternRow::Hit{Part::Power});
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::On);
    REQUIRE(row.tabs().size() == 2);
    CHECK(row.tabs()[0].scene);
    const auto help = row.toolTip({Part::Power});
    CHECK(!help.isEmpty());

    const int commands = p.commands();
    row.toggleFollow();
    process_events();
    CHECK(p.commands() == commands + 1);
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::Off);
    CHECK(row.toolTip({Part::Power}) != help);
    CHECK(!row.rect({Part::Power}).isEmpty());
    REQUIRE(row.tabs().size() == 2);
    CHECK(!row.tabs()[0].scene);
    CHECK(m.patterns().size() == 2);
    row.toggleFollow();
    process_events();
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::On);
    CHECK(m.patterns().size() == 2);
    p.doc->commandStack().undo();
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::Off);
    p.doc->commandStack().undo();
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::On);

    p.submit<Process::ChangePortAddress>(
        *m.patternSelect, State::AddressAccessor{address("dev:/pattern")});
    CHECK(Scenario::followSign(*m.patternSelect) == Scenario::FollowSign::Set);
    CHECK(row.toolTip({Part::Power}).contains("dev:/pattern"));
    const int set = p.commands();
    row.toggleFollow();
    CHECK(p.commands() == set);

    // In a narrow view too
    row.setGeometry(0., 60.);
    CHECK(sign().right() <= 60.);
  });
}

TEMPLATE_TEST_CASE(
    "scenes get their pattern while something else chooses it",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  const bool cable = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    const auto intro = p.scene(itv, "Intro");
    p.scene(itv, "Verse");
    auto list = m.patterns();
    REQUIRE(list.size() == 2);
    list[0].length = 3;
    list[1].length = 5;
    editPatterns(p, m, list);

    if(cable)
    {
      auto& source = sequencer<Patternist::ProcessModel>(p);
      Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
      macro.createCable(
          p.ctx().model<Scenario::ScenarioDocumentModel>(), *source.accent,
          *m.patternSelect, Process::CableType::ImmediateGlutton);
      macro.commit();
    }
    else
    {
      p.submit<Process::ChangePortAddress>(
          *m.patternSelect, State::AddressAccessor{address("dev:/pattern")});
    }
    REQUIRE(!Scenario::followsScenes(*m.patternSelect));
    const int set = p.commands();
    const auto before = m.patterns();

    // At the end: the numbers of the others are the same
    p.submit<AddScene>(itv, QStringLiteral("Break"), 1);
    CHECK(p.commands() == set + 1);
    REQUIRE(m.patterns().size() == 3);
    CHECK(m.patterns()[0] == before[0]);
    CHECK(m.patterns()[1] == before[1]);
    CHECK(m.patterns()[2].length == 3);
    CHECK(played(p, m) == lengths{3, 3, 5});
    stack.undo();
    CHECK(m.patterns() == before);
    stack.redo();

    // So it is when a scene goes
    p.submit<RemoveScene>(itv, intro);
    CHECK(m.patterns().size() == 3);
    CHECK(played(p, m) == lengths{3, 5});
    stack.undo();
    CHECK(played(p, m) == lengths{3, 3, 5});

    if(cable)
    {
      Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
      macro.removeCable(
          p.ctx().model<Scenario::ScenarioDocumentModel>(),
          m.patternSelect->cables().front().find(p.ctx()));
      macro.commit();
    }
    else
      p.submit<Process::ChangePortAddress>(*m.patternSelect, State::AddressAccessor{});
    CHECK(Scenario::followsScenes(*m.patternSelect));
    CHECK(Scenario::scenePatterns(*m.patternSelect) == std::vector{0, 2, 1});
  });
}

namespace
{
QByteArray copied(const Scenario::IntervalModel& itv, const Id<Process::Scene>& scene)
{
  JSONReader r;
  copyScene(r, itv, scene);
  return r.toByteArray();
}

Id<Process::Scene> paste(Piece& p, const QByteArray& copy, int index = -1)
{
  Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
  const auto id = pasteScene(macro, p.root(), readJson(copy), index);
  macro.commit();
  REQUIRE(id);
  return *id;
}
}

TEMPLATE_TEST_CASE(
    "the row of patterns stays on its scene", "[integration][scenes][follow][sequencers]",
    Patternist::ProcessModel, EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    const auto intro = p.scene(itv, "Intro");
    const auto verse = p.scene(itv, "Verse");
    p.scene(itv, "Chorus");
    auto list = m.patterns();
    REQUIRE(list.size() == 3);
    for(int i = 0; i < 3; i++)
      list[i].length = 3 + 2 * i;
    editPatterns(p, m, list);
    const auto& inlet = *m.patternSelect;
    const auto shown = [&] { return m.patterns()[m.shownPattern()].length; };
    const auto choose = [&](const Id<Process::Scene>& scene, const QString& entry,
                            const QString& in = {}) {
      const auto tabs = Scenario::patternTabs(inlet);
      const auto tab = ossia::find_if(tabs, [&](auto& t) { return t.scene == scene; });
      REQUIRE(tab != tabs.end());
      QMenu menu;
      Scenario::addSceneActions(menu, inlet, *tab, [] {}, p.ctx());
      for(const auto action : menu.actions())
      {
        if(action->text() == entry && !action->menu())
          return action->trigger();
        if(action->text() == entry)
          for(const auto sub : action->menu()->actions())
            if(sub->text() == in)
              return sub->trigger();
      }
      FAIL("no " << entry.toStdString());
    };

    // The last one is what would play without scenes
    m.setCurrentPattern(2);
    m.showPattern(1);
    REQUIRE(shown() == 5);
    choose(verse, "Same as", "0 - Intro");
    CHECK(played(p, m) == lengths{3, 3, 7});
    CHECK(shown() == 3);
    CHECK(m.shownPattern() == Scenario::patternOfScene(inlet, verse, false));
    stack.undo();
    CHECK(shown() == 5);
    stack.redo();
    CHECK(shown() == 3);

    choose(verse, "Make separate");
    CHECK(m.shownPattern() == Scenario::patternOfScene(inlet, verse, true));
    stack.undo();
    CHECK(shown() == 3);
    stack.undo();
    CHECK(shown() == 5);

    // Another one goes
    for(int pattern : {1, 2})
    {
      m.showPattern(pattern);
      const int length = shown();
      p.submit<RemoveScene>(itv, intro);
      CHECK(played(p, m) == lengths{5, 7});
      CHECK(shown() == length);
      stack.undo();
      CHECK(shown() == length);
    }

    // This one: another, and it is back with it
    m.showPattern(1);
    p.submit<RemoveScene>(itv, verse);
    CHECK(shown() != 5);
    stack.undo();
    CHECK(shown() == 5);
  });
}

TEMPLATE_TEST_CASE(
    "a scene that is copied or cut takes its patterns along",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  using Other = std::conditional_t<
      std::is_same_v<TestType, Patternist::ProcessModel>, EffectSequencer::Model,
      Patternist::ProcessModel>;
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& other = sequencer<Other>(p);
    auto& itv = p.root();
    auto& stack = p.doc->commandStack();
    const auto intro = p.scene(itv, "Intro");
    p.scene(itv, "Verse");
    const auto sized = [&](Piece& p, auto& m, std::vector<int> sizes) {
      auto list = m.patterns();
      REQUIRE(list.size() == sizes.size());
      for(std::size_t i = 0; i < sizes.size(); i++)
        list[i].length = sizes[i];
      editPatterns(p, m, list);
    };
    sized(p, m, {3, 5});
    sized(p, other, {7, 9});
    const auto before = m.patterns();

    const auto copy = copied(itv, intro);
    const int commands = p.commands();
    paste(p, copy);
    CHECK(p.commands() == commands + 1);
    CHECK(played(p, m) == lengths{3, 5, 3});
    CHECK(played(p, other) == lengths{7, 9, 7});
    CHECK(m.patterns().size() == 3);
    stack.undo();
    CHECK(m.patterns() == before);
    stack.redo();
    CHECK(played(p, m) == lengths{3, 5, 3});
    stack.undo();

    // Cut, then put elsewhere
    {
      Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
      cutScene(macro, itv, intro);
      macro.commit();
    }
    CHECK(played(p, m) == lengths{5});
    paste(p, copy);
    CHECK(played(p, m) == lengths{5, 3});
    CHECK(played(p, other) == lengths{9, 7});
    stack.undo();
    stack.undo();
    CHECK(m.patterns() == before);

    // Also while something else chooses the pattern
    p.submit<Process::ChangePortAddress>(
        *m.patternSelect, State::AddressAccessor{address("dev:/pattern")});
    paste(p, copied(itv, intro));
    CHECK(played(p, m) == lengths{3, 5, 3});
    stack.undo();
    stack.undo();

    // Nothing for one that has a list of its own
    Scenario::toggleFollowsScenes(*m.patternSelect, p.ctx());
    const auto own = m.patterns();
    paste(p, copy);
    CHECK(m.patterns() == own);
    CHECK(played(p, other) == lengths{7, 9, 7});

    // Another document: to the ones of the same kind, whatever their order
    {
      Piece q{ctx};
      auto& other2 = sequencer<Other>(q);
      auto& m2 = sequencer<TestType>(q);
      auto& more = sequencer<TestType>(q);
      q.scene(q.root(), "One");
      sized(q, m2, {2});
      sized(q, more, {4});
      sized(q, other2, {6});
      paste(q, copy);
      CHECK(played(q, m2) == lengths{2, 3});
      CHECK(played(q, other2) == lengths{6, 7});
      // As any new scene
      CHECK(played(q, more) == lengths{4, 4});
    }
    // And one without any of them
    {
      Piece q{ctx};
      paste(q, copy);
      CHECK(q.root().scenes()->scenes.size() == 1);
    }
  });
}

TEMPLATE_TEST_CASE(
    "a scene that is pasted gets its own pattern",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  const bool marker = GENERATE(false, true);
  const bool set = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    auto& itv = p.root();
    p.scene(itv, "Intro");
    p.scene(itv, "Verse");
    auto list = m.patterns();
    REQUIRE(list.size() == 2);
    list[0].length = 3;
    list[1].length = 5;
    editPatterns(p, m, list);
    if(set)
      p.submit<Process::ChangePortAddress>(
          *m.patternSelect, State::AddressAccessor{address("dev:/pattern")});
    const auto before = m.patterns();

    Process::Scene copied;
    copied.id = Id<Process::Scene>{77};
    copied.name = QStringLiteral("Break");
    const int commands = p.commands();
    if(marker)
      p.submit<PasteSceneMarker>(itv, TimeVal::fromMsecs(1000), copied);
    else
      p.submit<PasteScene>(itv, copied, -1, false);
    CHECK(p.commands() == commands + 1);
    REQUIRE(itv.scenes()->scenes.size() == 3);
    REQUIRE(m.patterns().size() == 3);
    CHECK(played(p, m) == lengths{3, 5, 5});
    list = m.patterns();
    list[2].length = 9;
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{3, 5, 9});
    p.doc->commandStack().undo();
    p.doc->commandStack().undo();
    CHECK(m.patterns() == before);

    // Another marker of a scene that is there
    if(marker)
    {
      copied.name = QStringLiteral("Verse");
      p.submit<PasteSceneMarker>(itv, TimeVal::fromMsecs(1000), copied);
      CHECK(m.patterns() == before);
    }
  });
}

TEMPLATE_TEST_CASE(
    "a sequencer added by hand gives its interval a first scene",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& itv = p.root();
    const auto json = toJson(itv);
    const auto add = [&] {
      Scenario::Command::Macro macro{new DuplicateSceneMacro, p.ctx()};
      const auto proc = macro.createProcessInNewSlot(
          itv,
          Process::ProcessData{Metadata<ConcreteKey_k, TestType>::get(), QString{}, {}});
      macro.commit();
      REQUIRE(proc);
      return static_cast<TestType*>(proc);
    };
    const auto m = add();
    REQUIRE(itv.scenes());
    REQUIRE(itv.scenes()->scenes.size() == 1);
    CHECK(itv.scenes()->markerAt(TimeVal::zero()));
    CHECK(Scenario::followsScenes(*m->patternSelect));
    p.scene(itv, "Verse");
    CHECK(m->patterns().size() == 2);
    // It finds two of them
    const auto n = add();
    CHECK(itv.scenes()->scenes.size() == 2);
    CHECK(n->patterns().size() == 2);
    for(int i = 0; i < 3; i++)
      p.doc->commandStack().undo();
    CHECK(toJson(itv) == json);
  });
}

TEMPLATE_TEST_CASE(
    "scenes keep their pattern when the patterns are edited",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = numbered<TestType>(p, 3);
    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");
    auto& select = *m.patternSelect;
    auto& stack = p.doc->commandStack();
    const auto follow = [&] { return *select.savedSceneFollow(); };
    const auto before = m.patterns();
    followThem(p, m);
    const Process::SceneFollow automatic = follow();
    REQUIRE(automatic.automatic);
    REQUIRE(m.patterns() == before);
    REQUIRE(played(p, m) == lengths{2, 3, 4});

    // One more at the end: nothing to write
    auto list = before;
    list.push_back(before[0]);
    list.back().length = 9;
    editPatterns(p, m, list);
    CHECK(follow() == automatic);
    CHECK(played(p, m) == lengths{2, 3, 4});
    // A new scene is a copy of the one before it
    p.scene(p.root(), "Bridge");
    CHECK(played(p, m) == lengths{2, 3, 4, 4});
    CHECK(m.patterns().size() == 5);
    stack.undo();
    stack.undo();
    REQUIRE(m.patterns() == before);

    // The first one, duplicated
    list = before;
    list.insert(list.begin() + 1, before[0]);
    list[1].length = 8;
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{2, 3, 4});
    CHECK(follow().automatic);
    const auto duplicated = m.patterns();
    const auto held = follow();
    CHECK(duplicated[0].id == before[0].id);
    CHECK(duplicated[2].id == before[1].id);
    CHECK(duplicated[1].id != StepId{});
    CHECK(!ossia::contains(before, duplicated[1]));
    stack.undo();
    CHECK(m.patterns() == before);
    CHECK(follow() == automatic);
    stack.redo();
    CHECK(m.patterns() == duplicated);
    CHECK(follow() == held);

    // Moved
    list = m.patterns();
    std::rotate(list.begin(), list.begin() + 3, list.end());
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{2, 3, 4});

    p.scene(p.root(), "Bridge");
    CHECK(played(p, m) == lengths{2, 3, 4, 4});
    stack.undo();

    // Removed: its scene has none, and has it again after an undo
    list = m.patterns();
    std::erase_if(list, [](const auto& pat) { return pat.length == 3; });
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{2, 0, 4});

    // A new one does not take the id of the one that is gone
    list = m.patterns();
    list.push_back(list[0]);
    list.back().length = 7;
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{2, 0, 4});

    const auto json = toJson(static_cast<const Process::ProcessModel&>(m));
    const auto copy = reloaded<TestType>(p, json);
    CHECK(copy->patterns() == m.patterns());
    CHECK(played(p, *copy) == lengths{2, 0, 4});
    CHECK(toJson(static_cast<const Process::ProcessModel&>(*copy)) == json);

    stack.undo();
    stack.undo();
    CHECK(played(p, m) == lengths{2, 3, 4});

    // The other edits keep the ids
    list = m.patterns();
    for(auto& pat : list)
      pat.division = 8;
    list[2].name = "Chorus";
    list[1].id = StepId{};
    const auto ids = Process::patternRefs(m.patterns());
    editPatterns(p, m, list);
    for(int i = 0; i < std::ssize(ids); i++)
      CHECK(m.patterns()[i].id == ids[i].id);
    CHECK(played(p, m) == lengths{2, 3, 4});

    // And so does not following the scenes for a while
    const auto chosen = follow();
    Scenario::toggleFollowsScenes(select, p.ctx());
    CHECK_FALSE(Scenario::followsScenes(select));
    Scenario::toggleFollowsScenes(select, p.ctx());
    process_events();
    CHECK(follow() == chosen);
    CHECK(played(p, m) == lengths{2, 3, 4});
  });
}

TEMPLATE_TEST_CASE(
    "a table that was made by hand goes on with its patterns",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = numbered<TestType>(p, 3);
    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");
    auto& itv = p.root();
    auto& select = *m.patternSelect;
    const auto& scenes = itv.scenes()->scenes;

    Process::SceneFollow table;
    table.values = {{scenes[0].id, ossia::value{2}}, {scenes[1].id, ossia::value{0}}};
    table.otherwise = ossia::value{1};
    table.setScenes(score::IDocument::unsafe_path(itv), *itv.scenes());
    p.submit<Process::SetSceneFollow>(select, table);
    CHECK(select.savedSceneFollow()->values.empty());
    CHECK(!select.savedSceneFollow()->otherwise);
    CHECK(!select.savedSceneFollow()->automatic);
    CHECK(select.savedSceneFollow()->patterns.at(scenes[0].id) == m.patterns()[2].id);
    const auto shown = [&] {
      const auto res = Process::resolveFollow(
          select, *select.savedSceneFollow(), table.owner, *itv.scenes());
      return std::pair{res.values, res.otherwise};
    };
    CHECK(shown() == std::pair{table.values, table.otherwise});

    auto list = m.patterns();
    list.insert(list.begin(), list[0]);
    list[0].id = StepId{};
    list[0].length = 9;
    editPatterns(p, m, list);
    CHECK(shown().first.at(scenes[0].id) == ossia::value{3});
    CHECK(shown().first.at(scenes[1].id) == ossia::value{1});
    CHECK(shown().second == ossia::value{2});

    // Without its pattern a scene keeps the last one, not that of the others
    list = m.patterns();
    list.erase(list.begin() + 1);
    editPatterns(p, m, list);
    CHECK(played(p, m) == lengths{4, 0, 3});
    p.doc->commandStack().undo();
    CHECK(shown().first.at(scenes[1].id) == ossia::value{1});
  });
}

TEMPLATE_TEST_CASE(
    "the numbers of patterns in a saved table become the patterns",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = numbered<TestType>(p, 3);
    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    const auto& scenes = p.root().scenes()->scenes;
    m.patternSelect->setSceneFollow(Process::automaticFollow());

    // As it was before the patterns had ids
    auto json = toJson(static_cast<const Process::ProcessModel&>(m));
    json.replace(QByteArray{"\"SceneFollow\":{\"Automatic\":true}"},
                 QStringLiteral("\"SceneFollow\":{\"Scenes\":["
                                "{\"id\":%1,\"Name\":\"Intro\",\"Value\":{\"Int\":2}},"
                                "{\"id\":%2,\"Name\":\"Verse\",\"Value\":{\"Int\":7}}]}")
                     .arg(scenes[0].id.val())
                     .arg(scenes[1].id.val())
                     .toUtf8());
    for(const auto& pat : m.patterns())
      json.replace(
          QByteArray{"\"Id\":" + QByteArray::number(pat.id.val()) + ",\"Le"},
          QByteArray{"\"Le"});
    REQUIRE(json.contains("\"Int\":2"));

    const auto old = reloaded<TestType>(p, json);
    REQUIRE(std::ssize(old->patterns()) == 3);
    for(int i = 0; i < 3; i++)
    {
      CHECK(old->patterns()[i].id != StepId{});
      CHECK(old->patterns()[i].length == 2 + i);
    }
    const auto& follow = *old->patternSelect->savedSceneFollow();
    CHECK(follow.patterns.at(scenes[0].id) == old->patterns()[2].id);
    // Not a pattern that is there: as it was
    CHECK(follow.values.at(scenes[1].id) == ossia::value{7});
    CHECK(follow.values.size() == 1);
  });
}

TEST_CASE(
    "the second scene does not play the copy of the first pattern",
    "[integration][scenes][follow][sequencers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& notes = numbered<Patternist::ProcessModel>(p, 3);
    auto& fx = numbered<EffectSequencer::Model>(p, 3);
    addLane(fx, -1, EffectSequencer::laneGraphKey(), {}, p.ctx());
    notes.switchQuantification->setValue(1.f);
    fx.quantization->setValue(1.f);
    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    p.scene(p.root(), "Chorus");
    followThem(p, notes);
    followThem(p, fx);

    Stepper play{*p.doc};
    const auto run = [&] {
      play.tick();
      play.tick();
      play.gui();
    };
    const auto shownLengths = [&] {
      return lengths{
          notes.patterns()[notes.shownPattern()].length,
          fx.patterns()[fx.shownPattern()].length};
    };
    run();
    launch(p.root(), 1);
    run();
    CHECK(shownLengths() == lengths{3, 3});

    // While it plays
    const auto duplicate = [&](auto& m) {
      auto list = m.patterns();
      list.insert(list.begin() + 1, list[0]);
      editPatterns(p, m, list);
    };
    duplicate(notes);
    duplicate(fx);
    run();
    launch(p.root(), 0);
    run();
    CHECK(shownLengths() == lengths{2, 2});
    launch(p.root(), 1);
    run();
    CHECK(shownLengths() == lengths{3, 3});
    launch(p.root(), 2);
    run();
    CHECK(shownLengths() == lengths{4, 4});
    p.doc->commandStack().undo();
    p.doc->commandStack().undo();
    launch(p.root(), 1);
    run();
    CHECK(shownLengths() == lengths{3, 3});
  });
}

TEMPLATE_TEST_CASE(
    "a sequencer that follows the scenes waits for the first one",
    "[integration][scenes][follow][sequencers]", Patternist::ProcessModel,
    EffectSequencer::Model)
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& m = sequencer<TestType>(p);
    p.scene(p.root(), "Intro");
    p.scene(p.root(), "Verse");
    REQUIRE(Scenario::followsScenes(*m.patternSelect));
    for(int run = 0; run < 2; run++)
    {
      Stepper play{*p.doc};
      const auto& inlets = play.plug.context().setup.inlets;
      const auto it = inlets.find(m.patternSelect.get());
      REQUIRE(it != inlets.end());
      const auto node = dynamic_cast<ossia::step_scene_switch*>(it->second.first.get());
      REQUIRE(node);
      for(int i = 0; i < 4; i++)
        play.tick();
      CHECK(node->waiting());
      launch(p.root(), run);
      play.tick();
      play.tick();
      CHECK(!node->waiting());
      CHECK(node->current_pattern == run);
    }
    // Without the scenes it plays at once
    Scenario::toggleFollowsScenes(*m.patternSelect, p.ctx());
    Stepper play{*p.doc};
    const auto node = dynamic_cast<ossia::step_scene_switch*>(
        play.plug.context().setup.inlets.find(m.patternSelect.get())->second.first.get());
    play.tick();
    CHECK(!node->waiting());
    // A scene that is followed while it plays does not stop it
    Scenario::toggleFollowsScenes(*m.patternSelect, p.ctx());
    process_events();
    play.tick();
    play.tick();
    CHECK(!node->waiting());
  });
}

TEST_CASE("the processes of a scene run each time it starts", "[integration][scenes][processes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::register_ports_process(ctx);
    Piece p{ctx};
    p.scene(p.root(), "Intro");
    const auto verse = p.scene(p.root(), "Verse");
    const auto add = [&] {
      p.submit<AddSceneProcess>(
          *p.root().sceneModel(verse),
          Metadata<ConcreteKey_k, score::test::PortsProcess>::get(),
          QStringLiteral("value>value"));
    };
    const bool live = GENERATE(false, true);
    if(!live)
      add();
    Stepper play{*p.doc};
    play.tick();
    if(live)
    {
      add();
      play.tick();
    }
    auto& process = *p.root().sceneModel(verse)->processes.begin();
    const auto& inlets = play.plug.context().setup.inlets;
    const auto it = inlets.find(process.inlets()[0]);
    REQUIRE(it != inlets.end());
    auto& node = dynamic_cast<score::test::answering&>(*it->second.first);
    int runs = 0;
    node.on_token = [&](const ossia::token_request&) { runs++; };
    play.tick();
    CHECK(runs == 0);
    launch(p.root(), 1);
    play.tick();
    play.tick();
    CHECK(runs == 1);
    launch(p.root(), 0);
    play.tick();
    CHECK(runs == 1);
    launch(p.root(), 1);
    play.tick();
    play.tick();
    CHECK(runs == 2);
    // Removed while it plays
    p.submit<RemoveSceneProcess>(process);
    play.tick();
    launch(p.root(), 0);
    play.tick();
    launch(p.root(), 1);
    play.tick();
  });
}
