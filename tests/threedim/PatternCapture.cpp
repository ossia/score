// The capture of one shown pattern: settle, average, give up, and tell a
// frozen or a missing camera apart.

#include <Threedim/PatternCapture.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <random>
#include <vector>

using Threedim::CameraFrame;
using Threedim::PatternCapture;
using State = PatternCapture::State;
using Catch::Approx;

namespace
{
std::vector<float> uniform(int w, int h, float v)
{
  std::vector<float> f(std::size_t(w) * h * 4, v);
  for(std::size_t i = 3; i < f.size(); i += 4)
    f[i] = 1.f;
  return f;
}
}

TEST_CASE("A pattern capture settles, then averages the frames that follow", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 100.;
  o.frames = 2;
  o.rgb = true;
  c.begin(0., o);
  auto a = uniform(4, 2, 0.2f), b = uniform(4, 2, 0.4f);
  CHECK(c.feed(50., {a.data(), 4, 2}) == State::Settling);
  CHECK_FALSE(c.wantsFrame());
  CHECK(c.feed(100., {a.data(), 4, 2}) == State::Capturing);
  CHECK(c.accepted());
  CHECK(c.wantsFrame());
  CHECK(c.feed(110., {b.data(), 4, 2}) == State::Capturing);
  CHECK_FALSE(c.accepted());
  CHECK(c.feed(140., {b.data(), 4, 2}) == State::Done);
  CHECK(c.luminance().size() == 8);
  CHECK(c.luminance()[0] == Approx(0.3f));
  CHECK(c.rgb()[2] == Approx(0.3f));
  CHECK(c.mean() == Approx(0.3f));
  CHECK(c.latency() == Approx(100.));
}

TEST_CASE("A pattern capture takes a frame per new serial", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.frames = 2;
  c.begin(0., o);
  auto a = uniform(2, 2, 0.5f);
  CHECK(c.feed(0., {a.data(), 2, 2, 7}) == State::Capturing);
  CHECK(c.accepted());
  CHECK(c.feed(100., {a.data(), 2, 2, 7}) == State::Capturing);
  CHECK_FALSE(c.accepted());
  CHECK(c.feed(101., {a.data(), 2, 2, 8}) == State::Done);
}

TEST_CASE("A pattern capture fails when no frame comes", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 10.;
  o.timeoutMs = 200.;
  c.begin(0., o);
  CHECK(c.feed(20., {}) == State::Capturing);
  CHECK(c.feed(200., {}) == State::Capturing);
  CHECK(c.feed(221., {}) == State::NoFrame);
  CHECK(c.failed());
}

TEST_CASE("A pattern capture waits for a frame from when it first asks for one", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 400.;
  o.timeoutMs = 5000.;
  auto a = uniform(2, 2, 0.5f);
  c.begin(0., o);
  CHECK(c.feed(100., {}) == State::Settling);
  CHECK(c.feed(5500., {}) == State::Capturing);
  CHECK(c.feed(5520., {a.data(), 2, 2}) == State::Done);
}

TEST_CASE("A frozen camera does not pass for a new pattern", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.timeoutMs = 300.;
  o.requireChange = true;
  auto a = uniform(8, 8, 0.7f), b = uniform(8, 8, 0.1f);
  c.begin(0., o);
  REQUIRE(c.feed(0., {a.data(), 8, 8}) == State::Done);

  c.begin(100., o);
  CHECK(c.feed(100., {a.data(), 8, 8}) == State::Capturing);
  CHECK_FALSE(c.accepted());
  CHECK(c.feed(250., {a.data(), 8, 8}) == State::Capturing);
  CHECK(c.feed(250. + 40., {b.data(), 8, 8}) == State::Done);
  CHECK(c.latency() == Approx(190.));

  c.begin(1000., o);
  for(double t = 1000.; t < 1400.; t += 40.)
    c.feed(t, {b.data(), 8, 8});
  CHECK(c.state() == State::Unchanged);
}

namespace
{
//! Captures the dark image and the white one.
void lit(PatternCapture& c, std::vector<float> dark, std::vector<float> white, int w, int h)
{
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.level = PatternCapture::Level::Dark;
  c.begin(-1000., o);
  REQUIRE(c.feed(-1000., {dark.data(), w, h}) == State::Done);
  o.level = PatternCapture::Level::Rise;
  c.begin(-500., o);
  REQUIRE(c.feed(-500., {white.data(), w, h}) == State::Done);
}
}

TEST_CASE("A capture waiting for a darker frame measures the latency", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  auto bright = uniform(4, 4, 0.8f), dark = uniform(4, 4, 0.05f);
  lit(c, dark, bright, 4, 4);
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.level = PatternCapture::Level::Fall;
  c.begin(0., o);
  CHECK(c.feed(0., {bright.data(), 4, 4}) == State::Capturing);
  CHECK(c.feed(40., {bright.data(), 4, 4}) == State::Capturing);
  CHECK(c.feed(160., {dark.data(), 4, 4}) == State::Done);
  CHECK(c.latency() == Approx(160.));
}

TEST_CASE("The white waits for light, whatever was shown before", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  auto idle = uniform(4, 4, 0.6f), dark = uniform(4, 4, 0.05f), white = uniform(4, 4, 0.8f);
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.timeoutMs = 500.;
  o.level = PatternCapture::Level::Dark;
  c.begin(0., o);
  // The camera is late: this is the idle image, not the dark one.
  REQUIRE(c.feed(0., {idle.data(), 4, 4}) == State::Done);
  o.level = PatternCapture::Level::Rise;
  c.begin(40., o);
  CHECK(c.feed(40., {idle.data(), 4, 4}) == State::Capturing);
  CHECK(c.feed(80., {dark.data(), 4, 4}) == State::Capturing);
  CHECK(c.feed(120., {white.data(), 4, 4}) == State::Done);
  CHECK(c.luminance()[0] == Approx(0.8f));

  o.level = PatternCapture::Level::Dark;
  c.begin(200., o);
  REQUIRE(c.feed(200., {dark.data(), 4, 4}) == State::Done);
  o.level = PatternCapture::Level::Rise;
  c.begin(300., o);
  for(double t = 300.; t < 900.; t += 40.)
    c.feed(t, {dark.data(), 4, 4});
  CHECK(c.state() == State::Unchanged);
}

TEST_CASE("A pattern capture linearises, flags clipped pixels and a size change", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  const auto table = PatternCapture::gammaTable(2.f, 1025);
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.linearise = &table;
  o.clipLevel = 0.98f;
  auto a = uniform(2, 1, 0.5f);
  a[4] = 1.f;
  c.begin(0., o);
  REQUIRE(c.feed(0., {a.data(), 2, 1}) == State::Done);
  CHECK(c.luminance()[0] == Approx(0.25f).margin(1e-4));
  CHECK(c.clipped() == std::vector<uint8_t>{0, 1});

  auto b = uniform(3, 1, 0.5f);
  c.begin(10., o);
  CHECK(c.feed(50., {b.data(), 3, 1}) == State::SizeChanged);
}

TEST_CASE("Frames that never change time out as unchanged, not as missing", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.timeoutMs = 200.;
  o.requireChange = true;
  auto a = uniform(4, 4, 0.5f);
  c.begin(0., o);
  REQUIRE(c.feed(0., {a.data(), 4, 4}) == State::Done);
  c.begin(10., o);
  for(double t = 10.; t < 400. && !c.failed(); t += 16.7)
    c.feed(t, {a.data(), 4, 4});
  CHECK(c.state() == State::Unchanged);
}

TEST_CASE("Some patterns in a row may look the same to the camera", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.timeoutMs = 5000.;
  o.requireChange = true;
  o.unchanged = 2;
  auto a = uniform(4, 4, 0.5f), b = uniform(4, 4, 0.1f);
  double t = 0.;
  auto pattern = [&](std::vector<float>& f) {
    c.begin(t, o);
    const double from = t;
    for(; c.state() < State::Done; t += 16.7)
      c.feed(t, {f.data(), 4, 4});
    return t - from;
  };
  CHECK(pattern(a) < 100.);
  CHECK(pattern(a) < 1500.);
  REQUIRE(c.state() == State::Done);
  pattern(a);
  REQUIRE(c.state() == State::Done);
  pattern(b);
  REQUIRE(c.state() == State::Done);
  for(int i = 0; i < 2; i++)
  {
    pattern(b);
    REQUIRE(c.state() == State::Done);
  }
  pattern(b);
  CHECK(c.state() == State::Unchanged);
}

TEST_CASE("A capture can leave the first changed frame out of the average", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  auto bright = uniform(2, 2, 0.9f), mid = uniform(2, 2, 0.3f), dark = uniform(2, 2, 0.1f);
  lit(c, dark, bright, 2, 2);
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.level = PatternCapture::Level::Fall;
  o.discard = 1;
  c.begin(0., o);
  CHECK(c.feed(0., {bright.data(), 2, 2}) == State::Capturing);
  CHECK(c.feed(40., {mid.data(), 2, 2}) == State::Capturing);
  CHECK(c.accepted());
  CHECK(c.latency() == Approx(40.));
  CHECK(c.feed(80., {dark.data(), 2, 2}) == State::Done);
  CHECK(c.luminance()[0] == Approx(0.1f));
}

TEST_CASE("A slow camera's frame is not taken twice without a serial", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.frames = 2;
  o.discard = 1;
  auto mid = uniform(2, 2, 0.5f), dark = uniform(2, 2, 0.05f), dark2 = uniform(2, 2, 0.06f);
  c.begin(0., o);
  for(double t = 0.; t < 400. && c.state() != State::Done; t += 16.7)
    c.feed(t, {t < 67. ? mid.data() : t < 134. ? dark.data() : dark2.data(), 2, 2});
  REQUIRE(c.state() == State::Done);
  CHECK(c.luminance()[0] == Approx(0.055f));

  // A camera without noise.
  c.begin(1000., o);
  for(double t = 1000.; t < 2000. && c.state() != State::Done; t += 16.7)
    c.feed(t, {dark.data(), 2, 2});
  CHECK(c.state() == State::Done);
}

TEST_CASE("Darker is judged on the pixels that rose", "[threedim][capture]")
{
  PatternCapture c;
  c.reset();
  auto dark = uniform(10, 10, 0.17f);
  for(int i = 0; i < 20; i++)
    dark[i * 4] = dark[i * 4 + 1] = dark[i * 4 + 2] = 1.f;
  auto white = dark;
  for(int i = 20; i < 100; i++)
    white[i * 4] = white[i * 4 + 1] = white[i * 4 + 2] = 0.27f;
  lit(c, dark, white, 10, 10);
  PatternCapture::Options o;
  o.settleMs = 0.;
  o.level = PatternCapture::Level::Fall;
  c.begin(0., o);
  CHECK(c.feed(0., {white.data(), 10, 10}) == State::Capturing);
  CHECK(c.feed(40., {dark.data(), 10, 10}) == State::Done);
}

TEST_CASE("A pattern is told from what is not its inverse", "[threedim][capture]")
{
  // A camera whose response is not linear, on a surface lit unevenly.
  constexpr int n = 64 * 64;
  const float gamma = GENERATE(0.45f, 1.f, 2.2f);
  Threedim::LitPixels lit;
  for(int i = 0; i < n; i++)
  {
    lit.pixels.push_back(i);
    lit.dark.push_back(0.02f);
    lit.bright.push_back(0.3f + 0.5f * float(i % 64) / 64.f);
  }
  auto image = [&](auto&& value) {
    std::vector<float> v(n);
    for(int i = 0; i < n; i++)
      v[i] = lit.dark[i]
             + (lit.bright[i] - lit.dark[i]) * std::pow(float(value(i % 64, i / 64)), gamma);
    return v;
  };
  auto stripes = [&](int width, bool inverse) {
    return image([=](int x, int) { return float(((x / width) % 2 == 1) != inverse); });
  };
  auto wave = [&](int step) {
    return image([=](int x, int) {
      return 0.5 + 0.5 * std::cos(2. * M_PI * (x / 16. - step / 4.));
    });
  };
  using Threedim::mayBeInverse;
  CHECK(mayBeInverse(lit, stripes(8, false), stripes(8, true), false));
  CHECK_FALSE(mayBeInverse(lit, stripes(8, false), stripes(8, false), false));
  CHECK_FALSE(mayBeInverse(lit, stripes(8, false), stripes(4, true), false));
  CHECK_FALSE(mayBeInverse(lit, stripes(8, false), stripes(16, false), false));
  CHECK(mayBeInverse(lit, wave(0), wave(2), true));
  CHECK(mayBeInverse(lit, wave(1), wave(3), true));
  CHECK_FALSE(mayBeInverse(lit, wave(0), wave(1), true));
  CHECK_FALSE(mayBeInverse(lit, wave(0), wave(3), true));

  if(gamma == 1.f)
  {
    auto error = [&](std::vector<float> first) {
      const auto b = wave(1), c = wave(2), d = wave(3);
      return Threedim::quarterError(lit, {&first, &b, &c, &d});
    };
    auto with = [&](float part, const std::vector<float>& other) {
      auto v = wave(0);
      for(int i = 0; i < n; i++)
        v[i] += part * (other[i] - v[i]);
      return v;
    };
    CHECK(error(wave(0)) < 0.01f);
    CHECK(error(with(0.3f, wave(1))) > 0.15f);
    CHECK(error(with(0.3f, wave(2))) > 0.15f);
    CHECK(error(with(0.3f, wave(3))) > 0.15f);
    CHECK(error(with(0.3f, lit.bright)) > 0.1f);
    CHECK(error(with(0.3f, lit.dark)) > 0.1f);
  }

  // Most pixels are dim, noisy, and get light from the rest of the pattern.
  Threedim::LitPixels dim = lit;
  std::mt19937 rng{5};
  std::normal_distribution<float> noise{0.f, 0.012f};
  for(int i = 0; i < n; i++)
    if(i % 8 >= 3)
      dim.bright[i] = dim.dark[i] + 0.055f;
  auto wall = [&](std::vector<float> v) {
    for(int i = 0; i < n; i++)
    {
      if(i % 8 >= 3)
        v[i] = 0.02f + (v[i] - lit.dark[i]) / (lit.bright[i] - lit.dark[i]) * 0.055f
               + ((i / 8) % 2 ? 0.01f : -0.01f);
      v[i] += noise(rng);
    }
    return v;
  };
  CHECK(mayBeInverse(dim, wall(wave(0)), wall(wave(2)), true));
  CHECK_FALSE(mayBeInverse(dim, wall(wave(0)), wall(wave(1)), true));
  CHECK(mayBeInverse(dim, wall(stripes(8, false)), wall(stripes(8, true)), false));
  CHECK_FALSE(mayBeInverse(dim, wall(stripes(8, false)), wall(stripes(4, true)), false));

  // Out of focus: grey nearly everywhere.
  auto grey = [&](bool inverse) {
    return image([=](int x, int) { return (x % 2 == 1) != inverse ? 0.55f : 0.45f; });
  };
  CHECK(mayBeInverse(lit, grey(false), grey(true), false));
}
