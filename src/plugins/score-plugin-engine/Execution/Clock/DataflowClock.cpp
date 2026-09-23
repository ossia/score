#include "DataflowClock.hpp"

#include <Execution/Clock/ManualClock.hpp>

#include <Device/Protocol/DeviceInterface.hpp>

#include <Process/ExecutionAction.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioTick.hpp>
#include <Audio/Settings/Model.hpp>
#include <Execution/ExecutionTick.hpp>
#include <Execution/Settings/ExecutorModel.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/detail/flicks.hpp>

#include <flicks.h>
namespace Dataflow
{
Clock::Clock(const Execution::Context& ctx, bool stepping)
    : Execution::Clock{ctx}
    , m_default{ctx}
    , m_audio{context.doc.app.guiApplicationPlugin<Audio::ApplicationPlugin>()}
    , m_plug{context.doc.plugin<Execution::DocumentPlugin>()}
    , m_stepping{stepping}
{
}

Clock::~Clock() { }

void Clock::play_impl(const TimeVal& t)
{
  m_paused = false;

  m_default.play(t, *this->scenario);

  auto tick = m_plug.settings.getTick();
  auto commit = m_plug.settings.getCommit();

  ossia::tick_setup_options opt;
  if(tick == Execution::Settings::TickPolicies{}.Buffer)
    opt.tick = ossia::tick_setup_options::Buffer;
  else if(tick == Execution::Settings::TickPolicies{}.ScoreAccurate)
    opt.tick = ossia::tick_setup_options::ScoreAccurate;
  else if(tick == Execution::Settings::TickPolicies{}.Precise)
    opt.tick = ossia::tick_setup_options::Precise;

  if(commit == Execution::Settings::CommitPolicies{}.Default)
    opt.commit = ossia::tick_setup_options::Default;
  else if(commit == Execution::Settings::CommitPolicies{}.Ordered)
    opt.commit = ossia::tick_setup_options::Ordered;
  else if(commit == Execution::Settings::CommitPolicies{}.Priorized)
    opt.commit = ossia::tick_setup_options::Priorized;
  else if(commit == Execution::Settings::CommitPolicies{}.Merged)
    opt.commit = ossia::tick_setup_options::Merged;
  else if(commit == Execution::Settings::CommitPolicies{}.MergedThreaded)
    opt.commit = ossia::tick_setup_options::MergedThreaded;
  else if(commit == Execution::Settings::CommitPolicies{}.DirectThreaded)
    opt.commit = ossia::tick_setup_options::DirectThreaded;

  if(m_plug.settings.getBench() && m_plug.contextData()->bench)
  {
    m_play_tick = Execution::makeBenchmarkTick(opt, m_plug, this->scenario);
  }
  else
  {
    m_play_tick = Execution::makeExecutionTick(opt, m_plug, this->scenario);
  }

  auto& app = this->context.doc.app;
  std::vector<Execution::ExecutionAction*> actions;
  for(Execution::ExecutionAction& act : app.interfaces<Execution::ExecutionActionList>())
  {
    actions.push_back(&act);
  }
  m_pause_tick = [ctx = std::weak_ptr{m_plug.contextData()},
                  actions](const ossia::audio_tick_state& t) {
    Audio::execution_status.store(ossia::transport_status::stopped);
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);

    for(int chan = 0; chan < t.n_out; chan++)
    {
      float* c = t.outputs[chan];
      for(std::size_t i = 0; i < t.frames; i++)
      {
        c[i] = 0.f;
      }
    }

    try
    {
      for(auto act : actions)
        act->startTick(t);
      for(auto act : actions)
        act->endTick(t);
    }
    catch(...)
    {
    }
    // Run some commands if they have been submitted.
    if(auto context = ctx.lock())
    {
      Execution::ExecutionCommand c;
      while(context->m_execQueue.try_dequeue(c))
      {
        try
        {
          c();
          context->m_gcQueue.enqueue(Execution::gc(std::move(c)));
        }
        catch(...)
        {
        }
      }

      context->m_gcQueue.enqueue(Execution::gc(std::move(context)));
    }
  };

  {
    auto& st = *m_plug.contextData()->execState;
    int ins{}, outs{};
    if(auto e = m_audio.audio.get())
    {
      ins = e->effective_inputs;
      outs = e->effective_outputs;
    }
    m_gate = std::make_shared<Execution::ManualClock::StepGate>(
        ossia::audio_engine::fun_type{m_play_tick}, st.bufferSize, st.sampleRate, ins,
        outs);
  }

  if(Execution::Clock::steppingRequested(context.doc.document))
    m_stepping = true;

  resume_impl();
}

ossia::audio_engine::fun_type Clock::runningTick() const
{
  if(m_stepping && m_gate)
    return [gate = m_gate](const ossia::audio_tick_state& t) { gate->run(t); };
  return ossia::audio_engine::fun_type{m_play_tick};
}

void Clock::setTick(ossia::audio_engine& e, ossia::audio_engine::fun_type&& t)
{
  // set_tick() waits for the audio thread to leave the tick it is in: a gate
  // lingering for its next step would hold it for the whole linger.
  if(m_gate)
    m_gate->release();
  e.set_tick(std::move(t));
  if(m_gate)
    m_gate->arm();
}

bool Clock::setStepping(bool stepping)
{
  if(!m_gate)
    return false;
  if(stepping == m_stepping)
    return true;

  m_stepping = stepping;
  if(!m_paused)
  {
    if(auto e = m_audio.audio.get())
      setTick(*e, runningTick());
  }
  return true;
}

bool Clock::stepping() const noexcept
{
  return m_stepping;
}

bool Clock::stepTo(double seconds)
{
  if(!m_gate || m_paused)
    return false;
  if(!m_stepping && !setStepping(true))
    return false;
  auto e = m_audio.audio.get();
  if(!e)
    return false;
  return m_gate->waitFor(m_gate->samplesAt(seconds), *e);
}

double Clock::steppedSeconds() const noexcept
{
  if(!m_gate)
    return 0.;
  return m_gate->done.load(std::memory_order_acquire) / m_gate->sampleRate;
}

void Clock::pause_impl()
{
  m_paused = true;
  if(auto e = m_audio.audio.get())
    setTick(*e, ossia::audio_engine::fun_type{m_pause_tick});
  m_default.pause(*this->scenario);
}

void Clock::resume_impl()
{
  auto e = m_audio.audio.get();
  if(!e)
    return;

  m_paused = false;
  m_default.resume(*this->scenario);

  Execution::resetGainRamps(m_plug);
  setTick(*e, runningTick());
}

void Clock::stop_impl()
{
  m_paused = false;

  if(auto e = m_audio.audio.get())
    setTick(*e, ossia::audio_engine::fun_type{m_pause_tick});

  m_default.stop(*this->scenario);
  m_plug.finished();
  scenario.reset();
}

bool Clock::paused() const
{
  return m_paused;
}

std::unique_ptr<Execution::Clock> ClockFactory::make(const Execution::Context& ctx)
{
  return std::make_unique<Clock>(ctx);
}

Execution::time_function
ClockFactory::makeTimeFunction(const score::DocumentContext& ctx) const
{
  return [=](const TimeVal& v) -> ossia::time_value {
    return v;
    /*
    // Go from milliseconds to flicks
    // 1000 ms = sr samples
    // x ms    = k samples
    return v.infinite() ? ossia::Infinite
                        : ossia::time_value{int64_t(std::llround(v.msec() *
    ossia::flicks_per_millisecond<double>))};
                        */
  };
}

Execution::reverse_time_function
ClockFactory::makeReverseTimeFunction(const score::DocumentContext& ctx) const
{
  return [=](const ossia::time_value& v) -> TimeVal {
    return v;
    /*
    static const constexpr double ratio = 1. /
    ossia::flicks_per_millisecond<double>;

    return v.infinite() ? TimeVal::infinite()
                        : TimeVal::fromMsecs(v.impl * ratio);
    */
  };
}

QString ClockFactory::prettyName() const
{
  return QObject::tr("Audio");
}
}
