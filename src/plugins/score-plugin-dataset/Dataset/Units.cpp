#include "Units.hpp"

#include <ossia/detail/hash_map.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace Dataset
{
namespace
{
struct Alias
{
  std::string_view text;
  std::string_view unit; //!< as ossia::get_pretty_unit_text writes it
};

// Matched exactly, case included.
constexpr Alias symbols[]{
    // distance
    {"m", "distance.m"},
    {"km", "distance.km"},
    {"dm", "distance.dm"},
    {"cm", "distance.cm"},
    {"mm", "distance.mm"},
    {"um", "distance.um"},
    {"\xC2\xB5m", "distance.um"}, // µm, micro sign
    {"\xCE\xBCm", "distance.um"}, // μm, Greek mu
    {"nm", "distance.nm"},
    {"pm", "distance.pm"},
    {"in", "distance.inches"},
    {"ft", "distance.feet"},
    {"mi", "distance.miles"},
    // speed
    {"m/s", "speed.m/s"},
    {"m s-1", "speed.m/s"},
    {"km/h", "speed.km/h"},
    {"km h-1", "speed.km/h"},
    {"kph", "speed.km/h"},
    {"kmh", "speed.km/h"},
    {"kmph", "speed.km/h"},
    {"mph", "speed.mph"},
    {"mi/h", "speed.mph"},
    {"mi h-1", "speed.mph"},
    {"kn", "speed.kn"},
    {"kt", "speed.kn"},
    {"ft/s", "speed.ft/s"},
    {"ft s-1", "speed.ft/s"},
    {"ft/h", "speed.ft/h"},
    {"ft h-1", "speed.ft/h"},
    // angle
    {"rad", "angle.radian"},
    {"deg", "angle.degree"},
    {"\xC2\xB0", "angle.degree"}, // °
    {"\xC2\xBA", "angle.degree"}, // º, often typed for °
    {"degrees_N", "angle.degree"},
    {"degree_N", "angle.degree"},
    {"degrees_E", "angle.degree"},
    {"degree_E", "angle.degree"},
    // time
    {"s", "time.second"},
    {"ms", "time.ms"},
    {"Hz", "time.Hz"},
    // gain
    {"dB", "gain.db"},
    {"dBFS", "gain.db"},
};

// Matched in lower case.
constexpr Alias words[]{
    {"meter", "distance.m"},
    {"meters", "distance.m"},
    {"metre", "distance.m"},
    {"metres", "distance.m"},
    {"kilometer", "distance.km"},
    {"kilometers", "distance.km"},
    {"kilometre", "distance.km"},
    {"kilometres", "distance.km"},
    {"centimeter", "distance.cm"},
    {"centimeters", "distance.cm"},
    {"centimetre", "distance.cm"},
    {"centimetres", "distance.cm"},
    {"millimeter", "distance.mm"},
    {"millimeters", "distance.mm"},
    {"millimetre", "distance.mm"},
    {"millimetres", "distance.mm"},
    {"micrometer", "distance.um"},
    {"micrometers", "distance.um"},
    {"micrometre", "distance.um"},
    {"micrometres", "distance.um"},
    {"nanometer", "distance.nm"},
    {"nanometers", "distance.nm"},
    {"inch", "distance.inches"},
    {"inches", "distance.inches"},
    {"foot", "distance.feet"},
    {"feet", "distance.feet"},
    {"mile", "distance.miles"},
    {"miles", "distance.miles"},
    {"knot", "speed.kn"},
    {"knots", "speed.kn"},
    {"radian", "angle.radian"},
    {"radians", "angle.radian"},
    {"degree", "angle.degree"},
    {"degrees", "angle.degree"},
    {"degrees_north", "angle.degree"},
    {"degree_north", "angle.degree"},
    {"degrees_east", "angle.degree"},
    {"degree_east", "angle.degree"},
    {"sec", "time.second"},
    {"secs", "time.second"},
    {"second", "time.second"},
    {"seconds", "time.second"},
    {"msec", "time.ms"},
    {"msecs", "time.ms"},
    {"millisecond", "time.ms"},
    {"milliseconds", "time.ms"},
    {"hz", "time.Hz"},
    {"hertz", "time.Hz"},
    {"bpm", "time.bpm"},
    {"db", "gain.db"},
    {"dbfs", "gain.db"},
};

struct Tables
{
  ossia::hash_map<std::string, ossia::unit_t> symbols;
  ossia::hash_map<std::string, ossia::unit_t> words;
  //! Each unit of the tables once, with the first text that maps to it, the
  //! symbols before the words: how it is shown ("m/s", "deg", "dB")
  std::vector<std::pair<ossia::unit_t, std::string_view>> shown;

  Tables()
  {
    shown.reserve(std::size(Dataset::symbols) + std::size(Dataset::words));
    const auto show = [this](const Alias& a) {
      const auto u = ossia::parse_pretty_unit(a.unit);
      if(u && std::none_of(shown.begin(), shown.end(), [&](const auto& s) {
           return s.first == u;
         }))
        shown.emplace_back(u, a.text);
    };
    for(const auto& a : Dataset::symbols)
      show(a);
    for(const auto& a : Dataset::words)
      show(a);
    symbols.reserve(std::size(Dataset::symbols));
    for(const auto& a : Dataset::symbols)
      symbols.emplace(std::string{a.text}, ossia::parse_pretty_unit(a.unit));
    words.reserve(std::size(Dataset::words));
    for(const auto& a : Dataset::words)
      words.emplace(std::string{a.text}, ossia::parse_pretty_unit(a.unit));
  }

  static const Tables& instance()
  {
    static const Tables t;
    return t;
  }
};

bool isSpace(char c) noexcept
{
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

std::string_view trimSpaces(std::string_view s) noexcept
{
  while(!s.empty() && isSpace(s.front()))
    s.remove_prefix(1);
  while(!s.empty() && isSpace(s.back()))
    s.remove_suffix(1);
  return s;
}

bool isAlpha(char c) noexcept
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

//! One spelling of the products and powers of UDUNITS: "m s-1".
std::string normalize(std::string_view in)
{
  in = trimSpaces(in);
  if(in.size() >= 2
     && ((in.front() == '[' && in.back() == ']') || (in.front() == '(' && in.back() == ')')
         || (in.front() == '{' && in.back() == '}')))
    in = trimSpaces(in.substr(1, in.size() - 2));

  std::string out;
  out.reserve(in.size());
  auto space = [&] {
    if(!out.empty() && out.back() != ' ')
      out.push_back(' ');
  };
  for(std::size_t i = 0; i < in.size(); i++)
  {
    const auto rest = in.substr(i);
    if(rest.starts_with("\xC2\xB7") || rest.starts_with("\xE2\x8B\x85"))
    {
      // · or ⋅: a product
      space();
      i += rest[0] == '\xC2' ? 1 : 2;
    }
    else if(rest.starts_with("\xE2\x81\xBB\xC2\xB9"))
    {
      // ⁻¹
      out += "-1";
      i += 4;
    }
    else if(rest.starts_with("^-1") || rest.starts_with("**-1"))
    {
      out += "-1";
      i += rest[0] == '^' ? 2 : 3;
    }
    else if(isSpace(in[i]) || in[i] == '*')
    {
      space();
    }
    else if(
        in[i] == '.' && i > 0 && i + 1 < in.size() && isAlpha(in[i - 1])
        && isAlpha(in[i + 1]))
    {
      // "m.s-1"
      space();
    }
    else
    {
      out.push_back(in[i]);
    }
  }
  if(!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}
}

ossia::unit_t unitFromText(std::string_view text)
{
  const auto n = normalize(text);
  if(n.empty())
    return {};
  // As score writes them: "speed.km/h"
  if(const auto trimmed = trimSpaces(text); trimmed.find('.') != std::string_view::npos)
    if(auto u = ossia::parse_pretty_unit(trimmed))
      return u;
  const auto& t = Tables::instance();
  if(auto it = t.symbols.find(n); it != t.symbols.end())
    return it->second;
  std::string lower = n;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : char(c);
  });
  if(auto it = t.words.find(lower); it != t.words.end())
    return it->second;
  return {};
}

ossia::unit_t columnUnit(const ColumnInfo& c)
{
  if(c.unit.empty() || c.storage != Storage::Numeric || c.width != 1
     || (c.type != ossia::val_type::FLOAT && c.type != ossia::val_type::INT))
    return {};
  return unitFromText(c.unit);
}

QString prettyUnit(const ossia::unit_t& u)
{
  if(!u)
    return {};
  for(const auto& [unit, text] : Tables::instance().shown)
    if(unit == u)
      return QString::fromUtf8(text.data(), qsizetype(text.size()));
  // Not one a file writes: the unit without its dataspace ("cart3D")
  const auto s = ossia::get_unit_text(u);
  return QString::fromUtf8(s.data(), qsizetype(s.size()));
}

QStringList unitChoices()
{
  const auto& shown = Tables::instance().shown;
  QStringList out;
  out.reserve(qsizetype(shown.size()));
  for(const auto& s : shown)
    out.push_back(QString::fromUtf8(s.second.data(), qsizetype(s.second.size())));
  return out;
}

QString unitLabel(std::string_view text)
{
  if(auto u = unitFromText(text))
    return prettyUnit(u);
  return QString::fromUtf8(text.data(), qsizetype(text.size()));
}
}
