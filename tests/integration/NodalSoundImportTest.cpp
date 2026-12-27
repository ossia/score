#include <Process/Execution/LoopUpdates.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <score/model/ComponentUtils.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>

#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

namespace
{
// Observe just the host's writes, independently of Sound's material transaction.
struct LoopProbe final : ossia::node_process
{
  LoopProbe()
      : node_process{std::make_shared<ossia::nodes::forward_node>()}
  {
  }
  ossia::time_value offset() const { return m_start_offset; }
};
}

TEST_CASE(
    "Nodal and interval hosts leave loop bounds to Sound",
    "[integration][nodal][media][sound][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("take.wav");
    score::test::write_ramp_wav(path, 48000, 48000);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* clip = qobject_cast<Media::Sound::ProcessModel*>(
        score::test::add_process(*doc, score::test::sound_process_uuid, path));
    REQUIRE(clip);
    auto& scenario = score::test::base_scenario(*doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);

    const auto& context = plug.context();
    QObject receiver;
    const auto checkHost = [&](Process::ProcessModel& model, bool ownsUpdates) {
      model.setLoops(true);
      model.setLoopDuration(TimeVal::fromMsecs(500));
      model.setStartOffset(TimeVal::fromMsecs(250));
      auto probe = std::make_shared<LoopProbe>();
      Execution::setupLoopUpdates(model, probe, context, &receiver);
      const ossia::time_value none{};
      REQUIRE(probe->loops() == !ownsUpdates);
      REQUIRE(
          probe->loop_duration()
          == (ownsUpdates ? none : context.time(model.loopDuration())));
      REQUIRE(
          probe->offset() == (ownsUpdates ? none : context.time(model.startOffset())));

      model.setLoops(false);
      model.setLoopDuration(TimeVal::fromMsecs(1000));
      model.setStartOffset(TimeVal::zero());
      score::test::run_exec(plug);
      CHECK(!probe->loops());
      CHECK(
          probe->loop_duration()
          == (ownsUpdates ? none : context.time(TimeVal::fromMsecs(1000))));
      CHECK(probe->offset() == none);
    };
    checkHost(*clip, true);
    checkHost(scenario, false);

    // Its own process has them from the start, before any command runs
    clip->setLoops(true);
    clip->setLoopDuration(TimeVal::fromMsecs(500));
    plug.reload(true, score::test::base_interval(*doc));
    auto* comp = score::findComponent<Execution::ProcessComponent>(clip->components());
    REQUIRE(comp);
    CHECK(comp->OSSIAProcess().loops());
    CHECK(
        comp->OSSIAProcess().loop_duration()
        == plug.context().time(TimeVal::fromMsecs(500)));
    plug.clear();
  });
}
