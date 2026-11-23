// What the Editor functions refuse and what they accept, with objects and with
// handles: a refused call throws and leaves the document and its undo stack as
// they were.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>

#include <JS/JSProcessModel.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/Utils.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlEngine>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

#include <wobjectimpl.h>

namespace
{
struct Console
{
  explicit Console(const score::GUIApplicationContext& ctx)
      : doc{*score::test::new_document(ctx)}
  {
    engine.globalObject().setProperty(
        "Score", engine.newQObject(new JS::EditJsContext));
    engine.globalObject().setProperty("Util", engine.newQObject(new JS::JsUtils));
  }

  QJSValue eval(const QString& code)
  {
    const auto res = engine.evaluate(code);
    INFO(code.toStdString() << " -> " << res.toString().toStdString());
    CHECK_FALSE(res.isError());
    return res;
  }

  void refuses(const QString& code, const QString& message)
  {
    const auto file = score::test::save_as_json(doc);
    const int index = doc.commandStack().currentIndex();
    const auto res = engine.evaluate(code);
    INFO(code.toStdString() << " -> " << res.toString().toStdString());
    CHECK(res.isError());
    CHECK(res.toString().contains(message));
    CHECK(doc.commandStack().currentIndex() == index);
    const bool unchanged = score::test::save_as_json(doc) == file;
    CHECK(unchanged);
  }

  score::Document& doc;
  QQmlEngine engine;
};
}

TEST_CASE("splitSync moves events of its sync, each of them once", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
const threeEvents = (scenario) => {
  const boxes = [0.2, 0.4, 0.6].map(y => Score.createBox(scenario, "0s", "1s", y));
  boxes.slice(1).forEach(b => Score.mergeSyncs(b.endSync, boxes[0].endSync));
  return boxes[0].endSync;
};
var root = Score.rootInterval();
var sync = threeEvents(root.processes.find(p => p.type === "Scenario"));
var foreign = threeEvents(Score.createProcess(root, "Scenario", ""));
var ids = (s) => s.events.map(e => e.id).join();
)JS");
    REQUIRE(js.eval("sync.events.length").toInt() == 3);
    REQUIRE(js.eval("foreign.id === sync.id && !foreign.equals(sync)").toBool());

    js.refuses("Score.splitSync(sync, [sync.events[0], sync.events[0]])", "splitSync");
    js.refuses("Score.splitSync(sync, [foreign.events[0]])", "splitSync");
    js.refuses("Score.splitSync(sync, [foreign])", "splitSync");
    js.refuses("Score.splitSync(sync, [])", "splitSync");
    js.refuses("Score.splitSync(sync, sync.events)", "splitSync");

    const auto before = js.eval("ids(sync)").toString();
    js.eval("var moved = sync.events[1].id; var made = Score.splitSync(sync, [sync.events[1]]);");
    CHECK(js.eval("made.events.length === 1 && made.events[0].id === moved").toBool());
    CHECK(js.eval("sync.events.length").toInt() == 2);
    js.eval("Score.undo()");
    CHECK(js.eval("ids(sync)").toString() == before);
    js.eval("Score.redo(); Score.undo()");
    CHECK(js.eval("ids(sync)").toString() == before);
  });
}

TEST_CASE("Undo gives events and states back in their order", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var scenario = Score.rootInterval().processes.find(p => p.type === "Scenario");
var boxes = [0.2, 0.4, 0.6].map(y => Score.createBox(scenario, "1s", "1s", y));
boxes.slice(1).forEach(b => Score.mergeSyncs(b.endSync, boxes[0].endSync));
var sync = boxes[0].endSync;
var event = Score.createBox(scenario, "5s", "1s", 0.8).endEvent;
Score.createState(event, 0.85);
Score.createState(event, 0.9);
var ids = (l) => l.map(o => o.id).join();
)JS");
    REQUIRE(js.eval("sync.events.length").toInt() == 3);
    REQUIRE(js.eval("event.states.length").toInt() == 3);
    const auto events = js.eval("ids(sync.events)").toString();
    const auto states = js.eval("ids(event.states)").toString();

    for(const char* edit :
        {"Score.detachState(sync.events[0].states[0])", "Score.detachState(event.states[0])",
         "Score.detachState(event.states[1])", "Score.remove(boxes[0])",
         "Score.remove(event.states[1])"})
    {
      INFO(edit);
      js.eval(edit);
      CHECK(js.eval("ids(sync.events) + ids(event.states)").toString() != events + states);
      js.eval("Score.undo()");
      CHECK(js.eval("ids(sync.events)").toString() == events);
      CHECK(js.eval("ids(event.states)").toString() == states);
    }
  });
}

TEST_CASE("replaceAddress takes nothing when one object is missing", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var scenario = Score.rootInterval().processes.find(p => p.type === "Scenario");
var box = Score.createBox(scenario, "0s", "1s", 0.2);
var gone = Score.createBox(scenario, "0s", "1s", 0.4);
var port = Score.createProcess(box, "Automation (float)", "").outlets[0];
Score.setAddress(port, "a:/before");
Score.remove(gone);
)JS");
    js.refuses("Score.replaceAddress([box, gone], \"a:/before\", \"a:/after\")", "Editor");
    js.refuses(
        "Score.replaceAddress([gone, box], \"a:/before\", \"a:/after\")", "Editor");
    js.refuses(
        "Score.replaceAddress([box, null], \"a:/before\", \"a:/after\")",
        "replaceAddress");
    const auto port = qobject_cast<Process::Port*>(
        qobject_cast<JS::Handle*>(js.eval("port").toQObject())->resolve());
    REQUIRE(port);
    js.eval("Score.replaceAddress([box], \"a:/before\", \"a:/after\")");
    CHECK(port->address().address.toString() == "a:/after");
  });
}

TEST_CASE("The handle of a port is not one of a process made in its place", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var root = Score.rootInterval();
var first = Score.createProcess(root, "Automation (float)", "");
var port = first.outlets[0];
var id = first.id;
var name = port.name;
Score.remove(first);
var copy = Score.handle(port);
var second = Score.createProcess(root, "Automation (float)", "");
)JS");
    REQUIRE(js.eval("second.id").toInt() == js.eval("id").toInt());
    REQUIRE(js.eval("second.outlets[0].name").toString() == js.eval("name").toString());
    CHECK(js.eval("!port.alive && !copy.alive && !port.equals(second.outlets[0])").toBool());
    js.refuses("Score.setAddress(port, \"a:/b\")", "no longer refers");

    js.eval("Score.undo(); Score.undo();");
    CHECK(js.eval("first.alive && port.alive && copy.alive").toBool());
    js.eval("Score.setAddress(port, \"a:/b\")");

    // In one step
    js.eval(R"JS(
var third;
Score.withMacro(() => {
  Score.remove(first);
  third = Score.createProcess(root, "Automation (float)", "");
});
)JS");
    REQUIRE(js.eval("third.id === id").toBool());
    CHECK(js.eval("!port.alive && third.outlets[0].alive").toBool());
    js.eval("Score.undo()");
    CHECK(js.eval("port.alive").toBool());
  });
}

TEST_CASE("Tags are compared with their type", "[integration][js][tag]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var scenario = Score.rootInterval().processes.find(p => p.type === "Scenario");
var box = Score.createBox(scenario, "0s", "1s", 0.2);
var told = [];
Score.setTag(box, "k", true);
Score.observe(box, "tags", t => told.push(JSON.stringify(t)));
)JS");
    auto& stack = js.doc.commandStack();
    const auto becomes = [&](const char* value, const char* others) {
      INFO(value);
      const int before = stack.currentIndex();
      js.eval(QStringLiteral("Score.setTag(box, \"k\", %1)").arg(QLatin1String(value)));
      CHECK(stack.currentIndex() == before + 1);
      CHECK(js.eval(QStringLiteral("JSON.stringify(box.tag(\"k\")) === JSON.stringify(%1)")
                        .arg(QLatin1String(value)))
                .toBool());
      js.eval(QStringLiteral("Score.setTag(box, \"k\", %1)").arg(QLatin1String(value)));
      CHECK(stack.currentIndex() == before + 1);
      CHECK(js.eval(QStringLiteral("Score.findByTag(\"k\", %1).length")
                        .arg(QLatin1String(value)))
                .toInt()
            == 1);
      CHECK(js.eval(QStringLiteral("%1.every(v => Score.findByTag(\"k\", v).length === 0)")
                        .arg(QLatin1String(others)))
                .toBool());
      QCoreApplication::processEvents();
      CHECK(js.eval(QStringLiteral("told.length === 1 && told[0] === JSON.stringify({k: %1})")
                        .arg(QLatin1String(value)))
                .toBool());
      js.eval("told = []");
    };
    becomes("1", "[true, \"1\", 2]");
    becomes("\"1\"", "[true, 1]");
    becomes("true", "[1, \"1\", \"true\"]");
    becomes("{a: [\"1\"]}", "[{a: [1]}, {a: \"1\"}]");
    becomes("{a: [1]}", "[{a: [\"1\"]}, {a: [true]}]");

    js.refuses("Score.metadata(box).tags = {z: 1}", "read-only");
  });
}

//! Connected by name: the signal is not exported by the plug-in.
class StateMirror final : public QObject
{
  W_OBJECT(StateMirror)
public:
  struct
  {
    JS::JSState told;
    std::vector<QString> removed;
  } data;

  void stateElementChanged(const QString& k, const ossia::value& v, int)
  {
    if(v.valid())
      data.told[k] = v;
    else
    {
      data.told.erase(k);
      data.removed.push_back(k);
    }
  }
  W_SLOT(stateElementChanged)
};
W_OBJECT_IMPL(StateMirror)

TEST_CASE("Replacing the state of a script tells which keys left it", "[integration][js][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    auto proc = qobject_cast<JS::ProcessModel*>(
        js.eval("Score.createProcess(Score.rootInterval(), \"Javascript\", \"\")")
            .toQObject());
    REQUIRE(proc);

    // As what executes the script keeps it.
    StateMirror mirror;
    auto& [told, removed] = mirror.data;
    REQUIRE(QObject::connect(
        proc, SIGNAL(stateElementChanged(QString,ossia::value,int)), &mirror,
        SLOT(stateElementChanged(QString,ossia::value,int))));
    proc->setState({{"a", ossia::value{1}}, {"b", ossia::value{2}}});
    CHECK(bool(told == proc->state()));
    CHECK(removed.empty());
    proc->setState({{"b", ossia::value{3}}, {"c", ossia::value{4}}});
    CHECK(bool(told == proc->state()));
    CHECK(removed == std::vector<QString>{"a"});
    proc->setState({});
    CHECK(told.empty());
  });
}

TEST_CASE("An Observer reads nothing in the engine of an execution", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval("Score.createProcess(Score.rootInterval(), \"Automation (float)\", \"\")");
    for(const bool execution : {false, true})
    {
      INFO("execution " << execution);
      QQmlEngine engine;
      if(execution)
        JS::ExecutionEditor::markExecutionEngine(engine);
      QQmlComponent component{&engine};
      component.setData(
          "import Score.UI\nObserver { what: \"undoIndex\" }", QUrl{"file:///observer.qml"});
      std::unique_ptr<QObject> item{component.create()};
      INFO(component.errorString().toStdString());
      REQUIRE(item);
      QCoreApplication::processEvents();
      const auto value = item->property("value").value<QJSValue>();
      CHECK(value.isUndefined() == execution);
      if(!execution)
        CHECK(value.toInt() == js.doc.commandStack().currentIndex());
    }
  });
}

TEST_CASE("Folding, laying out and quantizing take objects and handles", "[integration][js]")
{
  for(const bool handles : {false, true})
  {
    score::test::run_in_gui_app([handles](const score::GUIApplicationContext& ctx) {
      INFO("handles " << handles);
      Console js{ctx};
      js.eval(QStringLiteral("Score.handles = %1;").arg(handles ? "true" : "false"));
      js.eval(R"JS(
var root = Score.rootInterval();
var a = Score.createProcess(root, "Automation (float)", "");
var b = Score.createProcess(root, "12a5d9b8-823e-4303-99f8-34db37c448b4", "");
Score.createCable(Score.outlet(a, 0), Score.inlet(b, 0));
)JS");
      auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(js.doc).baseInterval();
      auto& stack = js.doc.commandStack();
      auto process = [&](const char* name) -> Process::ProcessModel& {
        auto obj = js.eval(name).toQObject();
        if(auto h = qobject_cast<JS::Handle*>(obj))
          obj = h->resolve();
        auto p = qobject_cast<Process::ProcessModel*>(obj);
        REQUIRE(p);
        return *p;
      };
      auto& a = process("a");
      auto& b = process("b");

      const auto oneStep = [&](const QString& code) {
        const int before = stack.currentIndex();
        js.eval(code);
        CHECK(stack.currentIndex() == before + 1);
      };

      oneStep("Score.setFolded(a, true)");
      CHECK(a.foldMode() == Process::FoldMode::Folded);
      js.eval("Score.undo()");
      CHECK(a.foldMode() != Process::FoldMode::Folded);

      a.setPosition({500., 500.});
      b.setPosition({0., 0.});
      oneStep("Score.autoLayout(root, [a, b])");
      CHECK(a.position().x() < b.position().x());
      js.eval("Score.undo()");
      CHECK(a.position() == QPointF{500., 500.});
      CHECK(b.position() == QPointF{0., 0.});
      oneStep("Score.autoLayout(root)");
      js.eval("Score.undo()");

      const double rate = root.quantizationRate();
      oneStep("Score.setIntervalQuantization(root, 4)");
      CHECK(root.quantizationRate() == 4.);
      js.eval("Score.undo()");
      CHECK(root.quantizationRate() == rate);

      js.eval("Score.strict = true");
      js.refuses("Score.setFolded(root, true)", "setFolded");
      js.refuses("Score.autoLayout(a)", "autoLayout");
      js.refuses("Score.autoLayout(root, [a, root])", "autoLayout");
      js.refuses("Score.setIntervalQuantization(a, 1)", "setIntervalQuantization");
    });
  }
}

TEST_CASE("Times beyond what the score can hold are refused", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var root = Score.rootInterval();
var scenario = root.processes.find(p => p.type === "Scenario");
var box = Score.createBox(scenario, "0s", "1s", 0.2);
var auto = Score.createProcess(box, "Automation (float)", "");
)JS");

    for(const char* ms : {"1e15", "1e300", "1.7e12", "NaN", "Infinity", "\"1e15\"",
                          "\"1e300\"", "\"1000000 h\"", "\"1e300 s\"", "\"inf\""})
    {
      const auto t = QString::fromUtf8(ms);
      js.refuses(QStringLiteral("Score.setDuration(box, %1)").arg(t), "setDuration");
      js.refuses(QStringLiteral("Score.setMinDuration(box, %1)").arg(t), "setMinDuration");
      js.refuses(QStringLiteral("Score.setMaxDuration(box, %1)").arg(t), "setMaxDuration");
      js.refuses(QStringLiteral("Score.moveSync(box.endSync, %1)").arg(t), "moveSync");
      js.refuses(QStringLiteral("Score.playFromHere(%1)").arg(t), "playFromHere");
      js.refuses(
          QStringLiteral("Score.playIntervalFromHere(box, %1)").arg(t),
          "playIntervalFromHere");
    }
    for(const char* flicks : {"1e19", "1e300", "2e18", "-1e300", "NaN", "Infinity"})
    {
      const auto t = QString::fromUtf8(flicks);
      js.refuses(QStringLiteral("Score.createBox(scenario, %1, 5, 0.5)").arg(t), "createBox");
      js.refuses(QStringLiteral("Score.createBox(scenario, 0, %1, 0.5)").arg(t), "createBox");
    }
    js.refuses("Score.createBox(scenario, \"9.2e18\", \"9.2e18\", 0.5)", "createBox");
    js.refuses(
        "Score.createIntervalAfter(box.endState, \"9.2e18\", 0.5)", "createIntervalAfter");

    for(const char* ms : {"1e300", "Infinity"})
    {
      const auto t = QStringLiteral("Util.timevalFromMilliseconds(%1)").arg(QLatin1String(ms));
      js.refuses(
          QStringLiteral("Score.setIntervalDuration(box, %1)").arg(t),
          "setIntervalDuration");
      js.refuses(
          QStringLiteral("Score.setIntervalMinDuration(box, %1)").arg(t),
          "setIntervalMinDuration");
    }
    js.refuses("Score.setIntervalDuration(box, 1e300)", "setIntervalDuration");
    js.eval("Score.setIntervalDuration(box, Util.timevalFromMilliseconds(1234.5))");
    CHECK(js.eval("box.duration").toNumber() == 1234.5);

    js.eval("Score.setDuration(box, 250.5)");
    CHECK(js.eval("box.duration").toNumber() == 250.5);
    js.eval("Score.setMinDuration(box, 100); Score.setMaxDuration(box, 1000)");
    CHECK(js.eval("box.minDuration").toNumber() == 100.);
    CHECK(js.eval("box.maxDuration").toNumber() == 1000.);
    js.eval("Score.setMaxDuration(box, -1); Score.setMinDuration(box, 0)");
    CHECK(js.eval("box.maxDuration").toNumber() == -1.);
    CHECK(js.eval("box.minDuration").toNumber() == 0.);
  });
}

TEST_CASE("A loop longer than what the score can hold is refused", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var proc = Score.createProcess(Score.rootInterval(), "Automation (float)", "");
)JS");
    for(const char* ms : {"1e15", "1e300", "NaN", "Infinity", "0", "-1", "\"1e300\"",
                          "\"1000000 h\""})
      js.refuses(
          QStringLiteral("Score.setLoopDuration(proc, %1)").arg(QLatin1String(ms)),
          "setLoopDuration");
    js.eval("Score.setLoopDuration(proc, 1500)");
    CHECK(js.doc.commandStack().currentIndex() == 2);
  });
}

TEST_CASE("A loop duration and a tempo set from a script are the ones asked", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
Score.handles = true;
Score.strict = true;
var root = Score.rootInterval();
var proc = Score.createProcess(root, "Automation (float)", "");
Score.setLoopDuration(proc, 500);
Score.setTempo(root, 90);
)JS");
    using T = Scenario::TempoProcess;
    auto& root = score::test::base_interval(js.doc);
    bool looped{};
    for(auto& p : root.processes)
      if(p.metadata().getName().startsWith("Automation"))
      {
        looped = p.loops();
        CHECK(p.loopDuration() == TimeVal::fromMsecs(500));
      }
    CHECK(looped);

    REQUIRE(root.tempoCurve());
    const auto points = root.tempoCurve()->curve().sortedSegments();
    REQUIRE(points.size() == 1);
    for(const double y : {points[0]->start().y(), points[0]->end().y()})
      CHECK(T::min + y * (T::max - T::min) == Catch::Approx(90.));
  });
}

TEST_CASE("Reading the arguments of a call does not edit the score", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
var root = Score.rootInterval();
var scenario = Score.createProcess(root, "Scenario", "");
var box = Score.createBox(scenario, "0s", "1s", 0.5);
const get = (key, edit, v) => {
  const o = {};
  Object.defineProperty(o, key, {enumerable: true, get() { edit(); return v; }});
  return o;
};
)JS");
    const std::pair<const char*, const char*> calls[]{
        {"createBox", "Score.createBox(scenario, '2s', '1s', 0.1, get('trigger', () => %1, true))"},
        {"setTag", "Score.setTag(box, 'k', get('a', () => %1, 1))"},
        {"setTags", "Score.setTags(box, get('a', () => %1, 1))"},
        {"findByTag", "Score.findByTag('k', get('a', () => %1, 1))"},
        {"observe", "Score.observe(box, 'name', () => {}, get('initial', () => %1, true))"}};
    for(const auto& [function, code] : calls)
      for(const char* edit :
          {"Score.remove(scenario)", "{ try { Score.remove(box); } catch(e) { } }"})
        js.refuses(
            QString{code}.arg(edit), QStringLiteral("Editor.%1: reading").arg(function));

    js.eval("Score.setTag(box, 'k', get('a', () => Score.rootInterval(), 1))");
    CHECK(js.eval("Score.tag(box, 'k').a").toInt() == 1);
    js.eval("var loop = {x: 1}; loop.self = loop; Score.setTag(box, 'loop', loop)");
    CHECK(js.eval("Score.tag(box, 'loop').x").toInt() == 1);
  });
}

TEST_CASE("What a call cannot take is named", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
var root = Score.rootInterval();
var scenario = Score.createProcess(root, "Scenario", "");
var box = Score.createBox(scenario, "0s", "1s", 0.5);
)JS");
    js.refuses("Score.createBox(scenario, '2s', '1s', 0.1, {start: true})", "start");
    js.refuses("Score.observe(box, 'name', () => {}, {first: true})", "first");
    for(const char* what : {"value", "ports", "waiting"})
      js.refuses(
          QStringLiteral("Score.observe(box, '%1', () => {})").arg(what),
          QLatin1String(what));
  });
}

TEST_CASE("What a launch cannot take is named", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Console js{ctx};
    js.eval(R"JS(
var root = Score.rootInterval();
var scenario = Score.createProcess(root, "Scenario", "");
var box = Score.createBox(scenario, "0s", "1s", 0.5);
const get = (key, edit, v) => {
  const o = {};
  Object.defineProperty(o, key, {enumerable: true, get() { edit(); return v; }});
  return o;
};
)JS");
    js.refuses("Score.launch(box, {legatoFrom: root})", "Editor.launch: legatoFrom");
    js.refuses("Score.launch(box, {quantise: 'now'})", "quantise");
    js.refuses("Score.stop(box, {from: 0})", "from");
    for(const char* rate : {"-1", "NaN", "'0 bars'", "'1/-4'", "'x'", "{}"})
    {
      js.refuses(QStringLiteral("Score.launch(box, {quantize: %1})").arg(rate), "quantize");
      js.refuses(
          QStringLiteral("Score.setQuantization(box, %1)").arg(rate),
          "Editor.setQuantization");
    }
    for(const char* function : {"launch", "stop"})
      js.refuses(
          QStringLiteral("Score.%1(box, get('quantize', () => Score.remove(scenario), 0))")
              .arg(function),
          QStringLiteral("Editor.%1: reading").arg(function));
  });
}
