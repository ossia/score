// Failed comparisons of the (value, frame) lists show them
#define CATCH_CONFIG_ENABLE_PAIR_STRINGMAKER
#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <Dataset/Node.hpp>
#include <Dataset/Playback.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QTemporaryDir>

#include <algorithm>
#include <fstream>
#include <limits>

// Replaces operator new / delete in this test executable
#include "AllocCounter.hpp"

using namespace Dataset;
using namespace Dataset::Playback;
using Catch::Approx;

namespace
{
constexpr int64_t second = 1'000'000'000;
constexpr int64_t flicksPerSecond = 705'600'000;
constexpr int sampleRate = 48000;
constexpr int64_t flicksPerSample = flicksPerSecond / sampleRate; // 14700
constexpr int bufferSize = 512;

float nan_f()
{
  return std::numeric_limits<float>::quiet_NaN();
}

//! One float column "x", with a time column when times are given.
TablePtr scalarTable(std::span<const int64_t> times, std::span<const float> values)
{
  TableBuilder b{1};
  b.setName(0, "x");
  for(std::size_t i = 0; i < values.size(); i++)
  {
    if(!times.empty())
      b.time(times[i]);
    if(ossia::safe_isnan(values[i]))
      b.missing(0);
    else
      b.number(0, values[i], false);
    b.endRow();
  }
  return b.finalize();
}

//! Rows spaced by 1 / rate, value = row index.
TablePtr rateTable(int rows, double rate)
{
  TableBuilder b{1};
  b.setName(0, "x");
  b.setRate(rate);
  for(int i = 0; i < rows; i++)
  {
    b.number(0, i + 0.5, false);
    b.endRow();
  }
  return b.finalize();
}

struct Fixture
{
  ossia::execution_state st;
  Fixture()
  {
    st.sampleRate = sampleRate;
    st.bufferSize = bufferSize;
    st.modelToSamplesRatio = double(sampleRate) / flicksPerSecond;
    st.samplesToModelRatio = double(flicksPerSecond) / sampleRate;
  }

  static ossia::token_request tick(
      int64_t prevSample, int64_t dateSample,
      int64_t parentFlicks = 100 * flicksPerSecond)
  {
    return {
        ossia::time_value{prevSample * flicksPerSample},
        ossia::time_value{dateSample * flicksPerSample},
        ossia::time_value{parentFlicks},
        ossia::time_value{0},
        1.,
        ossia::time_signature{4, 4},
        120.};
  }

  //! One buffer, as the graph runs it: begin_execution, then the request.
  void run(dataset_node& n, const ossia::token_request& t)
  {
    for(auto* o : n.root_outputs())
      o->target<ossia::value_port>()->clear();
    static_cast<ossia::graph_node&>(n).begin_execution();
    static_cast<ossia::graph_node&>(n).run(t, ossia::exec_state_facade{&st});
  }

  static const auto& out(dataset_node& n, int i)
  {
    return n.root_outputs()[i]->target<ossia::value_port>()->get_data();
  }
};

std::shared_ptr<dataset_node> makeNode(
    TablePtr t, Timing timing, NodeParams p = {}, std::vector<NodeOutput> outs = {},
    float speed = 1.f, bool loop = false)
{
  if(outs.empty())
    for(int c = 0; c < std::ssize(t->columns); c++)
      outs.push_back({NodeOutput::Column, c});
  return std::make_shared<dataset_node>(
      std::move(t), outs, timing, RowRange{}, p, speed, loop, bufferSize);
}
}

TEST_CASE(
    "Dataset timing: FollowsParent stretches the data over the parent",
    "[dataset][playback]")
{
  const int64_t times[]{0, 1 * second, 2 * second, 4 * second};
  const float values[]{0, 1, 2, 3};
  auto t = scalarTable(times, values);

  const Span s = computeSpan(*t, {});
  CHECK(s.first == 0);
  CHECK(s.last == 3);
  CHECK(s.dataNs == 4 * second);
  // Intervals 1, 1, 2 s: the last row is held for the median, 1 s
  CHECK(s.loopNs == 5 * second);

  // Over 10 s of parent: 2.5 times slower
  const double k = followsParentFlicksPerNs(s, 10 * flicksPerSecond);
  CHECK(toFlicks(double(rowTime(*t, s, 2)), k) == 5 * flicksPerSecond);
  CHECK(toFlicks(double(rowTime(*t, s, 3)), k) == 10 * flicksPerSecond);
  CHECK(toData(5 * flicksPerSecond, k) == Approx(2. * second));

  // No parent duration: the rows play at their own time
  const double own = followsParentFlicksPerNs(s, 0);
  CHECK(toFlicks(double(rowTime(*t, s, 1)), own) == flicksPerSecond);

  // A range: its first row is the origin
  const Span r = computeSpan(*t, {1, 2});
  CHECK(r.first == 1);
  CHECK(r.last == 2);
  CHECK(rowTime(*t, r, 1) == 0);
  CHECK(r.dataNs == 1 * second);
  CHECK(r.loopNs == 2 * second);
  CHECK(
      toFlicks(
          double(rowTime(*t, r, 2)), followsParentFlicksPerNs(r, 3 * flicksPerSecond))
      == 3 * flicksPerSecond);

  // Out of the table: clamped
  const Span c = computeSpan(*t, {2, 99});
  CHECK(c.first == 2);
  CHECK(c.last == 3);
  CHECK(computeSpan(*t, {3, 1}).empty());
}

TEST_CASE(
    "Dataset timing: Internal plays at speed, loops over the span",
    "[dataset][playback]")
{
  const int64_t times[]{0, 1 * second, 2 * second, 4 * second};
  const float values[]{0, 1, 2, 3};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});

  CHECK(toFlicks(2. * second, internalFlicksPerNs(1.)) == 2 * flicksPerSecond);
  CHECK(toFlicks(2. * second, internalFlicksPerNs(2.)) == 1 * flicksPerSecond);
  CHECK(toFlicks(2. * second, internalFlicksPerNs(0.5)) == 4 * flicksPerSecond);
  CHECK(internalFlicksPerNs(0.) == 0.);

  CHECK(wrap(5.5 * second, s.loopNs) == Approx(0.5 * second));
  CHECK(wrap(4.5 * second, s.loopNs) == Approx(4.5 * second));
  CHECK(wrap(-1. * second, s.loopNs) == Approx(4. * second));

  // Rate-based: rows 1 / rate apart, the last one held for one period
  auto r = rateTable(4, 10.);
  const Span rs = computeSpan(*r, {});
  CHECK(rowTime(*r, rs, 3) == 300'000'000);
  CHECK(rs.dataNs == 300'000'000);
  CHECK(rs.loopNs == 400'000'000);
  const Span rr = computeSpan(*r, {2, -1});
  CHECK(rowTime(*r, rr, 3) == 100'000'000);

  CHECK(lowerBound(*t, s, 1. * second) == 1);
  CHECK(lowerBound(*t, s, 1.5 * second) == 2);
  CHECK(lowerBound(*t, s, 5. * second) == 4);
  CHECK(upperBound(*t, s, 1. * second) == 2);
  CHECK(rowAt(*t, s, 3.9 * second) == 2);
  CHECK(rowAt(*t, s, -1.) == -1);
}

TEST_CASE(
    "Dataset timing: a span int64 nanoseconds cannot hold plays nothing",
    "[dataset][playback]")
{
  // Each time is a valid date; their distance, or a loop of them, is not
  // an int64 of nanoseconds
  const auto playable = [](const Span& s) {
    return s.empty() || (s.dataNs >= 0 && s.loopNs > s.dataNs);
  };
  const float values[]{0, 1, 2};

  const int64_t apart[]{0, 5'000'000'000'000'000'000};
  const Span a = computeSpan(*scalarTable(apart, std::span{values}.first(2)), {});
  CHECK(playable(a));
  CHECK(a.empty());

  const int64_t across[]{-5'000'000'000'000'000'000, 0, 5'000'000'000'000'000'000};
  const Span b = computeSpan(*scalarTable(across, values), {});
  CHECK(playable(b));
  CHECK(b.empty());
  // Its last two rows alone are 5e18 ns apart: a loop of 1e19 ns, too long
  CHECK(computeSpan(*scalarTable(across, values), {1, 2}).empty());

  // One row every 31 710 years
  auto slow = rateTable(3, 1e-12);
  const Span c = computeSpan(*slow, {});
  CHECK(playable(c));
  CHECK(c.empty());

  // Long, but within: played
  const int64_t long_[]{0, 1'000'000'000'000'000'000, 2'000'000'000'000'000'000};
  const Span d = computeSpan(*scalarTable(long_, values), {});
  CHECK(!d.empty());
  CHECK(d.dataNs == 2'000'000'000'000'000'000);
  CHECK(d.loopNs == 3'000'000'000'000'000'000);
}

TEST_CASE("Dataset interpolation values", "[dataset][playback]")
{
  CHECK(lerp(2.f, 6.f, 0.25f) == 3.f);

  const int64_t times[]{0, 1 * second, 2 * second, 3 * second};
  const float values[]{0, 1, 4, 9};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});
  float out[1]{};
  auto at = [&](double ns, Interpolation i) {
    out[0] = -1000.f;
    REQUIRE(sample(*t, s, 0, ns, i, MissingPolicy::Hold, out));
    return out[0];
  };

  CHECK(at(1.5 * second, Interpolation::Step) == 1.f);
  CHECK(at(1.5 * second, Interpolation::Linear) == 2.5f);
  // Slopes 1, 3, 5: tangents 1.5 at row 1 and 3.75 at row 2 (harmonic means)
  // 0.5·1 + 0.125·1.5 + 0.5·4 − 0.125·3.75
  CHECK(at(1.5 * second, Interpolation::Cubic) == 2.21875f);
  CHECK(at(1.25 * second, Interpolation::Linear) == 1.75f);
  // At the first row the tangent is the slope of the first segment, 1:
  // 0.125·1 + 0.5·1 − 0.125·1.5
  CHECK(at(0.5 * second, Interpolation::Cubic) == 0.4375f);
  // On a row: its value
  CHECK(at(1. * second, Interpolation::Cubic) == 1.f);
  CHECK(at(2. * second, Interpolation::Cubic) == 4.f);
  // Past the last row: the last row
  CHECK(at(5. * second, Interpolation::Linear) == 9.f);
  CHECK(!sample(*t, s, 0, -1., Interpolation::Linear, MissingPolicy::Hold, out));
}

TEST_CASE("Dataset cubic interpolation follows the row times", "[dataset][playback]")
{
  // Rows 1 s, 2 s and 1 s apart: slopes 2, 0.5 and 4 per second
  const int64_t times[]{0, 1 * second, 3 * second, 4 * second};
  const float values[]{0, 2, 3, 7};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});
  float out[1]{};
  auto at = [&](double ns) {
    out[0] = -1000.f;
    REQUIRE(sample(*t, s, 0, ns, Interpolation::Cubic, MissingPolicy::Hold, out));
    return out[0];
  };

  // Tangents, harmonic means weighted by the intervals:
  // row 1: 9 / (5/2 + 4/0.5) = 6/7, row 2: 9 / (4/0.5 + 5/4) = 36/37
  // At 2 s, u = 0.5 over 2 s: 0.5·2 + 0.125·2·6/7 + 0.5·3 − 0.125·2·36/37
  CHECK(at(2. * second) == Approx(2.5 + (6. / 7. - 36. / 37.) / 4.).epsilon(1e-6));
  // At 1.5 s, u = 0.25: 0.84375·2 + 0.140625·2·6/7 + 0.15625·3 − 0.046875·2·36/37
  CHECK(
      at(1.5 * second)
      == Approx(1.6875 + 0.28125 * 6. / 7. + 0.46875 - 0.09375 * 36. / 37.)
             .epsilon(1e-6));
  // The rows themselves
  CHECK(at(1. * second) == 2.f);
  CHECK(at(3. * second) == 3.f);
  CHECK(at(4. * second) == 7.f);

  // The same rows with their times scaled play the same curve, scaled
  const int64_t slow[]{0, 10 * second, 30 * second, 40 * second};
  auto t10 = scalarTable(slow, values);
  const Span s10 = computeSpan(*t10, {});
  for(double x : {0.3, 1.5, 2., 2.7, 3.6})
  {
    REQUIRE(sample(*t10, s10, 0, 10. * x * second, Interpolation::Cubic,
                   MissingPolicy::Hold, out));
    const float slowValue = out[0];
    CHECK(slowValue == Approx(at(x * second)).epsilon(1e-5));
  }
}

TEST_CASE("Dataset cubic interpolation does not overshoot", "[dataset][playback]")
{
  // A step, and a plateau between rows far apart and close together
  const int64_t times[]{0, 1 * second, 2 * second, 2'100'000'000, 5 * second, 6 * second};
  const float values[]{0, 0, 0, 1, 1, 1};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});
  float out[1]{};
  float prev = 0.f;
  for(int64_t ns = 0; ns <= 6 * second; ns += 10'000'000)
  {
    REQUIRE(sample(*t, s, 0, double(ns), Interpolation::Cubic, MissingPolicy::Hold, out));
    INFO(ns);
    CHECK(out[0] >= 0.f);
    CHECK(out[0] <= 1.f);
    CHECK(out[0] >= prev);
    prev = out[0];
  }

  // Monotone data stays monotone even with uneven spacing
  const int64_t ramp[]{0, 100'000'000, 3 * second, 3'050'000'000, 7 * second};
  const float rising[]{0, 5, 6, 20, 21};
  auto r = scalarTable(ramp, rising);
  const Span rs = computeSpan(*r, {});
  prev = 0.f;
  for(int64_t ns = 0; ns <= 7 * second; ns += 5'000'000)
  {
    REQUIRE(sample(*r, rs, 0, double(ns), Interpolation::Cubic, MissingPolicy::Hold, out));
    INFO(ns);
    CHECK(out[0] >= prev);
    CHECK(out[0] <= 21.f);
    prev = out[0];
  }
}

TEST_CASE("Dataset missing values policies", "[dataset][playback]")
{
  const int64_t times[]{0, 1 * second, 2 * second, 3 * second};
  const float values[]{0, nan_f(), 4, 6};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});
  REQUIRE(missing(*t, 0, 1));
  REQUIRE(!missing(*t, 0, 2));

  float out[1]{};
  auto cellOf = [&](int64_t row, MissingPolicy p) -> std::optional<float> {
    if(cell(*t, s, 0, row, p, out))
      return out[0];
    return std::nullopt;
  };
  CHECK(cellOf(1, MissingPolicy::Hold) == 0.f);
  CHECK(cellOf(1, MissingPolicy::Interpolate) == 2.f);
  CHECK(!cellOf(1, MissingPolicy::Skip));
  CHECK(!cellOf(1, MissingPolicy::Flag));
  CHECK(cellOf(2, MissingPolicy::Skip) == 4.f);

  auto sampleOf
      = [&](double ns, Interpolation i, MissingPolicy p) -> std::optional<float> {
    if(sample(*t, s, 0, ns, i, p, out))
      return out[0];
    return std::nullopt;
  };
  // In the missing row: hold the value before, or go from 0 at 0 s to 4 at 2 s
  CHECK(sampleOf(1.5 * second, Interpolation::Linear, MissingPolicy::Hold) == 0.f);
  CHECK(
      sampleOf(1.5 * second, Interpolation::Linear, MissingPolicy::Interpolate) == 3.f);
  CHECK(!sampleOf(1.5 * second, Interpolation::Linear, MissingPolicy::Skip));
  CHECK(!sampleOf(1.5 * second, Interpolation::Linear, MissingPolicy::Flag));
  // A step in the missing row takes its interpolated cell
  CHECK(sampleOf(1.5 * second, Interpolation::Step, MissingPolicy::Interpolate) == 2.f);
  // Before it, towards it: Hold steps, Interpolate goes to the next valid row
  CHECK(sampleOf(0.5 * second, Interpolation::Linear, MissingPolicy::Hold) == 0.f);
  CHECK(
      sampleOf(0.5 * second, Interpolation::Linear, MissingPolicy::Interpolate) == 1.f);

  CHECK(heldRow(*t, s, 0, 1, MissingPolicy::Hold) == 0);
  CHECK(heldRow(*t, s, 0, 1, MissingPolicy::Skip) == -1);
  CHECK(heldRow(*t, s, 0, 2, MissingPolicy::Skip) == 2);

  // Nothing valid before: nothing to hold
  const float none[]{nan_f(), nan_f(), 1};
  auto u = scalarTable(std::span{times}.first(3), none);
  const Span us = computeSpan(*u, {});
  CHECK(!cell(*u, us, 0, 1, MissingPolicy::Hold, out));
  CHECK(!cell(*u, us, 0, 1, MissingPolicy::Interpolate, out));
  CHECK(findValid(*u, us, 0, 0, +1) == 2);
  CHECK(findValid(*u, us, 0, 1, -1) == -1);
}

// A strip looks back from the rows of its cells left to right: what it finds
// with the rows it saved is what a look back of its own finds, also across
// gaps longer than maxMissingScan, at the first row, and going back.
TEST_CASE("Dataset missing values: a look back that saves its rows finds the same", "[dataset][playback]")
{
  constexpr int n = 3 * int(maxMissingScan);
  std::vector<int64_t> times(n);
  std::vector<float> values(n, nan_f());
  for(int i = 0; i < n; i++)
    times[i] = int64_t(i) * 1000;
  // Valid rows here and there, gaps short and longer than the scan
  for(int i : {0, 3, 4, 100, 5000, 5001, 9000})
    values[i] = float(i);
  auto t = scalarTable(times, values);
  for(auto range : {RowRange{}, RowRange{2, n - 10}})
  {
    const Span s = computeSpan(*t, range);
    Lookback lb;
    std::vector<int64_t> rows;
    for(int64_t r = s.first - 1; r <= s.last; r += 37)
      rows.push_back(r);
    // Again from the start: going back
    for(int64_t r = s.first; r <= s.last; r += 1013)
      rows.push_back(r);
    for(int64_t r : rows)
    {
      INFO("row " << r);
      CHECK(findValid(*t, s, 0, r, -1, maxMissingScan, &lb) == findValid(*t, s, 0, r, -1));
    }
  }
}

TEST_CASE("Dataset missing values: Interpolate crosses at most the maximum gap", "[dataset][playback]")
{
  // 0 at 0 s, three missing rows, 40 at 4 s
  const int64_t times[]{0, 1 * second, 2 * second, 3 * second, 4 * second, 5 * second};
  const float values[]{0, nan_f(), nan_f(), nan_f(), 40, nan_f()};
  auto t = scalarTable(times, values);
  const Span s = computeSpan(*t, {});
  float out[1]{};
  const auto cellOf = [&](int64_t row, int64_t gap) -> std::optional<float> {
    if(cell(*t, s, 0, row, MissingPolicy::Interpolate, out, gap))
      return out[0];
    return std::nullopt;
  };
  const auto sampleOf = [&](double ns, int64_t gap) -> std::optional<float> {
    if(sample(*t, s, 0, ns, Interpolation::Linear, MissingPolicy::Interpolate, out, gap))
      return out[0];
    return std::nullopt;
  };
  // Three missing rows: crossed from a gap of 3 on
  for(int64_t gap : {3, 4, 4096})
  {
    INFO("gap " << gap);
    CHECK(cellOf(1, gap) == 10.f);
    CHECK(cellOf(3, gap) == 30.f);
    CHECK(sampleOf(0.5 * second, gap) == 5.f);
    CHECK(sampleOf(2.5 * second, gap) == 25.f);
    CHECK(sampleOf(3.5 * second, gap) == 35.f);
  }
  // Below: the last value holds, as Hold does
  for(int64_t gap : {0, 1, 2})
  {
    INFO("gap " << gap);
    CHECK(cellOf(1, gap) == 0.f);
    CHECK(cellOf(3, gap) == 0.f);
    CHECK(sampleOf(0.5 * second, gap) == 0.f);
    CHECK(sampleOf(2.5 * second, gap) == 0.f);
    // In the last missing row, the next valid one just after: still held
    CHECK(sampleOf(3.5 * second, gap) == 0.f);
  }
  // Nothing valid after: holds whatever the gap
  CHECK(cellOf(5, 4096) == 40.f);
  CHECK(cellOf(5, 0) == 40.f);
  // A gap of one missing row, crossed by 1 but not 0
  const float one[]{0, nan_f(), 20, 30, 40, 50};
  auto u = scalarTable(times, one);
  const Span us = computeSpan(*u, {});
  CHECK(cell(*u, us, 0, 1, MissingPolicy::Interpolate, out, 1));
  CHECK(out[0] == 10.f);
  CHECK(cell(*u, us, 0, 1, MissingPolicy::Interpolate, out, 0));
  CHECK(out[0] == 0.f);
}

TEST_CASE("Dataset node: a row is written at its sample", "[dataset][playback][node]")
{
  Fixture f;
  // 488 samples at 48 kHz, to the nanosecond
  const int64_t row488 = 10'166'667;
  const int64_t times[]{0, row488, 1 * second};
  const float values[]{1, 2, 3};
  auto t = scalarTable(times, values);

  SECTION("Internal")
  {
    auto n = makeNode(t, Timing::Internal);
    f.run(*n, Fixture::tick(0, 512));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 2);
    CHECK(d[0].timestamp == 0);
    CHECK(d[0].value == ossia::value{1.f});
    CHECK(d[1].timestamp == 488);
    CHECK(d[1].value == ossia::value{2.f});
  }

  SECTION("FollowsParent, over its own duration; the last row on the end")
  {
    auto n = makeNode(t, Timing::FollowsParent);
    const int64_t parent = flicksPerSecond;
    f.run(*n, Fixture::tick(0, 512, parent));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 2);
    CHECK(d[1].timestamp == 488);

    // Through to the end, tick by tick; the last row comes in the last tick
    int64_t s = 512;
    int64_t seen = 0;
    while(s < 48000)
    {
      const int64_t e = std::min<int64_t>(s + 512, 48000);
      f.run(*n, Fixture::tick(s, e, parent));
      for(auto& v : Fixture::out(*n, 0))
      {
        seen++;
        CHECK(v.value == ossia::value{3.f});
        CHECK(e == 48000);
        CHECK(v.timestamp == 48000 - s - 1);
      }
      s = e;
    }
    CHECK(seen == 1);
    CHECK(n->searches() == 1);
  }

  SECTION("FollowsParent, stretched twice")
  {
    auto n = makeNode(t, Timing::FollowsParent);
    // Row 1 now at 976 samples: in the second tick, at 464
    f.run(*n, Fixture::tick(0, 512, 2 * flicksPerSecond));
    CHECK(Fixture::out(*n, 0).size() == 1);
    f.run(*n, Fixture::tick(512, 1024, 2 * flicksPerSecond));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 1);
    CHECK(d[0].timestamp == 976 - 512);
  }
}

TEST_CASE("Dataset node: dense rows, one per frame", "[dataset][playback][node]")
{
  Fixture f;
  // Two rows per sample frame
  auto t = rateTable(4096, 2. * sampleRate);

  SECTION("The last row of each frame")
  {
    auto n = makeNode(t, Timing::Internal);
    f.run(*n, Fixture::tick(0, 512));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 512);
    for(int i = 0; i < 512; i++)
    {
      CHECK(d[i].timestamp == i);
      CHECK(d[i].value == ossia::value{float(2 * i + 1) + 0.5f});
    }
  }

  SECTION("maxEventsPerTick: the last row of each quarter of the tick")
  {
    auto n = makeNode(t, Timing::Internal, NodeParams{.maxEventsPerTick = 4});
    f.run(*n, Fixture::tick(0, 512));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 4);
    for(int b = 0; b < 4; b++)
    {
      CHECK(d[b].timestamp == 128 * b + 127);
      CHECK(d[b].value == ossia::value{float(256 * b + 255) + 0.5f});
    }
  }
}

TEST_CASE(
    "Dataset node: sparse rows interpolated at the tick start",
    "[dataset][playback][node]")
{
  Fixture f;
  const int64_t times[]{0, 1 * second};
  const float values[]{0, 10};
  auto t = scalarTable(times, values);

  auto n = makeNode(
      t, Timing::Internal, NodeParams{.interpolation = Interpolation::Linear});
  f.run(*n, Fixture::tick(0, 512));
  REQUIRE(Fixture::out(*n, 0).size() == 1);
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{0.f});

  f.run(*n, Fixture::tick(512, 1024));
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() == 1);
  CHECK(d[0].timestamp == 0);
  CHECK(ossia::convert<float>(d[0].value) == Approx(10. * 512 / 48000));

  // Step: nothing between the rows
  auto s = makeNode(t, Timing::Internal);
  f.run(*s, Fixture::tick(0, 512));
  f.run(*s, Fixture::tick(512, 1024));
  CHECK(Fixture::out(*s, 0).empty());
}

TEST_CASE("Dataset node: a jump finds its rows again", "[dataset][playback][node]")
{
  Fixture f;
  std::vector<int64_t> times;
  std::vector<float> values;
  for(int i = 0; i < 1000; i++)
  {
    times.push_back(i * 1'000'000);
    values.push_back(i);
  }
  auto t = scalarTable(times, values);
  auto n = makeNode(t, Timing::Internal);

  f.run(*n, Fixture::tick(0, 512));
  CHECK(Fixture::out(*n, 0).size() == 11);
  CHECK(n->searches() == 1);
  f.run(*n, Fixture::tick(512, 1024));
  CHECK(n->searches() == 1);

  // To 500 ms
  f.run(*n, Fixture::tick(24000, 24512));
  CHECK(n->searches() == 2);
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() == 11);
  for(int i = 0; i <= 10; i++)
  {
    CHECK(d[i].value == ossia::value{float(500 + i)});
    CHECK(d[i].timestamp == i * 48);
  }
  {
    dataset_node::Shown shown;
    REQUIRE(n->shown.consume(shown));
    CHECK(shown.row == 510);
    // The rows of the tick, as one group
    CHECK(shown.groupFirst == 500);
    CHECK(shown.groupLast == 510);
  }

  // And on from there without searching
  f.run(*n, Fixture::tick(24512, 25024));
  CHECK(n->searches() == 2);
  REQUIRE(!Fixture::out(*n, 0).empty());
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{511.f});

  // A jump to between two rows gives the row playing there at once
  f.run(*n, Fixture::tick(24010, 24020));
  REQUIRE(Fixture::out(*n, 0).size() == 1);
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{500.f});
  CHECK(Fixture::out(*n, 0)[0].timestamp == 0);
}

TEST_CASE("Dataset node: loop and position", "[dataset][playback][node]")
{
  Fixture f;
  // 4 rows, 10 ms apart: one loop is 40 ms = 1920 samples
  const int64_t times[]{0, 10'000'000, 20'000'000, 30'000'000};
  const float values[]{0, 1, 2, 3};
  auto t = scalarTable(times, values);
  auto n = makeNode(t, Timing::Internal, {}, {}, 1.f, true);

  // [1536, 2048): row 3 at 1440 is past; the loop starts again at 1920
  f.run(*n, Fixture::tick(0, 1536));
  CHECK(n->repetition() == 0);
  f.run(*n, Fixture::tick(1536, 2048));
  // The repetition playing: the second
  CHECK(n->repetition() == 1);
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() == 1);
  CHECK(d[0].value == ossia::value{0.f});
  CHECK(d[0].timestamp == 1920 - 1536);

  // Speed 2 from 2048: row 1, 10 ms after the loop start at 1920, has
  // 128 samples at speed 1 behind it and comes 176 samples later
  n->set_speed(2.f);
  f.run(*n, Fixture::tick(2048, 2560));
  REQUIRE(Fixture::out(*n, 0).size() == 2);
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{1.f});
  CHECK(Fixture::out(*n, 0)[0].timestamp == 176);

  // Position 2/3 of the data: row 2, at once
  auto& pos = *n->position_in;
  pos.write_value(2.f / 3.f, 0);
  f.run(*n, Fixture::tick(2560, 2561));
  pos.clear();
  REQUIRE(!Fixture::out(*n, 0).empty());
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{2.f});
  CHECK(Fixture::out(*n, 0)[0].timestamp == 0);
  // In the repetition it was in
  CHECK(n->repetition() == 1);

  // A jump of the transport to 5 loops and 15 ms: the sixth repetition
  n->set_speed(1.f);
  f.run(*n, Fixture::tick(5 * 1920 + 720, 5 * 1920 + 721));
  CHECK(n->repetition() == 5);
  {
    dataset_node::Shown shown;
    REQUIRE(n->shown.consume(shown));
    CHECK(shown.row == 1);
  }
  // A tick across 3 loops of 40 ms
  f.run(*n, Fixture::tick(5 * 1920 + 721, 8 * 1920 + 721));
  CHECK(n->repetition() == 8);

  // Not looping: the data plays once, no repetition
  n->set_loop(false);
  f.run(*n, Fixture::tick(20 * 1920, 20 * 1920 + 1));
  CHECK(n->repetition() == 0);
}

namespace
{
//! Ticks as the audio engine makes them: `buffer` frames at `rate`, dated in
//! the flicks of those frames, the span of the buffer given.
struct Engine
{
  ossia::execution_state st;
  int64_t flicksPerFrame{};
  int buffer{};

  Engine(int rate, int buffer)
      : flicksPerFrame{flicksPerSecond / rate}
      , buffer{buffer}
  {
    st.sampleRate = rate;
    st.bufferSize = buffer;
    st.modelToSamplesRatio = double(rate) / flicksPerSecond;
    st.samplesToModelRatio = double(flicksPerSecond) / rate;
  }

  //! Runs the ticks of [from, from + count * buffer) and appends each value
  //! written on outlet 0 as (value, absolute frame).
  void play(
      dataset_node& n, int64_t from, int64_t count,
      std::vector<std::pair<float, int64_t>>& out, bool engineSpan = true)
  {
    for(int64_t i = 0; i < count; i++)
    {
      const int64_t a = from + i * buffer;
      ossia::token_request t{
          ossia::time_value{a * flicksPerFrame},
          ossia::time_value{(a + buffer) * flicksPerFrame},
          ossia::time_value{0},
          ossia::time_value{0},
          1.,
          ossia::time_signature{4, 4},
          120.};
      if(engineSpan)
      {
        t.start_sample = 0;
        t.length_sample = buffer;
      }
      for(auto* o : n.root_outputs())
        o->target<ossia::value_port>()->clear();
      static_cast<ossia::graph_node&>(n).begin_execution();
      static_cast<ossia::graph_node&>(n).run(t, ossia::exec_state_facade{&st});
      for(auto& v : Fixture::out(n, 0))
        out.emplace_back(ossia::convert<float>(v.value), a + v.timestamp);
    }
  }
};

//! Rows 1 ms apart, value = row.
TablePtr millisecondRows(int rows)
{
  std::vector<int64_t> times(rows);
  std::vector<float> values(rows);
  for(int i = 0; i < rows; i++)
  {
    times[i] = int64_t(i) * 1'000'000;
    values[i] = float(i);
  }
  return scalarTable(times, values);
}

//! Every row of `played` at `frame(k)`, k from its first row on, none missing.
void checkFrames(
    const std::vector<std::pair<float, int64_t>>& played, int64_t firstRow,
    int64_t rows, auto frame)
{
  REQUIRE(std::ssize(played) == rows);
  int64_t wrong = 0;
  for(int64_t k = 0; k < rows; k++)
  {
    const auto [v, f] = played[k];
    if(int64_t(v) != firstRow + k || f != frame(firstRow + k))
    {
      if(wrong++ < 5)
        UNSCOPED_INFO(
            "row " << (firstRow + k) << ": got row " << v << " at " << f
                   << ", expected at " << frame(firstRow + k));
    }
  }
  CHECK(wrong == 0);
}
}

TEST_CASE(
    "Dataset node: Internal timing puts every row at its sample, without drift",
    "[dataset][playback][node]")
{
  // 1 ms rows: row k is due at k ms. The frame is the one whose span holds
  // that instant: floor(k ms · rate · speed⁻¹).
  constexpr int rows = 30000;
  auto t = millisecondRows(rows);
  std::vector<std::pair<float, int64_t>> played;
  played.reserve(rows);

  SECTION("48 kHz, 512 frames: row k at k · 48, row 128 on the tick at 6144")
  {
    for(bool engineSpan : {true, false})
    {
      Engine e{48000, 512};
      auto n = makeNode(t, Timing::Internal);
      played.clear();
      // 2800 ticks: 29.87 s
      e.play(*n, 0, 2800, played, engineSpan);
      checkFrames(played, 0, 29867, [](int64_t k) { return k * 48; });
      REQUIRE(played.size() > 128);
      CHECK(played[128].second == 6144);
    }
  }

  SECTION("44.1 kHz: 1 ms is 44.1 frames, row k at floor(k · 44.1)")
  {
    Engine e{44100, 512};
    auto n = makeNode(t, Timing::Internal);
    e.play(*n, 0, 2500, played);
    // 2500 · 512 frames = 29.025 s
    checkFrames(played, 0, 29025, [](int64_t k) { return k * 441 / 10; });
  }

  SECTION("Speed 2: row k at k · 24")
  {
    Engine e{48000, 512};
    auto n = makeNode(t, Timing::Internal, {}, {}, 2.f);
    e.play(*n, 0, 1400, played);
    checkFrames(played, 0, 29867, [](int64_t k) { return k * 24; });
  }

  SECTION("Speed 0.5: row k at k · 96")
  {
    Engine e{48000, 512};
    auto n = makeNode(t, Timing::Internal, {}, {}, 0.5f);
    e.play(*n, 0, 5600, played);
    checkFrames(played, 0, 29867, [](int64_t k) { return k * 96; });
  }

  SECTION("A jump of the transport: from there on, each row at its sample")
  {
    Engine e{48000, 512};
    auto n = makeNode(t, Timing::Internal);
    e.play(*n, 0, 10, played);
    // To 3.1 s and 123 frames, between two rows
    played.clear();
    const int64_t at = 148923;
    e.play(*n, at, 2000, played);
    // 3102.56 ms: row 3102 there, at once; row 3103 is the first one due
    REQUIRE(!played.empty());
    CHECK(played.front() == std::pair<float, int64_t>{3102.f, at});
    played.erase(played.begin());
    const int64_t firstRow = 3103;
    checkFrames(
        played, firstRow, (at + 2000 * 512 - 1) / 48 - firstRow + 1,
        [](int64_t k) { return k * 48; });
  }
}

TEST_CASE(
    "Dataset node: an Internal loop starts again on its sample, loop after loop",
    "[dataset][playback][node]")
{
  // 1000 rows 1 ms apart: a loop of 1 s
  auto t = millisecondRows(1000);
  std::vector<std::pair<float, int64_t>> played;
  played.reserve(40000);

  SECTION("48 kHz: 48000 frames, 93.75 ticks per loop")
  {
    Engine e{48000, 512};
    auto n = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
    e.play(*n, 0, 3000, played);
    // 3000 · 512 = 32 loops
    const int64_t count = 32000;
    REQUIRE(std::ssize(played) == count);
    int64_t wrong = 0;
    for(int64_t k = 0; k < count; k++)
      if(played[k] != std::pair<float, int64_t>{float(k % 1000), k * 48})
        wrong++;
    CHECK(wrong == 0);
    CHECK(n->repetition() == 31);
  }

  SECTION("44.1 kHz at speed 2: a loop is 22050 frames")
  {
    Engine e{44100, 512};
    auto n = makeNode(t, Timing::Internal, {}, {}, 2.f, true);
    e.play(*n, 0, 3000, played);
    // 1 536 000 frames: 69.66 loops
    const int64_t count = (int64_t{3000} * 512 - 1) * 2000 / 44100 + 1;
    REQUIRE(std::ssize(played) == count);
    int64_t wrong = 0;
    for(int64_t k = 0; k < count; k++)
      if(played[k] != std::pair<float, int64_t>{float(k % 1000), k * 441 / 20})
        wrong++;
    CHECK(wrong == 0);
  }

  SECTION("A jump into the 7th loop: on the loop's grid from there on")
  {
    Engine e{48000, 512};
    auto n = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
    e.play(*n, 0, 4, played);
    played.clear();
    const int64_t at = 6 * 48000 + 4321;
    e.play(*n, at, 500, played);
    // 90.02 ms into the loop: row 90 there, at once; row 91 is the first one
    // due in the tick
    REQUIRE(!played.empty());
    CHECK(played.front() == std::pair<float, int64_t>{90.f, at});
    played.erase(played.begin());
    int64_t wrong = 0;
    for(std::size_t i = 0; i < played.size(); i++)
    {
      const int64_t k = 6 * 1000 + 91 + int64_t(i);
      if(played[i] != std::pair<float, int64_t>{float(k % 1000), k * 48})
        wrong++;
    }
    CHECK(wrong == 0);
    CHECK(std::ssize(played) == (at + 500 * 512 - 1) / 48 - (6 * 1000 + 91) + 1);
  }
}

TEST_CASE("Dataset node: values keep their type", "[dataset][playback][node]")
{
  Fixture f;
  TableBuilder b{4};
  b.setName(0, "pos");
  b.setName(1, "meta");
  b.setName(2, "count");
  b.setName(3, "spectrum");
  ossia::value_map_type m;
  m.emplace_back("name", std::string("first"));
  m.emplace_back("nested", std::vector<ossia::value>{1.5f, std::string("x")});
  for(int r = 0; r < 2; r++)
  {
    b.time(r * 5'000'000);
    const float p[3]{1.f + r, 2.f, 3.f};
    b.list(0, p);
    if(r == 0)
      b.value(1, m);
    else
      b.missing(1);
    b.number(2, 7 + r, true);
    std::vector<float> l(r + 1, 0.25f);
    b.list(3, l);
    b.endRow();
  }
  auto t = b.finalize();
  REQUIRE(t->columns[0].type == ossia::val_type::VEC3F);
  REQUIRE(t->columns[1].storage == Storage::Generic);
  REQUIRE(t->columns[2].type == ossia::val_type::INT);
  REQUIRE(t->columns[3].storage == Storage::Ragged);

  std::vector<NodeOutput> outs{{NodeOutput::Column, 0}, {NodeOutput::Column, 1},
                               {NodeOutput::Column, 2}, {NodeOutput::Column, 3},
                               {NodeOutput::Row, -1},   {NodeOutput::Flags, -1}};

  auto n = makeNode(
      t, Timing::Internal,
      NodeParams{.missing = MissingPolicy::Flag, .rowOutput = RowOutput::Map}, outs);
  f.run(*n, Fixture::tick(0, 480));

  const auto& vec = Fixture::out(*n, 0);
  REQUIRE(vec.size() == 2);
  REQUIRE(vec[0].value.get_type() == ossia::val_type::VEC3F);
  CHECK(vec[0].value == ossia::value{ossia::vec3f{1.f, 2.f, 3.f}});
  CHECK(vec[1].value == ossia::value{ossia::vec3f{2.f, 2.f, 3.f}});
  CHECK(vec[1].timestamp == 240);

  // The map as it was stored; the missing cell is not played but flagged
  const auto& meta = Fixture::out(*n, 1);
  REQUIRE(meta.size() == 1);
  CHECK(meta[0].value.get_type() == ossia::val_type::MAP);
  CHECK(meta[0].value == ossia::value{m});

  const auto& count = Fixture::out(*n, 2);
  REQUIRE(count.size() == 2);
  CHECK(count[0].value == ossia::value{7});

  const auto& spectrum = Fixture::out(*n, 3);
  REQUIRE(spectrum.size() == 2);
  CHECK(spectrum[1].value == ossia::value{std::vector<ossia::value>{0.25f, 0.25f}});

  const auto& row = Fixture::out(*n, 4);
  REQUIRE(row.size() == 2);
  const auto* rm = row[0].value.target<ossia::value_map_type>();
  REQUIRE(rm);
  REQUIRE(rm->size() == 4);
  CHECK(rm->at(0).first == "pos");
  CHECK(rm->at(2).second == ossia::value{7});

  const auto& flags = Fixture::out(*n, 5);
  REQUIRE(flags.size() == 1);
  CHECK(flags[0].timestamp == 240);
  CHECK(flags[0].value == ossia::value{std::vector<ossia::value>{std::string("meta")}});
}

// Rows at 10 per second, a range of one row: it lasts 100 ms, and loops at
// that pace, not once a second.
TEST_CASE("Dataset node: a range of one row at a rate loops at its row's interval", "[dataset][playback][node]")
{
  TableBuilder b{1};
  b.setRate(10.);
  for(int r = 0; r < 8; r++)
  {
    b.number(0, r, false);
    b.endRow();
  }
  const auto t = b.finalize();
  const Span s = computeSpan(*t, {3, 3});
  CHECK(s.loopNs == 100'000'000);
  CHECK(computeSpan(*t, {}).loopNs == 800'000'000);

  auto n = std::make_shared<dataset_node>(
      t, std::vector<NodeOutput>{{NodeOutput::Column, 0}}, Timing::Internal, RowRange{3, 3},
      NodeParams{}, 1.f, true, bufferSize);
  Fixture f;
  std::vector<int64_t> frames;
  for(int64_t smp = 0; smp < sampleRate * 3 / 10 + bufferSize; smp += bufferSize)
  {
    f.run(*n, Fixture::tick(smp, smp + bufferSize));
    for(const auto& v : Fixture::out(*n, 0))
    {
      CHECK(ossia::convert<float>(v.value) == 3.f);
      frames.push_back(smp + v.timestamp);
    }
  }
  REQUIRE(frames.size() >= 3);
  for(std::size_t k = 1; k < frames.size(); k++)
    CHECK(frames[k] - frames[k - 1] == sampleRate / 10);
}

TEST_CASE("Dataset Internal clock: exact at speed 1, bounded far away", "[dataset][playback]")
{
  CHECK(InternalClock::floorDiv(-1, 625) == -1);
  CHECK(InternalClock::floorDiv(-625, 625) == -1);
  CHECK(InternalClock::floorMod(-1, 441) == 440);

  InternalClock c;
  c.reset(0, 0, 1.);
  // 1 ns = 0.7056 flick: 625 ns is 441 flicks exactly
  CHECK(c.dueFlick(625) == 441);
  CHECK(c.dueFlick(1) == 1);
  CHECK(c.dataAt(441) == 625.);

  // A speed change on a date between two nanoseconds: kept to 1/441 ns, so
  // that the next rows are still due on their flick
  c.reanchorAtDate(1, 2.);
  CHECK(c.ns == 1);
  CHECK(c.nsFrac == 184); // 625 / 441 ns = 1 + 184 / 441
  // 1000 ns at speed 1 then 2: (1000 - 625 / 441) · 0.7056 / 2 flicks after 1
  CHECK(c.dueFlick(1000) == 1 + 352);

  // 100 years of data: past the exact range, in double, within a frame
  c.reset(0, 0, 1.);
  const int64_t century = int64_t(100) * 365 * 86400 * 1'000'000'000;
  const int64_t a = c.dueFlick(century);
  CHECK(a == Approx(double(century) * 0.7056).epsilon(1e-12));
  CHECK(c.dueFlick(century + 1'000'000) > a);
  CHECK(c.dueFlick(century + 1'000'000) - a == Approx(705600).margin(flicksPerSample / 2));

  // Stopped: nothing is ever due
  c.reset(0, 0, 0.);
  CHECK(c.dueFlick(1) > int64_t(1) << 50);
  CHECK(c.dataAt(1'000'000) == 0.);
}

TEST_CASE(
    "Dataset node: sample indices play at index / rate, on their sample",
    "[dataset][playback][node]")
{
  // Indices at 10 Hz with holes: index 13 is at 1.3 s, sample 62400 at 48 kHz
  Recipe r;
  r.timeColumn = 0;
  r.timeUnit = TimeUnit::SampleIndex;
  r.rate = 10.;
  Progress progress;
  QString err;
  auto t = CSVReader::readData(
      "idx,x\n0,0\n1,1\n2,2\n3,3\n13,13\n14,14\n18,18\n19,19\n20,20\n22,22\n", r,
      progress, err);
  INFO(err.toStdString());
  REQUIRE(t);

  Fixture f;
  auto n = makeNode(t, Timing::Internal);
  std::vector<std::pair<int64_t, float>> played;
  for(int64_t s = 0; s < 48000 * 3; s += bufferSize)
  {
    f.run(*n, Fixture::tick(s, s + bufferSize));
    for(auto& v : Fixture::out(*n, 0))
      played.emplace_back(s + v.timestamp, ossia::convert<float>(v.value));
  }

  const std::vector<std::pair<int64_t, float>> expected{
      {0, 0.f},      {4800, 1.f},   {9600, 2.f},   {14400, 3.f},  {62400, 13.f},
      {67200, 14.f}, {86400, 18.f}, {91200, 19.f}, {96000, 20.f}, {105600, 22.f}};
  CHECK(played == expected);
}

TEST_CASE("Dataset node: the rows of a tick are reported as one group", "[dataset][playback][node]")
{
  // 1 ms apart: about 10.7 rows per tick of 512 samples at 48 kHz
  Fixture f;
  std::vector<int64_t> times;
  std::vector<float> values;
  for(int i = 0; i < 1000; i++)
  {
    times.push_back(i * 1'000'000);
    values.push_back(i);
  }
  auto n = makeNode(scalarTable(times, values), Timing::Internal);
  f.run(*n, Fixture::tick(0, 512));
  f.run(*n, Fixture::tick(512, 1024));
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() >= 10);
  dataset_node::Shown s;
  REQUIRE(n->shown.consume(s));
  CHECK(s.groupFirst == ossia::convert<int>(d.front().value));
  CHECK(s.groupLast == ossia::convert<int>(d.back().value));
  CHECK(s.row == s.groupLast);
  // Nothing new before the next tick
  CHECK(!n->shown.consume(s));

  // A tick shorter than a row interval plays none: the group stays
  f.run(*n, Fixture::tick(1024, 1030));
  if(Fixture::out(*n, 0).empty())
  {
    dataset_node::Shown t;
    REQUIRE(n->shown.consume(t));
    CHECK(t.groupFirst == s.groupFirst);
    CHECK(t.groupLast == s.groupLast);
  }

  // A jump forgets it
  f.run(*n, Fixture::tick(24000, 24000));
  REQUIRE(n->shown.consume(s));
  CHECK(s.groupFirst == -1);
  CHECK(s.row == 500);
}

TEST_CASE(
    "Dataset node: played backwards, no rows are shown as played",
    "[dataset][playback][node]")
{
  // 1 ms apart over 1 s: both timings play a row per millisecond
  Fixture f;
  std::vector<int64_t> times;
  std::vector<float> values;
  for(int i = 0; i <= 1000; i++)
  {
    times.push_back(i * 1'000'000);
    values.push_back(i);
  }
  for(auto timing : {Timing::Internal, Timing::FollowsParent})
  {
    INFO("timing " << int(timing));
    auto n = makeNode(scalarTable(times, values), timing);
    const int64_t parent = flicksPerSecond;
    for(int64_t s = 0; s < 4800; s += 480)
      f.run(*n, Fixture::tick(s, s + 480, parent));
    dataset_node::Shown fwd;
    REQUIRE(n->shown.consume(fwd));
    REQUIRE(fwd.groupFirst >= 0);
    REQUIRE(fwd.row >= 99);
    REQUIRE(fwd.row <= 100);

    // The box going backwards: each tick ends earlier than it started
    int64_t prev = 4800;
    for(int64_t date : {4320, 3840, 3360})
    {
      f.run(*n, Fixture::tick(prev, date, parent));
      prev = date;
      dataset_node::Shown bwd;
      REQUIRE(n->shown.consume(bwd));
      CHECK(bwd.row == date / 48);
      // The rows of the last forward tick are behind the playhead now
      CHECK(bwd.groupFirst == -1);
      CHECK(bwd.groupLast == -1);
    }

    // Forwards again: the rows of each tick
    f.run(*n, Fixture::tick(3360, 3840, parent));
    dataset_node::Shown again;
    REQUIRE(n->shown.consume(again));
    CHECK(again.groupFirst >= 70);
    CHECK(again.groupFirst <= 71);
    CHECK(again.groupLast >= 79);
    CHECK(again.groupLast <= again.row);
    CHECK(again.row == 80);
  }
}

TEST_CASE(
    "Dataset node: the Time and Index outlets at the sample of their row",
    "[dataset][playback][node]")
{
  Fixture f;
  // Row 1 at 488 samples of 48 kHz, to the nanosecond
  const int64_t row488 = 10'166'667;
  const std::vector<NodeOutput> outs{
      {NodeOutput::Column, 0}, {NodeOutput::Time, -1}, {NodeOutput::RowIndex, -1}};

  SECTION("durations, in milliseconds")
  {
    const int64_t times[]{0, row488, 1 * second};
    const float values[]{1, 2, 3};
    auto n = makeNode(scalarTable(times, values), Timing::Internal, {}, outs);
    f.run(*n, Fixture::tick(0, 512));
    const auto& time = Fixture::out(*n, 1);
    const auto& index = Fixture::out(*n, 2);
    REQUIRE(time.size() == 2);
    REQUIRE(index.size() == 2);
    CHECK(time[0].timestamp == 0);
    CHECK(time[0].value == ossia::value{0.f});
    CHECK(time[1].timestamp == 488);
    REQUIRE(time[1].value.get_type() == ossia::val_type::FLOAT);
    CHECK(time[1].value.get<float>() == Approx(10.166667f));
    CHECK(index[0].timestamp == 0);
    CHECK(index[0].value == ossia::value{0});
    CHECK(index[1].timestamp == 488);
    CHECK(index[1].value == ossia::value{1});

    // The last row, much later; in seconds
    n->set_params(NodeParams{.timeOutput = TimeOutput::Seconds});
    int64_t s = 512;
    while(s < 48000)
    {
      f.run(*n, Fixture::tick(s, s + 512));
      CHECK(Fixture::out(*n, 1).empty() == (s + 512 <= 48000));
      s += 512;
    }
    const auto& last = Fixture::out(*n, 1);
    REQUIRE(last.size() == 1);
    CHECK(last[0].timestamp == 48000 - (s - 512));
    CHECK(last[0].value == ossia::value{1.f});
    REQUIRE(Fixture::out(*n, 2).size() == 1);
    CHECK(Fixture::out(*n, 2)[0].value == ossia::value{2});
  }

  SECTION("dates: from the first row")
  {
    const int64_t epoch = 1'700'000'000'000'000'000;
    const int64_t times[]{epoch, epoch + row488};
    const float values[]{1, 2};
    auto n = makeNode(
        scalarTable(times, values), Timing::Internal,
        NodeParams{.timeFromFirstRow = true}, outs);
    f.run(*n, Fixture::tick(0, 512));
    const auto& time = Fixture::out(*n, 1);
    REQUIRE(time.size() == 2);
    CHECK(time[0].value == ossia::value{0.f});
    CHECK(time[1].timestamp == 488);
    CHECK(time[1].value.get<float>() == Approx(10.166667f));
  }

  SECTION("dates far apart: from the first row, without wrapping")
  {
    const int64_t times[]{-5'000'000'000'000'000'000, 5'000'000'000'000'000'000,
                          5'000'000'000'010'166'667};
    const float values[]{0, 1, 2};
    auto n = std::make_shared<dataset_node>(
        scalarTable(times, values), outs, Timing::Internal, RowRange{1, -1},
        NodeParams{.timeFromFirstRow = true}, 1.f, false, bufferSize);
    f.run(*n, Fixture::tick(0, 512));
    const auto& time = Fixture::out(*n, 1);
    REQUIRE(time.size() == 2);
    // 1e19 ns: 1e13 ms
    CHECK(time[0].value.get<float>() == Approx(1e13f));
    CHECK(time[1].timestamp == 488);
    CHECK(time[1].value.get<float>() == Approx(1e13f));
  }

  SECTION("no time column: the rows at their rate")
  {
    // 100 rows per second: row 1 at 480 samples
    auto n = makeNode(rateTable(4, 100.), Timing::Internal, {}, outs);
    f.run(*n, Fixture::tick(0, 512));
    const auto& time = Fixture::out(*n, 1);
    REQUIRE(time.size() == 2);
    CHECK(time[1].timestamp == 480);
    CHECK(time[1].value.get<float>() == Approx(10.f));
    CHECK(Fixture::out(*n, 2)[1].value == ossia::value{1});
  }

  SECTION("a jump: the row there, at the start of the tick; skipped cells still count")
  {
    const int64_t times[]{0, row488, 1 * second};
    const float values[]{1, nan_f(), 3};
    auto n = makeNode(
        scalarTable(times, values), Timing::Internal,
        NodeParams{.missing = MissingPolicy::Skip}, outs);
    f.run(*n, Fixture::tick(0, 512));
    // Row 1 is missing: its column is skipped, not its time or index
    CHECK(Fixture::out(*n, 0).size() == 1);
    REQUIRE(Fixture::out(*n, 1).size() == 2);
    REQUIRE(Fixture::out(*n, 2).size() == 2);
    CHECK(Fixture::out(*n, 2)[1].timestamp == 488);

    f.run(*n, Fixture::tick(24000, 24512));
    const auto& time = Fixture::out(*n, 1);
    REQUIRE(time.size() == 1);
    CHECK(time[0].timestamp == 0);
    CHECK(time[0].value.get<float>() == Approx(10.166667f));
    REQUIRE(Fixture::out(*n, 2).size() == 1);
    CHECK(Fixture::out(*n, 2)[0].value == ossia::value{1});
  }
}

TEST_CASE(
    "Dataset node: grouped columns play one vector at the sample of their row",
    "[dataset][playback][node][groups]")
{
  Fixture f;
  // y is missing at row 1; label is text
  const int64_t row488 = 10'166'667;
  TableBuilder b{4};
  b.setName(0, "x");
  b.setName(1, "label");
  b.setName(2, "y");
  b.setName(3, "z");
  const int64_t times[]{0, row488, 20'000'000};
  for(int r = 0; r < 3; r++)
  {
    b.time(times[r]);
    b.number(0, 1. + r, false);
    b.text(1, "row");
    if(r == 1)
      b.missing(2);
    else
      b.number(2, 10. + r, false);
    b.number(3, 100 + r, true);
    b.endRow();
  }
  auto t = b.finalize();
  REQUIRE(t->columns[3].type == ossia::val_type::INT);

  NodeOutput group{NodeOutput::Group, -1};
  group.members = {0, 2, 3};
  const std::vector<NodeOutput> outs{group, {NodeOutput::Column, 1}, {NodeOutput::Flags, -1}};

  SECTION("hold: the vector is whole at each row")
  {
    auto n = makeNode(t, Timing::Internal, {}, outs);
    f.run(*n, Fixture::tick(0, 512));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 2);
    REQUIRE(d[0].value.get_type() == ossia::val_type::VEC3F);
    CHECK(d[0].timestamp == 0);
    CHECK(d[0].value == ossia::value{ossia::vec3f{1.f, 10.f, 100.f}});
    // y holds its last value
    CHECK(d[1].timestamp == 488);
    CHECK(d[1].value == ossia::value{ossia::vec3f{2.f, 10.f, 101.f}});
  }

  SECTION("skip and flag: the row with a part missing is not played, but flagged")
  {
    auto n = makeNode(t, Timing::Internal, NodeParams{.missing = MissingPolicy::Flag}, outs);
    f.run(*n, Fixture::tick(0, 512));
    REQUIRE(Fixture::out(*n, 0).size() == 1);
    const auto& flags = Fixture::out(*n, 2);
    REQUIRE(flags.size() == 1);
    CHECK(flags[0].timestamp == 488);
    CHECK(flags[0].value == ossia::value{std::vector<ossia::value>{std::string("y")}});
  }

  SECTION("linear, between rows: each part interpolated")
  {
    auto n = makeNode(
        t, Timing::Internal, NodeParams{.interpolation = Interpolation::Linear}, outs);
    f.run(*n, Fixture::tick(0, 512));
    // At 15 ms, between rows 1 and 2
    f.run(*n, Fixture::tick(720, 721));
    const auto& d = Fixture::out(*n, 0);
    REQUIRE(d.size() == 1);
    const auto v = d[0].value.get<ossia::vec3f>();
    const float u = float((15'000'000. - row488) / (20'000'000. - row488));
    CHECK(v[0] == Approx(2.f + u));
    CHECK(v[2] == Approx(101.f + u));
  }

  SECTION("a list of the row has the parts by name")
  {
    auto n = makeNode(
        t, Timing::Internal, NodeParams{.rowOutput = RowOutput::Map},
        {group, {NodeOutput::Row, -1}});
    f.run(*n, Fixture::tick(0, 1));
    const auto& row = Fixture::out(*n, 1);
    REQUIRE(row.size() == 1);
    const auto* m = row[0].value.target<ossia::value_map_type>();
    REQUIRE(m);
    REQUIRE(m->size() == 3);
    CHECK(m->at(0).first == "x");
    CHECK(m->at(1).first == "y");
    CHECK(m->at(2).first == "z");
    CHECK(m->at(2).second == ossia::value{100});
  }
}

namespace
{
//! (value, frame) of what outlet 0 got in the last run.
std::vector<std::pair<float, int64_t>> played(dataset_node& n)
{
  std::vector<std::pair<float, int64_t>> r;
  for(auto& v : Fixture::out(n, 0))
    r.emplace_back(ossia::convert<float>(v.value), v.timestamp);
  return r;
}

//! A request for the frames [start, start + length) of a buffer, as the
//! scenario cuts one when the node plays from date `fromSample`.
ossia::token_request span(int64_t fromSample, int64_t start, int64_t length)
{
  auto t = Fixture::tick(fromSample, fromSample + length);
  t.start_sample = int32_t(start);
  t.length_sample = int32_t(length);
  return t;
}
}

TEST_CASE(
    "Dataset node: a group of more than four columns plays a list",
    "[dataset][playback][node][groups]")
{
  Fixture f;
  // Six columns, a b c d e f; c is missing at row 1
  const int64_t row488 = 10'166'667;
  TableBuilder b{6};
  for(int c = 0; c < 6; c++)
    b.setName(c, std::string(1, char('a' + c)));
  const int64_t times[]{0, row488, 20'000'000};
  for(int r = 0; r < 3; r++)
  {
    b.time(times[r]);
    for(int c = 0; c < 6; c++)
      if(r == 1 && c == 2)
        b.missing(c);
      else
        b.number(c, 10. * c + r, false);
    b.endRow();
  }
  auto t = b.finalize();

  // f, a, c, e, b in that order: five floats
  NodeOutput group{NodeOutput::Group, -1};
  group.members = {5, 0, 2, 4, 1};
  auto n = makeNode(t, Timing::Internal, {}, {group});
  f.run(*n, Fixture::tick(0, 512));
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() == 2);
  REQUIRE(d[0].value.get_type() == ossia::val_type::LIST);
  const auto list = [](std::initializer_list<float> v) {
    std::vector<ossia::value> l;
    for(float x : v)
      l.emplace_back(x);
    return ossia::value{std::move(l)};
  };
  CHECK(d[0].timestamp == 0);
  CHECK(d[0].value == list({50.f, 0.f, 20.f, 40.f, 10.f}));
  // c holds its last value
  CHECK(d[1].timestamp == 488);
  CHECK(d[1].value == list({51.f, 1.f, 20.f, 41.f, 11.f}));
}

TEST_CASE(
    "Dataset node: a loop stopped at speed 0 stays where it stopped",
    "[dataset][playback][node]")
{
  Fixture f;
  // 4 rows, 10 ms apart: one loop is 40 ms = 1920 samples
  const int64_t times[]{0, 10'000'000, 20'000'000, 30'000'000};
  const float values[]{0, 1, 2, 3};
  auto n = makeNode(scalarTable(times, values), Timing::Internal, {}, {}, 1.f, true);

  // Into the second repetition, 15 ms in: row 1
  for(int64_t s = 0; s < 1920 + 720; s += 240)
    f.run(*n, Fixture::tick(s, s + 240));
  REQUIRE(n->repetition() == 1);
  dataset_node::Shown shown;
  REQUIRE(n->shown.consume(shown));
  REQUIRE(shown.row == 1);

  // Stopped: the same row, the same repetition, nothing played, tick after tick
  n->set_speed(0.f);
  int64_t s = 1920 + 720;
  for(int k = 0; k < 5; k++, s += 512)
  {
    INFO("paused tick " << k);
    f.run(*n, Fixture::tick(s, s + 512));
    CHECK(Fixture::out(*n, 0).empty());
    CHECK(n->repetition() == 1);
    REQUIRE(n->shown.consume(shown));
    CHECK(shown.row == 1);
    CHECK(shown.time == 15'000'000);
  }

  // Moved while stopped, to 22.5 ms: the row there, at once, in the same
  // repetition
  auto& pos = *n->position_in;
  pos.write_value(0.75f, 0);
  f.run(*n, Fixture::tick(s, s + 512));
  pos.clear();
  s += 512;
  CHECK(played(*n) == std::vector<std::pair<float, int64_t>>{{2.f, 0}});
  CHECK(n->repetition() == 1);
  f.run(*n, Fixture::tick(s, s + 512));
  s += 512;
  CHECK(Fixture::out(*n, 0).empty());
  REQUIRE(n->shown.consume(shown));
  CHECK(shown.row == 2);

  // Going again: row 3 7.5 ms after, then the next repetition 17.5 ms after
  n->set_speed(1.f);
  f.run(*n, Fixture::tick(s, s + 512));
  CHECK(played(*n) == std::vector<std::pair<float, int64_t>>{{3.f, 360}});
  CHECK(n->repetition() == 1);
  f.run(*n, Fixture::tick(s + 512, s + 1024));
  CHECK(played(*n) == std::vector<std::pair<float, int64_t>>{{0.f, 840 - 512}});
  CHECK(n->repetition() == 2);
}

TEST_CASE(
    "Dataset node: FollowsParent plays each row once, in the tick of its date",
    "[dataset][playback][node]")
{
  Fixture f;
  SECTION("the last row on the end of a parent of 1 s, over 1.006 s of data")
  {
    const int64_t times[]{0, 500'000'000, 1'006'000'000};
    const float values[]{0, 1, 2};
    auto n = makeNode(scalarTable(times, values), Timing::FollowsParent);
    std::vector<std::pair<float, int64_t>> all;
    for(int64_t s = 0; s < 48000; s += 512)
    {
      const int64_t e = std::min<int64_t>(s + 512, 48000);
      f.run(*n, Fixture::tick(s, e, flicksPerSecond));
      for(auto [v, fr] : played(*n))
        all.emplace_back(v, s + fr);
    }
    // Row 1 at 500 / 1006 of the parent; row 2 on its end, the last frame
    const int64_t row1 = std::llround(500'000'000. * (705'600'000. / 1'006'000'000.));
    CHECK(
        all
        == std::vector<std::pair<float, int64_t>>{
            {0.f, 0}, {1.f, row1 / flicksPerSample}, {2.f, 47999}});
  }

  SECTION("uneven rows over a parent that no row interval divides")
  {
    // 997 rows at uneven times over 3.3 s of data, stretched over 2.77 s;
    // ticks of 300, 211 and 512 frames, and some cut in two
    std::vector<int64_t> times;
    std::vector<float> values;
    int64_t t = 0;
    for(int i = 0; i < 997; i++)
    {
      times.push_back(t);
      values.push_back(float(i));
      t += 1'000'000 + (i * 7919) % 5'000'000;
    }
    auto table = scalarTable(times, values);
    const int64_t parent = 2'770'000'000LL * 705'600'000 / 1'000'000'000;
    const double k = double(parent) / double(times.back());
    auto n = makeNode(table, Timing::FollowsParent);

    std::vector<std::pair<float, int64_t>> all;
    const int lengths[]{300, 211, 512, 77, 435};
    int64_t s = 0;
    const int64_t end = parent / flicksPerSample;
    REQUIRE(end * flicksPerSample == parent);
    for(int i = 0; s < end; i++)
    {
      const int64_t e = std::min<int64_t>(s + lengths[i % 5], end);
      f.run(*n, Fixture::tick(s, e, parent));
      for(auto [v, fr] : played(*n))
        all.emplace_back(v, s + fr);
      s = e;
    }
    // Each row once, on the frame of its date: the date rounded to a flick
    REQUIRE(all.size() == times.size());
    int64_t wrong = 0;
    for(std::size_t i = 0; i < times.size(); i++)
    {
      const int64_t due = std::llround(double(times[i]) * k);
      const int64_t frame = std::min<int64_t>(due / flicksPerSample, end - 1);
      if(all[i] != std::pair<float, int64_t>{float(i), frame} && wrong++ < 5)
        UNSCOPED_INFO(
            "row " << i << ": got " << all[i].first << " at " << all[i].second
                   << ", expected at " << frame);
    }
    CHECK(wrong == 0);
  }
}

TEST_CASE(
    "Dataset node: a loop shorter than a tick plays each of its rows",
    "[dataset][playback][node]")
{
  // Two rows at 4.8 kHz: about 10 frames apart at 48 kHz, a loop of about 20
  auto t = rateTable(2, 4800.);
  REQUIRE(computeSpan(*t, {}).loopNs == 416'666);
  std::vector<std::pair<float, int64_t>> all;
  Engine e{48000, 512};
  auto n = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
  e.play(*n, 0, 4, all);

  // Row 0 then row 1 of each repetition, each on the frame of the flick
  // nearest to its time (as InternalClock rounds it)
  std::vector<std::pair<float, int64_t>> expected;
  for(int64_t k = 0;; k++)
  {
    const int64_t ns = (k / 2) * 416'666 + (k % 2 ? 208'333 : 0);
    const int64_t frame = (ns * 441 + 312) / 625 / flicksPerSample;
    if(frame >= 4 * 512)
      break;
    expected.emplace_back(float(k % 2) + 0.5f, frame);
  }
  REQUIRE(expected.size() == 205);
  CHECK(all.size() == expected.size());
  int64_t wrong = 0;
  for(std::size_t k = 0; k < std::min(all.size(), expected.size()); k++)
    if(all[k] != expected[k] && wrong++ < 5)
      UNSCOPED_INFO(
          "event " << k << ": got " << all[k].first << " at " << all[k].second
                   << ", expected " << expected[k].first << " at " << expected[k].second);
  CHECK(wrong == 0);
  CHECK(n->repetition() == 102);
}

TEST_CASE(
    "Dataset node: rows much denser than the frames cost the frames, not the rows",
    "[dataset][playback][node]")
{
  Fixture f;
  SECTION("two million rows at one time: the last one, at once")
  {
    constexpr int rows = 2'000'000;
    TableBuilder b{2};
    b.setName(0, "x");
    b.setName(1, "y");
    for(int i = 0; i < rows; i++)
    {
      b.time(0);
      b.number(0, i, false);
      b.number(1, -i, false);
      b.endRow();
    }
    auto t = b.finalize();
    auto n = makeNode(t, Timing::Internal, NodeParams{.maxEventsPerTick = 1});

    f.run(*n, Fixture::tick(0, 512));
    CHECK(played(*n) == std::vector<std::pair<float, int64_t>>{{float(rows - 1), 0}});
    REQUIRE(Fixture::out(*n, 1).size() == 1);
    CHECK(Fixture::out(*n, 1)[0].value == ossia::value{float(1 - rows)});
    // Not a row at a time: about twice log2 of the rows
    CHECK(n->lookups() < 100);
    dataset_node::Shown shown;
    REQUIRE(n->shown.consume(shown));
    CHECK(shown.groupFirst == 0);
    CHECK(shown.groupLast == rows - 1);
  }

  SECTION("two million rows due on the first sample played, from sample 1: found, not stepped through")
  {
    // A row at 0, then rows at 20833 ns: not sample 1, 20833.3 ns, but due on
    // its flick
    constexpr int rows = 2'000'000;
    const auto make = [] {
      TableBuilder b{1};
      b.setName(0, "x");
      b.time(0);
      b.number(0, -1, false);
      b.endRow();
      for(int i = 1; i <= rows; i++)
      {
        b.time(20'833);
        b.number(0, i, false);
        b.endRow();
      }
      return b.finalize();
    };
    for(const auto timing : {Timing::Internal, Timing::FollowsParent})
    {
      INFO(int(timing));
      auto n = makeNode(make(), timing, NodeParams{.maxEventsPerTick = 1});
      f.run(*n, Fixture::tick(1, 512, 0));
      CHECK(n->lookups() < 200);
      REQUIRE(Fixture::out(*n, 0).size() == 1);
      CHECK(Fixture::out(*n, 0)[0].value == ossia::value{float(rows)});
      CHECK(Fixture::out(*n, 0)[0].timestamp == 0);
    }
  }

  SECTION("in one frame, skipped cells: the last valid one of each column")
  {
    // 8 rows at one time; x is missing in the last 3, y only in the last
    const int64_t times[]{0, 0, 0, 0, 0, 0, 0, 0};
    TableBuilder b{2};
    b.setName(0, "x");
    b.setName(1, "y");
    for(int i = 0; i < 8; i++)
    {
      b.time(times[i]);
      if(i >= 5)
        b.missing(0);
      else
        b.number(0, i, false);
      if(i == 7)
        b.missing(1);
      else
        b.number(1, 10 + i, false);
      b.endRow();
    }
    const std::vector<NodeOutput> outs{
        {NodeOutput::Column, 0}, {NodeOutput::Column, 1}, {NodeOutput::Flags, -1},
        {NodeOutput::RowIndex, -1}};
    auto n = makeNode(
        b.finalize(), Timing::Internal, NodeParams{.missing = MissingPolicy::Flag}, outs);
    f.run(*n, Fixture::tick(0, 512));
    CHECK(played(*n) == std::vector<std::pair<float, int64_t>>{{4.f, 0}});
    REQUIRE(Fixture::out(*n, 1).size() == 1);
    CHECK(Fixture::out(*n, 1)[0].value == ossia::value{16.f});
    REQUIRE(Fixture::out(*n, 2).size() == 1);
    CHECK(
        Fixture::out(*n, 2)[0].value
        == ossia::value{std::vector<ossia::value>{std::string("x"), std::string("y")}});
    REQUIRE(Fixture::out(*n, 3).size() == 1);
    CHECK(Fixture::out(*n, 3)[0].value == ossia::value{7});
  }
}

TEST_CASE(
    "Dataset node: the controls take effect on the sample they come on",
    "[dataset][playback][node]")
{
  Fixture f;
  // 1000 rows 1 ms apart: row k due at k · 48 frames; 999 ms of data
  auto n = makeNode(millisecondRows(1000), Timing::Internal);
  auto& pos = *n->position_in;
  using Played = std::vector<std::pair<float, int64_t>>;

  // As for a jump of the transport, the row there is played at once when no
  // row comes before the next control or the end of the tick.
  SECTION("a jump at 488 of 512: the rows before it, then the row there, at 488")
  {
    pos.write_value(0.5f, 488);
    f.run(*n, Fixture::tick(0, 512));
    pos.clear();
    Played expected;
    for(int k = 0; k <= 10; k++)
      expected.emplace_back(float(k), k * 48);
    // 499.5 ms: row 499 now; row 500 0.5 ms later, on the next tick's first frame
    expected.emplace_back(499.f, 488);
    CHECK(played(*n) == expected);
    f.run(*n, Fixture::tick(512, 1024));
    REQUIRE(!played(*n).empty());
    CHECK(played(*n).front() == std::pair{500.f, int64_t(0)});
  }

  SECTION("two jumps in a tick, in the order of their samples")
  {
    pos.write_value(0.75f, 300);
    pos.write_value(0.25f, 100);
    f.run(*n, Fixture::tick(0, 512));
    pos.clear();
    // 249.75 ms at 100, 749.25 ms at 300: the row there at once, whatever
    // the block, then the next one 0.25 ms later
    const Played expected{{0.f, 0},     {1.f, 48},    {2.f, 96},    {249.f, 100},
                          {250.f, 112}, {251.f, 160}, {252.f, 208}, {253.f, 256},
                          {749.f, 300}, {750.f, 336}, {751.f, 384}, {752.f, 432},
                          {753.f, 480}};
    CHECK(played(*n) == expected);
  }

  SECTION("a jump as far from its next row, at 24 or 128 of a tick: the row there, at once")
  {
    // 499.5 ms: row 500 is due 24 frames after the jump
    for(const int64_t at : {int64_t(488), int64_t(384)})
    {
      INFO(at);
      auto m = makeNode(millisecondRows(1000), Timing::Internal);
      m->position_in->write_value(0.5f, at);
      f.run(*m, Fixture::tick(0, 512));
      m->position_in->clear();
      const auto p = played(*m);
      REQUIRE(!p.empty());
      const auto jumped
          = std::ranges::find_if(p, [&](const auto& e) { return e.second >= at; });
      REQUIRE(jumped != p.end());
      CHECK(*jumped == std::pair{499.f, at});
      if(at + 24 < 512)
      {
        REQUIRE(jumped + 1 != p.end());
        CHECK(jumped[1] == std::pair{500.f, at + 24});
      }
    }
  }

  SECTION("a jump just before a row due on its sample: that row only")
  {
    // 2 µs before row 500, less than a frame
    pos.write_value(float((500. - 0.002) / 999.), 200);
    f.run(*n, Fixture::tick(0, 512));
    pos.clear();
    const auto p = played(*n);
    const auto jumped = std::ranges::find_if(p, [](const auto& e) { return e.second >= 200; });
    REQUIRE(jumped != p.end());
    CHECK(*jumped == std::pair{500.f, int64_t(200)});
  }

  SECTION("the speed doubled at 256")
  {
    n->speed_in->write_value(2.f, 256);
    f.run(*n, Fixture::tick(0, 512));
    n->speed_in->clear();
    Played expected;
    for(int k = 0; k <= 5; k++)
      expected.emplace_back(float(k), k * 48);
    for(int k = 6; k <= 15; k++)
      expected.emplace_back(float(k), k * 24 + 128);
    CHECK(played(*n) == expected);
  }

  SECTION("a buffer in two requests: the jump in the one that holds its sample, once")
  {
    pos.write_value(0.5f, 300);
    for(auto* o : n->root_outputs())
      o->target<ossia::value_port>()->clear();
    static_cast<ossia::graph_node&>(*n).begin_execution();
    static_cast<ossia::graph_node&>(*n).run(span(0, 0, 256), ossia::exec_state_facade{&f.st});
    static_cast<ossia::graph_node&>(*n).run(
        span(256, 256, 256), ossia::exec_state_facade{&f.st});
    pos.clear();
    const Played expected{{0.f, 0},     {1.f, 48},    {2.f, 96},    {3.f, 144},
                          {4.f, 192},   {5.f, 240},   {6.f, 288},   {499.f, 300},
                          {500.f, 324}, {501.f, 372}, {502.f, 420}, {503.f, 468}};
    CHECK(played(*n) == expected);
  }

  SECTION("a jump before the node's request: at its first sample")
  {
    pos.write_value(0.5f, 100);
    for(auto* o : n->root_outputs())
      o->target<ossia::value_port>()->clear();
    static_cast<ossia::graph_node&>(*n).begin_execution();
    static_cast<ossia::graph_node&>(*n).run(
        span(0, 256, 256), ossia::exec_state_facade{&f.st});
    pos.clear();
    const Played expected{
        {499.f, 256}, {500.f, 280}, {501.f, 328}, {502.f, 376}, {503.f, 424}, {504.f, 472}};
    CHECK(played(*n) == expected);
  }
}

TEST_CASE(
    "Dataset node: a tick of scalars does not allocate", "[dataset][playback][node]")
{
  //! Allocations of the node's run over `ticks` ticks of `frames`.
  const auto allocations = [](dataset_node& n, Fixture& f, int ticks, int frames) {
    int count = 0;
    for(int k = 0; k < ticks; k++)
    {
      for(auto* o : n.root_outputs())
        o->target<ossia::value_port>()->clear();
      static_cast<ossia::graph_node&>(n).begin_execution();
      alloc_counter::scope scope;
      static_cast<ossia::graph_node&>(n).run(
          Fixture::tick(int64_t(k) * frames, int64_t(k + 1) * frames),
          ossia::exec_state_facade{&f.st});
      count += scope.allocations();
    }
    return count;
  };

  SECTION("a row per frame in buffers of 2048")
  {
    Fixture f;
    f.st.bufferSize = 2048;
    auto n = std::make_shared<dataset_node>(
        rateTable(48000, 48000.), std::vector<NodeOutput>{{NodeOutput::Column, 0}},
        Timing::Internal, RowRange{}, NodeParams{}, 1.f, false, 2048);
    CHECK(allocations(*n, f, 4, 2048) == 0);
    CHECK(Fixture::out(*n, 0).size() == 2048);
  }

  SECTION("a loop of two rows, repeated through the tick")
  {
    Fixture f;
    auto n = makeNode(rateTable(2, 4800.), Timing::Internal, {}, {}, 1.f, true);
    CHECK(allocations(*n, f, 4, 512) == 0);
    CHECK(Fixture::out(*n, 0).size() >= 50);
  }

  SECTION("more events per tick asked for while playing")
  {
    Fixture f;
    auto n = makeNode(
        rateTable(48000, 48000.), Timing::Internal, NodeParams{.maxEventsPerTick = 4});
    CHECK(allocations(*n, f, 2, 512) == 0);
    n->set_params(NodeParams{});
    CHECK(allocations(*n, f, 2, 512) == 0);
    CHECK(Fixture::out(*n, 0).size() == 512);
  }
}

namespace
{
using Played = std::vector<std::pair<float, int64_t>>;

//! The values of each outlet over [from, to), as (value, absolute sample),
//! the ticks a buffer long.
std::vector<Played> playRange(Fixture& f, dataset_node& n, int64_t from, int64_t to)
{
  std::vector<Played> res(n.root_outputs().size());
  for(int64_t s = from; s < to; s += bufferSize)
  {
    const int64_t e = std::min(to, s + int64_t(bufferSize));
    f.run(n, Fixture::tick(s, e));
    for(std::size_t i = 0; i < res.size(); i++)
      for(const auto& v : Fixture::out(n, int(i)))
        res[i].push_back({ossia::convert<float>(v.value), s + v.timestamp});
  }
  return res;
}

//! The values written by one tick [from, to), at their sample in the tick.
std::vector<Played> playTick(Fixture& f, dataset_node& n, int64_t from, int64_t to)
{
  f.run(n, Fixture::tick(from, to));
  std::vector<Played> res(n.root_outputs().size());
  for(std::size_t i = 0; i < res.size(); i++)
    for(const auto& v : Fixture::out(n, int(i)))
      res[i].push_back({ossia::convert<float>(v.value), v.timestamp});
  return res;
}
}

// A file whose third row goes back in time: 0 s, 1 s, 0.5 s, 2 s; x = 10, 20,
// 30, 40. Read with each order and played through the node.
// - Sorted: 10 at 0, 30 at 0.5 s, 20 at 1 s, 40 at 2 s.
// - As stored: in the order of the file; 30 plays at 1 s, with 20, whose
//   frame it shares: an outlet plays the last row of a frame, as for rows at
//   one time. A time only delays a row: 40 at 2 s.
// - By row number (2 rows/s): 10, 20, 30, 40 every 0.5 s; the time column a
//   plain outlet with the times of the file, 0, 1, 0.5, 2.
// Backward and seek give the row playing at the time reached; a loop repeats
// the rows in the same order, its length the span and a median interval.
TEST_CASE("Dataset row order: sorted, as stored, by row number", "[dataset][playback][order]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("back.csv");
  {
    std::ofstream f{path.toStdString(), std::ios::binary};
    f << "time,x\n0,10\n1,20\n0.5,30\n2,40\n";
  }
  const auto read = [&](RowOrder o) {
    Recipe r;
    r.format = QStringLiteral("csv");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Seconds;
    r.rate = 2.;
    r.order = o;
    CSVReader reader;
    Progress p;
    QString error;
    auto t = reader.read(path, readRecipe(r), p, error);
    INFO(error.toStdString());
    REQUIRE(t);
    return t;
  };
  constexpr int64_t s = sampleRate;
  Fixture f;

  SECTION("sorted")
  {
    auto t = read(RowOrder::Sorted);
    REQUIRE(t->columns.size() == 1);
    auto n = makeNode(t, Timing::Internal);
    CHECK(playRange(f, *n, 0, 3 * s)[0] == Played{{10, 0}, {30, s / 2}, {20, s}, {40, 2 * s}});
    // Backward from 1.75 s to 1.5 s: the row at 1 s
    CHECK(playTick(f, *n, 7 * s / 4, 3 * s / 2)[0] == Played{{20, 0}});
    // Seek to 0.6 of the 2 s: 1.2 s, the row at 1 s
    n->scrub(0.6);
    CHECK(playTick(f, *n, 3 * s, 3 * s + 1)[0] == Played{{20, 0}});
    // Looping: 2.5 s a loop (median interval 0.5 s)
    auto l = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
    CHECK(l->span().loopNs == 2'500'000'000);
    CHECK(
        playRange(f, *l, 0, 5 * s)[0]
        == Played{
            {10, 0}, {30, s / 2}, {20, s}, {40, 2 * s}, {10, 5 * s / 2}, {30, 3 * s},
            {20, 7 * s / 2}, {40, 9 * s / 2}});
  }

  SECTION("as stored")
  {
    auto t = read(RowOrder::AsStored);
    REQUIRE(t->columns.size() == 1);
    // The play times
    CHECK(t->time == std::vector<int64_t>{0, 1'000'000'000, 1'000'000'000, 2'000'000'000});
    auto n = makeNode(
        t, Timing::Internal, {}, {{NodeOutput::Column, 0}, {NodeOutput::Time, -1}});
    const auto played = playRange(f, *n, 0, 3 * s);
    CHECK(played[0] == Played{{10, 0}, {30, s}, {40, 2 * s}});
    // Its time is the time it plays at
    CHECK(played[1] == Played{{0, 0}, {1000, s}, {2000, 2 * s}});
    // Backward to 1.5 s: the last row in the file at or before it, 30
    CHECK(playTick(f, *n, 7 * s / 4, 3 * s / 2)[0] == Played{{30, 0}});
    // Before 1 s: 10, the rows after it in the file are later
    CHECK(playTick(f, *n, s, 3 * s / 4)[0] == Played{{10, 0}});
    // Seek to 0.6 of 2 s: 1.2 s, 30
    n->scrub(0.6);
    CHECK(playTick(f, *n, 3 * s, 3 * s + 1)[0] == Played{{30, 0}});
    // Looping: 3 s a loop (intervals 1, 0, 1 s: median 1 s)
    auto l = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
    CHECK(l->span().loopNs == 3'000'000'000);
    CHECK(
        playRange(f, *l, 0, 11 * s / 2)[0]
        == Played{{10, 0}, {30, s}, {40, 2 * s}, {10, 3 * s}, {30, 4 * s}, {40, 5 * s}});
  }

  SECTION("by row number")
  {
    auto t = read(RowOrder::RowNumber);
    // No time: the time column is a column, first
    CHECK(t->time.empty());
    CHECK(t->rate == 2.);
    REQUIRE(t->columns.size() == 2);
    CHECK(t->columns[0].name == "time");
    CHECK(t->columns[1].name == "x");
    auto n = makeNode(t, Timing::Internal);
    const auto played = playRange(f, *n, 0, 2 * s);
    CHECK(played[1] == Played{{10, 0}, {20, s / 2}, {30, s}, {40, 3 * s / 2}});
    CHECK(played[0] == Played{{0, 0}, {1, s / 2}, {0.5f, s}, {2, 3 * s / 2}});
    // Backward to 1.25 s: row 2 (30), its time 0.5
    const auto back = playTick(f, *n, 3 * s / 2, 5 * s / 4);
    CHECK(back[1] == Played{{30, 0}});
    CHECK(back[0] == Played{{0.5f, 0}});
    // Seek to 0.6 of 1.5 s: 0.9 s, row 1 (20)
    n->scrub(0.6);
    CHECK(playTick(f, *n, 3 * s, 3 * s + 1)[1] == Played{{20, 0}});
    // Looping: 2 s a loop
    auto l = makeNode(t, Timing::Internal, {}, {}, 1.f, true);
    CHECK(l->span().loopNs == 2'000'000'000);
    CHECK(
        playRange(f, *l, 0, 4 * s)[1]
        == Played{
            {10, 0}, {20, s / 2}, {30, s}, {40, 3 * s / 2}, {10, 2 * s}, {20, 5 * s / 2},
            {30, 3 * s}, {40, 7 * s / 2}});
  }
}

// The orders that leave late rows out or play the last row first, played
// through the node.
// - Newest first, one row out of place: 2 s, 1 s, 1.5 s, 0 s; x = 40, 20, 30,
//   10. Last row first: 10 at 0, 30 at 1.5 s; 20 is late (1 s after 1.5 s):
//   at once, it shares the frame of 30 and an outlet plays the last row of a
//   frame; 40 at 2 s. Late rows skipped: 10, 30, 40.
// - At the rate, last row first (2 rows/s): 10, 30, 20, 40 every 0.5 s; the
//   time column a plain outlet with the times of the file.
TEST_CASE("Dataset row order: late rows skipped, last row first", "[dataset][playback][order]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("newest.csv");
  {
    std::ofstream f{path.toStdString(), std::ios::binary};
    f << "time,x\n2,40\n1,20\n1.5,30\n0,10\n";
  }
  const auto read = [&](RowOrder o) {
    Recipe r;
    r.format = QStringLiteral("csv");
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::Seconds;
    r.rate = 2.;
    r.order = o;
    CSVReader reader;
    Progress p;
    QString error;
    auto t = reader.read(path, readRecipe(r), p, error);
    INFO(error.toStdString());
    REQUIRE(t);
    return t;
  };
  constexpr int64_t s = sampleRate;
  Fixture f;

  SECTION("last row first, late rows at once")
  {
    auto t = read(RowOrder::AsStoredReversed);
    auto n = makeNode(t, Timing::Internal);
    CHECK(
        playRange(f, *n, 0, 3 * s)[0] == Played{{10, 0}, {20, 3 * s / 2}, {40, 2 * s}});
  }
  SECTION("last row first, late rows skipped")
  {
    auto t = read(RowOrder::SkipLateReversed);
    CHECK(t->lateRows == 1);
    auto n = makeNode(t, Timing::Internal);
    CHECK(
        playRange(f, *n, 0, 3 * s)[0] == Played{{10, 0}, {30, 3 * s / 2}, {40, 2 * s}});
  }
  SECTION("first row first, late rows skipped")
  {
    // 40 at 2 s, then each other row earlier: left out
    auto t = read(RowOrder::SkipLate);
    CHECK(t->lateRows == 3);
    auto n = makeNode(t, Timing::Internal);
    CHECK(playRange(f, *n, 0, 3 * s)[0] == Played{{40, 0}});
  }
  SECTION("at the rate, last row first")
  {
    auto t = read(RowOrder::RowNumberReversed);
    CHECK(t->time.empty());
    REQUIRE(t->columns.size() == 2);
    auto n = makeNode(t, Timing::Internal);
    const auto played = playRange(f, *n, 0, 2 * s);
    CHECK(played[1] == Played{{10, 0}, {30, s / 2}, {20, s}, {40, 3 * s / 2}});
    CHECK(played[0] == Played{{0, 0}, {1.5f, s / 2}, {1, s}, {2, 3 * s / 2}});
  }
}

// Months and years of a time scale counted on the calendar: each lasts the
// average one, so the first of each month is a whole number of them from the
// first of another, whatever their days; within a month time runs at its pace.
TEST_CASE("Dataset: months and years on the calendar", "[dataset][playback][scale]")
{
  using namespace Dataset::calendar;
  constexpr int64_t ns = 1'000'000'000, day = 86'400 * ns;
  const auto date = [](int64_t y, unsigned m, unsigned d) {
    return daysFromCivil(y, m, d) * 86'400 * int64_t(1'000'000'000);
  };
  const int64_t jan = date(2024, 1, 1);
  for(int k = 0; k <= 36; k++)
  {
    INFO("month " << k);
    const int64_t first = date(2024 + k / 12, unsigned(k % 12 + 1), 1);
    CHECK(span(jan, first, Calendar::Months) == k * monthSeconds * ns);
    // On the average months: each its days
    CHECK(span(jan, first, Calendar::None) == first - jan);
  }
  for(int k = 0; k <= 8; k++)
    CHECK(span(date(2020, 1, 1), date(2020 + k, 1, 1), Calendar::Years)
          == k * yearSeconds * ns);
  // Half of a leap February is half a month; a day of it more than one of March
  const int64_t feb = date(2024, 2, 1);
  CHECK(span(feb, feb + 29 * day / 2, Calendar::Months) == monthSeconds * ns / 2);
  CHECK(span(feb, feb + day, Calendar::Months) > span(date(2024, 3, 1), date(2024, 3, 2), Calendar::Months));
  // Before 1970 and across the ends of what int64 nanoseconds hold
  CHECK(span(date(1960, 3, 1), date(1961, 3, 1), Calendar::Months) == 12 * monthSeconds * ns);
  CHECK(std::abs(shift(std::numeric_limits<int64_t>::min() + 1, Calendar::Months)) < 3. * day);
  CHECK(std::abs(shift(std::numeric_limits<int64_t>::max(), Calendar::Years)) < 3. * day);

  // The rows of a table played on the calendar: the scale decides it, for dates
  TableBuilder b{1};
  for(int k = 0; k < 13; k++)
  {
    b.time(date(2024 + k / 12, unsigned(k % 12 + 1), 1));
    b.number(0, k, true);
    b.endRow();
  }
  const auto t = b.finalize();
  Rows rows{*t};
  CHECK(Playback::computeSpan(rows, {}).dataNs == date(2025, 1, 1) - jan);
  rows.calendar = Calendar::Months;
  const auto s = Playback::computeSpan(rows, {});
  CHECK(s.dataNs == 12 * monthSeconds * ns);
  for(int k = 0; k < 13; k++)
    CHECK(Playback::rowTime(rows, s, k) == k * monthSeconds * ns);
  CHECK(Playback::rowAt(rows, s, double(5 * monthSeconds * ns) + 1.) == 5);
  // The last row held for a month of the calendar too: 13 of them a loop
  CHECK(Playback::medianInterval(rows, 0, 12) == monthSeconds * ns);
  CHECK(s.loopNs == 13 * monthSeconds * ns);
  {
    // January, February and March 2024 at a month per second: 3 s a loop
    TableBuilder q{1};
    for(unsigned m = 1; m <= 3; m++)
    {
      q.time(date(2024, m, 1));
      q.number(0, m, true);
      q.endRow();
    }
    const auto qt = q.finalize();
    Rows qr{*qt};
    qr.calendar = Calendar::Months;
    const auto qs = Playback::computeSpan(qr, {});
    CHECK(qs.dataNs == 2 * monthSeconds * ns);
    CHECK(qs.loopNs == 3 * monthSeconds * ns);
    const TimeScale perSecond{1, ScaleUnit::Month, 1, ScaleUnit::Second, true};
    CHECK(double(qs.loopNs) * perSecond.ratio() == Catch::Approx(3e9));
  }

  const TimeScale month{1, ScaleUnit::Month, 1, ScaleUnit::Second, true};
  CHECK(calendarOf(month, true) == Calendar::Months);
  CHECK(calendarOf(month, false) == Calendar::None);
  CHECK(calendarOf({1, ScaleUnit::Year, 1, ScaleUnit::Second, true}, true) == Calendar::Years);
  CHECK(calendarOf({1, ScaleUnit::Day, 1, ScaleUnit::Second, true}, true) == Calendar::None);
  CHECK(calendarOf({1, ScaleUnit::Month, 1, ScaleUnit::Second, false}, true) == Calendar::None);
  // One ratio either way: the average month's
  CHECK(month.ratio() == TimeScale{1, ScaleUnit::Month, 1, ScaleUnit::Second}.ratio());
}

TEST_CASE(
    "Dataset missing values: a sparse column held while playing costs its rows, not a look "
    "back per tick",
    "[dataset][playback][perf]")
{
  // 40 columns of 30000 rows, 1 ms apart: dense, or valid every 2000 rows
  // only, as the early years of a country's energy data are empty
  constexpr int columns = 40, rows = 30000, every = 2000;
  const auto make = [](bool sparse) {
    TableBuilder b{std::size_t(columns)};
    for(int c = 0; c < columns; c++)
      b.setName(std::size_t(c), "c" + std::to_string(c));
    for(int r = 0; r < rows; r++)
    {
      b.time(int64_t(r) * 1'000'000);
      for(int c = 0; c < columns; c++)
        if(sparse && r % every != 0)
          b.missing(std::size_t(c));
        else
          b.number(std::size_t(c), float(r), false);
      b.endRow();
    }
    return b.finalize();
  };
  // At their own pace: about 11 rows a buffer, each at its sample
  const auto play = [](TablePtr t, bool check) {
    auto n = makeNode(std::move(t), Timing::FollowsParent);
    Fixture f;
    for(int64_t s = 0; s < int64_t(rows - 100) * 48; s += bufferSize)
    {
      f.run(*n, Fixture::tick(s, s + bufferSize, 0));
      if(!check)
        continue;
      // Hold: each value is that of the last valid row before it
      for(int c : {0, columns - 1})
        for(const auto& v : Fixture::out(*n, c))
        {
          const int64_t row = (s + v.timestamp) / 48;
          REQUIRE(ossia::convert<float>(v.value) == float(row / every * every));
        }
    }
    return n->scanned();
  };
  CHECK(play(make(false), false) == 0);
  // Each cell of a column looked at about once, not up to 2000 rows back per
  // tick and column
  CHECK(play(make(true), true) <= int64_t(2) * columns * rows);
}

// Loop turned on when the data has ended, more than a repetition ago: the
// data goes from past its end into the loop, as when Position is set. The row
// playing there is sent at once, whatever the repetitions skipped.
TEST_CASE(
    "Dataset node: Loop turned on past the end sends the row it lands on",
    "[dataset][playback][node][loop]")
{
  // 4 rows, 10 ms apart: one loop is 40 ms = 1920 samples
  const int64_t times[]{0, 10'000'000, 20'000'000, 30'000'000};
  const float values[]{0, 1, 2, 3};
  auto t = scalarTable(times, values);
  const int loops = GENERATE(1, 2, 7);
  INFO(loops);
  Fixture f;
  auto n = makeNode(t, Timing::Internal);
  // Half a loop and half a millisecond into the repetition: after row 2
  const int64_t end = loops * 1920 + 960 + 24;
  for(int64_t s = 0; s < end; s += 512)
    f.run(*n, Fixture::tick(s, std::min(end, s + 512)));
  n->set_loop(true);
  // 1 ms: no row is due
  f.run(*n, Fixture::tick(end, end + 48));
  const auto& d = Fixture::out(*n, 0);
  REQUIRE(d.size() == 1);
  CHECK(d[0].value == ossia::value{2.f});
  CHECK(d[0].timestamp == 0);
  CHECK(n->repetition() == loops);
  // The rows before it did not play in this tick
  dataset_node::Shown s;
  REQUIRE(n->shown.consume(s));
  CHECK(s.row == 2);
  CHECK(s.groupFirst == -1);
  // Row 3, at its sample
  f.run(*n, Fixture::tick(end + 48, end + 512));
  REQUIRE(Fixture::out(*n, 0).size() == 1);
  CHECK(Fixture::out(*n, 0)[0].value == ossia::value{3.f});
  CHECK(Fixture::out(*n, 0)[0].timestamp == 480 - 24 - 48);
}
