#include <Protocols/MIDIDevices/MidiMessageIndex.hpp>

#include <ossia/detail/hash_map.hpp>

#include <catch2/catch_test_macros.hpp>

#include <random>
#include <vector>

using Protocols::MIDIDevices::midi_message_index;

namespace
{
struct binding
{
  int id;
};

// The key the MIDI device protocol used to look its bindings up with.
constexpr uint32_t hashKey(int status, int channel, int number) noexcept
{
  return (uint32_t(status & 0xF0) << 16) | (uint32_t(channel & 0x1F) << 8)
         | uint32_t(number & 0xFF);
}
}

TEST_CASE("a MIDI message reaches the bindings of its status, channel and number", "[midi]")
{
  binding cc7{1}, cc7bis{2}, note60{3};
  midi_message_index<binding> idx;
  idx.add(0xB0, 3, 7, &cc7);
  idx.add(0xB0, 3, 7, &cc7bis);
  idx.add(0x90, 3, 60, &note60);
  CHECK(idx.size() == 2);

  const auto* b = idx.find(0xB0, 3, 7);
  REQUIRE(b);
  REQUIRE(b->size() == 2);
  CHECK((*b)[0] == &cc7);
  CHECK((*b)[1] == &cc7bis);

  REQUIRE(idx.find(0x90, 3, 60));
  CHECK(idx.find(0x90, 3, 60)->front() == &note60);

  CHECK(!idx.find(0xB0, 4, 7));  // other channel
  CHECK(!idx.find(0xB0, 3, 8));  // other number
  CHECK(!idx.find(0x90, 3, 7));  // other status
  CHECK(!idx.find(0x80, 3, 60)); // note off was not added
}

TEST_CASE("what no channel message carries addresses nothing", "[midi]")
{
  binding b{1};
  midi_message_index<binding> idx;
  // An invalid message (the protocol passes status 0), system messages, and
  // channels and numbers no wire byte can encode.
  idx.add(0x00, 1, 0, &b);
  idx.add(0x70, 1, 0, &b);
  idx.add(0xF0, 1, 0, &b);
  idx.add(0xB0, 0, 1, &b);
  idx.add(0xB0, 17, 1, &b);
  idx.add(0xB0, 1, 128, &b);
  idx.add(0xB0, 1, -1, &b);
  CHECK(idx.size() == 0);

  for(int status : {0x00, 0x70, 0xF0, 0xF8})
    CHECK(!idx.find(status, 1, 0));
  CHECK(!idx.find(0xB0, 0, 1));
  CHECK(!idx.find(0xB0, 17, 1));
  CHECK(!idx.find(0xB0, 1, 128));
  CHECK(!idx.find(0xB0, 1, -1));
}

TEST_CASE("every channel message has its own slot", "[midi]")
{
  // 7 statuses x 16 channels x 128 numbers.
  std::vector<binding> all;
  all.reserve(7 * 16 * 128);
  midi_message_index<binding> idx;
  for(int s = 0x80; s <= 0xE0; s += 0x10)
    for(int ch = 1; ch <= 16; ch++)
      for(int n = 0; n < 128; n++)
      {
        all.push_back({int(all.size())});
        idx.add(s, ch, n, &all.back());
      }
  REQUIRE(idx.size() == all.size());

  int i = 0;
  for(int s = 0x80; s <= 0xE0; s += 0x10)
    for(int ch = 1; ch <= 16; ch++)
      for(int n = 0; n < 128; n++, i++)
      {
        const auto* b = idx.find(s, ch, n);
        REQUIRE(b);
        REQUIRE(b->size() == 1);
        CHECK(b->front()->id == i);
      }
}

TEST_CASE("the table answers as the hash map it replaces", "[midi]")
{
  std::mt19937 rng{20261221};
  std::uniform_int_distribution<int> status{0x8, 0xE}, channel{1, 16}, number{0, 127};

  std::vector<binding> bindings(3000);
  midi_message_index<binding> idx;
  ossia::hash_map<uint32_t, std::vector<binding*>> reference;
  for(int i = 0; i < (int)bindings.size(); i++)
  {
    bindings[i].id = i;
    const int s = status(rng) << 4, ch = channel(rng), n = number(rng);
    idx.add(s, ch, n, &bindings[i]);
    reference[hashKey(s, ch, n)].push_back(&bindings[i]);
  }
  CHECK(idx.size() == reference.size());

  for(int k = 0; k < 20000; k++)
  {
    const int s = status(rng) << 4, ch = channel(rng), n = number(rng);
    const auto* b = idx.find(s, ch, n);
    auto it = reference.find(hashKey(s, ch, n));
    if(it == reference.end())
    {
      CHECK(!b);
      continue;
    }
    REQUIRE(b);
    CHECK(*b == it->second);
  }
}
