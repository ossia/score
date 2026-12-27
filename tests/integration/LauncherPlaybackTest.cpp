// A launcher among the rest of a score: scenes asked by states, inlets which
// follow the same scenes, remotes and scripts. Buffer by buffer from the test
// thread, so that the samples are exact.

#include <State/Expression.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/TimeSync/SetTrigger.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesModel.hpp>
#include <Midi/MidiProcess.hpp>
#include <Patternist/PatternModel.hpp>
#include <Protocols/MIDI/MIDIDevice.hpp>
#include <Protocols/MIDI/MIDIProtocolFactory.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QKeyEvent>

#include <QThread>
#include <random>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <score/model/EntitySerialization.hpp>

#include <score/plugins/SerializableHelpers.hpp>

#include <libremidi/cmidi2.hpp>

#include <QFile>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Played.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Scriptable.hpp>
#include <score_test/Stepper.hpp>

using namespace Clips;
using namespace Scenario::Command;
using score::test::base_interval;
using score::test::process_events;
using score::test::Stepper;

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");

struct Piece
{
  const score::GUIApplicationContext& app;
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  double rate = app.settings<Audio::Settings::Model>().getRate();
  Launcher::Model& launcher;

  enum Where
  {
    InRoot,
    InNodal,
    InBox,
    InLaterBox
  };
  static constexpr int later = 4096;
  explicit Piece(const score::GUIApplicationContext& app, Where where = InRoot)
      : app{app}
      , doc{*score::test::new_document(app)}
      , launcher{make(where)}
  {
  }

  Launcher::Model& make(Where where)
  {
    const auto key = Metadata<ConcreteKey_k, Launcher::Model>::get();
    if(where == InRoot)
      return static_cast<Launcher::Model&>(
          *score::test::add_process(doc, score::uuids::toByteArray(key.impl()), {}));
    if(where == InNodal)
    {
      auto nodal = score::test::add_process(
          doc, QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb"), {});
      REQUIRE(nodal);
      auto add = new AddChildProcess{*nodal, key, {}, QPointF{}};
      CommandDispatcher<>{ctx.commandStack}.submit(add);
      return static_cast<Launcher::Model&>(
          Process::asHost(nodal)->childProcesses().at(add->processId()));
    }
    // The box plays the scenes of the root.
    for(auto name : {"Verse", "Chorus"})
      submit<AddScene>(root(), QString::fromLatin1(name));
    auto& scenar = score::test::base_scenario(doc);
    Macro m{new AddProcessInNewBoxMacro, ctx};
    auto before = scenar.startEvent().states().front();
    if(where == InLaterBox)
      before = m.createIntervalAfter(scenar, before, {Stepper::samples(later, rate), 0.1})
                   .endState();
    auto& box = m.createIntervalAfter(
        scenar, before, {Stepper::samples(480000, rate), 0.1});
    auto& res = static_cast<Launcher::Model&>(*m.createProcess(box, key, {}, {}));
    m.commit();
    return res;
  }

  Scenario::IntervalModel& root() const { return base_interval(doc); }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx.commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }

  LauncherClip& clip(int lane, int row, const QString& name)
  {
    return clip(
        launcher, lane, row, name, Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
  }
  LauncherClip& clip(
      Launcher::Model& launcher, int lane, int row, const QString& name,
      const UuidKey<Process::ProcessModel>& content)
  {
    Id<LauncherClip> id;
    {
      Macro m{new Clips::Command::EditLauncher, ctx};
      Launcher::Grid g{m, launcher};
      const auto [l, s] = g.cell({lane, row});
      id = g.edit.create(
          launcher, l, s, Stepper::samples(48000, rate), [&](LauncherClip& c) {
        c.metadata().setName(name);
        auto p = c.placement();
        p.launch.quantization = 0.;
        c.setPlacement(p);
        AddOnlyProcessToInterval cmd{
            c.content(), content, {}, QPointF{}};
        cmd.redo(c.content(), ctx);
      });
      m.submit(new Clips::Command::AddClips{g.edit.finish()});
      m.commit();
    }
    process_events();
    return launcher.clips.at(id);
  }

  void trigger(
      LauncherClip& clip, const QString& text, LaunchMode mode = LaunchMode::Trigger,
      const QString& release = {})
  {
    const auto parse = [](const QString& t) {
      return t.isEmpty() ? State::Expression{} : State::parseExpression(t).value();
    };
    EditBuilder e{ctx};
    auto placement = clip.placement();
    placement.launch.mode = mode;
    placement.launch.trigger.expression = parse(text);
    placement.launch.release.expression = parse(release);
    e.place(clip, placement);
    submit<Clips::Command::SetClipsLaunch>(e.finish());
  }
  std::optional<Id<LauncherClip>> playing(Stepper& play) const
  {
    play.gui();
    return launcher.status(launcher.lanes()[0].id).playing;
  }

  State::AddressAccessor sceneAddress(const char* member) const
  {
    auto a = LocalTree::scriptableAddress(root());
    REQUIRE(a.isSet());
    auto res = State::parseAddressAccessor(a.toString() + "/scene/" + member);
    REQUIRE(res);
    return *res;
  }
  //! The scenes, and what stops a lane, do not wait for a bar.
  void now() { submit<SetSceneSettings>(root(), 0., std::chrono::milliseconds{0}); }
  void rename(int row, const QString& name)
  {
    submit<RenameScene>(root(), root().scenes()->scenes[row].id, name);
  }
};

Device::Node keys(const libremidi::port_information& port)
{
  Protocols::MIDISpecificSettings midi;
  midi.io = Protocols::MIDISpecificSettings::IO::In;
  midi.handle = port;
  Device::DeviceSettings settings;
  settings.name = "keys";
  settings.protocol = Protocols::MIDIInputProtocolFactory::static_concreteKey();
  settings.deviceSpecificSettings = QVariant::fromValue(midi);

  const auto add = [](Device::Node& to, const char* name) -> Device::Node& {
    Device::AddressSettings a;
    a.name = name;
    a.value = int32_t{0};
    a.ioType = ossia::access_mode::BI;
    return to.emplace_back(a, &to);
  };
  Device::Node dev{settings, nullptr};
  auto& channel = add(dev, "1");
  add(add(channel, "on"), "36");
  add(add(channel, "off"), "36");
  return dev;
}

//! The computer keyboard as a MIDI device: the first key is the note 36.
void key(bool pressed, quint32 scancode = 0x1E)
{
  QKeyEvent ev{
      pressed ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_A, {}, scancode, 0, 0};
  QCoreApplication::sendEvent(qApp, &ev);
}

//! Where the content of a clip begins in the buffer being computed
std::vector<int64_t> starts(const Stepper& play, const LauncherClip& clip)
{
  std::vector<int64_t> res;
  auto& outlets = play.plug.context().setup.outlets;
  auto& midi = *score::test::played_by(clip.content()).front();
  auto it = outlets.find(midi.outlets().front());
  REQUIRE(it != outlets.end());
  for(const auto& tk : it->second.first->requested_tokens)
    if(tk.prev_date == ossia::time_value{0} && tk.date > tk.prev_date)
      res.push_back(tk.start_sample);
  return res;
}
}

TEST_CASE(
    "a state of a nested scenario changes the scene: the launcher and an inlet change on "
    "its sample",
    "[integration][launcher][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& verse = p.clip(0, 0, "verse");
    auto& chorus = p.clip(0, 1, "chorus");
    p.rename(0, "Verse");
    p.rename(1, "Chorus");
    p.now();

    auto smooth = score::test::add_process(p.doc, smooth_uuid, {});
    REQUIRE(smooth);
    auto& amount = score::test::control_named(*smooth, "Amount");
    {
      Process::SceneFollow f;
      f.setScenes(score::IDocument::unsafe_path(p.root()), *p.root().scenes());
      f.values.insert({p.root().scenes()->scenes[0].id, 0.1f});
      f.values.insert({p.root().scenes()->scenes[1].id, 0.2f});
      p.submit<Process::SetSceneFollow>(amount, std::move(f));
    }

    // Inside a box which starts at 300: 1000 in all
    auto& scenar = score::test::base_scenario(p.doc);
    Scenario::StateModel* st{};
    {
      Macro m{new AddProcessInNewBoxMacro, p.ctx};
      auto& begin = m.createIntervalAfter(
          scenar, scenar.startEvent().states().front(), {Stepper::samples(300, p.rate), 0.3});
      auto& box = m.createIntervalAfter(
          scenar, begin.endState(), {Stepper::samples(48000, p.rate), 0.3});
      auto& nested = static_cast<Scenario::ProcessModel&>(*m.createProcess(
          box, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, {}));
      auto& itv = m.createIntervalAfter(
          nested, nested.startEvent().states().front(),
          {Stepper::samples(700, p.rate), 0.3});
      m.commit();
      st = &nested.state(itv.endState());
    }
    p.submit<AddMessagesToState>(
        *st, State::MessageList{{p.sceneAddress("launch"), std::string{"Chorus"}}});

    Stepper play{p.doc};
    Launcher::launchScene(p.launcher, p.launcher.rows()[0].scene);
    Stepper::values got;
    std::vector<int64_t> v, c;
    play.between = [&] {
      got = play.received(amount);
      v = starts(play, verse);
      c = starts(play, chorus);
    };
    play.tick();
    CHECK(got == Stepper::values{{0, ossia::value{0.1f}}});
    CHECK(v == std::vector<int64_t>{0});
    CHECK(c.empty());
    // The interface does nothing in between.
    play.tick();
    REQUIRE(got.size() == 1);
    CHECK(got[0].second == ossia::value{0.2f});
    CHECK(c == std::vector<int64_t>{got[0].first});
    // The rounding of the dates of the two intervals
    CHECK(std::abs(got[0].first - (1000 - 512)) <= 1);
    CHECK(v.empty());

    play.gui();
    CHECK(p.launcher.status(p.launcher.lanes()[0].id).playing == chorus.id());
  });
}

TEST_CASE(
    "a launcher in another process or in a box follows the scenes on their sample, one in "
    "a clip does not",
    "[integration][launcher][scenes]")
{
  const auto where = GENERATE(Piece::InRoot, Piece::InNodal, Piece::InBox);
  const bool nested = GENERATE(false, true);
  const int frames = GENERATE(17, 64, 512, 4096);
  INFO("place " << int(where) << (nested ? ", nested" : "") << ", buffers of " << frames);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    Piece p{ctx, where};
    LauncherClip* chorus{};
    if(nested)
    {
      auto& outer = p.clip(
          p.launcher, 0, 1, "outer", Metadata<ConcreteKey_k, Launcher::Model>::get());
      auto& inner = static_cast<Launcher::Model&>(*score::test::played_by(outer.content()).front());
      chorus = &p.clip(
          inner, 0, 1, "chorus", Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    }
    else
    {
      chorus = &p.clip(0, 1, "chorus");
    }
    p.rename(1, "Chorus");
    p.now();

    auto& scenar = score::test::base_scenario(p.doc);
    Scenario::StateModel* st{};
    {
      Macro m{new AddProcessInNewBoxMacro, p.ctx};
      auto& start = m.createState(scenar, scenar.startEvent().id(), 0.5);
      auto& itv = m.createIntervalAfter(
          scenar, start.id(), {Stepper::samples(1000, p.rate), 0.5});
      m.commit();
      st = &scenar.state(itv.endState());
    }
    p.submit<AddMessagesToState>(
        *st, State::MessageList{{p.sceneAddress("launch"), std::string{"Chorus"}}});

    Stepper play{p.doc, frames};
    std::vector<int64_t> began;
    int64_t now = 0;
    play.between = [&] {
      for(auto s : starts(play, *chorus))
        began.push_back(now + s);
    };
    for(; now < 6000; now += frames)
      play.tick();
    if(nested)
    {
      CHECK(began.empty());
      return;
    }
    REQUIRE(began.size() == 1);
    CHECK(std::abs(began[0] - 1000) <= 1);
  });
}

TEST_CASE(
    "the clips of a launcher go to the scenes of the same name when its box has others",
    "[integration][launcher][scenes][level]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using enum Scenario::SceneLevel;
    Piece p{ctx, Piece::InBox};
    auto& launcher = p.launcher;
    auto& stack = p.doc.commandStack();
    auto& box = *Scenario::closestParentInterval(&launcher);
    REQUIRE(box.sceneLevel() == Parent);
    REQUIRE(launcher.scenesInterval() == &p.root());
    auto& verse = p.clip(0, 0, "verse");
    auto& chorus = p.clip(0, 1, "chorus");
    const auto names = [&] {
      QStringList res;
      for(const auto& row : launcher.rows())
        res << (row.known ? row.name : '(' + row.name + ')');
      return res;
    };
    const auto sceneOf = [&](const LauncherClip& c) {
      for(const auto& row : launcher.rows())
        if(row.scene == c.scene())
          return row.name;
      return QString{};
    };
    REQUIRE(names() == QStringList{"Verse", "Chorus"});
    const auto before = launcher.placement();

    p.submit<SetSceneLevel>(box, Own);
    CHECK(launcher.scenesInterval() == &box);
    CHECK(launcher.hasScenes());
    CHECK(names() == QStringList{"Verse", "Chorus"});
    p.submit<RemoveScene>(box, box.scenes()->scenes[1].id);
    p.submit<AddScene>(box, QStringLiteral("Bridge"));
    p.submit<AddScene>(p.root(), QStringLiteral("Outro"));
    // The same number
    REQUIRE(box.scenes()->scenes.back().id == p.root().scenes()->scenes.back().id);
    auto& bridge = p.clip(1, 1, "bridge");
    CHECK(names() == QStringList{"Verse", "Bridge", "(Removed scene)"});
    const auto own = launcher.placement();
    const auto json = score::test::save_as_json(p.doc);

    p.submit<SetSceneLevel>(box, Parent);
    CHECK(names() == QStringList{"Verse", "Chorus", "Outro", "(Removed scene)", "(Bridge)"});
    CHECK(sceneOf(verse) == "Verse");
    CHECK(sceneOf(bridge) == "Bridge");
    score::test::replay_last_command(p.doc);
    CHECK(names() == QStringList{"Verse", "Chorus", "Outro", "(Removed scene)", "(Bridge)"});
    stack.undo();
    CHECK(launcher.placement() == own);
    CHECK(names() == QStringList{"Verse", "Bridge", "(Removed scene)"});
    CHECK(score::test::save_as_json(p.doc) == json);
    stack.redo();
    p.submit<SetSceneLevel>(box, Own);
    CHECK(sceneOf(bridge) == "Bridge");
    CHECK(names() == QStringList{"Verse", "Bridge", "(Removed scene)"});

    p.submit<SetSceneLevel>(box, None);
    CHECK(!launcher.hasScenes());
    CHECK(launcher.scenesInterval() == &box);
    CHECK(sceneOf(verse) == "Verse");
    p.submit<SetSceneLevel>(box, Parent);
    CHECK(sceneOf(verse) == "Verse");
    CHECK(launcher.rows()[0].known);
    while(launcher.placement() != before && stack.canUndo())
      stack.undo();
    CHECK(sceneOf(verse) == "Verse");
    CHECK(sceneOf(chorus) == "Chorus");

    // A clip only plays in its own scene: nothing inside follows the others
    CHECK(verse.content().sceneLevel() == None);
    CHECK(!Scenario::closestParentWithScenes(verse.content()));
    // Also in a file from before the intervals said it
    auto older = toJson(verse);
    older.replace("\"OwnScenes\":true,", "").replace(",\"OwnScenes\":true", "");
    REQUIRE(!older.contains("OwnScenes"));
    const auto saved = readJson(older);
    JSONObject::Deserializer des{saved};
    const LauncherClip loaded{des, p.ctx, &launcher};
    CHECK(loaded.content().sceneLevel() == None);
  });
}

TEST_CASE(
    "a launcher that does not follow the scenes launches its rows by itself",
    "[integration][launcher][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& verse = p.clip(0, 0, "verse");
    auto& chorus = p.clip(0, 1, "chorus");
    auto& other = p.clip(1, 0, "other");
    p.now();
    CHECK(!score::test::save_as_json(p.doc).contains("FollowsScenes"));
    p.submit<Clips::SetFollowsScenes>(p.launcher, false);
    CHECK(score::test::save_as_json(p.doc).contains("FollowsScenes"));
    score::test::replay_last_command(p.doc);
    CHECK(!p.launcher.followsScenes());
    const auto& lanes = p.launcher.lanes();
    const auto rows = p.launcher.rows();
    std::vector<ossia::value> asked;
    QObject::connect(
        &p.root(), &Scenario::IntervalModel::sceneRequested, &p.launcher,
        [&](const Process::SceneRequest& r) { asked.push_back(r.scene); });
    const auto playing = [&](Stepper& play, int lane) {
      play.gui();
      return p.launcher.status(lanes[lane].id).playing;
    };

    Stepper play{p.doc};
    play.tick();
    p.root().sceneRequested(
        {.scene = 0, .quantization = 0., .asker = Process::SceneAsker::Interface});
    play.tick();
    play.tick();
    CHECK(!playing(play, 0));
    CHECK(p.root().sceneStatus().current == rows[0].scene);
    asked.clear();

    // Together, and here only
    std::vector<int64_t> a, b;
    play.between = [&] {
      a = starts(play, verse);
      b = starts(play, other);
    };
    Launcher::launchScene(p.launcher, rows[0].scene);
    play.tick();
    CHECK(a.size() == 1);
    CHECK(a == b);
    play.tick();
    CHECK(playing(play, 0) == verse.id());
    CHECK(playing(play, 1) == other.id());
    CHECK(asked.empty());
    Launcher::launchScene(p.launcher, rows[1].scene);
    play.tick();
    play.tick();
    CHECK(playing(play, 0) == chorus.id());
    // It has nothing for this one
    CHECK(!playing(play, 1));
    CHECK(p.root().sceneStatus().current == rows[0].scene);
    CHECK(asked.empty());

    // While it plays
    p.doc.commandStack().undo();
    process_events();
    REQUIRE(p.launcher.followsScenes());
    play.tick();
    Launcher::launchScene(p.launcher, rows[0].scene);
    CHECK(asked.size() == 1);
    play.tick();
    play.tick();
    CHECK(playing(play, 0) == verse.id());
  });
}

TEST_CASE(
    "a launcher in a box that starts within a scene, and within a buffer, plays that scene",
    "[integration][launcher][scenes][level]")
{
  const int frames = GENERATE(64, 512, 4096);
  // In the box, maybe in the buffer where it starts
  const bool later = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.submit<AddScene>(p.root(), QStringLiteral("Chorus"));
    auto& scenar = score::test::base_scenario(p.doc);
    Macro m{new AddProcessInNewBoxMacro, p.ctx};
    auto& before = m.createIntervalAfter(
        scenar, scenar.startEvent().states().front(),
        {Stepper::samples(3000, p.rate), 0.1});
    auto& box = m.createIntervalAfter(
        scenar, before.endState(), {Stepper::samples(480000, p.rate), 0.1});
    auto& launcher = static_cast<Launcher::Model&>(
        *m.createProcess(box, Metadata<ConcreteKey_k, Launcher::Model>::get(), {}, {}));
    auto& start = m.createState(scenar, scenar.startEvent().id(), 0.7);
    auto& until = m.createIntervalAfter(
        scenar, start.id(), {Stepper::samples(3200, p.rate), 0.7});
    m.commit();
    if(later)
      p.submit<AddMessagesToState>(
          scenar.state(until.endState()),
          State::MessageList{{p.sceneAddress("launch"), std::string{"Chorus"}}});
    auto& clip = p.clip(
        launcher, 0, 0, "clip", Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    p.now();

    Stepper play{p.doc, frames};
    std::vector<int64_t> began;
    int64_t now = 0;
    play.between = [&] {
      for(auto s : starts(play, clip))
        began.push_back(now + s);
    };
    play.tick();
    now += frames;
    if(!later)
      p.root().sceneRequested(
        {.scene = 0, .quantization = 0., .asker = Process::SceneAsker::Interface});
    for(; now < 9000; now += frames)
      play.tick();
    REQUIRE(began.size() == 1);
    CHECK(std::abs(began[0] - (later ? 3200 : std::max(3000, frames))) <= 1);
  });
}

TEST_CASE(
    "The last launch asked from the interface wins in its lane", "[integration][launcher][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& verse = p.clip(0, 0, "verse");
    auto& chorus = p.clip(0, 1, "chorus");
    auto& solo = p.clip(0, 2, "solo");
    const auto lane = p.launcher.lanes()[0].id;
    const auto scene = [&](int row) {
      Launcher::launchScene(p.launcher, p.launcher.rows()[row].scene);
    };
    const auto status = [&](Stepper& play) {
      play.gui();
      return p.launcher.status(lane);
    };

    SECTION("before the start")
    {
      p.now();
      const bool clip_last = GENERATE(false, true);
      if(!clip_last)
        p.launcher.setPending(Launcher::Request{.clip = solo.id()});
      p.launcher.setPending(p.launcher.rows()[1].scene);
      if(clip_last)
        p.launcher.setPending(Launcher::Request{.clip = solo.id()});
      Stepper play{p.doc};
      process_events();
      play.tick();
      CHECK(status(play).playing == (clip_last ? solo.id() : chorus.id()));
    }
    SECTION("while a scene waits for its bar")
    {
      p.submit<SetSceneSettings>(p.root(), 1., std::chrono::milliseconds{0});
      Stepper play{p.doc};
      scene(0);
      play.tick();
      REQUIRE(status(play).playing == verse.id());

      scene(1);
      process_events();
      play.tick();
      auto told = status(play);
      REQUIRE(p.root().sceneStatus().pending);
      const auto left = p.root().sceneStatus().wait;
      REQUIRE(left);
      CHECK(*left > TimeVal::zero());
      CHECK(*left <= TimeVal::fromMsecs(2000.));
      play.tick();
      play.gui();
      CHECK(p.root().sceneStatus().wait < left);
      CHECK(told.waits == Launcher::LaneStatus::Start);
      CHECK(told.waiting == chorus.id());
      REQUIRE(told.wait);
      CHECK(*told.wait > TimeVal::zero());

      const bool stops = GENERATE(false, true);
      if(stops)
        Launcher::launch(p.launcher, {.kind = Launcher::Request::StopAll});
      else
        Launcher::launch(p.launcher, {.clip = solo.id(), .quantization = 1.});
      play.tick();
      told = status(play);
      CHECK(p.root().sceneStatus().pending.has_value() == !stops);
      CHECK(told.waits == (stops ? Launcher::LaneStatus::Stop : Launcher::LaneStatus::Start));
      CHECK(told.waiting == (stops ? std::nullopt : std::optional{solo.id()}));

      for(int i = 0; i < 2.5 * p.rate / play.frames; i++)
        play.tick();
      told = status(play);
      CHECK(told.waits == Launcher::LaneStatus::Nothing);
      CHECK(told.playing == (stops ? std::nullopt : std::optional{solo.id()}));
    }
  });
}

TEST_CASE(
    "A scene launched before its interval plays is shown", "[integration][launcher][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx, Piece::InLaterBox};
    auto& box = *Scenario::closestParentInterval(&p.launcher);
    // The box has its own scenes
    for(int i = 0; i < 2; i++)
      p.submit<AddScene>(box, QStringLiteral("Scene %1").arg(i));
    p.submit<SetSceneSettings>(box, 0., std::chrono::milliseconds{0});
    auto& verse = p.clip(0, 0, "verse");
    auto& chorus = p.clip(0, 1, "chorus");
    const auto first = verse.scene(), second = chorus.scene();
    const auto waiting = [&] { return box.sceneStatus().pending; };

    SECTION("and starts with it")
    {
      Stepper play{p.doc};
      play.tick();
      play.gui();
      REQUIRE(!box.executing());
      Launcher::launchScene(p.launcher, first);
      CHECK(waiting() == first);
      Launcher::launchScene(p.launcher, second);
      CHECK(waiting() == second);
      CHECK(Scenario::sceneStatusText(box) == "> 1 - Scene 1");
      play.tick();
      play.gui();
      CHECK(waiting() == second);
      for(int i = 0; i < 2 * Piece::later / play.frames; i++)
        play.tick();
      CHECK(p.playing(play) == chorus.id());
      CHECK(!waiting());
      CHECK(box.sceneStatus().current == second);
    }
    SECTION("when it is asked as the next or the previous one")
    {
      Stepper play{p.doc};
      play.tick();
      const auto ask = [&](Process::SceneRequest::Kind kind) {
        Process::SceneRequest r;
        r.kind = kind;
        box.sceneRequested(r);
      };
      ask(Process::SceneRequest::Previous);
      CHECK(!waiting());
      ask(Process::SceneRequest::Next);
      CHECK(waiting() == first);
      ask(Process::SceneRequest::Next);
      CHECK(waiting() == second);
      ask(Process::SceneRequest::Next);
      CHECK(waiting() == second);
      const bool back = GENERATE(false, true);
      if(back)
      {
        ask(Process::SceneRequest::Previous);
        CHECK(waiting() == first);
      }
      for(int i = 0; i < 2 * Piece::later / play.frames; i++)
        play.tick();
      CHECK(p.playing(play) == (back ? verse : chorus).id());
      CHECK(!waiting());
      CHECK(box.sceneStatus().current == (back ? first : second));
    }
    SECTION("until it is cancelled")
    {
      Stepper play{p.doc};
      play.tick();
      Launcher::launchScene(p.launcher, first);
      CHECK(waiting() == first);
      Process::SceneRequest r;
      r.kind = Process::SceneRequest::Cancel;
      box.sceneRequested(r);
      CHECK(!waiting());
      for(int i = 0; i < 2 * Piece::later / play.frames; i++)
        play.tick();
      CHECK(!p.playing(play));
    }
    SECTION("until the end, while something else plays")
    {
      auto& scenar = score::test::base_scenario(p.doc);
      auto& other
          = scenar.intervals.at(*scenar.state(box.startState()).previousInterval());
      Stepper play{p.doc};
      play.plug.reload(true, other);
      play.tick();
      REQUIRE(!box.sceneStatus().running);
      Launcher::launchScene(p.launcher, first);
      CHECK(waiting() == first);
      CHECK(Scenario::sceneStatusText(box) == "> 0 - Scene 0");
      play.plug.finished();
      process_events();
      CHECK(!waiting());

      Stepper again{p.doc};
      process_events();
      for(int i = 0; i < 2 * Piece::later / play.frames; i++)
        again.tick();
      CHECK(!p.playing(again));
    }
  });
}

TEST_CASE("A clip waits as its scene does", "[integration][launcher][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& verse = p.clip(0, 0, "verse");
    auto& black = p.clip(0, 1, "black");
    const auto lane = p.launcher.lanes()[0].id;
    {
      EditBuilder e{p.ctx};
      for(auto clip : {&verse, &black})
      {
        auto placement = clip->placement();
        placement.launch.quantization.reset();
        e.place(*clip, placement);
      }
      p.submit<Clips::Command::SetClipsLaunch>(e.finish());
    }
    p.submit<SetSceneSettings>(p.root(), 1., std::chrono::milliseconds{0});
    p.submit<SetSceneLaunch>(p.root(), black.scene(), 0., std::nullopt);
    Stepper play{p.doc};
    for(int i = 0; i < 0.1 * p.rate / play.frames; i++)
      play.tick();
    Launcher::launch(p.launcher, {.clip = verse.id()});
    play.tick();
    play.gui();
    CHECK(!p.launcher.status(lane).playing);
    CHECK(p.launcher.status(lane).waiting == verse.id());
    Launcher::launch(p.launcher, {.clip = black.id()});
    play.tick();
    play.gui();
    CHECK(p.launcher.status(lane).playing == black.id());
  });
}

TEST_CASE("A clip that plays starts again on time when it is pressed", "[integration][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& clip = p.clip(0, 0, "clip");
    const auto lane = p.launcher.lanes()[0].id;
    CHECK(clip.launch().mode == LaunchMode::Retrigger);
    {
      EditBuilder e{p.ctx};
      auto placement = clip.placement();
      placement.launch.quantization = 4.;
      placement.settings.end = EndMode::Loop;
      e.place(clip, placement);
      p.submit<Clips::Command::SetClipsLaunch>(e.finish());
    }
    Stepper play{p.doc};
    const auto press = [&] {
      Launcher::launch(p.launcher, {.clip = clip.id(), .kind = Launcher::Request::Press});
      Launcher::launch(
          p.launcher, {.clip = clip.id(), .kind = Launcher::Request::Release});
    };
    std::vector<int64_t> dates;
    int64_t now = 0;
    play.between = [&] {
      for(const auto at : starts(play, clip))
        dates.push_back(now + at);
    };
    const auto quarter = p.rate / 2.;
    const auto until = [&](double date) {
      for(; now < date; now += play.frames)
        play.tick();
      play.gui();
    };
    press();
    until(0.2 * quarter);
    REQUIRE(dates == std::vector<int64_t>{0});
    press();
    until(0.4 * quarter);
    // It goes on meanwhile
    CHECK(dates.size() == 1);
    CHECK(p.launcher.status(lane).playing == clip.id());
    CHECK(p.launcher.status(lane).waiting == clip.id());
    until(1.2 * quarter);
    REQUIRE(dates.size() == 2);
    CHECK(std::abs(dates[1] - quarter) <= 1.);
    CHECK(p.launcher.status(lane).playing == clip.id());
    CHECK(!p.launcher.status(lane).waiting);
  });
}

TEST_CASE("The addresses of clips of the same name stay", "[integration][launcher][tree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& kick = p.clip(0, 0, "Kick");
    {
      Macro m{new Clips::Command::EditLauncher, p.ctx};
      Launcher::moveClips(m, p.launcher, {&kick}, {0, 1}, true);
      Launcher::moveClips(m, p.launcher, {&kick}, {0, 2}, true);
      m.commit();
    }
    REQUIRE(p.launcher.clips.size() == 3);
    for(auto& clip : p.launcher.clips)
      CHECK(clip.metadata().getName() == "Kick");
    const auto publish = [&](bool b) {
      p.submit<Process::SetProcessScriptable>(p.launcher, b);
    };
    publish(true);
    Stepper play{p.doc};
    std::optional<Id<LauncherClip>> asked;
    QObject::connect(
        &p.launcher, &Launcher::Model::requested, &p.launcher,
        [&](const Launcher::Request& r) { asked = r.clip; });
    //! The clip each of them launches
    const auto launched = [&] {
      const auto root = LocalTree::scriptableAddress(
          static_cast<Process::ProcessModel&>(p.launcher));
      std::vector<std::pair<std::string, Id<LauncherClip>>> res;
      for(auto name : {"Kick", "Kick.1", "Kick.2", "Kick.3", "Kick.4", "Kick.5"})
      {
        const auto a = State::parseAddress(
            root.toString() + "/clips/" + QString::fromUtf8(name) + "/launch");
        REQUIRE(a);
        auto param = score::test::find_published(p.ctx, *a);
        if(!param)
          continue;
        asked.reset();
        param->push_value(true);
        process_events();
        REQUIRE(asked);
        res.emplace_back(name, *asked);
      }
      return res;
    };
    const auto clips = byId(p.launcher);
    const auto before = launched();
    REQUIRE(before.size() == 3);
    const char* names[]{"Kick", "Kick.1", "Kick.2"};
    for(int i = 0; i < 3; i++)
      CHECK(before[i] == std::pair{std::string{names[i]}, clips[i]->id()});

    for(auto name : {"A", "B", "C"})
    {
      EditBuilder e{p.ctx};
      auto lanes = p.launcher.lanes();
      lanes[0].name = name;
      e.setLanes(p.launcher, std::move(lanes));
      p.submit<Clips::Command::EditLanes>(e.finish());
      CHECK(launched() == before);
    }
    // The first one comes back as the last of the list
    {
      EditBuilder e{p.ctx};
      e.remove(*clips[0]);
      p.submit<Clips::Command::RemoveClips>(e.finish());
      p.doc.commandStack().undo();
      process_events();
    }
    publish(false);
    publish(true);
    CHECK(launched() == before);
  });
}

TEST_CASE("clips are launched from score:/", "[integration][launcher][tree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "Kick");
    auto& b = p.clip(0, 1, "Snare");
    p.now();
    p.submit<Process::SetProcessScriptable>(p.launcher, true);
    const auto root = LocalTree::scriptableAddress(static_cast<Process::ProcessModel&>(p.launcher));
    REQUIRE(root.isSet());
    const auto param = [&](const QString& path) -> ossia::net::parameter_base& {
      const auto at = State::parseAddress(root.toString() + "/" + path);
      REQUIRE(at);
      return score::test::published(p.ctx, *at);
    };

    // Nothing plays: there is nothing to stop
    for(const auto* name : {"stop", "clips/Kick/stop", "lanes/Lane 1/stop"})
      param(name).push_value(ossia::impulse{});
    process_events();
    CHECK(p.launcher.takePending().empty());

    Stepper play{p.doc};
    std::vector<int64_t> started;
    const LauncherClip* watched = &a;
    play.between = [&] { started = starts(play, *watched); };
    play.tick();
    param("clips/Kick/launch").push_value(true);
    process_events();
    play.tick();
    CHECK(started == std::vector<int64_t>{0});
    play.gui();
    CHECK(param("clips/Kick/playing").value() == ossia::value{true});
    CHECK(param("clips/Snare/playing").value() == ossia::value{false});
    CHECK(param("lanes/Lane 1/playing").value() == ossia::value{std::string{"Kick"}});

    // Renamed
    b.metadata().setName("Hat");
    process_events();
    watched = &b;
    param("clips/Hat/launch").push_value(true);
    process_events();
    play.tick();
    CHECK(started == std::vector<int64_t>{0});
    param("stop").push_value(ossia::impulse{});
    process_events();
    play.tick();
    play.tick();
    play.gui();
    CHECK(!p.launcher.status(p.launcher.lanes()[0].id).playing);

    // What goes and comes back
    p.submit<Process::SetProcessScriptable>(p.launcher, false);
    p.doc.commandStack().undo();
    process_events();
    param("clips/Kick/launch").push_value(true);
    process_events();
    watched = &a;
    play.tick();
    CHECK(started == std::vector<int64_t>{0});
  });
}

TEST_CASE("The states of a clip, and what reads that it plays, follow names", "[integration][launcher][tree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "Kick");
    auto& b = p.clip(0, 1, "Snare");
    p.submit<Process::SetProcessScriptable>(p.launcher, true);
    const auto root = LocalTree::scriptableAddress(
        static_cast<Process::ProcessModel&>(p.launcher));
    REQUIRE(root.isSet());
    const auto at = [&](const QString& path) {
      const auto address = State::parseAddressAccessor(root.toString() + "/" + path);
      REQUIRE(address);
      return *address;
    };
    auto& tree = p.ctx.plugin<LocalTree::DocumentPlugin>();
    for(auto state : {&b.clip().startState(), &b.clip().endState()})
      p.submit<AddMessagesToState>(
          *state, State::MessageList{{at("clips/Kick/launch"), true}});
    p.submit<SetTrigger>(
        b.clip().startTimeSync(),
        *State::parseExpression(
            QStringLiteral("{ %%1% == true }").arg(at("clips/Kick/playing").toString())));
    process_events();
    for(const QObject* o : std::initializer_list<const QObject*>{
            &b.clip().startState(), &b.clip().endState(), &b.clip().startTimeSync()})
      CHECK(ossia::contains(tree.referrers(a), o));

    a.metadata().setName("Boom");
    process_events();
    const auto json = score::test::save_as_json(p.doc);
    CHECK(json.contains("clips/Boom/playing"));
    CHECK(!json.contains("clips/Kick/playing"));
  });
}

TEST_CASE("What is launched while stopped starts with the playback", "[integration][launcher]")
{
  const bool scene = GENERATE(false, true);
  CAPTURE(scene);
  score::test::run_in_app([scene](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "Kick");
    auto placement = a.placement();
    placement.launch.quantization = 1.;
    a.setPlacement(placement);
    p.submit<SetSceneSettings>(p.root(), 1., std::chrono::milliseconds{0});

    if(scene)
      p.launcher.setPending(p.root().scenes()->scenes[0].id);
    else
      p.launcher.setPending(Launcher::Request{.clip = a.id()});

    Stepper play{p.doc};
    std::vector<int64_t> started;
    play.between = [&] { started = starts(play, a); };
    play.tick();
    CHECK(started == std::vector<int64_t>{0});
    play.gui();
    play.tick();
    CHECK(started.empty());
  });
}

TEST_CASE("The scene at the start of its interval starts with it", "[integration][launcher][scenes]")
{
  enum Case
  {
    Alone,
    LaunchedClip,
    LaunchedToggle,
    LaunchedScene
  };
  const auto what = GENERATE(Alone, LaunchedClip, LaunchedToggle, LaunchedScene);
  CAPTURE(int(what));
  score::test::run_in_app([what](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& other = p.clip(1, 0, "with a");
    auto& b = p.clip(0, 1, "b");
    const auto scenes = p.root().scenes()->scenes;
    REQUIRE(scenes.size() == 2);
    p.submit<AddSceneMarker>(p.root(), TimeVal::zero(), scenes[0].id);
    if(what == LaunchedClip)
      p.launcher.setPending(Launcher::Request{.clip = b.id()});
    if(what == LaunchedToggle)
    {
      // The one of the scene: it starts, and is not stopped
      auto placement = a.placement();
      placement.launch.mode = LaunchMode::Toggle;
      a.setPlacement(placement);
      p.launcher.setPending(Launcher::Request{.clip = a.id()});
    }
    if(what == LaunchedScene)
      p.launcher.setPending(scenes[1].id);

    Stepper play{p.doc};
    std::vector<std::vector<int64_t>> started;
    play.between = [&] {
      started = {starts(play, a), starts(play, other), starts(play, b)};
    };
    play.tick();
    const std::vector<int64_t> none, now{0};
    if(what == Alone || what == LaunchedToggle)
      CHECK(started == std::vector{now, now, none});
    // Its lane does not play the scene, the others do
    else if(what == LaunchedClip)
      CHECK(started == std::vector{none, now, now});
    else
      CHECK(started == std::vector{none, none, now});
    play.gui();
    play.tick();
    CHECK(started == std::vector{none, none, none});
  });
}

TEST_CASE("What is launched after the end of the interval is played with it", "[integration][launcher]")
{
  const bool scene = GENERATE(false, true);
  CAPTURE(scene);
  score::test::run_in_app([scene](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& scenar = score::test::base_scenario(p.doc);
    Scenario::IntervalModel* box{};
    Launcher::Model* launcher{};
    {
      Macro m{new AddProcessInNewBoxMacro, p.ctx};
      box = &m.createIntervalAfter(
          scenar, scenar.startEvent().states().front(),
          {Stepper::samples(4000, p.rate), 0.1});
      launcher = static_cast<Launcher::Model*>(m.createProcess(
          *box, Metadata<ConcreteKey_k, Launcher::Model>::get(), {}, {}));
      m.commit();
      box->setQuantizationRate(0.);
    }
    auto& clip = p.clip(
        *launcher, 0, 0, "a", Metadata<ConcreteKey_k, Midi::ProcessModel>::get());

    Stepper play{p.doc};
    process_events();
    int count = 0;
    play.between = [&] { count += starts(play, clip).size(); };
    const auto run = [&](int buffers) {
      for(int i = 0; i < buffers; i++)
      {
        play.tick();
        play.gui();
      }
    };
    run(4);
    run(8);
    REQUIRE_FALSE(box->executing());

    // It asks for the box, which nothing plays here but this test
    auto& exec = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    int asked = 0;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::jumpInInterval, box,
        [&](Scenario::IntervalModel* itv) { asked += itv == box; });
    if(scene)
      Launcher::launchScene(*launcher, launcher->rows()[0].scene);
    else
      Launcher::launch(*launcher, {.clip = clip.id()});
    run(4);
    CHECK(count == 0);
    CHECK(asked == 1);

    auto comp
        = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
    REQUIRE(comp);
    comp->playInterval(*box);
    run(4);
    CHECK(count == 1);

    play.stop();
  });
}

TEST_CASE("An interval says that its start or its stop waits", "[integration][launcher][interval]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& scenar = score::test::base_scenario(p.doc);
    Scenario::IntervalModel* box{};
    {
      Macro m{new AddProcessInNewBoxMacro, p.ctx};
      box = &m.createIntervalAfter(
          scenar, scenar.startEvent().states().front(),
          {Stepper::samples(4000000, p.rate), 0.1});
      m.commit();
    }
    box->setQuantizationRate(1.);

    Stepper play{p.doc};
    process_events();
    // The model hears of it a few tens of milliseconds later
    const auto tick = [&] {
      play.tick();
      for(int i = 0; i < 4; i++)
      {
        QThread::msleep(20);
        play.gui();
      }
    };
    const auto until = [&](auto&& cond) {
      for(int i = 0; i < 2000 && !cond(); i++)
      {
        play.tick();
        play.gui();
      }
      return cond();
    };
    tick();
    tick();
    REQUIRE(box->executing());
    CHECK_FALSE(box->startWaits());
    CHECK_FALSE(box->stopWaits());

    auto comp
        = score::findComponent<Execution::ScenarioComponentBase>(scenar.components());
    REQUIRE(comp);
    comp->stopInterval(*box);
    tick();
    tick();
    CHECK(box->executing());
    CHECK(box->stopWaits());
    CHECK_FALSE(box->startWaits());
    REQUIRE(until([&] { return !box->executing(); }));
    tick();
    tick();
    CHECK_FALSE(box->stopWaits());

    comp->playInterval(*box);
    tick();
    tick();
    CHECK_FALSE(box->executing());
    CHECK(box->startWaits());
    CHECK_FALSE(box->stopWaits());
    REQUIRE(until([&] { return box->executing(); }));
    tick();
    tick();
    CHECK_FALSE(box->startWaits());

    // Nothing to wait for
    box->setQuantizationRate(0.);
    int changes = 0;
    QObject::connect(
        box, &Scenario::IntervalModel::waitingChanged, box, [&] { changes++; });
    comp->stopInterval(*box);
    tick();
    tick();
    CHECK_FALSE(box->executing());
    CHECK(changes == 0);

    box->setQuantizationRate(1.);
    comp->playInterval(*box);
    tick();
    tick();
    CHECK(box->startWaits());
    play.stop();
    CHECK_FALSE(box->startWaits());
  });
}

TEST_CASE("The notes of a clip leave the launcher", "[integration][launcher][midi]")
{
  const bool own = GENERATE(false, true);
  const bool removed = GENERATE(false, true);
  CAPTURE(own, removed);
  score::test::run_in_app([own, removed](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& clip = p.clip(0, 0, "notes");
    auto& midi = static_cast<Midi::ProcessModel&>(*score::test::played_by(clip.content()).front());
    // Held longer than the clip plays
    midi.notes.add(new Midi::Note{
        Id<Midi::Note>{1}, Midi::NoteData{0.1, 0.8, Midi::midi_size_t(60), 100}, &midi});
    midi.outlet->setPropagate(true);
    p.now();

    if(own)
    {
      auto cmd = p.launcher.userPorts()->makeAdd(false, Process::PortType::Midi, {});
      REQUIRE(cmd);
      CommandDispatcher<>{p.doc.context().commandStack}.submit(cmd);
      REQUIRE(p.launcher.outlets().size() == 1);
      p.launcher.outlets()[0]->setPropagate(false);
    }

    score::test::Played play{p.doc};
    auto around
        = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
    auto base = own ? play.probe(*p.launcher.outlets().back()) : around;
    play.buffers(4);
    CHECK(base->notes.empty());
    Launcher::launch(p.launcher, {.clip = clip.id()});
    play.sync();
    play.buffers(play.rate() / 2 / score::test::Played::buffer);
    REQUIRE(base->notes.size() == 1);
    CHECK(base->notes[0].on);
    CHECK(base->notes[0].pitch == 60);

    if(removed)
    {
      EditBuilder e{p.ctx};
      e.remove(clip);
      p.submit<Clips::Command::RemoveClips>(e.finish());
    }
    else
    {
      Launcher::launch(p.launcher, {.kind = Launcher::Request::StopAll});
    }
    play.sync();
    play.buffers(4);
    REQUIRE(base->notes.size() == 2);
    CHECK_FALSE(base->notes[1].on);
    if(own)
      CHECK(around->notes.empty());
  });
}

TEST_CASE("The notes of a clip removed from a track stop", "[integration][track][midi]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& track = static_cast<Track::Model&>(*score::test::add_process(
        p.doc, score::uuids::toByteArray(Metadata<ConcreteKey_k, Track::Model>::get().impl()),
        {}));
    Id<TrackClip> id;
    {
      EditBuilder e{p.ctx};
      const auto length = Stepper::samples(48000, p.rate);
      id = e.create(track, TimeVal::zero(), length, [&](TrackClip& c) {
        AddOnlyProcessToInterval cmd{
            c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {},
            QPointF{}};
        auto& midi = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), p.ctx));
        midi.notes.add(new Midi::Note{
            Id<Midi::Note>{1}, Midi::NoteData{0.1, 0.8, Midi::midi_size_t(60), 100}, &midi});
        midi.outlet->setPropagate(true);
      });
      p.submit<Clips::Command::AddClips>(e.finish());
    }
    score::test::Played play{p.doc};
    auto base = play.probe(play.base_node(), play.base_out(ossia::midi_port::which));
    play.buffers(play.rate() / 2 / score::test::Played::buffer);
    REQUIRE(base->notes.size() == 1);
    CHECK(base->notes[0].on);
    EditBuilder e{p.ctx};
    e.remove(track.clips.at(id));
    p.submit<Clips::Command::RemoveClips>(e.finish());
    play.sync();
    play.buffers(4);
    REQUIRE(base->notes.size() == 2);
    CHECK_FALSE(base->notes[1].on);
  });
}

TEST_CASE("The state of a clip made while it plays launches another", "[integration][launcher][tree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "A");
    auto& b = p.clip(1, 0, "B");
    p.now();
    p.submit<Process::SetProcessScriptable>(p.launcher, true);
    const auto root = LocalTree::scriptableAddress(static_cast<Process::ProcessModel&>(p.launcher));
    const auto launch = State::parseAddressAccessor(root.toString() + "/clips/B/launch");
    REQUIRE(launch);
    p.submit<AddMessagesToState>(
        a.clip().startState(), State::MessageList{State::Message{*launch, true}});

    Stepper play{p.doc};
    std::vector<int64_t> started;
    play.between = [&] { started = starts(play, b); };
    play.tick();
    Launcher::CellIds ids;
    {
      Macro m{new Clips::Command::EditLauncher, p.ctx};
      ids = Launcher::moveClips(m, p.launcher, {&a}, {0, 1}, true);
      m.commit();
    }
    process_events();
    REQUIRE(ids.size() == 1);
    Launcher::launch(p.launcher, {.clip = ids[0]});
    process_events();
    // What a state asks is for this buffer or the next
    int n = 0;
    for(int i = 0; i < 3; i++)
    {
      play.tick();
      n += int(started.size());
    }
    CHECK(n == 1);
  });
}

TEST_CASE("Messages of the score launch a clip on their sample", "[integration][launcher][tree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "A");
    auto& b = p.clip(0, 1, "B");
    p.now();
    auto smooth = score::test::add_process(p.doc, smooth_uuid, {});
    REQUIRE(smooth);
    auto& amount = score::test::control_named(*smooth, "Amount");
    p.submit<Process::SetProcessScriptable>(p.launcher, true);
    p.submit<Process::SetProcessScriptable>(*smooth, true);
    const auto root = LocalTree::scriptableAddress(static_cast<Process::ProcessModel&>(p.launcher));
    REQUIRE(root.isSet());
    const auto launch = State::parseAddressAccessor(root.toString() + "/clips/B/launch");
    REQUIRE(launch);
    const State::AddressAccessor control{LocalTree::scriptableAddress(amount)};
    REQUIRE(control.address.isSet());
    const State::Message clip{*launch, true}, other{control, 0.25f};

    // To a launcher, and to something else
    SECTION("from a state")
    {
      auto& scenar = score::test::base_scenario(p.doc);
      Scenario::StateModel* st{};
      {
        Macro m{new AddProcessInNewBoxMacro, p.ctx};
        auto& itv = m.createIntervalAfter(
            scenar, scenar.startEvent().states().front(),
            {Stepper::samples(1000, p.rate), 0.3});
        m.commit();
        st = &scenar.state(itv.endState());
      }
      p.submit<AddMessagesToState>(*st, State::MessageList{clip, other});
    }
    SECTION("from a Messages process")
    {
      auto proc = score::test::add_process(
          p.doc, QStringLiteral("6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"), {});
      REQUIRE(proc);
      auto& m = static_cast<Messages::ProcessModel&>(*proc);
      const auto date = Stepper::samples(1000, p.rate);
      p.submit<Messages::EditMessages>(
          m, Messages::addMessages(m, {{date, clip, {}}, {date, other, {}}}));
    }
    // The address follows the clip
    b.metadata().setName("Renamed");
    process_events();

    Stepper play{p.doc};
    Launcher::launch(p.launcher, {.clip = a.id()});
    std::vector<int64_t> first, second;
    Stepper::values got;
    play.between = [&] {
      first = starts(play, a);
      second = starts(play, b);
      got = play.received(amount);
    };
    play.tick();
    CHECK(first == std::vector<int64_t>{0});
    CHECK(second.empty());
    // The interface does nothing in between.
    play.tick();
    REQUIRE(second.size() == 1);
    CHECK(std::abs(second[0] - (1000 - 512)) <= 1);
    REQUIRE(got.size() == 1);
    CHECK(got[0].second == ossia::value{0.25f});
    CHECK(std::abs(got[0].first - (1000 - 512)) <= 1);
    play.gui();
    CHECK(p.launcher.status(p.launcher.lanes()[0].id).playing == b.id());
  });
}

TEST_CASE("An expression launches a clip as a hand does", "[integration][launcher][trigger]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& b = p.clip(0, 1, "b");
    p.now();
    auto smooth = score::test::add_process(p.doc, smooth_uuid, {});
    REQUIRE(smooth);
    auto& amount = score::test::control_named(*smooth, "Amount");
    p.submit<Process::SetPortScriptable>(amount, true);
    const auto address = LocalTree::scriptableAddress(amount);
    REQUIRE(address.isSet());
    auto& param = score::test::published(p.ctx, address);
    param.push_value(0.f);
    // Written while stopped: one more command, once the burst ends
    score::test::wait_past_burst();
    const auto above
        = [&](const char* v) { return QStringLiteral("{ %%1% > %2 }").arg(address.toString(), v); };

    p.trigger(a, above("0.5"), LaunchMode::Retrigger);
    Stepper play{p.doc};
    std::vector<int64_t> started;
    const LauncherClip* watched = &a;
    play.between = [&] { started = starts(play, *watched); };
    const auto send = [&](float v) {
      score::test::push_from_thread(param, v);
      play.tick();
    };
    play.tick();
    CHECK(started.empty());
    send(0.8f);
    CHECK(started == std::vector<int64_t>{0});
    CHECK(p.playing(play) == a.id());
    // Still true: nothing new
    send(0.9f);
    CHECK(started.empty());
    send(0.1f);
    CHECK(p.playing(play) == a.id());
    send(0.7f);
    CHECK(started == std::vector<int64_t>{0});

    SECTION("edited while it plays")
    {
      p.trigger(a, {});
      p.trigger(b, above("0.3"));
      send(0.1f);
      watched = &b;
      send(0.4f);
      CHECK(started == std::vector<int64_t>{0});
      CHECK(p.playing(play) == b.id());
      p.doc.commandStack().undo();
      p.doc.commandStack().undo();
      process_events();
      send(0.1f);
      send(0.4f);
      CHECK(p.playing(play) == b.id());
      watched = &a;
      send(0.8f);
      CHECK(started == std::vector<int64_t>{0});
      CHECK(p.playing(play) == a.id());
    }
    SECTION("a gate is released, a toggle stops at the next press")
    {
      send(0.f);
      p.trigger(a, above("0.5"), LaunchMode::Gate);
      send(1.f);
      CHECK(p.playing(play) == a.id());
      send(0.f);
      play.tick();
      CHECK_FALSE(p.playing(play));

      p.trigger(a, above("0.5"), LaunchMode::Toggle);
      send(1.f);
      CHECK(p.playing(play) == a.id());
      send(0.f);
      CHECK(p.playing(play) == a.id());
      send(1.f);
      play.tick();
      CHECK_FALSE(p.playing(play));
    }
    SECTION("the quantization of the clip")
    {
      auto placement = b.placement();
      placement.launch.quantization = 1.;
      placement.launch.lateTolerance = std::chrono::milliseconds{0};
      placement.launch.trigger.expression = State::parseExpression(above("0.95")).value();
      EditBuilder e{p.ctx};
      e.place(b, placement);
      p.submit<Clips::Command::SetClipsLaunch>(e.finish());
      watched = &b;
      send(1.f);
      CHECK(started.empty());
      // A bar at 120: 2 seconds
      const int64_t bar = std::llround(2. * p.rate);
      int64_t at = -1;
      for(int64_t n = 6; n < 400 && at < 0; n++)
      {
        play.tick();
        if(!started.empty())
          at = play.plug.context().execState->samples_since_start - play.frames + started[0];
      }
      CHECK(std::abs(at - bar) <= 1);
    }
    SECTION("what is edited besides does not launch it again")
    {
      send(0.f);
      p.trigger(a, above("0.5"), LaunchMode::Gate);
      send(1.f);
      CHECK(p.playing(play) == a.id());
      EditBuilder e{p.ctx};
      auto placement = a.placement();
      placement.settings.gain = 0.5;
      e.place(a, placement);
      p.submit<Clips::Command::SetClipsLaunch>(e.finish());
      p.clip(1, 1, "c");
      for(int i = 0; i < 3; i++)
      {
        play.tick();
        CHECK(started.empty());
      }
      CHECK(p.playing(play) == a.id());
      send(0.f);
      play.tick();
      CHECK_FALSE(p.playing(play));
    }
    SECTION("the port is renamed")
    {
      send(0.f);
      p.submit<Process::RenameProcess>(*smooth, QStringLiteral("other"));
      const auto now = LocalTree::scriptableAddress(amount);
      REQUIRE(now != address);
      CHECK(a.launch().trigger.expression.toString().contains(now.toString()));
      score::test::push_from_thread(score::test::published(p.ctx, now), 1.f);
      play.tick();
      CHECK(started == std::vector<int64_t>{0});
    }
    SECTION("the clip is removed")
    {
      {
        EditBuilder e{p.ctx};
        e.remove(a);
        p.submit<Clips::Command::RemoveClips>(e.finish());
      }
      watched = &b;
      send(0.f);
      send(1.f);
      play.tick();
      CHECK_FALSE(p.playing(play));
    }
  });
}

TEST_CASE(
    "An expression launches a scene and its clips, and both show it",
    "[integration][launcher][scenes][trigger]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& b = p.clip(0, 1, "b");
    p.now();
    score::test::OscExplorer osc{p.ctx};
    const auto scene = [&](int i) { return p.root().scenes()->scenes[i].id; };
    p.submit<SetSceneTrigger>(
        p.root(), scene(1), State::parseExpression(QString{"{ %dev:/pad% > 0.5 }"}).value());
    p.trigger(a, "{ %dev:/count% > 0.5 }", LaunchMode::Retrigger);

    Stepper play{p.doc};
    std::vector<int64_t> started;
    play.between = [&] { started = starts(play, b); };
    int changes = 0;
    QObject::connect(
        &p.launcher, &Launcher::Model::triggerStatesChanged, &p.launcher, [&] { changes++; });
    using enum Process::TriggerState;
    const auto clip = [&] {
      play.gui();
      const auto& s = p.launcher.triggerStates();
      REQUIRE(s.size() == 1);
      return s.at(a.id().val());
    };
    play.tick();
    CHECK(clip() == Armed);
    CHECK(changes == 1);
    CHECK(clip() == Armed);
    CHECK(changes == 1);

    osc.send("/pad", 1.f);
    play.tick();
    CHECK(started == std::vector<int64_t>{0});
    CHECK(p.playing(play) == b.id());
    CHECK(p.root().sceneStatus().current == scene(1));
    CHECK(p.root().triggerStates().at(scene(1).val()) == Fired);
    CHECK(clip() == Armed);

    osc.send("/count", 1.f);
    play.tick();
    CHECK(clip() == Fired);
    CHECK(p.playing(play) == a.id());
    score::test::wait_until([&] { return clip() == Armed; }, 2000);
    CHECK(clip() == Armed);
    CHECK(changes == 3);

    p.submit<Explorer::Command::Remove>(osc.devices, osc.node({}));
    play.tick();
    CHECK(clip() == Broken);
    p.doc.commandStack().undo();
    score::test::settle();
    play.tick();
    CHECK(clip() == Armed);
    play.stop();
    CHECK(p.launcher.triggerStates().empty());
  });
}

namespace
{
//! A pattern sequencer cabled to the launcher: `lanes` are {note, steps}, of
//! sixteenth notes
Patternist::ProcessModel&
sequencer(Piece& p, const std::vector<std::pair<int, std::vector<int>>>& lanes)
{
  auto& m = static_cast<Patternist::ProcessModel&>(*score::test::add_process(
      p.doc,
      score::uuids::toByteArray(
          Metadata<ConcreteKey_k, Patternist::ProcessModel>::get().impl()),
      {}));
  Patternist::Pattern pattern;
  pattern.length = 32;
  pattern.division = 16;
  for(const auto& [note, steps] : lanes)
  {
    auto& l = pattern.lanes.emplace_back();
    l.note = note;
    l.pattern.resize(32, Patternist::Note::Rest);
    for(int s : steps)
      l.pattern[s] = Patternist::Note::Note;
  }
  Patternist::normalize(pattern);
  m.setPattern(0, pattern);
  // It does not wait for a scene
  m.patternSelect->setSceneFollow({});
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(p.doc);
  const auto out = ossia::find_if(m.outlets(), [](auto o) {
    return o->type() == Process::PortType::Midi;
  });
  REQUIRE(out != m.outlets().end());
  p.submit<Dataflow::CreateCable>(
      model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, **out,
      *p.launcher.notes);
  return m;
}

//! The samples where a clip starts, from the beginning
struct Started
{
  Stepper& play;
  std::vector<LauncherClip*> clips;
  std::vector<std::pair<int, int64_t>> list;
  int64_t buffer{};

  Started(Stepper& s, std::vector<LauncherClip*> c)
      : play{s}
      , clips{std::move(c)}
  {
    play.between = [this] {
      for(std::size_t i = 0; i < clips.size(); i++)
        for(auto at : starts(play, *clips[i]))
          list.emplace_back(int(i), buffer * play.frames + at);
      buffer++;
    };
  }
  void until(double sample)
  {
    while(double(buffer * play.frames) < sample)
      play.tick();
  }
  void check(const std::vector<std::pair<int, double>>& expected) const
  {
    REQUIRE(list.size() == expected.size());
    for(std::size_t i = 0; i < list.size(); i++)
    {
      INFO(i << ": clip " << list[i].first << " at " << list[i].second << ", expected "
             << expected[i].first << " at " << expected[i].second);
      CHECK(list[i].first == expected[i].first);
      // The sample which contains the date
      CHECK(list[i].second == int64_t(std::floor(expected[i].second + 1e-6)));
    }
  }
};
}

TEST_CASE(
    "A pattern sequencer launches the scenes of a launcher",
    "[integration][launcher][scenes][notes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& b = p.clip(0, 1, "b");
    auto& c = p.clip(0, 2, "c");
    const double step = p.rate / 8.;
    // What comes from a cable is taken in the next buffer.
    constexpr double later = 512;
    const auto scene = [&](int i) { return p.root().scenes()->scenes[i].id; };

    SECTION("on the sample of the note")
    {
      p.now();
      sequencer(p, {{36, {1}}, {38, {3}}, {37, {4}}, {39, {5}}, {35, {6}}});
      Stepper play{p.doc};
      Started s{play, {&a, &b, &c}};
      s.until(8 * step);
      s.check({{0, step + later}, {2, 3 * step + later}, {1, 4 * step + later}});
      play.gui();
      CHECK(p.root().sceneStatus().current == scene(1));
    }
    SECTION("on the grid")
    {
      p.submit<SetSceneSettings>(p.root(), 4., std::chrono::milliseconds{0});
      // Before a beat, then on the third
      sequencer(p, {{36, {1}}, {37, {2}}, {38, {8}}});
      Stepper play{p.doc};
      Started s{play, {&a, &b, &c}};
      s.until(12 * step);
      s.check({{1, 4 * step}, {2, 8 * step + later}});
    }
    SECTION("several in a buffer, from cables which are not sorted")
    {
      p.now();
      sequencer(p, {{36, {0}}, {38, {2}}});
      sequencer(p, {{37, {1}}});
      constexpr int frames = 16384;
      REQUIRE(2 * step < frames);
      Stepper play{p.doc, frames};
      Started s{play, {&a, &b, &c}};
      s.until(2 * frames);
      s.check({{0, frames}, {1, frames + step}, {2, frames + 2 * step}});
    }
    SECTION("the scenes are moved and removed while it plays")
    {
      p.now();
      sequencer(p, {{36, {1, 3, 5, 7}}});
      Stepper play{p.doc};
      Started s{play, {&a, &b, &c}};
      s.until(2 * step);
      p.submit<MoveScene>(p.root(), scene(2), 0);
      s.until(4 * step);
      p.submit<RemoveScene>(p.root(), scene(0));
      s.until(6 * step);
      p.doc.commandStack().undo();
      process_events();
      EditBuilder e{p.ctx};
      e.setFirstNote(p.launcher, 35);
      p.submit<Clips::Command::SetFirstNote>(e.finish());
      s.until(8 * step);
      // c, a, b; then a, b; then c, a, b from 35
      s.check(
          {{0, step + later}, {2, 3 * step + later}, {0, 5 * step + later},
           {0, 7 * step + later}});
    }
  });
}

TEST_CASE(
    "Notes do nothing to a launcher without scenes", "[integration][launcher][notes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    sequencer(p, {{36, {0, 1, 2, 3}}});
    REQUIRE_FALSE(p.launcher.hasScenes());
    Stepper play{p.doc};
    for(int i = 0; i < 60; i++)
      play.tick();
    play.gui();
    CHECK_FALSE(p.root().sceneStatus().current);
    CHECK(p.launcher.clips.empty());
  });
}

namespace
{
enum class Recalled
{
  Same,
  Other,
  Nothing,
  OtherMode,
  OtherTrigger,
  Exchanged,
  LaunchedAlone
};
}

TEST_CASE(
    "A held gate when a preset is recalled: what plays then, and what the release stops",
    "[integration][launcher][trigger][preset]")
{
  const bool byHand = GENERATE(false, true);
  const auto kind = GENERATE(
      Recalled::Same, Recalled::Other, Recalled::Nothing, Recalled::OtherMode,
      Recalled::OtherTrigger, Recalled::Exchanged, Recalled::LaunchedAlone);
  // Then, while held: nothing, undo, undo and redo
  const int back = GENERATE(0, 1, 2);
  CAPTURE(byHand, int(kind), back);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    using enum Recalled;
    Piece p{ctx};
    p.clip(0, 0, "a");
    p.clip(0, 1, "below");
    const auto beside = p.clip(1, 0, "b").id();
    const auto far = p.clip(1, 1, "far").id();
    p.now();
    const Id<Lane> lane = p.launcher.lanes()[0].id, other = p.launcher.lanes()[1].id;
    const auto scene = p.launcher.rows()[0].scene;
    const auto here = [&] { return p.launcher.at(lane, scene); };
    auto smooth = score::test::add_process(p.doc, smooth_uuid, {});
    REQUIRE(smooth);
    auto& amount = score::test::control_named(*smooth, "Amount");
    auto& width = score::test::control_named(*smooth, "Freq (1e/LP)");
    p.submit<Process::SetPortScriptable>(amount, true);
    p.submit<Process::SetPortScriptable>(width, true);
    auto& param = score::test::published(p.ctx, LocalTree::scriptableAddress(amount));
    param.push_value(0.f);
    score::test::wait_past_burst();
    const auto high = [](Process::ControlInlet& in) {
      return QStringLiteral("{ %%1% > 500000 }")
          .arg(LocalTree::scriptableAddress(in).toString());
    };
    const auto held = QStringLiteral("{ %%1% > 0.5 }")
                          .arg(LocalTree::scriptableAddress(amount).toString());
    p.trigger(*here(), byHand ? QString{} : held, LaunchMode::Gate);
    p.trigger(p.launcher.clips.at(far), {}, LaunchMode::Gate);

    // What the preset has, then back to what is there when it is recalled
    const int index = p.doc.commandStack().currentIndex();
    if(kind == Nothing)
    {
      EditBuilder e{p.ctx};
      e.remove(*here());
      p.submit<Clips::Command::RemoveClips>(e.finish());
    }
    else if(kind == Exchanged)
    {
      auto &a = *here(), &b = p.launcher.clips.at(far);
      auto pa = a.placement(), pb = b.placement();
      std::swap(pa.lane, pb.lane);
      std::swap(pa.scene, pb.scene);
      EditBuilder e{p.ctx};
      e.place(a, pa);
      e.place(b, pb);
      p.submit<Clips::Command::MoveClips>(e.finish());
    }
    else if(kind != Same)
    {
      p.submit<AddOnlyProcessToInterval>(
          here()->content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(),
          QString{}, QPointF{});
      if(kind == OtherMode)
        p.trigger(*here(), byHand ? QString{} : held, LaunchMode::Trigger);
      if(kind == OtherTrigger)
        p.trigger(*here(), high(width), LaunchMode::Gate);
    }
    const auto preset = static_cast<const Process::ProcessModel&>(p.launcher).savePreset();
    while(p.doc.commandStack().currentIndex() > index)
      p.doc.commandStack().undo();
    process_events();

    Stepper play{p.doc};
    play.tick();
    const auto now = [&](const Id<Lane>& l) {
      play.gui();
      return p.launcher.status(l).playing;
    };
    const auto steps = [&](int n) {
      while(n-- > 0)
        play.tick();
      play.gui();
    };
    const auto press = [&](bool down) {
      if(!byHand)
        score::test::push_from_thread(param, down ? 1.f : 0.f);
      else if(auto c = here())
        Launcher::launch(
            p.launcher, {.clip = c->id(),
                         .kind = down ? Launcher::Request::Press
                                      : Launcher::Request::Release});
      steps(2);
    };
    Launcher::launch(p.launcher, {.clip = beside, .kind = Launcher::Request::Start});
    steps(2);
    REQUIRE(now(other) == beside);
    press(true);
    const auto first = here()->id();
    REQUIRE(now(lane) == first);
    const bool alone = kind == LaunchedAlone;
    if(alone)
    {
      press(false);
      REQUIRE_FALSE(now(lane));
    }

    REQUIRE(Process::loadPreset(p.launcher, preset, p.ctx));
    process_events();
    steps(2);
    bool there = true;
    if(back > 0)
    {
      p.doc.commandStack().undo();
      process_events();
      steps(2);
      there = false;
    }
    if(back > 1)
    {
      p.doc.commandStack().redo();
      process_events();
      steps(2);
      there = true;
    }

    CHECK(now(other) == beside);
    const auto clip = here();
    REQUIRE(bool(clip) == !(there && kind == Nothing));
    // Nothing plays without what holds it: another key is not down.
    const bool cut
        = kind == Nothing || ((kind == OtherTrigger || kind == Exchanged) && !byHand);
    if(alone || cut)
    {
      CHECK_FALSE(now(lane));
    }
    else
    {
      CHECK(now(lane) == clip->id());
    }
    if(!there || kind == Same)
      CHECK(clip->id() == first);

    press(false);
    steps(2);
    if(there && kind == OtherMode)
      CHECK(now(lane) == clip->id());
    else
      CHECK_FALSE(now(lane));
    CHECK(now(other) == beside);

    // Held again, whatever is there
    if(clip && !(there && cut))
    {
      press(true);
      CHECK(now(lane) == clip->id());
      press(false);
      CHECK(now(lane).has_value() == (there && kind == OtherMode));
    }
    CHECK(now(other) == beside);
  });
}

TEST_CASE("The keys of a MIDI device launch clips", "[integration][launcher][trigger][midi]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    if(!Protocols::midiApiAvailable(libremidi::API::KEYBOARD))
      SKIP("needs the keyboard of libremidi");
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& b = p.clip(1, 0, "b");
    p.now();
    p.trigger(a, "{ %keys:/1/on/36% impulse }", LaunchMode::Retrigger);
    p.trigger(
        b, "{ %keys:/1/on/36% impulse }", LaunchMode::Gate,
        "{ %keys:/1/off/36% impulse }");

    Stepper play{p.doc};
    std::vector<int64_t> onA, onB;
    play.between = [&] { onA = starts(play, a), onB = starts(play, b); };
    play.tick();

    // The device comes while it plays, goes, and comes again
    auto& devices = p.ctx.plugin<Explorer::DeviceDocumentPlugin>();
    p.submit<Explorer::Command::LoadDevice>(
        devices, keys({.api = libremidi::API::KEYBOARD}));
    auto device = devices.list().findDevice("keys");
    REQUIRE(device);
    REQUIRE(device->connected());
    REQUIRE(ossia::net::find_node(device->getDevice()->get_root_node(), "/1/on/36"));
    play.tick();
    CHECK(onA.empty());
    CHECK(onB.empty());

    key(true);
    play.tick();
    CHECK(onA == std::vector<int64_t>{0});
    CHECK(onB == std::vector<int64_t>{0});
    play.gui();
    CHECK(p.launcher.status(p.launcher.lanes()[1].id).playing == b.id());

    key(false);
    play.tick();
    play.tick();
    play.gui();
    CHECK_FALSE(p.launcher.status(p.launcher.lanes()[1].id).playing);
    key(true);
    play.tick();
    CHECK(onA == std::vector<int64_t>{0});
    CHECK(onB == std::vector<int64_t>{0});
    key(false);

    p.doc.commandStack().undo();
    process_events();
    key(true);
    key(false);
    play.tick();
    CHECK(onA.empty());
    p.doc.commandStack().redo();
    score::test::spin(100);
    play.tick();
    CHECK(onA.empty());
    key(true);
    key(false);
    play.tick();
    CHECK(onA == std::vector<int64_t>{0});
  });
}

TEST_CASE("How late a key of a MIDI device launches a clip", "[integration][launcher][trigger][midi]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    if(!Protocols::midiApiAvailable(libremidi::API::KEYBOARD))
      SKIP("needs the keyboard of libremidi");
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    p.now();
    auto& devices = p.ctx.plugin<Explorer::DeviceDocumentPlugin>();
    p.submit<Explorer::Command::LoadDevice>(
        devices, keys({.api = libremidi::API::KEYBOARD}));
    p.trigger(a, "{ %keys:/1/on/36% impulse }", LaunchMode::Retrigger);

    using clock = std::chrono::steady_clock;
    std::atomic<int64_t> received{};
    auto node = ossia::net::find_node(
        devices.list().device("keys").getDevice()->get_root_node(), "/1/on/36");
    REQUIRE(node);
    auto& param = *node->get_parameter();
    auto cb = param.add_callback([&](const ossia::value&) {
      received = clock::now().time_since_epoch().count();
    });

    // Buffers at the pace of a sound card
    Stepper play{p.doc};
    bool started = false;
    play.between = [&] { started = !starts(play, a).empty(); };
    // What is pressed before the start is ignored
    play.tick();
    const std::chrono::duration<double> period{play.frames / p.rate};
    std::vector<double> late;
    const int notes = 100;
    auto next = clock::now();
    for(int i = 0; i < notes; i++)
    {
      received = 0;
      started = false;
      // Anywhere in a buffer
      const auto at = clock::now()
                      + std::chrono::duration_cast<clock::duration>(period * (i % 10) / 10.);
      while(clock::now() < at)
        ;
      key(true);
      key(false);
      for(int n = 0; n < 200 && !started; n++)
      {
        while(next < clock::now())
          next += std::chrono::duration_cast<clock::duration>(period);
        while(clock::now() < next)
          process_events();
        const auto at = clock::now().time_since_epoch().count();
        play.tick();
        if(started)
          late.push_back(
              std::chrono::duration<double, std::milli>{clock::duration{at - received}}
                  .count());
      }
    }
    param.remove_callback(cb);
    REQUIRE(late.size() == notes);
    std::ranges::sort(late);
    WARN(
        "from the note to the buffer which starts the clip, buffers of "
        << period.count() * 1000. << " ms: min " << late.front() << ", median "
        << late[notes / 2] << ", max " << late.back() << " ms");
    CHECK(late.front() >= 0.);
    CHECK(late[notes * 9 / 10] <= period.count() * 1000. + 1.);
  });
}

TEST_CASE(
    "A launcher which comes and goes at once while the score plays asks nothing",
    "[integration][launcher][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto where = GENERATE(Piece::InRoot, Piece::InNodal, Piece::InBox);
    Piece p{ctx, where};
    p.clip(0, 0, "verse");
    auto& stack = p.doc.commandStack();
    const auto last = stack.currentIndex();
#if defined(__GLIBC__)
    // What is freed is overwritten, as the address sanitizer would tell
    mallopt(M_PERTURB, 0xA5);
#endif

    Stepper play{p.doc};
    play.tick();
    play.gui();
    // As a click in the history: all the steps before the interface goes on
    stack.setIndex(0);
    stack.setIndex(last);
    stack.setIndex(0);
    play.gui();
    play.tick();
    play.gui();
    CHECK(stack.currentIndex() == 0);
#if defined(__GLIBC__)
    mallopt(M_PERTURB, 0);
#endif
  });
}

TEST_CASE("The lanes play the scene of the row once time goes forward again", "[integration][launcher][scenes][speed]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& a = p.clip(0, 0, "a");
    auto& b = p.clip(0, 1, "b");
    const auto scenes = p.root().scenes()->scenes;
    const double date = 4096. + 100.;
    p.submit<AddSceneMarker>(p.root(), TimeVal::zero(), scenes[0].id);
    p.submit<AddSceneMarker>(p.root(), Stepper::samples(date, p.rate), scenes[1].id);
    Stepper play{p.doc};
    const auto run = [&](int ticks) {
      for(int i = 0; i < ticks; i++)
        play.tick();
      play.gui();
    };
    const auto shown = [&] { return p.root().sceneStatus().current; };
    run(12);
    REQUIRE(p.playing(play) == b.id());
    REQUIRE(shown() == scenes[1].id);

    const double speed = GENERATE(-1., -4.);
    CAPTURE(speed);
    p.root().duration.setSpeed(speed);
    process_events();
    run(speed < -1. ? 2 : 7);
    CHECK(shown() == scenes[0].id);
    p.root().duration.setSpeed(1.);
    process_events();
    run(1);
    CHECK(shown() == scenes[0].id);
    CHECK(p.playing(play) == a.id());
    run(8);
    CHECK(shown() == scenes[1].id);
    CHECK(p.playing(play) == b.id());
  });
}

TEST_CASE("Cost of moving a lane while it plays", "[.benchmark][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    constexpr int lanes = 50, rows = 8;
    for(int i = 0; i < lanes; i++)
      for(int j = 0; j < rows; j++)
        p.clip(i, j, "clip");
    p.now();
    Stepper play{p.doc};
    for(int i = 0; i < lanes; i++)
      Launcher::launch(
          p.launcher, {.clip = p.launcher.at(p.launcher.lanes()[i].id, p.launcher.rows()[0].scene)->id()});
    play.tick();
    std::vector<double> edits, ticks, after;
    const auto timed = [](std::vector<double>& to, auto&& f) {
      const auto t = std::chrono::steady_clock::now();
      f();
      to.push_back(
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t)
              .count());
    };
    for(int i = 0; i < 40; i++)
    {
      timed(edits, [&] {
        EditBuilder e{p.ctx};
        moveLane(e, p.launcher, p.launcher.lanes()[(i * 7) % lanes].id, (i * 13) % lanes);
        CommandDispatcher<>{p.ctx.commandStack}.submit(
            new Clips::Command::EditLanes{e.finish()});
      });
      timed(after, [&] { play.tick(); });
      timed(ticks, [&] { play.tick(); });
      play.gui();
    }
    for(auto [name, v] :
        {std::pair{"the edit", &edits}, {"the tick that takes it", &after}, {"a tick", &ticks}})
    {
      std::ranges::sort(*v);
      std::printf("BENCH playing, %s: median %.3f ms, most %.3f ms\n", name, (*v)[v->size() / 2], v->back());
    }
    std::fflush(stdout);
    CHECK(p.launcher.status(p.launcher.lanes()[0].id).playing);
  });
}

namespace
{
score::Document& openPatterns39(const score::GUIApplicationContext& ctx)
{
  QFile f{QStringLiteral(SCORE_TEST_PATTERNS_39)};
  REQUIRE(f.open(QIODevice::ReadOnly));
  auto doc = score::test::load_json(ctx, f.readAll(), QStringLiteral("patterns39"));
  REQUIRE(doc);
  process_events();
  return *doc;
}
Patternist::ProcessModel& patterns39(score::Document& doc, int id)
{
  return safe_cast<Patternist::ProcessModel&>(
      score::test::base_interval(doc).processes.at(Id<Process::ProcessModel>{id}));
}

//! {buffer, note} of the notes that start, a value sent to the inlets halfway
std::vector<std::pair<int, int>>
played39(score::Document& doc, std::vector<int> sequencers, int buffers)
{
  Stepper play{doc};
  std::vector<std::pair<int, int>> res;
  for(int i = 0; i < buffers; i++)
  {
    play.commands();
    play.temporal();
    if(i == buffers / 2)
      for(int id : sequencers)
        play.port(*patterns39(doc, id).patternSelect).write_value(ossia::value{0}, 0);
    auto& ctx = play.plug.context();
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    play.graph();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    for(int id : sequencers)
    {
      const auto it = ctx.setup.outlets.find(patterns39(doc, id).outlet.get());
      REQUIRE(it != ctx.setup.outlets.end());
      for(const auto& m : it->second.second->target<ossia::midi_port>()->messages)
        if(cmidi2_ump_get_status_code(m.data) == CMIDI2_STATUS_NOTE_ON)
          res.emplace_back(i, cmidi2_ump_get_midi2_note_note(m.data) + 1000 * id);
    }
  }
  return res;
}
}

TEST_CASE(
    "the pattern sequencers of a score of 3.9 play as they did, with scenes too",
    "[integration][launcher][scenes][follow][compat]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    constexpr int several = 9, one = 30, addressed = 31, cabled = 32;
    const std::vector<int> all{several, one, addressed, cabled};
    const auto content = [](score::Document& doc) {
      return toJson(score::test::base_interval(doc));
    };
    auto& doc = openPatterns39(ctx);
    auto& root = score::test::base_interval(doc);
    auto& stack = doc.commandStack();
    const auto opened = content(doc);
    const auto unchanged = [&](score::Document& in) {
      for(int id : all)
      {
        CAPTURE(id);
        auto& m = patterns39(in, id);
        CHECK(std::ssize(m.patterns()) == (id == one ? 1 : 2));
        CHECK(m.patterns()[0].length == 16);
        CHECK(m.patterns().back().length == (id == one ? 16 : 32));
        CHECK(m.currentPattern() == (id == several || id == addressed ? 1 : 0));
        CHECK(!Scenario::followsScenes(*m.patternSelect));
      }
      CHECK(
          patterns39(in, addressed).patternSelect->address().toString()
          == "pads:/pattern");
      CHECK(patterns39(in, cabled).patternSelect->cables().size() == 1);
    };

    // Nothing is added at the opening
    unchanged(doc);
    CHECK(!root.scenes());
    CHECK(stack.currentIndex() == 0);
    CHECK(stack.isAtSavedIndex());
    // What 3.9 did not have yet does nothing
    for(auto inlet : patterns39(doc, several).inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(inlet);
         c && c != patterns39(doc, several).patternSelect.get())
        CHECK(c->value() == c->init());

    constexpr int buffers = 1000;
    const std::vector<int> heard{several, one, addressed};
    const auto before = played39(doc, heard, buffers);
    REQUIRE(before.size() > 20);
    // From the pattern that was chosen: 26 is in the second only at the first step
    CHECK(ossia::contains(before, std::pair{before.front().first, several * 1000 + 26}));
    CHECK(!ossia::contains(before, std::pair{before.front().first, several * 1000 + 43}));
    CHECK(ossia::contains(before, std::pair{before.front().first, one * 1000 + 43}));
    CHECK(content(doc) == opened);

    const auto add = [](Scenario::IntervalModel& itv, const QString& uuid) {
      Macro m{new AddProcessInNewBoxMacro, score::IDocument::documentContext(itv)};
      REQUIRE(m.createProcess(
          itv,
          Process::ProcessData{UuidKey<Process::ProcessModel>::fromString(uuid), {}, {}},
          QPointF{}));
      m.commit();
      process_events();
    };
    for(const auto& uuid :
        {score::uuids::toByteArray(Metadata<ConcreteKey_k, Clips::Launcher::Model>::get().impl()),
         score::uuids::toByteArray(
             Metadata<ConcreteKey_k, Patternist::ProcessModel>::get().impl()),
         QByteArray{"9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5"}})
    {
      CAPTURE(uuid.toStdString());
      const int from = stack.currentIndex();
      add(root, QString::fromUtf8(uuid));
      // The same scenes as in a new score
      auto fresh = score::test::new_document(ctx);
      auto& in_new = score::test::base_interval(*fresh);
      add(in_new, QString::fromUtf8(uuid));
      REQUIRE(root.scenes());
      REQUIRE(in_new.scenes());
      const auto told = [](const Scenario::IntervalModel& itv) {
        const auto& s = *itv.scenes();
        QStringList res;
        for(const auto& scene : s.scenes)
          res += scene.name;
        for(const auto& m : s.markers)
          res += QStringLiteral("%1 at %2").arg(s.indexOf(m.scene)).arg(m.date.msec());
        return res;
      };
      CHECK(told(root) == told(in_new));
      unchanged(doc);
      CHECK(played39(doc, heard, buffers) == before);

      CommandDispatcher<>{doc.context().commandStack}.submit(
          new AddScene{root, QStringLiteral("Verse")});
      process_events();
      unchanged(doc);
      CHECK(played39(doc, heard, buffers) == before);

      // Only when it is asked
      const auto off = content(doc);
      auto& m = patterns39(doc, several);
      Scenario::toggleFollowsScenes(*m.patternSelect, doc.context());
      process_events();
      CHECK(Scenario::followsScenes(*m.patternSelect));
      CHECK(m.patterns().size() >= 2);
      CHECK(m.patterns()[0].length == 16);
      CHECK(m.patterns()[1].length == 32);
      stack.undo();
      process_events();
      CHECK(content(doc) == off);
      while(stack.currentIndex() > from)
        stack.undo();
      process_events();
      CHECK(content(doc) == opened);
    }

    // Saved and opened again
    auto again = score::test::load_json(ctx, score::test::save_as_json(doc));
    REQUIRE(again);
    process_events();
    unchanged(*again);
    CHECK(content(*again) == opened);
  });
}

namespace
{
//! The ports which the execution knows and which are gone: read nowhere else
struct KnownPorts
{
  Execution::SetupContext& setup;
  const score::Document& doc;

  int gone() const
  {
    ossia::hash_set<const void*> alive;
    for(const Process::Port* port : doc.model().findChildren<Process::Port*>())
      alive.insert(port);
    const auto count = [&](const auto& ports) {
      return ossia::count_if(ports, [&](const auto& p) {
        return !alive.contains(static_cast<const Process::Port*>(p.first));
      });
    };
    return int(count(setup.inlets) + count(setup.outlets));
  }
};
}

TEST_CASE(
    "What plays knows no port of a lane, a clip or a process that is gone",
    "[integration][launcher][edition][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    const auto media = UuidKey<Process::ProcessModel>::fromString(smooth_uuid);
    p.clip(p.launcher, 0, 0, "a", media);
    p.clip(p.launcher, 1, 0, "b", media);
    p.clip(p.launcher, 1, 1, "c", Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    Stepper play{p.doc};
    play.tick();
    play.gui();
    KnownPorts known{play.plug.context().setup, p.doc};
    REQUIRE(known.gone() == 0);
    auto& stack = p.doc.commandStack();
    std::mt19937 random{1};
    const auto pick = [&](std::size_t n) {
      return int(std::uniform_int_distribution<std::size_t>{0, n - 1}(random));
    };
    using enum Process::PortType;
    for(int i = 0; i < 400; i++)
    {
      const int op = pick(9);
      const auto& lanes = p.launcher.lanes();
      INFO("step " << i << " operation " << op);
      switch(op)
      {
        case 0:
          if(lanes.size() > 1)
          {
            EditBuilder e{p.ctx};
            removeLane(e, p.launcher, lanes[pick(lanes.size())].id);
            p.submit<Clips::Command::EditLanes>(e.finish());
          }
          break;
        case 1:
          if(lanes.size() < 5)
          {
            EditBuilder e{p.ctx};
            addLane(e, p.launcher);
            p.submit<Clips::Command::EditLanes>(e.finish());
          }
          break;
        case 2:
          if(!lanes.empty())
            p.clip(p.launcher, pick(lanes.size()), pick(3), "x", media);
          break;
        case 3:
          if(p.launcher.clips.size() > 0)
          {
            EditBuilder e{p.ctx};
            e.remove(p.launcher, p.launcher.clips.begin()->id());
            p.submit<Clips::Command::RemoveClips>(e.finish());
          }
          break;
        case 4:
          if(!lanes.empty())
          {
            const Process::PortType types[]{Audio, Midi, Texture};
            CommandDispatcher<>{p.ctx.commandStack}.submit(p.launcher.lanePorts().makeAdd(
                lanes[pick(lanes.size())].id, false, types[pick(3)], {}));
          }
          break;
        case 5:
          if(auto ports = p.launcher.lanePorts().outlets(); !ports.empty())
            CommandDispatcher<>{p.ctx.commandStack}.submit(
                p.launcher.lanePorts().makeRemove(*ports[pick(ports.size())]));
          break;
        case 6:
        case 7:
          if(stack.canUndo() && stack.currentIndex() > 4)
          {
            stack.undo();
          }
          break;
        case 8:
          if(stack.canRedo())
            stack.redo();
          break;
      }
      process_events();
      CHECK(known.gone() == 0);
      if(i % 5 == 0)
      {
        play.tick();
        play.gui();
        CHECK(known.gone() == 0);
      }
    }
  });
}

TEST_CASE("What plays knows no port of a track that is gone", "[integration][launcher][edition][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& track = static_cast<Track::Model&>(*score::test::add_process(
        p.doc,
        score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Track::Model>::get().impl()),
        {}));
    Stepper play{p.doc};
    play.tick();
    play.gui();
    KnownPorts known{play.plug.context().setup, p.doc};
    REQUIRE(known.gone() == 0);
    auto& stack = p.doc.commandStack();
    const int least = stack.currentIndex();
    std::mt19937 random{1};
    const auto pick = [&](std::size_t n) {
      return int(std::uniform_int_distribution<std::size_t>{0, n - 1}(random));
    };
    using enum Process::PortType;
    for(int i = 0; i < 500; i++)
    {
      const int op = pick(9);
      INFO("step " << i << " operation " << op);
      const auto ports = track.userPorts();
      switch(op)
      {
        case 0:
        case 1:
        {
          Macro m{new Clips::Command::DropInTrack, p.ctx};
          EditBuilder e{p.ctx};
          const auto id = e.create(
              track, Stepper::samples(pick(20000), p.rate),
              Stepper::samples(48000, p.rate));
          m.submit(new Clips::Command::AddClips{e.finish()});
          auto& clip = track.clips.at(id);
          m.createProcess(
              clip.content(),
              UuidKey<Process::ProcessModel>::fromString(
                  op ? smooth_uuid
                     : QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867")),
              {}, {});
          Clips::forwardOutlets(m, clip.content());
          m.commit();
          break;
        }
        case 2:
          if(track.clips.size() > 0)
          {
            EditBuilder e{p.ctx};
            e.remove(track, track.clips.begin()->id());
            p.submit<Clips::Command::RemoveClips>(e.finish());
          }
          break;
        case 3:
        case 4:
        {
          const Process::PortType types[]{Audio, Midi, Texture, Message};
          if(auto cmd = ports->makeAdd(op == 3, types[pick(4)], {}))
            CommandDispatcher<>{p.ctx.commandStack}.submit(cmd);
          break;
        }
        case 5:
        {
          std::vector<const Process::Port*> all;
          for(auto o : track.outlets())
            all.push_back(o);
          for(auto o : track.inlets())
            all.push_back(o);
          if(!all.empty())
            if(auto cmd = ports->makeRemove(*all[pick(all.size())]))
              CommandDispatcher<>{p.ctx.commandStack}.submit(cmd);
          break;
        }
        case 6:
        case 7:
          if(stack.currentIndex() > least)
          {
            stack.undo();
          }
          break;
        case 8:
          if(stack.canRedo())
            stack.redo();
          break;
      }
      process_events();
      CHECK(known.gone() == 0);
      if(i % 5 == 0)
      {
        play.tick();
        play.gui();
        CHECK(known.gone() == 0);
      }
    }
  });
}

TEST_CASE("What plays knows no port of a launcher that is gone", "[integration][launcher][edition][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    Stepper play{p.doc};
    play.tick();
    play.gui();
    KnownPorts known{play.plug.context().setup, p.doc};
    auto& stack = p.doc.commandStack();
    const auto check = [&](const char* what) {
      process_events();
      INFO(what);
      CHECK(known.gone() == 0);
      play.tick();
      play.gui();
      CHECK(known.gone() == 0);
    };
    const auto key = Metadata<ConcreteKey_k, Launcher::Model>::get();
    const auto gain = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867"));
    const auto put = [&](Macro& m, Launcher::Model& l, int lane, int row) {
      Id<LauncherClip> id;
      {
        Launcher::Grid g{m, l};
        const auto [ln, sc] = g.cell({lane, row});
        id = g.edit.create(l, ln, sc, Stepper::samples(48000, p.rate));
        m.submit(new Clips::Command::AddClips{g.edit.finish()});
      }
      auto& clip = l.clips.at(id);
      m.createProcess(clip.content(), gain, {}, {});
      Clips::forwardOutlets(m, clip.content());
    };
    const int least = stack.currentIndex();
    Launcher::Model* made{};
    {
      Macro m{new AddProcessInNewBoxMacro, p.ctx};
      made = qobject_cast<Launcher::Model*>(
          m.createProcess(p.root(), Process::ProcessData{key, {}, {}}, QPointF{}));
      REQUIRE(made);
      put(m, *made, 0, 0);
      put(m, *made, 1, 0);
      m.commit();
    }
    check("add");
    for(int i = 0; i < 3; i++)
    {
      stack.undo();
      check("undo add");
      stack.redo();
      check("redo add");
    }
    const auto id = Id<Process::ProcessModel>{[&] {
      for(auto& proc : p.root().processes)
        if(proc.concreteKey() == key && &proc != &p.launcher)
          return proc.id().val();
      return 0;
    }()};
    auto& again = safe_cast<Launcher::Model&>(p.root().processes.at(id));
    {
      Macro m{new Clips::Command::EditLauncher, p.ctx};
      put(m, again, 0, 1);
      put(m, again, 2, 1);
      m.commit();
    }
    check("clips");
    {
      EditBuilder e{p.ctx};
      removeLane(e, again, again.lanes()[0].id);
      p.submit<Clips::Command::EditLanes>(e.finish());
    }
    check("remove lane");
    stack.undo();
    check("undo remove lane");
    {
      EditBuilder e{p.ctx};
      std::vector<Id<LauncherClip>> ids;
      for(auto& c : again.clips)
        ids.push_back(c.id());
      for(auto& c : ids)
        e.remove(again, c);
      p.submit<Clips::Command::RemoveClips>(e.finish());
    }
    check("remove clips");
    stack.undo();
    check("undo remove clips");
    p.submit<RemoveProcessFromInterval>(p.root(), id);
    check("remove");
    stack.undo();
    check("undo remove");
    while(stack.currentIndex() > least)
    {
      stack.undo();
      check("undo");
    }
  });
}

TEST_CASE("What plays knows no port of the hosts of a box that is gone", "[integration][launcher][edition][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    Stepper play{p.doc};
    play.tick();
    play.gui();
    KnownPorts known{play.plug.context().setup, p.doc};
    auto& stack = p.doc.commandStack();
    const auto check = [&](const QString& what) {
      process_events();
      INFO(what.toStdString());
      CHECK(known.gone() == 0);
      play.tick();
      play.gui();
      CHECK(known.gone() == 0);
    };
    auto& scenar = score::test::base_scenario(p.doc);
    const auto gain = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867"));
    for(const QString name : {"Clip launcher", "Track", "Nodal", "Note rack", "Effect sequencer"})
    {
      const int least = stack.currentIndex();
      for(auto& factory : ctx.interfaces<Process::ProcessFactoryList>())
      {
        if(factory.prettyName() != name)
          continue;
        Id<Scenario::IntervalModel> box;
        {
          Macro m{new AddProcessInNewBoxMacro, p.ctx};
          auto& itv = m.createIntervalAfter(
              scenar, scenar.startEvent().states().front(),
              {Stepper::samples(480000, p.rate), 0.3});
          box = itv.id();
          auto proc = m.createProcess(
              itv, Process::ProcessData{factory.concreteKey(), {}, {}}, QPointF{});
          REQUIRE(proc);
          if(auto l = qobject_cast<Launcher::Model*>(proc))
          {
            for(int lane : {0, 1})
            {
              Id<LauncherClip> id;
              {
                Launcher::Grid g{m, *l};
                const auto [ln, sc] = g.cell({lane, 0});
                id = g.edit.create(*l, ln, sc, Stepper::samples(48000, p.rate));
                m.submit(new Clips::Command::AddClips{g.edit.finish()});
              }
              auto& clip = l->clips.at(id);
              m.createProcess(clip.content(), gain, {}, {});
              Clips::forwardOutlets(m, clip.content());
            }
          }
          else if(auto t = qobject_cast<Track::Model*>(proc))
          {
            EditBuilder e{p.ctx};
            const auto id
                = e.create(*t, TimeVal::zero(), Stepper::samples(48000, p.rate));
            m.submit(new Clips::Command::AddClips{e.finish()});
            auto& clip = t->clips.at(id);
            m.createProcess(clip.content(), gain, {}, {});
            Clips::forwardOutlets(m, clip.content());
            REQUIRE(t->outlets().size() == 1);
          }
          m.createProcess(itv, gain, {}, {});
          m.commit();
        }
        check("add " + name);
        stack.undo();
        check("undo add " + name);
        stack.redo();
        check("redo add " + name);
        p.submit<RemoveSelection>(
            scenar, Selection{&scenar.intervals.at(box)});
        check("remove " + name);
        stack.undo();
        check("undo remove " + name);
        while(stack.currentIndex() > least)
          stack.undo();
        check("undo all " + name);
      }
    }
  });
}

TEST_CASE(
    "A port that nothing unregistered is not known once it or its node is gone",
    "[integration][edition][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.submit<AddScene>(p.root(), QStringLiteral("Intro"));
    Stepper play{p.doc};
    play.tick();
    auto& setup = play.plug.context().setup;
    const auto inlets = setup.inlets.size(), outlets = setup.outlets.size();
    const auto node = std::make_shared<ossia::nodes::forward_node>();
    setup.register_node({}, {}, node);
    const auto add = [&] {
      auto port = std::make_unique<Process::AudioOutlet>(
          QStringLiteral("Out"), Id<Process::Port>{1}, nullptr);
      setup.register_outlet(*port, &node->audio_out, node);
      REQUIRE(setup.outlets.size() == outlets + 1);
      // With its gain and its pan
      REQUIRE(setup.inlets.size() == inlets + 2);
      return port;
    };
    const auto none = [&] {
      CHECK(setup.outlets.size() == outlets);
      CHECK(setup.inlets.size() == inlets);
      // What goes through all of them
      p.submit<AddScene>(p.root(), QStringLiteral("Verse"));
      play.tick();
      play.gui();
    };
    SECTION("the port")
    {
      auto port = add();
      port.reset();
      none();
      setup.unregister_node({}, {}, node);
    }
    SECTION("the node, whose ports are not given")
    {
      auto port = add();
      setup.unregister_node({}, {}, node);
      CHECK(setup.inlets.size() == inlets);
      port.reset();
      none();
    }
    SECTION("the node, in one go with others")
    {
      auto port = add();
      Execution::Transaction commands{play.plug.context()};
      setup.unregister_node({}, {}, node, commands);
      commands.run_all();
      port.reset();
      none();
    }
  });
}
