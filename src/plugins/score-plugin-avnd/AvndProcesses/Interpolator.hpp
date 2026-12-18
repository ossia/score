#pragma once
#include <ossia/network/value/value.hpp>

#include <halp/controls.hpp>
#include <halp/dynamic_port.hpp>
#include <halp/meta.hpp>

#include <cmath>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace avnd_tools
{

struct Interpolator
{
  halp_meta(name, "Interpolator")
  halp_meta(c_name, "avnd_interpolator")
  halp_meta(author, "ossia team")
  halp_meta(category, "Control/Data Processing")
  halp_meta(
      description, "Linear interpolation of multiple values using weight coefficients")
  halp_meta(uuid, "f47ac10b-58cc-4372-a567-0e02b2c3d479")

  struct
  {
    halp::val_port<"Weights", std::vector<float>> weights;

    struct : halp::spinbox_i32<"Input count", halp::range{0, 1024, 2}>
    {
      static std::function<void(Interpolator&, int)> on_controller_interaction()
      {
        return [](Interpolator& object, int value) {
          object.inputs.values.request_port_resize(value);
        };
      }
    } controller;

    halp::dynamic_port<halp::val_port<"Value {}", ossia::value>> values;
  } inputs;

  struct
  {
    halp::val_port<"Output", ossia::value> output;
  } outputs;

  Interpolator() { m_contributing.reserve(1024); }

  // Runs every tick: reads the values where they are, and computes scalars and
  // vectors without allocating. Only a list output, the elements of which are
  // themselves lists, allocates.

  //! The weighted mean of value_at(0..n), all of the same type, weighted by
  //! weight_at(0..n). Values of different types: the first.
  template <typename ValueAt, typename WeightAt>
  ossia::value
  interpolate(std::size_t n, const ValueAt& value_at, const WeightAt& weight_at) const
  {
    if(n == 0)
      return ossia::value{};

    const ossia::value& first = value_at(0);
    if(n == 1)
      return first;

    const auto type = first.get_type();
    for(std::size_t i = 1; i < n; ++i)
      if(value_at(i).get_type() != type)
        return first;

    switch(type)
    {
      case ossia::val_type::FLOAT:
        return mean(n, [&](std::size_t i) { return *value_at(i).template target<float>(); },
                    weight_at);
      case ossia::val_type::INT:
        return static_cast<int>(std::round(mean(
            n,
            [&](std::size_t i) { return float(*value_at(i).template target<int>()); },
            weight_at)));
      case ossia::val_type::BOOL:
        return mean(
                   n,
                   [&](std::size_t i) {
          return *value_at(i).template target<bool>() ? 1.f : 0.f;
                   },
                   weight_at)
               >= 0.5f;
      case ossia::val_type::VEC2F:
        return mean_vec<ossia::vec2f>(n, value_at, weight_at);
      case ossia::val_type::VEC3F:
        return mean_vec<ossia::vec3f>(n, value_at, weight_at);
      case ossia::val_type::VEC4F:
        return mean_vec<ossia::vec4f>(n, value_at, weight_at);
      case ossia::val_type::LIST:
        return interpolate_lists(n, value_at, weight_at);
      default:
        return first;
    }
  }

  void operator()()
  {
    const auto& weights = inputs.weights.value;
    const auto& ports = inputs.values.ports;

    if(weights.empty() || ports.empty())
    {
      outputs.output.value = ossia::value{};
      return;
    }

    const std::size_t n = std::min(ports.size(), weights.size());
    const auto value_at = [&](std::size_t i) -> const ossia::value& {
      return ports[i].value;
    };
    const auto weight_at = [&](std::size_t i) { return weights[i]; };

    // A list of scalars goes in the list of the previous tick
    if(ports[0].value.get_type() == ossia::val_type::LIST)
      if(auto out = outputs.output.value.target<std::vector<ossia::value>>())
        if(interpolate_lists_into(*out, n, value_at, weight_at))
          return;

    outputs.output.value = interpolate(n, value_at, weight_at);
  }

private:
  template <typename Get, typename WeightAt>
  static float mean(std::size_t n, const Get& get, const WeightAt& weight_at)
  {
    float result{};
    float total_weight{};
    for(std::size_t i = 0; i < n; ++i)
    {
      const float w = weight_at(i);
      result += get(i) * w;
      total_weight += w;
    }

    if(total_weight != 0.0f)
      result /= total_weight;
    return result;
  }

  template <typename Vec, typename ValueAt, typename WeightAt>
  static Vec mean_vec(std::size_t n, const ValueAt& value_at, const WeightAt& weight_at)
  {
    Vec result{};
    float total_weight{};
    for(std::size_t i = 0; i < n; ++i)
    {
      const auto& v = *value_at(i).template target<Vec>();
      const float w = weight_at(i);
      for(std::size_t j = 0; j < result.size(); ++j)
        result[j] += v[j] * w;
      total_weight += w;
    }

    if(total_weight != 0.0f)
      for(auto& component : result)
        component /= total_weight;
    return result;
  }

  template <typename ValueAt>
  static std::size_t longest_list(std::size_t n, const ValueAt& value_at)
  {
    std::size_t res = 0;
    for(std::size_t i = 0; i < n; ++i)
      res = std::max(res, value_at(i).template target<std::vector<ossia::value>>()->size());
    return res;
  }

  //! Accessors to plain vectors: the nested lists recurse through these, so
  //! that the instantiation of interpolate stops there.
  struct values_of
  {
    const std::vector<ossia::value>& v;
    const ossia::value& operator()(std::size_t i) const noexcept { return v[i]; }
  };
  struct weights_of
  {
    const std::vector<float>& w;
    float operator()(std::size_t i) const noexcept { return w[i]; }
  };

  //! Element by element: the weighted mean of the elements at this index, of
  //! the lists long enough to have one. Allocates.
  template <typename ValueAt, typename WeightAt>
  ossia::value interpolate_lists(
      std::size_t n, const ValueAt& value_at, const WeightAt& weight_at) const
  {
    const std::size_t N = longest_list(n, value_at);
    std::vector<ossia::value> result;
    result.reserve(N);
    std::vector<ossia::value> elements;
    std::vector<float> weights;
    for(std::size_t e = 0; e < N; ++e)
    {
      elements.clear();
      weights.clear();
      for(std::size_t i = 0; i < n; ++i)
        if(auto& list = *value_at(i).template target<std::vector<ossia::value>>();
           e < list.size())
        {
          elements.push_back(list[e]);
          weights.push_back(weight_at(i));
        }
      if(!elements.empty())
        result.push_back(
            interpolate(elements.size(), values_of{elements}, weights_of{weights}));
    }
    return result;
  }

  static bool is_flat(const std::vector<ossia::value>& list) noexcept
  {
    return std::none_of(list.begin(), list.end(), [](const ossia::value& v) {
      return v.get_type() == ossia::val_type::LIST;
    });
  }

  //! interpolate, for a first input that is a list, in place, reusing the
  //! storage of out, when no element is itself a list. False: out is left for
  //! interpolate to replace.
  template <typename ValueAt, typename WeightAt>
  bool interpolate_lists_into(
      std::vector<ossia::value>& out, std::size_t n, const ValueAt& value_at,
      const WeightAt& weight_at)
  {
    // As interpolate: a single input, or inputs of different types, give the
    // first one, copied in the list of the previous tick
    const auto& first = *value_at(0).template target<std::vector<ossia::value>>();
    bool all_lists = true;
    for(std::size_t i = 1; i < n && all_lists; ++i)
      all_lists = value_at(i).get_type() == ossia::val_type::LIST;
    if(n == 1 || !all_lists)
    {
      if(first.size() > out.capacity() || !is_flat(first))
        return false;
      out.assign(first.begin(), first.end());
      return true;
    }

    for(std::size_t i = 0; i < n; ++i)
      if(!is_flat(*value_at(i).template target<std::vector<ossia::value>>()))
        return false;

    const std::size_t N = longest_list(n, value_at);
    if(N > out.capacity())
      return false;

    out.clear();
    for(std::size_t e = 0; e < N; ++e)
    {
      m_contributing.clear();
      for(std::size_t i = 0; i < n; ++i)
        if(e < value_at(i).template target<std::vector<ossia::value>>()->size())
          m_contributing.push_back(static_cast<uint32_t>(i));
      if(m_contributing.empty())
        continue;
      out.push_back(interpolate(
          m_contributing.size(),
          [&](std::size_t k) -> const ossia::value& {
        return (*value_at(m_contributing[k]).template target<std::vector<ossia::value>>())[e];
          },
          [&](std::size_t k) { return weight_at(m_contributing[k]); }));
    }
    return true;
  }

  //! The inputs that have an element at the index being computed.
  std::vector<uint32_t> m_contributing;
};

}
