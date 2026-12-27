// Tracks and clips from scripts: making, reading and changing them, each call
// an undo step, or a single one for a macro.

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Scene/SceneList.hpp>
#include <Scenario/Inspector/Scene/ScenesWidget.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioTick.hpp>
#include <Audio/Settings/Model.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QJSEngine>
#include <QListWidget>
#include <QMenu>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Scriptable.hpp>

#include <atomic>
#include <vector>

namespace
{
struct Script
{
  score::Document* doc{};
  QJSEngine engine;
  JS::EditJsContext* api = new JS::EditJsContext;

  explicit Script(score::Document* d)
      : doc{d}
  {
    engine.globalObject().setProperty("Score", engine.newQObject(api));
    engine.globalObject().setProperty("dir", dir.path());
    run("var root = Score.rootInterval();");
  }

  QVariant run(const QString& code)
  {
    const auto res = engine.evaluate(code);
    INFO(code.toStdString() << " -> " << res.toString().toStdString());
    CHECK(!res.isError());
    return res.toVariant();
  }
  //! The one that is next to the first scenario
  Process::ProcessModel* process()
  {
    for(auto& p : score::test::base_interval(*doc).processes)
      if(!qobject_cast<Scenario::ProcessModel*>(&p))
      {
        QJSEngine::setObjectOwnership(&p, QJSEngine::CppOwnership);
        return &p;
      }
    FAIL("no process");
    return nullptr;
  }
  bool throws(const QString& code) { return engine.evaluate(code).isError(); }
  //! It throws, says why, and leaves the document and its undo stack alone.
  void refuses(const QString& code, const QString& message)
  {
    const auto before = score::test::save_as_json(*doc);
    const int index = doc->commandStack().currentIndex();
    const auto res = engine.evaluate(code);
    INFO(code.toStdString() << " -> " << res.toString().toStdString());
    CHECK(res.isError());
    CHECK(res.toString().contains(message));
    CHECK(doc->commandStack().currentIndex() == index);
    const bool same = score::test::save_as_json(*doc) == before;
    CHECK(same);
  }

  QTemporaryDir dir;
};
}

TEST_CASE("A clip does not move into what it holds", "[js][clips]")
{
  const bool handles = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    if(handles)
      js.run("Score.handles = true;");
    js.run(R"JS(
var t = Score.createTrack(root);
var c = Score.createClip(t, 0, 1000);
var child = Score.createTrack(Score.content(c));
var inner = Score.createClip(child, 0, 500);
var deep = Score.createTrack(Score.content(inner));
)JS");
    const auto before = score::test::save_as_json(*doc);
    js.refuses("Score.moveClip(c, child, 0)", "moveClip");
    js.refuses("Score.moveClip(c, deep, 0)", "moveClip");

    js.run("Score.moveClip(inner, t, 2000);");
    CHECK(js.run("Score.clips(t).length").toInt() == 2);
    doc->commandStack().undo();
    const bool same = score::test::save_as_json(*doc) == before;
    CHECK(same);
  });
}

TEST_CASE("Scripts give conditions to clips", "[js][clips][condition]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run(R"JS(
Score.handles = true;
var c = Score.content(Score.createClip(Score.createTrack(root), 0, 1000));
)JS");
    Clips::Track::Model* track{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto t = qobject_cast<Clips::Track::Model*>(&p))
        track = t;
    REQUIRE(track);
    auto& clip = track->clips.begin()->clip();
    const auto index = doc->commandStack().currentIndex();
    js.run("Score.enableCondition(c.startState); Score.enableCondition(c.endEvent);");
    CHECK(clip.startEvent().condition() == State::defaultTrueExpression());
    CHECK(clip.endEvent().condition() == State::defaultTrueExpression());
    js.run("Score.setExpression(c.startState, '{ %a:/b% > 0.5 }');");
    CHECK(clip.startEvent().condition() != State::defaultTrueExpression());
    CHECK(js.run("Score.expression(c.startEvent)").toString().contains("a:/b"));
    js.run("Score.disableCondition(c.endEvent);");
    CHECK(!clip.endEvent().active());
    CHECK(doc->commandStack().currentIndex() == index + 4);
  });
}

TEST_CASE("Scripts give triggers to clips", "[js][clips][trigger]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run(R"JS(
Score.handles = true;
var c = Score.content(Score.createClip(Score.createTrack(root), 0, 1000));
)JS");
    Clips::Track::Model* track{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto t = qobject_cast<Clips::Track::Model*>(&p))
        track = t;
    REQUIRE(track);
    auto& clip = track->clips.begin()->clip();
    const auto before = score::test::save_as_json(*doc);
    js.run("Score.enableTrigger(c.startState); Score.enableTrigger(c);");
    CHECK(clip.startTimeSync().active());
    CHECK(clip.endTimeSync().active());
    CHECK(!clip.content().duration.isRigid());
    CHECK(js.run("c.endSync.trigger").toBool());
    js.run("Score.setExpression(c.startSync, '{ %a:/b% > 0.5 }');");
    CHECK(js.run("Score.expression(c.startSync)").toString().contains("a:/b"));
    CHECK(js.run("Score.trigger(c.endSync)").toString() == "dropped");
    js.run("Score.disableTrigger(c.endEvent);");
    CHECK(!clip.endTimeSync().active());
    CHECK(clip.content().duration.isRigid());
    for(int i = 0; i < 4; i++)
      doc->commandStack().undo();
    const bool same = score::test::save_as_json(*doc) == before;
    CHECK(same);
  });
}

TEST_CASE("Scripts make and edit clips", "[js][clips]")
{
  const bool handles = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    if(handles)
      js.run("Score.handles = true;");
    auto& stack = doc->commandStack();

    js.run("var t = Score.createTrack(root); var u = Score.createTrack(root);");
    std::vector<Clips::Track::Model*> tracks;
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto t = qobject_cast<Clips::Track::Model*>(&p))
        tracks.push_back(t);
    REQUIRE(tracks.size() == 2);
    auto& t = *tracks[0];
    auto& u = *tracks[1];

    js.run("var c = Score.createClip(t, 1000, '2s');");
    REQUIRE(t.clips.size() == 1);
    auto& c = *t.clips.begin();
    CHECK(c.start() == TimeVal::fromMsecs(1000));
    CHECK(c.clip().settings().length == TimeVal::fromMsecs(2000));

    const auto index = stack.currentIndex();
    const auto before = score::test::save_as_json(*doc);
    js.run("Score.set(c, {contentStart: -250, fadeIn: '100ms', volume: 0.5, "
           "end: 'loop', layer: 2, muted: true});");
    CHECK(stack.currentIndex() == index + 1);
    CHECK(c.clip().settings().contentStart == TimeVal::fromMsecs(-250));
    CHECK(c.clip().settings().end == Clips::EndMode::Loop);
    CHECK(c.muted());
    CHECK(js.run("Score.settings(c).volume").toDouble() == 0.5);
    CHECK(js.run("Score.settings(c).end").toString() == "loop");
    CHECK(js.run("Score.settings(c).layer").toInt() == 2);
    // Nothing changes: no step
    js.run("Score.set(c, {volume: 0.5});");
    CHECK(stack.currentIndex() == index + 1);
    js.run("Score.set(c, {fadeIn: 100, fadeInBefore: 50});");
    CHECK(c.clip().settings().fadeInBefore == TimeVal::fromMsecs(50));
    CHECK(js.run("Score.settings(c).fadeInBefore").toDouble() == 50.);
    js.run("Score.set(c, Score.settings(c));");
    CHECK(stack.currentIndex() == index + 2);
    js.run("Score.set(c, {fadeIn: 100});");
    CHECK(c.clip().settings().fadeInBefore == TimeVal::zero());
    stack.undo();
    stack.undo();
    // What loops
    js.run("Score.set(c, {loopStart: 500, loopLength: '750ms'});");
    CHECK(c.clip().settings().loopStart == TimeVal::fromMsecs(500));
    CHECK(c.clip().settings().loopLength == TimeVal::fromMsecs(750));
    CHECK(js.run("Score.settings(c).loopStart").toDouble() == 500.);
    CHECK(js.run("Score.settings(c).loopLength").toDouble() == 750.);
    js.run("Score.set(c, Score.settings(c));");
    CHECK(stack.currentIndex() == index + 2);
    js.run("Score.set(c, {loopLength: null});");
    CHECK(!c.clip().settings().hasLoop());
    CHECK(js.run("Score.settings(c).loopLength").toDouble() == 2000.);
    js.run("Score.set(c, {contentStart: 200, length: 300, end: 'stop'});");
    js.run("Score.set(c, {end: 'loop'});");
    CHECK(js.run("Score.settings(c).loopStart").toDouble() == 200.);
    CHECK(js.run("Score.settings(c).loopLength").toDouble() == 300.);
    CHECK(js.throws("Score.set(c, {loopLength: 'long'})"));
    for(int i = 0; i < 4; i++)
      stack.undo();
    CHECK(stack.currentIndex() == index + 1);
    CHECK(js.throws("Score.set(c, {end: 'never'})"));
    CHECK(js.throws("Score.set(c, {start: 'soon'})"));
    CHECK(js.throws("Score.createClip(root, 0, 100)"));
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == before);

    js.run("Score.createProcess(Score.content(c), 'Automation (float)', '');");
    CHECK(score::test::played_by(c.content()).size() == 1);

    js.run("var d = Score.splitClip(c, 2000);");
    CHECK(t.clips.size() == 2);
    CHECK(c.end() == TimeVal::fromMsecs(2000));
    CHECK(js.run("Score.settings(d).contentStart").toDouble() == 1000.);
    CHECK(js.run("Score.splitClip(c, 100) === null").toBool());

    js.run("d = Score.moveClip(d, u, '5s');");
    CHECK(t.clips.size() == 1);
    REQUIRE(u.clips.size() == 1);
    CHECK(u.clips.begin()->start() == TimeVal::fromMsecs(5000));
    CHECK(score::test::played_by(u.clips.begin()->content()).size() == 1);
    CHECK(js.run("Score.duplicateClips([d]).length").toInt() == 1);
    CHECK(js.run("Score.clips(u).length").toInt() == 2);
    CHECK(js.throws("Score.duplicateClips([c, d])"));

    js.run("Score.remove(d);");
    CHECK(u.clips.size() == 1);
    js.run("Score.set(t, {armed: true});");
    CHECK(t.armed());

    // Several edits in a step
    const auto json = score::test::save_as_json(*doc);
    const auto i = stack.currentIndex();
    js.run("Score.startMacro(); var e = Score.createClip(t, 1500, 1000);"
           "Score.crossfadeClips([c, e]); Score.trimBelowClips([e]); Score.endMacro();");
    CHECK(stack.currentIndex() == i + 1);
    CHECK(t.clips.size() == 2);
    CHECK(c.end() == TimeVal::fromMsecs(1500));
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == json);

    score::test::write_ramp_wav(js.dir.filePath("a.wav"), 48000, 24000);
    js.run("var f = Score.addFile(u, 0, dir + '/a.wav');");
    CHECK(js.run("f.length").toInt() == 1);
    CHECK(js.run("Score.settings(f[0]).length").toDouble() == 500.);
    CHECK(js.throws("Score.addFile(u, 0, dir + '/none.wav')"));

    if(handles)
    {
      CHECK(js.run("t.type + c.type").toString() == "TrackClip");
      CHECK(js.run("c.date").toDouble() == 1000.);
    }
  });
}

TEST_CASE("Scripts make, edit and play launchers", "[js][clips][launcher]")
{
  const bool handles = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    if(handles)
      js.run("Score.handles = true;");
    auto& stack = doc->commandStack();

    js.run("var l = Score.createLauncher(root);");
    Clips::Launcher::Model* launcher{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto found = qobject_cast<Clips::Launcher::Model*>(&p))
        launcher = found;
    REQUIRE(launcher);
    auto& l = *launcher;
    CHECK(js.throws("Score.createClip(l, 0, 0, '1s')"));
    js.run("Score.addScene(root, 'Verse'); Score.addScene(root, 'Chorus');");
    CHECK(js.run("Score.addLane(l, 'Drums')").toInt() == 0);
    CHECK(js.run("Score.addLane(l, 'Bass')").toInt() == 1);

    js.run("var c = Score.createClip(l, 'Drums', 'Verse', '2s');"
           "var d = Score.createClip(l, 0, 1, 500);");
    REQUIRE(l.clips.size() == 2);
    auto& c = *l.at(l.lanes()[0].id, l.rows()[0].scene);
    CHECK(c.clip().settings().length == TimeVal::fromMsecs(2000));
    CHECK(c.clip().settings().end == Clips::EndMode::Loop);
    CHECK(js.run("Score.settings(d).end").toString() == "loop");
    CHECK(js.run("Score.clips(l).length").toInt() == 2);
    CHECK(js.run("Score.clip(l, 'Bass', 'Verse') === null").toBool());

    const auto index = stack.currentIndex();
    const auto before = score::test::save_as_json(*doc);
    js.run("Score.set(c, {lane: 'Bass', scene: 'Chorus', mode: 'gate',"
           " quantization: '1/4', legato: true, volume: 0.5,"
           " trigger: '{ %keys:/1/on/36% impulse }',"
           " release: '{ %keys:/1/off/36% impulse }',"
           " follow: {action: 'clip', clip: d, loops: 2, chance: 0.5}});");
    CHECK(stack.currentIndex() == index + 1);
    const auto p = c.placement();
    CHECK(p.lane == l.lanes()[1].id);
    CHECK(p.scene == l.rows()[1].scene);
    CHECK(p.launch.mode == Clips::LaunchMode::Gate);
    CHECK(p.launch.quantization == 4.);
    CHECK(p.launch.legato);
    const auto expected = State::parseExpression(QStringLiteral("{ %keys:/1/on/36% impulse }"));
    REQUIRE(expected);
    CHECK(p.launch.trigger.expression == *expected);
    CHECK(js.run("Score.settings(c).trigger").toString() == expected->toString());
    js.run("Score.set(c, {trigger: Score.settings(c).trigger})");
    CHECK(c.launch().trigger.expression == *expected);
    CHECK(p.launch.release.expression
          == State::parseExpression(QStringLiteral("{ %keys:/1/off/36% impulse }")).value());
    js.run("Score.set(c, {trigger: null, release: ''})");
    CHECK(c.launch().release.empty());
    CHECK(c.launch().trigger.empty());
    CHECK(js.run("Score.settings(c).trigger === ''").toBool());
    CHECK(js.throws("Score.set(c, {trigger: '{ nothing >'})"));
    while(stack.currentIndex() > index + 1)
      stack.undo();
    CHECK(c.placement() == p);
    CHECK(p.launch.follow.kind == Clips::FollowKind::Clip);
    CHECK(p.launch.follow.loops == 2);
    CHECK(p.settings.gain == 0.5);
    CHECK(js.run("var s = Score.settings(c);"
                 "s.lane === 1 && s.scene === 'Chorus' && s.mode === 'gate'"
                 " && s.quantization === 4 && s.follow.action === 'clip'"
                 " && s.follow.chance === 0.5 && s.length === 2000").toBool());
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == before);
    CHECK(js.throws("Score.set(c, {mode: 'nothing'})"));
    CHECK(js.throws("Score.set(c, {lane: 'Nowhere'})"));
    CHECK(score::test::save_as_json(*doc) == before);

    js.run("Score.setLane(l, 'Bass', {name: 'Low', volume: 0.25, ignoresScenes: true})");
    CHECK(l.lanes()[1].name == "Low");
    CHECK(l.lanes()[1].gain == 0.25);
    js.run("Score.setLane(l, 1, {volume: 4})");
    CHECK(l.lanes()[1].gain == 1.);
    stack.undo();
    CHECK(js.run("Score.lanes(l)[1].ignoresScenes").toBool());

    CHECK(js.run("Score.settings(l).firstNote").toInt() == 36);
    const auto before_note = stack.currentIndex();
    js.run("Score.set(l, {firstNote: 60})");
    CHECK(l.firstNote() == 60);
    CHECK(js.run("Score.settings(l).firstNote").toInt() == 60);
    CHECK(stack.currentIndex() == before_note + 1);
    stack.undo();
    CHECK(l.firstNote() == 36);
    CHECK(js.throws("Score.set(l, {firstNote: 128})"));
    CHECK(js.throws("Score.set(l, {firstNote: -1})"));

    // The outlets are listed by lane, whenever they were made.
    js.run("var o = Score.addPort(l, false, 'audio', '');"
           "Score.addPort(l, false, 'audio', '');"
           "var m = Score.addPort(l, false, 'midi', 'Notes');");
    CHECK(js.run("m.name").toString() == "Notes");
    CHECK(js.run("Score.lanes(l).map(x => x.outlets.map(y => y.name).join()).join(';')")
              .toString()
          == "Drums,Notes;Low");
    CHECK(js.run("Score.path(Score.lanes(l)[0].outlets[0]) === Score.path(o)")
              .toBool());
    js.run("Score.addPort(l, true, 'audio', 'Drums Key')");
    CHECK(js.run("Score.lanes(l).map(x => x.inlets.map(y => y.name).join()).join(';')")
              .toString()
          == "Drums Key;");
    stack.undo();
    js.run("Score.addPort(l, false, 'value', 'Level')");
    CHECK(js.run("Score.lanes(l).map(x => x.outlets.map(y => y.name).join()).join(';')")
              .toString()
          == "Drums,Notes,Drums Level;Low");
    stack.undo();
    js.run("Score.removeLane(l, 'Low')");
    CHECK(l.lanes().size() == 1);

    // Its content is an interval, as any other
    js.run("Score.createProcess(Score.content(c), 'Automation (float)', '')");
    CHECK(score::test::played_by(c.content()).size() == 1);

    std::vector<Clips::Launcher::Request> asked;
    QObject listener;
    QObject::connect(
        &l, &Clips::Launcher::Model::requested, &listener,
        [&](const Clips::Launcher::Request& r) { asked.push_back(r); });
    l.setExecuting(true);
    js.run("Score.launch(c); Score.release(c);"
           "Score.launch(d, {quantization: 'bar'}); Score.stop(l);");
    l.setExecuting(false);
    REQUIRE(asked.size() == 4);
    CHECK(asked[0].clip == c.id());
    CHECK(asked[0].kind == Clips::Launcher::Request::Press);
    CHECK(asked[1].kind == Clips::Launcher::Request::Release);
    CHECK(asked[2].quantization == 1.);
    CHECK(asked[3].kind == Clips::Launcher::Request::StopAll);
    CHECK(js.run("Score.status(l)[0].playing === null").toBool());

    js.run("Score.remove(d)");
    CHECK(l.clips.size() == 1);
  });
}

TEST_CASE("Settings of clips that are written back change nothing", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    auto& stack = doc->commandStack();
    js.run("var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
           "for(const n of ['Verse', 'Verse', 'Gone', 'Gone']) Score.addScene(root, n);"
           "var c = [0, 1, 2, 3].map(i => Score.createClip(l, 0, i, 1234.5678 + i));"
           "Score.removeScene(root, 3); Score.removeScene(root, 2);"
           "var t = Score.createTrack(root);"
           "for(let i = 1; i < 20; i++) c.push(Score.createClip(t, i * 44.1, 40));");
    REQUIRE(js.run("Score.scenes(root).length").toInt() == 2);
    REQUIRE(js.run("Score.clips(l).length").toInt() == 4);

    const auto index = stack.currentIndex();
    const auto before = score::test::save_as_json(*doc);
    js.run("for(const x of c) Score.set(x, Score.settings(x));");
    CHECK(stack.currentIndex() == index);
    CHECK(score::test::save_as_json(*doc) == before);

    js.run("for(const x of c)"
           "{ const s = Score.settings(x); s.volume = 0.5; Score.set(x, s); }");
    CHECK(js.run("Score.clips(l).length").toInt() == 4);
    CHECK(js.run("c.every(x => Score.settings(x).volume === 0.5)").toBool());

    // Where it goes, the clip that is there makes room
    js.run("Score.set(c[3], {scene: 0})");
    CHECK(js.run("Score.clips(l).length").toInt() == 3);
  });
}

TEST_CASE("A clip of a document that is not shown does not start another one", "[js][clips][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run(
        "var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
        "Score.addScene(root, 'A'); var c = Score.createClip(l, 0, 0, 1000); l;");
    auto& l = *qobject_cast<Clips::Launcher::Model*>(js.process());
    const auto id = l.clips.begin()->id();
    auto other = score::test::new_document(ctx);
    REQUIRE(other);
    ctx.docManager.setCurrentDocument(ctx, other);

    Clips::Launcher::launch(l, {.clip = id});
    Clips::Launcher::launchScene(l, l.rows()[0].scene);
    CHECK(js.throws("Score.launch(c)"));
    CHECK(l.takePending().empty());
    score::test::spin(100);
    CHECK(!other->context().plugin<Execution::DocumentPlugin>().isPlaying());
  });
}

TEST_CASE("Options that cannot be read are refused", "[js][clips][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    auto& stack = doc->commandStack();
    js.run(
        "var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
        "Score.addScene(root, 'Verse');"
        "var c = Score.createClip(l, 0, 0, 1000);"
        "var t = Score.createTrack(root); var d = Score.createClip(t, 1000, 1000);");
    Clips::Launcher::Model* launcher{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto found = qobject_cast<Clips::Launcher::Model*>(&p))
        launcher = found;
    REQUIRE(launcher);
    int asked = 0;
    std::optional<double> rate;
    QObject listener;
    QObject::connect(
        launcher, &Clips::Launcher::Model::requested, &listener,
        [&](const Clips::Launcher::Request& r) {
      asked++;
      rate = r.quantization;
    });
    launcher->setExecuting(true);

    const auto index = stack.currentIndex();
    // Not because the scenes do not play
    js.refuses("Score.launchScene(root, 0, {quantise: 'bar'})", "quantise");
    js.refuses("Score.launchScene(root, 0, {quantize: 'soon'})", "quantiz");
    for(const char* wrong :
        {"Score.launch(c, {quantise: 'bar'})",
         "Score.launch(c, {quantize: 'soon'})",
         "Score.launch(c, {quantize: -1})",
         "Score.launch(c, {quantize: NaN})",
         "Score.launch(c, 'bar')",
         "Score.stop(c, {quantization: '1/0'})",
         "Score.launch(root, {quantise: 'bar'})",
         "Score.launch(root, {quantize: -1})",
         "Score.stop(root, {when: 1})",
         "Score.setQuantization(root, -1)",
         "Score.set(root, {sceneQuantization: 'soon'})",
         "Score.setScene(root, 0, {quantization: 'soon'})",
         "Score.setScene(root, 'Nowhere', {quantization: 'bar'})",
         "Score.setScene(root, 0, {lateTolerance: -5})",
         "Score.setScene(root, 0, {lateTolerance: 'abc'})",
         "Score.set(c, {lenght: 100})",
         "Score.set(c, {start: 100})",
         "Score.set(c, {length: -100})",
         "Score.set(c, {fadeIn: -1})",
         "Score.set(c, {lateTolerance: 'abc'})",
         "Score.set(c, {lateTolerance: -5})",
         "Score.set(c, {legato: 'no'})",
         "Score.set(c, {volume: '1'})",
         "Score.set(c, {follow: {actoin: 'stop'}})",
         "Score.set(c, {follow: {loops: 'two'}})",
         "Score.set(c, {follow: {chance: 2}})",
         "Score.set(d, {mute: true})",
         "Score.set(d, {muted: 'no'})",
         "Score.set(d, {start: -5000})",
         "Score.set(d, {layer: 'a'})",
         "Score.set(d, {scene: 0})",
         "Score.setLane(l, 0, {gain: 1})",
         "Score.setLane(l, 0, {ignoresScenes: 1})",
         "Score.createBox(root, '1s', '1s', 0.5, {triger: true})",
         "Score.observe(root, 'name', () => {}, {first: true})"})
    {
      INFO(wrong);
      CHECK(js.throws(wrong));
    }
    CHECK(stack.currentIndex() == index);
    CHECK(asked == 0);

    for(const char* key : {"quantize", "quantization"})
    {
      rate.reset();
      js.run(
          QStringLiteral("Score.launch(c, {%1: '2 bars'})").arg(QLatin1String(key)));
      CHECK(rate == 0.5);
      js.run(QStringLiteral("Score.set(c, {%1: null})")
                 .arg(QLatin1String(key)));
      js.run(QStringLiteral("Score.set(c, {%1: '3/4'})")
                 .arg(QLatin1String(key)));
      CHECK(js.run("Score.settings(c).quantization").toDouble() == 4. / 3.);
    }
    launcher->setExecuting(false);
    for(const auto& [text, expected] :
        {std::pair{"'now'", 0.},
         {"' Bar '", 1.},
         {"'1 bar'", 1.},
         {"'4bars'", 0.25},
         {"'0.5 bars'", 2.},
         {"'1 / 8'", 8.},
         {"'4'", 4.},
         {"0.25", 0.25}})
    {
      INFO(text);
      js.run(QStringLiteral("Score.set(c, {quantize: %1})")
                 .arg(QLatin1String(text)));
      CHECK(js.run("Score.settings(c).quantization").toDouble() == expected);
    }
    js.run("Score.set(c, {lateTolerance: '0.1s'})");
    CHECK(js.run("Score.settings(c).lateTolerance").toInt() == 100);
    js.run("Score.setLane(l, 0, Score.lanes(l)[0])");
  });
}

TEST_CASE("Only a launcher that has somewhere to write records", "[js][clips][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var l = Score.createLauncher(root);"
           "var nodal = Score.createProcess(root, 'Nodal', '');"
           "var hosted = Score.createProcess(nodal, 'Clip launcher', '');");
    auto hosted
        = qobject_cast<Clips::Launcher::Model*>(js.engine.evaluate("hosted").toQObject());
    auto l = qobject_cast<Clips::Launcher::Model*>(js.engine.evaluate("l").toQObject());
    REQUIRE(hosted);
    REQUIRE(l);

    js.refuses("Score.set(hosted, {recording: true})", "in an interval");
    CHECK(!hosted->recording());
    js.run("Score.set(hosted, {recording: false})");
    hosted->setRecording(true);
    CHECK(!hosted->recording());

    js.run("Score.set(l, {recording: true})");
    CHECK(l->recording());
    js.run("Score.set(l, {recording: false})");
    CHECK(!l->recording());
  });
}

TEST_CASE("Messages that are written back stay muted, and change nothing", "[js][messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto first = score::test::new_document(ctx);
    REQUIRE(first);
    Script{first}.run(
        "var p = Score.createProcess(root, 'Messages', '');"
        "Score.addMessages(p, [{address: 'dev:/a', value: 0.5, date: 100},"
        "  {address: 'dev:/b', value: 'x', date: 200, event: true}]);");
    auto json = score::test::save_as_json(*first);
    const QByteArray kind = "\"Kind\":\"Event\"";
    REQUIRE(json.count(kind) == 1);
    json.replace(kind, "\"Kind\":\"Event\",\"Muted\":true");
    auto doc = ctx.docManager.loadDocument(
        ctx, QStringLiteral("muted"), json, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(doc);
    Script js{doc};
    js.engine.globalObject().setProperty("p", js.engine.newQObject(js.process()));
    const QByteArray muted = "\"Muted\":true";
    REQUIRE(score::test::save_as_json(*doc).count(muted) == 1);

    const auto before = score::test::save_as_json(*doc);
    js.run("Score.setMessages(p, Score.messages(p));");
    CHECK(doc->commandStack().currentIndex() == 0);
    js.run(
        "Score.setMessages(p, Score.messages(p).map("
        "  m => Object.assign({}, m, {date: m.date + 10})));");
    CHECK(score::test::save_as_json(*doc).count(muted) == 1);
    CHECK(js.run("Score.messages(p)[1].date").toDouble() == 210.);
    REQUIRE(doc->commandStack().currentIndex() == 1);
    doc->commandStack().undo();
    const bool same = score::test::save_as_json(*doc) == before;
    CHECK(same);
  });
}

TEST_CASE("Numbers that are no index name nothing", "[js][clips][launcher][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run(
        "var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
        "Score.addScene(root, 'A'); Score.addScene(root, 'B');"
        "var c = Score.createClip(l, 0, 0, 1000);"
        "var t = Score.createTrack(root); var d = Score.createClip(t, 0, 1000);"
        "var s = Score.createProcess(root, 'Effect sequencer', '');"
        "Score.addLane(s); Score.addLane(s);");
    for(const char* index :
        {"NaN", "Infinity", "-Infinity", "0.5", "-0.25", "1e300", "4294967296", "-1",
         "100"})
    {
      const auto i = QString::fromLatin1(index);
      js.refuses(QStringLiteral("Score.removeLane(l, %1)").arg(i), "lane");
      js.refuses(
          QStringLiteral("Score.setLane(l, %1, {name: 'x'})").arg(i), "lane");
      js.refuses(
          QStringLiteral("Score.createClip(l, %1, 0, 500)").arg(i),
          "createClip");
      js.refuses(
          QStringLiteral("Score.createClip(l, 0, %1, 500)").arg(i),
          "createClip");
      js.refuses(QStringLiteral("Score.set(c, {lane: %1})").arg(i), "lane");
      js.refuses(QStringLiteral("Score.set(c, {scene: %1})").arg(i), "scene");
      js.refuses(QStringLiteral("Score.removeScene(root, %1)").arg(i), "scene");
      js.refuses(QStringLiteral("Score.setScene(root, %1, {name: 'x'})").arg(i), "scene");
      js.refuses(QStringLiteral("Score.moveScene(root, %1, 0)").arg(i), "scene");
      js.refuses(QStringLiteral("Score.moveScene(root, 1, %1)").arg(i), "moveScene");
      js.refuses(QStringLiteral("Score.launchScene(root, %1)").arg(i), "no such scene");
      js.refuses(QStringLiteral("Score.removeLane(s, %1)").arg(i), "lane");
    }
    for(const char* layer : {"0.5", "1e300", "4294967296"})
      js.refuses(
          QStringLiteral("Score.set(d, {layer: %1})").arg(QLatin1String(layer)),
          "layer");
    js.run("Score.set(c, {lane: 0, scene: 1}); Score.setScene(root, 1, {name: 'C'});"
           "Score.removeLane(s, 0); Score.removeLane(l, 0);");
  });
}

TEST_CASE("The address of an old score stays as it was when a script sets it on", "[js][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto first = score::test::new_document(ctx);
    REQUIRE(first);
    Script{first}.run(
        "var p = Score.createProcess(root, 'Smooth', '');"
        "Score.setAddress(Score.port(p, 'Amount'), 'dev:/a');");
    auto json = score::test::save_as_json(*first);
    const QByteArray key = "\"AddressEnabled\":true,";
    REQUIRE(json.count(key) == 1);
    json.replace(key, "");
    auto doc = ctx.docManager.loadDocument(
        ctx, QStringLiteral("old"), json, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(doc);
    Script js{doc};
    js.engine.globalObject().setProperty("p", js.engine.newQObject(js.process()));
    js.run("var i = Score.port(p, 'Amount');");
    auto inlet = qobject_cast<Process::Inlet*>(js.engine.evaluate("i").toQObject());
    REQUIRE(inlet);
    REQUIRE(inlet->addressUse() == Process::AddressUse::WhenIdle);

    js.run("Score.setAddressEnabled(i, Score.addressEnabled(i));");
    CHECK(doc->commandStack().currentIndex() == 0);
    CHECK(inlet->addressUse() == Process::AddressUse::WhenIdle);
    CHECK(!score::test::save_as_json(*doc).contains("AddressEnabled"));

    js.run("Score.setAddressEnabled(i, false);");
    CHECK(inlet->addressUse() == Process::AddressUse::Off);
    js.run("Score.setAddressEnabled(i, true);");
    CHECK(inlet->addressUse() == Process::AddressUse::On);
    CHECK(doc->commandStack().currentIndex() == 2);
    doc->commandStack().undo();
    doc->commandStack().undo();
    CHECK(inlet->addressUse() == Process::AddressUse::WhenIdle);
  });
}

TEST_CASE("The messages of a scene are all read, or none is changed", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A');"
           "Score.setScene(root, 0, {messages: [{address: 'dev:/cue', value: 1}]});");
    REQUIRE(js.run("Score.scenes(root)[0].messages.length").toInt() == 1);

    const std::pair<const char*, int> lists[]{
        {"[{address: 'dev:/cue', val: 3}]", 0},
        {"[{address: 'dev:/cue', value: undefined}]", 0},
        {"[{address: 'dev:/cue', value: 3}, {address: 'dev:/b', val: 3}]", 1},
        {"[{address: 'dev:/cue', value: 3}, {adress: 'dev:/b', value: 3}]", 1},
        {"[{address: 'dev:/cue', value: 3}, {address: 'dev:/b', value: 3}, 4]", 2},
        {"[{address: 'not an address', value: 3}]", 0},
        {"[null]", 0}};
    for(const bool strict : {false, true})
      for(const auto& [list, index] : lists)
      {
        js.run(QStringLiteral("Score.strict = %1").arg(strict ? "true" : "false"));
        js.refuses(
            QStringLiteral("Score.setScene(root, 0, {messages: %1})").arg(QLatin1String(list)),
            QStringLiteral("setScene: messages[%1]").arg(index));
      }

    js.run("Score.setScene(root, 0, {messages: [{address: 'dev:/bang', value: null}]});");
    CHECK(js.run("Score.scenes(root)[0].messages[0].value === null").toBool());
    js.run("Score.setScene(root, 0, {messages: []});");
    CHECK(js.run("Score.scenes(root)[0].messages.length").toInt() == 0);
  });
}

TEST_CASE("Scripts choose the scenes that an interval plays", "[js][scenes][level]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A');"
           "var scenario = Score.createProcess(root, 'Scenario', '');"
           "var box = Score.createBox(scenario, '0s', '2s', 0.3);");
    CHECK(js.run("Score.sceneLevel(box)").toString() == "parent");
    CHECK(js.run("Score.sceneLevel(root)").toString() == "own");
    // To the scenes that it plays
    CHECK(js.run("Score.addScene(box, 'B')").toInt() == 1);
    CHECK(js.run("Score.scenes(root).length").toInt() == 2);
    CHECK(js.run("Score.sceneLevel(box)").toString() == "parent");

    js.run("Score.setSceneLevel(box, 'own'); Score.addScene(box, 'C');");
    CHECK(js.run("Score.scenes(box).map(s => s.name).join()").toString() == "A,B,C");
    CHECK(js.run("Score.scenes(root).length").toInt() == 2);
    js.run("Score.setSceneLevel(box, 'none');");
    CHECK(js.run("Score.scenes(box).length").toInt() == 0);
    CHECK(js.run("Score.sceneLevel(box)").toString() == "none");
    doc->commandStack().undo();
    CHECK(js.run("Score.scenes(box).length").toInt() == 3);
    js.refuses("Score.setSceneLevel(box, 'other')", "parent, own or none");

    js.run("var l = Score.createProcess(root, 'Clip launcher', '');");
    CHECK(js.run("Score.settings(l).followsScenes").toBool());
    js.run("Score.set(l, {followsScenes: false, firstNote: 40});");
    CHECK(!js.run("Score.settings(l).followsScenes").toBool());
    doc->commandStack().undo();
    CHECK(js.run("Score.settings(l).followsScenes").toBool());
    CHECK(js.run("Score.settings(l).firstNote").toInt() == 36);
    js.refuses("Score.set(l, {followsScenes: 'no'})", "followsScenes");
  });
}

TEST_CASE("Scripts set what each scene waits for", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A'); Score.addScene(root, 'B');");
    const auto shown = [&] {
      return js
          .run("Score.scenes(root).map(s => s.quantization + ' ' + s.lateTolerance)"
               ".join()")
          .toString();
    };
    const auto none = shown();
    CHECK(none.count("null") + none.count("undefined") == 4);
    js.run("Score.setScene(root, 'B', {quantization: 'now'});");
    js.run("Score.setScene(root, 'B', {lateTolerance: '0.1s'});");
    js.run("Score.set(root, {sceneQuantization: 'bar'});");
    CHECK(shown().endsWith(",0 100"));
    const auto& s = *score::test::base_interval(*doc).scenes();
    CHECK(s.quantization == 1.);
    CHECK(!s.scenes[0].quantization);
    js.run("Score.setScene(root, 'B', {quantization: null});");
    js.run("Score.setScene(root, 'B', {lateTolerance: null});");
    CHECK(shown() == none);
  });
}

TEST_CASE("Going back to the timeline while stopped ends the hold", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A'); Score.holdScenes(root, true);");
    CHECK(js.run("Score.scenesHeld(root)").toBool());
    js.run("Score.backToTimeline(root)");
    CHECK(!js.run("Score.scenesHeld(root)").toBool());
  });
}

TEST_CASE("Scripts turn the trigger of a scene off and comment it", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A'); Score.addScene(root, 'B');");
    const auto& itv = score::test::base_interval(*doc);
    const auto a = [&]() -> auto& { return itv.scenes()->scenes[0]; };
    js.refuses("Score.setScene(root, 'A', {triggerActive: true})", "no trigger");
    js.refuses("Score.setScene(root, 'C', {triggerActive: true})", "scene");
    js.run("Score.setScene(root, 'A', {trigger: '{ %dev:/foo% > 0.5 }'});");
    CHECK(js.run("Score.scenes(root)[0].triggerActive").toBool());
    js.run("Score.setScene(root, 'A', {triggerActive: false});");
    CHECK_FALSE(js.run("Score.scenes(root)[0].triggerActive").toBool());
    CHECK_FALSE(a().triggerActive);
    CHECK(a().trigger.hasChildren());
    const int index = doc->commandStack().currentIndex();
    js.run("Score.setScene(root, 'A', {triggerActive: false});");
    CHECK(doc->commandStack().currentIndex() == index);
    js.run("Score.setScene(root, 'A', {triggerActive: true});");
    CHECK(a().triggerActive);
    js.run("Score.setScene(root, 'A', {comment: 'slowly'});");
    CHECK(js.run("Score.scenes(root)[0].comment").toString() == "slowly");
    doc->commandStack().undo();
    CHECK(a().comment.isEmpty());
  });
}

TEST_CASE("An inlet that follows the scenes keeps its address", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'A');"
           "var p = Score.createProcess(root, 'Smooth', '');"
           "var i = Score.port(p, 'Amount');"
           "Score.setAddress(i, 'dev:/a'); Score.setAddressEnabled(i, true);"
           "Score.followScene(i, [0.25]);");
    CHECK(js.run("Score.addressEnabled(i)").toBool());
    CHECK(js.run("Score.sceneValues(i).A").toDouble() == 0.25);
    js.run("Score.setAddressEnabled(i, false);");
    CHECK(!js.run("Score.addressEnabled(i)").toBool());
    CHECK(js.run("Score.sceneValues(i).A").toDouble() == 0.25);
  });
}

TEST_CASE("Launchers and new ports give handles to who asks for them", "[js][clips][launcher]")
{
  const bool handles = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    if(handles)
      js.run("Score.handles = true;");
    js.run("var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
           "Score.addScene(root, 'A'); Score.addScene(root, 'B');"
           "var a = Score.createClip(l, 0, 0, 1000);"
           "var b = Score.createClip(l, 0, 1, 1000);"
           "Score.set(a, {follow: {action: 'clip', clip: b}});"
           "var added = Score.addPort(l, false, 'audio', '');");
    for(const char* object :
        {"a", "Score.settings(a).follow.clip", "Score.lanes(l)[0].outlets[0]",
         "added"})
    {
      INFO(object);
      const auto o = js.run(object).value<QObject*>();
      REQUIRE(o);
      CHECK(bool(qobject_cast<JS::Handle*>(o)) == handles);
    }
    if(handles)
    {
      CHECK(js.run("l.type").toString() == "Launcher");
      CHECK(js.run("a.type").toString() == "LauncherClip");
      CHECK(js.run("a.duration").toDouble() == 1000.);
    }
    js.run("Score.setScene(root, 0, {color: 'Warn2'})");
    CHECK(js.run("Score.scenes(root)[0].color").toString() == "Warn2");
    const auto refused = js.run(
        "(() => { try { Score.setScene(root, 0, {color: 'red'}); } catch(e) { return "
        "e.message; }"
        " })()");
    CHECK(refused.toString().contains("Tender1, Tender2"));

    const auto index = doc->commandStack().currentIndex();
    js.run("Score.set(a, Score.settings(a))");
    CHECK(doc->commandStack().currentIndex() == index);
  });
}

TEST_CASE("The handle of an added port follows its name", "[js][clips][launcher]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    auto& stack = doc->commandStack();
    js.run("Score.handles = true;"
           "var l = Score.createLauncher(root); Score.addLane(l, 'Drums');");
    const auto start = stack.currentIndex();
    js.run("var p = Score.addPort(l, false, 'audio', 'Before');");
    const auto name = [&] { return js.run("p.alive ? p.name : ''").toString(); };
    CHECK(name() == "Before");
    js.run("Score.setName(p, 'After')");
    CHECK(name() == "After");
    CHECK(js.run("Score.handle(p.path).name").toString() == "After");

    stack.undo();
    CHECK(name() == "Before");
    while(stack.currentIndex() > start)
      stack.undo();
    CHECK(name() == "");
    while(stack.canRedo())
      stack.redo();
    CHECK(name() == "After");
    js.run("Score.remove(p)");
    CHECK(name() == "");
  });
}

TEST_CASE("Scenes, lanes and pads are edited with the same words", "[js]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    auto& stack = doc->commandStack();
    js.run("Score.addScene(root, 'First');"
           "var launcher = Score.createLauncher(root);"
           "var sequencer = Score.createProcess(root, 'Effect sequencer', '');"
           "var rack = Score.createProcess(root, 'Note rack', '');");
    struct Kind
    {
      const char* list;
      const char* word;
      const char* in;
      const char* settings;
      const char* key;
      const char* wrong;
    };
    const Kind kinds[]{
        {"scenes", "Scene", "root", "comment: 'slow'", "comment", "color: 'red'"},
        {"lanes", "Lane", "launcher", "volume: 0.5", "volume", "ignoresScenes: 1"},
        {"lanes", "Lane", "sequencer", "cut: 'input', volume: 0.5", "volume",
         "cut: 'none'"},
        {"lanes", "Lane", "sequencer", "plays: 'steps', volume: 0.5", "plays",
         "plays: 'never'"},
        {"pads", "Pad", "rack", "note: 40, gate: 'toggle', volume: 0.5", "note",
         "note: 128"}};
    for(const auto& k : kinds)
    {
      INFO(k.in);
      const auto call = [&](const char* verb, const QString& args) {
        return QStringLiteral("Score.%1%2(%3%4)").arg(verb, k.word, k.in, args);
      };
      const auto list = QStringLiteral("Score.%1(%2)").arg(k.list, k.in);
      const auto names = [&] {
        return js.run(list + ".map(x => x.name).slice(-2).join()").toString();
      };
      const auto size = js.run(list + ".length").toInt();
      const auto before = score::test::save_as_json(*doc);
      const auto start = stack.currentIndex();

      CHECK(js.run(call("add", ", 'A'")).toInt() == size);
      CHECK(js.run(call("add", QStringLiteral(", {name: 'B', %1}").arg(k.settings)))
                .toInt()
            == size + 1);
      CHECK(stack.currentIndex() == start + 2);
      CHECK(names() == "A,B");
      const auto of_b = QStringLiteral("%1[%2].%3").arg(list).arg(size + 1).arg(k.key);
      const auto value = js.run(of_b);
      CHECK(value != js.run(QStringLiteral("%1[%2].%3").arg(list).arg(size).arg(k.key)));

      // What is read can be written back, by index or by name
      js.run(call("set", QStringLiteral(", 'B', %1[%2]").arg(list).arg(size + 1)));
      CHECK(stack.currentIndex() == start + 2);
      js.run(call("set", ", 'A', {name: 'C'}"));
      CHECK(stack.currentIndex() == start + 3);
      CHECK(names() == "C,B");
      js.run(call("move", QStringLiteral(", 'B', %1").arg(size)));
      CHECK(names() == "B,C");
      CHECK(js.run(QStringLiteral("%1[%2].%3").arg(list).arg(size).arg(k.key)) == value);
      js.run(call("remove", ", 'C'"));
      CHECK(js.run(list + ".length").toInt() == size + 1);

      // All or nothing
      js.refuses(
          call("add", QStringLiteral(", {name: 'D', %1}").arg(k.wrong)), "Editor.add");
      js.refuses(
          call("set", QStringLiteral(", 'B', {name: 'D', %1}").arg(k.wrong)),
          "Editor.set");
      js.refuses(call("set", ", 'B', {nmae: 'D'}"), "nmae");
      js.refuses(call("set", ", 'nobody', {}"), "nobody");
      js.refuses(call("remove", ", 'nobody'"), "nobody");
      js.refuses(call("move", ", 'B', 9"), "9");

      while(stack.currentIndex() > start)
        stack.undo();
      const bool same = score::test::save_as_json(*doc) == before;
      CHECK(same);
    }

    js.run("Score.addPad(rack, {process: 'Smooth', note: 50});"
           "Score.addPad(rack, {name: 'other', cuts: [0]});"
           "Score.addLane(sequencer, {process: 'Smooth', bypassed: true});");
    CHECK(js.run("Score.pads(rack)[1].cuts[0]").toInt() == 0);
    CHECK(js.run("Score.pads(rack)[0].note").toInt() == 50);
    CHECK(js.run("Score.pads(rack)[0].upTo === null").toBool());
    // Its pads are heard there
    js.refuses("Score.remove(Score.outlet(rack, 0))", "cannot be removed");
    js.run("Score.setPad(rack, 0, {upTo: 60})");
    CHECK(js.run("Score.pads(rack)[0].upTo").toInt() == 60);
    js.run("Score.setPad(rack, 0, {note: 52})");
    CHECK(js.run("Score.pads(rack)[0].upTo").toInt() == 62);
    js.refuses("Score.setPad(rack, 0, {upTo: 40})", "upTo");
    js.run("Score.setPad(rack, 0, {note: 50, upTo: null})");
    CHECK(js.run("Score.pads(rack)[0].upTo === null").toBool());
    CHECK(js.run("Score.lanes(sequencer)[0].bypassed").toBool());
    js.run("Score.createProcess(Score.padContent(rack, 0), 'Smooth', '');"
           "Score.createProcess(Score.laneContent(sequencer, 0), 'Smooth', '');");
    CHECK(js.run("Score.padContent(rack, 'other') === null").toBool());
    js.refuses("Score.addPad(rack, {process: 'no such process'})", "no such process");
    js.refuses("Score.addLane(sequencer, {process: 'no such process'})", "no such");
    js.refuses("Score.pads(sequencer)", "note rack");
    // The gate of the pads that have none
    const auto before = stack.currentIndex();
    CHECK(js.run("Score.settings(rack).gate").toString() == "hold");
    CHECK(js.run("Score.pads(rack)[0].gate === null").toBool());
    js.run("Score.set(rack, {gate: 'toggle'})");
    CHECK(js.run("Score.settings(rack).gate").toString() == "toggle");
    CHECK(stack.currentIndex() == before + 1);
    js.run("Score.set(rack, Score.settings(rack))");
    CHECK(stack.currentIndex() == before + 1);
    stack.undo();
    CHECK(js.run("Score.settings(rack).gate").toString() == "hold");
    js.refuses("Score.set(rack, {gate: 'toggled'})", "hold");
    js.refuses("Score.set(rack, {gate: null})", "hold");
    js.refuses("Score.set(rack, {gates: 'hold'})", "gates");
    js.refuses("Score.release(rack)", "release");
  });
}

TEST_CASE("Scripts name clips", "[js][clips]")
{
  const bool handles = GENERATE(false, true);
  score::test::run_in_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.strict = true;");
    if(handles)
      js.run("Score.handles = true;");
    auto& stack = doc->commandStack();
    js.run("var t = Score.createTrack(root); var c = Score.createClip(t, 1000, '2s');"
           "var l = Score.createLauncher(root); Score.addScene(root, 'Verse');"
           "Score.addLane(l, 'Drums');"
           "var d = Score.createClip(l, 0, 0, '2s');");
    const score::ModelMetadata* names[2]{};
    const Scenario::IntervalModel* contents[2]{};
    for(auto& p : score::test::base_interval(*doc).processes)
    {
      if(auto t = qobject_cast<Clips::Track::Model*>(&p))
      {
        names[0] = &t->clips.begin()->metadata();
        contents[0] = &t->clips.begin()->content();
      }
      else if(auto l = qobject_cast<Clips::Launcher::Model*>(&p))
      {
        names[1] = &l->clips.begin()->metadata();
        contents[1] = &l->clips.begin()->content();
      }
    }
    int i = 0;
    for(const QString clip : {"c", "d"})
    {
      INFO(clip.toStdString());
      const auto& name = *names[i];
      const auto& content = contents[i]->metadata();
      i++;
      const auto before = name.getName();
      const auto index = stack.currentIndex();
      js.run(QStringLiteral("Score.setName(%1, 'Break')").arg(clip));
      CHECK(name.getName() == "Break");
      CHECK(content.getName() == "Break");
      CHECK(stack.currentIndex() == index + 1);
      js.run(QStringLiteral("Score.setName(%1, 'Break')").arg(clip));
      stack.undo();
      CHECK(name.getName() == before);
      CHECK(content.getName() == before);
      CHECK(stack.currentIndex() == index);

      // Empty: as for the other objects
      js.run(QStringLiteral("Score.setName(%1, '')").arg(clip));
      CHECK(name.getName() == QObject::tr("Clip") + ".0");
      stack.undo();

      js.run(QStringLiteral("Score.startMacro(); Score.setName(%1, 'One');"
                            "Score.setName(%1, 'Two'); Score.endMacro();")
                 .arg(clip));
      CHECK(name.getName() == "Two");
      CHECK(stack.currentIndex() == index + 1);
      stack.undo();
      CHECK(name.getName() == before);
    }
    CHECK(js.throws("Score.setName(Score.inlet(l, 0), 'Port')"));
  });
}

TEST_CASE("Scripts are told that a clip does not play alone while the score plays", "[js][clips][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.strict = true;");
    js.run("var t = Score.createTrack(root); var c = Score.createClip(t, 1000, '2s');");
    Clips::Track::Model* track{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto found = qobject_cast<Clips::Track::Model*>(&p))
        track = found;
    REQUIRE(track);
    auto& t = *track;
    js.engine.globalObject().setProperty(
        "content", js.engine.newQObject(&t.clips.begin()->content()));
    QJSEngine::setObjectOwnership(
        &t.clips.begin()->content(), QJSEngine::CppOwnership);

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    REQUIRE(score::test::spin_until([&] { return exec.has_execution(); }));
    score::test::spin(100);
    CHECK(js.throws("Score.play(content)"));
    CHECK(js.throws("Score.stop(content)"));
    exec.request_stop();
    REQUIRE(score::test::spin_until([&] { return !exec.has_execution(); }));

    js.run("Score.play(content)");
    CHECK(score::test::spin_until([&] { return exec.has_execution(); }));
    CHECK(exec.execution_interval() == &t.clips.begin()->content());
    exec.request_stop();
    CHECK(score::test::spin_until([&] { return !exec.has_execution(); }));
  });
}

TEST_CASE("Reading the arguments of a call does not edit the score", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var sequencer = Score.createProcess(root, 'Effect sequencer', '');"
           "Score.addLane(sequencer); Score.addLane(sequencer);"
           "Score.addLane(sequencer, 'last');"
           "var rack = Score.createProcess(root, 'Note rack', '');"
           "Score.addPad(rack); Score.addPad(rack, 'last');"
           "var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
           "Score.addScene(root, 'A'); Score.addScene(root, 'B');"
           "var c = Score.createClip(l, 0, 0, 1000);"
           "var t = Score.createTrack(root); var d = Score.createClip(t, 0, 1000);"
           "function get(key, edit, v) { const o = {};"
           "  Object.defineProperty(o, key, {enumerable: true, get() { edit(); return v; }});"
           "  return o; }"
           "function text(edit, v) { return {toString() { edit(); return v; }}; }");
    const std::pair<const char*, const char*> calls[]{
        {"setLane",
         "Score.setLane(sequencer, 2, get('mix', () => Score.removeLane(sequencer, 2), 0.5))"},
        {"setLane", "Score.setLane(sequencer, 2, get('mix', () => Score.remove(sequencer), 0.5))"},
        {"addLane", "Score.addLane(sequencer, get('mix', () => Score.remove(sequencer), 0.5))"},
        {"removeLane",
         "Score.removeLane(sequencer, text(() => Score.remove(sequencer), 'last'))"},
        {"setLane", "Score.setLane(l, 0, get('volume', () => Score.removeLane(l, 0), 0.5))"},
        {"setPad", "Score.setPad(rack, 1, get('note', () => Score.removePad(rack, 1), 50))"},
        {"addPad", "Score.addPad(rack, get('note', () => Score.remove(rack), 50))"},
        {"setScene",
         "Score.setScene(root, 0, get('comment', () => Score.removeScene(root, 0), 'x'))"},
        {"addScene",
         "Score.addScene(root, get('comment', () => Score.removeScene(root, 0), 'x'))"},
        {"followScene", "Score.followScene(Score.inlet(rack, 0)"
                        ", get('A', () => Score.remove(sequencer), 1), 0)"},
        {"set", "Score.set(root, get('sceneQuantization', () => Score.remove(l), 1))"},
        {"set", "Score.set(c, get('legato', () => Score.remove(l), true))"},
        {"set", "Score.set(d, get('fadeIn', () => Score.remove(t), 10))"},
        {"set", "Score.set(c, {follow: get('chance', () => Score.remove(l), 0.5)})"},
        {"createClip", "Score.createClip(l, text(() => Score.remove(l), 'Drums'), 1, 1000)"},
        {"createClip", "Score.createClip(t, text(() => Score.remove(t), '4s'), 1000)"},
        {"moveClip", "Score.moveClip(d, t, text(() => Score.remove(t), '4s'))"},
        {"splitClip", "Score.splitClip(d, text(() => Score.remove(t), '500ms'))"},
        {"launch", "Score.launch(c, get('quantize', () => Score.remove(l), 0))"},
        {"stop", "Score.stop(c, get('quantize', () => Score.undo(), 0))"},
        {"launchScene",
         "Score.launchScene(root, 0, get('quantize', () => Score.removeScene(root, 0), 0))"},
        {"createBox",
         "Score.createBox(root, '0s', '1s', 0.1, get('trigger', () => Score.remove(l), true))"},
        {"setTag", "Score.setTag(l, 'k', get('a', () => Score.remove(l), 1))"},
        {"setTags", "Score.setTags(l, get('a', () => Score.remove(l), 1))"},
        {"observe",
         "Score.observe(l, 'name', () => {}, get('initial', () => Score.remove(l), true))"}};
    for(const auto& [function, code] : calls)
    {
      js.refuses(QLatin1String(code), QStringLiteral("Editor.%1: reading").arg(function));
      QString caught = QLatin1String(code);
      const auto edit = caught.indexOf("() => Score") + 6;
      caught.insert(caught.indexOf(')', edit) + 1, " } catch(e) { } }");
      caught.insert(edit, "{ try { ");
      js.refuses(caught, QStringLiteral("Editor.%1: reading").arg(function));
    }

    js.run("Score.setLane(sequencer, 2, {mix: 0.25})");
    CHECK(js.run("Score.lanes(sequencer)[2].mix").toDouble() == 0.25);
  });
}

TEST_CASE("Settings of any shape are read", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var rack = Score.createProcess(root, 'Note rack', '');"
           "Score.addPad(rack, 'a'); Score.addPad(rack, 'b');"
           "var Pad = class { get note() { return 40 + Score.pads(rack).length; } };"
           "var Named = class extends Pad {"
           "  constructor() { super(); this.name = 'c'; } };");
    js.run("Score.setPad(rack, 0, new Named)");
    CHECK(js.run("Score.pads(rack)[0].name").toString() == "c");
    CHECK(js.run("Score.pads(rack)[0].note").toInt() == 42);
    js.run("Score.setPad(rack, 1, new Proxy({note: 44, cuts: [0]}, {}))");
    CHECK(js.run("Score.pads(rack)[1].note").toInt() == 44);
    CHECK(js.run("Score.pads(rack)[1].cuts.join()").toString() == "0");
    js.run("Score.setPad(rack, {toString() { return 'c'; }}, {note: 45})");
    CHECK(js.run("Score.pads(rack)[0].note").toInt() == 45);
    js.run("Score.setPad(rack, 1, Object.assign({}, Score.pads(rack)[1], {name: 'd'}))");
    CHECK(js.run("Score.pads(rack)[1].name").toString() == "d");
    js.run("var loop = {x: 1}; loop.self = loop; Score.setTag(rack, 'loop', loop)");
    CHECK(js.run("Score.tag(rack, 'loop').x").toInt() == 1);
  });
}

TEST_CASE("Scripts read and write what describes a clip", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var t = Score.createTrack(root); var c = Score.createClip(t, 1000, '2s');"
           "var l = Score.createLauncher(root); Score.addScene(root, 'Verse');"
           "Score.addLane(l, 'Drums'); var d = Score.createClip(l, 0, 0, '2s');");
    auto& stack = doc->commandStack();
    for(const QString clip : {"c", "d"})
    {
      INFO(clip.toStdString());
      const auto read = [&](const char* what) {
        return js.run(QStringLiteral("Score.handle(%1).%2").arg(clip, what)).toString();
      };
      js.run(QStringLiteral("Score.setName(%1, 'Break'); Score.setTag(%1, 'mood', 'calm')")
                 .arg(clip));
      CHECK(read("name") == "Break");
      CHECK(read("tags.mood") == "calm");
      CHECK(js.run(QStringLiteral("Score.metadata(%1).name").arg(clip)) == "Break");

      const auto index = stack.currentIndex();
      js.run(QStringLiteral("Score.setComment(%1, 'slowly')").arg(clip));
      CHECK(stack.currentIndex() == index + 1);
      CHECK(read("comment") == "slowly");
      CHECK(js.run(QStringLiteral("Score.handle(Score.content(%1)).comment").arg(clip))
            == "slowly");
      js.run(QStringLiteral("Score.setComment(%1, 'slowly')").arg(clip));
      CHECK(stack.currentIndex() == index + 1);
      stack.undo();
      CHECK(read("comment").isEmpty());
      stack.redo();
      CHECK(read("comment") == "slowly");
    }
  });
}

TEST_CASE("Scripts observe clips, or are told that they cannot", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var t = Score.createTrack(root); var c = Score.createClip(t, 1000, '2s');"
           "var l = Score.createLauncher(root); Score.addScene(root, 'Verse');"
           "Score.addLane(l, 'Drums'); var d = Score.createClip(l, 0, 0, '2s');"
           "var seen = {};"
           "function watch(name, clip, what) {"
           "  Score.observe(clip, what, v => { seen[name + what] = v; }); }"
           "for(const what of ['name', 'duration', 'executing', 'position']) {"
           "  watch('c', c, what); watch('d', d, what); }"
           "watch('c', c, 'date');");
    js.run("Score.set(c, {start: 3000, length: 500}); Score.set(d, {length: 750});"
           "Score.setName(c, 'One'); Score.setName(d, 'Two');");
    score::test::process_events();
    CHECK(js.run("seen.cdate").toDouble() == 3000.);
    CHECK(js.run("seen.cduration").toDouble() == 500.);
    CHECK(js.run("seen.dduration").toDouble() == 750.);
    CHECK(js.run("seen.cname").toString() == "One");
    CHECK(js.run("seen.dname").toString() == "Two");

    for(const char* clip : {"c", "d"})
    {
      INFO(clip);
      auto content = qobject_cast<Scenario::IntervalModel*>(
          js.engine.evaluate(QStringLiteral("Score.content(%1)").arg(clip)).toQObject());
      REQUIRE(content);
      content->setExecuting(true);
      content->duration.setPlayPercentage(0.5);
      score::test::process_events();
      const auto of = [&](const char* what) {
        return js.run(QStringLiteral("seen.%1%2").arg(clip, what));
      };
      CHECK(of("executing") == true);
      CHECK(of("position").toDouble() == 1000.);
      content->setExecuting(false);
      score::test::process_events();
      CHECK(of("executing") == false);
    }

    js.refuses("Score.observe(d, 'date', () => {})", "Editor.observe");
    for(const char* what : {"ports", "waiting", "scene", "runs"})
      js.refuses(QStringLiteral("Score.observe(c, '%1', () => {})").arg(what), what);
    js.refuses("Score.observe(l, 'date', () => {})", "date");
    js.refuses("Score.observe(root, 'value', () => {})", "value");
  });
}

TEST_CASE("A scene observer sees the scenes that its interval plays", "[js][scenes]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("Score.addScene(root, 'Verse');"
           "var scenario = Score.createProcess(root, 'Scenario', '');"
           "var outer = Score.createBox(scenario, '0s', '10s', 0.5);"
           "var seen = [];"
           "Score.onSceneChanged(outer, s => { seen.push(String(s)); });");
    const auto play = [&](const char* interval, int scene) {
      auto itv = qobject_cast<Scenario::IntervalModel*>(
          js.engine.evaluate(interval).toQObject());
      REQUIRE(itv);
      auto status = itv->sceneStatus();
      status.current = itv->scenes()->scenes[scene].id;
      itv->setSceneStatus(status);
      score::test::process_events();
    };
    play("root", 0);
    CHECK(js.run("seen[seen.length - 1]").toString() == "Verse");

    js.run("Score.setSceneLevel(outer, 'own'); Score.addScene(outer, 'Near');"
           "Score.addScene(outer, 'Next'); Score.removeScene(outer, 'Verse');");
    score::test::process_events();
    CHECK(js.run("seen[seen.length - 1]").toString() != "Verse");
    play("outer", 0);
    CHECK(js.run("seen[seen.length - 1]").toString() == "Near");
    play("outer", 1);
    CHECK(js.run("seen[seen.length - 1]").toString() == "Next");

    js.run("Score.removeScene(outer, 0); Score.removeScene(outer, 0);");
    score::test::process_events();
    CHECK(js.run("seen[seen.length - 1]").toString() != "Verse");
  });
}

TEST_CASE("Pads and clips are muted, lanes are bypassed", "[js]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var rack = Score.createProcess(root, 'Note rack', '');"
           "Score.addPad(rack, {name: 'a', muted: true}); Score.addPad(rack);"
           "Score.setPad(rack, 1, {muted: true}); Score.setPad(rack, 0, {muted: false});");
    CHECK(js.run("Score.pads(rack).map(p => p.muted).join()").toString() == "false,true");
    js.refuses("Score.setPad(rack, 0, {mute: true})", "mute");
  });
}

TEST_CASE("What a call cannot take is named", "[js]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var s = Score.createProcess(root, 'Effect sequencer', '');"
           "Score.addLane(s, 'a');"
           "var rack = Score.createProcess(root, 'Note rack', ''); Score.addPad(rack, 'a');"
           "var t = Score.createTrack(root);"
           "var l = Score.createLauncher(root); Score.addScene(root, 'Verse');"
           "Score.addLane(l, 'a'); var d = Score.createClip(l, 0, 0, '2s');"
           "var scenario = Score.createProcess(root, 'Scenario', '');"
           "var box = Score.createBox(scenario, '0s', '1s', 0.5);");

    js.run("Score.setLaneSteps(s, 0, [1, 2, true, false, 0])");
    CHECK(js.run("Score.laneSteps(s, 0).slice(0, 5).join()").toString() == "1,2,1,0,0");
    for(const char* steps :
        {"[1, 3]", "[-1]", "[0.5]", "['x', '-']", "['1']", "[NaN]", "[{}]", "'x-x-'"})
      js.refuses(QStringLiteral("Score.setLaneSteps(s, 0, %1)").arg(steps), "step");

    for(const char* call :
        {"Score.addLane(s, 'b', %1)", "Score.addLane(l, 'b', %1)",
         "Score.addPad(rack, 'b', %1)", "Score.addScene(root, 'B', %1)"})
      for(const char* index : {"5", "-2", "0.5", "NaN", "1e300", "'x'"})
        js.refuses(QString{call}.arg(index), "index");
    for(const char* call :
        {"Score.addLane(s, 'b', %1)", "Score.addLane(l, 'b', %1)",
         "Score.addPad(rack, 'b', %1)", "Score.addScene(root, 'B', %1)"})
      for(const auto& [index, at] : {std::pair{0, 0}, {-1, 2}, {3, 3}, {1, 1}})
        CHECK(js.run(QString{call}.arg(index)).toInt() == at);

    js.refuses("Score.moveClip(d, t, 0)", "Editor.moveClip: expected a clip of a track");
    js.refuses("Score.splitClip(d, 100)", "Editor.splitClip: expected a clip of a track");
    CHECK(js.run("Score.content(d) !== null").toBool());
    js.refuses(
        "Score.launch(box, {legatoFrom: root})", "Editor.launch: legatoFrom");
  });
}

TEST_CASE("Launching goes on with a score that is paused", "[js][clips][launcher][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using Clips::Launcher::Request;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run("var l = Score.createLauncher(root); Score.addLane(l, 'Drums');"
           "Score.addScene(root, 'Verse'); var c = Score.createClip(l, 0, 0, '2s');");
    auto& itv = score::test::base_interval(*doc);
    Clips::Launcher::Model* launcher{};
    for(auto& p : itv.processes)
      if(auto found = qobject_cast<Clips::Launcher::Model*>(&p))
        launcher = found;
    REQUIRE(launcher);
    auto& l = *launcher;
    const auto clip = l.clips.begin()->id();
    const auto lane = l.lanes()[0].id;

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto& timer = doc->context().execTimer;
    const auto pause = [&] {
      exec.request_play_global(false);
      REQUIRE(score::test::spin_until([&] { return !timer.isActive(); }));
      REQUIRE(exec.has_execution());
    };
    const auto resumed = [&] {
      return score::test::spin_until([&] { return timer.isActive(); }, 1000);
    };
    exec.request_play_global(true);
    REQUIRE(score::test::spin_until(
        [&] { return l.executing() && itv.sceneStatus().running; }));

    pause();
    Clips::Launcher::launch(l, {.clip = clip});
    CHECK(resumed());
    CHECK(score::test::spin_until([&] { return l.status(lane).playing == clip; }));

    pause();
    js.run("Score.launch(c)");
    CHECK(resumed());

    pause();
    Clips::Launcher::launchScene(l, l.rows()[0].scene);
    CHECK(resumed());

    pause();
    Scenario::launchScene(itv, 0);
    CHECK(resumed());

    for(const char* script :
        {"Score.launchScene(root, 0)", "Score.nextScene(root)", "Score.previousScene(root)"})
    {
      CAPTURE(script);
      pause();
      js.run(script);
      CHECK(resumed());
    }

    // What stops leaves the pause
    js.run("Score.set(c, {mode: 'toggle'})");
    REQUIRE(score::test::spin_until([&] { return l.status(lane).playing == clip; }));
    for(const auto& r :
        {Request{.clip = clip}, Request{.clip = clip, .kind = Request::Stop},
         Request{.lane = lane, .kind = Request::StopLane},
         Request{.kind = Request::StopAll}})
    {
      CAPTURE(int(r.kind));
      pause();
      Clips::Launcher::launch(l, r);
      score::test::spin(200);
      CHECK_FALSE(timer.isActive());
      exec.request_play_global(true);
      REQUIRE(resumed());
      REQUIRE(score::test::spin_until([&] { return !l.status(lane).playing; }));
      Clips::Launcher::launch(l, {.clip = clip});
      REQUIRE(score::test::spin_until([&] { return l.status(lane).playing == clip; }));
    }
    exec.request_stop();
    CHECK(score::test::spin_until([&] { return !exec.has_execution(); }));
  });
}

TEST_CASE("A speed that is not a number is not taken from a script", "[js][speed]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    const auto& root = score::test::base_interval(*doc);
    js.run("Score.setIntervalSpeed(root, 0.5); Score.setIntervalSpeed(root, NaN);"
           "Score.setIntervalSpeed(root, Infinity);");
    CHECK(root.duration.speed() == 0.5);
    CHECK(!score::test::save_as_json(*doc).contains("NaN"));
  });
}

TEST_CASE("Scripts reach the states of a clip", "[js][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Script js{doc};
    js.run(R"JS(
var L = Score.createLauncher(root);
Score.addLane(L, {name: 'A'}); Score.addScene(root, {name: 'S'});
var of = [Score.content(Score.createClip(Score.createTrack(root), 0, 1000)),
          Score.content(Score.createClip(L, 0, 0, 1000))];
)JS");
    for(const char* i : {"of[0]", "of[1]"})
      for(const char* end : {"start", "end"})
      {
        INFO(i << " " << end);
        const auto state = QStringLiteral("Score.%1State(%2)").arg(end, i);
        const auto run = [&](QString code) {
          return js.run(code.arg(state));
        };
        CHECK(run("%1 !== null").toBool());
        CHECK(js.run(QStringLiteral("Score.%1Event(%2) !== null && Score.%1Sync(%2) !== null")
                         .arg(end, i))
                  .toBool());
        const auto steps = doc->commandStack().currentIndex();
        run("Score.setMessages(%1, [{address: 'dev:/x', value: 3}]);");
        CHECK(doc->commandStack().currentIndex() == steps + 1);
        CHECK(run("Score.messages(%1)[0].address").toString() == "dev:/x");
        doc->commandStack().undo();
        CHECK(run("Score.messages(%1).length").toInt() == 0);
      }
    CHECK(js.run("Score.startState(of[0]) !== Score.endState(of[0])").toBool());
  });
}

namespace
{
enum class Way
{
  Row,
  Inspector,
  Menu,
  Launcher,
  Remote,
  Next,
  Script,
  Clip,
  ScriptClip
};

//! A box with a launcher: the second scene has a clip in the first lane.
struct BoxOfScenes : Script
{
  Scenario::IntervalModel* box{};
  Clips::Launcher::Model* launcher{};
  Clips::LauncherClip* clip{};
  Engine::ApplicationPlugin& engine_plug;

  BoxOfScenes(const score::GUIApplicationContext& ctx, bool later)
      : Script{score::test::new_document(ctx)}
      , engine_plug{ctx.guiApplicationPlugin<Engine::ApplicationPlugin>()}
  {
    run(QStringLiteral(R"JS(
Score.setDuration(root, 60000);
var from = Score.startState(Score.find("Scenario.1"));
if(%1)
  from = Score.endState(Score.createIntervalAfter(from, "1300ms", 0.1));
var box = Score.createIntervalAfter(from, %1 ? "3000ms" : "500ms", 0.1);
Score.setName(box, "Box");
var l = Score.createLauncher(box);
Score.addLane(l, "Drums");
Score.addScene(box, "One");
Score.addScene(box, "Two");
var c = Score.createClip(l, 0, 1, 2000);
Score.setName(c, "Clip");
)JS")
            .arg(later ? "true" : "false"));
    for(auto itv : doc->model().findChildren<Scenario::IntervalModel*>())
      if(itv->metadata().getName() == "Box")
        box = itv;
    REQUIRE(box);
    launcher = box->findChild<Clips::Launcher::Model*>();
    REQUIRE(launcher);
    REQUIRE(launcher->clips.size() == 1);
    clip = &*launcher->clips.begin();
    REQUIRE(box->scenes()->scenes.size() >= 2);
    REQUIRE(box->sceneMarkers().empty());
  }

  double now() const
  {
    const auto& d = score::test::base_interval(*doc).duration;
    return d.playPercentage() * d.defaultDuration().msec();
  }
  void play()
  {
    engine_plug.execution().request_play_global(true);
    REQUIRE(score::test::spin_until([&] { return now() > 100.; }));
  }
  void stop()
  {
    engine_plug.execution().request_stop();
    score::test::spin(200);
  }

  static bool ofClip(Way way) { return way == Way::Clip || way == Way::ScriptClip; }
  void ask(Way way)
  {
    const auto scene = box->scenes()->scenes[1].id;
    switch(way)
    {
      case Way::Row:
        return Scenario::launchOrStartScene(*box, 1);
      case Way::Inspector: {
        Scenario::ScenesWidget w{*box, doc->context(), nullptr};
        const auto list = dynamic_cast<Scenario::SceneList*>(w.findChild<QListWidget*>());
        REQUIRE(list);
        return list->launch(1);
      }
      case Way::Menu: {
        QMenu m;
        Scenario::addScenesToMenu(m, *box, false);
        for(auto a : m.actions())
          if(a->text().startsWith("1 - "))
            return a->trigger();
        FAIL("not in the menu");
        return;
      }
      case Way::Launcher:
        return Clips::Launcher::launchScene(*launcher, scene);
      case Way::Remote:
        return box->sceneRequested(
            {.scene = 1, .asker = Process::SceneAsker::Remote});
      case Way::Next:
        box->sceneRequested(
            {.kind = Process::SceneRequest::Next, .asker = Process::SceneAsker::Remote});
        return box->sceneRequested(
            {.kind = Process::SceneRequest::Next, .asker = Process::SceneAsker::Remote});
      case Way::Script:
        run("Score.launchScene(box, 1);");
        return;
      case Way::Clip:
        return Clips::Launcher::launch(*launcher, {.clip = clip->id()});
      case Way::ScriptClip:
        run("Score.launch(c);");
        return;
    }
  }
  bool waits(Way way) const
  {
    if(!ofClip(way))
      return box->sceneStatus().pending == box->scenes()->scenes[1].id;
    const auto s = launcher->status(clip->lane());
    return s.waits == Clips::Launcher::LaneStatus::Start && s.waiting == clip->id();
  }
  bool playsIt(Way way) const
  {
    const auto s = launcher->status(clip->lane());
    const auto scene = box->sceneStatus().current;
    return s.playing == clip->id()
           && (ofClip(way) ? !scene : scene == box->scenes()->scenes[1].id);
  }
  //! In ms, or 0
  double starts(double until)
  {
    while(now() < until)
    {
      score::test::spin(2);
      if(box->executing())
        return now();
    }
    return 0.;
  }
};

// Only the document's play tick calls this action, after the main gain.
// Keep it with the document even if a REQUIRE unwinds during playback.
struct BarOutput final : QObject, Execution::ExecutionAction
{
  SCORE_CONCRETE("cc7a1896-fbc4-4af3-b779-74a7cea0936d")
public:
  BarOutput(Execution::DocumentPlugin& exec, int rate, int bars = 1)
      : QObject{&exec}
      , bar{2LL * rate * bars}
      , until{bar + 7LL * rate / 10}
  {
    exec.registerAction(*this);
  }

  const int64_t bar, until;
  int64_t frames{}, bass{-1}, drums{-1}, offset{-1}, block{};
  float first{}, second{}, hit{};
  bool continuous{true};
  std::atomic_bool done{};

  void endTick(const ossia::audio_tick_state& t) override
  {
    if(done.load(std::memory_order_relaxed))
      return;
    const auto n = int64_t(t.frames);
    if(t.n_out != 2 || Audio::execution_samples.load(std::memory_order_relaxed) != frames + n)
      continuous = false;
    else
    {
      for(int64_t i = 0; i < n; ++i)
      {
        if(bass < 0 && t.outputs[0][i] != 0.f)
        {
          bass = frames + i;
          offset = i;
          block = n;
          first = t.outputs[0][i];
        }
        if(frames + i == bar + 1)
          second = t.outputs[0][i];
        if(drums < 0 && t.outputs[1][i] != 0.f)
        {
          drums = frames + i;
          hit = t.outputs[1][i];
        }
      }
    }
    frames += n;
    if(!continuous || frames >= until)
      done.store(true, std::memory_order_release);
  }
};

void writeSignal(BoxOfScenes& b, int rate, int channel)
{
  const auto path = b.dir.filePath(channel ? "right.wav" : "left.wav");
  drwav_data_format fmt{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 2,
                        drwav_uint32(rate), 32};
  std::vector<float> signal(2 * rate);
  for(int i = 0; i < rate; ++i)
    signal[2 * i + channel] = channel ? 0.5f : (i == 1 ? 0.125f : 0.25f);
  drwav wav{};
  REQUIRE(drwav_init_file_write(&wav, path.toStdString().c_str(), &fmt, nullptr));
  const auto written = drwav_write_pcm_frames(&wav, rate, signal.data());
  drwav_uninit(&wav);
  REQUIRE(written == drwav_uint64(rate));
}
}

TEST_CASE("A box that is over starts again for its scenes and its clips", "[js][clips][scenes][quantization]")
{
  using enum Way;
  const auto way
      = GENERATE(Row, Inspector, Menu, Launcher, Remote, Next, Script, Clip, ScriptClip);
  CAPTURE(int(way));
  score::test::run_in_gui_app([way](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, false};
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    REQUIRE(rate > 0);
    writeSignal(b, rate, 0);
    b.run("Score.createProcess(Score.content(c), 'Sound file', dir + '/left.wav');");
    auto& exec = b.doc->context().plugin<Execution::DocumentPlugin>();
    const auto* out = new BarOutput{exec, rate, 2};
    b.play();
    REQUIRE(Audio::execution_sample_rate.load() == rate);
    REQUIRE(score::test::spin_until([&] { return b.now() > 700. && !b.box->executing(); }));
    CHECK(Scenario::coming(*b.box) == Scenario::Coming::Over);

    // Told not to
    b.ask(way);
    score::test::spin(100);
    CHECK(b.waits(way));
    if(b.ofClip(way))
      Clips::Launcher::launch(
          *b.launcher,
          {.lane = b.clip->lane(), .kind = Clips::Launcher::Request::StopLane});
    else
      Scenario::cancelScene(*b.box);
    CHECK(!b.waits(way));
    CHECK(b.starts(2300.) == 0.);
    CHECK(!b.waits(way));

    b.ask(way);
    score::test::spin(100);
    CHECK(b.waits(way));
    // The box status and the GUI playhead arrive independently. Check the
    // deadline here, and the precise start in the audio below.
    const auto at = b.starts(5000.);
    const auto submitted = Audio::execution_samples.load();
    CAPTURE(at, submitted, rate);
    CHECK(at != 0.);
    CHECK(submitted * 1000LL > 3950LL * rate);
    CHECK(at < 4300.);
    CHECK(score::test::spin_until([&] { return b.playsIt(way); }, 400));
    CHECK(!b.waits(way));
    REQUIRE(score::test::spin_until([&] { return !b.box->executing(); }));
    score::test::spin(700);
    CHECK(!b.waits(way));
    CHECK(!b.box->sceneStatus().pending);
    REQUIRE(score::test::spin_until(
        [&] { return out->done.load(std::memory_order_acquire); }));
    b.stop();
    CAPTURE(out->frames, out->bar, out->bass, out->offset, out->block);
    REQUIRE(out->continuous);
    // No earlier sound from the cancelled launch. Restart on the second bar.
    CHECK(out->bass == out->bar);
    CHECK(out->first == 0.25f);
    CHECK(out->second == 0.125f);
    CHECK(out->drums == -1);
  });
}

TEST_CASE("A box that is still to come is waited for by its scenes and its clips", "[js][clips][scenes]")
{
  using enum Way;
  const auto way
      = GENERATE(Row, Inspector, Menu, Launcher, Remote, Next, Script, Clip, ScriptClip);
  CAPTURE(int(way));
  score::test::run_in_gui_app([way](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, true};
    b.play();
    CHECK(Scenario::coming(*b.box) == Scenario::Coming::Later);
    b.ask(way);
    // Longer than what a wait without an end is shown for
    score::test::spin(700);
    CHECK(b.waits(way));
    const auto at = b.starts(3000.);
    CHECK(at > 1250.);
    CHECK(at < 1700.);
    // At the next bar in it, as when it plays
    CHECK(score::test::spin_until([&] { return b.playsIt(way); }, 1500));
    b.stop();
  });
}

TEST_CASE("Stop takes back what waits for a box", "[js][clips][scenes]")
{
  using enum Way;
  using Clips::Launcher::Request;
  // Before the bar at 2 s, up to right before it: the box may start meanwhile
  const auto way = GENERATE(Row, Launcher, Clip);
  const auto [asked, stopped]
      = GENERATE(std::pair{700., 0.}, std::pair{700., 1200.}, std::pair{1500., 1985.});
  const auto kind = GENERATE(Request::StopAll, Request::StopLane);
  const bool later = GENERATE(false, true);
  if(kind == Request::StopLane && (way != Clip || later))
    return;
  if(later && asked > 1000.)
    return;
  CAPTURE(int(way), asked, stopped, int(kind), later);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, later};
    // What starts anyway
    b.run("var d = Score.createClip(l, 0, 0, 5000); Score.addSceneMarker(box, 0, 0);");
    const auto other = [&] {
      for(auto& c : b.launcher->clips)
        if(&c != b.clip)
          return c.id();
      FAIL("no other clip");
      return Id<Clips::LauncherClip>{};
    }();
    b.play();
    REQUIRE(score::test::spin_until([&] { return b.now() > asked; }));
    REQUIRE(!b.box->executing());
    b.ask(way);
    while(b.now() < stopped)
      score::test::spin(1);
    Clips::Launcher::launch(
        *b.launcher, {.lane = kind == Request::StopLane ? std::optional{b.clip->lane()}
                                                        : std::nullopt,
                      .kind = kind});
    CHECK(!b.waits(way));
    if(later)
    {
      // It comes as if nothing had been asked
      CHECK(b.starts(3000.) > 1250.);
      CHECK(score::test::spin_until(
          [&] { return b.launcher->status(b.clip->lane()).playing == other; }, 400));
      CHECK(!b.box->sceneStatus().pending);
    }
    else if(stopped < 1900.)
    {
      CHECK(b.starts(2700.) == 0.);
    }
    else
    {
      score::test::spin(800);
    }
    CHECK(!b.waits(way));
    CHECK(!b.playsIt(way));
    b.stop();
  });
}

TEST_CASE("What is removed takes back what waits for a box", "[js][clips][scenes]")
{
  using enum Way;
  const bool later = GENERATE(false, true);
  const QString removes = GENERATE(
      "Score.removeScene(box, 1);", "Score.remove(c);", "Score.removeLane(l, 0);",
      "Score.remove(l);");
  const bool both = GENERATE(false, true);
  CAPTURE(removes.toStdString(), later, both);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, later};
    b.run("Score.addLane(l, 'Bass'); var d = Score.createClip(l, 1, 0, 5000);");
    b.play();
    REQUIRE(score::test::spin_until([&] { return b.now() > 700.; }));
    const auto way = removes.contains("Scene") ? Row : Clip;
    b.ask(way);
    // Something else waits too
    const bool launched = both && !removes.contains("remove(l)");
    if(launched)
      b.run("Score.launch(d);");
    score::test::spin(100);
    CHECK(b.waits(way));
    b.run(removes);
    score::test::spin(100);
    if(way == Row)
      CHECK(!b.box->sceneStatus().pending);
    const double at = b.starts(2700.);
    if(later)
      CHECK(at > 1250.);
    else if(launched)
      CHECK(at > 1900.);
    else
      CHECK(at == 0.);
    if(launched)
      CHECK(score::test::spin_until(
          [&] {
      for(const auto& lane : b.launcher->lanes())
        if(b.launcher->status(lane.id).playing)
          return true;
      return false;
          },
          1500));
    b.stop();
  });
}

TEST_CASE("What cannot start is not shown as waiting", "[js][clips][scenes]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, false};
    using enum Way;
    b.run(R"JS(
var s = Score.createProcess(box, "Scenario", "");
var inner = Score.createIntervalAfter(Score.startState(s), "200ms", 0.1);
Score.setName(inner, "Inner");
Score.setSceneLevel(inner, "own");
Score.addScene(inner, "One");
)JS");
    Scenario::IntervalModel* inner{};
    for(auto itv : b.doc->model().findChildren<Scenario::IntervalModel*>())
      if(itv->metadata().getName() == "Inner")
        inner = itv;
    REQUIRE(inner);
    b.play();
    REQUIRE(score::test::spin_until([&] { return b.now() > 700. && !b.box->executing(); }));
    score::test::spin(100);

    // What it is in is over
    CHECK(Scenario::coming(*inner) == Scenario::Coming::Never);
    Scenario::launchOrStartScene(*inner, 0);
    CHECK(!inner->sceneStatus().pending);
    CHECK(b.throws("Score.launchScene(inner, 0)"));

    // The start of the box is taken back by something else
    for(const auto way : {Row, Clip})
    {
      b.ask(way);
      score::test::spin(100);
      CHECK(b.waits(way));
      b.run("Score.cancel(box);");
      CHECK(score::test::spin_until([&] { return !b.waits(way); }, 1500));
      CHECK(!b.box->executing());
    }
    b.stop();
  });
}

TEST_CASE("Removing Drums leaves Bass on the next bar of the finished box",
          "[js][clips][scenes][bassclock]")
{
  const bool removeDrums = GENERATE(false, true);
  CAPTURE(removeDrums);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    BoxOfScenes b{ctx, false};
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    REQUIRE(rate > 0);
    // Bass on the left, Drums on the right, so a simultaneous ghost cannot hide.
    for(int channel : {0, 1})
      writeSignal(b, rate, channel);
    b.run(R"JS(
Score.addLane(l, 'Bass'); var d = Score.createClip(l, 1, 0, 5000);
Score.createProcess(Score.content(c), 'Sound file', dir + '/right.wav');
Score.createProcess(Score.content(d), 'Sound file', dir + '/left.wav');
)JS");
    REQUIRE(b.launcher->lanes().size() == 2);
    const auto drums = b.clip->lane();
    const auto removed = b.clip->id();
    REQUIRE(b.launcher->lanes().front().id == drums);
    const auto bass = b.launcher->lanes()[1].id;
    const auto* d = b.launcher->at(bass, b.box->scenes()->scenes[0].id);
    REQUIRE(d);
    const auto survivor = d->id();
    REQUIRE(survivor != removed);
    auto& exec = b.doc->context().plugin<Execution::DocumentPlugin>();
    const auto* out = new BarOutput{exec, rate};
    b.play();
    REQUIRE(Audio::execution_sample_rate.load() == rate);
    REQUIRE(score::test::spin_until([&] { return b.now() > 700.; }));
    REQUIRE(Scenario::coming(*b.box) == Scenario::Coming::Over);
    b.ask(Way::Clip);
    b.run("Score.launch(d);");
    score::test::spin(100);
    REQUIRE(b.waits(Way::Clip));
    REQUIRE(b.launcher->status(bass).waiting == survivor);
    if(removeDrums)
      b.run("Score.removeLane(l, 0);");
    REQUIRE(Audio::execution_samples.load() < out->bar);
    score::test::spin(100);
    if(removeDrums)
    {
      REQUIRE(b.launcher->lanes().size() == 1);
      REQUIRE(b.launcher->lanes().front().id == bass);
      REQUIRE(b.launcher->clips.find(removed) == b.launcher->clips.end());
    }
    REQUIRE(b.launcher->status(bass).waiting == survivor);
    const double gui = b.starts(2700.);
    const auto submitted = Audio::execution_samples.load();
    CAPTURE(gui, submitted, rate);
    CHECK(gui != 0.);
    CHECK(score::test::spin_until([&] {
      return b.launcher->status(bass).playing == survivor
             && (removeDrums || b.launcher->status(drums).playing == removed);
    }, 1500));
    REQUIRE(score::test::spin_until(
        [&] { return out->done.load(std::memory_order_acquire); }));
    b.stop();
    CAPTURE(out->frames, out->bar, out->bass, out->drums, out->offset, out->block);
    REQUIRE(out->continuous);
    CHECK(out->bass == out->bar);
    CHECK(out->first == 0.25f);
    CHECK(out->second == 0.125f);
    CHECK(out->drums == (removeDrums ? -1 : out->bar));
    if(!removeDrums)
      CHECK(out->hit == 0.5f);
  });
}
