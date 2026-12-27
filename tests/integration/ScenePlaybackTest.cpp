// Scenes and states while a document plays: what they ask reaches the clock of
// the interval and the inlets of the running processes in the temporal pass, at
// the sample of the state, without the GUI thread.

#include <Process/Commands/Properties.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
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
