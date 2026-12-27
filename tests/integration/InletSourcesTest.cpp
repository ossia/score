// What sets an inlet: its cables, its address, its scenes. Each one is turned on
// and off by a command, also while it plays; the most recent value wins.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/InletSources.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Execution/SourcesWatch.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#if defined(SCORE_TEST_HAS_JS)
#include <JS/Qml/EditContext.hpp>
#endif
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/Layout.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/flat_map.hpp>
#include <QComboBox>
#if defined(SCORE_TEST_HAS_JS)
#include <QJSEngine>
#endif
#include <QThread>
#include <QWidget>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Stepper.hpp>

#include <cmath>

using score::test::control_named;
using score::test::process_events;
using score::test::Stepper;

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");
constexpr float by_hand = 0.0625f;
const QString math_uuid = QStringLiteral("ae84e8b6-74ff-4259-aeeb-305d95cdfcab");

struct Piece
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  Process::ProcessModel *a{}, *b{}, *knob{}, *sink{};

  explicit Piece(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{score::test::new_document(ctx)}
  {
    // They output what they receive
    for(auto p : {&a, &b})
    {
      REQUIRE((*p = score::test::add_process(*doc, math_uuid, {})));
      control_named(**p, "Expression (ExprTK)").setValue(std::string{"x"});
    }
    // They output their offset
    for(auto p : {&knob, &sink})
      REQUIRE((*p = score::test::add_process(*doc, lfo_uuid, {})));
    control_named(*sink, "Ampl.").setValue(0.f);
    in().setValue(by_hand);
    submit<Process::SetProcessScriptable>(*knob, true);
  }

  const score::DocumentContext& ctx() const { return doc->context(); }
  Scenario::IntervalModel& root() const { return score::test::base_interval(*doc); }
  Scenario::ScenarioDocumentModel& model() const
  {
    return score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
  }
  Process::ControlInlet& in() const { return control_named(*sink, "Offset"); }
  QByteArray json() const { return score::test::save_as_json(*doc); }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx().commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }
  void undo()
  {
    doc->commandStack().undo();
    process_events();
  }
  void redo()
  {
    doc->commandStack().redo();
    process_events();
  }

  Process::Cable& cable(Process::ProcessModel& from)
  {
    const auto id = getStrongId(model().cables);
    submit<Dataflow::CreateCable>(
        model(), id, Process::CableType::ImmediateGlutton, *from.outlets()[0], in());
    return model().cables.at(id);
  }
  void address()
  {
    submit<Process::ChangePortAddress>(
        in(), State::AddressAccessor{
                  LocalTree::scriptableAddress(control_named(*knob, "Offset"))});
    REQUIRE(in().address().isSet());
  }
  void scenes(std::vector<std::pair<const char*, float>> values)
  {
    Process::SceneFollow f;
    for(auto& [name, v] : values)
    {
      submit<Scenario::Command::AddScene>(root(), QString::fromLatin1(name));
      f.values.insert({root().scenes()->scenes.back().id, ossia::value{v}});
    }
    f.setScenes(score::IDocument::unsafe_path(root()), *root().scenes());
    submit<Process::SetSceneFollow>(in(), std::move(f));
  }
};

//! What the node of the inlet has after each buffer: it outputs it
struct Player
{
  Piece& p;
  Stepper play{*p.doc};
  ossia::flat_map<Process::ProcessModel*, float> sent;

  explicit Player(Piece& p)
      : p{p}
  {
    play.between = [this] {
      for(auto& [proc, v] : sent)
        play.port(*proc->inlets()[0]).write_value(v, 10);
      sent.clear();
    };
    tick();
    tick();
  }

  void push(float v)
  {
    score::test::published(
        p.ctx(), LocalTree::scriptableAddress(control_named(*p.knob, "Offset")))
        .push_value(v);
  }
  void launch(const char* scene)
  {
    Process::SceneRequest r;
    r.scene = std::string{scene};
    r.quantization = 0.;
    r.asker = Process::SceneAsker::Interface;
    p.root().sceneRequested(r);
  }
  float tick()
  {
    play.tick();
    play.gui();
    auto& out = *play.plug.context().setup.outlets.at(p.sink->outlets()[0]).second;
    const auto& data = static_cast<ossia::value_outlet&>(out).data.get_data();
    return data.empty() ? NAN : ossia::convert<float>(data.back().value);
  }
};

using Process::AddressUse;

template <typename F>
void run(F f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    f(p);
  });
}
}

TEST_CASE("Each source of an inlet alone, turned off and on", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    SECTION("a cable")
    {
      auto& c = p.cable(*p.a);
      Player play{p};
      play.sent = {{p.a, 0.25f}};
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetCableEnabled>(c, false);
      play.sent = {{p.a, 0.5f}};
      CHECK(play.tick() == 0.25f);
      p.undo();
      play.sent = {{p.a, 0.75f}};
      CHECK(play.tick() == 0.75f);
    }
    SECTION("an address")
    {
      p.address();
      Player play{p};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetAddressEnabled>(p.in(), false);
      play.tick();
      play.push(0.5f);
      CHECK(play.tick() == 0.25f);
      p.undo();
      play.tick();
      play.push(0.75f);
      CHECK(play.tick() == 0.75f);
    }
    SECTION("the scenes")
    {
      p.scenes({{"Verse", 0.25f}, {"Chorus", 0.5f}});
      Player play{p};
      play.launch("Chorus");
      play.tick();
      CHECK(play.tick() == 0.5f);
      play.launch("Verse");
      play.play.commands();
      CHECK(play.tick() == 0.25f);

      auto off = *p.in().sceneFollow();
      off.enabled = false;
      p.submit<Process::SetSceneFollow>(p.in(), off);
      play.launch("Chorus");
      play.play.commands();
      CHECK(play.tick() == 0.25f);
      p.undo();
      play.tick();
      play.launch("Verse");
      play.play.commands();
      CHECK(play.tick() == 0.25f);
    }
    SECTION("none: the value set by hand")
    {
      p.submit<Process::SetCableEnabled>(p.cable(*p.a), false);
      p.address();
      p.submit<Process::SetAddressEnabled>(p.in(), false);
      p.scenes({{"Verse", 0.25f}});
      auto off = *p.in().sceneFollow();
      off.enabled = false;
      p.submit<Process::SetSceneFollow>(p.in(), off);
      CHECK(!Process::isFed(p.in()));

      Player play{p};
      play.sent = {{p.a, 0.5f}};
      play.push(0.75f);
      play.launch("Verse");
      CHECK(play.tick() == by_hand);
      p.in().setValue(0.125f);
      CHECK(play.tick() == 0.125f);
    }
  });
}

TEST_CASE("Two sources of an inlet: the most recent value wins", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    SECTION("cables: on the same sample, the higher one")
    {
      auto& low = p.cable(*p.a);
      auto& high = p.cable(*p.b);
      high.setOrder(1);
      Player play{p};
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
      play.sent = {{p.a, 0.75f}};
      CHECK(play.tick() == 0.75f);
      p.submit<Process::SetCableEnabled>(high, false);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetCableEnabled>(low, false);
      p.submit<Process::SetCableEnabled>(high, true);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
    }
    SECTION("cables: one that is turned back on keeps its place")
    {
      auto& low = p.cable(*p.a);
      p.cable(*p.b);
      Player play{p};
      p.submit<Process::SetCableEnabled>(low, false);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
      p.undo();
      play.sent = {{p.a, 0.25f}, {p.b, 0.75f}};
      CHECK(play.tick() == 0.75f);
    }
    SECTION("a cable and an address")
    {
      auto& c = p.cable(*p.a);
      p.address();
      CHECK(p.in().addressUse() == AddressUse::On);
      Player play{p};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      play.sent = {{p.a, 0.5f}};
      CHECK(play.tick() == 0.5f);
      // The address does not come again in each buffer
      CHECK(play.tick() == 0.5f);
      play.push(0.75f);
      CHECK(play.tick() == 0.75f);

      p.submit<Process::SetAddressEnabled>(p.in(), false);
      play.push(0.25f);
      CHECK(play.tick() == 0.75f);
      p.undo();
      play.tick();
      p.submit<Process::SetCableEnabled>(c, false);
      play.push(0.125f);
      CHECK(play.tick() == 0.125f);
    }
    SECTION("an address and the scenes")
    {
      p.address();
      p.scenes({{"Verse", 0.25f}, {"Chorus", 0.5f}});
      REQUIRE(p.in().sceneFollow());
      REQUIRE(p.in().address().isSet());
      Player play{p};
      play.push(0.75f);
      CHECK(play.tick() == 0.75f);
      play.launch("Verse");
      play.play.commands();
      CHECK(play.tick() == 0.25f);
      CHECK(play.tick() == 0.25f);
      play.push(0.125f);
      CHECK(play.tick() == 0.125f);
    }
    SECTION("a cable and the scenes")
    {
      p.cable(*p.a);
      p.scenes({{"Verse", 0.25f}});
      Player play{p};
      play.sent = {{p.a, 0.5f}};
      CHECK(play.tick() == 0.5f);
      play.launch("Verse");
      play.play.commands();
      CHECK(play.tick() == 0.25f);
    }
  });
}

TEST_CASE("The interface knows which source set the value", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    auto& a = p.cable(*p.a);
    auto& b = p.cable(*p.b);
    p.address();
    p.scenes({{"Verse", 0.25f}});
    Player play{p};
    const auto& ctx = *Execution::runningContext(p.ctx());
    auto& port = *ctx.setup.inlets.at(&p.in()).second;
    CHECK(!port.watcher);

    const Process::Cable* cables[]{&a, &b};
    ossia::inlet_watch::state s;
    {
      Execution::SourcesWatch watch{p.in(), ctx, cables};
      REQUIRE(watch.valid());
      play.tick();
      CHECK(!watch.read(s));

      play.sent = {{p.b, 0.5f}};
      play.tick();
      REQUIRE(watch.read(s));
      CHECK(s.current == 1);
      CHECK(s.sources[1].value == ossia::value{0.5f});
      CHECK(!s.sources[0].any);

      play.push(0.75f);
      play.tick();
      REQUIRE(watch.read(s));
      CHECK(s.current == 2);
      CHECK(s.sources[2].value == ossia::value{0.75f});

      play.launch("Verse");
      play.play.commands();
      play.tick();
      REQUIRE(watch.read(s));
      CHECK(s.current == 3);
      CHECK(s.sources[3].value == ossia::value{0.25f});
      CHECK(s.sources[1].value == ossia::value{0.5f});
      CHECK(port.watcher);
    }
    play.play.commands();
    CHECK(!port.watcher);
  });
}

TEST_CASE("The inspector shows no value once the process has stopped", "[integration][inlet_sources][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.cable(*p.a);
    Player play{p};

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(p.in(), p.ctx(), *lay, &window);
    window.show();
    process_events();
    auto from = window.findChild<QComboBox*>("From");
    REQUIRE(from);
    from->showPopup();
    auto mark = window.findChild<QWidget*>("SourceMark");
    REQUIRE(mark);

    // As wide as its text
    const auto shown = [&] { return mark->sizeHint().width() > 2; };
    const auto marked = [&](bool b) {
      for(int i = 0; i < 200 && shown() != b; i++)
      {
        play.sent = {{p.a, 0.5f}};
        play.tick();
        QThread::msleep(5);
        process_events();
      }
      return shown() == b;
    };
    p.sink->setExecuting(true);
    CHECK(marked(true));
    p.sink->setExecuting(false);
    CHECK(marked(false));
  });
}

TEST_CASE("What is off is undone, saved and copied", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    auto& c = p.cable(*p.a);
    p.address();
    p.scenes({{"Verse", 0.25f}});
    auto off = *p.in().sceneFollow();
    off.enabled = false;

    const auto before = p.json();
    const int n = p.doc->commandStack().currentIndex();
    p.submit<Process::SetCableEnabled>(c, false);
    p.submit<Process::SetAddressEnabled>(p.in(), false);
    p.submit<Process::SetSceneFollow>(p.in(), off);
    CHECK(p.doc->commandStack().currentIndex() == n + 3);
    CHECK(!c.enabled());
    CHECK(p.in().addressUse() == AddressUse::Off);
    CHECK(!p.in().sceneFollow());
    CHECK(p.in().savedSceneFollow()->values.size() == 1);
    const auto after = p.json();
    CHECK(before != after);
    for(int i = 0; i < 3; i++)
      p.undo();
    CHECK(p.json() == before);
    for(int i = 0; i < 3; i++)
      p.redo();
    CHECK(p.json() == after);

    // From the same data as copies, templates and presets of a process
    Process::ControlInlet copy{QStringLiteral("other"), Id<Process::Port>{1}, nullptr};
    copy.loadData(p.in().saveData());
    CHECK(copy.addressUse() == AddressUse::Off);
    REQUIRE(copy.savedSceneFollow());
    CHECK(!copy.savedSceneFollow()->enabled);
    CHECK(!c.toCableData().enabled);

    const auto check = [&](score::Document* doc) {
      REQUIRE(doc);
      auto& m = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      REQUIRE(m.cables.size() == 1);
      CHECK(!m.cables.begin()->enabled());
      auto sink = m.cables.begin()->sink().try_find(doc->context());
      REQUIRE(sink);
      CHECK(sink->addressUse() == AddressUse::Off);
      REQUIRE(sink->savedSceneFollow());
      CHECK(!sink->savedSceneFollow()->enabled);
    };
    auto& delegate = *p.app.interfaces<score::DocumentDelegateList>().begin();
    check(p.app.docManager.loadDocument(
        p.app, QStringLiteral("json"), after, JSONObject::type(), delegate));
    check(p.app.docManager.loadDocument(
        p.app, QStringLiteral("binary"), p.doc->saveAsByteArray(), DataStream::type(),
        delegate));
  });
}

TEST_CASE("A score saved before the choice plays as it did", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    p.cable(*p.a);
    p.address();
    auto json = p.json();
    const QByteArray key = "\"AddressEnabled\":true,";
    REQUIRE(json.count(key) == 1);
    json.replace(key, "");
    auto& delegate = *p.app.interfaces<score::DocumentDelegateList>().begin();
    auto old = p.app.docManager.loadDocument(
        p.app, QStringLiteral("old"), json, JSONObject::type(), delegate);
    REQUIRE(old);

    Piece q{p};
    q.doc = old;
    const auto found = [&](Process::ProcessModel* proc) {
      return &q.root().processes.at(proc->id());
    };
    q.a = found(p.a);
    q.b = found(p.b);
    q.knob = found(p.knob);
    q.sink = found(p.sink);
    process_events();
    REQUIRE(q.in().addressUse() == AddressUse::WhenIdle);
    REQUIRE(q.in().address().isSet());
    // As old when saved again
    CHECK(!q.json().contains("AddressEnabled"));

    SECTION("the address waits for the source of the cable to stop")
    {
      Player play{q};
      const float before = play.tick();
      REQUIRE(before != 0.25f);
      play.push(0.25f);
      CHECK(play.tick() == before);
      play.sent = {{q.a, 0.5f}};
      CHECK(play.tick() == 0.5f);
      play.push(0.75f);
      play.sent = {{q.a, 0.125f}};
      CHECK(play.tick() == 0.125f);

      // The choice is made by using the check boxes, and undone
      q.submit<Process::SetAddressEnabled>(q.in(), false);
      q.submit<Process::SetAddressEnabled>(q.in(), true);
      play.tick();
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      q.undo();
      q.undo();
      CHECK(q.in().addressUse() == AddressUse::WhenIdle);
      play.tick();
      play.push(0.75f);
      CHECK(play.tick() == 0.25f);
    }
    SECTION("it is read when the cable is off")
    {
      q.submit<Process::SetCableEnabled>(*q.model().cables.begin(), false);
      Player play{q};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      // In each buffer, as an address alone
      CHECK(play.tick() == 0.25f);
    }
    SECTION("the commands that change the address give the old way back")
    {
      const auto address = q.in().address();
      q.submit<Process::ChangePortAddress>(q.in(), State::AddressAccessor{});
      q.submit<Process::ChangePortAddress>(q.in(), address);
      CHECK(q.in().addressUse() == AddressUse::On);
      q.undo();
      q.undo();
      CHECK(q.in().address() == address);
      CHECK(q.in().addressUse() == AddressUse::WhenIdle);
    }
  });
}

#if defined(SCORE_TEST_HAS_JS)
TEST_CASE("Scripts turn the sources of an inlet off and on", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    auto& c = p.cable(*p.a);
    QJSEngine engine;
    engine.globalObject().setProperty("Editor", engine.newQObject(new JS::EditJsContext));
    const auto expose = [&](const char* name, QObject* o) {
      QJSEngine::setObjectOwnership(o, QJSEngine::CppOwnership);
      engine.globalObject().setProperty(name, engine.newQObject(o));
    };
    expose("cable", &c);
    expose("inlet", &p.in());
    const auto js = [&](const char* code) {
      const auto r = engine.evaluate(QString::fromUtf8(code));
      INFO(r.toString().toStdString());
      CHECK(!r.isError());
      return r.toBool();
    };
    const auto index = [&] { return p.doc->commandStack().currentIndex(); };

    CHECK(js("Editor.cableEnabled(cable)"));
    CHECK(!js("Editor.addressEnabled(inlet)"));
    CHECK(!js("Editor.scenesEnabled(inlet)"));
    // Nothing to turn off
    int n = index();
    js("Editor.setAddressEnabled(inlet, false)");
    js("Editor.setScenesEnabled(inlet, false)");
    CHECK(engine.evaluate("Editor.setAddressEnabled(inlet, true)").isError());
    CHECK(engine.evaluate("Editor.setScenesEnabled(inlet, true)").isError());
    js("Editor.setCableEnabled(cable, true)");
    CHECK(index() == n);

    p.address();
    p.scenes({{"Verse", 0.25f}});
    CHECK(js("Editor.addressEnabled(inlet)"));
    CHECK(js("Editor.scenesEnabled(inlet)"));
    n = index();
    js("Editor.setCableEnabled(cable, false)");
    js("Editor.setAddressEnabled(inlet, false)");
    js("Editor.setScenesEnabled(inlet, false)");
    CHECK(index() == n + 3);
    CHECK(!c.enabled());
    CHECK(p.in().addressUse() == AddressUse::Off);
    CHECK(!p.in().sceneFollow());
    CHECK(!js("Editor.cableEnabled(cable)"));
    CHECK(!js("Editor.addressEnabled(inlet)"));
    CHECK(!js("Editor.scenesEnabled(inlet)"));
    p.undo();
    CHECK(js("Editor.scenesEnabled(inlet)"));
  });
}
#endif
