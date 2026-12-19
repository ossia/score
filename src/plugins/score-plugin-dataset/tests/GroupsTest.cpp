#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <Dataset/Groups.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>
#include <vector>

using namespace Dataset;

namespace
{
struct Col
{
  std::string name;
  std::string unit{};
  float min{0.f}, max{1.f};
  ossia::val_type type{ossia::val_type::FLOAT};
};

std::vector<ColumnInfo> columns(std::initializer_list<Col> cols)
{
  std::vector<ColumnInfo> out;
  for(const auto& c : cols)
  {
    ColumnInfo i;
    i.name = c.name;
    i.unit = c.unit;
    i.min = c.min;
    i.max = c.max;
    i.type = c.type;
    if(c.type == ossia::val_type::STRING)
      i.storage = Storage::Generic;
    out.push_back(std::move(i));
  }
  return out;
}

using Members = std::vector<std::string>;
}

TEST_CASE("Dataset groups: what the names of the columns suggest", "[dataset][groups]")
{
  struct Case
  {
    const char* what;
    std::vector<ColumnInfo> cols;
    ColumnGroups expected;
  };
  const Case cases[]{
      {"x y z, no unit: a position",
       columns({{"t"}, {"x"}, {"y"}, {"z"}}),
       {{"position", {"x", "y", "z"}, "position.cart3D"}}},
      {"a base and a separator, in metres",
       columns({{"pos_x", "m"}, {"pos_y", "m"}, {"pos_z", "m"}}),
       {{"pos", {"pos_x", "pos_y", "pos_z"}, "position.cart3D"}}},
      {"in centimetres: a plain vector",
       columns({{"pos.x", "cm"}, {"pos.y", "cm"}, {"pos.z", "cm"}}),
       {{"pos", {"pos.x", "pos.y", "pos.z"}, ""}}},
      {"camel case", columns({{"posX"}, {"posY"}, {"posZ"}}),
       {{"pos", {"posX", "posY", "posZ"}, "position.cart3D"}}},
      {"not a base glued to a letter: max may maz", columns({{"max"}, {"may"}, {"maz"}}), {}},
      {"two of them", columns({{"acc-x"}, {"acc-y"}}),
       {{"acc", {"acc-x", "acc-y"}, "position.cart2D"}}},
      {"units that differ", columns({{"x", "m"}, {"y", "cm"}, {"z", "m"}}), {}},
      {"text is not grouped",
       columns({{"x", "", 0, 0, ossia::val_type::STRING}, {"y"}, {"z"}}), {}},
      {"a colour in [0, 1]", columns({{"r"}, {"g"}, {"b"}}),
       {{"color", {"r", "g", "b"}, "color.rgb"}}},
      {"with alpha, in [0, 255]",
       columns({{"r", "", 0, 255}, {"g", "", 0, 255}, {"b", "", 0, 200}, {"a", "", 0, 255}}),
       {{"color", {"r", "g", "b", "a"}, "color.rgba8"}}},
      {"words, out of [0, 1] without alpha: a plain vector",
       columns({{"Red", "", 0, 255}, {"Green", "", 0, 255}, {"Blue", "", 0, 255}}),
       {{"color", {"Red", "Green", "Blue"}, ""}}},
      {"yaw pitch roll in degrees", columns({{"yaw", "deg"}, {"pitch", "deg"}, {"roll", "deg"}}),
       {{"orientation", {"yaw", "pitch", "roll"}, "orientation.euler"}}},
      {"in radians: a plain vector",
       columns({{"head_yaw", "rad"}, {"head_pitch", "rad"}, {"head_roll", "rad"}}),
       {{"head", {"head_yaw", "head_pitch", "head_roll"}, ""}}},
      {"w x y z: a quaternion, w last as ossia has it",
       columns({{"w"}, {"x"}, {"y"}, {"z"}}),
       {{"orientation", {"x", "y", "z", "w"}, "orientation.quaternion"}}},
      {"qx qy qz qw", columns({{"qx"}, {"qy"}, {"qz"}, {"qw"}}),
       {{"q", {"qx", "qy", "qz", "qw"}, "orientation.quaternion"}}},
      {"latitude, longitude, altitude: no dataspace",
       columns({{"lat", "degrees_north"}, {"lon", "degrees_north"}, {"alt", "degrees_north"}}),
       {{"coordinates", {"lat", "lon", "alt"}, ""}}},
      {"latitude and longitude", columns({{"Latitude"}, {"Longitude"}}),
       {{"coordinates", {"Latitude", "Longitude"}, ""}}},
      {"two groups, in the order of the columns",
       columns({{"vel_x"}, {"pos_x"}, {"pos_y"}, {"pos_z"}, {"vel_y"}, {"vel_z"}}),
       {{"vel", {"vel_x", "vel_y", "vel_z"}, "position.cart3D"},
        {"pos", {"pos_x", "pos_y", "pos_z"}, "position.cart3D"}}},
      {"spreadsheet column names are no group: Column X Y Z W, Column AR AG AB AA",
       columns({{"Column X"}, {"Column Y"}, {"Column Z"}, {"Column W"}, {"Column AR"},
                {"Column AG"}, {"Column AB"}, {"Column AA"}}),
       {}},
      {"nor generated ones", columns({{"col_x"}, {"col_y"}, {"col_z"}}), {}},
      {"integers too", columns({{"x", "", 0, 4, ossia::val_type::INT}, {"y", "", 0, 4, ossia::val_type::INT}}),
       {{"position", {"x", "y"}, "position.cart2D"}}},
  };
  for(const auto& c : cases)
  {
    INFO(c.what);
    const auto g = suggestGroups(c.cols);
    REQUIRE(g.size() == c.expected.size());
    for(std::size_t i = 0; i < g.size(); i++)
    {
      CHECK(g[i].name == c.expected[i].name);
      CHECK(g[i].members == c.expected[i].members);
      CHECK(g[i].unit == c.expected[i].unit);
      // What it suggests, ossia has
      if(!g[i].unit.empty())
        CHECK(groupUnit(g[i]));
    }
  }
}

TEST_CASE("Dataset groups: members and units", "[dataset][groups]")
{
  const auto cols = columns(
      {{"z"}, {"y"}, {"x"}, {"label", "", 0, 0, ossia::val_type::STRING}, {"x"}});

  // By name, in the order of the group; the first of a name
  CHECK(groupColumns({"p", {"x", "y", "z"}, ""}, cols) == std::vector<int>{2, 1, 0});
  CHECK(groupColumns({"p", {"x", "nope"}, ""}, cols).empty());
  CHECK(groupColumns({"p", {"x", "label"}, ""}, cols).empty());
  CHECK(groupColumns({"p", {"x", "x"}, ""}, cols).empty());
  CHECK(groupColumns({"p", {"x"}, ""}, cols).empty());
  CHECK(groupColumns({"p", {"x", "y", "z", "x", "y"}, ""}, cols).empty());

  // A unit is kept only when it fits the vector
  CHECK(groupUnit({"p", {"x", "y", "z"}, "position.cart3D"})
        == ossia::unit_t{ossia::cartesian_3d_u{}});
  CHECK(!groupUnit({"p", {"x", "y"}, "position.cart3D"}));
  CHECK(!groupUnit({"p", {"x", "y", "z"}, "speed.m/s"}));
  CHECK(!groupUnit({"p", {"x", "y", "z"}, "nonsense"}));
  CHECK(!groupUnit({"p", {"x", "y", "z"}, ""}));

  // What the menus offer, each one fitting its size
  for(int n : {2, 3, 4})
  {
    const auto units = groupUnits(n);
    REQUIRE(!units.empty());
    CHECK(units.front().empty());
    Members m(n, "c");
    for(std::size_t k = 1; k < units.size(); k++)
    {
      INFO(units[k]);
      CHECK(groupUnit({"g", m, units[k]}));
      CHECK(!groupUnitName(units[k], n).isEmpty());
    }
  }
  CHECK(groupUnitName("", 3) == QStringLiteral("vec3"));

  // More than four: a list, without unit
  {
    const auto six = columns({{"a"}, {"b"}, {"c"}, {"d"}, {"e"}, {"f"}});
    CHECK(groupColumns({"g", {"f", "a", "c", "e", "b", "d"}, ""}, six)
          == std::vector<int>{5, 0, 2, 4, 1, 3});
    CHECK(groupUnits(6) == std::vector<std::string>{std::string{}});
    CHECK(groupUnitName("", 6) == QStringLiteral("List of 6"));
    CHECK(!groupUnit({"g", Members(6, "c"), "position.cart3D"}));
    CHECK(groupUnits(maxGroupMembers + 1).empty());
  }

  // Names of groups made by hand
  CHECK(groupName(Members{"pos_x", "pos_y"}, "") == "pos");
  CHECK(groupName(Members{"accelX", "accelY", "accelZ"}, "") == "accel");
  CHECK(groupName(Members{"lat", "lon"}, "") == "group");
  CHECK(groupName(Members{"red", "green", "blue"}, "color.rgb") == "color");
}

TEST_CASE("Dataset groups: a wide motion capture file", "[dataset][groups]")
{
  // A colour first, then 3000 markers of x y z: 9003 columns
  constexpr int markers = 3000;
  std::vector<ColumnInfo> cols;
  cols.reserve(3 + 3 * markers);
  const auto add = [&](std::string name) {
    ColumnInfo i;
    i.name = std::move(name);
    i.type = ossia::val_type::FLOAT;
    cols.push_back(std::move(i));
  };
  for(const char* c : {"c_r", "c_g", "c_b"})
    add(c);
  for(int m = 0; m < markers; m++)
    for(const char* a : {"_x", "_y", "_z"})
      add("m" + std::to_string(m) + a);

  const auto start = std::chrono::steady_clock::now();
  const auto groups = suggestGroups(cols);
  const auto took = std::chrono::steady_clock::now() - start;

  // In the order of their first column: the colour, found after the
  // positions, comes first
  REQUIRE(groups.size() == markers + 1);
  CHECK(groups[0].name == "c");
  CHECK(groups[0].members == Members{"c_r", "c_g", "c_b"});
  CHECK(groups[1].members == Members{"m0_x", "m0_y", "m0_z"});
  CHECK(groups[markers].members == Members{"m2999_x", "m2999_y", "m2999_z"});
  bool ordered = true;
  for(int m = 0; m < markers && ordered; m++)
    ordered = groups[m + 1].name == "m" + std::to_string(m);
  CHECK(ordered);

  // Linear in the columns: a few milliseconds, not seconds
  CHECK(took < std::chrono::seconds{1});
}
