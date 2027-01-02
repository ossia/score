// Requests made while the execution starts or stops: observers of the
// transport (scripts, panels, the audio engine) ask for a play, a stop or a
// seek from inside the notification of another one.

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ContextMenu/PlayFromIntervalInScenario.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <utility>
#include <vector>

namespace
{
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
}

//! Runs the event loop until `done` holds, for at most five seconds: a loaded
//! machine delivers what a request starts later than an idle one.
template <typename F>
bool spinUntil(F done)
{
  QElapsedTimer t;
  t.start();
  while(!done() && t.elapsed() < 5000)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  return done();
}

bool isPlaying(score::Document& doc)
{
  return doc.context().plugin<Execution::DocumentPlugin>().isPlaying();
}

Execution::ExecutionController& execution(const score::GUIApplicationContext& ctx)
{
  return ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
}

//! A ten second box of the document's scenario.
Scenario::IntervalModel& addBox(score::Document& doc, double y)
{
  auto& base = score::test::base_interval(doc);
  auto it = ossia::find_if(
      base.processes, [](auto& p) { return qobject_cast<Scenario::ProcessModel*>(&p); });
  REQUIRE(it != base.processes.end());
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& box = m.createBox(
      static_cast<Scenario::ProcessModel&>(*it), TimeVal::fromMsecs(1000),
      TimeVal::fromMsecs(11000), y);
  m.commit();
  return box;
}

Scenario::ProcessModel& scenarioOf(const Scenario::IntervalModel& box)
{
  auto s = qobject_cast<Scenario::ProcessModel*>(box.parent());
  REQUIRE(s);
  return *s;
}

//! Counts what is delivered to an object through the event loop.
struct CallCounter : QObject
{
  int calls{};
  bool eventFilter(QObject*, QEvent* ev) override
  {
    if(ev->type() == QEvent::MetaCall)
      calls++;
    return false;
  }
};
}

TEST_CASE(
    "the audio engine changing while the execution starts stops it before going on",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();

    bool notified = false, stoppedInside = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      notified = true;
      audio.engineAboutToChange();
      stoppedInside = !isPlaying(*doc);
    });
    exec.request_play_global(true);
    spin(300);
    QObject::disconnect(c);

    REQUIRE(notified);
    CHECK(stoppedInside);
    CHECK(!isPlaying(*doc));
  });
}

TEST_CASE(
    "a stop that cannot wait is done inside a transition", "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);

    bool notified = false, stoppedInside = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      notified = true;
      // As a document that closes does, before it waits for the audio thread
      exec.request_stop_now();
      stoppedInside = !isPlaying(*doc) && !exec.has_execution();
    });
    exec.request_play_global(true);
    spin(300);
    QObject::disconnect(c);

    REQUIRE(notified);
    CHECK(stoppedInside);
    CHECK(!isPlaying(*doc));
  });
}

TEST_CASE(
    "what plays right after a stop is not reset by it",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);
    auto& base = score::test::base_interval(*doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();

    int whileStopped = 0, whilePlaying = 0;
    QObject::connect(
        &base, &Scenario::IntervalModel::executionEvent, &base,
        [&](Scenario::IntervalExecutionEvent ev) {
      if(ev == Scenario::IntervalExecutionEvent::Finished)
        (plug.isPlaying() ? whilePlaying : whileStopped)++;
    });
    const auto play = [&] {
      exec.request_play_global(true);
      REQUIRE(spinUntil([&] { return isPlaying(*doc) && base.executing(); }));
    };
    const auto stop = [&] {
      exec.request_stop();
      REQUIRE(!isPlaying(*doc));
    };

    play();
    stop();
    play();
    spin(200);
    CHECK(whileStopped == 1);
    CHECK(whilePlaying == 0);
    CHECK(base.executing());

    // Played by something else than the transport
    stop();
    plug.reload(true, base);
    spin(200);
    CHECK(whilePlaying == 0);
    plug.clear();

    play();
    stop();
    spin(200);
    CHECK(whileStopped == 2);
    CHECK_FALSE(base.executing());
    QObject::disconnect(&base, &Scenario::IntervalModel::executionEvent, &base, nullptr);
  });
}

TEST_CASE(
    "a stop asked while an event loop runs inside a transition waits for its end, once",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);

    CallCounter counter;
    bool playingInside = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      exec.request_stop();
      // As a dialog shown from inside the transition.
      exec.installEventFilter(&counter);
      QEventLoop loop;
      QTimer::singleShot(200, &loop, &QEventLoop::quit);
      loop.exec();
      exec.removeEventFilter(&counter);
      playingInside = isPlaying(*doc);
    });
    exec.request_play_global(true);
    spin(300);
    QObject::disconnect(c);

    CHECK(playingInside);
    CHECK(counter.calls < 5);
    CHECK(!isPlaying(*doc));
  });
}

TEST_CASE(
    "a play of the shown interval asked while the execution stops stays one",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);
    auto& box = addBox(*doc, 0.3);
    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    presenter->setDisplayedInterval(&box);
    spin(100);

    std::vector<const Scenario::IntervalModel*> played;
    auto p = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel& itv, TimeVal) { played.push_back(&itv); });

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));
    REQUIRE(played.size() == 1);
    REQUIRE(played.back() == &score::test::base_interval(*doc));

    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(!std::exchange(asked, true))
        exec.request_play_local(true);
    });
    exec.request_stop();
    spinUntil([&] { return asked && isPlaying(*doc); });
    QObject::disconnect(c);
    QObject::disconnect(p);

    REQUIRE(asked);
    REQUIRE(isPlaying(*doc));
    REQUIRE(played.size() == 2);
    CHECK(played.back() == &box);
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "two intervals played from inside a start do not start the whole document",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);
    auto& first = addBox(*doc, 0.3);
    auto& second = addBox(*doc, 0.6);
    const auto& base = score::test::base_interval(*doc);

    int wholeDocument = 0, starts = 0;
    auto p = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel& itv, TimeVal) {
      wholeDocument += &itv == &base;
    });
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      if(++starts > 20)
        return;
      exec.request_play_interval(first);
      exec.request_play_interval(second);
    });
    exec.request_play_global(true);
    // Nothing leads to the boxes: only the requests start them
    CHECK(spinUntil([&] { return first.executing() && second.executing(); }));
    QObject::disconnect(c);
    QObject::disconnect(p);

    CHECK(starts == 1);
    CHECK(wholeDocument == 1);
    CHECK(first.executing());
    CHECK(second.executing());
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "a queued play without the trigger is only for the clicked interval and start",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);
    auto& first = addBox(*doc, 0.3);
    auto& other = addBox(*doc, 0.6);
    auto& start = Scenario::startTimeSync(first, scenarioOf(first));
    start.setActive(true);
    Scenario::startTimeSync(other, scenarioOf(other)).setActive(true);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    presenter->setDisplayedInterval(&first);
    auto& now = *ctx.actions.action<Actions::PlayWithoutTrigger>().action();
    REQUIRE(now.isEnabled());

    // A queued click must not skip the next interval's trigger.
    now.trigger();
    presenter->setDisplayedInterval(&other);
    spin(200);
    CHECK_FALSE(exec.has_execution());
    presenter->setDisplayedInterval(&first);

    // A stop before the queued start cancels it, even in the same scope.
    now.trigger();
    exec.request_stop();
    spin(200);
    CHECK_FALSE(exec.has_execution());

    exec.request_play_local(true);
    REQUIRE(spinUntil([&] { return start.awaitingTrigger(); }));
    bool inside = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      now.trigger();
      QCoreApplication::sendPostedEvents(&exec, QEvent::MetaCall);
      inside = exec.has_execution();
    });
    exec.request_stop();
    QObject::disconnect(c);
    CHECK_FALSE(inside);
    REQUIRE(spinUntil([&] { return first.duration.playPercentage() > 0.; }));
    CHECK(exec.execution_interval() == &first);
    exec.request_stop();
    exec.request_play_local(true);
    REQUIRE(spinUntil([&] { return start.awaitingTrigger(); }));
    CHECK(first.duration.playPercentage() == 0.);
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "play from here asked while the execution stops plays from that date",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    spin(1000);
    auto& exec = execution(ctx);

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));

    std::vector<double> dates;
    auto p = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel&, TimeVal t) { dates.push_back(t.msec()); });
    bool asked = false, playingInside = true;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(std::exchange(asked, true))
        return;
      exec.request_play_from_here(TimeVal::fromMsecs(2000));
      playingInside = isPlaying(*doc);
    });
    exec.request_stop();
    // The first date shown: a start from 0 would get to 2 s as well, later.
    double firstDate = 0.;
    spinUntil([&] {
      if(asked && isPlaying(*doc))
        firstDate = exec.execution_time().msec();
      return firstDate > 0.;
    });
    QObject::disconnect(c);
    QObject::disconnect(p);

    REQUIRE(asked);
    CHECK(!playingInside);
    REQUIRE(isPlaying(*doc));
    REQUIRE(dates.size() == 1);
    CHECK(std::abs(dates[0] - 2000.) < 1.);
    CHECK(firstDate >= 1999.);
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "a trigger kept for later is forgotten when its scenario stops or is reset",
    "[integration][execution][trigger]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = addBox(*doc, 0.3);
    auto scenario = qobject_cast<Scenario::ProcessModel*>(box.parent());
    REQUIRE(scenario);
    auto& sync = Scenario::startTimeSync(box, *scenario);

    sync.setPendingTrigger(true);
    scenario->stopExecution();
    CHECK_FALSE(sync.pendingTrigger());

    sync.setPendingTrigger(true);
    scenario->resetExecution();
    CHECK_FALSE(sync.pendingTrigger());
  });
}

TEST_CASE(
    "what is asked of a document that closes does not start it",
    "[integration][execution][transport][close]")
{
  enum
  {
    Deferred,
    Global,
    Local,
    FromHere,
    Reinitialize
  };
  const int how = GENERATE(
      int(Deferred), int(Global), int(Local), int(FromHere), int(Reinitialize));
  CAPTURE(how);
  score::test::run_in_gui_app([how](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));

    int starts = 0, asked = 0;
    auto p = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel&, TimeVal) { starts++; });
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(how == Deferred)
      {
        asked++;
        exec.request_play_global(true);
        return;
      }
      // As what comes from the network: delivered while the document closes
      QMetaObject::invokeMethod(
          &exec,
          [&] {
        asked++;
        if(how == Global)
          exec.request_play_global(true);
        else if(how == Local)
          exec.request_play_local(true);
        else if(how == FromHere)
          exec.request_play_from_here(TimeVal::fromMsecs(500));
        else
          exec.request_reinitialize_from_localtree();
          },
          Qt::QueuedConnection);
    });
    ctx.docManager.forceCloseDocument(ctx, *doc);
    spin(300);
    QObject::disconnect(c);
    QObject::disconnect(p);

    CHECK(asked >= 1);
    CHECK(starts == 0);
    CHECK(!exec.has_execution());
  });
}

TEST_CASE(
    "a play asked while a document stops does not start the one shown next",
    "[integration][execution][transport][close]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto other = score::test::new_document(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(other);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));

    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(!std::exchange(asked, true))
        exec.request_play_global(true);
    });
    exec.request_stop();
    ctx.docManager.setCurrentDocument(ctx, other);
    spin(300);
    QObject::disconnect(c);

    CHECK(asked);
    CHECK(!isPlaying(*other));
    CHECK(!isPlaying(*doc));
    exec.request_stop();
    spin(100);
  });
}

TEST_CASE(
    "an interval played then stopped from inside a start stays stopped",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);
    auto& stopped = addBox(*doc, 0.3);
    auto& played = addBox(*doc, 0.6);
    score::test::base_interval(*doc).setQuantizationRate(0.);

    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      if(std::exchange(asked, true))
        return;
      exec.request_play_interval(stopped);
      exec.request_stop_interval(stopped);
      exec.request_play_interval(played);
    });
    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return played.executing(); }));
    spin(300);
    QObject::disconnect(c);

    CHECK(!stopped.executing());
    CHECK(played.executing());
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "an interval played then moved from inside a start plays from where it was moved to",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);
    auto& box = addBox(*doc, 0.3);
    score::test::base_interval(*doc).setQuantizationRate(0.);

    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStarted, [&] {
      if(std::exchange(asked, true))
        return;
      exec.request_play_interval(box);
      exec.request_play_from_here(box, TimeVal::fromMsecs(5000));
    });
    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return box.executing(); }));
    spin(300);
    QObject::disconnect(c);

    CHECK(box.executing());
    CHECK(box.duration.playPercentage() >= 0.5);
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE(
    "a play from inside a box is dropped when the box goes before it starts",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    spin(1000);
    auto& exec = execution(ctx);
    auto& base = score::test::base_interval(*doc);
    auto& box = addBox(*doc, 0.3);
    auto& scenario = scenarioOf(box);

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));

    int starts = 0;
    auto p = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel&, TimeVal) { starts++; });
    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(std::exchange(asked, true))
        return;
      const auto t = TimeVal::fromMsecs(2000);
      exec.request_play_interval(
          base, Execution::PlayFromIntervalScenarioPruner{scenario, box, t}, t, &box);
      doc->commandStack().undo();
    });
    exec.request_stop();
    spin(300);
    QObject::disconnect(c);
    QObject::disconnect(p);

    CHECK(asked);
    CHECK(scenario.intervals.size() == 0);
    CHECK(starts == 0);
    CHECK(!isPlaying(*doc));
  });
}
