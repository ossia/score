// What the Editor functions refuse and what they accept, with objects and with
// handles: a refused call throws and leaves the document and its undo stack as
// they were.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <JS/Qml/EditContext.hpp>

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
