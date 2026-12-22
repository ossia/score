#include <Protocols/MIDIDevices/MidiDeviceMap.hpp>
#include <Protocols/MIDIDevices/MidiDeviceProtocol.hpp>

#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <catch2/catch_test_macros.hpp>

#include <libremidi/libremidi.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <ostream>
#include <random>
#include <string>
#include <thread>

namespace
{
using namespace Protocols::MIDIDevices;

// The same control number on two channels, a note, a pitch bend and a program
// change: messages that a dispatch keyed on the wrong field would confuse.
constexpr std::string_view k_map = R"({
  "format": "score.midi-device/1",
  "manufacturer": "Test",
  "model": "Dispatch",
  "controls": [
    { "name": "Volume", "kind": "knob", "direction": "in",
      "message": { "type": "cc", "channel": 1, "number": 7 } },
    { "name": "Volume B", "kind": "knob", "direction": "in",
      "message": { "type": "cc", "channel": 2, "number": 7 } },
    { "name": "Pan", "kind": "knob", "direction": "in",
      "message": { "type": "cc", "channel": 1, "number": 10 } },
    { "name": "Pad", "kind": "pad", "direction": "in",
      "message": { "type": "note", "channel": 1, "number": 60 } },
    { "name": "Bend", "kind": "wheel", "direction": "in",
      "message": { "type": "pitchbend", "channel": 1 } },
    { "name": "Program", "kind": "other", "direction": "in",
      "message": { "type": "program", "channel": 1 } }
  ]
})";

struct virtual_source
{
  libremidi::API api{libremidi::midi1::default_api()};
  std::string name{"score_dispatch_" + std::to_string(std::random_device{}())};
  std::unique_ptr<libremidi::midi_out> out;
  std::string unavailable;

  virtual_source()
  {
    if(api == libremidi::API::DUMMY)
    {
      unavailable = "no native MIDI backend compiled";
      return;
    }
    out = std::make_unique<libremidi::midi_out>(libremidi::output_configuration{}, api);
    const auto err = out->open_virtual_port(name);
    if(err == std::errc::function_not_supported)
      unavailable = "the backend has no virtual ports";
#if defined(__linux__)
    else if(err != stdx::error{} && !std::filesystem::exists("/dev/snd/seq"))
      unavailable = "this machine has no ALSA sequencer";
#endif
    else if(err != stdx::error{})
      FAIL("could not open a virtual MIDI port");
  }

  std::optional<libremidi::input_port> port() const
  {
    libremidi::observer_configuration conf;
    conf.track_virtual = true;
    conf.track_any = true;
    libremidi::observer obs{conf, libremidi::observer_configuration_for(api)};
    for(const auto& p : obs.get_input_ports())
      if(p.port_name.find(name) != std::string::npos)
        return p;
    return std::nullopt;
  }
};

ossia::net::parameter_base* param(ossia::net::node_base& root, std::string_view name)
{
  ossia::net::parameter_base* found{};
  ossia::net::iterate_all_children(&root, [&](ossia::net::parameter_base& p) {
    if(p.get_node().get_name() == name)
      found = &p;
  });
  return found;
}

template <typename F>
bool eventually(F&& f)
{
  using namespace std::chrono;
  const auto until = steady_clock::now() + seconds(5);
  while(steady_clock::now() < until)
  {
    if(f())
      return true;
    std::this_thread::sleep_for(milliseconds(2));
  }
  return f();
}

// What a parameter tells its listeners, as the device explorer hears it: on
// the input port's thread, handed over to the test's thread through a queue.
struct notification
{
  const ossia::net::parameter_base* param{};
  int value{};
  bool operator==(const notification&) const = default;

  friend std::ostream& operator<<(std::ostream& s, const notification& n)
  {
    if(!n.param)
      return s << "nothing";
    return s << n.param->get_node().get_name() << " = " << n.value;
  }
};

struct listener
{
  ossia::spsc_queue<notification> queue;

  void listen(ossia::net::parameter_base& p)
  {
    p.add_callback([this, &p](const ossia::value& v) {
      queue.enqueue({&p, ossia::convert<int>(v)});
    });
  }

  //! The next notification, or nothing after 5 s.
  notification next()
  {
    notification n;
    eventually([&] { return queue.try_dequeue(n); });
    return n;
  }
};
}

TEST_CASE("a MIDI device description receives each message on its own control", "[midi][protocols]")
{
  virtual_source source;
  if(!source.unavailable.empty())
    SKIP(source.unavailable);

  std::optional<libremidi::input_port> port;
  REQUIRE(eventually([&] { return (port = source.port()).has_value(); }));

  auto map = parseDeviceMap(k_map);
  REQUIRE(map);
  REQUIRE(map->controls.size() == 6);

  ProtocolSettings settings;
  settings.api = source.api;
  settings.input = *port;
  settings.devices.push_back(MappedDevice{*map, 1, false});

  // Outlives the device, whose input thread pushes into it until it closes.
  listener heard;
  ossia::net::generic_device dev{makeProtocol(std::move(settings)), "dispatch"};
  auto& root = dev.get_root_node();
  auto* volume = param(root, "Volume");
  auto* volumeB = param(root, "Volume B");
  auto* pan = param(root, "Pan");
  auto* pad = param(root, "Pad");
  auto* bend = param(root, "Bend");
  auto* program = param(root, "Program");
  REQUIRE(volume);
  REQUIRE(volumeB);
  REQUIRE(pan);
  REQUIRE(pad);
  REQUIRE(bend);
  REQUIRE(program);
  for(auto* p : {volume, volumeB, pan, pad, bend, program})
    heard.listen(*p);

  // The port delivers in order, so each message's notification is the next
  // one: a message that reached another control, or none, shows up first.
  const auto send = [&](auto... bytes) {
    REQUIRE(source.out->send_message(bytes...) == stdx::error{});
  };

  // CC 7 on channel 1 is Volume only, the same CC on channel 2 Volume B only.
  send(0xB0, 7, 100);
  CHECK(heard.next() == notification{volume, 100});
  send(0xB1, 7, 30);
  CHECK(heard.next() == notification{volumeB, 30});

  // A CC nothing is bound to, and a system message, reach nothing: the next
  // control to hear anything is Pan.
  send(0xB0, 11, 99);
  send(0xF8);
  send(0xB0, 10, 5);
  CHECK(heard.next() == notification{pan, 5});

  // Note on then off, pitch bend (14 bits, LSB first) and program change.
  send(0x90, 60, 90);
  CHECK(heard.next() == notification{pad, 90});
  send(0x80, 60, 0);
  CHECK(heard.next() == notification{pad, 0});
  send(0xE0, 0x01, 0x40);
  CHECK(heard.next() == notification{bend, 0x40 << 7 | 0x01});
  send(0xC0, 17);
  CHECK(heard.next() == notification{program, 17});

  // Nothing else was heard, and the values are those of the device.
  send(0xB0, 11, 1);
  send(0xB0, 7, 101);
  CHECK(heard.next() == notification{volume, 101});
  notification extra;
  CHECK(!heard.queue.try_dequeue(extra));
  CHECK(ossia::convert<int>(volumeB->value()) == 30);
  CHECK(ossia::convert<int>(pan->value()) == 5);
}
