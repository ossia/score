#include <Process/Execution/LoopUpdates.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Media/Sound/SoundModel.hpp>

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
    "Nodal and interval hosts leave replacement loop bounds to Sound",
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
      REQUIRE(probe->loops());
      REQUIRE(probe->loop_duration() == context.time(model.loopDuration()));
      REQUIRE(probe->offset() == context.time(model.startOffset()));

      model.setLoops(false);
      model.setLoopDuration(TimeVal::fromMsecs(1000));
      model.setStartOffset(TimeVal::zero());
      score::test::run_exec(plug);
      CHECK(probe->loops() == ownsUpdates);
      CHECK(
          probe->loop_duration()
          == context.time(TimeVal::fromMsecs(ownsUpdates ? 500 : 1000)));
      CHECK(probe->offset() == context.time(TimeVal::fromMsecs(ownsUpdates ? 250 : 0)));
    };
    checkHost(*clip, true);
    checkHost(scenario, false);
    plug.clear();
  });
}
