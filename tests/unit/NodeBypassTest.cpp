// libossia's own tests of the bypass of a node, and what the execution thread
// allocates when it is switched.

#include "AllocCounter.hpp"

#include <Dataflow/BypassTest.cpp>

TEST_CASE("A switch allocates nothing on the execution thread", "[bypass][alloc]")
{
  for(int channels : {1, 2, 8})
  {
    INFO(channels << " channels");
    chain c{64};
    c.src->channels = channels;
    c.src->notes.reserve(16);
    c.fx->channels_out = 2;
    for(auto& h : c.sink->heard)
      h.reserve(1 << 16);
    c.sink->heard_side.reserve(1 << 16);
    c.sink->channels.reserve(1024);
    c.sink->messages.reserve(1024);
    c.sink->values.reserve(1024);

    // Once around, for the ports and the pools to have their size.
    auto buffers = std::make_unique<bypass_buffers>(8, 64, 2);
    c.fx->set_bypass_buffers(buffers);
    for(bool b : {true, false, true, false})
    {
      for(int p = 0; p < 10; p++)
        c.src->notes.push_back(note(true, 50 + p, 3));
      c.tick(2);
      c.fx->set_bypass(b, {0, 0});
      c.tick(20);
    }

    for(int16_t port : {0, 1, 2})
    {
      INFO("route " << port);
      for(int p = 0; p < 10; p++)
        c.src->notes.push_back(note(true, 50 + p, 3));

      int allocations{};
      {
        alloc_counter::scope count;
        c.tick(2);
        c.fx->set_bypass(true, {port, port});
        c.tick(12);
        c.fx->set_bypass(false, {port, port});
        c.tick(12);
        allocations = count.allocations();
      }
      CHECK(allocations == 0);
      CHECK(c.sink->sounding.empty());
    }
  }
}

TEST_CASE("The most notes that can be held are released without an allocation", "[bypass][midi][alloc]")
{
  for(int16_t port : {0, 1})
  {
    INFO("route " << port);
    chain c{64};
    c.src->notes.reserve(128);
    for(auto& h : c.sink->heard)
      h.reserve(1 << 16);
    c.sink->heard_side.reserve(1 << 16);
    // The ports of the node grow into its buffers, not those it feeds
    c.sink->midi->data.messages.reserve(4096);
    c.sink->channels.reserve(1024);
    c.sink->messages.reserve(1 << 14);
    auto buffers = std::make_unique<bypass_buffers>(8, 64, 2);
    c.fx->set_bypass_buffers(buffers);
    const auto hold_all = [&] {
      for(int channel = 0; channel < 16; channel++)
      {
        for(int half : {0, 64})
        {
          for(int p = 0; p < 64; p++)
          {
            auto m = note(true, half + p, 0);
            m.data[0] |= uint32_t(channel) << 16;
            c.src->notes.push_back(m);
          }
          libremidi::ump pedal;
          pedal.data[0] = (2u << 28) | (0xBu << 20) | (uint32_t(channel) << 16)
                          | (64u << 8) | 127u;
          pedal.timestamp = 0;
          c.src->notes.push_back(pedal);
          c.tick();
        }
      }
    };
    c.tick();
    hold_all();
    REQUIRE(c.src->midi->held.count() == 2048);
    int allocations{};
    {
      alloc_counter::scope count;
      c.fx->set_bypass(true, {port, port});
      c.tick(3);
      allocations = count.allocations();
    }
    CHECK(allocations == 0);
    CHECK(c.sink->sounding.empty());
    CHECK(c.fx->playing.empty());

    if(port == 1)
    {
      hold_all();
      REQUIRE(c.sink->sounding.count() == 2048);
      {
        alloc_counter::scope count;
        c.fx->set_bypass(false, {port, port});
        c.tick(3);
        allocations = count.allocations();
      }
      CHECK(allocations == 0);
      CHECK(c.sink->sounding.empty());
    }
  }
}
