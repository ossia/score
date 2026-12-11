// Requests made while the execution starts or stops: observers of the
// transport (scripts, panels, the audio engine) ask for a play, a stop or a
// seek from inside the notification of another one.

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Scenario/Application/ScenarioActions.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/application/GUIApplicationContext.hpp>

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
    auto playGlobal = ctx.actions.action<Actions::PlayGlobal>().action();
    auto play = ctx.actions.action<Actions::Play>().action();
    REQUIRE(playGlobal);
    REQUIRE(play);

    exec.request_play_global(true);
    REQUIRE(spinUntil([&] { return isPlaying(*doc); }));
    // Playing the whole document leaves only its own button.
    REQUIRE(!play->isEnabled());

    bool asked = false;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(!std::exchange(asked, true))
        exec.request_play_local(true);
    });
    exec.request_stop();
    spinUntil([&] { return asked && isPlaying(*doc); });
    QObject::disconnect(c);

    REQUIRE(asked);
    REQUIRE(isPlaying(*doc));
    CHECK(play->isEnabled());
    CHECK(!playGlobal->isEnabled());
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

    bool asked = false, playingInside = true;
    auto c = QObject::connect(&exec, &Execution::ExecutionController::playStopped, [&] {
      if(std::exchange(asked, true))
        return;
      exec.request_play_from_here(TimeVal::fromMsecs(2000));
      playingInside = isPlaying(*doc);
    });
    exec.request_stop();
    spinUntil([&] {
      return asked && isPlaying(*doc) && exec.execution_time().msec() >= 2000.;
    });
    QObject::disconnect(c);

    REQUIRE(asked);
    CHECK(!playingInside);
    REQUIRE(isPlaying(*doc));
    CHECK(exec.execution_time().msec() >= 2000.);
    exec.request_stop();
    spin(300);
  });
}
