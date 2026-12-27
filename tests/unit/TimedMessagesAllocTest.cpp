// What playing messages costs on the audio thread: no allocation for numbers
// and vectors, none for strings and lists once the parameter has held two of
// their size, and a fraction of the smallest buffer at the rate of a blob
// tracker (114 addresses at 60 Hz, 6840 messages a second, for a minute).

#include "AllocCounter.hpp"

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/nodes/timed_messages.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/editor/scenario/track.hpp>
#include <ossia/editor/state/message.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_parameter.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

using namespace ossia;

namespace
{
struct reader final : graph_node
{
  int64_t received{};
  explicit reader(net::parameter_base& p)
  {
    auto in = new value_inlet;
    (*in)->is_event = true;
    in->address = &p;
    m_inlets.push_back(in);
  }
  void run(const token_request&, exec_state_facade) noexcept override
  {
    received += m_inlets[0]->target<value_port>()->get_data().size();
  }
  std::string label() const noexcept override { return "reader"; }
};

std::shared_ptr<time_event> add_event(time_sync& sync)
{
  auto e = std::make_shared<time_event>(
      time_event::exec_callback{}, sync, expressions::make_expression_true());
  sync.insert(sync.get_time_events().end(), e);
  return e;
}

struct engine
{
  net::generic_device device{"test"};
  execution_state st;
  std::shared_ptr<graph_interface> graph = make_graph({});
  std::shared_ptr<time_sync> start = std::make_shared<time_sync>();
  std::shared_ptr<time_sync> end = std::make_shared<time_sync>();
  std::shared_ptr<time_interval> root = time_interval::create(
      {}, *add_event(*start), *add_event(*end), Infinite, Infinite, Infinite);
  std::vector<std::shared_ptr<reader>> readers;

  engine()
  {
    st.register_device(&device);
    st.apply_device_changes();
    graph->add_node(root->node);
  }
  ~engine()
  {
    for(auto& r : readers)
      st.unregister_port(*r->root_inputs()[0]);
    graph->clear();
    st.unregister_device(&device);
    st.apply_device_changes();
  }

  net::parameter_base& parameter(const std::string& name, val_type t)
  {
    return *device.create_child(name)->create_parameter(t);
  }

  std::shared_ptr<timed_messages_process> play(
      std::vector<timed_message_list::target> targets,
      std::vector<timed_message_list::event> events)
  {
    auto list
        = std::make_unique<timed_message_list>(std::move(targets), std::move(events));
    auto n = std::make_shared<nodes::timed_messages>();
    n->swap_messages(list);
    graph->add_node(n);
    auto p = std::make_shared<timed_messages_process>(n);
    root->add_time_process(p);
    return p;
  }

  void listen(net::parameter_base& p)
  {
    auto r = std::make_shared<reader>(p);
    graph->add_node(r);
    st.register_port(*r->root_inputs()[0]);
    readers.push_back(r);
  }

  void tick(time_value duration)
  {
    st.begin_tick();
    root->tick(duration, token_request{});
    for(auto& r : readers)
      r->request(token_request{});
    graph->state(st);
    st.commit();
  }
};

ossia::value sample(val_type t, int i)
{
  switch(t)
  {
    case val_type::STRING:
      return std::string(200, char('a' + i % 26));
    case val_type::LIST:
      return std::vector<ossia::value>(32, ossia::value{float(i)});
    case val_type::VEC3F:
      return vec3f{float(i), 1.f, 2.f};
    default:
      return float(i);
  }
}
}

TEST_CASE("Playing, looping and seeking messages does not allocate", "[timed_messages]")
{
  engine eng;
  std::vector<timed_message_list::target> targets;
  std::vector<timed_message_list::event> events;
  for(auto t : {val_type::FLOAT, val_type::VEC3F, val_type::STRING, val_type::LIST})
  {
    auto& p = eng.parameter("p" + std::to_string(targets.size()), t);
    for(int i = 0; i < 100; i++)
      events.push_back({time_value{i * 10 + 5}, uint32_t(targets.size()), sample(t, i)});
    targets.push_back({destination{p}});
  }
  auto p = eng.play(std::move(targets), std::move(events));
  p->set_loops(true);
  p->set_loop_duration(time_value{900});
  p->set_start_offset(time_value{50});
  // Others that set the same addresses: a seek compares what they left
  auto& shared = *eng.device.find_child(std::string_view{"p0"})->get_parameter();
  std::vector<timed_message_list::event> others;
  for(int i = 0; i < 50; i++)
    others.push_back({time_value{i * 20 + 2}, 0, float(i)});
  eng.play({{destination{shared}}}, std::move(others));
  {
    auto t = std::make_shared<ossia::track>();
    auto content = std::make_unique<track_content>();
    for(int i = 0; i < 20; i++)
    {
      ossia::state st;
      st.add(ossia::message{destination{shared}, float(i)});
      auto cue = std::make_shared<clip_states>();
      cue->start.add(st);
      const time_value date{i * 50};
      content->add_state(date, true, st);
      content->add({nullptr, {.length = time_value{20}}, date, false, cue});
    }
    content->finish();
    t->swap_content(content);
    eng.graph->add_node(t->node);
    eng.root->add_time_process(t);
  }
  eng.root->start();
  eng.tick(time_value{100});
  eng.tick(time_value{100});

  int allocations = 0;
  {
    alloc_counter::scope scope;
    for(int i = 0; i < 100; i++)
    {
      if(i % 10 == 5)
        eng.root->transport(time_value{i * 7});
      if(i % 10 == 8)
        eng.root->offset(time_value{i * 11});
      eng.tick(time_value{64});
    }
    allocations = scope.allocations();
  }
  CHECK(allocations == 0);
}

TEST_CASE(
    "A message read by an inlet allocates what a state's does", "[timed_messages]")
{
  for(auto t : {val_type::FLOAT, val_type::VEC3F, val_type::STRING, val_type::LIST})
  {
    int counts[2]{};
    for(const bool from_state : {false, true})
    {
      engine eng;
      auto& p = eng.parameter("p", t);
      eng.listen(p);
      std::shared_ptr<nodes::state_writer> state;
      if(from_state)
      {
        state = std::make_shared<nodes::state_writer>();
        state->data.add(ossia::message{destination{p}, sample(t, 1)});
        eng.graph->add_node(state);
      }
      else
      {
        std::vector<timed_message_list::event> events;
        for(int i = 0; i < 300; i++)
          events.push_back({time_value{i * 10}, 0, sample(t, i)});
        eng.play({{destination{p}}}, std::move(events));
      }
      eng.root->start();
      const auto tick = [&] {
        if(state)
          state->request(token_request{});
        eng.tick(time_value{10});
      };
      for(int i = 0; i < 100; i++)
        tick();
      {
        alloc_counter::scope scope;
        for(int i = 0; i < 100; i++)
          tick();
        counts[from_state] = scope.allocations();
      }
      CHECK(eng.readers[0]->received == 200);
    }
    INFO("type " << int(t) << " state " << counts[1] << " messages " << counts[0]);
    CHECK(counts[0] <= counts[1]);
    if(t == val_type::FLOAT || t == val_type::VEC3F)
      CHECK(counts[0] == 0);
  }
}

TEST_CASE("A minute at 6840 messages a second plays whole and in time", "[timed_messages]")
{
  constexpr int addresses = 114, rate = 60, seconds = 60, frames = 64;
  constexpr int64_t flicks = flicks_per_second<int64_t>;

  engine eng;
  std::vector<timed_message_list::target> targets;
  for(int a = 0; a < addresses; a++)
  {
    auto& p = eng.parameter(
        "p" + std::to_string(a), a % 3 == 2 ? val_type::FLOAT : val_type::VEC3F);
    eng.listen(p);
    targets.push_back({destination{p}});
  }
  std::vector<timed_message_list::event> events;
  events.reserve(addresses * rate * seconds);
  for(int i = 0; i < rate * seconds; i++)
    for(int a = 0; a < addresses; a++)
      events.push_back(
          {time_value{i * (flicks / rate)}, uint32_t(a),
           sample(a % 3 == 2 ? val_type::FLOAT : val_type::VEC3F, i)});
  const auto count = int64_t(events.size());
  eng.play(std::move(targets), std::move(events));
  eng.root->start();

  const time_value buffer{flicks * frames / 48000};
  std::vector<double> us;
  us.reserve(seconds * 48000 / frames);
  for(int i = 0; i < seconds * 48000 / frames; i++)
  {
    const auto t0 = std::chrono::steady_clock::now();
    eng.tick(buffer);
    us.push_back(
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0)
            .count());
  }

  int64_t received = 0;
  for(auto& r : eng.readers)
    received += r->received;
  CHECK(received == count);

  std::sort(us.begin(), us.end());
  WARN(
      count << " messages, tick of " << 1e6 * frames / 48000 << " us: median "
            << us[us.size() / 2] << " p99 " << us[us.size() * 99 / 100] << " max "
            << us.back() << " us");
  CHECK(us[us.size() * 99 / 100] < 1e6 * frames / 48000);
}
