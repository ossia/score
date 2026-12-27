#pragma once

// A document played tick by tick from the test thread, which poses as the
// audio thread: what comes out is exact, whatever the machine does.

#include <Audio/AudioApplicationPlugin.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionTick.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_protocol.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <QApplication>

#include <score_test/Project.hpp>

#include <utility>
#include <vector>

namespace score::test
{
class OfflinePlayback
{
public:
  explicit OfflinePlayback(score::Document& doc, int channels = 2)
      : m_doc{doc}
      , m_audio{doc.context().app.guiApplicationPlugin<Audio::ApplicationPlugin>()}
      , m_plug{doc.context().plugin<Execution::DocumentPlugin>()}
      , m_buffers(channels)
  {
    // It has its own thread, which shares queues with this one.
    if(auto engine = std::exchange(m_audio.audio, {}))
      engine->stop();
    // What starting an engine with that many channels does
    m_plug.audioProto()->setup_tree(0, channels);
    m_plug.reload(true, base_interval(doc));
    // As the clock does, with everything the score made while loading.
    m_tick = Execution::makeExecutionTick({}, m_plug, m_plug.baseScenario());
    interval().start_and_tick();
    doc.context().execTimer.start();
    frames = m_plug.contextData()->execState->bufferSize;
    rate = m_plug.contextData()->execState->sampleRate;
    for(auto& b : m_buffers)
      b.resize(frames);
  }

  ~OfflinePlayback()
  {
    m_doc.context().execTimer.stop();
    m_tick = {};
    m_plug.clear();
  }

  ossia::time_interval& interval() const
  {
    return *m_plug.baseScenario()->baseInterval().OSSIAInterval();
  }
  Execution::DocumentPlugin& plugin() const { return m_plug; }

  //! On the thread which plays, as a command
  template <typename F>
  void enqueue(F&& f)
  {
    m_plug.contextData()->m_execQueue.enqueue(std::forward<F>(f));
  }

  template <typename F>
  void asAudio(F&& f)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    f();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  //! One buffer; nothing else happens on this thread.
  void tick()
  {
    float* outs[64]{};
    for(std::size_t i = 0; i < m_buffers.size(); i++)
      outs[i] = m_buffers[i].data();
    ossia::audio_tick_state st;
    st.outputs = outs;
    st.n_out = (int32_t)m_buffers.size();
    st.frames = frames;
    st.seconds = double(m_played) / rate;
    m_tick(st);
    m_played += frames;
  }

  //! The first channel of the last buffer
  const std::vector<float>& last() const { return m_buffers[0]; }

  //! Plays that many buffers, letting the GUI run between them. Returns the
  //! first channel.
  std::vector<float> play(int buffers)
  {
    std::vector<float> res;
    res.reserve(buffers * frames);
    for(int i = 0; i < buffers; i++)
    {
      asAudio([&] { tick(); });
      res.insert(res.end(), m_buffers[0].begin(), m_buffers[0].end());
      QApplication::processEvents();
    }
    return res;
  }

  int frames{};
  int rate{};

private:
  score::Document& m_doc;
  Audio::ApplicationPlugin& m_audio;
  Execution::DocumentPlugin& m_plug;
  ossia::audio_engine::fun_type m_tick;
  std::vector<std::vector<float>> m_buffers;
  int64_t m_played{};
};
}
