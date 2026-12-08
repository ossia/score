// A scheduled start: the score begins some frames into a buffer, and what it
// plays covers the rest of that buffer only.

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>

#include <catch2/catch_all.hpp>

#include <vector>

namespace
{
struct recorder final : ossia::nonowning_graph_node
{
  std::vector<ossia::token_request> tokens;
  void run(const ossia::token_request& t, ossia::exec_state_facade) noexcept override
  {
    tokens.push_back(t);
  }
  [[nodiscard]] std::string label() const noexcept override { return "recorder"; }
};
}

TEST_CASE("a pending start frame starts the score that far into the buffer", "[execution][sync]")
{
  using namespace ossia;
  execution_state st;
  st.sampleRate = 48000;
  st.bufferSize = 512;
  st.samplesToModelRatio = flicks_per_second<double> / st.sampleRate;
  st.modelToSamplesRatio = st.sampleRate / flicks_per_second<double>;

  auto graph = make_graph(graph_setup_options{});
  auto scen = std::make_shared<scenario>();
  auto start_sync = scen->get_start_time_sync();
  auto start_ev = std::make_shared<time_event>(
      time_event::exec_callback{}, *start_sync, expressions::make_expression_true());
  start_sync->insert(start_sync->get_time_events().end(), start_ev);
  auto end_sync = std::make_shared<time_sync>();
  scen->add_time_sync(end_sync);
  auto end_ev = std::make_shared<time_event>(
      time_event::exec_callback{}, *end_sync, expressions::make_expression_true());
  end_sync->insert(end_sync->get_time_events().end(), end_ev);
  const time_value ten{int64_t(10. * flicks_per_second<double>)};
  auto itv = time_interval::create([](auto&&...) {}, *start_ev, *end_ev, ten, ten, ten);
  scen->add_time_interval(itv);

  auto node = std::make_shared<recorder>();
  graph->add_node(node);
  itv->add_time_process(std::make_shared<node_process>(node));
  scen->start();

  buffer_tick tick{st, *graph, *scen, {}};

  st.pending_start_frame = 100;
  tick(512, 0.);
  CHECK(st.pending_start_frame == 0);
  REQUIRE(node->tokens.size() == 1);
  const auto& first = node->tokens[0];
  CHECK(first.start_sample == 100);
  CHECK(first.length_sample == 412);
  CHECK(first.physical_start(st.modelToSamplesRatio) == 100);
  // The score moved by what it played
  CHECK(itv->get_date().impl == int64_t(412 * st.samplesToModelRatio));

  tick(512, 0.);
  REQUIRE(node->tokens.size() == 2);
  CHECK(node->tokens[1].start_sample == 0);
  CHECK(node->tokens[1].length_sample == 512);
  CHECK(itv->get_date().impl == int64_t(412 * st.samplesToModelRatio)
                                     + int64_t(512 * st.samplesToModelRatio));

  graph->clear();
}
