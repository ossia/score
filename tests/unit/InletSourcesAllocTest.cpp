// Turning what feeds an inlet off and on, and following it, do not allocate on
// the audio thread.

#include "AllocCounter.hpp"

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph.hpp>
#include <ossia/dataflow/graph/graph_utils.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_parameter.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <libremidi/ump_events.hpp>


namespace
{
template <typename Port>
struct source final : ossia::graph_node
{
  Port* out = new Port;
  source() { m_outlets.push_back(out); }
  std::string label() const noexcept override { return "source"; }
};
template <typename Port>
struct sink final : ossia::graph_node
{
  Port* in = new Port;
  sink() { m_inlets.push_back(in); }
  std::string label() const noexcept override { return "sink"; }
};
}

TEST_CASE("Sources turned off and on do not allocate", "[inlet_sources][alloc]")
{
  ossia::net::generic_device dev{"test"};
  auto param = dev.create_child("float")->create_parameter(ossia::val_type::FLOAT);
  ossia::execution_state st;
  st.bufferSize = 64;
  st.register_device(&dev);
  st.apply_device_changes();

  auto g = ossia::make_graph({});
  std::shared_ptr<source<ossia::value_outlet>> from[3];
  auto to = std::make_shared<sink<ossia::value_inlet>>();
  g->add_node(to);
  std::vector<ossia::edge_ptr> cables;
  std::vector<ossia::inlet_watch::source> rows;
  for(auto& n : from)
  {
    n = std::make_shared<source<ossia::value_outlet>>();
    g->add_node(n);
    g->connect(cables.emplace_back(ossia::make_glutton_edge(*g, 0, 0, n, to)));
    rows.push_back({.edge = cables.back().get()});
    n->request({});
  }
  rows.push_back({.what = ossia::inlet_watch::address});
  constexpr uint8_t on = ossia::inlet::address_mixed | ossia::inlet::address_listened;
  to->in->address = param;
  st.set_address_use(*to->in, on);
  auto watch = std::make_shared<ossia::inlet_watch>(rows);

  int allocations = 0, frees = 0;
  std::size_t values = 0;
  for(int i = 0; i < 64; i++)
  {
    for(auto& n : from)
      n->out->data.write_value(float(i), i % 64);
    param->push_value(float(i));
    st.begin_tick();
    st.samples_since_start += 64;
    auto w = i % 2 ? watch : nullptr;
    {
      alloc_counter::scope s;
      for(int c = 0; c < 3; c++)
        cables[c]->set_enabled(i & (1 << c));
      st.set_address_use(*to->in, i & 8 ? on : on | ossia::inlet::address_off);
      to->in->watch(w);
      ossia::graph_util::init_inlet(*to->in, st);
      if(i >= 32)
      {
        allocations += s.allocations();
        frees += s.frees();
      }
    }
    values += to->in->data.get_data().size();
    ossia::graph_util::teardown_inlet(*to->in, st);
    for(auto& n : from)
      n->out->data.clear();
  }
  CHECK(allocations == 0);
  CHECK(frees == 0);
  CHECK(values >= 64);
  g->clear();
}

TEST_CASE("Cables made off do not allocate when they are turned on", "[inlet_sources][alloc]")
{
  ossia::execution_state st;
  st.bufferSize = 64;
  auto g = ossia::make_graph({});
  auto to = std::make_shared<sink<ossia::midi_inlet>>();
  to->prepare(st);
  g->add_node(to);
  constexpr int count = 12;
  std::vector<std::shared_ptr<source<ossia::midi_outlet>>> from;
  std::vector<ossia::edge_ptr> cables;
  for(int i = 0; i < count; i++)
  {
    auto& n = from.emplace_back(std::make_shared<source<ossia::midi_outlet>>());
    n->prepare(st);
    g->add_node(n);
    auto& cable = cables.emplace_back(ossia::make_glutton_edge(*g, 0, 0, n, to));
    cable->off = i > 0;
    g->connect(cable);
    n->request({});
  }
  CHECK(to->cables_off == count - 1);
  CHECK(g->edges_off(*to).size() == count - 1);
  CHECK(g->edges_off(*from[0]).empty());
  CHECK(g->edges_off(*from[1]).size() == 1);
  for(int i = 0; i < count; i++)
    for(int k = 0; k < 8; k++)
    {
      from[i]->out->data.messages.push_back(libremidi::from_midi1::note_on(1, 8 * i + k, 100));
      from[i]->out->data.messages.back().timestamp = k;
    }

  {
    alloc_counter::scope s;
    for(auto& c : cables)
      c->set_enabled(true);
    ossia::graph_util::init_inlet(*to->in, st);
    CHECK(s.allocations() == 0);
  }
  CHECK(to->in->data.messages.size() == count * 8);
  CHECK(to->cables_off == 0);
  CHECK(g->edges_off(*to).empty());
  cables[3]->set_enabled(false);
  g->remove_node(from[3]);
  CHECK(to->cables_off == 0);
  g->clear();
}

TEST_CASE("The cable to the parent follows the others without allocating", "[inlet_sources][alloc]")
{
  auto g = ossia::make_graph({});
  auto from = std::make_shared<source<ossia::audio_outlet>>();
  auto parent = std::make_shared<ossia::nodes::forward_node>();
  std::shared_ptr<sink<ossia::audio_inlet>> to[2];
  std::unique_ptr<ossia::nodes::forward_ports> none;
  g->add_node(from);
  g->add_node(parent);
  std::vector<ossia::edge_ptr> cables;
  const bool parent_first = GENERATE(true, false);
  const auto propagate = [&] {
    ossia::nodes::connect_forward(*g, from, *from->out, parent, 0, none, true);
  };
  if(parent_first)
  {
    ossia::nodes::connect_forward(*g, from, *from->out, parent, 0, none);
    CHECK(!from->out->fallback);
    propagate();
    CHECK(from->out->targets.size() == 1);
  }
  for(auto& n : to)
  {
    n = std::make_shared<sink<ossia::audio_inlet>>();
    g->add_node(n);
    auto& c = cables.emplace_back(ossia::make_glutton_edge(*g, 0, 0, from, n));
    c->off = true;
    g->connect(c);
  }
  if(!parent_first)
    propagate();

  const auto forwarded = [&] {
    return ossia::contains(from->out->targets, from->out->fallback)
           && ossia::contains(parent->audio_in.sources, from->out->fallback);
  };
  const auto fallback = from->out->fallback;
  REQUIRE(fallback);
  int allocations = 0, frees = 0;
  for(int i = 0; i < 16; i++)
  {
    {
      alloc_counter::scope s;
      cables[0]->set_enabled(i & 1);
      cables[1]->set_enabled(i & 2);
      allocations += s.allocations();
      frees += s.frees();
    }
    CHECK(from->out->fallback == fallback);
    CHECK(forwarded() == ((i & 3) == 0));
    CHECK(int(from->out->targets.size()) == std::max(1, (i & 1) + ((i >> 1) & 1)));
  }
  CHECK(allocations == 0);
  CHECK(frees == 0);

  CHECK(!forwarded());
  SECTION("the others are removed")
  {
    g->disconnect(cables[0]);
    CHECK(!forwarded());
    g->remove_node(to[1]);
    CHECK(forwarded());
  }
  SECTION("asked twice, then taken away while it is off")
  {
    propagate();
    CHECK(from->out->fallback == fallback);
    ossia::nodes::disconnect_forward(*g, *from->out, *parent);
    CHECK(!from->out->fallback);
    for(auto& c : cables)
      c->set_enabled(false);
    CHECK(from->out->targets.empty());
    CHECK(parent->audio_in.sources.empty());
  }
  SECTION("the outlet is made anew")
  {
    auto out = new ossia::audio_outlet;
    ossia::recabler{from, g, {}, {out}}();
    from->out = out;
    CHECK(out->fallback == fallback);
    for(auto& c : cables)
      c->set_enabled(false);
    CHECK(forwarded());
  }
  SECTION("the parent goes")
  {
    g->remove_node(parent);
    CHECK(!from->out->fallback);
    for(auto& c : cables)
      c->set_enabled(false);
    CHECK(from->out->targets.empty());
  }
}

TEST_CASE("Nodes sorted again by a cable that is turned on do not allocate", "[inlet_sources][alloc]")
{
  struct relay final : ossia::graph_node
  {
    ossia::value_inlet* in = new ossia::value_inlet;
    ossia::value_outlet* out = new ossia::value_outlet;
    relay()
    {
      m_inlets.push_back(in);
      m_outlets.push_back(out);
    }
    std::string label() const noexcept override { return "relay"; }
    int runs{};
    void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
    {
      runs++;
    }
  };
  ossia::execution_state st;
  st.bufferSize = 64;
  auto g = ossia::make_graph({});
  std::vector<std::shared_ptr<relay>> nodes;
  for(int i = 0; i < 64; i++)
    g->add_node(nodes.emplace_back(std::make_shared<relay>()));
  std::vector<ossia::edge_ptr> up, down;
  for(int i = 1; i < 64; i++)
  {
    g->connect(up.emplace_back(
        ossia::make_glutton_edge(*g, 0, 0, nodes[i - 1], nodes[i])));
    auto& e = down.emplace_back(
        ossia::make_glutton_edge(*g, 0, 0, nodes[i], nodes[i - 1]));
    e->off = true;
    g->connect(e);
  }
  int allocations = 0, frees = 0;
  for(int i = 0; i < 8; i++)
  {
    for(auto& n : nodes)
      n->request({});
    st.begin_tick();
    {
      alloc_counter::scope s;
      for(auto& e : i % 2 ? up : down)
        e->set_enabled(false);
      for(auto& e : i % 2 ? down : up)
        e->set_enabled(true);
      g->state(st);
      if(i >= 2)
      {
        allocations += s.allocations();
        frees += s.frees();
      }
    }
    CHECK(ossia::all_of(nodes, [i](const auto& n) { return n->runs == i + 1; }));
    for(auto& n : nodes)
      n->disable();
    st.commit();
  }
  CHECK(allocations == 0);
  CHECK(frees == 0);
  g->clear();
}

TEST_CASE("Requests that a node has no room for are counted", "[inlet_sources][alloc]")
{
  struct node final : ossia::nonowning_graph_node
  {
    int missed{};
    std::string label() const noexcept override { return "node"; }
    void token_missed(const ossia::token_request&) noexcept override { missed++; }
  } n;
  const bool room = GENERATE(false, true);
  if(room)
    n.reserve_requests(ossia::graph_node::split_requests);
  ossia::token_request tk;
  tk.date = ossia::time_value{10};
  alloc_counter::scope s;
  for(int i = 0; i < 40; i++)
    n.request(tk);
  CHECK(s.allocations() == (room ? 0 : 1));
  const auto taken = n.requested_tokens.size();
  CHECK(taken >= ossia::graph_node::split_requests);
  CHECK(n.refused_requests() == 40 - taken);
  CHECK(n.missed == int(40 - taken));
  n.requested_tokens.clear();
  n.request(tk);
  // It did not go on from the last one it ran
  CHECK(n.requested_tokens.back().discontinuity);
}

TEST_CASE("Many releases of the notes of an outlet", "[inlet_sources][alloc]")
{
  ossia::midi_outlet out;
  out->messages.reserve(256);
  out.held.track(libremidi::from_midi1::note_on(1, 60, 100));
  alloc_counter::scope s;
  for(int i = 0; i < 40; i++)
    out.release_held_notes_at(i);
  out.post_process();
  CHECK(s.allocations() == 0);
  CHECK(out->messages.size() == 1);
  CHECK(out->messages[0].timestamp == 0);
}
