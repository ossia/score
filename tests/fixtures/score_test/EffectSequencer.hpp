#pragma once
// An effect sequencer in a document that plays: how the tests of its processes
// make one, draw its patterns, and put something in and out of it.

#include <Process/ExecutionSetup.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/midi_merge.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>

#include <functional>
#include <string_view>
#include <vector>

namespace score::test
{
//! The inlets with several MIDI cables whose storage came along with a command,
//! with its room for messages, rather than from connect().
inline int prepared_merges(const ossia::graph_interface& g)
{
  int res = 0;
  for(const auto node : g.get_nodes())
    for(const auto in : node->root_inputs())
      if(in->which() == ossia::midi_port::which)
        if(const auto& merge = static_cast<const ossia::midi_inlet*>(in)->merge)
          res += merge->sources.size() > 1 && merge->scratch.capacity() >= 256;
  return res;
}
}

namespace score::test::effects
{
using namespace EffectSequencer;

//! At 120 BPM.
constexpr double step = 0.125;

//! Where a type is in LanePorts, and what its ports in the engine tell with which().
enum Type : std::size_t
{
  audio,
  midi,
  message,
  texture,
  geometry
};

inline Model& make(score::Document& doc)
{
  auto p = score::test::add_process(
      doc, QString::fromUtf8(score::uuids::toByteArray(
               Metadata<ConcreteKey_k, Model>::get().impl())), {});
  auto t = qobject_cast<Model*>(p);
  REQUIRE(t);
  return *t;
}

//! The first effect of a lane.
inline Process::ProcessModel& effect_in(const Model& m, const Lane& l)
{
  auto graph = m.graph(l);
  REQUIRE(graph);
  REQUIRE(graph->asHost());
  for(auto& p : graph->asHost()->childProcesses())
    if(!graph->asHost()->ownsChild(p))
      return p;
  FAIL("no effect in the lane");
  throw;
}

inline Pattern
pattern(const Model& m, std::vector<std::string_view> rows, int length = 4)
{
  Pattern p;
  p.length = length;
  for(std::size_t i = 0; i < rows.size(); i++)
  {
    auto& l = p.lane(m.lanes()[i].id);
    l.steps.resize(rows[i].size());
    l.trigs.resize(rows[i].size());
    for(std::size_t k = 0; k < rows[i].size(); k++)
      l.steps[k] = rows[i][k] == '1'   ? Process::StepState::On
                   : rows[i][k] == '2' ? Process::StepState::Tie
                                       : Process::StepState::Off;
  }
  return p;
}

inline void setPattern(Model& m, const score::DocumentContext& ctx, Pattern p)
{
  CommandDispatcher<>{ctx.commandStack}.submit(new EditPatterns{m, {std::move(p)}});
}

template <typename In, typename Out>
struct lambda_node final : ossia::nonowning_graph_node
{
  In in;
  Out out;
  std::function<void(In&, Out&, const ossia::token_request&)> f
      = [](auto&, auto&, auto&) { };
  lambda_node()
  {
    m_inlets.push_back(&in);
    m_outlets.push_back(&out);
  }
  std::string label() const noexcept override { return "lambda"; }
  void
  run(const ossia::token_request& tk, ossia::exec_state_facade) noexcept override
  {
    f(in, out, tk);
  }
};

//! The document playing, with what goes in the sequencer and out of it.
struct player_base
{
  Execution::DocumentPlugin& plug;
  ossia::execution_state& st;
  std::shared_ptr<ossia::graph_interface> g;
  const ossia::node_ptr source;
  const ossia::node_ptr sink;
  std::unique_ptr<ossia::buffer_tick> tick;
  int64_t frames{};
  int buffer{};
  //! Around each tick.
  std::function<void()> before, after;

  static Execution::DocumentPlugin& load(score::Document& doc)
  {
    auto& p = doc.context().plugin<Execution::DocumentPlugin>();
    p.reload(true, score::test::base_interval(doc));
    QApplication::processEvents();
    score::test::run_exec(p);
    return p;
  }

  player_base(
      score::Document& doc, Model& m, ossia::node_ptr from, ossia::node_ptr to)
      : plug{load(doc)}
      , st{*plug.context().execState}
      , g{plug.context().execGraph}
      , source{std::move(from)}
      , sink{std::move(to)}
  {
    REQUIRE(plug.baseScenario());
    auto& setup = plug.context().setup;
    auto in = setup.inlets.find(
        m.inlet(NoteRack::outputTypes[source->root_outputs()[0]->which()]));
    auto out = setup.outlets.find(
        m.outlet(NoteRack::outputTypes[sink->root_inputs()[0]->which()]));
    REQUIRE(in != setup.inlets.end());
    REQUIRE(out != setup.outlets.end());
    // Not the same node: nothing goes around the lanes.
    REQUIRE(in->second.first != out->second.first);

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    for(auto& n : {source, sink})
    {
      n->prepare(st);
      g->add_node(n);
    }
    g->connect(g->allocate_edge(
        ossia::immediate_glutton_connection{}, source->root_outputs()[0], in->second.second, source,
        in->second.first));
    g->connect(g->allocate_edge(
        ossia::immediate_glutton_connection{}, out->second.second, sink->root_inputs()[0],
        out->second.first, sink));

    auto& itv = *plug.baseScenario()->baseInterval().OSSIAInterval();
    const ossia::time_value end{int64_t(1e5 * ossia::flicks_per_second<double>)};
    itv.set_min_duration(end);
    itv.set_nominal_duration(end);
    itv.set_max_duration(end);
    itv.start_and_tick();
    tick = std::make_unique<ossia::buffer_tick>(
        st, *g, plug.baseScenario()->baseScenario(), ossia::transport_info_fun{});
    buffer = std::min(st.bufferSize, 256);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
  ~player_base()
  {
    plug.clear();
    QApplication::processEvents();
  }

  int64_t at(double seconds) const { return int64_t(seconds * st.sampleRate); }

  void run(double seconds)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    for(const auto end = frames + at(seconds); frames < end; frames += buffer)
    {
      ossia::token_request tk;
      tk.prev_date = ossia::time_value{frames};
      tk.date = ossia::time_value{frames + buffer};
      source->request(tk);
      sink->request(tk);
      if(before)
        before();
      (*tick)(buffer, double(frames) / st.sampleRate);
      if(after)
        after();
    }
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
  //! What the edits made is sent to the engine.
  void sync()
  {
    QApplication::processEvents();
    score::test::run_exec(plug);
  }
};

template <typename In, typename Out>
struct player_nodes
{
  using node_t = lambda_node<In, Out>;
  std::shared_ptr<node_t> source = std::make_shared<node_t>();
  std::shared_ptr<node_t> sink = std::make_shared<node_t>();
};

template <typename In, typename Out>
struct player
    : player_nodes<In, Out>
    , player_base
{
  using nodes = player_nodes<In, Out>;
  using nodes::sink;
  using nodes::source;
  player(score::Document& doc, Model& m)
      : player_base{doc, m, nodes::source, nodes::sink}
  {
  }
};
}
