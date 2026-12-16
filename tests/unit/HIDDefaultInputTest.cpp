// The default keyboard and mouse: every keyboard, or every mouse, read as one
// device with the parameters a single keyboard or mouse has.

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/value/value.hpp>
#include <ossia/protocols/hid/hid_default_input.hpp>
#include <ossia/protocols/hid/hid_default_protocol.hpp>

#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

using namespace ossia::net;
using strings = std::vector<std::string>;

namespace
{
const uint8_t boot_keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x91, 0x02, 0x95, 0x05,
    0x75, 0x01, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x05, 0x07, 0x19, 0x00, 0x2a, 0xff,
    0x00, 0x15, 0x00, 0x26, 0xff, 0x00, 0x81, 0x00, 0xc0};

// Buttons 1-8, two vendor bytes, wheel, then 16-bit X and Y.
const uint8_t mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02, 0x06, 0x00,
    0xff, 0x09, 0x40, 0x95, 0x02, 0x75, 0x08, 0x15, 0x81, 0x25, 0x7f, 0x81, 0x02, 0x05,
    0x01, 0x09, 0x38, 0x95, 0x01, 0x81, 0x06, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0x80,
    0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0};

// Report 1: buttons 1-3 and 8-bit X, Y, wheel; report 2: AC Pan.
const uint8_t numbered_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09,
    0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0x85, 0x02, 0x05,
    0x0c, 0x0a, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xc0};

hid::report_descriptor parse(std::span<const uint8_t> d)
{
  return hid::parse_report_descriptor(d);
}

std::vector<uint32_t> keys(std::initializer_list<uint16_t> ids)
{
  std::vector<uint32_t> res;
  for(auto id : ids)
    res.push_back(0x00070000 | id);
  return res;
}

strings changes(const std::vector<hid::key_change>& c)
{
  strings res;
  for(auto& e : c)
    res.push_back(
        (e.pressed ? "+" : "-") + hid::usage_name(e.usage).substr(std::string("key/").size()));
  return res;
}

std::vector<uint8_t> mouse_report(uint8_t buttons, int8_t wheel, int16_t x, int16_t y)
{
  return {
      buttons,
      0,
      0,
      uint8_t(wheel),
      uint8_t(x & 0xFF),
      uint8_t((x >> 8) & 0xFF),
      uint8_t(y & 0xFF),
      uint8_t((y >> 8) & 0xFF)};
}

struct recorder
{
  strings messages;
  void on_message(const parameter_base& p)
  {
    const auto v = p.value();
    std::string s;
    if(auto b = v.target<bool>())
      s = *b ? "1" : "0";
    else if(auto i = v.target<int32_t>())
      s = std::to_string(*i);
    else if(auto str = v.target<std::string>())
      s = *str;
    messages.push_back(osc_parameter_string(p) + "=" + s);
  }
};

struct fixture
{
  hid_default_protocol* proto{};
  std::unique_ptr<generic_device> dev;
  recorder rec;

  explicit fixture(hid_default_kind kind)
  {
    auto p = std::make_unique<hid_default_protocol>(create_network_context(), kind);
    proto = p.get();
    dev = std::make_unique<generic_device>(std::move(p), "default");
    dev->on_message.connect<&recorder::on_message>(rec);
  }

  ~fixture() { dev->on_message.disconnect<&recorder::on_message>(rec); }

  strings take() { return std::exchange(rec.messages, {}); }

  bool has(const std::string& address) const
  {
    auto* n = find_node(dev->get_root_node(), address);
    return n && n->get_parameter();
  }
};
}

TEST_CASE("Keys held on two keyboards are down while either holds them", "[hid]")
{
  hid::keyboard_merger m;
  CHECK(changes(m.update(0, keys({0x04, 0xE1}))) == strings{"+a", "+left_shift"});
  CHECK(changes(m.update(1, keys({0x04, 0x05}))) == strings{"+b"});
  CHECK(m.is_down(0x00070004));

  CHECK(changes(m.update(0, keys({0xE1}))).empty());
  CHECK(m.is_down(0x00070004));
  CHECK(changes(m.update(1, keys({0x05}))) == strings{"-a"});
  CHECK(!m.is_down(0x00070004));

  CHECK(changes(m.update(1, keys({0x06}))) == strings{"-b", "+c"});
  CHECK(changes(m.update(0, keys({0x06, 0xE1}))).empty());

  CHECK(changes(m.remove(1)).empty());
  CHECK(changes(m.remove(0)) == strings{"-c", "-left_shift"});
  CHECK(!m.is_down(0x00070006));
}

TEST_CASE("Buttons held on two mice are held while either holds them", "[hid]")
{
  hid::mouse_merger m;
  using buttons = std::vector<std::pair<uint32_t, bool>>;
  CHECK(m.update(0, {.buttons = 0b001}).buttons == buttons{{1, true}});
  CHECK(m.update(1, {.buttons = 0b011}).buttons == buttons{{2, true}});
  CHECK(m.update(0, {.buttons = 0b000}).buttons.empty());
  CHECK(m.buttons() == 0b011);
  CHECK(m.update(1, {.buttons = 0b001}).buttons == buttons{{2, false}});

  CHECK(m.update(0, {.x = 5}).buttons.empty());
  CHECK(m.buttons() == 0b001);

  CHECK(m.remove(1).buttons == buttons{{1, false}});
  CHECK(m.buttons() == 0);

  CHECK(m.update(0, {.buttons = 0b100}).buttons == buttons{{3, true}});
  CHECK(m.update(1, {.buttons = 0b000}).buttons.empty());
  CHECK(m.buttons() == 0b100);
}

TEST_CASE("A mouse report is read as buttons and relative axes", "[hid]")
{
  const auto d = parse(mouse);
  hid::mouse_reader r{d};
  REQUIRE(!r.empty());
  auto in = r.read(0, mouse_report(0b101, -2, 300, -7));
  REQUIRE(in);
  CHECK(in->buttons == 0b101u);
  CHECK(in->x == 300);
  CHECK(in->y == -7);
  CHECK(in->wheel == -2);
  CHECK(in->horizontal_wheel == 0);

  const auto n = parse(numbered_mouse);
  hid::mouse_reader nr{n};
  const std::vector<uint8_t> pointer{0b010, 3, uint8_t(-4), 1};
  in = nr.read(1, pointer);
  REQUIRE(in);
  CHECK(in->buttons == 0b010u);
  CHECK(in->x == 3);
  CHECK(in->y == -4);
  CHECK(in->wheel == 1);

  const std::vector<uint8_t> pan{uint8_t(-1)};
  in = nr.read(2, pan);
  REQUIRE(in);
  CHECK(!in->buttons);
  CHECK(in->horizontal_wheel == -1);

  CHECK(!nr.read(3, pan));
  CHECK(hid::mouse_reader{parse(boot_keyboard)}.empty());
}

TEST_CASE("The default keyboard and mouse read every keyboard and every mouse", "[hid]")
{
  auto c = [](std::string path, uint16_t page, uint16_t usage) {
    hid_device_info d;
    d.path = std::move(path);
    d.usage_page = page;
    d.usage = usage;
    return d;
  };
  const std::vector<hid_device_info> collections{
      c("/dev/hidraw1", 0x01, 0x06), c("/dev/hidraw1", 0x0C, 0x01),
      c("/dev/hidraw2", 0x01, 0x02), c("/dev/hidraw2", 0x01, 0x06),
      c("/dev/hidraw3", 0x01, 0x05), c("/dev/hidraw4", 0xFF00, 0x01),
      c("/dev/hidraw5", 0x01, 0x01), c("/dev/hidraw6", 0x01, 0x07)};

  strings kb, ms;
  for(auto& d : hid_default_sources(hid_default_kind::keyboard, collections))
    kb.push_back(d.path);
  for(auto& d : hid_default_sources(hid_default_kind::mouse, collections))
    ms.push_back(d.path);
  CHECK(kb == strings{"/dev/hidraw1", "/dev/hidraw2", "/dev/hidraw6"});
  CHECK(ms == strings{"/dev/hidraw2", "/dev/hidraw5"});
}

TEST_CASE("The default keyboard has the parameters of a keyboard", "[hid]")
{
  fixture f{hid_default_kind::keyboard};
  for(auto key : hid::standard_keys())
  {
    INFO(hid::usage_name(key));
    CHECK(f.has("/input/" + hid::usage_name(key)));
  }
  CHECK(f.has("/input/key/a"));
  CHECK(f.has("/input/key/left_shift"));
  CHECK(f.has("/input/key/enter"));
  CHECK(f.has("/input/key_pressed"));
  CHECK(f.has("/input/key_released"));
  CHECK(!f.has("/input/x"));
  CHECK(f.proto->source_count() == 0);
}

TEST_CASE("The default mouse has the parameters of a mouse", "[hid]")
{
  fixture f{hid_default_kind::mouse};
  for(auto a : {"/input/button/1", "/input/button/2", "/input/button/3", "/input/button/4",
                "/input/button/5", "/input/x", "/input/y", "/input/wheel",
                "/input/horizontal_wheel"})
  {
    INFO(a);
    CHECK(f.has(a));
  }
  CHECK(!f.has("/input/key_pressed"));
}

TEST_CASE("Two keyboards held together send each key once", "[hid]")
{
  fixture f{hid_default_kind::keyboard};
  const int k1 = f.proto->add_source(parse(boot_keyboard));
  const int k2 = f.proto->add_source(parse(boot_keyboard));
  auto send = [&](int src, std::vector<uint8_t> r) {
    f.proto->receive(src, r);
    return f.take();
  };

  CHECK(
      send(k1, {0x02, 0, 0x04, 0, 0, 0, 0, 0})
      == strings{
          "/input/key/left_shift=1", "/input/key_pressed=left_shift", "/input/key/a=1",
          "/input/key_pressed=a"});
  CHECK(
      send(k2, {0, 0, 0x04, 0x05, 0, 0, 0, 0})
      == strings{"/input/key/b=1", "/input/key_pressed=b"});
  CHECK(send(k1, {0, 0, 0, 0, 0, 0, 0, 0})
        == strings{"/input/key/left_shift=0", "/input/key_released=left_shift"});
  CHECK(send(k2, {0, 0, 0x05, 0, 0, 0, 0, 0})
        == strings{"/input/key/a=0", "/input/key_released=a"});

  CHECK(send(k1, {0, 0, 0x05, 0x2d, 0, 0, 0, 0})
        == strings{"/input/key/usage_2d=1", "/input/key_pressed=usage_2d"});

  f.proto->remove_source(k2);
  CHECK(f.take().empty());
  f.proto->remove_source(k1);
  CHECK(
      f.take()
      == strings{
          "/input/key/b=0", "/input/key_released=b", "/input/key/usage_2d=0",
          "/input/key_released=usage_2d"});
}

TEST_CASE("Two mice move the default mouse by the sum of their motions", "[hid]")
{
  fixture f{hid_default_kind::mouse};
  const int m1 = f.proto->add_source(parse(mouse));
  const int m2 = f.proto->add_source(parse(numbered_mouse));

  int x = 0;
  int y = 0;
  int wheel = 0;
  int pan = 0;
  auto send = [&](int src, std::vector<uint8_t> r) {
    f.proto->receive(src, r);
    auto msgs = f.take();
    for(auto& m : msgs)
    {
      auto eq = m.find('=');
      const auto addr = m.substr(0, eq);
      const int v = std::stoi(m.substr(eq + 1));
      if(addr == "/input/x")
        x += v;
      else if(addr == "/input/y")
        y += v;
      else if(addr == "/input/wheel")
        wheel += v;
      else if(addr == "/input/horizontal_wheel")
        pan += v;
    }
    return msgs;
  };

  CHECK(
      send(m1, mouse_report(0b1, 0, 10, -3))
      == strings{"/input/button/1=1", "/input/x=10", "/input/y=-3"});
  CHECK(
      send(m2, {0x01, 0b011, 4, 2, uint8_t(-1)})
      == strings{"/input/button/2=1", "/input/x=4", "/input/y=2", "/input/wheel=-1"});
  CHECK(send(m1, mouse_report(0, 1, 100, 0))
        == strings{"/input/x=100", "/input/y=0", "/input/wheel=1"});
  CHECK(send(m2, {0x02, 5}) == strings{"/input/x=0", "/input/wheel=0", "/input/horizontal_wheel=5"});
  CHECK(send(m2, {0x01, 0b000, 0, 0, 0})
        == strings{"/input/button/1=0", "/input/button/2=0", "/input/horizontal_wheel=0"});

  CHECK(x == 114);
  CHECK(y == -1);
  CHECK(wheel == 0);
  CHECK(pan == 5);

  send(m1, mouse_report(0b100, 0, 0, 0));
  f.proto->remove_source(m1);
  CHECK(f.take() == strings{"/input/button/3=0"});
  f.proto->remove_source(m2);
  CHECK(f.take().empty());
}
