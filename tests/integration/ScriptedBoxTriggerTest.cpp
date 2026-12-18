// Score.createBox makes the box that a double-click in the scenario and a drag
// make: its time sync is a start point with a trigger, set in the same undo
// step. Through the engine, the box waits for its trigger and plays once it is
// triggered.

#include <score_test/App.hpp>
#include <score_test/AppProcess.hpp>
#include <score_test/Document.hpp>

#include <JS/Qml/EditContext.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QTemporaryDir>
#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>

#include <vector>

namespace
{
std::vector<const Scenario::TimeSyncModel*>
triggers(const Scenario::ProcessModel& scenario)
{
  std::vector<const Scenario::TimeSyncModel*> res;
  for(auto& ts : scenario.timeSyncs)
    if(ts.active())
      res.push_back(&ts);
  return res;
}

Scenario::ScenarioPresenter& rootScenarioPresenter(
    const score::GUIApplicationContext& ctx, score::Document& doc,
    const Scenario::ProcessModel& scenario)
{
  QApplication::processEvents();
  static_cast<Scenario::ScenarioDocumentPresenter&>(
      *doc.presenter()->presenterDelegate())
      .focusFrontProcess();
  auto* pres = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                   .focusedPresenter();
  REQUIRE(pres);
  REQUIRE(&pres->model() == &scenario);
  return *pres;
}

void doubleClick(Scenario::ScenarioPresenter& pres, QPointF pos)
{
  auto& view = pres.view();
  QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMouseDoubleClick};
  ev.setPos(pos);
  ev.setButton(Qt::LeftButton);
  ev.setButtons(Qt::LeftButton);
  view.scene()->sendEvent(&view, &ev);
  QApplication::processEvents();
}
}

TEST_CASE(
    "A box made by Score.createBox gets the trigger of a double-clicked one",
    "[integration][scenario][js][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& pres = rootScenarioPresenter(ctx, *doc, scenario);
    auto& stack = doc->commandStack();
    REQUIRE(triggers(scenario).empty());

    // The reference: a double-click in the scenario
    doubleClick(pres, QPointF{300., 60.});
    const auto clicked = triggers(scenario);
    REQUIRE(clicked.size() == 1);
    const auto clickedExpression = clicked.front()->expression();
    CHECK(clicked.front()->isStartPoint());
    stack.undo();
    QApplication::processEvents();
    REQUIRE(triggers(scenario).empty());

    const auto intervals = scenario.intervals.size();
    const auto states = scenario.states.size();
    const auto syncs = scenario.timeSyncs.size();
    const int index = stack.currentIndex();

    JS::EditJsContext js;
    auto check = [&](QObject* obj, TimeVal start) {
      auto box = qobject_cast<Scenario::IntervalModel*>(obj);
      REQUIRE(box);
      CHECK(stack.currentIndex() == index + 1);
      CHECK(scenario.intervals.size() == intervals + 1);

      auto& sync = Scenario::startTimeSync(*box, scenario);
      CHECK(sync.date() == start);
      CHECK(sync.active());
      CHECK(sync.isStartPoint());
      CHECK(sync.expression() == clickedExpression);
      CHECK(sync.expression().toString() == clickedExpression.toString());
      // Its end is not triggered
      const auto trig = triggers(scenario);
      REQUIRE(trig.size() == 1);
      CHECK(trig.front() == &sync);

      // One undo for all of it
      stack.undo();
      QApplication::processEvents();
      CHECK(stack.currentIndex() == index);
      CHECK(scenario.intervals.size() == intervals);
      CHECK(scenario.states.size() == states);
      CHECK(scenario.timeSyncs.size() == syncs);
      CHECK(triggers(scenario).empty());

      stack.redo();
      QApplication::processEvents();
      const auto redone = triggers(scenario);
      REQUIRE(redone.size() == 1);
      CHECK(redone.front()->isStartPoint());
      CHECK(redone.front()->date() == start);
      stack.undo();
      QApplication::processEvents();
    };

    SECTION("with durations as text")
    {
      check(
          js.createBox(&scenario, QStringLiteral("2s"), QStringLiteral("3s"), 0.4),
          TimeVal::fromMsecs(2000));
    }
    SECTION("with durations in flicks")
    {
      check(
          js.createBox(
              &scenario, double(TimeVal::fromMsecs(1000).impl),
              double(TimeVal::fromMsecs(3000).impl), 0.4),
          TimeVal::fromMsecs(1000));
    }
  });
}

namespace
{
namespace app = score::test::app;

int freePort()
{
  QUdpSocket s;
  REQUIRE(s.bind(QHostAddress::LocalHost, 0));
  return s.localPort();
}

struct Played
{
  QString started;
  QString ended;
};

//! Plays a score holding a box made by Score.createBox at 1 s, 0.5 s long, whose
//! start and end states write sink:/started and sink:/ended. The score itself
//! writes 1 to sink:/clock at 1.5 s and 2 at 2.7 s; what the box wrote is read
//! then. With `byHand`, the box's start is triggered at the first tick.
Played play(bool byHand)
{
  const int sinkIn = freePort();
  const int sinkOut = freePort();
  QString s = QStringLiteral(R"JS(
var FL = 705600000;
Score.createOSCDevice("sink", "127.0.0.1", %1, %2);
Score.createAddress("sink:/started", "int");
Score.createAddress("sink:/ended", "int");
Score.createAddress("sink:/clock", "int");
var root = Score.rootInterval();
Score.setIntervalDuration(root, 30 * FL);
var scen = Score.process(root, 0);
var box = Score.createBox(scen, 1 * FL, 0.5 * FL, 0.3);
Score.setMessages(Score.startState(box), [{ "address": "sink:/started", "value": 1 }]);
Score.setMessages(Score.endState(box), [{ "address": "sink:/ended", "value": 1 }]);
var half = Score.createIntervalAfter(Score.startState(scen), 1.5 * FL, 0.7);
Score.setMessages(Score.endState(half), [{ "address": "sink:/clock", "value": 1 }]);
var whole = Score.createIntervalAfter(Score.endState(half), 1.2 * FL, 0.7);
Score.setMessages(Score.endState(whole), [{ "address": "sink:/clock", "value": 2 }]);
)JS")
                  .arg(sinkOut)
                  .arg(sinkIn);
  s += QStringLiteral("var byHand = %1;\n").arg(byHand ? "true" : "false");
  s += QStringLiteral(R"JS(
var started = Date.now();
var poll = Qt.createQmlObject('import QtQml; Timer { repeat: true; interval: 10 }', Score, "poll");
poll.triggered.connect(function() {
  var clock = Device.read("sink:/clock");
  if(byHand && clock >= 1) {
    byHand = false;
    Score.trigger(Score.startSync(box));
  }
  if(clock == 2)
    console.log("STARTED=" + Device.read("sink:/started") + " ENDED=" + Device.read("sink:/ended"));
  if(clock == 2 || Date.now() - started > 120000) {
    poll.running = false;
    Score.stop();
    Qt.exit(0);
  }
});
Score.play();
poll.running = true;
)JS");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto path = app::write_file(dir, "box.js", s.toUtf8());
  const auto r = app::run_script(path);
  INFO(r.output.toStdString());
  REQUIRE(r.finished);
  const auto i = r.output.indexOf("STARTED=");
  REQUIRE(i >= 0);
  const auto j = r.output.indexOf("ENDED=", i);
  REQUIRE(j >= 0);
  return {r.output.mid(i + 8, 1), r.output.mid(j + 6, 1)};
}
}

TEST_CASE("A box made by Score.createBox waits for its trigger", "[execution][trigger][js]")
{
  if(!app::binary_available())
    SKIP("no application binary");
  const auto p = play(false);
  CHECK(p.started == "0");
  CHECK(p.ended == "0");
}

TEST_CASE("A box made by Score.createBox plays once triggered", "[execution][trigger][js]")
{
  if(!app::binary_available())
    SKIP("no application binary");
  const auto p = play(true);
  CHECK(p.started == "1");
  CHECK(p.ended == "1");
}
