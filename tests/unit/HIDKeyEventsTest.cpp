// A HID keyboard's input reports turned into the names of the keys going
// down and up, as /input/key_pressed and /input/key_released receive them.

#include <ossia/protocols/hid/hid_report_descriptor.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

using namespace ossia::net;

namespace
{
const uint8_t boot_keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x91, 0x02, 0x95, 0x05,
    0x75, 0x01, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x05, 0x07, 0x19, 0x00, 0x2a, 0xff,
    0x00, 0x15, 0x00, 0x26, 0xff, 0x00, 0x81, 0x00, 0xc0};

const uint8_t mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02, 0x06, 0x00,
    0xff, 0x09, 0x40, 0x95, 0x02, 0x75, 0x08, 0x15, 0x81, 0x25, 0x7f, 0x81, 0x02, 0x05,
    0x01, 0x09, 0x38, 0x95, 0x01, 0x81, 0x06, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0x80,
    0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0};

std::vector<std::string>
feed(hid::key_tracker& keys, std::vector<uint8_t> report)
{
  std::vector<std::string> res;
  for(auto& e : keys.update(0, report))
    res.push_back((e.pressed ? "+" : "-") + e.name);
  return res;
}

using strings = std::vector<std::string>;
}

TEST_CASE("Keyboard reports give the keys pressed and released", "[hid]")
{
  const auto d = hid::parse_report_descriptor(boot_keyboard);
  hid::key_tracker keys{d};
  REQUIRE(!keys.empty());

  CHECK(feed(keys, {0, 0, 0, 0, 0, 0, 0, 0}).empty());

  CHECK(feed(keys, {0, 0, 0x04, 0, 0, 0, 0, 0}) == strings{"+a"});
  CHECK(feed(keys, {0, 0, 0x04, 0, 0, 0, 0, 0}).empty());

  CHECK(feed(keys, {0x02, 0, 0x04, 0, 0, 0, 0, 0}) == strings{"+left_shift"});
  CHECK(
      feed(keys, {0x00, 0, 0x04, 0x05, 0, 0, 0, 0})
      == strings{"-left_shift", "+b"});
  CHECK(feed(keys, {0x00, 0, 0x05, 0x04, 0, 0, 0, 0}).empty());

  CHECK(feed(keys, {0x00, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01}).empty());
  CHECK(
      feed(keys, {0x01, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01})
      == strings{"+left_control"});
  CHECK(feed(keys, {0x01, 0, 0x04, 0x05, 0, 0, 0, 0}).empty());

  CHECK(
      feed(keys, {0x00, 0, 0x06, 0, 0, 0, 0, 0})
      == strings{"-left_control", "-a", "-b", "+c"});
  CHECK(feed(keys, {0, 0, 0, 0, 0, 0, 0, 0}) == strings{"-c"});

  CHECK(feed(keys, {0, 0, 0x04, 0, 0, 0, 0, 0}) == strings{"+a"});
  CHECK(feed(keys, {0, 0, 0, 0, 0, 0, 0, 0}) == strings{"-a"});
  CHECK(feed(keys, {0, 0, 0x04, 0, 0, 0, 0, 0}) == strings{"+a"});
  CHECK(feed(keys, {0, 0, 0x28, 0, 0, 0, 0, 0}) == strings{"-a", "+enter"});

  CHECK(hid::usage_name(0x00070004) == "key/a");
  CHECK(hid::usage_name(0x000700E1) == "key/left_shift");
}

TEST_CASE("A rollover report leaves the per-key values of the key array alone", "[hid]")
{
  const auto d = hid::parse_report_descriptor(boot_keyboard);
  const auto modifiers = std::find_if(d.fields.begin(), d.fields.end(), [](const auto& f) {
    return f.type == hid::report_type::input && f.is_variable() && !f.is_constant();
  });
  const auto array = std::find_if(d.fields.begin(), d.fields.end(), [](const auto& f) {
    return f.type == hid::report_type::input && !f.is_variable() && !f.is_constant();
  });
  REQUIRE(modifiers != d.fields.end());
  REQUIRE(array != d.fields.end());
  constexpr uint32_t a = 0x04;
  constexpr uint32_t b = 0x05;

  const std::vector<uint8_t> held{0, 0, 0x04, 0, 0, 0, 0, 0};
  CHECK(hid::selection_state(*array, a, held) == std::optional<bool>{true});
  CHECK(hid::selection_state(*array, b, held) == std::optional<bool>{false});

  for(uint8_t code : {0x01, 0x02, 0x03})
  {
    const std::vector<uint8_t> rollover{0x01, 0, code, code, code, code, code, code};
    INFO(int(code));
    CHECK(!hid::selection_state(*array, a, rollover).has_value());
    CHECK(!hid::selection_state(*array, b, rollover).has_value());
    CHECK(hid::extract_field(*modifiers, 0, rollover) == 1);
  }

  const std::vector<uint8_t> released{0, 0, 0, 0, 0, 0, 0, 0};
  CHECK(hid::selection_state(*array, a, released) == std::optional<bool>{false});
}

TEST_CASE("Devices without keyboard keys have no key events", "[hid]")
{
  const auto d = hid::parse_report_descriptor(mouse);
  hid::key_tracker keys{d};
  CHECK(keys.empty());
  CHECK(feed(keys, {0x05, 0, 0, 0xFF, 0xFB, 0xFF, 0x10, 0x00}).empty());
}
