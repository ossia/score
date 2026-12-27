// The merge of several cables and the forwarding out of intervals do not
// allocate once running. The cases of libossia's ForwardNodeTest are built with
// these.

#include "AllocCounter.hpp"

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph.hpp>
#include <ossia/dataflow/graph/graph_static.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <libremidi/ump_events.hpp>

#include <chrono>

using namespace ossia;

namespace
{
struct player final : graph_node
{
  midi_outlet* midi = new midi_outlet;
  value_outlet* value = new value_outlet;
  audio_outlet* audio = new audio_outlet;
  int channel{};
  int64_t shift{};
  int tick{};

  player()
  {
    m_outlets.push_back(midi);
    m_outlets.push_back(value);
    m_outlets.push_back(audio);
  }
  std::string label() const noexcept override { return "player"; }
  void run(const token_request&, exec_state_facade) noexcept override
  {
    for(int i = 0; i < 16; i++)
    {
      auto m = (tick & 1) ? libremidi::from_midi1::note_off(channel, 40 + i, 0)
                          : libremidi::from_midi1::note_on(channel, 40 + i, 100);
      m.timestamp = i * 32 + shift;
      midi->data.messages.push_back(m);
      value->data.write_value(float(i), i * 32 + shift);
    }
    audio->data.set_channels(2);
    for(auto& c : audio->data)
      c.resize(512);
    tick++;
  }
};

struct reader final : graph_node
{
  midi_inlet* midi = new midi_inlet;
  value_inlet* value = new value_inlet;
  audio_inlet* audio = new audio_inlet;
  std::size_t messages{}, values{};
  reader()
  {
    m_inlets.push_back(midi);
    m_inlets.push_back(value);
    m_inlets.push_back(audio);
  }
  std::string label() const noexcept override { return "reader"; }
  void run(const token_request&, exec_state_facade) noexcept override
  {
    messages = midi->data.messages.size();
    values = value->data.get_data().size();
  }
};
}

TEST_CASE("Merging and forwarding do not allocate in the tick", "[forward][alloc]")
{
  auto gg = std::make_unique<ossia::tc_graph>();
  auto& g = *gg;
  ossia::execution_state e;
  e.bufferSize = 512;
  e.sampleRate = 48000;

  auto itv = std::make_shared<nodes::interval>();
  auto root = std::make_shared<nodes::forward_node>();
  auto ports = std::make_shared<nodes::port_forward_node>();
  auto mi = new midi_inlet;
  auto mo = new midi_outlet;
  auto vi = new value_inlet;
  auto vo = new value_outlet;
  auto ai = new audio_inlet;
  auto ao = new audio_outlet;
  ports->add(mi, mo);
  ports->add(vi, vo);
  ports->add(ai, ao);
  auto out = std::make_shared<reader>();

  nodes::set_forward_parent(g, itv, root, 0);
  std::vector<std::shared_ptr<player>> players;
  auto edge = [&](node_ptr a, outlet* o, node_ptr b, inlet* i) {
    g.connect(g.allocate_edge(immediate_glutton_connection{}, o, i, a, b));
  };
  auto stock = nodes::forward_ports::make(2);
  for(int i = 0; i < 4; i++)
  {
    auto p = std::make_shared<player>();
    p->channel = i / 2;
    p->shift = i;
    players.push_back(p);
    nodes::connect_forward(g, p, *p->midi, itv, i, stock);
    edge(p, p->value, ports, vi);
    edge(p, p->audio, ports, ai);
  }
  edge(root, &root->more->midi_out, ports, mi);
  edge(ports, mo, out, out->midi);
  edge(ports, vo, out, out->value);
  edge(ports, ao, out, out->audio);

  auto tick = [&] {
    const simple_token_request t{0_tv, 512_tv};
    for(auto& p : players)
      p->request(t);
    itv->request(t);
    root->request(t);
    ports->request(t);
    out->request(t);
    e.begin_tick();
    g.state(e);
    e.commit();
  };
  for(int i = 0; i < 8; i++)
    tick();
  CHECK(out->values == 64);

  int allocations = 0;
  {
    alloc_counter::scope s;
    for(int i = 0; i < 64; i++)
      tick();
    allocations = s.allocations();
  }
  CHECK(allocations == 0);
  // The note offs of the last tick: two players per channel, one off each
  CHECK(out->messages == 32);
}

TEST_CASE("Cost of the merge of MIDI cables", "[.][forward][benchmark]")
{
  for(int sources : {1, 2, 4, 16, 64})
  {
    std::vector<midi_outlet> outs(sources);
    std::vector<value_vector<libremidi::ump>> written(sources);
    for(int s = 0; s < sources; s++)
      for(int i = 0; i < 16; i++)
      {
        auto m = (i & 1) ? libremidi::from_midi1::note_off(0, 40 + i / 2, 0)
                         : libremidi::from_midi1::note_on(0, 40 + i / 2, 100);
        m.timestamp = i * 32 + s;
        written[s].push_back(m);
      }
    midi_merge merge;
    for(int s = 0; s < sources; s++)
      merge.sources.push_back(
          {.edge = reinterpret_cast<const graph_edge*>(std::size_t(s + 1))});
    value_vector<libremidi::ump> in;

    auto measure = [&](bool merged) {
      constexpr int N = 20000;
      const auto t0 = std::chrono::steady_clock::now();
      std::size_t total = 0;
      for(int k = 0; k < N; k++)
      {
        in.clear();
        for(int s = 0; s < sources; s++)
        {
          merge.sources[s].begin = in.size();
          in.insert(in.end(), written[s].begin(), written[s].end());
          merge.sources[s].end = in.size();
        }
        if(merged)
          merge.merge(in, 0);
        total += in.size();
      }
      const auto t1 = std::chrono::steady_clock::now();
      return std::pair{std::chrono::duration<double, std::nano>(t1 - t0).count() / N, total};
    };
    measure(true);
    const auto [plain, n0] = measure(false);
    const auto [merged, n1] = measure(true);
    WARN(
        sources << " cables, 16 messages each: " << plain << " ns appended, " << merged
                << " ns merged per buffer");
  }
}
