#include <Audio/AudioTick.hpp>

#include <ossia/audio/host_time_filter.hpp>

#include <chrono>

namespace Audio
{
SCORE_PLUGIN_AUDIO_EXPORT
std::atomic<ossia::transport_status> execution_status;
SCORE_PLUGIN_AUDIO_EXPORT
std::atomic<int64_t> execution_samples{0};
SCORE_PLUGIN_AUDIO_EXPORT
std::atomic<int> execution_sample_rate{48000};
ossia::audio_tick_state withHostTime(const ossia::audio_tick_state& in) noexcept
{
  static ossia::host_time_filter filter;
  static int64_t frames = 0;
  ossia::audio_tick_state t = in;
  if(t.host_time_ns == 0)
    t.host_time_ns = filter.sample(
        frames, std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
  frames += int64_t(in.frames);
  return t;
}

tick_fun makePauseTick(const score::ApplicationContext& app)
{
  std::vector<Execution::ExecutionAction*> actions;
  for(Execution::ExecutionAction& act : app.interfaces<Execution::ExecutionActionList>())
  {
    actions.push_back(&act);
  }

  return [actions = std::move(actions)](const ossia::audio_tick_state& t) mutable {
    execution_status.store(ossia::transport_status::stopped);
    execution_samples.store(0, std::memory_order_relaxed);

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
      const auto st = Audio::withHostTime(t);
      for(auto act : actions)
        act->startTick(st);
      for(auto act : actions)
        act->endTick(st);
    }
    catch(...)
    {
    }
  };
}
}
