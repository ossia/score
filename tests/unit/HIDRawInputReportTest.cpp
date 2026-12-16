// On Windows, keyboards and mice are read through Raw Input, and their events
// are written back as input reports in the device's own format. Here the
// wheels of a RAWMOUSE event must land in the wheel usages the report
// descriptor declares, wherever it declares them.

#include <ossia/protocols/hid/hid_rawinput_reports.hpp>
#include <ossia/protocols/hid/hid_report_descriptor.hpp>

#include <optional>

#include <catch2/catch_all.hpp>

using namespace ossia::net;
using detail::rawinput_layout;
using detail::rawinput_mouse;

namespace
{
constexpr uint32_t usage_x = 0x00010030;
constexpr uint32_t usage_z = 0x00010032;
constexpr uint32_t usage_wheel = 0x00010038;
constexpr uint32_t usage_ac_pan = 0x000C0238;
constexpr uint32_t usage_button_1 = 0x00090001;

// The mouse collection of a Logitech Unifying receiver (046d:c52b, MI_01
// Col01), as Windows reports it: 16 buttons, 12-bit X and Y, Wheel and AC Pan
// in report 2.
const uint8_t unifying_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x85, 0x02, 0x05, 0x09,
    0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0xf8, 0x26, 0xff, 0x07, 0x75, 0x0c,
    0x95, 0x02, 0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01,
    0x81, 0x06, 0x05, 0x0c, 0x0a, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95,
    0x01, 0x81, 0x06, 0xc0, 0xc0};

// Buttons, X, Y and Wheel in report 1; AC Pan alone in report 2.
const uint8_t pan_in_own_report[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x85, 0x01, 0x05, 0x09,
    0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,
    0x75, 0x05, 0x95, 0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0x85, 0x02, 0x05,
    0x0c, 0x0a, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xc0};

// No Wheel: the wheel is a relative Z axis.
const uint8_t z_wheel[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x75, 0x05,
    0x95, 0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x15, 0x81,
    0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0};

rawinput_layout mouseLayout(std::span<const uint8_t> descriptor)
{
  rawinput_layout l;
  l.descriptor = hid::parse_report_descriptor(descriptor);
  REQUIRE(l.choose_mouse());
  return l;
}

//! The value of a usage in a synthesized report, if the report holds it.
std::optional<int32_t>
valueOf(const rawinput_layout& l, const std::vector<uint8_t>& report, uint32_t usage)
{
  uint8_t id = 0;
  std::span<const uint8_t> data{report};
  if(l.numbered)
  {
    id = report.at(0);
    data = data.subspan(1);
  }
  for(const auto& f : l.descriptor.fields)
  {
    if(f.type != hid::report_type::input || f.report_id != id || !f.is_variable())
      continue;
    for(uint32_t i = 0; i < f.report_count && i < f.usages.size(); i++)
      if(f.usages[i] == usage)
        return hid::extract_field(f, i, data);
  }
  return std::nullopt;
}

rawinput_mouse wheelEvent(uint16_t flag, int16_t delta)
{
  return {.button_flags = flag, .button_data = delta};
}
}

TEST_CASE("Raw Input: the vertical wheel lands in Wheel", "[hid][rawinput]")
{
  const auto l = mouseLayout(unifying_mouse);
  detail::rawinput_mouse_state st;

  const auto r = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::wheel, 120));
  REQUIRE(r.size() == 1);
  CHECK(r[0].at(0) == 2);
  CHECK(valueOf(l, r[0], usage_wheel) == 1);
  CHECK(valueOf(l, r[0], usage_ac_pan) == 0);

  const auto down
      = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::wheel, -360));
  REQUIRE(down.size() == 1);
  CHECK(valueOf(l, down[0], usage_wheel) == -3);
  CHECK(valueOf(l, down[0], usage_ac_pan) == 0);
}

TEST_CASE("Raw Input: the horizontal wheel lands in AC Pan", "[hid][rawinput]")
{
  const auto l = mouseLayout(unifying_mouse);
  detail::rawinput_mouse_state st;

  const auto r
      = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::hwheel, 120));
  REQUIRE(r.size() == 1);
  CHECK(valueOf(l, r[0], usage_ac_pan) == 1);
  CHECK(valueOf(l, r[0], usage_wheel) == 0);

  const auto left
      = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::hwheel, -240));
  REQUIRE(left.size() == 1);
  CHECK(valueOf(l, left[0], usage_ac_pan) == -2);
  CHECK(valueOf(l, left[0], usage_wheel) == 0);
}

TEST_CASE("Raw Input: high-resolution wheel deltas add up to steps", "[hid][rawinput]")
{
  const auto l = mouseLayout(unifying_mouse);
  detail::rawinput_mouse_state st;

  std::vector<int32_t> pan;
  for(int i = 0; i < 4; i++)
    for(auto& r :
        detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::hwheel, 40)))
      pan.push_back(valueOf(l, r, usage_ac_pan).value_or(-100));
  CHECK(pan == std::vector<int32_t>{0, 0, 1, 0});
}

TEST_CASE("Raw Input: motion and buttons leave the wheels at rest", "[hid][rawinput]")
{
  const auto l = mouseLayout(unifying_mouse);
  detail::rawinput_mouse_state st;

  rawinput_mouse m{.button_flags = 0x0001, .last_x = 7, .last_y = -2};
  const auto r = detail::rawinput_mouse_reports(l, st, m);
  REQUIRE(r.size() == 1);
  CHECK(valueOf(l, r[0], usage_button_1) == 1);
  CHECK(valueOf(l, r[0], usage_x) == 7);
  CHECK(valueOf(l, r[0], usage_wheel) == 0);
  CHECK(valueOf(l, r[0], usage_ac_pan) == 0);
}

TEST_CASE("Raw Input: a wheel in a report of its own gets that report", "[hid][rawinput]")
{
  const auto l = mouseLayout(pan_in_own_report);
  detail::rawinput_mouse_state st;

  const auto pan
      = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::hwheel, 120));
  REQUIRE(pan.size() == 2);
  CHECK(pan[0].at(0) == 1);
  CHECK(pan[1].at(0) == 2);
  CHECK(valueOf(l, pan[1], usage_ac_pan) == 1);

  const auto wheel
      = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::wheel, -120));
  REQUIRE(wheel.size() == 1);
  CHECK(wheel[0].at(0) == 1);
  CHECK(valueOf(l, wheel[0], usage_wheel) == -1);

  rawinput_mouse move{.last_x = 3};
  const auto moved = detail::rawinput_mouse_reports(l, st, move);
  REQUIRE(moved.size() == 1);
  CHECK(valueOf(l, moved[0], usage_x) == 3);
}

TEST_CASE("Raw Input: without a Wheel usage, the wheel is the Z axis", "[hid][rawinput]")
{
  const auto l = mouseLayout(z_wheel);
  detail::rawinput_mouse_state st;

  const auto r = detail::rawinput_mouse_reports(l, st, wheelEvent(rawinput_mouse::wheel, 240));
  REQUIRE(r.size() == 1);
  CHECK(valueOf(l, r[0], usage_z) == 2);
}

TEST_CASE("The horizontal wheel of a mouse has a name", "[hid]")
{
  CHECK(hid::usage_name(usage_wheel) == "wheel");
  CHECK(hid::usage_name(usage_ac_pan) == "horizontal_wheel");
}
