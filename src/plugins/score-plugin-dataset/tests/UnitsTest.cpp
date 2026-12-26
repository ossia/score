#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <Dataset/Units.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string_view>

using namespace Dataset;

namespace
{
//! The ossia unit a text maps to, as ossia writes it ("speed.m/s")
std::string pretty(std::string_view text)
{
  const auto u = unitFromText(text);
  return u ? std::string{ossia::get_pretty_unit_text(u)} : std::string{};
}
}

TEST_CASE("Dataset units: the unit texts of files as ossia units", "[dataset][units]")
{
  struct Case
  {
    std::string_view text;
    std::string_view unit;
  };
  const Case cases[]{
      // SI symbols and their case
      {"m", "distance.m"},
      {"km", "distance.km"},
      {"cm", "distance.cm"},
      {"mm", "distance.mm"},
      {"um", "distance.um"},
      {"\xC2\xB5m", "distance.um"},
      {"\xCE\xBCm", "distance.um"},
      {"dm", "distance.dm"},
      {"nm", "distance.nm"},
      {"pm", "distance.pm"},
      {"in", "distance.inches"},
      {"ft", "distance.feet"},
      {"feet", "distance.feet"},
      {"mi", "distance.miles"},
      {"M", ""},
      {"m/s", "speed.m/s"},
      {"km/h", "speed.km/h"},
      {"kmh", "speed.km/h"},
      {"mph", "speed.mph"},
      {"kn", "speed.kn"},
      {"knots", "speed.kn"},
      {"ft/s", "speed.ft/s"},
      {"ft/h", "speed.ft/h"},
      {"kt", "speed.kn"},
      {"mi/h", "speed.mph"},
      {"rad", "angle.radian"},
      {"Radians", "angle.radian"},
      {"deg", "angle.degree"},
      {"\xC2\xB0", "angle.degree"},
      {"degrees", "angle.degree"},
      {"DEGREES", "angle.degree"},
      {"s", "time.second"},
      {"S", ""},
      {"sec", "time.second"},
      {"Seconds", "time.second"},
      {"ms", "time.ms"},
      {"MS", ""},
      {"milliseconds", "time.ms"},
      {"Hz", "time.Hz"},
      {"hz", "time.Hz"},
      {"Hertz", "time.Hz"},
      {"bpm", "time.bpm"},
      {"dB", "gain.db"},
      {"db", "gain.db"},
      {"dBFS", "gain.db"},
      {"Meters", "distance.m"},
      {"metres", "distance.m"},
      // CF / UDUNITS
      {"m s-1", "speed.m/s"},
      {"m.s-1", "speed.m/s"},
      {"m s^-1", "speed.m/s"},
      {"m s**-1", "speed.m/s"},
      {"m\xC2\xB7s\xE2\x81\xBB\xC2\xB9", "speed.m/s"},
      {"km h-1", "speed.km/h"},
      {"degrees_north", "angle.degree"},
      {"degrees_east", "angle.degree"},
      {"degree_N", "angle.degree"},
      // Spaces and brackets around it
      {"  m/s ", "speed.m/s"},
      {"[m/s]", "speed.m/s"},
      {"(deg)", "angle.degree"},
      {"m  s-1", "speed.m/s"},
      // No ossia dataspace: kept as text
      {"", ""},
      {"   ", ""},
      {"\xC2\xB0" "C", ""},
      {"degC", ""},
      {"celsius", ""},
      {"K", ""},
      {"%", ""},
      {"hPa", ""},
      {"lux", ""},
      {"ppm", ""},
      {"V", ""},
      {"m/s\xC2\xB2", ""},
      {"m s-2", ""},
      {"min", ""},
      {"h", ""},
      {"us", ""},
      {"\xC2\xB5s", ""},
      {"1", ""},
      // ossia::pixel_u is not in the distance dataspace
      {"px", ""},
      {"seconds since 1970-01-01", ""},
  };
  for(const auto& c : cases)
  {
    INFO("unit text: \"" << c.text << "\"");
    CHECK(pretty(c.text) == c.unit);
  }
}

TEST_CASE("Dataset units: what a column shows and declares", "[dataset][units]")
{
  // The mapped unit as the user writes it, not the ossia identifier
  CHECK(unitLabel("m s-1") == QStringLiteral("m/s"));
  CHECK(unitLabel("degrees") == QStringLiteral("deg"));
  CHECK(unitLabel("meters") == QStringLiteral("m"));
  CHECK(unitLabel("speed.km/h") == QStringLiteral("km/h"));
  CHECK(prettyUnit(ossia::parse_pretty_unit("position.cart3D")) == QStringLiteral("cart3D"));
  // What a unit field offers: each once, each mapping back to its unit
  const QStringList choices = unitChoices();
  CHECK(choices.contains("m/s"));
  CHECK(choices.contains("deg"));
  CHECK(QStringList{choices}.removeDuplicates() == 0);
  for(const auto& c : choices)
  {
    INFO(c.toStdString());
    const auto u = unitFromText(c.toStdString());
    CHECK(u);
    CHECK(prettyUnit(u) == c);
    CHECK_FALSE(c.contains('.'));
  }
  CHECK(unitLabel("hPa") == QStringLiteral("hPa"));
  CHECK(unitLabel("\xC2\xB0" "C") == QString::fromUtf8("\xC2\xB0" "C"));
  CHECK(unitLabel("").isEmpty());

  ColumnInfo c;
  c.unit = "ms";
  CHECK(columnUnit(c) == ossia::parse_pretty_unit("time.ms"));
  c.type = ossia::val_type::INT;
  CHECK(columnUnit(c) == ossia::parse_pretty_unit("time.ms"));

  // Not one number: the unit would not fit what the outlet sends
  c.width = 3;
  CHECK(!columnUnit(c));
  c.width = 1;
  c.type = ossia::val_type::BOOL;
  CHECK(!columnUnit(c));
  c.type = ossia::val_type::FLOAT;
  c.storage = Storage::Ragged;
  CHECK(!columnUnit(c));
  c.storage = Storage::Generic;
  c.type = ossia::val_type::STRING;
  CHECK(!columnUnit(c));
}
