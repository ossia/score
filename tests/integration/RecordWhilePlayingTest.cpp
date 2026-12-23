// A recording armed with "play while recording" whose first message comes
// while playback already runs keeps that playback running, and is told that
// playback started.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>

namespace
{
using score::test::spin;
}

TEST_CASE(
    "the first recorded message while playing leaves the playback running",
    "[integration][execution][recording][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

    int started = 0;
    QObject::connect(
        &exec, &Execution::ExecutionController::playStarted, &exec,
        [&] { started++; });

    exec.request_play_global(true);
    spin(200);
    CHECK(started == 1);
    const auto before = exec.execution_time();

    // What Recording::ApplicationPlugin does on the first message
    exec.on_record(TimeVal::zero());
    spin(200);
    CHECK(started == 1);
    CHECK(exec.execution_time() > before);

    exec.request_stop();
    spin(200);
  });
}

TEST_CASE(
    "playing again right after a stop keeps the interval executing",
    "[integration][execution][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

    exec.request_play_global(true);
    spin(200);
    REQUIRE(root.executing());
    exec.request_stop();
    exec.request_play_global(true);
    spin(300);
    CHECK(root.executing());
    const auto before = exec.execution_time();
    spin(200);
    CHECK(exec.execution_time() > before);

    exec.request_stop();
    spin(200);
    CHECK(!root.executing());
  });
}

TEST_CASE(
    "a recording that starts playback announces it for its own document",
    "[integration][execution][recording][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    // A document played, stopped and closed
    {
      auto* first = score::test::new_document(ctx);
      REQUIRE(first);
      exec.request_play_global(true);
      spin(300);
      exec.request_stop();
      spin(300);
      ctx.docManager.forceCloseDocument(ctx, *first);
      spin(100);
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const Scenario::IntervalModel* announced{};
    auto c = QObject::connect(
        &exec, &Execution::ExecutionController::aboutToPlay,
        [&](const Scenario::IntervalModel& root, TimeVal) { announced = &root; });

    // What Recording::ApplicationPlugin does on the first message
    exec.on_record(TimeVal::zero());
    spin(300);
    CHECK(announced == &score::test::base_interval(*doc));
    QObject::disconnect(c);
    exec.request_stop();
    spin(200);
  });
}
