// Interpolator: the weighted mean of its inputs, and what a tick allocates.
// It runs on the audio thread at every tick; it collected its inputs, then
// their floats, vectors or list elements, in vectors made for the tick, so
// that interpolator.score allocated several times per tick.

#include "AllocCounter.hpp"

#include <ossia/network/value/format_value.hpp>

#include <AvndProcesses/Interpolator.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

template <>
struct Catch::StringMaker<ossia::value>
{
  static std::string convert(const ossia::value& v) { return fmt::format("{}", v); }
};

namespace
{
using Interpolator = avnd_tools::Interpolator;

void set(Interpolator& p, const std::vector<ossia::value>& values, std::vector<float> weights)
{
  p.inputs.values.ports.resize(values.size());
  for(std::size_t i = 0; i < values.size(); i++)
    p.inputs.values.ports[i].value = values[i];
  p.inputs.weights.value = std::move(weights);
}

//! Allocations made by `ticks` ticks after a first one.
int allocationsPerRun(Interpolator& p, int ticks = 64)
{
  p();
  alloc_counter::scope scope;
  for(int i = 0; i < ticks; i++)
    p();
  return scope.allocations();
}

template <typename T>
T result(const Interpolator& p)
{
  auto v = p.outputs.output.value.target<T>();
  REQUIRE(v);
  return *v;
}
}

TEST_CASE("Interpolator: weighted means without allocating", "[avnd][interpolator]")
{
  Interpolator p;

  SECTION("floats")
  {
    set(p, {1.f, 3.f, 10.f}, {1.f, 1.f, 0.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<float>(p) == Catch::Approx(2.f));
  }

  SECTION("ints round")
  {
    set(p, {1, 2}, {1.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<int>(p) == 2);
  }

  SECTION("bools vote")
  {
    set(p, {true, false}, {3.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<bool>(p) == true);
  }

  SECTION("vectors, component by component")
  {
    set(p, {ossia::vec3f{0.f, 2.f, 4.f}, ossia::vec3f{2.f, 4.f, 8.f}}, {1.f, 3.f});
    CHECK(allocationsPerRun(p) == 0);
    const auto v = result<ossia::vec3f>(p);
    CHECK(v[0] == Catch::Approx(1.5f));
    CHECK(v[1] == Catch::Approx(3.5f));
    CHECK(v[2] == Catch::Approx(7.f));
  }

  SECTION("lists of scalars, element by element, in the list of the previous tick")
  {
    set(p, {std::vector<ossia::value>{1.f, 10.f}, std::vector<ossia::value>{3.f}},
        {1.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    const auto v = result<std::vector<ossia::value>>(p);
    REQUIRE(v.size() == 2);
    // Only the first list has a second element
    CHECK(*v[0].target<float>() == Catch::Approx(2.f));
    CHECK(*v[1].target<float>() == Catch::Approx(10.f));
  }

  SECTION("more weights than inputs, and the other way around")
  {
    set(p, {2.f, 4.f}, {1.f, 1.f, 5.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<float>(p) == Catch::Approx(3.f));

    set(p, {2.f, 4.f, 100.f}, {1.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<float>(p) == Catch::Approx(3.f));
  }

  SECTION("lists, with fewer weights than inputs")
  {
    using list = std::vector<ossia::value>;
    set(p, {list{1.f, 10.f}, list{3.f}, list{100.f, 100.f}}, {1.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    const auto v = result<list>(p);
    REQUIRE(v.size() == 2);
    CHECK(*v[0].target<float>() == Catch::Approx(2.f));
    CHECK(*v[1].target<float>() == Catch::Approx(10.f));
  }

  SECTION("a single weight for lists: the first list")
  {
    using list = std::vector<ossia::value>;
    set(p, {list{1.f, 10.f}, list{3.f}}, {1.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<list>(p) == list{1.f, 10.f});
  }

  SECTION("a single list input: that list")
  {
    using list = std::vector<ossia::value>;
    // Not {list{...}}: that would be the vector of values made from the list
    set(p, {ossia::value{list{1.f, 2.f, 3.f}}}, {0.5f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<list>(p) == list{1.f, 2.f, 3.f});
  }

  SECTION("a list then a scalar: the list")
  {
    using list = std::vector<ossia::value>;
    set(p, {list{1.f, 10.f}, 3.f}, {1.f, 1.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<list>(p) == list{1.f, 10.f});
  }

  SECTION("zero total weight")
  {
    set(p, {2.f, 4.f}, {0.f, 0.f});
    CHECK(allocationsPerRun(p) == 0);
    CHECK(result<float>(p) == 0.f);
  }
}

TEST_CASE("Interpolator: what it cannot mix", "[avnd][interpolator]")
{
  Interpolator p;

  SECTION("different types: the first input")
  {
    set(p, {1.f, 3}, {1.f, 1.f});
    p();
    CHECK(result<float>(p) == 1.f);
  }

  SECTION("one input: that input")
  {
    set(p, {ossia::vec2f{1.f, 2.f}}, {0.25f});
    p();
    CHECK(result<ossia::vec2f>(p) == ossia::vec2f{1.f, 2.f});
  }

  SECTION("no weights: nothing")
  {
    set(p, {1.f, 3.f}, {});
    p();
    CHECK(!p.outputs.output.value.valid());
  }

  SECTION("lists of lists, element by element")
  {
    using list = std::vector<ossia::value>;
    set(p, {list{list{1.f, 2.f}, 5.f}, list{list{3.f, 4.f}, 7.f}}, {1.f, 1.f});
    p();
    const auto v = result<list>(p);
    REQUIRE(v.size() == 2);
    const auto inner = *v[0].target<list>();
    REQUIRE(inner.size() == 2);
    CHECK(*inner[0].target<float>() == Catch::Approx(2.f));
    CHECK(*inner[1].target<float>() == Catch::Approx(3.f));
    CHECK(*v[1].target<float>() == Catch::Approx(6.f));
  }
}
