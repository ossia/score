#include <Process/ExecutionCommand.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioTick.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <ossia/audio/audio_protocol.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph/tick_setup.hpp>
#include <ossia/editor/scenario/execution_log.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <Transport/TransportInterface.hpp>

#include <Execution/Profiler/Profiler.hpp>

#include <QElapsedTimer>

#include <algorithm>

namespace Execution
{

namespace
{
struct AudioTickHelper
{
#if defined(OSSIA_EXECUTION_LOG)
  std::shared_ptr<ossia::on_destruct> log_context
      = std::make_shared<ossia::on_destruct>(ossia::g_exec_log.init());
#endif
  AudioTickHelper(
      ossia::tick_setup_options opt, Execution::DocumentPlugin& plug,
      const std::shared_ptr<Execution::BaseScenarioElement>& scenar)
      : m_scenar{scenar}
      , m_context{plug.contextData()}
      , m_itv{*scenar->baseInterval().OSSIAInterval()}
      , m_proto{plug.audioProto()}
      , m_actions{plug.actions()}
      , m_engine{plug.context()
                     .doc.app.guiApplicationPlugin<Audio::ApplicationPlugin>()
                     .audio}
  {
    m_tick = ossia::make_tick(
        opt, *m_context->execState, *m_context->execGraph, m_itv, scenar->baseScenario(),
        plug.executionController().transport().transportUpdateFunction());

    for(Execution::ExecutionAction& act :
        plug.context().doc.app.interfaces<Execution::ExecutionActionList>())
    {
      m_actions.push_back(&act);
    }
  }

  ~AudioTickHelper()
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    m_scenar->cleanup();
    auto& q = m_context->m_execQueue;
    // Who gets to release the graph: the audio thread, by running the command
    // below, or this destructor, if the wait below gives up first.
    enum release_state : int
    {
      Pending,
      Running,
      Done,
      Abandoned
    };
    auto release = std::make_shared<std::atomic_int>(Pending);
    // Weak: this command sits in the ContextData's own queue; if never run, a
    // strong reference would keep the ContextData alive through that queue.
    q.enqueue([weak_ctx = std::weak_ptr{m_context}, graph = m_context->execGraph,
               release]() mutable {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      int expected = Pending;
      if(!release->compare_exchange_strong(expected, Running))
        return;
      auto ctx = weak_ctx.lock();
      if(ctx)
      {
        // FIXME this frees the graph nodes in the audio thread,
        // should do it in exec thread.
        // FIXME why not just move all the structures back to the main thread the moment we hit stop?
        graph->clear();
        ctx->m_gcQueue.enqueue(gc(std::move(graph), std::move(ctx)));
      }
      *release = Done;
    });
    m_context->execGraph.reset();

    auto ptr = std::make_shared<std::atomic_bool>();
    q.enqueue([ptr] { *ptr = true; });
    m_scenar.reset();

    // The teardown queued above reads the devices the ports are bound to, and
    // whoever stops the execution may destroy them as soon as this returns: a
    // closing document closes its devices right after. The audio thread runs
    // the queue once per buffer, so the wait is measured in buffers, not in
    // spins: a fast machine spins through any fixed count within one large
    // buffer. A stopped engine runs nothing, so there is nothing to wait for.
    const auto engine = m_engine.lock();
    if(engine && engine->running())
    {
      const auto& st = *m_context->execState;
      const double buffer_ms
          = st.sampleRate > 0 ? 1000. * st.bufferSize / st.sampleRate : 0.;
      const qint64 timeout_ms = 1000 + qint64(8. * buffer_ms);
      QElapsedTimer t;
      t.start();
      while(!*ptr && t.elapsed() < timeout_ms && engine->running())
      {
        std::this_thread::yield();
        m_context->processEditCommands();
      }
      if(!*ptr)
        qDebug() << "Execution: the audio thread did not run the teardown in time";
    }
    // The wait gave up: take the release command back from the audio thread,
    // or, if it is running now, let it finish so the drain below sees its gc.
    if(!*ptr)
    {
      int expected = Pending;
      if(!release->compare_exchange_strong(expected, Abandoned))
        while(release->load() != Done)
          std::this_thread::yield();
    }

    // Once more after seeing *ptr: the release may have left gc(graph, ctx) in
    // the GC queue, a strong reference that would keep the ContextData alive.
    m_context->processEditCommands();
    m_context.reset();
  }

  void clearBuffers(const ossia::audio_tick_state& t) const
  {
    // Clear buffers as some APIs are nastyyyy
    for(int chan = 0; chan < t.n_out; chan++)
    {
      float* c = t.outputs[chan];
      for(std::size_t i = 0; i < t.frames; i++)
      {
        c[i] = 0.f;
      }
    }
  }

  void dequeueCommands() const
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    // Run some commands if they have been submitted.
    Execution::ExecutionCommand c;
    while(m_context->m_execQueue.try_dequeue(c))
    {
      try
      {
        c();
        m_context->m_gcQueue.enqueue(gc(std::move(c)));
      }
      catch(...)
      {
      }
    }
  }

  void main_tick(const ossia::audio_tick_state& t) const
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    // TODO this means that transport isn't visible until we play again
    if(t.status && *t.status != ossia::transport_status::playing)
      return;

    // Transport if necessary
    if(t.position_in_frames)
    {
      auto cur = *t.position_in_frames;
      if(m_prev_frame)
      {
        auto prev = *m_prev_frame;
        if(prev + t.frames == cur)
        {
          // Normal playback
          m_tick(t.frames, t.seconds);
        }
        else if(prev == cur)
        {
          // Pause, do not advance the score execution
        }
        else
        {
          // transport
          // TODO here we must multiply by root_tempo / tempo  ... if we have  a fixed tempo !
          // If we have a tempo map we have to integrate over it to compute which logical duration
          // maps to which physical duration.
          const auto flicks = cur * m_context->execState->samplesToModelRatio;
          m_itv.transport(ossia::time_value{int64_t(flicks)});

          m_tick(t.frames, t.seconds);
        }
      }
      else
      {
        // first time this is called, m_prev_frame not initialized yet
        if(cur != 0)
        {
          // transport to pur ourselves aligned with the global clock
          const auto flicks = cur * m_context->execState->samplesToModelRatio;
          m_itv.transport(ossia::time_value{int64_t(flicks)});
        }

        m_tick(t.frames, t.seconds);
      }
      m_prev_frame = *t.position_in_frames;
    }
    else
    {
      // No transport information, normal playback
      m_tick(t.frames, t.seconds);
    }
  }

  void main(const ossia::audio_tick_state& t) const
  try
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    // Match the audio_protocol with the actual I/O
    m_proto->setup_buffers(t);

    // The actual tick
    for(auto act : m_actions)
      act->startTick(t);

    // Counting in: the score starts once the actions let it
    bool held = false;
    if(!t.position_in_frames)
      for(auto act : m_actions)
        held = held || act->holds();
    if(!held)
      main_tick(t);

    for(auto act : m_actions)
      act->endTick(t);
  }
  catch(...)
  {
  }

  std::shared_ptr<Execution::BaseScenarioElement> m_scenar;
  std::shared_ptr<Execution::DocumentPlugin::ContextData> m_context;

  ossia::time_interval& m_itv;
  smallfun::function<void(unsigned long, double), 128> m_tick;
  std::shared_ptr<ossia::audio_protocol> m_proto;
  std::vector<ExecutionAction*> m_actions;
  //! The engine that runs this tick, to wait for it at teardown
  std::weak_ptr<ossia::audio_engine> m_engine;

  mutable std::optional<uint64_t> m_prev_frame;
};
}

Audio::tick_fun makeExecutionTick(
    ossia::tick_setup_options opt, Execution::DocumentPlugin& plug,
    const std::shared_ptr<Execution::BaseScenarioElement>& scenar)
{
  return [helper = std::make_shared<AudioTickHelper>(opt, plug, scenar)](
             const ossia::audio_tick_state& t) {
    Audio::execution_status.store(ossia::transport_status::playing);
    Audio::execution_samples.fetch_add(t.frames, std::memory_order_release);

    helper->clearBuffers(t);
    helper->dequeueCommands();
    helper->main(t);
  };
}

Audio::tick_fun makeBenchmarkTick(
    ossia::tick_setup_options opt, Execution::DocumentPlugin& plug,
    const std::shared_ptr<Execution::BaseScenarioElement>& scenar)
{
  return [helper = std::make_shared<AudioTickHelper>(opt, plug, scenar),
          spikeFraction = plug.profiler().audioSpikeFraction(),
          channel = plug.benchChannel()](const ossia::audio_tick_state& t) mutable {
    Audio::execution_status.store(ossia::transport_status::playing);
    Audio::execution_samples.fetch_add(t.frames, std::memory_order_release);

    helper->dequeueCommands();

    auto& bench = *helper->m_context->bench;
    bench.measure = true;
    const auto t0 = std::chrono::steady_clock::now();
    helper->main(t);
    const auto t1 = std::chrono::steady_clock::now();
    const int64_t total
        = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();

    const double rate = helper->m_context->execState->sampleRate;
    const double budget = rate > 0. ? 1e9 * double(t.frames) / rate : 0.;

    if(auto* report = channel ? channel->current() : nullptr)
    {
      report->nodes.reserve(bench.size());
      for(auto& [node, ns] : bench)
      {
        if(!ns)
          continue;
        auto& acc = report->nodes[node];
        acc.sum += *ns;
        acc.max = std::max(acc.max, *ns);
        acc.count++;
      }

      const double fraction = spikeFraction->load(std::memory_order_relaxed);
      if(fraction > 0. && t.frames >= 32 && total > fraction * budget
         && report->spikeCount < AudioBenchReport::maxSpikes)
      {
        auto& spike = report->spikes[report->spikeCount++];
        spike.totalNs = total;
        spike.budgetNs = budget;
        spike.count = 0;
        for(auto& [node, ns] : bench)
        {
          if(!ns || *ns <= 0)
            continue;
          int pos = spike.count;
          while(pos > 0 && spike.nodes[pos - 1].second < *ns)
            pos--;
          if(pos >= AudioBenchReport::Spike::maxNodes)
            continue;
          const int last = std::min(spike.count, AudioBenchReport::Spike::maxNodes - 1);
          for(int k = last; k > pos; k--)
            spike.nodes[k] = spike.nodes[k - 1];
          spike.nodes[pos] = {node, *ns};
          spike.count = std::min(spike.count + 1, AudioBenchReport::Spike::maxNodes);
        }
      }

      report->tickSum += total;
      report->tickMax = std::max(report->tickMax, total);
      report->budgetNs += budget;
      if(++report->ticks >= 50)
        channel->publish();
    }

    for(auto& p : bench)
      p.second = {};
  };
}
}
