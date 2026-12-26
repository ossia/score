// The start marker of the root interval is where the document plays from,
// whichever way it is started: the global transport (the only play button shown
// when the root is displayed, OSC, remote control) as Space does.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>

#include <optional>

namespace
{
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  } while(t.elapsed() < ms);
}

Scenario::IntervalModel& root(score::Document& doc)
{
  return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).baseInterval();
}

struct play_result
{
  std::optional<TimeVal> requested;
  double playedMs{};
};

play_result play_global(const score::GUIApplicationContext& ctx, TimeVal marker)
{
  auto doc = score::test::new_document(ctx);
  REQUIRE(doc);
  REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
  auto& itv = root(*doc);
  itv.duration.setDefaultDuration(TimeVal::fromMsecs(20000.));
  itv.setStartMarker(marker);

  auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
  play_result res;
  auto con = QObject::connect(
      &exec, &Execution::ExecutionController::aboutToPlay,
      [&](const Scenario::IntervalModel& i, TimeVal t) {
    if(&i == &itv)
      res.requested = t;
  });

  exec.request_play_global(true);
  spin(600);
  REQUIRE(doc->context().plugin<Execution::DocumentPlugin>().isPlaying());
  res.playedMs = itv.duration.playPercentage() * itv.duration.defaultDuration().msec();

  exec.request_stop();
  spin(300);
  QObject::disconnect(con);
  return res;
}
}

TEST_CASE(
    "the global transport starts the root interval at its start marker",
    "[integration][execution][transport]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto marker = TimeVal::fromMsecs(8000.);
    const auto res = play_global(ctx, marker);
    REQUIRE(res.requested);
    CHECK(*res.requested == marker);
    // The playhead went on from the marker, not from the beginning
    CHECK(res.playedMs >= 8000.);
    CHECK(res.playedMs < 8000. + 3000.);
  });
}

TEST_CASE(
    "without a start marker the global transport starts at the beginning",
    "[integration][execution][transport]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto res = play_global(ctx, TimeVal::zero());
    REQUIRE(res.requested);
    CHECK(*res.requested == TimeVal::zero());
    CHECK(res.playedMs < 3000.);
  });
}

// Navigating while the score plays: the button that started the playback stays
// the one that pauses and resumes it, the only one showing a pause, and
// resuming, from wherever, resumes what played rather than moving it to a date
// of the interval now displayed.
TEST_CASE(
    "the playback started at the root stays the root's while navigating",
    "[integration][execution][transport][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = root(*doc);
    itv.duration.setDefaultDuration(TimeVal::fromMsecs(20000.));
    itv.setStartMarker(TimeVal::fromMsecs(8000.));

    Scenario::ProcessModel* scenar{};
    for(auto& p : itv.processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        scenar = s;
    REQUIRE(scenar);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(*scenar, TimeVal::fromMsecs(500), TimeVal::fromMsecs(6000), 0.4);
      m.commit();
    }
    box->setStartMarker(TimeVal::fromMsecs(1000.));

    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto& play = *ctx.actions.action<Actions::Play>().action();
    auto& playRoot = *ctx.actions.action<Actions::PlayGlobal>().action();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto playedMs = [&] {
      return itv.duration.playPercentage() * itv.duration.defaultDuration().msec();
    };

    presenter->setDisplayedInterval(&itv);
    exec.request_play_global(true);
    spin(400);
    REQUIRE(doc->context().plugin<Execution::DocumentPlugin>().isPlaying());

    // Inside the box: its button does not pause the root's playback
    presenter->setDisplayedInterval(box);
    spin(50);
    CHECK_FALSE(play.isEnabled());
    CHECK(playRoot.isEnabled());
    CHECK(playRoot.isChecked());
    // Only the root's shows a pause; the box's keeps its play
    CHECK(playRoot.text() == QObject::tr("Pause"));
    CHECK(play.text() == QObject::tr("Play"));
    // And their help says so
    CHECK(playRoot.statusTip().contains(QObject::tr("Pause the execution.")));
    CHECK(play.statusTip().contains(QObject::tr("Play the currently displayed interval.")));

    exec.request_play_global(false);
    spin(200);
    // Resumed through the play of the displayed interval, as /play does
    exec.request_play_from_localtree(true);
    spin(400);
    // The root went back to its own marker, not to the box's 1 s
    CHECK(playedMs() >= 7900.);
    // Still the root's playback
    CHECK_FALSE(play.isEnabled());
    CHECK(playRoot.isEnabled());

    // Back at the root: its button, and Space, pause it
    presenter->setDisplayedInterval(&itv);
    spin(50);
    CHECK(playRoot.isEnabled());
    CHECK(play.isEnabled());

    exec.request_stop();
    spin(300);
    presenter->setDisplayedInterval(box);
    spin(50);
    CHECK(play.isEnabled());
    CHECK(playRoot.isEnabled());
    CHECK_FALSE(play.isChecked());
    // Stopped: both say they play again
    CHECK(play.statusTip().contains(QObject::tr("Play the currently displayed interval.")));
    CHECK(playRoot.statusTip().contains(QObject::tr("Play the top-level score")));
    CHECK_FALSE(playRoot.statusTip().contains(QObject::tr("Pause")));
  });
}

TEST_CASE("Seeking while paused shows the new position", "[integration][execution][transport]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = root(*doc);
    itv.duration.setDefaultDuration(TimeVal::fromMsecs(20000.));
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto playedMs = [&] {
      return itv.duration.playPercentage() * itv.duration.defaultDuration().msec();
    };

    exec.request_play_global(true);
    spin(400);
    exec.request_play_global(false);
    spin(300);
    CHECK(playedMs() < 3000.);

    exec.on_transport(TimeVal::fromMsecs(12000.));
    spin(400);
    CHECK(playedMs() >= 11900.);
    CHECK(playedMs() < 12500.);

    exec.request_stop();
    spin(300);
  });
}
