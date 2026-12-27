// What the audio thread runs for the scenes does not allocate.

#include "AllocCounter.hpp"

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_utils.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/editor/expression/expression_atom.hpp>
#include <ossia/editor/scenario/launch_trigger.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <catch2/catch_test_macros.hpp>

#include <bit>

namespace
{
struct control_node final : ossia::graph_node
{
  ossia::value_inlet in;
  control_node() { m_inlets.push_back(&in); }
  ~control_node() override { m_inlets.clear(); }
  std::string label() const noexcept override { return "control"; }
};
}

TEST_CASE("Scenes, followers and states do not allocate in a tick", "[scene_clock][alloc]")
{
  auto st = std::make_shared<ossia::execution_state>();
  st->bufferSize = 128;
  ossia::scene_clock clock{st};
  auto node = std::make_shared<control_node>();
  const ossia::inlet_target target{node, &node->in, nullptr};

  auto writer = std::make_shared<ossia::nodes::state_writer>();
  writer->execution = st;
  writer->inlets.push_back({target, ossia::vec3f{1.f, 2.f, 3.f}});
  auto state = std::make_shared<ossia::nodes::state_process>(writer);
  std::vector<ossia::scene_clock::entry> scenes{{1, state}, {2, state}};
  clock.swap_scenes(scenes);

  auto table = std::make_shared<ossia::scene_values>();
  table->values.insert({1, 0.5f});
  table->values.insert({2, 1.f});
  auto f = std::make_shared<ossia::scene_follower>();
  f->target = target;
  f->table = table;
  clock.add_follower(f);

  int count = -1;
  std::size_t values = 0;
  for(int i = 0; i < 4; i++)
  {
    st->samples_since_start += 128;
    ossia::token_request tok{
        ossia::time_value{i * 1280}, ossia::time_value{(i + 1) * 1280}, {}, {}, 1.,
        {4, 4}, 120.};
    tok.start_sample = 0;
    tok.length_sample = 128;
    tok.musical_start_position = i;
    tok.musical_end_position = i + 1;
    {
      alloc_counter::scope s;
      node->request(tok);
      clock.begin_tick(tok);
      ossia::scene_request r;
      r.scene = 1 + i % 2;
      r.sample = 64;
      r.rate = 16.;
      clock.request(r);
      clock.advance(tok);
      clock.write_followers(tok);
      clock.send_states(tok);
      count = s.allocations();
    }
    values += node->in.data.get_data().size();
    node->in.data.clear();
    node->disable();
    writer->disable();
  }
  CHECK(count == 0);
  CHECK(values >= 8);
}

TEST_CASE("Markers do not allocate in a tick nor in a seek", "[scene_clock][markers][alloc]")
{
  auto st = std::make_shared<ossia::execution_state>();
  st->bufferSize = 128;
  ossia::scene_clock clock{st};
  std::vector<ossia::scene_clock::entry> scenes{{1, {}}, {2, {}}};
  clock.swap_scenes(scenes);
  std::vector<ossia::scene_marker> markers, replaced;
  for(int i = 0; i < 1000; i++)
    markers.emplace_back(ossia::time_value{i * 100}, 1 + i % 2);
  replaced = markers;

  std::size_t count = 0, changes = 0;
  const auto tick = [&](int64_t from) {
    st->samples_since_start += 128;
    ossia::token_request tok{
        ossia::time_value{from}, ossia::time_value{from + 1280}, {}, {}, 1., {4, 4}, 120.};
    tok.start_sample = 0;
    tok.length_sample = 128;
    clock.begin_tick(tok);
    clock.advance(tok);
    changes += clock.changes().size();
  };
  {
    alloc_counter::scope s;
    clock.swap_markers(markers);
    for(int i = 0; i < 10; i++)
      tick(i * 1280);
    const auto ask = [&](ossia::scene_request::kind_t kind) {
      clock.request({.sample = 64, .kind = kind});
    };
    clock.follow_markers(false);
    tick(12800);
    tick(14080);
    ask(ossia::scene_request::back);
    tick(15360);
    {
      const ossia::seek_scope scope;
      clock.seek();
      ossia::seek_scope::add(clock, ossia::seek_scope::at(ossia::time_value{50050}));
    }
    tick(50050);
    clock.swap_markers(replaced);
    count = s.allocations() + s.frees();
  }
  CHECK(count == 0);
  CHECK(changes == 96);
}

TEST_CASE("Text, lists and maps that follow the scenes do not allocate", "[scene_clock][alloc]")
{
  auto st = std::make_shared<ossia::execution_state>();
  st->bufferSize = 128;
  ossia::scene_clock clock{st};
  auto node = std::make_shared<control_node>();
  std::vector<ossia::scene_clock::entry> scenes{{1, {}}, {2, {}}, {3, {}}};
  clock.swap_scenes(scenes);

  using list = std::vector<ossia::value>;
  const std::string longest(64 * 1024, 'a'), other(100, 'b');
  const auto nested = [&](int n, const std::string& s) {
    list l;
    for(int i = 0; i < n; i++)
      l.push_back(i % 2 ? ossia::value{list{i, s, list{0.5f, s}}} : ossia::value{s});
    return ossia::value{l};
  };
  const auto map = [&](int n) {
    ossia::value_map_type m;
    for(int i = 0; i < n; i++)
      m.push_back({"a key that is not a short one " + std::to_string(i), nested(2, other)});
    return ossia::value{m};
  };
  struct values
  {
    ossia::value a, b, otherwise;
  };
  const std::vector<values> cases{
      {longest, other, std::string{"short"}},
      {nested(9, other), nested(3, longest), list{}},
      {map(5), map(2), nested(4, other)},
      {longest, nested(5, longest), 1.f}};
  for(const auto& c : cases)
  {
    auto table = std::make_shared<ossia::scene_values>();
    table->values.insert({1, c.a});
    table->values.insert({2, c.b});
    table->otherwise = c.otherwise;
    auto f = std::make_shared<ossia::scene_follower>();
    f->target = {node, &node->in, nullptr};
    f->table = table;
    f->prepare();
    ossia::scene_clock::follower_list room;
    room.reserve(4);
    {
      alloc_counter::scope s;
      clock.add_follower(f, room);
      CHECK(s.allocations() + s.frees() == 0);
    }

    int count = 0;
    for(int i = 0; i < 12; i++)
    {
      st->samples_since_start += 128;
      ossia::token_request tok{
          ossia::time_value{i * 1280}, ossia::time_value{(i + 1) * 1280}, {}, {}, 1.,
          {4, 4}, 120.};
      tok.start_sample = 0;
      tok.length_sample = 128;
      // One that is not run in every buffer keeps what it was given
      const bool runs = i % 4 != 2;
      {
        alloc_counter::scope s;
        node->request(tok);
        clock.begin_tick(tok);
        ossia::scene_request r;
        r.scene = 1 + i % 3;
        r.sample = 64;
        clock.request(r);
        clock.advance(tok);
        clock.write_followers(tok);
        count = s.allocations() + s.frees();
      }
      const auto& expected = i % 3 == 0 ? c.a : i % 3 == 1 ? c.b : c.otherwise;
      REQUIRE(!node->in.data.get_data().empty());
      CHECK(node->in.data.get_data().back().value == expected);
      CHECK(node->in.data.get_data().back().timestamp == 64);
      if(runs)
      {
        alloc_counter::scope s;
        ossia::graph_util::teardown_node(*node, *st);
        count += s.allocations() + s.frees();
        CHECK(node->in.data.get_data().empty());
      }
      node->disable();
      // The first ones make the vector of the port
      if(i > 1)
        CHECK(count == 0);
    }
    clock.remove_follower(f.get());
  }

  SECTION("a text that the address does not have yet")
  {
    ossia::net::generic_device device{"dev"};
    auto& address = *ossia::net::create_node(device, "/text")
                         .create_parameter(ossia::val_type::STRING);
    auto table = std::make_shared<ossia::scene_values>();
    table->values.insert({1, longest});
    auto f = std::make_shared<ossia::scene_follower>();
    f->target = {node, &node->in, &address};
    f->table = table;
    f->written = [](int32_t, uint32_t) { return true; };
    f->prepare();
    clock.add_follower(f);
    for(int i = 0; i < 12; i++)
    {
      st->samples_since_start += 128;
      ossia::token_request tok{
          ossia::time_value{i * 1280}, ossia::time_value{(i + 1) * 1280}, {}, {}, 1.,
          {4, 4}, 120.};
      tok.start_sample = 0;
      tok.length_sample = 128;
      int count = 0;
      {
        alloc_counter::scope s;
        node->request(tok);
        clock.begin_tick(tok);
        if(i == 0)
        {
          ossia::scene_request r;
          r.scene = 1;
          clock.request(r);
        }
        clock.advance(tok);
        clock.write_followers(tok);
        count = s.allocations() + s.frees();
      }
      REQUIRE(node->in.data.get_data().size() == 1);
      CHECK(node->in.data.get_data().back().value == ossia::value{longest});
      {
        alloc_counter::scope s;
        ossia::graph_util::teardown_node(*node, *st);
        count += s.allocations() + s.frees();
      }
      node->disable();
      if(i > 1)
        CHECK(count == 0);
    }
    clock.remove_follower(f.get());
  }

  SECTION("a node that keeps the text costs a copy the next time")
  {
    auto table = std::make_shared<ossia::scene_values>();
    table->values.insert({1, longest});
    auto f = std::make_shared<ossia::scene_follower>();
    f->target = {node, &node->in, nullptr};
    f->table = table;
    f->prepare();
    clock.add_follower(f);
    auto& port = node->in.data;
    for(int i = 0; i < 6; i++)
    {
      port.write_direct(table->values.at(1), 0, 1000 + i);
      const ossia::value kept = std::move(port.get_data().back().value);
      CHECK(kept == ossia::value{longest});
      port.clear();
    }
  }
}

TEST_CASE("More followers than reserved, added in a tick", "[scene_clock][alloc]")
{
  using clock_t = ossia::scene_clock;
  constexpr int count = 3 * clock_t::reserved_followers;
  auto st = std::make_shared<ossia::execution_state>();
  st->bufferSize = 128;
  clock_t clock{st};
  clock.reserve_followers(clock_t::reserved_followers);
  std::vector<clock_t::entry> scenes{{1, {}}};
  clock.swap_scenes(scenes);

  auto table = std::make_shared<ossia::scene_values>();
  table->values.insert({1, 0.5f});
  auto node = std::make_shared<control_node>();
  int written = 0;
  for(int i = 0; i < count; i++)
  {
    auto f = std::make_shared<ossia::scene_follower>();
    f->target = {node, &node->in, nullptr};
    f->table = table;
    f->written = [&](int32_t, uint32_t) {
      written++;
      return true;
    };
    // What the interface prepares for the command
    clock_t::follower_list room;
    if(i >= int(clock_t::reserved_followers))
      room.reserve(std::bit_ceil(std::size_t(i + 1)));
    alloc_counter::scope s;
    clock.add_follower(f, room);
    REQUIRE(s.allocations() == 0);
  }

  st->samples_since_start += 128;
  ossia::token_request tok{
      ossia::time_value{0}, ossia::time_value{1280}, {}, {}, 1., {4, 4}, 120.};
  tok.start_sample = 0;
  tok.length_sample = 128;
  node->request(tok);
  clock.begin_tick(tok);
  ossia::scene_request r;
  r.scene = 1;
  clock.request(r);
  clock.advance(tok);
  clock.write_followers(tok);
  CHECK(written == count);
}

TEST_CASE("Scenes launched by expressions do not allocate", "[scene_clock][alloc][trigger]")
{
  ossia::net::generic_device device{"dev"};
  auto st = std::make_shared<ossia::execution_state>();
  st->bufferSize = 128;
  ossia::scene_clock clock{st};
  std::vector<ossia::scene_clock::entry> scenes;
  std::vector<ossia::net::parameter_base*> pads;
  for(int i = 0; i < 100; i++)
  {
    auto& pad = *ossia::net::create_node(device, "/pad/" + std::to_string(i))
                     .create_parameter(ossia::val_type::FLOAT);
    pads.push_back(&pad);
    auto trigger = std::make_shared<ossia::launch_trigger>();
    trigger->listen(ossia::expressions::make_expression_atom(
        ossia::destination{pad}, ossia::expressions::comparator::GREATER, 0.5f));
    scenes.push_back({.id = i, .trigger = trigger, .rate = 0.});
  }
  clock.swap_scenes(scenes);
  clock.start();

  int count = 0;
  for(int i = 0; i < 100; i++)
  {
    pads[i]->push_value(1.f);
    st->samples_since_start += 128;
    ossia::token_request tok{
        ossia::time_value{i * 1280}, ossia::time_value{(i + 1) * 1280}, {}, {}, 1.,
        {4, 4}, 120.};
    tok.length_sample = 128;
    {
      alloc_counter::scope s;
      clock.begin_tick(tok);
      clock.advance(tok);
      count += s.allocations() + s.frees();
    }
    ossia::scene_snapshot snap;
    REQUIRE(clock.read(snap));
    CHECK(snap.current == i);
    CHECK(snap.source == ossia::scene_source::trigger);
  }
  CHECK(count == 0);
}
