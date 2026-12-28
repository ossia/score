// An enum control published as a score:/controls parameter is a string
// parameter: what a state, a script or OSC sends reaches the inlet through it.

#include <ossia/dataflow/port.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/common/complex_type.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <avnd/introspection/port.hpp>

#include <avnd/binding/ossia/from_value.hpp>
#include <avnd/binding/ossia/port_setup.hpp>
#include <halp/controls.hpp>
#include <halp/dynamic_combobox.hpp>
#include <halp/folder_combobox.hpp>

#include <bit>
#include <cstdint>

#include <catch2/catch_all.hpp>

namespace
{
enum class Mode
{
  Play,
  Record,
  Overdub,
  Stop
};
struct mode_control : halp::enum_t<Mode, "Loop">
{
  using halp::enum_t<Mode, "Loop">::operator=;
};

Mode received(const ossia::value& sent)
{
  ossia::net::generic_device dev{"controls"};
  auto& node = ossia::net::create_node(dev.get_root_node(), "/loop");
  auto& param = *node.create_parameter(ossia::val_type::STRING);

  ossia::value_port port;
  oscr::setup_value_port::setup_port<mode_control>(port);
  port.add_global_values(param, {sent});
  REQUIRE(port.get_data().size() == 1);

  mode_control field;
  field.value = Mode::Stop;
  oscr::from_ossia_value(field, port.get_data()[0].value, field.value);
  return field.value;
}
}

TEST_CASE("An enum control follows its string parameter", "[avnd][port][enum]")
{
  CHECK(received(std::string{"Record"}) == Mode::Record);
  CHECK(received(std::string{"Overdub"}) == Mode::Overdub);
  CHECK(received(std::string{"1"}) == Mode::Record);
  CHECK(received(2) == Mode::Overdub);
  CHECK(received(2.f) == Mode::Overdub);
  CHECK(received(2.6f) == Mode::Overdub);
}

namespace
{
template <typename Value, typename Entry = Value>
struct paired_choice
{
  struct alternatives
  {
    std::array<std::pair<std::string_view, Entry>, 3> values;
    int init{};
  };
  Value value{};
};

struct sparse_choice : paired_choice<int>
{
  static constexpr auto range()
  {
    return paired_choice::alternatives{{{{"Eight", 8}, {"Two", 2}, {"One", 1}}}, 1};
  }
};
struct rate_choice : paired_choice<float>
{
  static constexpr auto range()
  {
    return paired_choice::alternatives{{{{"Whole", 1.f}, {"Half", .5f}, {"Off", 0.f}}}, 0};
  }
};
struct named_choice : paired_choice<std::string, std::string_view>
{
  static constexpr auto range()
  {
    return paired_choice::alternatives{{{{"Cold", "blue"}, {"Hot", "red"}, {"blue", "green"}}}, 0};
  }
};
struct bool_choice
{
  struct range
  {
    std::pair<std::string_view, bool> values[2]{{"File", true}, {"Custom", false}};
    int init{};
  };
  bool value{};
};

template <typename T>
struct names
{
  struct range
  {
    std::string_view values[3]{"2", "Blue", "Red"};
    int init{};
  };
  T value{};
};

bool choose(auto& field, const ossia::value& v)
{
  return oscr::from_ossia_value(field, v, field.value);
}
}

TEST_CASE("Numeric combos take a label or an element, not an ordinal", "[avnd][port][enum]")
{
  sparse_choice sparse;
  REQUIRE(choose(sparse, "Eight"));
  CHECK(sparse.value == 8);
  REQUIRE(choose(sparse, 1));
  CHECK(sparse.value == 1);
  REQUIRE(choose(sparse, "2"));
  CHECK(sparse.value == 2);
  CHECK_FALSE(choose(sparse, 0));
  CHECK_FALSE(choose(sparse, "unknown"));
  CHECK(sparse.value == 2);
  rate_choice rate;
  REQUIRE(choose(rate, "Half"));
  CHECK(rate.value == .5f);
  REQUIRE(choose(rate, 1.f));
  CHECK(rate.value == 1.f);
  REQUIRE(choose(rate, "0.5"));
  CHECK(rate.value == .5f);
  CHECK_FALSE(choose(rate, .75f));
  CHECK(rate.value == .5f);
  bool_choice b;
  REQUIRE(choose(b, "File"));
  CHECK(b.value);
  REQUIRE(choose(b, false));
  CHECK_FALSE(b.value);
  REQUIRE(choose(b, 1));
  CHECK(b.value);
}

TEST_CASE("Name choices resolve an exact label before its digits", "[avnd][port][enum]")
{
  names<int> position;
  names<std::string_view> view;
  names<std::string> owned;
  const auto check = [&](ossia::value v, int index, std::string_view text) {
    REQUIRE(choose(position, v));
    REQUIRE(choose(view, v));
    REQUIRE(choose(owned, v));
    v = ossia::value{};
    CHECK(position.value == index);
    CHECK(view.value == text);
    CHECK(owned.value == text);
  };
  check("2", 0, "2");
  check(2, 2, "Red");
  check("1", 1, "Blue");
  check("Red", 2, "Red");
  check(-12, 0, "2");
  check(1e30f, 2, "Red");
  check(1.75f, 1, "Blue");
  // Under fast-math Clang can drop literal non-finite assignments.
  std::array<ossia::value, 6> invalid{"1.5", " 1", "blue", ossia::impulse{}, 0.f, 0.f};
  ossia::safe_set_inf(*invalid[4].target<float>());
  ossia::safe_set_nan(*invalid[5].target<float>());
  REQUIRE(std::bit_cast<std::uint32_t>(*invalid[4].target<float>()) == 0x7f800000u);
  REQUIRE(std::bit_cast<std::uint32_t>(*invalid[5].target<float>()) == 0x7fc00000u);
  for(const auto& bad : invalid)
  {
    CHECK_FALSE(choose(view, bad));
    CHECK(view.value == "Blue");
  }
  named_choice color;
  REQUIRE(choose(color, "Hot"));
  CHECK(color.value == "red");
  REQUIRE(choose(color, "blue"));
  CHECK(color.value == "blue");
  REQUIRE(choose(color, 2));
  CHECK(color.value == "green");
}

TEST_CASE("Runtime choices do not resolve against the placeholder", "[avnd][port][enum]")
{
  halp::dynamic_combobox<"Sound"> dynamic;
  REQUIRE(choose(dynamic, 17));
  CHECK(dynamic.value == 17);
  REQUIRE(choose(dynamic, "24"));
  CHECK(dynamic.value == 24);
  CHECK_FALSE(choose(dynamic, "unknown"));
  CHECK(dynamic.value == 24);
  halp::folder_combobox<"File"> file;
  REQUIRE(choose(file, "kick.wav"));
  CHECK(file.value == "kick.wav");
  REQUIRE(choose(file, 3));
  CHECK(file.index() == 3);
}
