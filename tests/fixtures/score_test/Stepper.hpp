#pragma once

// Plays a test document one buffer at a time from the test thread, with what
// the temporal pass left in the inlets seen before their nodes run.

#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/TelemetryInterface.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/editor/scenario/scenario.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

#include <QPointer>
#include <QTimer>

#include <functional>
#include <utility>
#include <vector>

namespace score::test
{
struct Stepper
{
  Execution::DocumentPlugin& plug;
  score::Document& doc;
  int frames{512};
  //! The document may be closed while it plays
  QPointer<QObject> alive{&plug};

  explicit Stepper(score::Document& d, int frames = 512)
      : plug{d.context().plugin<Execution::DocumentPlugin>()}
      , doc{d}
      , frames{frames}
  {
    plug.reload(true, base_interval(d));
  }
  ~Stepper() { stop(); }
  Stepper(const Stepper&) = delete;
  Stepper& operator=(const Stepper&) = delete;

  void stop()
  {
    if(alive && plug.baseScenario())
    {
      plug.clear();
      process_events();
    }
  }

  static TimeVal samples(double n, double rate) { return TimeVal{int64_t(n * ossia::flicks_per_second<double> / rate)}; }

  //! Sees the inlets between the temporal pass and the graph
  std::function<void()> between;

  void commands()
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    plug.runAllCommands();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  void temporal()
  {
    auto& st = *plug.context().execState;
    auto& scenar = plug.baseScenario()->baseScenario();
    st.bufferSize = frames;
    st.begin_tick();
    st.samples_since_start += frames;

    ossia::token_request tok{};
    tok.prev_date = scenar.last_date();
    if(tok.prev_date == ossia::Infinite)
      tok.prev_date = ossia::time_value{};
    tok.date = tok.prev_date + ossia::time_value{int64_t(frames * st.samplesToModelRatio)};
    tok.start_sample = 0;
    tok.length_sample = frames;
    scenar.state_impl(tok);
  }
  void graph()
  {
    auto& st = *plug.context().execState;
    plug.context().execGraph->state(st);
    st.commit();
    plug.baseScenario()->baseScenario().node->requested_tokens.clear();
  }

  //! One buffer. The GUI thread has no part in it.
  void tick()
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    plug.runAllCommands();
    temporal();
    if(between)
      between();
    graph();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  //! What the execution sent to the interface
  void gui()
  {
    plug.contextData()->processEditCommands();
    process_events();
    QMetaObject::invokeMethod(&doc.context().execTimer, "timeout");
    // What the full tick would bring back
    if(const auto telemetry = plug.context().telemetry)
      telemetry->updated();
    process_events();
  }

  ossia::value_port& port(const Process::Inlet& p) const
  {
    auto& inlets = plug.context().setup.inlets;
    auto it = inlets.find(const_cast<Process::Inlet*>(&p));
    REQUIRE(it != inlets.end());
    return **static_cast<ossia::value_inlet*>(it->second.second);
  }

  using values = std::vector<std::pair<int64_t, ossia::value>>;
  values received(const Process::Inlet& p) const
  {
    values res;
    for(const auto& v : port(p).get_data())
      res.emplace_back(v.timestamp, v.value);
    return res;
  }
};
}
