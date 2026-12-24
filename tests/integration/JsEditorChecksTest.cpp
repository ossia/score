// What the Editor functions refuse and what they accept, with objects and with
// handles: a refused call throws and leaves the document and its undo stack as
// they were.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QQmlEngine>

#include <catch2/catch_test_macros.hpp>

namespace
{
struct Console
{
  explicit Console(const score::GUIApplicationContext& ctx)
      : doc{*score::test::new_document(ctx)}
  {
    engine.globalObject().setProperty(
        "Score", engine.newQObject(new JS::EditJsContext));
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
var ids = (s) => s.events.map(e => e.id).sort().join();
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
