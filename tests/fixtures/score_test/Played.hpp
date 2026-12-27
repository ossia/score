#pragma once

// A document played by the engine buffer by buffer from the test thread, with
// nodes of the test plugged on the ports of its processes.

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <QApplication>

#include <catch2/catch_test_macros.hpp>
#include <libremidi/ump_events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace score::test
{
//! Keeps what comes in each buffer, dated from the start of the score.
struct probe_node final : ossia::graph_node
{
  ossia::audio_inlet* audio = new ossia::audio_inlet;
  ossia::midi_inlet* midi = new ossia::midi_inlet;
  ossia::value_inlet* value = new ossia::value_inlet;

  struct note
  {
    int64_t date;
    bool on;
    int pitch;
    bool operator==(const note&) const = default;
  };
  std::vector<note> notes;
  std::vector<std::pair<float, int64_t>> values;
  std::vector<double> samples;
  int64_t frames{};
  bool recording{true};

  probe_node()
  {
    m_inlets.push_back(audio);
    m_inlets.push_back(midi);
    m_inlets.push_back(value);
  }
  std::string label() const noexcept override { return "probe"; }

  void run(const ossia::token_request& t, ossia::exec_state_facade st) noexcept override
  {
    const int64_t n = st.bufferSize();
    if(recording)
    {
      for(auto& m : midi->data.messages)
        if(const int status = (m.data[0] >> 20) & 0xF; status == 9 || status == 8)
          notes.push_back({frames + m.timestamp, status == 9, int(m.data[0] >> 8) & 0x7F});
      for(auto& v : value->data.get_data())
        values.emplace_back(ossia::convert<float>(v.value), frames + v.timestamp);
      if(audio->data.channels() > 0)
      {
        samples.resize(frames, 0.);
        auto& c = audio->data.channel(0);
        samples.insert(samples.end(), c.begin(), c.end());
      }
      samples.resize(frames + n, 0.);
    }
    frames += n;
  }
};

//! Sends what it is given in the buffer after.
struct source_node final : ossia::graph_node
{
  ossia::audio_outlet* audio = new ossia::audio_outlet;
  ossia::midi_outlet* midi = new ossia::midi_outlet;
  ossia::value_outlet* value = new ossia::value_outlet;

  std::vector<libremidi::ump> next_midi;
  std::vector<std::pair<float, int64_t>> next_values;
  std::optional<double> level;

  source_node()
  {
    m_outlets.push_back(audio);
    m_outlets.push_back(midi);
    m_outlets.push_back(value);
  }
  std::string label() const noexcept override { return "source"; }

  void run(const ossia::token_request&, ossia::exec_state_facade st) noexcept override
  {
    for(auto& m : next_midi)
      midi->data.messages.push_back(m);
    next_midi.clear();
    for(auto& [v, t] : next_values)
      value->data.write_value(v, t);
    next_values.clear();
    if(level)
    {
      audio->data.set_channels(1);
      audio->data.channel(0).assign(st.bufferSize(), *level);
    }
  }
};

struct Played
{
  score::Document& doc;
  Execution::DocumentPlugin& plug;
  std::optional<ossia::buffer_tick> tick;
  std::vector<std::shared_ptr<ossia::graph_node>> extra;
  int64_t frames{};
  static constexpr int buffer = 256;

  explicit Played(score::Document& d)
      : doc{d}
      , plug{d.context().plugin<Execution::DocumentPlugin>()}
  {
    plug.reload(true, base_interval(d));
    run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& base = *plug.baseScenario();
    auto& itv = *base.baseInterval().OSSIAInterval();

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    const ossia::time_value end{int64_t(1e5 * ossia::flicks_per_second<double>)};
    itv.set_min_duration(end);
    itv.set_nominal_duration(end);
    itv.set_max_duration(end);
    itv.start_and_tick();
    tick.emplace(state(), graph(), base.baseScenario(), ossia::transport_info_fun{});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  ~Played()
  {
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
    QApplication::processEvents();
  }

  ossia::execution_state& state() const { return *plug.context().execState; }
  ossia::graph_interface& graph() const { return *plug.context().execGraph; }
  int rate() const { return state().sampleRate; }

  //! What the interface did reaches the engine.
  void sync()
  {
    QApplication::processEvents();
    run_exec(plug);
  }

  void buffers(int n)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    for(int i = 0; i < n; i++)
      one_buffer();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
  //! On the execution thread
  void one_buffer()
  {
    const ossia::time_value d{int64_t(buffer * state().samplesToModelRatio)};
    ossia::token_request tk;
    tk.date = d;
    for(auto& n : extra)
      n->request(tk);
    (*tick)(buffer, double(frames) / rate());
    frames += buffer;
  }

  void connect(
      const ossia::node_ptr& from, ossia::outlet& out, const ossia::node_ptr& to,
      ossia::inlet& in)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    graph().connect(graph().allocate_edge(
        ossia::immediate_glutton_connection{}, &out, &in, from, to));
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  template <typename Node>
  std::shared_ptr<Node> add()
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    auto n = std::make_shared<Node>();
    n->prepare(state());
    graph().add_node(n);
    extra.push_back(n);
    if constexpr(requires { n->frames; })
      n->frames = frames;
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    return n;
  }

  template <typename Ports>
  static auto& of_kind(const Ports& ports, std::size_t which)
  {
    for(auto* p : ports)
      if(p->which() == which)
        return *p;
    FAIL("no port of this kind");
    throw;
  }

  std::shared_ptr<probe_node> probe(const ossia::node_ptr& node, ossia::outlet& out)
  {
    auto n = add<probe_node>();
    connect(node, out, n, of_kind(n->root_inputs(), out.which()));
    return n;
  }
  std::shared_ptr<probe_node> probe(const Process::Outlet& port)
  {
    auto it = plug.context().setup.outlets.find(const_cast<Process::Outlet*>(&port));
    REQUIRE(it != plug.context().setup.outlets.end());
    return probe(it->second.first, *it->second.second);
  }
  void feed(const std::shared_ptr<source_node>& n, const Process::Inlet& port)
  {
    auto it = plug.context().setup.inlets.find(const_cast<Process::Inlet*>(&port));
    REQUIRE(it != plug.context().setup.inlets.end());
    auto& in = *it->second.second;
    connect(n, of_kind(n->root_outputs(), in.which()), it->second.first, in);
  }

  ossia::node_ptr base_node() const
  {
    return plug.baseScenario()->baseInterval().OSSIAInterval()->node;
  }

  //! What the main interval sends out, whether or not anything goes there yet
  ossia::outlet& base_out(std::size_t which) const
  {
    auto& fw = static_cast<ossia::nodes::forward_node&>(*base_node());
    if(!fw.more)
      (void)fw.set_ports(std::make_unique<ossia::nodes::forward_ports>());
    return *fw.outlet_of(which);
  }

  //! Nodes of intervals, scenarios and hosts which carry more than audio
  int forwarding_nodes() const
  {
    int n = 0;
    for(auto node : graph().get_nodes())
      if(auto fw = dynamic_cast<const ossia::nodes::forward_node*>(node); fw && fw->more)
        n++;
    return n;
  }
};
}
