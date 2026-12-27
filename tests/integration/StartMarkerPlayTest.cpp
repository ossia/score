// The start marker of the root interval is where the document plays from,
// whichever way it is started: the global transport (the only play button shown
// when the root is displayed, OSC, remote control) as Space does.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QToolBar>
#include <QToolButton>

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

TEST_CASE(
    "a button plays the displayed interval without waiting for its trigger",
    "[integration][execution][transport]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = root(*doc);
    itv.duration.setDefaultDuration(TimeVal::fromMsecs(20000.));
    Scenario::ProcessModel* scenar{};
    for(auto& p : itv.processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        scenar = s;
    REQUIRE(scenar);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& box
        = m.createBox(*scenar, TimeVal::fromMsecs(500), TimeVal::fromMsecs(6000), 0.4);
    auto& nested = m.createProcessInNewSlot<Scenario::ProcessModel>(box, {});
    auto& lead = m.createIntervalAfter(
        nested, nested.startEvent().states().front(), {TimeVal::fromMsecs(150), 0.4});
    auto& inner = m.createIntervalAfter(
        nested, lead.endState(), {TimeVal::fromMsecs(5000), 0.4});
    m.commit();
    auto& inside = Scenario::startTimeSync(inner, nested);
    inside.setActive(true);
    lead.duration.setRigid(false);
    lead.duration.setMinDuration(TimeVal::fromMsecs(150));
    lead.duration.setMaxInfinite(true);
    box.duration.setRigid(false);
    box.duration.setMinDuration(TimeVal::fromMsecs(250));
    box.duration.setMaxInfinite(true);
    auto& start = Scenario::startTimeSync(box, *scenar);
    auto& end = Scenario::endTimeSync(box, *scenar);
    start.setActive(false);

    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto& play = *ctx.actions.action<Actions::Play>().action();
    ctx.mainWindow->resize(1400, 800);
    ctx.mainWindow->show();
    const auto& actions = ctx.actions.get();
    const auto bypass = actions.find(score::ActionKey{"PlayWithoutTrigger"});
    REQUIRE(bypass != actions.end());
    auto& now = *bypass->second.action();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto button = [&](QAction& act) -> QToolButton* {
      for(auto* bar : ctx.mainWindow->findChildren<QToolBar*>())
        if(auto b = qobject_cast<QToolButton*>(bar->widgetForAction(&act)))
          return b;
      return nullptr;
    };
    const auto click = [&](QAction& act) {
      score::test::settle();
      auto* b = button(act);
      REQUIRE(b);
      REQUIRE(b->isVisible());
      REQUIRE(b->isEnabled());
      REQUIRE(!b->icon().isNull());
      const QPointF c = b->rect().center();
      for(auto t : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
      {
        QMouseEvent ev{t, c, b->mapToGlobal(c), Qt::LeftButton,
                       t == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {}};
        QApplication::sendEvent(b, &ev);
      }
      spin(700);
    };
    const auto played = [&] {
      return box.duration.playPercentage() * box.duration.defaultDuration().msec();
    };

    // Only for an interval that has a trigger at its start
    CHECK_FALSE(button(now));
    CHECK_FALSE(now.isEnabled());
    presenter->setDisplayedInterval(&box);
    CHECK_FALSE(button(now));
    end.setActive(true);
    CHECK_FALSE(button(now));
    start.setActive(true);
    CHECK(button(now));

    const auto& stack = doc->commandStack();
    const auto count = stack.size();
    const auto index = stack.currentIndex();
    click(play);
    REQUIRE(exec.execution_interval() == &box);
    CHECK(start.awaitingTrigger());
    CHECK(played() == 0.);
    CHECK_FALSE(now.isEnabled());
    ctx.actions.action<Actions::Stop>().action()->trigger();
    spin(300);
    CHECK(now.isEnabled());

    const auto before = toJson(itv);
    click(now);
    REQUIRE(exec.execution_interval() == &box);
    CHECK(played() > 100.);
    CHECK(start.active());
    CHECK_FALSE(start.awaitingTrigger());
    // The other one pauses it, and this one has nothing to do until it stops
    CHECK(play.isChecked());
    CHECK_FALSE(now.isEnabled());
    REQUIRE(inside.awaitingTrigger());
    CHECK(inner.duration.playPercentage() == 0.);
    REQUIRE(end.awaitingTrigger());
    click(play);
    CHECK_FALSE(play.isChecked());
    CHECK_FALSE(now.isEnabled());
    const auto paused = played();
    spin(100);
    CHECK(played() == paused);
    click(play);
    CHECK(play.isChecked());
    CHECK(played() > paused);
    CHECK_FALSE(now.isEnabled());
    inside.triggeredByGui();
    REQUIRE(score::test::wait_until([&] { return inner.duration.playPercentage() > 0.; }));
    CHECK(end.awaitingTrigger());
    end.triggeredByGui();
    REQUIRE(score::test::wait_until([&] { return !exec.has_execution(); }));
    ctx.actions.action<Actions::Stop>().action()->trigger();
    spin(300);
    CHECK(toJson(itv) == before);
    CHECK(start.active());
    CHECK(inside.active());
    CHECK(end.active());
    CHECK(stack.size() == count);
    CHECK(stack.currentIndex() == index);

    // The next one waits again
    click(play);
    CHECK(start.awaitingTrigger());
    CHECK(played() == 0.);
    ctx.actions.action<Actions::Stop>().action()->trigger();
    spin(300);

    presenter->setDisplayedInterval(&itv);
    CHECK_FALSE(button(now));
    CHECK_FALSE(now.isEnabled());
    presenter->setDisplayedInterval(&box);
    CHECK(button(now));
    ctx.docManager.setCurrentDocument(ctx, nullptr);
    CHECK_FALSE(button(now));
    start.setActive(false);
    start.setActive(true);
    CHECK_FALSE(button(now));
    ctx.docManager.setCurrentDocument(ctx, doc);
    CHECK(button(now));
    start.setActive(false);
    CHECK_FALSE(button(now));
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
