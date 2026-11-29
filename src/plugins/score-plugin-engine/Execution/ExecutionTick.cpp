#include <Process/ExecutionCommand.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioTick.hpp>
#include <Audio/Settings/Model.hpp>
#if __has_include(<Audio/JackInterface.hpp>)
#include <Audio/JackInterface.hpp>
#endif

#include <ossia/sync/hub.hpp>
#include <ossia/sync/jack_endpoint.hpp>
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

#include <QElapsedTimer>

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
    followJackTransport(plug);
  }

  ~AudioTickHelper()
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    m_scenar->cleanup();
    auto& q = m_context->m_execQueue;
    if(m_jackBinding)
      q.enqueue([hub = m_context->syncHub, b = m_jackBinding] { hub->remove(b.get()); });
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
    m_tick(t.frames, t.seconds);
  }

  //! With the JACK transport in client mode the root interval follows it, as
  //! a source on the engine's clock
  void followJackTransport(Execution::DocumentPlugin& plug)
  {
#if defined(OSSIA_SYNC_JACK) && defined(OSSIA_AUDIO_JACK)
    const auto& app = plug.context().doc.app;
    auto& audio = app.settings<Audio::Settings::Model>();
    if(audio.getDriver() != Audio::JackFactory::static_concreteKey()
       || score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>().jackTransport()
              != Audio::Settings::ExternalTransport::Client)
      return;
    for(auto& f : app.interfaces<Audio::AudioFactoryList>())
    {
      if(auto jack = dynamic_cast<Audio::JackFactory*>(&f))
      {
        if(auto client = jack->acquireClient(); client && client->client)
        {
          m_jack = std::make_shared<ossia::sync::jack_endpoint>(client, true, false);
          m_jackBinding = std::make_shared<ossia::sync::binding>();
          m_jackBinding->interval = &m_itv;
          m_jackBinding->ep = m_jack;
          m_jackBinding->role = ossia::sync::binding_role::follow;
          m_context->m_execQueue.enqueue(
              [hub = m_context->syncHub, b = m_jackBinding] { hub->add(b); });
        }
        return;
      }
    }
#endif
  }

  ossia::sync::tick_info syncTick(const ossia::audio_tick_state& t) const noexcept
  {
    return {t.host_time_ns, int(t.frames), double(m_context->execState->sampleRate)};
  }

  void main(const ossia::audio_tick_state& in) const
  try
  {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    const ossia::audio_tick_state t = Audio::withHostTime(in);
    m_context->execState->host_time_ns = t.host_time_ns;
    // Match the audio_protocol with the actual I/O
    m_proto->setup_buffers(t);

    if(waitForStart(t))
      return;

    const ossia::sync::tick_info sync_tick = syncTick(t);
    for(auto act : m_actions)
      act->beforeTick(t, m_itv);
    if(m_jack)
      m_jack->audio_in(t, sync_tick);
    m_context->syncHub->start_tick(sync_tick);

    // Counting in: the score starts once the actions let it
    bool held = false;
    if(!t.position_in_frames)
      for(auto act : m_actions)
        held = held || act->holds();
    if(!held)
      main_tick(t);

    m_context->syncHub->end_tick(sync_tick);
    for(auto act : m_actions)
      act->afterTick(t, m_itv);
  }
  catch(...)
  {
  }

  //! Before a scheduled start: silence, and the score does not move. On the
  //! buffer it falls in, the score starts at its sample.
  bool waitForStart(const ossia::audio_tick_state& t) const
  try
  {
    const int64_t start = m_context->scheduledStart.load(std::memory_order_acquire);
    const auto rate = double(m_context->execState->sampleRate);
    const int64_t now = t.host_time_ns;
    if(start == 0 || rate <= 0.)
      return false;

    const int64_t end = now + int64_t(double(t.frames) / rate * 1e9);
    if(start >= end)
    {
      for(int c = 0; c < t.n_out; c++)
        std::fill_n(t.outputs[c], t.frames, 0.f);
      const ossia::sync::tick_info sync_tick = syncTick(t);
      for(auto act : m_actions)
        act->startTick(t);
      m_context->syncHub->start_tick(sync_tick);
      m_context->syncHub->end_tick(sync_tick);
      for(auto act : m_actions)
        act->endTick(t);
      return true;
    }

    if(start > now)
      m_context->execState->pending_start_frame
          = int32_t(std::llround(double(start - now) * rate * 1e-9));
    m_context->scheduledStart.store(0, std::memory_order_release);
    return false;
  }
  catch(...)
  {
    return false;
  }

  std::shared_ptr<Execution::BaseScenarioElement> m_scenar;
  std::shared_ptr<Execution::DocumentPlugin::ContextData> m_context;

  ossia::time_interval& m_itv;
  smallfun::function<void(unsigned long, double), 128> m_tick;
  std::shared_ptr<ossia::audio_protocol> m_proto;
  std::vector<ExecutionAction*> m_actions;
  //! The engine that runs this tick, to wait for it at teardown
  std::weak_ptr<ossia::audio_engine> m_engine;

  std::shared_ptr<ossia::sync::endpoint> m_jack;
  std::shared_ptr<ossia::sync::binding> m_jackBinding;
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
  int i = 0;
  QPointer<Execution::DocumentPlugin> plugPtr = &plug;
  return [helper = std::make_shared<AudioTickHelper>(opt, plug, scenar), plugPtr,
          i](const ossia::audio_tick_state& t) mutable {
    Audio::execution_status.store(ossia::transport_status::playing);
    Audio::execution_samples.fetch_add(t.frames, std::memory_order_release);

    helper->clearBuffers(t);
    helper->dequeueCommands();

    auto& bench = *helper->m_context->bench;
    if(i % 50 == 0)
    {
      bench.measure = true;
      auto t0 = std::chrono::steady_clock::now();

      helper->main(t);

      auto t1 = std::chrono::steady_clock::now();
      auto total = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
#if !defined(_MSC_VER)
      //FIXME: MSVC unordered_map isn't move noexcept so it does not work here in Debug
      helper->m_context->m_editionQueue.enqueue([plugPtr, bench, total]() mutable {
        if(plugPtr)
          plugPtr->slot_bench(std::move(bench), total);
      });
#endif

      for(auto& p : bench)
      {
        p.second = {};
      }
    }
    else
    {
      bench.measure = false;

      helper->main(t);
    }

    i++;
  };
}
}
