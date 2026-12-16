#pragma once
#include <cctype>
#include <string_view>
#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>

#include <halp/controls.hpp>
#include <halp/meta.hpp>
#include <halp/string_list.hpp>
#include <ossia/detail/json.hpp>
#include <rapidjson/document.h>

#include <algorithm>
#include <cmath>
#include <optional>

#include <vector>

namespace ao
{
struct Switch
{
  halp_meta(name, "Switch")
  halp_meta(c_name, "avnd_switch")
  halp_meta(category, "Control/Mappings")
  halp_meta(author, "ossia score")
  halp_meta(
      description,
      "Route each event to the first matching case: a number, true, false, null "
      "(matches impulse), or a string, quoted or not. Strings and booleans match "
      "without coercion. A number written with a point or an exponent matches "
      "at the precision it is written with: 0.15 matches what rounds to 0.15, "
      "0.150 what rounds to 0.150, 10. or 1e3 what rounds to 10 or 1000. An "
      "integer matches integers, and floats equal to it to six decimals. A list such as [1, 0.5, 0] matches a vec2, vec3 or vec4 "
      "or a list of the same size, element by element; an object such as "
      "{\"x\": 1, \"y\": 0.5} a map with the same keys, in any order. "
      "Invalid literals never match. By index, a number selects the case at that "
      "position instead. Matched sends the selected case's value, Index its "
      "position. The case outlets send the input as received, or the selected "
      "case's value. Row identities keep cables through reordering.")
  halp_meta(uuid, "51083c8f-aea0-4617-b026-34fd2793c818")

  enum Mode
  {
    ByValue,
    ByIndex
  };

  enum Output
  {
    SendInput,
    SendCase
  };

  struct
  {
    struct
    {
      halp_meta(name, "Input")
      ossia::value_port* value{};
      static constexpr bool is_event() { return true; }
    } input;
    struct : halp::string_list<"Cases">
    {
      halp_meta(
          description,
          "Numbers, true, false, null, or strings (quotes optional). "
          "The first matching row receives the event; null matches impulse.")
      void update(Switch& self) { self.compile(); }
      static std::function<void(Switch&, const halp::string_list_value&)>
      on_controller_interaction()
      {
        return [](Switch& self, const halp::string_list_value& rows) {
          self.outputs.cases.set_rows(rows);
        };
      }
    } cases;
    struct : halp::combobox_t<"Select", Mode>
    {
      static constexpr std::string_view former_name() noexcept { return "Mode"; }
      struct range
      {
        std::string_view values[2]{"By value", "By index"};
        Mode init{ByValue};
      };
    } mode;
    struct : halp::combobox_t<"Send", Output>
    {
      struct range
      {
        std::string_view values[2]{"Input", "Case value"};
        Output init{SendInput};
      };
    } output;
  } inputs;

  struct case_port
  {
    halp_meta(name, "Case {}")
    ossia::value_port* value{};
    static constexpr bool is_event() { return true; }
  };
  struct
  {
    struct
    {
      halp_meta(name, "Matched")
      ossia::value_port* value{};
      static constexpr bool is_event() { return true; }
    } matched;
    struct
    {
      halp_meta(name, "Unmatched")
      ossia::value_port* value{};
      static constexpr bool is_event() { return true; }
    } unmatched;
    struct
    {
      halp_meta(name, "Index")
      ossia::value_port* value{};
      static constexpr bool is_event() { return true; }
    } index;
    halp::keyed_dynamic_port<case_port> cases;
  } outputs;

  struct Literal
  {
    enum Kind
    {
      invalid,
      null,
      boolean,
      number,
      string,
      list,
      map
    } kind{invalid};
    double numeric{};
    // Decimals the case was written with: values are compared rounded to them
    int decimals{};
    bool flag{};
    std::string text;
    std::vector<Literal> elements; // list items, or map values
    std::vector<std::string> keys; // map keys, one per element
    std::optional<ossia::value> value;

    bool matches(const ossia::value& value) const
    {
      switch(kind)
      {
        case null:
          return value.target<ossia::impulse>();
        case boolean:
          if(auto v = value.target<bool>())
            return *v == flag;
          return false;
        case number:
          if(auto v = value.target<int>())
            return same_number(double(*v));
          if(auto v = value.target<float>())
            return same_number(double(*v));
          return false;
        case string:
          if(auto v = value.target<std::string>())
            return *v == text;
          return false;
        case list:
          if(auto v = value.target<ossia::vec2f>())
            return same_floats(*v);
          if(auto v = value.target<ossia::vec3f>())
            return same_floats(*v);
          if(auto v = value.target<ossia::vec4f>())
            return same_floats(*v);
          if(auto v = value.target<std::vector<ossia::value>>())
          {
            if(v->size() != elements.size())
              return false;
            for(std::size_t i = 0; i < elements.size(); ++i)
              if(!elements[i].matches((*v)[i]))
                return false;
            return true;
          }
          return false;
        case map:
          if(auto v = value.target<ossia::value_map_type>())
          {
            if(v->size() != elements.size())
              return false;
            for(std::size_t i = 0; i < elements.size(); ++i)
            {
              auto it = std::find_if(v->begin(), v->end(), [&](const auto& member) {
                return member.first == keys[i];
              });
              if(it == v->end() || !elements[i].matches(it->second))
                return false;
            }
            return true;
          }
          return false;
        default:
          return false;
      }
    }

    template <std::size_t N>
    bool same_floats(const std::array<float, N>& v) const noexcept
    {
      if(elements.size() != N)
        return false;
      for(std::size_t i = 0; i < N; ++i)
        if(elements[i].kind != number || !elements[i].same_number(double(v[i])))
          return false;
      return true;
    }

    // Values travel as float: 0.15f is 0.15000000596 as a double, which an
    // exact comparison never matches. Both sides are rounded to the decimals of
    // the case as written and compared as integers, where float error is gone.
    bool same_number(double x) const noexcept
    {
      if(!std::isfinite(x))
        return x == numeric;
      const double scale = std::pow(10., decimals);
      const double a = x * scale;
      const double b = numeric * scale;
      // Past what llround holds, the rounding is below double precision anyway
      constexpr double limit = 9.0e18;
      if(std::abs(a) >= limit || std::abs(b) >= limit)
        return x == numeric;
      return std::llround(a) == std::llround(b);
    }
  };
  std::vector<Literal> literals;

  // An integer case matches floats equal to it to this many decimals: what is
  // left of float error in a computed value, not a rounding the user asked for
  static constexpr int integer_decimals = 6;

  // Decimals a number is compared at. Written with a point or an exponent: its
  // fractional digits less its exponent (0.15 -> 2, 0.01000000 -> 8, 10. -> 0,
  // 1e3 -> 0, 1.5e-3 -> 4). Written as an integer: integer_decimals (15 -> 6).
  static int written_decimals(std::string_view number) noexcept
  {
    if(number.find_first_of(".eE") == std::string_view::npos)
      return integer_decimals;
    int fraction = 0;
    int exponent = 0;
    std::size_t i = 0;
    while(i < number.size() && number[i] != '.' && number[i] != 'e' && number[i] != 'E')
      i++;
    if(i < number.size() && number[i] == '.')
      for(i++; i < number.size() && std::isdigit(static_cast<unsigned char>(number[i])); i++)
        fraction++;
    if(i < number.size() && (number[i] == 'e' || number[i] == 'E'))
    {
      i++;
      bool negative = false;
      if(i < number.size() && (number[i] == '+' || number[i] == '-'))
        negative = number[i++] == '-';
      for(; i < number.size() && std::isdigit(static_cast<unsigned char>(number[i])); i++)
        exponent = std::min(exponent * 10 + (number[i] - '0'), 1000);
      if(negative)
        exponent = -exponent;
    }
    // A double has 17 significant digits: more decimals change nothing
    return std::clamp(fraction - exponent, 0, 17);
  }

  using tick = ossia::token_request;
  ossia::exec_state_facade ossia_state;

  void compile()
  {
    literals.clear();
    literals.reserve(inputs.cases.value.size());
    for(const auto& [id, text] : inputs.cases.value)
    {
      auto& literal = literals.emplace_back();
      rapidjson::Document json;
      if(text.find('\0') != std::string::npos)
        continue;
      const auto numbers = c_numbers(text);
      json.Parse<rapidjson::kParseValidateEncodingFlag>(
          numbers.json.data(), numbers.json.size());
      if(json.HasParseError())
      {
        // Not JSON: a bare word is the string it spells, so that "foo"
        // needs no quotes. Blank rows stay unmatched.
        std::string_view word{text};
        while(!word.empty() && std::isspace(static_cast<unsigned char>(word.front())))
          word.remove_prefix(1);
        while(!word.empty() && std::isspace(static_cast<unsigned char>(word.back())))
          word.remove_suffix(1);
        if(!word.empty())
        {
          literal.kind = Literal::string;
          literal.text.assign(word);
          literal.value = literal.text;
        }
        continue;
      }
      literal.value = to_value(json);
      std::size_t next_number = 0;
      if(!build(literal, json, numbers.decimals, next_number))
        literal = Literal{.value = std::move(literal.value)};
    }
  }

  // The parsed JSON as a case. Numbers take, in document order, the decimals
  // they were written with (object members are visited in the order they are
  // written, as rapidjson keeps it).
  static bool build(
      Literal& literal, const rapidjson::Value& json, const std::vector<int>& decimals,
      std::size_t& next_number)
  {
    if(json.IsNull())
      literal.kind = Literal::null;
    else if(json.IsBool())
    {
      literal.kind = Literal::boolean;
      literal.flag = json.GetBool();
    }
    else if(json.IsNumber())
    {
      literal.kind = Literal::number;
      literal.numeric = json.GetDouble();
      literal.decimals = next_number < decimals.size() ? decimals[next_number] : 0;
      next_number++;
    }
    else if(json.IsString())
    {
      literal.kind = Literal::string;
      literal.text.assign(json.GetString(), json.GetStringLength());
    }
    else if(json.IsArray())
    {
      literal.kind = Literal::list;
      literal.elements.resize(json.Size());
      std::size_t i = 0;
      for(const auto& element : json.GetArray())
        if(!build(literal.elements[i++], element, decimals, next_number))
          return false;
    }
    else if(json.IsObject())
    {
      literal.kind = Literal::map;
      literal.elements.resize(json.MemberCount());
      literal.keys.reserve(json.MemberCount());
      std::size_t i = 0;
      for(const auto& member : json.GetObject())
      {
        literal.keys.emplace_back(member.name.GetString(), member.name.GetStringLength());
        if(!build(literal.elements[i++], member.value, decimals, next_number))
          return false;
      }
    }
    else
      return false;
    return true;
  }

  // A case's text as JSON, its C-style numbers made JSON ones (10. -> 10.0,
  // .5 -> 0.5), and the decimals each number is written with, in order.
  // Strings are copied as they are: a digit inside quotes is not a number.
  struct Numbers
  {
    std::string json;
    std::vector<int> decimals;
  };
  static Numbers c_numbers(std::string_view text)
  {
    Numbers res;
    res.json.reserve(text.size() + 4);
    for(std::size_t i = 0; i < text.size();)
    {
      const char c = text[i];
      if(c == '"')
      {
        const std::size_t start = i;
        for(i++; i < text.size() && text[i] != '"'; i++)
          if(text[i] == '\\')
            i++;
        i = std::min(i + 1, text.size());
        res.json.append(text.substr(start, i - start));
      }
      else if(c == '-' || c == '.' || std::isdigit(static_cast<unsigned char>(c)))
      {
        const std::size_t start = i;
        while(i < text.size()
              && (std::isdigit(static_cast<unsigned char>(text[i])) || text[i] == '.'
                  || text[i] == 'e' || text[i] == 'E' || text[i] == '+'
                  || text[i] == '-'))
          i++;
        const auto number = text.substr(start, i - start);
        // "-" or "." alone are not numbers: the text stays a bare word
        if(std::none_of(number.begin(), number.end(), [](char d) {
             return std::isdigit(static_cast<unsigned char>(d));
           }))
        {
          res.json.append(number);
          continue;
        }
        res.decimals.push_back(written_decimals(number));
        for(std::size_t k = 0; k < number.size(); ++k)
        {
          const char d = number[k];
          const bool digit_before
              = k > 0 && std::isdigit(static_cast<unsigned char>(number[k - 1]));
          const bool digit_after = k + 1 < number.size()
                                   && std::isdigit(static_cast<unsigned char>(number[k + 1]));
          if(d == '.' && !digit_before)
            res.json += '0';
          res.json += d;
          if(d == '.' && !digit_after)
            res.json += '0';
        }
      }
      else
        res.json += text[i++];
    }
    return res;
  }

  static std::optional<ossia::value> to_value(const rapidjson::Value& json)
  {
    if(json.IsNull())
      return ossia::impulse{};
    if(json.IsBool())
      return json.GetBool();
    if(json.IsInt())
      return json.GetInt();
    if(json.IsNumber())
      return float(json.GetDouble());
    if(json.IsString())
      return std::string(json.GetString(), json.GetStringLength());
    if(json.IsArray())
    {
      std::vector<ossia::value> list;
      list.reserve(json.Size());
      for(const auto& element : json.GetArray())
      {
        auto v = to_value(element);
        if(!v)
          return std::nullopt;
        list.push_back(std::move(*v));
      }
      return list;
    }
    if(json.IsObject())
    {
      ossia::value_map_type map;
      map.reserve(json.MemberCount());
      for(const auto& member : json.GetObject())
      {
        auto v = to_value(member.value);
        if(!v)
          return std::nullopt;
        map.emplace_back(
            std::string(member.name.GetString(), member.name.GetStringLength()),
            std::move(*v));
      }
      return map;
    }
    return std::nullopt;
  }

  std::optional<std::size_t> select(const ossia::value& value) const
  {
    const std::size_t count = std::min(literals.size(), outputs.cases.ports.size());
    if(inputs.mode.value == ByIndex)
    {
      double index = -1.;
      if(auto v = value.target<int>())
        index = *v;
      else if(auto v = value.target<float>())
        index = std::isfinite(*v) ? std::floor(*v) : -1.;
      else if(auto v = value.target<bool>())
        index = *v ? 1. : 0.;
      if(index >= 0. && index < double(count))
        return std::size_t(index);
      return std::nullopt;
    }
    for(std::size_t i = 0; i < count; ++i)
      if(literals[i].matches(value))
        return i;
    return std::nullopt;
  }

  void operator()(const tick& t)
  {
    if(!inputs.input.value)
      return;
    const auto [start, frames] = ossia_state.timings(t);
    for(const auto& event : inputs.input.value->get_data())
    {
      if(event.timestamp < start || event.timestamp >= start + frames)
        continue;
      const auto selected = select(event.value);
      if(!selected)
      {
        if(auto output = outputs.unmatched.value)
          output->write_value(event.value, event.timestamp);
        continue;
      }
      const auto& literal = literals[*selected];
      if(outputs.matched.value && literal.value)
        outputs.matched.value->write_value(*literal.value, event.timestamp);
      if(outputs.index.value)
        outputs.index.value->write_value(int(*selected), event.timestamp);
      if(auto output = outputs.cases.ports[*selected].value)
      {
        if(inputs.output.value == SendInput)
          output->write_value(event.value, event.timestamp);
        else if(literal.value)
          output->write_value(*literal.value, event.timestamp);
      }
    }
  }
};
}
