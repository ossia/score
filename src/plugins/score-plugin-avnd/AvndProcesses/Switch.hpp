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
      "without coercion; numbers compare exactly after promotion to double. "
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
      string
    } kind{invalid};
    double numeric{};
    bool flag{};
    std::string text;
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
            return double(*v) == numeric;
          if(auto v = value.target<float>())
            return double(*v) == numeric;
          return false;
        case string:
          if(auto v = value.target<std::string>())
            return *v == text;
          return false;
        default:
          return false;
      }
    }
  };
  std::vector<Literal> literals;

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
      json.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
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
      }
      else if(json.IsString())
      {
        literal.kind = Literal::string;
        literal.text.assign(json.GetString(), json.GetStringLength());
      }
    }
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
