// Built with -O2 -ffast-math, together with the table sources it checks:
// missing cells must stay NaN where the optimizer assumes no NaN exists.
#include <ossia/math/safe_math.hpp>

#include <Dataset/Playback.hpp>
#include <Dataset/Readers/Columnar.hpp>
#include <Dataset/Table.hpp>
#include <Dataset/TableEdit.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <limits>

using namespace Dataset;

namespace
{
static_assert(__FINITE_MATH_ONLY__, "this test checks a -ffast-math build");

//! A NaN by its bits: the compiler cannot fold this test away.
bool nanBits(float f) noexcept
{
  uint32_t b;
  std::memcpy(&b, &f, sizeof(b));
  return (b & 0x7fffffffu) > 0x7f800000u;
}

// Not inlined: the values come from memory, as they would from a file.
[[gnu::noinline]] double cellOfRow(int r) noexcept
{
  return 10. * r;
}
}

TEST_CASE("Missing cells of a built table are NaN under fast-math", "[dataset][fastmath]")
{
  // Column 0 starts with missing rows (filled when it gets a kind), has one
  // in the middle and is missing at the end; column 1 is never set.
  TableBuilder b{3};
  b.setName(0, "x");
  b.setName(1, "never");
  b.setName(2, "v");
  for(int r = 0; r < 8; r++)
  {
    if(r >= 2 && r != 4 && r < 6)
      b.number(0, cellOfRow(r), false);
    else
      b.missing(0);
    if(r != 3)
    {
      const float v[2]{float(r), float(-r)};
      b.list(2, v);
    }
    b.endRow();
  }
  auto t = b.finalize();
  REQUIRE(t->valid());
  REQUIRE(t->columns[0].storage == Storage::Numeric);
  REQUIRE(t->columns[2].width == 2);

  for(int r = 0; r < 8; r++)
  {
    const float x = t->numeric(0, r)[0];
    const bool expected = !(r >= 2 && r != 4 && r < 6);
    CHECK(nanBits(x) == expected);
    CHECK(ossia::safe_isnan(x) == expected);
    CHECK(Playback::missing(*t, 0, r) == expected);
    if(!expected)
      CHECK(x == float(cellOfRow(r)));

    CHECK(nanBits(t->numeric(1, r)[0]));
    CHECK(nanBits(t->numeric(2, r)[0]) == (r == 3));
    CHECK(nanBits(t->numeric(2, r)[1]) == (r == 3));
  }
  CHECK(t->columns[0].nonFinite == 5);
  CHECK(t->columns[1].nonFinite == 8);
  CHECK(t->columns[2].nonFinite == 2);
  CHECK(t->columns[0].min == 20.f);
  CHECK(t->columns[0].max == 50.f);

  // The missing policy finds the valid neighbours, and nothing before them
  const Playback::Span s = Playback::computeSpan(*t, {});
  float out{};
  CHECK(!Playback::cell(*t, s, 0, 1, MissingPolicy::Hold, {&out, 1}));
  REQUIRE(Playback::cell(*t, s, 0, 4, MissingPolicy::Hold, {&out, 1}));
  CHECK(out == 30.f);
  REQUIRE(Playback::cell(*t, s, 0, 4, MissingPolicy::Interpolate, {&out, 1}));
  CHECK(out == 40.f);
}

TEST_CASE("Missing cells of a columnar table are NaN under fast-math", "[dataset][fastmath]")
{
  std::vector<float> v{1.f, 2.f};
  detail::appendMissing(v, 3);
  REQUIRE(v.size() == 5);
  CHECK(!nanBits(v[1]));
  CHECK(nanBits(v[2]));
  CHECK(nanBits(v[4]));

  float f = 1.f;
  detail::setMissing(f);
  CHECK(nanBits(f));
}

TEST_CASE("An emptied numeric cell is NaN under fast-math", "[dataset][fastmath]")
{
  TableBuilder b{1};
  b.setName(0, "v");
  for(int r = 0; r < 3; r++)
  {
    const float v[3]{1.f, 2.f, 3.f};
    b.list(0, v);
    b.endRow();
  }
  auto t = b.finalize();
  QString error;
  auto c = parseCell(*t, 0, QStringLiteral("  "), error);
  REQUIRE(c);
  REQUIRE(c->floats.size() == 3);
  for(float f : c->floats)
    CHECK(nanBits(f));

  auto edited = withCell(*t, 1, 0, *c);
  REQUIRE(edited);
  CHECK(Playback::missing(*edited, 0, 1));
  CHECK(edited->columns[0].nonFinite == 3);
}

TEST_CASE("A missing number returned by value stays NaN under fast-math", "[dataset][fastmath]")
{
  // As the plot's mean of an empty list and the automation of a missing cell
  for(int r : {0, 1})
  {
    const auto mean = [](int count) -> float {
      if(count == 0)
        return missingNumber<float>();
      return float(cellOfRow(count)) / float(count);
    };
    const auto y = [](double v) -> double {
      if(!ossia::safe_isfinite(v))
        return missingNumber<double>();
      return v * 0.5;
    };
    CHECK(nanBits(mean(r)) == (r == 0));
    CHECK(ossia::safe_isnan(y(r == 0 ? double(missingNumber<float>()) : 2.)) == (r == 0));
  }
}

TEST_CASE("An int cell past what an int holds is the nearest int under fast-math", "[dataset][fastmath]")
{
  // Read from a table, as playback does: not constants the optimizer sees
  TableBuilder b{1};
  for(double v : {7., 2147483647., -2147483647., 1e10, -1e10})
  {
    b.number(0, v, true);
    b.endRow();
  }
  auto t = b.finalize();
  REQUIRE(t);
  const auto asInt = [&](int64_t row) {
    return numericValue(t->numeric(0, row), ossia::val_type::INT);
  };
  CHECK(asInt(0) == ossia::value{7});
  CHECK(asInt(1) == ossia::value{std::numeric_limits<int32_t>::max()});
  CHECK(asInt(2) == ossia::value{std::numeric_limits<int32_t>::min()});
  CHECK(asInt(3) == ossia::value{std::numeric_limits<int32_t>::max()});
  CHECK(asInt(4) == ossia::value{std::numeric_limits<int32_t>::min()});
}
