// The scenes of an interval in the document: their commands, what they save,
// and what their absence leaves in a file.

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/NumberedLabel.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <LocalTree/ScriptableReference.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/MoveBaseEvent.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Commands/Scenario/DuplicateInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/SingleOngoingCommandDispatcher.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QFile>
#include <QImage>
#include <QPainter>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

using namespace Scenario::Command;
using score::test::base_interval;
using score::test::replay_last_command;

namespace
{
struct Fixture
{
  score::Document* doc{};
  Scenario::IntervalModel& interval;

  explicit Fixture(const score::GUIApplicationContext& ctx)
      : doc{score::test::new_document(ctx)}
      , interval{base_interval(*doc)}
  {
  }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new T{interval, std::forward<Args>(args)...});
    score::test::process_events();
  }
  void undo() { doc->commandStack().undo(); }
  void redo() { doc->commandStack().redo(); }

  QStringList names() const
  {
    QStringList res;
    if(auto s = interval.scenes())
      for(auto& scene : s->scenes)
        res << scene.name;
    return res;
  }
  Id<Process::Scene> id(const QString& name) const
  {
    auto s = interval.scenes()->find(name);
    REQUIRE(s);
    return s->id;
  }
};

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  REQUIRE(a);
  return *a;
}

ossia::value launched(const Scenario::StateModel& s)
{
  auto m = score::test::messages(s);
  REQUIRE(m.size() == 1);
  return m[0].value;
}
}

TEST_CASE("the commands on the scenes of an interval", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    REQUIRE(!f.interval.scenes());

    f.submit<AddScene>(QStringLiteral("Verse"));
    replay_last_command(*f.doc);
    f.submit<AddScene>(QStringLiteral("Chorus"));
    f.submit<AddScene>(QStringLiteral("Intro"), 0);
    REQUIRE(f.names() == QStringList{"Intro", "Verse", "Chorus"});
    const auto verse = f.id("Verse"), chorus = f.id("Chorus"), intro = f.id("Intro");
    REQUIRE(verse != chorus);
    REQUIRE(verse != intro);
    REQUIRE(f.interval.scenes()->find(verse)->color
            != f.interval.scenes()->find(chorus)->color);

    f.submit<MoveScene>(intro, 2);
    REQUIRE(f.names() == QStringList{"Verse", "Chorus", "Intro"});
    f.undo();
    REQUIRE(f.names() == QStringList{"Intro", "Verse", "Chorus"});
    f.submit<MoveScene>(chorus, 0);
    replay_last_command(*f.doc);
    REQUIRE(f.names() == QStringList{"Chorus", "Intro", "Verse"});
    f.undo();

    const auto before = *f.interval.sceneSettings();
    f.submit<RemoveScene>(verse);
    replay_last_command(*f.doc);
    REQUIRE(f.names() == QStringList{"Intro", "Chorus"});
    // What refers to the removed scene does not get a new one instead
    f.submit<AddScene>(QStringLiteral("Bridge"));
    REQUIRE(f.id("Bridge") != verse);
    f.undo();
    f.undo();
    REQUIRE(*f.interval.sceneSettings() == before);

    const State::MessageList messages{{address("dev:/light"), 0.5f}};
    f.submit<SetSceneMessages>(verse, messages);
    replay_last_command(*f.doc);
    REQUIRE(f.interval.scenes()->find(verse)->messages == messages);
    f.submit<SetSceneColor>(verse, score::ColorRef{&score::Skin::Pulse1});
    replay_last_command(*f.doc);
    REQUIRE(f.interval.scenes()->find(verse)->color
            == score::ColorRef{&score::Skin::Pulse1});
    f.submit<SetSceneLaunch>(verse, std::optional{0.}, std::chrono::milliseconds{50});
    replay_last_command(*f.doc);
    REQUIRE(f.interval.scenes()->find(verse)->quantization == 0.);
    REQUIRE(f.interval.scenes()->find(verse)->lateTolerance
            == std::chrono::milliseconds{50});
    REQUIRE(!f.interval.scenes()->find(chorus)->quantization);
    f.submit<SetSceneSettings>(std::optional{4.}, std::chrono::milliseconds{30});
    replay_last_command(*f.doc);
    REQUIRE(Scenario::sceneQuantization(f.interval, *f.interval.scenes()->find(verse))
            == 0.);
    REQUIRE(Scenario::sceneQuantization(f.interval, *f.interval.scenes()->find(chorus))
            == 4.);
    REQUIRE(f.interval.scenes()->quantization == 4.);
    REQUIRE(f.interval.scenes()->lateTolerance == std::chrono::milliseconds{30});
    REQUIRE(Scenario::sceneQuantization(f.interval) == 4.);

    while(f.doc->commandStack().canUndo())
      f.undo();
    REQUIRE(!f.interval.scenes());
    REQUIRE(!f.interval.sceneSettings());
    while(f.doc->commandStack().canRedo())
      f.redo();
    REQUIRE(f.names() == QStringList{"Intro", "Verse", "Chorus"});
    REQUIRE(f.interval.scenes()->find(verse)->messages == messages);
  });
}

TEST_CASE("scenes are found by name and index", "[unit][scenes]")
{
  Process::SceneSettings s;
  const auto a = s.add("A", score::ColorRef{}).id;
  const auto b = s.add("B", score::ColorRef{}).id;
  const auto a2 = s.add("A", score::ColorRef{}).id;
  const auto number = s.add("1", score::ColorRef{}).id;

  REQUIRE(s.find(ossia::value{std::string{"A"}})->id == a);
  REQUIRE(s.find(ossia::value{std::string{"A.1"}})->id == a2);
  REQUIRE(s.find(ossia::value{1})->id == b);
  REQUIRE(s.find(ossia::value{1.f})->id == b);
  // Sent to an address that holds text; a name wins
  REQUIRE(s.find(ossia::value{std::string{"2"}})->id == a2);
  REQUIRE(s.find(ossia::value{std::string{"1"}})->id == number);
  REQUIRE(!s.find(ossia::value{4}));
  REQUIRE(!s.find(ossia::value{-1}));
  REQUIRE(!s.find(ossia::value{std::string{"C"}}));
  REQUIRE(!s.find(ossia::value{std::string{"A.2"}}));

  s.find(b)->quantization = 0.;
  s.find(b)->lateTolerance = std::chrono::milliseconds{50};
  Process::SceneSettings to;
  const auto to_a = to.add("A", score::ColorRef{}).id;
  const auto mapping = mergeScenes(s, to);
  REQUIRE(to.scenes.size() == 4);
  REQUIRE(mapping.at(a) == to_a);
  REQUIRE(mapping.at(a2) == to.find(QString{"A.1"})->id);
  REQUIRE(mapping.at(b) == to.find(QString{"B"})->id);
  REQUIRE(to.find(QString{"B"})->quantization == 0.);
  REQUIRE(to.find(QString{"B"})->lateTolerance == std::chrono::milliseconds{50});
  // All there already
  REQUIRE(mergeScenes(s, to).size() == 4);
  REQUIRE(to.scenes.size() == 4);
}

TEST_CASE("a copied scene is named as a pasted interval", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& scenario = score::test::base_scenario(*f.doc);
    // The same names, in a scenario and among scenes
    const auto check = [&](const QString& name, int copies) {
      Process::SceneSettings scenes;
      QStringList boxes;
      for(int i = 0; i <= copies; i++)
      {
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, f.doc->context()};
        auto& box = m.createBox(
            scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(2000), 0.5);
        m.submit(new ChangeElementName<Scenario::IntervalModel>{box, name});
        m.commit();
        boxes << box.metadata().getName();
        scenes.add(name);
      }
      QStringList names;
      for(const auto& s : scenes.scenes)
        names << s.name;
      CHECK(names == boxes);
    };
    check("Verse", 3);
    check("Bridge.4", 2);
    check("Scene 6", 2);

    // But what a scene is called stays
    Process::SceneSettings scenes;
    scenes.add(QStringLiteral("Été / 1"));
    CHECK(scenes.add(QStringLiteral("Été / 1")).name == QStringLiteral("Été / 1.1"));
    CHECK(scenes.add(QStringLiteral("Été / 1")).name == QStringLiteral("Été / 1.2"));
  });
}

TEST_CASE("an interval saves its scenes, and nothing when it has none", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    REQUIRE(!toJson(f.interval).contains("\"Scenes\""));

    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    f.submit<SetSceneMessages>(
        f.id("Chorus"), State::MessageList{{address("dev:/light"), 0.5f}});
    CHECK(!toJson(*f.interval.sceneSettings()).contains("Quantization"));
    CHECK(!toJson(*f.interval.sceneSettings()).contains("LateTolerance"));
    f.submit<SetSceneSettings>(std::optional{4.}, std::chrono::milliseconds{30});
    f.submit<SetSceneLaunch>(
        f.id("Chorus"), std::optional{0.}, std::chrono::milliseconds{0});
    CHECK(!toJson(*f.interval.sceneSettings()).contains("Trigger"));
    f.submit<SetSceneTrigger>(
        f.id("Verse"),
        State::parseExpression(QString{"{ { %dev:/pad% > 0.5 } and { %dev:/on% == true } }"})
            .value());
    CHECK(!toJson(*f.interval.sceneSettings()).contains("Comment"));
    CHECK(!toJson(*f.interval.sceneSettings()).contains("TriggerActive"));
    f.submit<SetSceneTriggerActive>(f.id("Verse"), false);
    f.submit<SetSceneComment>(f.id("Verse"), QStringLiteral("slowly\nthen fast"));
    const auto& s = *f.interval.sceneSettings();
    REQUIRE(s.scenes[0].trigger.hasChildren());
    REQUIRE(!s.scenes[0].triggerActive);
    REQUIRE(s.scenes[1].triggerActive);
    REQUIRE(fromJson<Process::SceneSettings>(toJson(s)) == s);
    REQUIRE(score::unmarshall<Process::SceneSettings>(score::marshall<DataStream>(s)) == s);

    const auto json = toJson(f.interval);
    REQUIRE(json.contains("\"Scenes\""));
    {
      auto doc = readJson(json);
      JSONObject::Deserializer des{doc};
      Scenario::IntervalModel copy{des, f.doc->context(), nullptr};
      REQUIRE(copy.sceneSettings());
      REQUIRE(*copy.sceneSettings() == s);
      REQUIRE(toJson(copy) == json);
    }
    {
      const auto bytes = score::marshall<DataStream>(f.interval);
      DataStream::Deserializer des{bytes};
      Scenario::IntervalModel copy{des, f.doc->context(), nullptr};
      REQUIRE(copy.sceneSettings());
      REQUIRE(*copy.sceneSettings() == s);
    }
  });
}

namespace
{
using markers_t = std::vector<Process::SceneMarker>;
TimeVal sec(double s)
{
  return TimeVal::fromMsecs(1000. * s);
}
}

TEST_CASE("the commands on the markers of the scenes", "[unit][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    const auto verse = f.id("Verse"), chorus = f.id("Chorus");

    f.submit<AddSceneMarker>(sec(4), chorus);
    replay_last_command(*f.doc);
    f.submit<AddSceneMarker>(sec(1), verse);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}, {sec(4), chorus}});
    // One at a date
    f.submit<AddSceneMarker>(sec(4), verse);
    replay_last_command(*f.doc);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}, {sec(4), verse}});
    f.undo();
    f.submit<AddSceneMarker>(sec(-1), verse);
    CHECK(f.interval.sceneMarkers().front() == Process::SceneMarker{sec(0), verse});
    f.undo();
    f.submit<AddSceneMarker>(sec(9), Id<Process::Scene>{1234});
    CHECK(f.interval.sceneMarkers().size() == 2);
    f.undo();

    f.submit<AddSceneAndMarker>(sec(2), QStringLiteral("Bridge"));
    const auto bridge = f.id("Bridge");
    replay_last_command(*f.doc);
    CHECK(
        f.interval.sceneMarkers()
        == markers_t{{sec(1), verse}, {sec(2), bridge}, {sec(4), chorus}});
    f.undo();
    CHECK(f.names() == QStringList{"Verse", "Chorus"});
    CHECK(f.interval.sceneMarkers().size() == 2);

    f.submit<MoveSceneMarker>(sec(1), sec(5));
    replay_last_command(*f.doc);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(4), chorus}, {sec(5), verse}});
    f.undo();
    f.submit<MoveSceneMarker>(sec(1), sec(4));
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}, {sec(4), chorus}});
    f.undo();

    // A drag is one step, from where it started
    const int steps = f.doc->commandStack().currentIndex();
    auto& drag = f.doc->context().dispatcher;
    for(double to : {1.5, 4., 3., 2.})
      drag.submit<MoveSceneMarker>(f.interval, sec(1), sec(to));
    drag.commit();
    CHECK(f.doc->commandStack().currentIndex() == steps + 1);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(2), verse}, {sec(4), chorus}});
    replay_last_command(*f.doc);
    f.undo();
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}, {sec(4), chorus}});

    f.submit<RemoveSceneMarker>(sec(1));
    replay_last_command(*f.doc);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(4), chorus}});
    CHECK(f.names().size() == 2);
    f.undo();

    f.submit<RemoveScene>(chorus);
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}});
    f.undo();
    CHECK(f.interval.sceneMarkers() == markers_t{{sec(1), verse}, {sec(4), chorus}});

    const auto& s = *f.interval.scenes();
    CHECK(s.nextMarker(sec(1))->scene == verse);
    CHECK(s.nextMarker(sec(1.1))->scene == chorus);
    CHECK(!s.nextMarker(sec(4.1)));
  });
}

TEST_CASE("the markers of the scenes are saved, if any", "[unit][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    CHECK(!toJson(f.interval).contains("Markers"));
    f.submit<AddSceneMarker>(sec(1), f.id("Verse"));
    f.submit<AddSceneMarker>(sec(4), f.id("Chorus"));

    const auto& s = *f.interval.sceneSettings();
    REQUIRE(s.markers.size() == 2);
    CHECK(fromJson<Process::SceneSettings>(toJson(s)) == s);
    CHECK(score::unmarshall<Process::SceneSettings>(score::marshall<DataStream>(s)) == s);

    // Those of a scene that is not there
    auto lost = s;
    lost.scenes.pop_back();
    CHECK(
        fromJson<Process::SceneSettings>(toJson(lost)).markers
        == markers_t{{sec(1), f.id("Verse")}});

    const auto json = toJson(f.interval);
    auto doc = readJson(json);
    JSONObject::Deserializer des{doc};
    Scenario::IntervalModel copy{des, f.doc->context(), nullptr};
    CHECK(copy.sceneMarkers() == f.interval.sceneMarkers());
    CHECK(toJson(copy) == json);
  });
}

TEST_CASE(
    "the markers of the scenes when their interval changes length",
    "[unit][scenes][markers]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& scenar = score::test::base_scenario(*f.doc);
    Macro m{new AddProcessInNewBoxMacro, f.doc->context()};
    auto& box = m.createBox(scenar, sec(1), sec(9), 0.5);
    m.commit();
    CommandDispatcher<> disp{f.doc->context().commandStack};
    disp.submit(new AddScene{box, QStringLiteral("Verse")});
    const auto verse = box.scenes()->scenes[0].id;
    disp.submit(new AddSceneMarker{box, sec(2), verse});
    disp.submit(new AddSceneMarker{box, sec(6), verse});
    const markers_t before{{sec(2), verse}, {sec(6), verse}};
    const markers_t halved{{sec(1), verse}, {sec(3), verse}};
    const auto boxId = box.id();
    const auto& end = Scenario::endEvent(box, scenar);

    const auto resize = [&](ExpandMode mode) {
      SingleOngoingCommandDispatcher<MoveEventMeta> drag{f.doc->context().commandStack};
      for(double to : {8., 3., 5.})
        drag.submit(scenar, end.id(), sec(to), 0.5, mode, LockMode::Free);
      drag.commit();
      REQUIRE(box.duration.defaultDuration() == sec(4));
    };
    resize(ExpandMode::GrowShrink);
    CHECK(box.sceneMarkers() == before);
    f.undo();
    CHECK(box.sceneMarkers() == before);
    resize(ExpandMode::Scale);
    CHECK(box.sceneMarkers() == halved);
    f.undo();
    CHECK(box.sceneMarkers() == before);
    f.redo();
    CHECK(box.sceneMarkers() == halved);
    f.undo();

    // With what contains it
    Scenario::ScenarioDocumentModel& dm
        = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*f.doc);
    const auto whole = f.interval.duration.defaultDuration();
    disp.submit(new MoveBaseEvent<Scenario::BaseScenario>{
        dm.baseScenario(), dm.baseScenario().endEvent().id(), whole * 0.5, 0.,
        ExpandMode::Scale, LockMode::Free});
    CHECK(box.sceneMarkers() == halved);
    // Made again with all that was in the interval
    f.undo();
    auto& restored = score::test::base_scenario(*f.doc);
    auto& back = restored.interval(boxId);
    CHECK(back.sceneMarkers() == before);

    // And its copy has its own
    auto dup = new DuplicateInterval{restored, back};
    const auto id = dup->createdId();
    disp.submit(dup);
    auto& copy = restored.interval(id);
    CHECK(copy.sceneMarkers() == before);
    disp.submit(new RemoveSceneMarker{copy, sec(2)});
    CHECK(back.sceneMarkers() == before);
  });
}

TEST_CASE("the states that launch a renamed scene follow it", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    auto& state = score::test::some_state(*f.doc);
    const auto base = LocalTree::scriptableAddress(f.interval);
    REQUIRE(base.isSet());
    const auto launch = address(base.toString() + "/scene/launch");
    CommandDispatcher<>{f.doc->context().commandStack}.submit<AddMessagesToState>(
        state, State::MessageList{{launch, std::string{"Chorus"}}});
    REQUIRE(Scenario::launchedInterval(launch.address, f.doc->context()) == &f.interval);

    f.submit<RenameScene>(f.id("Verse"), QStringLiteral("Couplet"));
    REQUIRE(launched(state) == ossia::value{std::string{"Chorus"}});
    f.submit<RenameScene>(f.id("Chorus"), QStringLiteral("Refrain"));
    replay_last_command(*f.doc);
    REQUIRE(launched(state) == ossia::value{std::string{"Refrain"}});
    f.undo();
    REQUIRE(launched(state) == ossia::value{std::string{"Chorus"}});
    // No other one can take the name
    f.submit<RenameScene>(f.id("Couplet"), QStringLiteral("Chorus"));
    REQUIRE(f.names() == QStringList{"Chorus.1", "Chorus"});
    f.submit<AddScene>(QStringLiteral("Chorus"), 0);
    REQUIRE(f.names() == QStringList{"Chorus.2", "Chorus.1", "Chorus"});
    const auto target = f.id("Chorus");
    f.submit<MoveScene>(target, 0);
    f.submit<RemoveScene>(f.id("Chorus.1"));
    REQUIRE(launched(state) == ossia::value{std::string{"Chorus"}});
    REQUIRE(f.interval.scenes()->find(launched(state))->id == target);
    // Nor lose it
    f.submit<RenameScene>(target, QString{});
    REQUIRE(f.names() == QStringList{"Chorus", "Chorus.2"});
  });
}

TEST_CASE("the scenes are those of the closest interval that does not use those of its parent", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& scenario = score::test::base_scenario(*f.doc);
    auto& state = score::test::some_state(*f.doc);
    REQUIRE(!Scenario::closestParentWithScenes(state));
    f.submit<AddScene>(QStringLiteral("Verse"));
    REQUIRE(Scenario::closestParentWithScenes(state).interval == &f.interval);
    REQUIRE(Scenario::closestParentWithScenes(scenario).interval == &f.interval);

    Macro m{new AddProcessInNewBoxMacro, f.doc->context()};
    auto& box = m.createBox(scenario, sec(1), sec(9), 0.5);
    auto process = m.createProcessInNewSlot(
        box, Process::ProcessData{Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, {}});
    m.commit();
    REQUIRE(process);
    // A new box uses those around it
    REQUIRE(box.sceneLevel() == Scenario::SceneLevel::Parent);
    REQUIRE(!box.scenes());
    REQUIRE(Scenario::closestParentWithScenes(box).interval == &f.interval);
    REQUIRE(Scenario::closestParentWithScenes(*process).interval == &f.interval);
    REQUIRE(&Scenario::sceneLevel(box) == &f.interval);
    const auto submit = [&](score::Command* c) {
      CommandDispatcher<>{f.doc->context().commandStack}.submit(c);
    };
    REQUIRE(!addFirstScene(box, submit));

    // A third level, with nothing in the middle
    Macro m2{new AddProcessInNewBoxMacro, f.doc->context()};
    auto& in = static_cast<Scenario::ProcessModel&>(*process);
    auto& small = m2.createBox(in, sec(1), sec(2), 0.5);
    auto leaf = m2.createProcessInNewSlot(
        small,
        Process::ProcessData{Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, {}});
    m2.commit();
    REQUIRE(leaf);
    REQUIRE(Scenario::closestParentWithScenes(*leaf).interval == &f.interval);
    submit(new SetSceneLevel{box, Scenario::SceneLevel::None});
    REQUIRE(box.sceneLevel() == Scenario::SceneLevel::None);
    REQUIRE(!Scenario::closestParentWithScenes(*leaf));
    REQUIRE(&Scenario::sceneLevel(small) == &box);
    REQUIRE(!Scenario::isInScenesOf(*leaf, f.interval));
    REQUIRE(Scenario::isInScenesOf(*leaf, box));
    submit(new SetSceneLevel{small, Scenario::SceneLevel::Own});
    REQUIRE(Scenario::closestParentWithScenes(*leaf).interval == &small);
    REQUIRE(small.scenes()->scenes.size() == 1);
    f.undo();

    REQUIRE(addFirstScene(small, submit));
    REQUIRE(Scenario::closestParentWithScenes(*leaf).interval == &box);
    REQUIRE(box.scenes()->scenes.size() == 1);
    REQUIRE(
        box.sceneMarkers()
        == std::vector<Process::SceneMarker>{{TimeVal::zero(), box.scenes()->scenes[0].id}});
    REQUIRE(!addFirstScene(box, submit));
    REQUIRE(!addFirstScene(f.interval, submit));

    // Its last one is removed: not those of its parent by surprise
    submit(new RemoveScene{box, box.scenes()->scenes[0].id});
    REQUIRE(box.sceneLevel() == Scenario::SceneLevel::None);
    REQUIRE(!Scenario::closestParentWithScenes(*leaf));
    submit(new SetSceneLevel{box, Scenario::SceneLevel::Parent});
    REQUIRE(Scenario::closestParentWithScenes(*leaf).interval == &f.interval);

    f.submit<RemoveScene>(f.id("Verse"));
    REQUIRE(!Scenario::closestParentWithScenes(state));
    REQUIRE(!Scenario::closestParentWithScenes(*leaf));
  });
}

TEST_CASE("an interval goes from the scenes of its parent to its own, and back", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using enum Scenario::SceneLevel;
    Fixture f{ctx};
    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    const auto verse = f.id("Verse"), chorus = f.id("Chorus");
    f.submit<SetSceneMessages>(
        chorus, State::MessageList{{address("dev:/light"), 0.5f}});
    f.submit<SetSceneTrigger>(
        chorus, State::parseExpression(QStringLiteral("{ %dev:/go% > 0 }")).value());
    f.submit<AddSceneMarker>(sec(4), chorus);
    f.submit<SetSceneLaunch>(chorus, std::optional{0.}, std::chrono::milliseconds{50});
    f.submit<SetSceneColor>(chorus, score::ColorRef{&score::Skin::Pulse1});

    Macro m{new AddProcessInNewBoxMacro, f.doc->context()};
    auto& box = m.createBox(score::test::base_scenario(*f.doc), sec(1), sec(9), 0.5);
    m.commit();
    const auto submit = [&](score::Command* c) {
      CommandDispatcher<>{f.doc->context().commandStack}.submit(c);
      score::test::process_events();
      replay_last_command(*f.doc);
    };
    const auto round_trip = [&] {
      const auto json = toJson(box);
      auto doc = readJson(json);
      JSONObject::Deserializer des{doc};
      Scenario::IntervalModel copy{des, f.doc->context(), nullptr};
      CHECK(toJson(copy) == json);
      CHECK(copy.sceneLevel() == box.sceneLevel());
      const auto bytes = score::marshall<DataStream>(box);
      DataStream::Deserializer in{bytes};
      Scenario::IntervalModel other{in, f.doc->context(), nullptr};
      CHECK(other.sceneLevel() == box.sceneLevel());
      CHECK(toJson(other) == json);
    };
    const auto inside = toJson(box);
    round_trip();
    CHECK(inside.contains("\"OwnScenes\":false"));
    CHECK(!inside.contains("\"Scenes\""));

    submit(new SetSceneLevel{box, Own});
    REQUIRE(box.sceneLevel() == Own);
    round_trip();
    REQUIRE(box.scenes()->scenes.size() == 2);
    const auto& copied = box.scenes()->scenes[1];
    CHECK(copied.id == chorus);
    CHECK(copied.name == "Chorus");
    CHECK(copied.color == score::ColorRef{&score::Skin::Pulse1});
    CHECK(copied.quantization == 0.);
    CHECK(copied.lateTolerance == std::chrono::milliseconds{50});
    // They would happen twice
    CHECK(copied.messages.empty());
    CHECK(!copied.trigger.hasChildren());
    CHECK(box.sceneMarkers() == markers_t{{TimeVal::zero(), verse}});
    f.undo();
    CHECK(toJson(box) == inside);
    f.redo();

    submit(new AddScene{box, QStringLiteral("Bridge")});
    const auto own = *box.scenes();
    submit(new SetSceneLevel{box, Parent});
    REQUIRE(box.sceneLevel() == Parent);
    CHECK(!box.scenes());
    CHECK(box.sceneMarkers().empty());
    // Kept, also in a file
    REQUIRE(box.sceneSettings());
    CHECK(*box.sceneSettings() == own);
    round_trip();
    CHECK(toJson(box).contains("Bridge"));
    submit(new SetSceneLevel{box, Own});
    REQUIRE(box.scenes());
    CHECK(*box.scenes() == own);
    f.undo();
    CHECK(box.sceneLevel() == Parent);
    f.redo();

    submit(new SetSceneLevel{box, None});
    CHECK(box.sceneLevel() == None);
    CHECK(!Scenario::closestParentWithScenes(box));
    round_trip();
    f.undo();
    REQUIRE(box.scenes());
    CHECK(*box.scenes() == own);
    f.redo();
    // Those around it, as it played none
    submit(new SetSceneLevel{box, Own});
    REQUIRE(box.scenes());
    CHECK(box.scenes()->scenes.size() == 2);
    while(f.doc->commandStack().canUndo())
      f.undo();
    CHECK(!f.interval.sceneSettings());
  });
}

TEST_CASE("the scenes of an interval in older files", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const auto older = [&] {
      auto json = toJson(f.interval);
      for(const char* key : {"\"OwnScenes\":true,", "\"OwnScenes\":false,"})
        json.replace(key, "");
      json.replace(",\"OwnScenes\":false", "");
      REQUIRE(!json.contains("OwnScenes"));
      auto doc = readJson(json);
      JSONObject::Deserializer des{doc};
      return std::make_unique<Scenario::IntervalModel>(des, f.doc->context(), nullptr);
    };
    // A release had none
    CHECK(older()->sceneLevel() == Scenario::SceneLevel::Parent);
    CHECK(!older()->sceneSettings());
    f.submit<AddScene>(QStringLiteral("Verse"));
    const auto copy = older();
    CHECK(copy->sceneLevel() == Scenario::SceneLevel::Own);
    REQUIRE(copy->scenes());
    CHECK(*copy->scenes() == *f.interval.scenes());
  });
}

TEST_CASE("an inlet follows the scenes", "[unit][scenes][follow]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit<AddScene>(QStringLiteral("Verse"));
    f.submit<AddScene>(QStringLiteral("Chorus"));
    auto proc = score::test::add_process(
        *f.doc, QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467"), {});
    REQUIRE(proc);
    auto& inlet = score::test::control_named(*proc, "Amount");
    REQUIRE(Process::canFollowScenes(inlet));
    REQUIRE(Process::canFollowScenes(ossia::value{std::string{"text"}}));
    REQUIRE(!Process::canFollowScenes(ossia::value{}));

    const auto plain = toJson(inlet);
    REQUIRE(!plain.contains("SceneFollow"));

    const auto addr = State::parseAddressAccessor(QStringLiteral("dev:/foo"));
    REQUIRE(addr);
    CommandDispatcher<> disp{f.doc->context().commandStack};
    disp.submit(new Process::ChangePortAddress{inlet, *addr});

    const auto path = score::IDocument::unsafe_path(f.interval);
    auto follow = Process::makeFollow(inlet, path, *f.interval.scenes());
    REQUIRE(follow.values.size() == 2);
    follow.values[f.id("Verse")] = 0.25f;
    follow.values[f.id("Chorus")] = 0.75f;
    follow.otherwise = ossia::value{};
    disp.submit(new Process::SetSceneFollow{inlet, follow});
    REQUIRE(inlet.sceneFollow());
    REQUIRE(!inlet.sceneFollow()->otherwise);
    REQUIRE(inlet.address() == *addr);
    f.undo();
    REQUIRE(!inlet.sceneFollow());
    REQUIRE(inlet.address() == *addr);
    f.redo();
    REQUIRE(inlet.sceneFollow()->values.at(f.id("Verse")) == ossia::value{0.25f});
    replay_last_command(*f.doc);
    REQUIRE(inlet.sceneFollow()->values.size() == 2);

    // Saved both ways, and with the data moved from port to port
    const auto json = toJson(inlet);
    REQUIRE(json.contains("SceneFollow"));
    Process::ControlInlet copy{QStringLiteral("other"), Id<Process::Port>{1}, nullptr};
    copy.loadData(inlet.saveData());
    REQUIRE(copy.savedSceneFollow());
    REQUIRE(*copy.savedSceneFollow() == *inlet.savedSceneFollow());
    Process::SceneFollow fromJson;
    fromJson <<= JsonValue{readJson(toJson(*inlet.savedSceneFollow()))};
    REQUIRE(fromJson == *inlet.savedSceneFollow());

    // Renaming keeps the values, as they go by id
    f.submit<RenameScene>(f.id("Verse"), QStringLiteral("Couplet"));
    REQUIRE(inlet.sceneFollow()->isFor(path, *f.interval.scenes()));
    f.undo();

    // Elsewhere: by name, and what has no equivalent has no value
    Process::SceneSettings other;
    other.add(QStringLiteral("Chorus"));
    other.add(QStringLiteral("Bridge"));
    const auto matched = Process::matchFollow(
        *inlet.sceneFollow(), score::IDocument::unsafe_path(*proc), other);
    REQUIRE(matched.values.size() == 1);
    REQUIRE(matched.values.at(other.scenes[0].id) == ossia::value{0.75f});

    // At the same place in another document, where the scenes have other ids
    Process::SceneSettings again;
    again.lastId = 10;
    again.add(QStringLiteral("Chorus"));
    const auto there = Process::matchFollow(*inlet.sceneFollow(), path, again);
    REQUIRE(there.values.size() == 1);
    REQUIRE(there.values.at(again.scenes[0].id) == ossia::value{0.75f});

    // Turned off, it is kept
    auto off = *inlet.sceneFollow();
    off.enabled = false;
    disp.submit(new Process::SetSceneFollow{inlet, off});
    REQUIRE(!inlet.sceneFollow());
    REQUIRE(inlet.savedSceneFollow());
    REQUIRE(!Process::matchFollow(off, score::IDocument::unsafe_path(*proc), other).enabled);
    f.undo();
    REQUIRE(inlet.sceneFollow());
  });
}

TEST_CASE("a table is filled by name, else in order", "[unit][scenes][follow]")
{
  Process::ComboBox patterns{
      {{QStringLiteral("Intro"), 0}, {QStringLiteral("Verse"), 1}, {QStringLiteral("Break"), 2}},
      ossia::value{0},
      QStringLiteral("Pattern"),
      Id<Process::Port>{1},
      nullptr};
  Process::SceneSettings named, others;
  for(auto n : {"Break", "Solo", "verse"})
    named.add(QString::fromLatin1(n));
  for(auto n : {"A", "B", "C", "D"})
    others.add(QString::fromLatin1(n));

  const auto a = Process::makeFollow(patterns, {}, named);
  REQUIRE(a.values.size() == 2);
  REQUIRE(a.values.at(named.scenes[0].id) == ossia::value{2});
  REQUIRE(a.values.at(named.scenes[2].id) == ossia::value{1});
  const auto b = Process::makeFollow(patterns, {}, others);
  for(int i = 0; i < 4; i++)
    REQUIRE(b.values.at(others.scenes[i].id) == ossia::value{std::min(i, 2)});
}

TEST_CASE("a score from before the scenes keeps its ports and cables", "[unit][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QFile file{QStringLiteral(SCORE_SOURCE_DIR "/docs/main-page.score")};
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto content = file.readAll();
    REQUIRE(!content.contains("SceneFollow"));

    auto doc = ctx.docManager.loadFile(ctx, file.fileName());
    REQUIRE(doc);
    auto& root = base_interval(*doc);
    const auto cables = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc)
                            .cables.size();
    const auto inlets = root.findChildren<Process::Inlet*>();
    REQUIRE(!inlets.empty());
    for(auto inlet : inlets)
      REQUIRE(!inlet->savedSceneFollow());
    REQUIRE(!root.scenes());

    // Saved again, nothing of the scenes is in it
    const auto json = toJson(root);
    REQUIRE(!json.contains("SceneFollow"));
    REQUIRE(!json.contains("\"Scenes\""));
    // The cables of its Faust effect go with it in a build without Faust
    const auto faust = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd"));
    if(ctx.interfaces<Process::ProcessFactoryList>().get(faust))
      REQUIRE(cables == readJson(content)["Document"]["Cables"].GetArray().Size());
  });
}

TEST_CASE("A number comes before its name, or is alone", "[scenes][text]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    using Process::NumberedLabel;
    CHECK(Process::numberedText(3, "Verse") == "3 - Verse");
    CHECK(Process::numberedText(3, {}) == "3");

    const NumberedLabel whole{12, "Interlude"};
    CHECK(whole.number == "12");
    CHECK(whole.name == "Interlude");
    CHECK(whole.width > NumberedLabel::nameLeft(12));
    CHECK(NumberedLabel{12, "Interlude", whole.width} == whole);
    const NumberedLabel less{12, "Interlude", whole.width - 1.};
    CHECK(less.name.startsWith("Inter"));
    CHECK(less.name.endsWith(u'\u2026'));
    CHECK(less.width <= whole.width - 1.);
    for(double room = 0.; room < whole.width; room++)
    {
      const NumberedLabel l{12, "Interlude", room};
      CAPTURE(room, l.width, l.name.toStdString());
      CHECK(l.number == "12");
      CHECK((l.name.isEmpty() || l.width <= room));
      CHECK(l.name.size() != 1);
    }
    const NumberedLabel alone{12, {}};
    CHECK(alone.name.isEmpty());
    CHECK(alone.width == NumberedLabel::numberWidth(12));

    // On what is lit, the number is as the name
    {
      const auto& style = Process::GridStyle::instance();
      const auto draw = [&](const QColor& ground, const QColor& color) {
        QImage img{100, 20, QImage::Format_RGB32};
        img.fill(ground);
        QPainter p{&img};
        whole.paint(p, {4., 0., 90., 20.}, ground, color, style.buttonText(true));
        return img;
      };
      CHECK(draw(style.on, Qt::red) == draw(style.on, Qt::yellow));
      CHECK(draw(style.cell[0], Qt::red) != draw(style.cell[0], Qt::yellow));
    }

    // Each has its color, at any scale and place
    for(const double scale : {1., 2., 1.5})
      for(const auto align : {Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight})
      {
        QImage img{QSize(int(100 * scale), int(20 * scale)), QImage::Format_RGB32};
        img.setDevicePixelRatio(scale);
        img.fill(Qt::black);
        QPainter p{&img};
        whole.paint(p, {4., 0., 90., 20.}, Qt::black, Qt::red, Qt::green, align);
        p.end();
        int number_end = -1, name_start = 1000, name_end = -1;
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
          {
            const QColor c = img.pixelColor(x, y);
            if(c.red() > 100 && c.green() < c.red())
              number_end = std::max(number_end, x);
            if(c.green() > 100 && c.red() < 60)
            {
              name_start = std::min(name_start, x);
              name_end = std::max(name_end, x);
            }
          }
        CAPTURE(scale, int(align), number_end, name_start, name_end);
        CHECK(number_end > 0);
        CHECK(name_start > number_end);
        const double from = align == Qt::AlignLeft ? 4.
                            : align == Qt::AlignRight
                                ? 94. - whole.width
                                : 4. + std::round((90. - whole.width) / 2.);
        CHECK(name_end / scale <= from + whole.width);
        CHECK(name_end / scale >= from + whole.width - 3.);
      }
  });
}

TEST_CASE("A scene is shown with the number that launches it", "[scenes]")
{
  Process::SceneSettings scenes;
  const auto verse = scenes.add("Verse").id;
  const auto one = scenes.add("Scene 1").id;
  const auto chorus = scenes.add("Chorus").id;
  CHECK(Process::sceneText(scenes, verse) == "0 - Verse");
  CHECK(Process::sceneText(scenes, one) == "1 - Scene 1");
  CHECK(Process::sceneText(scenes, chorus) == "2 - Chorus");
  CHECK(Process::sceneText(scenes, Id<Process::Scene>{77}).isEmpty());

  // By where it is now, and what is saved stays
  std::swap(scenes.scenes[0], scenes.scenes[1]);
  CHECK(Process::sceneText(scenes, verse) == "1 - Verse");
  CHECK(Process::sceneText(scenes, one) == "0 - Scene 1");
  CHECK(scenes.nameOf(verse) == "Verse");
  for(const auto& s : scenes.scenes)
  {
    const auto text = Process::sceneText(scenes, s.id);
    const auto number = text.section(' ', 0, 0).toInt();
    CHECK(scenes.find(ossia::value{number})->id == s.id);
  }
}

TEST_CASE("A new scene has a letter, and not a number", "[scenes]")
{
  Process::SceneSettings scenes;
  for(int i = 0; i < 28; i++)
    scenes.add({});
  const auto name = [&](int i) { return scenes.scenes[i].name; };
  CHECK(name(0) == "Scene A");
  CHECK(name(1) == "Scene B");
  CHECK(name(25) == "Scene Z");
  CHECK(name(26) == "Scene AA");
  CHECK(name(27) == "Scene AB");
  CHECK(Process::sceneText(1, name(1)) == "1 - Scene B");

  // Those that there are, are left out
  Process::SceneSettings some;
  some.add("Verse");
  some.add("Scene C");
  CHECK(Process::newSceneName(some) == "Scene D");
  some.remove(some.scenes[0].id);
  CHECK(some.add({}).name == "Scene B");
}
