// What remote controllers (MCU, WebSocket remote) are told of the transport:
// the bar, beat and subdivision of the time signatures, not a constant.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/TimeSignatureMap.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <RemoteControl/RemoteControlProvider.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_all.hpp>

#include <cmath>

TEST_CASE("remote controllers get the bar and the beat", "[remote][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Scenario::TimeSignatureMap sigs;
    sigs[TimeVal::zero()] = ossia::time_signature{3, 4};
    root.setTimeSignatureMap(sigs);
    root.setHasTimeSignature(true);

    auto& providers = ctx.interfaces<Process::RemoteControlProviderList>();
    REQUIRE(!providers.empty());
    auto& provider = *providers.begin();
    auto rc = provider.make(doc->context());
    REQUIRE(rc);
    double bar{}, beat{}, sub{};
    double first_bar{-1.};
    QObject::connect(
        rc.get(), &Process::RemoteControlInterface::transportChanged,
        [&](ossia::time_value, double b, double q, double s, double) {
      if(first_bar < 0.)
        first_bar = b;
      bar = b;
      beat = q;
      sub = s;
    });

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 2300)
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    const double played = exec.execution_time().msec() / 1000.;
    const double at_bar = bar, at_beat = beat, at_sub = sub;
    exec.request_stop();
    QElapsedTimer t2;
    t2.start();
    while(t2.elapsed() < 300)
      QApplication::processEvents(QEventLoop::AllEvents, 5);

    // 3/4 at 120: a bar is 1.5 s, a beat 0.5 s
    INFO("played " << played << " bar " << at_bar << " beat " << at_beat << " sub " << at_sub);
    REQUIRE(first_bar >= 0.);
    CHECK(at_bar == 2.);
    CHECK(at_beat == double(int(std::fmod(played, 1.5) / 0.5) + 1));
    CHECK(at_sub >= 1.);
    CHECK(at_sub <= 4.);
    provider.release(doc->context(), rc);
  });
}
