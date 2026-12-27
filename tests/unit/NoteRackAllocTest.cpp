// The nodes of a note rack allocate nothing while they play: hits, cuts, notes
// that end, edits.

#include "AllocCounter.hpp"

#include <Dataflow/NoteRackRig.hpp>

#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_parameter.hpp>

#include <chrono>

namespace
{
struct measured
{
  int allocations{};
  int frees{};
  double worst_us{};
  double mean_us{};
};

//! Hits all over the pads, and what the devices send along.
void play_all_over(rack_rig& r, int pads)
{
  r.source->f = [pads](auto&, midi_outlet& out, const token_request& tk) {
    const int n = int(tk.prev_date.impl / buffer);
    for(int k = 0; k < 8; k++)
    {
      const int pitch = 24 + (n + k) % std::min(pads, 100);
      out->messages.push_back(note(true, pitch, k * 60));
      out->messages.push_back(note(false, pitch, k * 60 + 30));
    }
    for(int k = 0; k < 64; k++)
    {
      libremidi::ump m;
      m.timestamp = k * 8;
      m.data[0] = cmidi2_ump_midi1_pitch_bend(0, 0, n % 1000);
      out->messages.push_back(m);
      m.data[0] = cmidi2_ump_midi1_caf(0, 0, k);
      out->messages.push_back(m);
      out->messages.push_back(cc(74, k, k * 8));
    }
    out->messages.push_back(cc(1, n % 128, 200));
    out->messages.push_back(cc(64, n % 2 ? 127 : 0, 300));
  };
  r.audio->f = [](auto&, auto&, auto&) { };
  r.midi->f = [](auto&, auto&, auto&) { };
  r.values->f = [](auto&, auto&, auto&) { };
}

measured measure(rack_rig& r)
{
  for(int i = 0; i < 1000; i++)
    r.tick();
  measured m;
  constexpr int count = 4000;
  double total = 0.;
  alloc_counter::scope scope;
  for(int i = 0; i < count; i++)
  {
    const auto t0 = std::chrono::steady_clock::now();
    r.tick();
    const std::chrono::duration<double, std::micro> t
        = std::chrono::steady_clock::now() - t0;
    total += t.count();
    m.worst_us = std::max(m.worst_us, t.count());
  }
  m.allocations = scope.allocations();
  m.frees = scope.frees();
  m.mean_us = total / count;
  return m;
}

void silent(rack_rig::pad& p)
{
  p.sound->f = [](auto&, audio_outlet& out, const token_request&) {
    out->set_channels(2);
    for(auto& c : *out)
    {
      c.resize(buffer);
      std::fill(c.begin(), c.end(), 0.1);
    }
  };
}
}

TEST_CASE("note rack: no allocation while it plays", "[note_rack][rt]")
{
  const bool events = GENERATE(false, true);
  const auto [with_graph, empty] = GENERATE(
      std::pair{0, 0}, std::pair{16, 0}, std::pair{0, 128}, std::pair{16, 112});
  rack_rig r;
  for(int i = 0; i < with_graph; i++)
  {
    auto p = r.add_pad(uint8_t(24 + i));
    silent(*p);
    p->settings.cuts_itself = i % 3 == 0;
    p->settings.toggled = i % 2;
    p->settings.back_to = 0.f;
    if(events)
      r.listen(
          *p, {rack_event::on, rack_event::off, rack_event::gate, rack_event::velocity,
               rack_event::pressure, rack_event::bend, rack_event::slide});
    for(auto& n : p->listeners)
      n->f = [](auto&, auto&, auto&) { };
  }
  for(int i = 0; i < empty; i++)
    r.add_pad(uint8_t(24 + (with_graph + i) % 100), false);
  const int all = with_graph + empty;
  for(int i = 0; i < all; i++)
    r.pads[i]->cuts = {(i + 1) % all, (i + 5) % all};
  r.update();
  play_all_over(r, std::max(1, all));

  const auto m = measure(r);
  WARN(
      with_graph << " pads and " << empty << " empty ones"
                 << (events ? ", all events: " : ": ") << m.mean_us
                 << " us on average, " << m.worst_us << " us at worst");
  CHECK(m.allocations == 0);
  CHECK(m.frees == 0);
}

TEST_CASE("note rack: no allocation when it is edited", "[note_rack][rt]")
{
  rack_rig r;
  for(int i = 0; i < 16; i++)
    r.add_pad(uint8_t(24 + i), i % 2 == 0);
  play_all_over(r, 16);
  for(int i = 0; i < 100; i++)
    r.tick();

  note_rack_node::layout l;
  for(auto& p : r.pads)
    l.pads.push_back(
        {.pad = p->state,
         .settings = {.back_to = std::string(100, 'x'), .sends = 72},
         .graph = p->graph,
         .note = uint8_t(p->note + 1)});
  l.pads.pop_back();
  l.finish();

  alloc_counter::scope scope;
  r.rack->replace(l);
  CHECK(scope.allocations() == 0);
  CHECK(scope.frees() == 0);
}

TEST_CASE("note rack: more messages than a pad has room for", "[note_rack][rt]")
{
  rack_rig r;
  auto p = r.add_pad(36);
  silent(*p);
  r.audio->f = [](auto&, auto&, auto&) { };
  r.midi->f = [](auto&, auto&, auto&) { };
  r.values->f = [](auto&, auto&, auto&) { };
  p->notes->f = [](auto&, auto&, auto&) { };
  p->values->f = [](auto&, auto&, auto&) { };
  int starts = 0, ends = 0;
  p->sound->f = [&](midi_inlet& in, audio_outlet&, const token_request&) {
    for(auto& m : in->messages)
    {
      const auto status = (m.data[0] >> 20) & 0xF;
      starts += status == 0x9;
      ends += status == 0x8;
    }
  };
  const int channels = 16;
  bool flood = false;
  r.source->f = [&](auto&, midi_outlet& out, const token_request&) {
    if(!std::exchange(flood, false))
      return;
    const auto send = [&](bool on, int channel, int at) {
      auto m = note(on, 36, at);
      m.data[0] |= uint32_t(channel) << 16;
      out->messages.push_back(m);
    };
    for(int i = 0; i < 10; i++)
      for(int c = 0; c < channels; c++)
        send(true, c, i);
    for(int i = 0; i < 400; i++)
      out->messages.push_back(cc(1, i % 128, 100));
    for(int c = 0; c < channels; c++)
      send(false, c, 200);
  };
  r.source->out->messages.reserve(1024);
  for(auto in : {&r.rack->in, &p->sound->in, &p->notes->in, &p->values->in})
    (*in)->messages.reserve(1024);
  for(int i = 0; i < 8; i++)
    r.tick();
  flood = true;
  {
    alloc_counter::scope scope;
    r.tick();
    CHECK(scope.allocations() == 0);
  }
  CHECK(p->state->refused > 0);
  CHECK(starts >= channels);
  CHECK(ends == channels);
  CHECK(!p->state->held);
}

TEST_CASE("a gate that many nodes wait for", "[step_gate][rt]")
{
  struct sender final : ossia::nonowning_graph_node
  {
    ossia::value_outlet out;
    sender() { m_outlets.push_back(&out); }
    std::string label() const noexcept override { return "sender"; }
  };
  ossia::net::generic_device dev{"test"};
  std::vector<std::unique_ptr<sender>> nodes;
  std::vector<ossia::net::parameter_base*> addresses;
  ossia::execution_state st;
  st.bufferSize = 64;
  st.register_device(&dev);
  st.apply_device_changes();
  ossia::step_gate outer, inner;
  inner.parent = &outer;
  for(int i = 0; i < 200; i++)
  {
    auto& n = *nodes.emplace_back(std::make_unique<sender>());
    addresses.push_back(ossia::net::create_node(dev, "/n" + std::to_string(i))
                            .create_parameter(ossia::val_type::FLOAT));
    n.out.address = addresses.back();
    n.address_gate = i % 2 ? &inner : &outer;
  }
  for(int buffer = 1; buffer <= 3; buffer++)
  {
    st.begin_tick();
    outer.begin();
    inner.begin();
    for(auto& n : nodes)
      n->out->write_value(float(buffer), 10);
    {
      alloc_counter::scope scope;
      // Twice: once in the list
      for(int twice = 0; twice < 2; twice++)
        for(auto& n : nodes)
          n->address_gate->write(*n, st);
      CHECK(scope.allocations() == 0);
    }
    inner.set(0, buffer != 2);
    outer.set(0, true);
    inner.finish(st);
    CHECK(addresses[0]->value() == ossia::value{float(buffer - 1)});
    outer.finish(st);
    st.commit();
    for(auto& n : nodes)
      n->out->clear();
    CHECK(addresses[0]->value() == ossia::value{float(buffer)});
    CHECK(addresses[198]->value() == ossia::value{float(buffer)});
    CHECK(addresses[199]->value() == ossia::value{buffer == 2 ? 1.f : float(buffer)});
  }
}
