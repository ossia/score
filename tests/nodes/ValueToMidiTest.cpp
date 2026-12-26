// SPDX-License-Identifier: GPL-3.0-or-later
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>

#include <Advanced/MidiScaler/ArrayToMidi.hpp>
#include <Advanced/MidiScaler/ValueToMidi.hpp>
#include <avnd/binding/ossia/data_node.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

namespace
{
using Bytes = std::vector<int>;
using Packet = std::pair<std::int64_t, Bytes>;

Bytes bytes_of(const libremidi::message& m)
{
  return Bytes(m.bytes.begin(), m.bytes.end());
}

std::vector<Bytes> run(mtk::ValueToMidi& n, std::vector<std::pair<int, float>> values)
{
  n.inputs.value.values.clear();
  for(auto [t, v] : values)
    n.inputs.value.values[t] = v;
  n.outputs.midi.midi_messages.clear();
  n();
  std::vector<Bytes> out;
  for(const auto& m : n.outputs.midi)
    out.push_back(bytes_of(m));
  return out;
}

std::vector<Bytes> parse(const Bytes& list)
{
  mtk::ArrayToMidi n;
  n.parse(list, 0);
  std::vector<Bytes> out;
  for(const auto& m : n.outputs.midi)
    out.push_back(bytes_of(m));
  return out;
}

struct MidiConsumer final : ossia::nonowning_graph_node
{
  ossia::midi_inlet input;
  std::vector<Packet> received;
  MidiConsumer() { m_inlets.push_back(&input); }
  std::string label() const noexcept override { return "consumer"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    for(const auto& packet : input.data.messages)
    {
      const auto message = libremidi::midi1_from_ump(packet);
      received.emplace_back(packet.timestamp, bytes_of(message));
    }
  }
};

template <typename Node>
struct Graph
{
  ossia::execution_state state;
  std::shared_ptr<oscr::safe_node<Node>> source;
  std::shared_ptr<MidiConsumer> consumer = std::make_shared<MidiConsumer>();
  std::shared_ptr<ossia::graph_interface> graph = ossia::make_graph({});

  Graph()
  {
    state.sampleRate = 1000;
    state.bufferSize = 16;
    state.samples_since_start = 16;
    source = std::make_shared<oscr::safe_node<Node>>(16, 1000., 1);
    source->finish_init();
    source->audio_configuration_changed(ossia::exec_state_facade{&state});
    graph->add_node(source);
    graph->add_node(consumer);
    graph->connect(graph->allocate_edge(
        ossia::immediate_glutton_connection{}, source->root_outputs()[0],
        &consumer->input, source, consumer));
  }

  void write(const ossia::value& v, int t)
  {
    source->root_inputs()[0]->template target<ossia::value_port>()->write_value(v, t);
  }

  std::vector<Packet> tick()
  {
    ossia::token_request tk;
    tk.length_sample = 16;
    tk.date.impl = 16 * 705600;
    source->request(tk);
    consumer->request(tk);
    graph->state(state);
    state.commit();
    return consumer->received;
  }
};
}

TEST_CASE("Value to MIDI: controllers", "[nodes][value_to_midi]")
{
  mtk::ValueToMidi n;
  n.inputs.number.value = 74;
  n.inputs.channel.value = 3;
  CHECK(run(n, {{0, 0.f}, {4, 0.5f}, {8, 1.f}})
        == std::vector<Bytes>{{0xB2, 74, 0}, {0xB2, 74, 64}, {0xB2, 74, 127}});
  SECTION("values outside 0 - 1 are clipped")
  {
    n.inputs.only_changes.value = false;
    CHECK(run(n, {{0, -3.f}, {1, 7.f}})
          == std::vector<Bytes>{{0xB2, 74, 0}, {0xB2, 74, 127}});
  }
}

TEST_CASE("Value to MIDI: only changes", "[nodes][value_to_midi]")
{
  mtk::ValueToMidi n;
  n.inputs.number.value = 1;
  CHECK(run(n, {{0, 0.5f}, {1, 0.501f}, {2, 0.6f}})
        == std::vector<Bytes>{{0xB0, 1, 64}, {0xB0, 1, 76}});
  CHECK(run(n, {{0, 0.6f}}).empty());
  SECTION("a new controller sends again")
  {
    n.inputs.number.value = 2;
    CHECK(run(n, {{0, 0.6f}}) == std::vector<Bytes>{{0xB0, 2, 76}});
  }
  SECTION("off, every value is sent")
  {
    n.inputs.only_changes.value = false;
    CHECK(run(n, {{0, 0.6f}}) == std::vector<Bytes>{{0xB0, 1, 76}});
  }
}

TEST_CASE("Value to MIDI: 14-bit controllers", "[nodes][value_to_midi]")
{
  mtk::ValueToMidi n;
  n.inputs.kind.value = mtk::ValueToMidi::Kind::CC14;
  n.inputs.number.value = 7;
  CHECK(run(n, {{0, 1.f}}) == std::vector<Bytes>{{0xB0, 7, 127}, {0xB0, 39, 127}});
  CHECK(run(n, {{0, 0.5f}}) == std::vector<Bytes>{{0xB0, 7, 64}, {0xB0, 39, 0}});
  SECTION("numbers above 31 have no fine part and send nothing")
  {
    n.inputs.number.value = 40;
    CHECK(run(n, {{0, 0.25f}}).empty());
  }
}

TEST_CASE("Value to MIDI: pitch bend is centred at 0.5", "[nodes][value_to_midi]")
{
  mtk::ValueToMidi n;
  n.inputs.kind.value = mtk::ValueToMidi::Kind::PitchBend;
  n.inputs.channel.value = 16;
  CHECK(run(n, {{0, 0.f}, {1, 0.5f}, {2, 1.f}})
        == std::vector<Bytes>{{0xEF, 0, 0}, {0xEF, 0, 64}, {0xEF, 127, 127}});
}

TEST_CASE("Value to MIDI: pressure and program change", "[nodes][value_to_midi]")
{
  mtk::ValueToMidi n;
  n.inputs.number.value = 60;
  n.inputs.kind.value = mtk::ValueToMidi::Kind::Pressure;
  CHECK(run(n, {{0, 1.f}}) == std::vector<Bytes>{{0xD0, 127}});
  n.inputs.kind.value = mtk::ValueToMidi::Kind::PolyPressure;
  CHECK(run(n, {{0, 1.f}}) == std::vector<Bytes>{{0xA0, 60, 127}});
  n.inputs.kind.value = mtk::ValueToMidi::Kind::Program;
  CHECK(run(n, {{0, 5.f / 127.f}}) == std::vector<Bytes>{{0xC0, 5}});
}

TEST_CASE("Array to MIDI: one message per list", "[nodes][array_to_midi]")
{
  CHECK(parse({0x90, 60, 100}) == std::vector<Bytes>{{0x90, 60, 100}});
  CHECK(parse({0xC3, 12}) == std::vector<Bytes>{{0xC3, 12}});
  CHECK(parse({0xF8}) == std::vector<Bytes>{{0xF8}});
}

TEST_CASE("Array to MIDI: several messages and running status", "[nodes][array_to_midi]")
{
  CHECK(
      parse({0x90, 60, 100, 0x80, 60, 0, 0xB0, 1, 10, 2, 20})
      == std::vector<Bytes>{{0x90, 60, 100}, {0x80, 60, 0}, {0xB0, 1, 10}, {0xB0, 2, 20}});
  CHECK(
      parse({0x90, 60, 100, 0xF8, 64, 90})
      == std::vector<Bytes>{{0x90, 60, 100}, {0xF8}, {0x90, 64, 90}});
}

TEST_CASE("Array to MIDI: system exclusive", "[nodes][array_to_midi]")
{
  CHECK(
      parse({0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7})
      == std::vector<Bytes>{{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7}});
  CHECK(parse({0xF0, 0x7E, 0x7F}).empty());
  CHECK(parse({0xF0, 1, 2, 0x90, 60, 100}) == std::vector<Bytes>{{0x90, 60, 100}});
}

TEST_CASE("Array to MIDI: malformed lists", "[nodes][array_to_midi]")
{
  CHECK(parse({60, 100}).empty());
  CHECK(parse({0x90, 60}).empty());
  CHECK(parse({0x90, 60, 0xB0, 7, 100}) == std::vector<Bytes>{{0xB0, 7, 100}});
  CHECK(parse({0x90, 60, 300}).empty());
  CHECK(parse({0x90, -1, 100}).empty());
  CHECK(parse({0xF2, 1}).empty());
  CHECK(parse({0xF2, 1, 2}) == std::vector<Bytes>{{0xF2, 1, 2}});
}

TEST_CASE("Value to MIDI through a graph cable", "[nodes][value_to_midi]")
{
  Graph<mtk::ValueToMidi> g;
  g.source->impl.effect.inputs.number.value = 7;
  g.write(0.5f, 3);
  g.write(1.f, 9);
  CHECK(
      g.tick()
      == std::vector<Packet>{{3, {0xB0, 7, 64}}, {9, {0xB0, 7, 127}}});
}

TEST_CASE("Array to MIDI through a graph cable", "[nodes][array_to_midi]")
{
  Graph<mtk::ArrayToMidi> g;
  g.write(std::vector<ossia::value>{0x90, 60, 100}, 2);
  g.write(std::vector<ossia::value>{0x80, 60, 0}, 2);
  g.write(std::vector<ossia::value>{0xB0, 1, 10.f}, 5);
  CHECK(
      g.tick()
      == std::vector<Packet>{
          {2, {0x90, 60, 100}}, {2, {0x80, 60, 0}}, {5, {0xB0, 1, 10}}});
}
