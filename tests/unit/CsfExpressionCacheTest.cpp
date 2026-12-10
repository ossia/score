// The size and dispatch expressions of a compute shader: the value follows
// the controls, texture sizes and element counts in scope, and nothing is
// compiled as long as none of them changes. No GPU: the variables are
// registered the way RenderedCSFNode registers them.

#include <Gfx/Graph/CsfExpressionCache.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <type_traits>

using score::gfx::CsfExpressionCache;

namespace
{
struct Fixture
{
  CsfExpressionCache cache;
  int steps{6};
  int width{640};
  int height{480};
  int vertices{300};
  bool variables{true};
  //! How many times an expression was compiled
  int compiled{};

  std::optional<double> eval(const std::string& expr)
  {
    return cache.evaluate(
        expr, 16, [this](auto& sink, CsfExpressionCache::Values& values) {
      if constexpr(std::is_same_v<std::decay_t<decltype(sink)>, ossia::math_expression>)
        compiled++;
      if(!variables)
        return;
      sink.add_constant("var_steps", values.emplace_back(steps));
      sink.add_constant("var_WIDTH_img", values.emplace_back(width));
      sink.add_constant("var_HEIGHT_img", values.emplace_back(height));
      sink.add_constant("var_VERTEX_COUNT_geo", values.emplace_back(vertices));
    });
  }
};
}

TEST_CASE("CSF expression: compiled once while nothing changes", "[gfx][csf][expression]")
{
  Fixture f;
  CHECK(f.eval("$WIDTH_img / 2") == 320.);
  CHECK(f.compiled == 1);
  for(int frame = 0; frame < 10; frame++)
    CHECK(f.eval("$WIDTH_img / 2") == 320.);
  CHECK(f.compiled == 1);

  // Another expression has a value of its own, and the first keeps its own.
  CHECK(f.eval("$HEIGHT_img / 2") == 240.);
  CHECK(f.compiled == 2);
  CHECK(f.eval("$WIDTH_img / 2") == 320.);
  CHECK(f.compiled == 2);
}

TEST_CASE(
    "CSF expression: a control, a texture size or an element count that changes gives a "
    "new value",
    "[gfx][csf][expression]")
{
  Fixture f;
  CHECK(f.eval("$steps * 2") == 12.);
  CHECK(f.eval("$WIDTH_img + $HEIGHT_img") == 1120.);
  CHECK(f.eval("$VERTEX_COUNT_geo / 3") == 100.);

  f.steps = 3;
  CHECK(f.eval("$steps * 2") == 6.);
  f.width = 1280;
  CHECK(f.eval("$WIDTH_img + $HEIGHT_img") == 1760.);
  f.height = 720;
  CHECK(f.eval("$WIDTH_img + $HEIGHT_img") == 2000.);
  f.vertices = 36;
  CHECK(f.eval("$VERTEX_COUNT_geo / 3") == 12.);

  // Back to what it was.
  f.steps = 6;
  CHECK(f.eval("$steps * 2") == 12.);

  // Two values that swap are a change: each belongs to its variable.
  f.width = 100;
  f.height = 200;
  CHECK(f.eval("$WIDTH_img - $HEIGHT_img") == -100.);
  f.width = 200;
  f.height = 100;
  CHECK(f.eval("$WIDTH_img - $HEIGHT_img") == 100.);
}

TEST_CASE(
    "CSF expression: one that does not compile has no value, and is not tried every frame",
    "[gfx][csf][expression]")
{
  Fixture f;
  CHECK_FALSE(f.eval("$nothing * 2"));
  CHECK_FALSE(f.eval("6 * ("));
  CHECK(f.compiled == 2);
  CHECK_FALSE(f.eval("$nothing * 2"));
  CHECK_FALSE(f.eval("6 * ("));
  CHECK(f.compiled == 2);
}

TEST_CASE("CSF expression: with no variable in scope", "[gfx][csf][expression]")
{
  Fixture f;
  f.variables = false;
  // The first evaluation has no values, as an entry never evaluated has none.
  CHECK(f.eval("8 * 8") == 64.);
  CHECK(f.eval("8 * 8") == 64.);
  CHECK(f.compiled == 1);

  // An input appears, then goes.
  f.variables = true;
  CHECK(f.eval("8 * 8") == 64.);
  CHECK(f.compiled == 2);
}

TEST_CASE("CSF expression: the memory of the values is kept", "[gfx][csf][expression]")
{
  // Most compute shaders have more variables in scope than the values have
  // room for by themselves; they are gathered for every expression of every
  // frame.
  CsfExpressionCache cache;
  std::size_t capacity = 0;
  const auto eval = [&](std::size_t count) {
    return cache.evaluate(
        "$steps * 2", count, [&](auto& sink, CsfExpressionCache::Values& values) {
      capacity = values.capacity();
      sink.add_constant("var_steps", values.emplace_back(3.));
    });
  };
  CHECK(eval(64) == 6.);
  CHECK(capacity >= 64);
  CHECK(eval(4) == 6.);
  CHECK(capacity >= 64);
}
