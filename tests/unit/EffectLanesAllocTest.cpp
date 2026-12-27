// The nodes of the effect sequencers allocate nothing while they play: steps that
// open and close, tails, patterns and a level of the input that change.

#include <Dataflow/EffectLanesRig.hpp>

#include "AllocCounter.hpp"

namespace
{
std::vector<effect_pattern> patterns()
{
  effect_pattern a, b;
  a.lanes = {steps("1-1-1-1-1-1-1-1-"), steps("-12-12--1212-1--")};
  b.lanes = {steps("-1-1-1-1-1-1-1-1"), steps("12121212--------")};
  return {a, b};
}

template <typename Rig>
void play(Rig& r)
{
  r.lanes[1]->cut = lane_cut::input;
  const auto pass = [&] {
    for(int i = 0; i < 200; i++)
    {
      if(i % 40 == 20)
        r.grid->select_pattern((i / 40) % 2);
      if(i % 10 == 5)
        r.grid->set_input_level(float((i / 10) % 3) / 2.f);
      r.tick();
    }
  };
  // The ports and the graph take their sizes.
  pass();
  int allocs{}, frees{};
  {
    alloc_counter::scope count;
    pass();
    allocs = count.allocations();
    frees = count.frees();
  }
  CHECK(allocs == 0);
  CHECK(frees == 0);
}
}

TEST_CASE("effect lanes: no allocation while audio plays", "[effects][rt]")
{
  for(bool parallel : {false, true})
  {
    audio_rig r{patterns(), 2, parallel};
    r.sink->f = [](auto&, auto&, auto&) { };
    play(r);
  }
}

TEST_CASE("effect lanes: no allocation while notes play", "[effects][rt]")
{
  for(bool parallel : {false, true})
  {
    midi_rig r{patterns(), 2, parallel};
    r.source->f = [](auto&, midi_outlet& out, const token_request& tk) {
      const int n = (tk.prev_date.impl / buffer) % 8;
      out->messages.push_back(note(n % 2 == 0, 60 + n / 2, 100));
    };
    r.sink->f = [](auto&, auto&, auto&) { };
    play(r);
  }
}

TEST_CASE("effect lanes: no allocation while values play", "[effects][rt]")
{
  for(bool parallel : {false, true})
  {
    value_rig r{patterns(), 2, parallel};
    r.source->f = [](auto&, value_outlet& out, const token_request& tk) {
      out->write_value(float(tk.prev_date.impl), 7);
    };
    r.sink->f = [](auto&, auto&, auto&) { };
    play(r);
  }
}

TEST_CASE("effect lanes: no allocation while a held chord is played", "[effects][rt]")
{
  for(bool parallel : {false, true})
  {
    midi_rig r{patterns(), 2, parallel};
    for(auto& l : r.chain.lanes)
      l.signals[midi_port::which].mix = {};
    r.reconnect();
    REQUIRE(r.lanes[0]->plays_held_notes());
    r.source->f = [](auto&, midi_outlet& out, const token_request& tk) {
      if(tk.prev_date.impl == 0)
        for(int i = 0; i < 6; i++)
          out->messages.push_back(note(true, 60 + i, i));
    };
    r.sink->f = [](auto&, auto&, auto&) { };
    int played = 0;
    r.fx[0]->f = [&](midi_inlet& in, auto&, auto&) { played += in->messages.size(); };
    play(r);
    CHECK(played > 100);
  }
}

namespace
{
using value_node = lambda_node<value_inlet, value_outlet>;
int allocations_with_text(value_node& source, value_node& sink, auto&& tick)
{
  auto seen = std::make_shared<int>();
  source.f = [](auto&, value_outlet& o, const token_request&) {
    o->write_value(std::string(4096, 'x'), 7);
  };
  sink.f = [seen](value_inlet& i, auto&, auto&) { *seen += i->get_data().size(); };
  for(int i = 0; i < 100; i++)
    tick();
  int n{};
  {
    alloc_counter::scope count;
    for(int i = 0; i < 100; i++)
      tick();
    n = count.allocations();
  }
  CHECK(*seen == 200);
  return n;
}
}

TEST_CASE("effect lanes: a long value is copied by the cables only", "[effects][rt]")
{
  effect_pattern off;
  off.lanes = {steps("----")};
  const bool parallel = GENERATE(false, true);
  value_rig r{{off}, 1, parallel};
  const int with = allocations_with_text(*r.source, *r.sink, [&] { r.tick(); });

  value_rig direct{{off}, 1, parallel};
  direct.g->disconnect(direct.source->out.cables().front());
  direct.g->disconnect(direct.sink->in.cables().front());
  direct.cable(direct.source, &direct.source->out, direct.sink, &direct.sink->in);
  const int without
      = allocations_with_text(*direct.source, *direct.sink, [&] { direct.tick(); });
  // The value itself, then a copy for each cable
  REQUIRE(without == 100 * 2);
  CHECK(with <= 100 * (1 + 5));
}

TEST_CASE("effect lanes: a further MIDI lane brings its storage along", "[effects][rt]")
{
  midi_rig r{{effect_pattern{}}, 4, true};
  const auto all = r.chain;
  r.chain.lanes.resize(1);
  r.reconnect();
  for(auto in : r.output->root_inputs())
    if(in->which() == midi_port::which)
      static_cast<midi_inlet*>(in)->merge.reset();

  for(std::size_t lanes : {2, 3, 4})
  {
    r.chain = all;
    r.chain.lanes.resize(lanes);
    auto before = std::move(r.edges);
    r.edges.clear();
    r.edges.reserve(effect_chain::max_edges(lanes));
    auto rooms = make_merge_rooms(r.chain);
    int allocations{}, frees{};
    {
      alloc_counter::scope count;
      rooms.install();
      connect(*r.g, r.chain, r.edges, before);
      allocations = count.allocations();
      frees = count.frees();
    }
    CHECK(allocations == 0);
    CHECK(frees == 0);
  }
}
