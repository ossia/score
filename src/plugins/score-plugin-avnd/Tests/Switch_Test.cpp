#include <ossia/dataflow/execution_state.hpp>

#include <Advanced/AI/PromptComposer.hpp>
#include <AvndProcesses/Switch.hpp>
#include <avnd/binding/ossia/data_node.hpp>
#include <avnd/binding/ossia/from_value.hpp>
#include <avnd/binding/ossia/to_value.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

namespace
{
struct SwitchFixture
{
  ao::Switch object;
  ossia::execution_state state;
  ossia::value_port input, matched, unmatched, index;
  std::vector<ossia::value_port> cases;

  SwitchFixture()
  {
    state.bufferSize = 4096;
    state.modelToSamplesRatio = 1.;
    state.samplesToModelRatio = 1.;
    object.ossia_state = {&state};
    object.inputs.input.value = &input;
    object.outputs.matched.value = &matched;
    object.outputs.unmatched.value = &unmatched;
    object.outputs.index.value = &index;
  }
  void edit(halp::string_list_value rows)
  {
    object.inputs.cases.value = std::move(rows);
    object.inputs.cases.update(object);
    cases.resize(object.inputs.cases.value.size());
    object.outputs.cases.ports.resize(cases.size());
    for(std::size_t i = 0; i < cases.size(); ++i)
      object.outputs.cases.ports[i].value = &cases[i];
  }
  void run(int start = 0, int frames = 256)
  {
    ao::Switch::tick t;
    t.prev_date = ossia::time_value{start};
    t.date = ossia::time_value{start + frames};
    t.start_sample = start;
    t.length_sample = frames;
    object(t);
  }
};
}

TEST_CASE(
    "Switch routes every arrival without changing payload or timestamp",
    "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "42"}, {10001, "\"42\""}, {10002, "true"}, {10003, "null"}});
  f.input.write_value(42, 3);
  f.input.write_value(42, 7);
  f.input.write_value(42.f, 9);
  f.input.write_value(std::string{"42"}, 11);
  f.input.write_value(true, 13);
  f.input.write_value(ossia::impulse{}, 15);
  f.input.write_value(false, 17);
  f.run();
  REQUIRE(f.cases[0].get_data().size() == 3);
  CHECK(f.cases[0].get_data()[0].timestamp == 3);
  CHECK(f.cases[0].get_data()[1].timestamp == 7);
  CHECK(f.cases[0].get_data()[2].value.get_type() == ossia::val_type::FLOAT);
  REQUIRE(f.cases[1].get_data().size() == 1);
  CHECK(f.cases[1].get_data()[0].value == ossia::value{std::string{"42"}});
  REQUIRE(f.cases[2].get_data().size() == 1);
  CHECK(f.cases[2].get_data()[0].value.get_type() == ossia::val_type::BOOL);
  REQUIRE(f.cases[3].get_data().size() == 1);
  CHECK(f.cases[3].get_data()[0].value.get_type() == ossia::val_type::IMPULSE);
  REQUIRE(f.unmatched.get_data().size() == 1);
  CHECK(f.unmatched.get_data()[0].value == ossia::value{false});
  CHECK(f.unmatched.get_data()[0].timestamp == 17);
}

TEST_CASE(
    "Switch duplicates choose the first row and edits change matching", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "1"}, {10001, "1.0"}});
  f.input.write_value(1, 0);
  f.run();
  REQUIRE(f.cases[0].get_data().size() == 1);
  CHECK(f.cases[1].get_data().empty());
  f.input.clear();
  for(auto& p : f.cases)
    p.clear();
  f.edit({{10001, "2"}, {10000, "1"}});
  f.input.write_value(1, 1);
  f.run();
  CHECK(f.cases[0].get_data().empty());
  REQUIRE(f.cases[1].get_data().size() == 1);
  CHECK(f.cases[1].get_data()[0].timestamp == 1);
}

TEST_CASE("Switch empty and invalid case lists fall through", "[avnd][switch]")
{
  SwitchFixture f;
  SECTION("empty")
  {
    f.edit({});
  }
  SECTION("not scalars")
  {
    f.edit({{10000, "[1]"}, {10001, "{}"}, {10002, "   "}});
  }
  const ossia::value payload{std::vector<ossia::value>{1, std::string{"unchanged"}}};
  f.input.write_value(payload, 23);
  f.run();
  for(auto& p : f.cases)
    CHECK(p.get_data().empty());
  REQUIRE(f.unmatched.get_data().size() == 1);
  CHECK(f.unmatched.get_data()[0].value == payload);
  CHECK(f.unmatched.get_data()[0].timestamp == 23);
  f.input.clear();
  f.unmatched.clear();
  f.run();
  CHECK(f.unmatched.get_data().empty());
}

TEST_CASE("Switch handles each partial-buffer event once", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "1"}});
  f.input.write_value(1, 3);
  f.input.write_value(1, 11);
  f.input.write_value(1, 20);
  f.run(0, 8);
  REQUIRE(f.cases[0].get_data().size() == 1);
  CHECK(f.cases[0].get_data()[0].timestamp == 3);
  f.run(8, 8);
  REQUIRE(f.cases[0].get_data().size() == 2);
  CHECK(f.cases[0].get_data()[1].timestamp == 11);
}

TEST_CASE(
    "Prompt keyword migration preserves empty rows and weight identities",
    "[avnd][string-list]")
{
  ai::PromptComposer object;
  auto value
      = decltype(object.inputs.controller)::migrate_value(std::string{" sky \n\nsea\n"});
  REQUIRE(oscr::from_ossia_value(value, object.inputs.controller.value));
  const halp::string_list_value expected{
      {12000, " sky "}, {12001, ""}, {12002, "sea"}, {12003, ""}};
  CHECK(object.inputs.controller.value == expected);
  CHECK(oscr::to_ossia_value(object.inputs.controller.value) == value);
  CHECK(decltype(object.inputs.controller)::migrate_value(value) == value);
  object.inputs.in_i.ports.resize(4);
  object.inputs.in_i.ports[0].value = 0.5f;
  object.inputs.in_i.ports[1].value = 0.25f;
  object.inputs.in_i.ports[2].value = 0.75f;
  object.inputs.in_i.ports[3].value = 1.f;
  object();
  CHECK(object.outputs.out.value == "(sky:0.5), (:0.25), (sea:0.75), (:1)");
}

TEST_CASE("Switch publishes through real dynamic native output ports", "[avnd][switch]")
{
  ossia::execution_state state;
  state.bufferSize = 256;
  state.modelToSamplesRatio = 1.;
  state.samplesToModelRatio = 1.;
  oscr::safe_node<ao::Switch> host{256, 48000., 0};
  host.dynamic_ports.num_out_ports(avnd::field_index<3>{}) = 1;
  host.finish_init();
  auto& node = host.impl.effect;
  node.ossia_state = {&state};
  node.inputs.cases.value = {{10000, "\"left\""}};
  node.inputs.cases.update(node);
  auto& input = tuplet::get<0>(host.ossia_inlets.ports).data;
  input.write_value("left", 3);
  input.write_value("left", 11);
  ao::Switch::tick t;
  t.date = ossia::time_value{256};
  t.length_sample = 256;
  host.run(t, {&state});
  auto& output = tuplet::get<3>(host.ossia_outlets.ports)[0]->data.get_data();
  REQUIRE(output.size() == 2);
  CHECK(output[0].value == ossia::value{"left"});
  CHECK(output[0].timestamp == 3);
  CHECK(output[1].timestamp == 11);
}

TEST_CASE("Switch matches strings with or without quotes", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "left"}, {10001, "\"right\""}, {10002, " up "}, {10003, "1 trailing"},
          {10004, "3"}});
  f.input.write_value(std::string{"left"}, 1);
  f.input.write_value(std::string{"right"}, 2);
  f.input.write_value(std::string{"up"}, 3);
  f.input.write_value(std::string{"1 trailing"}, 4);
  f.input.write_value(3, 5);
  f.input.write_value(std::string{"3"}, 6); // a number case does not match text
  f.run();
  for(int i = 0; i < 5; i++)
  {
    CAPTURE(i);
    REQUIRE(f.cases[i].get_data().size() == 1);
    CHECK(f.cases[i].get_data()[0].timestamp == i + 1);
  }
  REQUIRE(f.unmatched.get_data().size() == 1);
  CHECK(f.unmatched.get_data()[0].timestamp == 6);
}

TEST_CASE("Switch sends the matched case and its index by value", "[avnd][switch]")
{
  SwitchFixture f;
  CHECK(f.object.inputs.mode.value == ao::Switch::ByValue);
  f.edit({{10000, "left"}, {10001, "1.5"}, {10002, "2"}, {10003, "null"}});
  f.input.write_value(std::string{"left"}, 1);
  f.input.write_value(2, 2);
  f.input.write_value(1.5f, 3);
  f.input.write_value(std::string{"nowhere"}, 4);
  f.input.write_value(ossia::impulse{}, 5);
  f.run();
  REQUIRE(f.matched.get_data().size() == 4);
  CHECK(f.matched.get_data()[0].value == ossia::value{std::string{"left"}});
  CHECK(f.matched.get_data()[1].value == ossia::value{2});
  CHECK(f.matched.get_data()[2].value == ossia::value{1.5f});
  CHECK(f.matched.get_data()[3].value.get_type() == ossia::val_type::IMPULSE);
  REQUIRE(f.index.get_data().size() == 4);
  const int expected[] = {0, 2, 1, 3};
  const int stamps[] = {1, 2, 3, 5};
  for(int i = 0; i < 4; i++)
  {
    CAPTURE(i);
    CHECK(f.index.get_data()[i].value == ossia::value{expected[i]});
    CHECK(f.index.get_data()[i].timestamp == stamps[i]);
    CHECK(f.matched.get_data()[i].timestamp == stamps[i]);
  }
  REQUIRE(f.unmatched.get_data().size() == 1);
  CHECK(f.unmatched.get_data()[0].timestamp == 4);
}

TEST_CASE("Switch by index selects the case at the input's position", "[avnd][switch]")
{
  SwitchFixture f;
  f.object.inputs.mode.value = ao::Switch::ByIndex;
  f.edit({{10000, "zero"}, {10001, "[0.0625, 1]"}, {10002, "{}"}, {10003, "true"}});
  f.input.write_value(1, 1);
  f.input.write_value(0, 2);
  f.input.write_value(2.75f, 3);
  f.input.write_value(true, 4);
  f.input.write_value(3, 5);
  f.input.write_value(4, 6);
  f.input.write_value(-1, 7);
  f.input.write_value(std::string{"zero"}, 8);
  f.input.write_value(std::numeric_limits<float>::quiet_NaN(), 9);
  f.run();

  REQUIRE(f.cases[0].get_data().size() == 1);
  CHECK(f.cases[0].get_data()[0].value == ossia::value{0});
  CHECK(f.cases[0].get_data()[0].timestamp == 2);
  REQUIRE(f.cases[1].get_data().size() == 2);
  CHECK(f.cases[1].get_data()[0].value == ossia::value{1});
  CHECK(f.cases[1].get_data()[1].value == ossia::value{true});
  REQUIRE(f.cases[2].get_data().size() == 1);
  CHECK(f.cases[2].get_data()[0].value == ossia::value{2.75f});
  REQUIRE(f.cases[3].get_data().size() == 1);
  CHECK(f.cases[3].get_data()[0].timestamp == 5);

  REQUIRE(f.index.get_data().size() == 5);
  const int expected[] = {1, 0, 2, 1, 3};
  for(int i = 0; i < 5; i++)
  {
    CAPTURE(i);
    CHECK(f.index.get_data()[i].value == ossia::value{expected[i]});
    CHECK(f.index.get_data()[i].timestamp == i + 1);
  }

  // {} is an empty map, which Matched sends like any other case value
  REQUIRE(f.matched.get_data().size() == 5);
  CHECK(
      f.matched.get_data()[0].value
      == ossia::value{std::vector<ossia::value>{0.0625f, 1}});
  CHECK(f.matched.get_data()[1].value == ossia::value{std::string{"zero"}});
  CHECK(f.matched.get_data()[2].value == ossia::value{ossia::value_map_type{}});
  CHECK(f.matched.get_data()[2].timestamp == 3);
  CHECK(
      f.matched.get_data()[3].value
      == ossia::value{std::vector<ossia::value>{0.0625f, 1}});
  CHECK(f.matched.get_data()[4].value == ossia::value{true});
  CHECK(f.matched.get_data()[4].timestamp == 5);

  REQUIRE(f.unmatched.get_data().size() == 4);
  CHECK(f.unmatched.get_data()[0].timestamp == 6);
  CHECK(f.unmatched.get_data()[1].timestamp == 7);
  CHECK(f.unmatched.get_data()[2].value == ossia::value{std::string{"zero"}});
  CHECK(f.unmatched.get_data()[3].timestamp == 9);
}

TEST_CASE("Switch modes do not share their matching", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "1"}, {10001, "0"}});
  f.input.write_value(1, 1);
  f.run();
  REQUIRE(f.index.get_data().size() == 1);
  CHECK(f.index.get_data()[0].value == ossia::value{0});
  f.input.clear();
  f.index.clear();
  f.object.inputs.mode.value = ao::Switch::ByIndex;
  f.input.write_value(1, 2);
  f.run();
  REQUIRE(f.index.get_data().size() == 1);
  CHECK(f.index.get_data()[0].value == ossia::value{1});
  REQUIRE(f.matched.get_data().size() == 2);
  CHECK(f.matched.get_data()[1].value == ossia::value{0});
}

TEST_CASE("Switch case outlets send the input or the case value", "[avnd][switch]")
{
  SwitchFixture f;
  CHECK(f.object.inputs.output.value == ao::Switch::SendInput);
  f.object.inputs.output.value = ao::Switch::SendCase;
  f.edit({{10000, "1.0"}, {10001, "[0.5, 1.0]"}, {10002, "{}"}, {10003, "Sin"}});

  f.input.write_value(1, 1);
  f.input.write_value(std::string{"Sin"}, 2);
  f.run();
  REQUIRE(f.cases[0].get_data().size() == 1);
  CHECK(f.cases[0].get_data()[0].value == ossia::value{1.f});
  CHECK(f.cases[0].get_data()[0].timestamp == 1);
  REQUIRE(f.cases[3].get_data().size() == 1);
  CHECK(f.cases[3].get_data()[0].value == ossia::value{std::string{"Sin"}});

  for(auto& p : f.cases)
    p.clear();
  f.input.clear();
  f.object.inputs.mode.value = ao::Switch::ByIndex;
  f.input.write_value(1, 3);
  f.input.write_value(2, 4);
  f.input.write_value(0.5f, 5);
  f.run();
  REQUIRE(f.cases[1].get_data().size() == 1);
  CHECK(
      f.cases[1].get_data()[0].value
      == ossia::value{std::vector<ossia::value>{0.5f, 1.f}});
  CHECK(f.cases[1].get_data()[0].timestamp == 3);
  // {} is an empty map
  REQUIRE(f.cases[2].get_data().size() == 1);
  CHECK(f.cases[2].get_data()[0].value == ossia::value{ossia::value_map_type{}});
  REQUIRE(f.cases[0].get_data().size() == 1);
  CHECK(f.cases[0].get_data()[0].value == ossia::value{1.f});

  for(auto& p : f.cases)
    p.clear();
  f.input.clear();
  f.object.inputs.output.value = ao::Switch::SendInput;
  f.input.write_value(1, 6);
  f.run();
  REQUIRE(f.cases[1].get_data().size() == 1);
  CHECK(f.cases[1].get_data()[0].value == ossia::value{1});
}

namespace
{
// The index of the case each input went to, -1 for Unmatched, in input order
std::vector<int> routes(SwitchFixture& f, const std::vector<ossia::value>& inputs)
{
  f.input.clear();
  f.index.clear();
  f.unmatched.clear();
  for(std::size_t i = 0; i < inputs.size(); ++i)
    f.input.write_value(inputs[i], int64_t(i));
  f.run();
  std::vector<int> res(inputs.size(), -1);
  for(auto& v : f.index.get_data())
    res[std::size_t(v.timestamp)] = *v.value.target<int>();
  return res;
}
}

TEST_CASE("Switch cases are written with decimals", "[avnd][switch]")
{
  CHECK(ao::Switch::written_decimals("15") == ao::Switch::integer_decimals);
  CHECK(ao::Switch::written_decimals("-7") == 6);
  CHECK(ao::Switch::written_decimals("10.") == 0);
  CHECK(ao::Switch::written_decimals(".5") == 1);
  CHECK(ao::Switch::written_decimals("-0.15") == 2);
  CHECK(ao::Switch::written_decimals("0.01") == 2);
  CHECK(ao::Switch::written_decimals("0.01000000") == 8);
  CHECK(ao::Switch::written_decimals("1e3") == 0);
  CHECK(ao::Switch::written_decimals("1.5e-3") == 4);
  CHECK(ao::Switch::written_decimals("2.5E+1") == 0);
  CHECK(ao::Switch::written_decimals("0.000000000000000000001") == 17);
  const auto n
      = ao::Switch::c_numbers(R"([0.5, "0.12.", 1e-2, {"k.1": 2.25}, 7, 10., -.5])");
  CHECK(n.decimals == std::vector<int>{1, 2, 2, 6, 0, 1});
  CHECK(n.json == R"([0.5, "0.12.", 1e-2, {"k.1": 2.25}, 7, 10.0, -0.5])");
}

TEST_CASE("Switch matches floats at the precision of the case", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit(
      {{10000, "0.15"},
       {10001, "0.1"},
       {10002, "0.5"},
       {10003, "0.01000000"},
       {10004, "1e3"},
       {10005, "0.150"},
       {10006, "-2.25"}});

  // What a Float object or a script sends: single-precision floats
  CHECK(routes(f, {0.15f, 0.1f, 0.5f, 0.01f, 1000.f, -2.25f})
        == std::vector<int>{0, 1, 2, 3, 4, 6});
  // Rounded at the case's decimals: 0.151 and 0.149 are 0.15 at two;
  // 0.0100001 is not 0.01000000 at eight
  CHECK(routes(f, {0.151f, 0.149f, 0.16f, 0.0100001f, 1000.4f, 999.4f})
        == std::vector<int>{0, 0, -1, -1, 4, -1});
  // Integers compare the same way
  CHECK(routes(f, {1000, 0, -2})
        == std::vector<int>{4, -1, -1});

  f.edit({{10000, "0.150"}, {10001, "15.5"}, {10002, "15.0"}});
  CHECK(routes(f, {0.151f, 0.15f, 15, 15.5f, 15.04f})
        == std::vector<int>{-1, 0, 2, 1, 2});
  // Not numbers
  CHECK(routes(f, {std::string{"0.15"}, true, ossia::impulse{}})
        == std::vector<int>{-1, -1, -1});
}

TEST_CASE("Switch matches vectors and lists element by element", "[avnd][switch]")
{
  SwitchFixture f;
  f.edit(
      {{10000, "[1,1,1,1]"},
       {10001, "[0.1, 0.2, 0.3]"},
       {10002, "[1, 0.5]"},
       {10003, R"([1, 0.25, "on", null, [true]])"},
       {10004, R"(["0.5", 0.125])"}});

  CHECK(
      routes(
          f,
          {ossia::vec4f{1.f, 1.f, 1.f, 1.f}, ossia::vec3f{0.1f, 0.2f, 0.3f},
           ossia::vec2f{1.f, 0.5f}, ossia::vec4f{1.f, 1.f, 1.f, 0.5f},
           ossia::vec3f{1.f, 1.f, 1.f}, ossia::vec2f{0.5f, 1.f}})
      == std::vector<int>{0, 1, 2, -1, -1, -1});

  const std::vector<ossia::value> nested{
      1, 0.25f, std::string{"on"}, ossia::impulse{}, std::vector<ossia::value>{true}};
  CHECK(
      routes(
          f,
          {std::vector<ossia::value>{1, 1, 1, 1},
           std::vector<ossia::value>{1.f, 0.5f}, nested,
           std::vector<ossia::value>{std::string{"0.5"}, 0.125f},
           std::vector<ossia::value>{0.5f, 0.125f},
           std::vector<ossia::value>{1, 1, 1}})
      == std::vector<int>{0, 2, 3, 4, -1, -1});
  // A list of floats is not a string
  CHECK(routes(f, {std::string{"[1,1,1,1]"}}) == std::vector<int>{-1});
  // Integer elements take floats equal to them to six decimals
  CHECK(
      routes(f, {ossia::vec4f{1.0000001f, 0.9999999f, 1.f, 1.f}, ossia::vec4f{1.f, 1.f, 1.f, 1.01f}})
      == std::vector<int>{0, -1});
}

TEST_CASE("Switch matches maps by key, in any order", "[avnd][switch]")
{
  SwitchFixture f;
  f.object.inputs.output.value = ao::Switch::SendCase;
  f.edit(
      {{10000, R"({"x": 0.1, "y": "on"})"},
       {10001, R"({"pos": [0.5, 0.25], "n": {"k": 3}})"},
       {10002, "{}"}});

  const ossia::value xy{ossia::value_map_type{{"y", std::string{"on"}}, {"x", 0.1f}}};
  const ossia::value nested{ossia::value_map_type{
      {"n", ossia::value_map_type{{"k", 3}}},
      {"pos", ossia::vec2f{0.5f, 0.25f}}}};
  CHECK(
      routes(
          f,
          {xy, nested, ossia::value_map_type{},
           ossia::value_map_type{{"x", 0.1f}},
           ossia::value_map_type{{"x", 0.1f}, {"y", std::string{"on"}}, {"z", 1}},
           ossia::value_map_type{{"x", 0.2f}, {"y", std::string{"on"}}},
           ossia::value_map_type{{"X", 0.1f}, {"y", std::string{"on"}}}})
      == std::vector<int>{0, 1, 2, -1, -1, -1, -1});
  // The case value is the map as written
  REQUIRE(f.matched.get_data().size() >= 1);
  CHECK(
      f.matched.get_data()[0].value
      == ossia::value{ossia::value_map_type{{"x", 0.1f}, {"y", std::string{"on"}}}});
}

TEST_CASE(
    "Switch integer cases match floats only to six decimals, C-style ones are rounded",
    "[avnd][switch]")
{
  SwitchFixture f;
  f.edit({{10000, "3"}, {10001, "10."}, {10002, ".5"}, {10003, "15"}, {10004, "-.25"}});
  // 3.0000002 is 3 left with float error; 3.4 and 2.6 are other numbers
  CHECK(routes(f, {3, 3.0000002f, 3.4f, 2.6f, 15, 15.4f, 14.9999999f})
        == std::vector<int>{0, 0, -1, -1, 3, -1, 3});
  // Written with a point: rounded at the decimals written, none for "10."
  CHECK(routes(f, {10, 9.6f, 10.4f, 10.6f, 0.5f, 0.54f, 0.56f, -0.25f, -0.254f})
        == std::vector<int>{1, 1, 1, -1, 2, 2, -1, 4, 4});
  // C-style numbers send what they denote: 10. is a float
  f.matched.clear();
  routes(f, {10});
  REQUIRE(f.matched.get_data().size() == 1);
  CHECK(f.matched.get_data()[0].value == ossia::value{10.f});

  // Bare words that only look like numbers stay strings
  f.edit({{10000, "."}, {10001, "-"}, {10002, "v1."}, {10003, "1.2.3"}});
  CHECK(
      routes(
          f, {std::string{"."}, std::string{"-"}, std::string{"v1."}, std::string{"1.2.3"},
              0.f, 1.2f})
      == std::vector<int>{0, 1, 2, 3, -1, -1});
}
