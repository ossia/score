// A sound process told that it will be started again while it plays: its engine
// node gets a second stretcher, made ready by the task pool before each start.
#include <Process/ExecutionSetup.hpp>

#include <Media/Sound/SoundComponent.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/nodes/sound.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#if defined(OSSIA_ENABLE_RUBBERBAND)
TEST_CASE("A restartable sound starts again on a stretcher made ready", "[media][sound][exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("clip 90bpm.wav");
    score::test::write_ramp_wav(path, 48000, 48000 * 4);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto* sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        score::test::base_interval(*doc),
        Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), path));
    m.commit();
    REQUIRE(sound);
    sound->setNativeTempo(90.);
    sound->setStretchMode(ossia::audio_stretch_mode::RubberBandStandardHQ);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    QApplication::processEvents();
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());

    std::shared_ptr<Execution::ProcessComponent> component;
    for(const auto& [id, c] : plug.baseScenario()->baseInterval().processes())
      if(&c->process() == sound)
        component = c;
    REQUIRE(component);
    const auto node = std::dynamic_pointer_cast<ossia::sound_node>(component->node);
    REQUIRE(node);
    // An ordinary sound keeps none.
    CHECK_FALSE(node->m_resampler.spare());

    component->setRestartable(true);
    QApplication::processEvents();
    score::test::run_exec(plug);
    REQUIRE(component->node == node);
    REQUIRE(node->m_resampler.spare());
    CHECK(node->requested_tokens.capacity() >= ossia::graph_node::split_requests);

    const auto ready = [&] {
      const auto* spare = node->m_resampler.spare();
      QElapsedTimer t;
      t.start();
      while(spare->first->state != ossia::stretcher_spare::ready && t.elapsed() < 8000)
        QApplication::processEvents(QEventLoop::AllEvents, 5);
      return spare->first->state == ossia::stretcher_spare::ready;
    };

    auto& st = *plug.context().execState;
    auto& itv = *plug.baseScenario()->baseInterval().OSSIAInterval();
    const ossia::time_value end{int64_t(1e5 * ossia::flicks_per_second<double>)};
    itv.set_min_duration(end);
    itv.set_nominal_duration(end);
    itv.set_max_duration(end);
    ossia::buffer_tick tick{
        st, *plug.context().execGraph, plug.baseScenario()->baseScenario(),
        ossia::transport_info_fun{}};
    int64_t frames{};
    const int buffer = std::min(st.bufferSize, 256);
    const auto play = [&](bool start) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      if(start)
      {
        if(itv.running())
          itv.stop();
        itv.start_and_tick();
      }
      for(int i = 0; i < 4; i++, frames += buffer)
        tick(buffer, double(frames) / st.sampleRate);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };

    for(uint32_t i = 0; i < 4; i++)
    {
      REQUIRE(ready());
      play(true);
      INFO(i);
      // The first start was prepared before the sound went to the engine.
      CHECK(node->m_resampler.spare()->taken == i);
      CHECK(node->m_resampler.spare()->missed == 0);
    }

    component->setRestartable(false);
    QApplication::processEvents();
    score::test::run_exec(plug);
    CHECK_FALSE(node->m_resampler.spare());

    component.reset();
    plug.clear();
    QApplication::processEvents();
  });
}
#endif

TEST_CASE("A process with a short loop has room for each pass of a buffer", "[exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* automation = score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(automation);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    QApplication::processEvents();
    score::test::run_exec(plug);

    ossia::node_ptr node;
    for(const auto& [id, c] : plug.baseScenario()->baseInterval().processes())
      if(&c->process() == automation)
        node = c->node;
    REQUIRE(node);
    const auto usual = ossia::token_request_vec{}.capacity();
    CHECK(node->requested_tokens.capacity() == usual);

    // A tenth of a buffer
    const auto& st = *plug.context().execState;
    automation->setLoopDuration(
        TimeVal::fromMsecs(100. * st.setupBufferSize() / st.sampleRate));
    automation->setLoops(true);
    QApplication::processEvents();
    score::test::run_exec(plug);
    CHECK(node->requested_tokens.capacity() >= 20);

    node.reset();
    plug.clear();
    QApplication::processEvents();
  });
}
