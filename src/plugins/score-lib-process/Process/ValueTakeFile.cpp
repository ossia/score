#include "ValueTakeFile.hpp"

#include <ossia/detail/json.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string_view>

namespace Process
{
namespace
{
bool is_number(const ossia::value& v) noexcept
{
  const auto t = v.get_type();
  return t == ossia::val_type::FLOAT || t == ossia::val_type::INT
         || t == ossia::val_type::BOOL;
}


void write_number(std::string& out, double x)
{
  if(!std::isfinite(x))
  {
    out += "0";
    return;
  }
  fmt::format_to(std::back_inserter(out), "{}", x);
}
void write_number(std::string& out, float x)
{
  if(!std::isfinite(x))
  {
    out += "0";
    return;
  }
  fmt::format_to(std::back_inserter(out), "{}", x);
}
void write_string(std::string& out, std::string_view s)
{
  out += '"';
  for(char ch : s)
  {
    switch(ch)
    {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if(static_cast<unsigned char>(ch) < 0x20)
        {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
          out += buf;
        }
        else
          out += ch;
    }
  }
  out += '"';
}

//! "type", value: inside an event, without brackets; inside a list or a
//! map, as a [type, value] pair.
void write_typed(std::string& out, const ossia::value& v, bool flat)
{
  if(!flat)
    out += '[';
  auto vec = [&](const char* name, const auto& a) {
    out += '"';
    out += name;
    out += "\", [";
    for(std::size_t i = 0; i < a.size(); i++)
    {
      if(i > 0)
        out += ", ";
      write_number(out, a[i]);
    }
    out += ']';
  };
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      out += "\"float\", ";
      write_number(out, v.get<float>());
      break;
    case ossia::val_type::INT:
      out += "\"int\", ";
      out += std::to_string(v.get<int>());
      break;
    case ossia::val_type::BOOL:
      out += v.get<bool>() ? "\"bool\", true" : "\"bool\", false";
      break;
    case ossia::val_type::STRING:
      out += "\"string\", ";
      write_string(out, v.get<std::string>());
      break;
    case ossia::val_type::VEC2F:
      vec("vec2f", v.get<ossia::vec2f>());
      break;
    case ossia::val_type::VEC3F:
      vec("vec3f", v.get<ossia::vec3f>());
      break;
    case ossia::val_type::VEC4F:
      vec("vec4f", v.get<ossia::vec4f>());
      break;
    case ossia::val_type::LIST: {
      out += "\"list\", [";
      bool first = true;
      for(const auto& e : v.get<std::vector<ossia::value>>())
      {
        if(!first)
          out += ", ";
        first = false;
        write_typed(out, e, false);
      }
      out += ']';
      break;
    }
    case ossia::val_type::MAP: {
      out += "\"map\", {";
      bool first = true;
      for(const auto& [k, e] : v.get<ossia::value_map_type>())
      {
        if(!first)
          out += ", ";
        first = false;
        write_string(out, k);
        out += ": ";
        write_typed(out, e, false);
      }
      out += '}';
      break;
    }
    case ossia::val_type::IMPULSE:
    default:
      out += "\"impulse\"";
      break;
  }
  if(!flat)
    out += ']';
}

bool isImpulse(const ValueTakeEvent& e) noexcept
{
  return !e.value || e.value->get_type() == ossia::val_type::IMPULSE;
}
}

//! The numbers of a value an automation plays: 1 for a number, n for a
//! vector or a list of n numbers, 0 for a list of none, -1 for anything
//! else.
int valueTakeNumbers(const ossia::value& v) noexcept
{
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
    case ossia::val_type::INT:
    case ossia::val_type::BOOL:
      return 1;
    case ossia::val_type::VEC2F:
      return 2;
    case ossia::val_type::VEC3F:
      return 3;
    case ossia::val_type::VEC4F:
      return 4;
    case ossia::val_type::LIST: {
      const auto& l = v.get<std::vector<ossia::value>>();
      for(const auto& e : l)
        if(!is_number(e))
          return -1;
      return int(l.size());
    }
    default:
      return -1;
  }
}

//! Number `component` of a value, which it has.
double valueTakeNumber(const ossia::value& v, int component) noexcept
{
  switch(v.get_type())
  {
    case ossia::val_type::LIST: {
      const auto& l = v.get<std::vector<ossia::value>>();
      return component >= 0 && component < int(l.size()) ? valueTakeNumber(l[component], 0) : 0.;
    }
    case ossia::val_type::FLOAT:
      return v.get<float>();
    case ossia::val_type::INT:
      return v.get<int>();
    case ossia::val_type::BOOL:
      return v.get<bool>() ? 1. : 0.;
    case ossia::val_type::VEC2F:
      return v.get<ossia::vec2f>()[std::clamp(component, 0, 1)];
    case ossia::val_type::VEC3F:
      return v.get<ossia::vec3f>()[std::clamp(component, 0, 2)];
    case ossia::val_type::VEC4F:
      return v.get<ossia::vec4f>()[std::clamp(component, 0, 3)];
    default:
      return 0.;
  }
}


int valueTakeComponents(std::span<const ValueTakeEvent> events) noexcept
{
  int n = 0;
  for(const auto& e : events)
  {
    if(isImpulse(e))
      return 0;
    const int k = valueTakeNumbers(*e.value);
    if(k < 0)
      return 0;
    n = std::max(n, k);
  }
  return n <= valueTakeMaxComponents ? n : 0;
}

std::string valueTakeJson(const ValueTakeHeader& h, std::span<const ValueTakeEvent> events)
{
  std::string out;
  out.reserve(256 + events.size() * 32);
  out += "{\n  \"format\": \"score-value-take\",\n  \"version\": 1,\n  \"rate\": ";
  write_number(out, h.rate);
  out += ",\n  \"frames\": ";
  out += std::to_string(h.frames);
  out += ",\n  \"tempo\": ";
  write_number(out, h.tempo);
  if(h.recordedTempo > 0.)
  {
    out += ",\n  \"recordedTempo\": ";
    write_number(out, h.recordedTempo);
  }
  out += ",\n  \"meter\": [";
  out += std::to_string(h.meterNumerator);
  out += ", ";
  out += std::to_string(h.meterDenominator);
  out += "],\n  \"components\": ";
  const int n = valueTakeComponents(events);
  out += std::to_string(n);
  if(n > 0)
  {
    std::array<double, valueTakeMaxComponents> lo, hi;
    std::array<bool, valueTakeMaxComponents> seen{};
    lo.fill(0.);
    hi.fill(0.);
    for(const auto& e : events)
    {
      const auto& v = *e.value;
      const int k = valueTakeNumbers(v);
      for(int c = 0; c < k; c++)
      {
        const double x = valueTakeNumber(v, c);
        lo[c] = !seen[c] ? x : std::min(lo[c], x);
        hi[c] = !seen[c] ? x : std::max(hi[c], x);
        seen[c] = true;
      }
    }
    for(const auto& [name, arr] :
        {std::pair{",\n  \"min\": [", &lo}, {"],\n  \"max\": [", &hi}})
    {
      out += name;
      for(int c = 0; c < n; c++)
      {
        if(c > 0)
          out += ", ";
        write_number(out, (*arr)[c]);
      }
    }
    out += "]";
  }
  out += ",\n  \"events\": [";
  bool first = true;
  for(const auto& e : events)
  {
    out += first ? "\n    [" : ",\n    [";
    first = false;
    out += std::to_string(e.frame);
    if(isImpulse(e))
      out += ", \"impulse\"";
    else
    {
      out += ", ";
      write_typed(out, *e.value, true);
    }
    out += "]";
  }
  out += !events.empty() ? "\n  ]\n}\n" : "]\n}\n";
  return out;
}

namespace
{
//! Values nested deeper than a take has any use for are not read
constexpr int maxDepth = 64;

std::optional<ossia::value>
readTyped(const rapidjson::Value& type, const rapidjson::Value* value, int depth)
{
  if(!type.IsString() || depth > maxDepth)
    return {};
  const std::string_view t{type.GetString(), type.GetStringLength()};
  if(t == "impulse")
    return ossia::value{ossia::impulse{}};
  if(!value)
    return {};
  const auto& v = *value;

  auto vec = [&]<std::size_t N>(std::array<float, N> r) -> std::optional<ossia::value> {
    if(!v.IsArray() || v.Size() != N)
      return {};
    for(rapidjson::SizeType i = 0; i < N; i++)
    {
      if(!v[i].IsNumber())
        return {};
      r[i] = float(v[i].GetDouble());
    }
    return ossia::value{r};
  };
  auto pair = [&](const rapidjson::Value& p) -> std::optional<ossia::value> {
    if(!p.IsArray() || p.Empty())
      return {};
    return readTyped(p[0], p.Size() > 1 ? &p[1] : nullptr, depth + 1);
  };

  if(t == "float" && v.IsNumber())
    return ossia::value{float(v.GetDouble())};
  if(t == "int" && v.IsInt())
    return ossia::value{v.GetInt()};
  if(t == "bool" && v.IsBool())
    return ossia::value{v.GetBool()};
  if(t == "string" && v.IsString())
    return ossia::value{std::string{v.GetString(), v.GetStringLength()}};
  if(t == "vec2f")
    return vec(ossia::vec2f{});
  if(t == "vec3f")
    return vec(ossia::vec3f{});
  if(t == "vec4f")
    return vec(ossia::vec4f{});
  if(t == "list" && v.IsArray())
  {
    std::vector<ossia::value> r;
    r.reserve(v.Size());
    for(const auto& e : v.GetArray())
    {
      auto x = pair(e);
      if(!x)
        return {};
      r.push_back(std::move(*x));
    }
    return ossia::value{std::move(r)};
  }
  if(t == "map" && v.IsObject())
  {
    ossia::value_map_type r;
    for(const auto& [k, e] : v.GetObject())
    {
      auto x = pair(e);
      if(!x)
        return {};
      r.emplace_back(std::string{k.GetString(), k.GetStringLength()}, std::move(*x));
    }
    return ossia::value{std::move(r)};
  }
  return {};
}
}

std::optional<ValueTakeContent> readValueTake(std::string_view json)
{
  rapidjson::Document doc;
  doc.Parse(json.data(), json.size());
  if(doc.HasParseError() || !doc.IsObject())
    return {};
  const auto format = doc.FindMember("format");
  if(format == doc.MemberEnd() || !format->value.IsString()
     || std::string_view{format->value.GetString(), format->value.GetStringLength()}
            != "score-value-take")
    return {};

  ValueTakeContent r;
  auto number = [&](const char* name, double otherwise) {
    const auto it = doc.FindMember(name);
    return it != doc.MemberEnd() && it->value.IsNumber() ? it->value.GetDouble()
                                                         : otherwise;
  };
  r.header.rate = number("rate", 0.);
  r.header.frames = int64_t(number("frames", 0.));
  r.header.tempo = number("tempo", 0.);
  r.header.recordedTempo = number("recordedTempo", 0.);
  if(const auto m = doc.FindMember("meter");
     m != doc.MemberEnd() && m->value.IsArray() && m->value.Size() == 2
     && m->value[0].IsInt() && m->value[1].IsInt())
  {
    r.header.meterNumerator = m->value[0].GetInt();
    r.header.meterDenominator = m->value[1].GetInt();
  }

  const auto events = doc.FindMember("events");
  if(events == doc.MemberEnd() || !events->value.IsArray())
    return {};
  r.events.reserve(events->value.Size());
  for(const auto& e : events->value.GetArray())
  {
    if(!e.IsArray() || e.Size() < 2 || !e[0].IsNumber())
      return {};
    auto v = readTyped(e[1], e.Size() > 2 ? &e[2] : nullptr, 0);
    if(!v)
      return {};
    r.events.emplace_back(int64_t(e[0].GetDouble()), std::move(*v));
  }
  std::stable_sort(r.events.begin(), r.events.end(), [](const auto& a, const auto& b) {
    return a.first < b.first;
  });
  return r;
}
}
