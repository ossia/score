// Calibration maths on hostile or degenerate input: NaN through the
// photometric tables, invalid response fits, LED cabinet CSVs with huge
// rasters, duplicated XYZ samples, skewed screens, the slope constraint
// without links, points behind the projector, distortion in the pose solve,
// and RANSAC stopping once confident.

#include <Gfx/Calibration/Blending.hpp>
#include <Gfx/Calibration/EPnP.hpp>
#include <Gfx/Calibration/LedMapping.hpp>
#include <Gfx/Calibration/OffAxis.hpp>
#include <Gfx/Calibration/Photometric.hpp>
#include <Gfx/Calibration/PlaneFitting.hpp>
#include <Gfx/Calibration/ProjectorModel.hpp>
#include <Gfx/Calibration/Registration.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <ossia/math/safe_math.hpp>

#include <climits>
#include <cmath>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace ph = score::gfx::photometric;
using Catch::Approx;

namespace
{
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

ph::ColourMixing gridMixing(int N, auto&& truth)
{
  ph::ColourMixing m;
  for(int c = 0; c < 3; c++)
    for(int k = 0; k < N; k++)
      m.axis[c].push_back(std::pow(k / double(N - 1), 2.2));
  for(int b = 0; b < N; b++)
    for(int g = 0; g < N; g++)
      for(int r = 0; r < N; r++)
        m.shown.push_back(truth({m.axis[0][r], m.axis[1][g], m.axis[2][b]}));
  return m;
}

std::array<double, 3> dlp(const std::array<double, 3>& l)
{
  const double m = 0.5 * std::min({l[0], l[1], l[2]});
  return {l[0] + m, l[1] + m, l[2] + m};
}
}

TEST_CASE("photometric tables map NaN to a finite value", "[photometric][hardening]")
{
  ph::CameraResponse crf;
  crf.levels = 4;
  for(auto& g : crf.g)
    g = {-3., -2., -1., 0.};
  CHECK(ossia::safe_isfinite(crf.linear(0, kNaN)));
  CHECK(ossia::safe_isfinite(crf.linear(1, kInf)));
  CHECK(ossia::safe_isfinite(crf.linear(2, -kInf)));

  const ph::MonotoneCubic cubic({0., 0.5, 1.}, {0., 0.25, 1.});
  CHECK(cubic(kNaN) == 0.);
  CHECK(cubic(kInf) == 1.);
  CHECK(cubic(-kInf) == 0.);
  const ph::MonotoneCubic uneven({0., 0.5, 1.}, {0., 1.});
  CHECK(ossia::safe_isfinite(uneven(0.75)));

  const auto m = gridMixing(3, dlp);
  const auto f = m.forward({kNaN, 0.5, kInf});
  for(double v : f)
    CHECK(ossia::safe_isfinite(v));
  const auto inv = ph::MixingInverse::build(m, 9);
  REQUIRE(inv.valid());
  for(const auto& e : {std::array<double, 3>{kNaN, 0.2, 0.2}, {kInf, 0.1, 0.1}, {-kInf, kNaN, kInf}})
  {
    const auto l = inv(e);
    for(double v : l)
      CHECK(ossia::safe_isfinite(v));
  }
  std::array<double, 3> l;
  CHECK_FALSE(m.solve({kNaN, 0.1, 0.1}, l));
  const auto c = m.closest({kNaN, 0.2, 0.2});
  for(double v : c)
    CHECK(ossia::safe_isfinite(v));
}

TEST_CASE("compensationMatrix leaves the identity when it fails", "[photometric][hardening]")
{
  Eigen::Matrix3d M;
  M.setConstant(42.);
  CHECK_FALSE(ph::compensationMatrix(Eigen::Matrix3d::Identity(), {kInf, 1., 1.}, M));
  CHECK(M == Eigen::Matrix3d::Identity());
  M.setConstant(42.);
  CHECK_FALSE(ph::compensationMatrix(Eigen::Matrix3d::Zero(), {1., 1., 1.}, M));
  CHECK(M == Eigen::Matrix3d::Identity());
}

TEST_CASE("fitChannelResponse flags what it cannot fit", "[photometric][hardening]")
{
  const auto good = ph::fitChannelResponse({0.25, 0.5, 1.}, {0.05, 0.2, 1.});
  CHECK(good.valid);
  CHECK(good(0.5) == Approx(0.2).margin(1e-6));

  for(const auto& [x, m] :
      {std::pair<std::vector<double>, std::vector<double>>{{0.5, 1.}, {0.2, 0.}},
       {{0.5, 1.}, {0.2, -1.}},
       {{0.25, 0.5, 1.}, {0.1}},
       {{0.5, 1.}, {kNaN, 1.}},
       {{}, {}},
       {{1., 0.5}, {1., 0.5}}})
  {
    const auto r = ph::fitChannelResponse(x, m);
    CHECK_FALSE(r.valid);
    CHECK(r(0.3) == Approx(0.3));
    CHECK(r.inverse(0.3) == Approx(0.3).margin(1e-6));
  }
}

TEST_CASE("solveCameraResponse rejects short codes and skips zero exposures", "[photometric][hardening]")
{
  const std::vector<double> lnDt{std::log(0.), std::log(0.5), std::log(1.)};
  CHECK(ph::solveCameraResponse({1, 2}, 4, lnDt, 16, 10.).empty());
  CHECK(ph::solveCameraResponse({}, 0, lnDt, 1, 10.).empty());

  std::vector<int> Z;
  const int samples = 40;
  for(int i = 0; i < samples; i++)
  {
    const double E = 0.02 + 0.9 * i / double(samples);
    for(double dt : {0., 0.5, 1.})
      Z.push_back(std::clamp(int(std::lround(std::sqrt(E * dt) * 15.)), 0, 15));
  }
  const auto g = ph::solveCameraResponse(Z, samples, lnDt, 16, 10.);
  REQUIRE(g.size() == 16);
  for(double v : g)
    CHECK(ossia::safe_isfinite(v));
  CHECK(g[8] == 0.);
  for(int z = 1; z < 16; z++)
    CHECK(g[z] > g[z - 1]);
}

TEST_CASE("the gamut table bounds its grid", "[photometric][hardening]")
{
  const auto m5 = gridMixing(5, dlp);
  const auto inv = ph::MixingInverse::build(m5);
  REQUIRE(inv.valid());

  CHECK_FALSE(ph::MixingInverse::build(gridMixing(18, dlp)).valid());
  CHECK_FALSE(ph::MixingInverse::build(m5, 1000).valid());
  auto broken = m5;
  broken.shown[7][1] = kNaN;
  CHECK_FALSE(ph::MixingInverse::build(broken).valid());
  broken = m5;
  std::swap(broken.axis[0][1], broken.axis[0][2]);
  CHECK_FALSE(ph::MixingInverse::build(broken).valid());
}

TEST_CASE("a dark colour just out of gamut keeps its hue", "[photometric][hardening]")
{
  constexpr int N = 5, K = 33;
  ph::ColourMixing m;
  for(int c = 0; c < 3; c++)
    for(int k = 0; k < N; k++)
      m.axis[c].push_back(k / double(N - 1));
  for(int b = 0; b < N; b++)
    for(int g = 0; g < N; g++)
      for(int r = 0; r < N; r++)
        m.shown.push_back({0.1 * m.axis[0][r], m.axis[1][g], m.axis[2][b]});
  const double D = 1.06496;
  const auto inv = ph::MixingInverse::build(m, K, D);
  REQUIRE(inv.valid());
  auto node = [&](int j) { return D * j * j / double((K - 1) * (K - 1)); };
  const std::array<double, 3> e{node(10), node(7), 0.};
  REQUIRE(e[0] > 0.1);
  const auto shown = m.forward(inv(e));
  CHECK(shown[0] <= 0.1 + 1e-6);
  CHECK(shown[1] / shown[0] == Approx(e[1] / e[0]).epsilon(0.005));
}

TEST_CASE("LED cabinets: huge or non-finite CSV values are rejected", "[led][hardening]")
{
  namespace led = score::gfx::led;
  const std::string corners = " 0 0 0  1 0 0  0 -1 0  1 -1 0";
  std::string err;
  CHECK(led::parseModules("0 0 100000 100000" + corners, &err).empty());
  CHECK_FALSE(err.empty());
  CHECK(led::parseModules("1e300 0 10 10" + corners).empty());
  CHECK(led::parseModules("nan 0 10 10" + corners).empty());
  CHECK(led::parseModules("0 0 10 10 nan 0 0  1 0 0  0 -1 0  1 -1 0").empty());

  const auto distant = led::parseModules("65536 65536 65536 65536" + corners);
  REQUIRE(distant.size() == 1);
  const auto sz = led::rasterSize(distant);
  CHECK(sz[0] == led::maxRasterSide);
  CHECK(sz[1] == led::maxRasterSide);
  CHECK(led::rasterize(distant, sz[0], sz[1]).empty());
  CHECK(led::rasterize(distant, 100000, 10).empty());

  const auto offscreen = led::parseModules("-65532 -65532 65536 65536" + corners);
  REQUIRE(offscreen.size() == 1);
  const auto map = led::rasterize(offscreen, 8, 8);
  REQUIRE(map.size() == 8 * 8 * 4);
  CHECK(map[3] == 1.f);
  CHECK(map[4 * 8 * 4 + 3] == 0.f);

  const auto code = led::BlinkCode::make(INT_MAX);
  CHECK(code.bits <= 25);
  CHECK(code.count == 1 << 24);

  // One LED per column of a 4 x 4 picture, the last column dark
  const auto small = led::BlinkCode::make(3);
  std::vector<std::vector<float>> frames(small.frames(), std::vector<float>(16, 0.f));
  for(int k = 0; k < small.frames(); k++)
    for(int i = 0; i < 16; i++)
      if(i % 4 < 3 && small.on(k, i % 4))
        frames[k][i] = 1.f;
  auto cut = frames;
  cut[3].resize(4);
  CHECK(led::decode(small, cut, 4, 4, {}).empty());

  const auto without = led::decode(small, frames, 4, 4, {});
  CHECK(without.size() == 3);
  std::vector<float> positions(4, 1.f);
  const auto with = led::decode(small, frames, 4, 4, {}, &positions);
  REQUIRE(with.size() == 3);
  for(const auto& f : with)
    CHECK_FALSE(f.hasWorld);
  positions.resize(16 * 4, 1.f);
  const auto placed = led::decode(small, frames, 4, 4, {}, &positions);
  REQUIRE(placed.size() == 3);
  for(const auto& f : placed)
    CHECK(f.hasWorld);
}

TEST_CASE("viewer frustum: duplicated XYZ samples keep the render size sane", "[offaxis][hardening]")
{
  namespace oa = score::gfx::offaxis;
  const int W = 256, H = 128;
  std::vector<float> xyz(std::size_t(W) * H * 4);
  for(int v = 0; v < H; v++)
    for(int u = 0; u < W; u++)
    {
      float* p = xyz.data() + (std::size_t(v) * W + u) * 4;
      p[0] = float((u / 4) * 0.02 - 1.28);
      p[1] = float(0.64 - (v / 4) * 0.02);
      p[2] = -2.f;
      p[3] = 1.f;
    }
  const auto f = oa::fitViewerFrustum(xyz, W, H, oa::Vec3::Zero(), 0.01, 1.);
  INFO(f.error);
  REQUIRE(f.ok);
  CHECK(f.width < 1024);
  CHECK(f.height < 512);
  CHECK(f.width >= W / 4);

  std::vector<float> same(std::size_t(W) * H * 4, 0.f);
  for(std::size_t i = 0; i < same.size(); i += 4)
  {
    same[i + 2] = -2.f;
    same[i + 3] = 1.f;
  }
  same[2] = -2.5f;
  same[W * 4 + 2] = -3.f;
  same[W * 4 * 2 + 4 * 5] = 0.1f;
  const auto g = oa::fitViewerFrustum(same, W, H, oa::Vec3::Zero(), 0.01, 1e300);
  if(g.ok)
  {
    CHECK(g.width <= 16384);
    CHECK(g.height <= 16384);
  }
  else
    CHECK_FALSE(g.error.empty());

  CHECK_FALSE(oa::fitViewerFrustum(std::vector<float>(16), W, H, oa::Vec3::Zero(), 0.01, 1.).ok);
}

TEST_CASE("kooima: skewed corners give an orthonormal view", "[offaxis][hardening]")
{
  namespace oa = score::gfx::offaxis;
  const oa::Vec3 pa(-1., -1., -2.), pb(1., -1., -2.), pc(-0.6, 1., -2.3);
  const auto f = oa::kooima(pa, pb, pc, oa::Vec3::Zero());
  REQUIRE(f.ok);
  const Eigen::Matrix3d R = f.view(oa::Vec3::Zero()).topLeftCorner<3, 3>();
  CHECK((R * R.transpose() - Eigen::Matrix3d::Identity()).norm() < 1e-12);
  CHECK(R.determinant() == Approx(1.));
  CHECK(f.vr.dot(f.vu) == Approx(0.).margin(1e-12));
  CHECK(f.vn.dot((pb - pa).cross(pc - pa).normalized()) == Approx(1.));
}

TEST_CASE("constrainSlope holds the bound along a serpentine without links", "[blend][hardening]")
{
  namespace blend = score::gfx::blend;
  const int W = 64, H = 64;
  blend::Projector p;
  p.width = W;
  p.height = H;
  p.xyz.assign(std::size_t(W) * H * 4, 0.f);
  auto open = [&](int x, int y) {
    if(x % 2 == 0)
      return true;
    const bool gapAtBottom = (x / 2) % 2 == 0;
    return gapAtBottom ? y == H - 1 : y == 0;
  };
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
      if(open(x, y))
      {
        float* q = p.xyz.data() + (std::size_t(y) * W + x) * 4;
        q[0] = x * 0.01f;
        q[1] = y * 0.01f;
        q[3] = 1.f;
      }
  std::vector<blend::Projector> P{p};
  std::vector<std::vector<float>> f(1, std::vector<float>(std::size_t(W) * H, 1.f));
  f[0][std::size_t(H - 1) * W + (W - 2)] = 1e-3f;
  const std::vector<std::vector<blend::detail::Link>> links(1);
  blend::Options opt;
  const double slope = 2.;
  blend::detail::constrainSlope(f, P, links, slope, opt, false);

  double worst = 0.;
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      const int a = y * W + x;
      if(!p.valid(a))
        continue;
      for(int dy = -1; dy <= 1; dy++)
        for(int dx = -1; dx <= 1; dx++)
        {
          const int nx = x + dx, ny = y + dy;
          if(nx < 0 || ny < 0 || nx >= W || ny >= H || (dx == 0 && dy == 0))
            continue;
          const int b = ny * W + nx;
          if(!p.valid(b))
            continue;
          const double d = (p.point(a) - p.point(b)).norm();
          worst = std::max(
              worst, std::abs(std::log(f[0][a]) - std::log(f[0][b])) - slope * d);
        }
    }
  CHECK(worst < 1e-4);
  CHECK(f[0][0] == Approx(1.f));
  CHECK(f[0][std::size_t(H - 1) * W + (W - 2)] == Approx(1e-3f));
}

TEST_CASE("blend::compute refuses an XYZ map of the wrong size", "[blend][hardening]")
{
  namespace blend = score::gfx::blend;
  std::vector<blend::Projector> P(1);
  P[0].width = 4;
  P[0].height = 4;
  P[0].xyz.assign(8, 1.f);
  const auto r = blend::compute(P, {});
  CHECK(r.status.rfind("Failed", 0) == 0);
  REQUIRE(r.alpha.size() == 1);
  CHECK(r.alpha[0].size() == 16);
  CHECK(blend::sampleBilinear({}, 0, 0, 0.5, 0.5) == 0.f);
}

TEST_CASE("pinhole: a point behind the projector is not an inlier", "[procam][hardening]")
{
  namespace procam = score::gfx::procam;
  procam::Model m;
  m.fx = m.fy = 800.;
  m.cx = 320.;
  m.cy = 240.;
  std::vector<procam::Vec3> X{{0., 0., 2.}, {0.1, 0., 2.}, {0., 0., -2.}};
  std::vector<procam::Vec2> x(3);
  for(int i = 0; i < 2; i++)
    m.project(X[i], x[i]);
  CHECK(procam::rms(m, X, x, {0, 1}) == Approx(0.).margin(1e-9));
  CHECK(ossia::safe_isinf(procam::rms(m, X, x, {0, 1, 2})));
}

TEST_CASE("pose with fixed distortion starts from undistorted points", "[procam][hardening]")
{
  namespace procam = score::gfx::procam;
  procam::Model known;
  known.fx = known.fy = 500.;
  known.cx = 640.;
  known.cy = 400.;
  known.k1 = -0.25;
  known.k2 = 0.05;
  procam::Model truth = known;
  truth.R = Eigen::AngleAxisd(0.3, procam::Vec3(0.2, 1., 0.1).normalized()).toRotationMatrix();
  truth.t = procam::Vec3(0.2, -0.1, 3.);

  std::mt19937 rng{5};
  std::uniform_real_distribution<double> u(-1.5, 1.5);
  std::vector<procam::Vec3> X;
  std::vector<procam::Vec2> x;
  while(X.size() < 40)
  {
    const procam::Vec3 P(u(rng), u(rng), u(rng) * 0.5);
    procam::Vec2 p;
    if(!truth.project(P, p))
      continue;
    X.push_back(P);
    x.push_back(p);
  }
  for(std::size_t i = 0; i < x.size(); i++)
  {
    const procam::Vec3 c = truth.R * X[i] + truth.t;
    const procam::Vec2 n = known.normalise(x[i]);
    CHECK(n.x() == Approx(c.x() / c.z()).margin(1e-9));
    CHECK(n.y() == Approx(c.y() / c.z()).margin(1e-9));
  }

  procam::Options opt;
  opt.maxIterations = 0;
  const auto r = procam::solvePose(X, x, known, opt);
  REQUIRE(r.ok);
  CHECK(r.rms < 1e-6);
  CHECK((r.model.t - truth.t).norm() < 1e-6);

  const auto e = procam::solvePoseAny(X, x, known, opt);
  REQUIRE(e.ok);
  CHECK(e.rms < 1e-6);
}

TEST_CASE("registration RANSAC stops once confident", "[registration][hardening]")
{
  namespace reg = score::gfx::registration;
  std::mt19937 rng{9};
  std::uniform_real_distribution<double> u(-1., 1.);
  std::vector<Eigen::Vector3d> a, b;
  const Eigen::Matrix3d R = Eigen::AngleAxisd(0.4, Eigen::Vector3d::UnitY()).toRotationMatrix();
  for(int i = 0; i < 20000; i++)
  {
    const Eigen::Vector3d p(u(rng), u(rng), u(rng));
    a.push_back(p);
    b.push_back(R * p + Eigen::Vector3d(0.5, 0., 0.));
  }
  const auto r = reg::ransac(a, b, 1e-3, false);
  REQUIRE(r.ok);
  CHECK(r.inliers == 20000);
  CHECK(r.iterations < 20);
}

TEST_CASE("isotonic regression pools the violators", "[photometric]")
{
  const auto a = ph::isotonic({1., 3., 2., 4.}, {1., 1., 1., 1.});
  CHECK(a == std::vector<double>{1., 2.5, 2.5, 4.});
  const auto b = ph::isotonic({5., 1., 2.}, {1., 2., 1.});
  REQUIRE(b.size() == 3);
  for(double v : b)
    CHECK(v == Approx(9. / 4.));
  const auto c = ph::isotonic({2., 1.}, {0., 1.});
  REQUIRE(c.size() == 2);
  CHECK(ossia::safe_isfinite(c[0]));
  CHECK(c[0] <= c[1]);
  CHECK(ph::isotonic({1., 2.}, {1.}).size() == 2);
  CHECK(ph::psnr({0.}, {0., 1.}) == 0.);
}

TEST_CASE("viewer frustum covers what lies between its samples", "[offaxis][hardening]")
{
  namespace oa = score::gfx::offaxis;
  const int W = 1280, H = 720;
  std::vector<float> xyz(std::size_t(W) * H * 4);
  for(int v = 0; v < H; v++)
    for(int u = 0; u < W; u++)
    {
      float* p = xyz.data() + (std::size_t(v) * W + u) * 4;
      p[0] = float((u - W / 2) * 0.002);
      p[1] = float((H / 2 - v) * 0.002);
      p[2] = -2.f;
      p[3] = 1.f;
    }
  float* corner = xyz.data() + (std::size_t(H - 1) * W + W - 1) * 4;
  corner[0] = 1.6f;
  const auto f = oa::fitViewerFrustum(xyz, W, H, oa::Vec3::Zero(), 0.01, 1.);
  INFO(f.error);
  REQUIRE(f.ok);
  const Eigen::Matrix4d P = f.frustum.projection(0.1, 10.) * f.frustum.view(oa::Vec3::Zero());
  int outside = 0;
  for(std::size_t i = 0; i < std::size_t(W) * H; i++)
  {
    const oa::Vec3 X(xyz[i * 4], xyz[i * 4 + 1], xyz[i * 4 + 2]);
    const Eigen::Vector4d c = P * X.homogeneous();
    outside += std::abs(c.x()) > c.w() * (1. + 1e-5) || std::abs(c.y()) > c.w() * (1. + 1e-5);
  }
  CHECK(outside == 0);
}

TEST_CASE("a camera response with a low last code is not plausible", "[photometric][hardening]")
{
  ph::CameraResponse crf;
  crf.levels = 64;
  for(auto& g : crf.g)
    for(int z = 0; z < 64; z++)
      g.push_back(0.05 * z);
  CHECK(ph::plausibleResponse(crf, 1.));
  auto low = crf;
  low.g[1].back() = -800.;
  CHECK_FALSE(ph::plausibleResponse(low, 1.));
  low = crf;
  low.g[2][0] = kNaN;
  CHECK_FALSE(ph::plausibleResponse(low, 1.));
}

TEST_CASE("LED cabinets: byte order mark, decimal commas and bad lines", "[led][hardening]")
{
  namespace led = score::gfx::led;
  std::string err;
  const std::string row = "0 0 10 10  0 0 0  1 0 0  0 -1 0  1 -1 0";
  CHECK(led::parseModules("\xEF\xBB\xBF" + row, &err).size() == 1);
  CHECK(err.empty());
  CHECK(led::parseModules("x;y;w;h\n" + row, &err).size() == 1);
  CHECK(err.empty());

  const auto comma = led::parseModules("0;0;10;10;0,5;0;0;1,5;0;0;0,5;-1;0;1,5;-1;0", &err);
  REQUIRE(comma.size() == 1);
  CHECK(comma[0].tl.x() == Approx(0.5));
  CHECK(comma[0].br.x() == Approx(1.5));

  for(const std::string bad : {row + " 7", row + " oops", std::string("0 0 10 10 0 0 zero"),
                               std::string("cabinet two")})
  {
    err.clear();
    INFO(bad);
    CHECK(led::parseModules(row + "\n" + bad, &err).size() == 1);
    CHECK_FALSE(err.empty());
  }
}

TEST_CASE("LED screen: cabinets round a U share no single screen", "[led][hardening]")
{
  namespace led = score::gfx::led;
  auto cabinet = [](double angle) {
    led::Module m;
    m.w = m.h = 10;
    const Eigen::Vector3d n(std::sin(angle), 0., std::cos(angle));
    const Eigen::Vector3d r = Eigen::Vector3d::UnitY().cross(n);
    const Eigen::Vector3d c = -2. * n;
    m.tl = c - 0.5 * r + Eigen::Vector3d(0., 0.5, 0.);
    m.tr = c + 0.5 * r + Eigen::Vector3d(0., 0.5, 0.);
    m.bl = c - 0.5 * r - Eigen::Vector3d(0., 0.5, 0.);
    m.br = c + 0.5 * r - Eigen::Vector3d(0., 0.5, 0.);
    return m;
  };
  const auto arc = led::boundingScreen({cabinet(-1.4), cabinet(0.), cabinet(1.4)});
  CHECK(arc.single);
  const Eigen::Vector3d n = (arc.pb - arc.pa).cross(arc.pc - arc.pa).normalized();
  CHECK(n.z() > 0.99);
  CHECK((arc.pb - arc.pa).normalized().x() > 0.99);
  CHECK_FALSE(led::boundingScreen({cabinet(-2.), cabinet(0.), cabinet(2.)}).single);
}

namespace
{
namespace blend = score::gfx::blend;

//! A projector on the wall z = -2, centred on x, `scale` metres per pixel.
blend::Projector wall(double x, int W, int H, double scale = 0.005)
{
  blend::Projector p;
  p.width = W;
  p.height = H;
  p.xyz.resize(std::size_t(W) * H * 4);
  p.lum.assign(std::size_t(W) * H * 3, 0.5f);
  p.black.assign(std::size_t(W) * H * 3, 0.01f);
  for(int v = 0; v < H; v++)
    for(int u = 0; u < W; u++)
    {
      float* q = p.xyz.data() + (std::size_t(v) * W + u) * 4;
      q[0] = float(x + (u - W / 2) * scale);
      q[1] = float((H / 2 - v) * scale);
      q[2] = -2.f;
      q[3] = 1.f;
    }
  return p;
}
}

TEST_CASE("Blend: an unmeasured pixel does not darken the wall", "[blend][hardening]")
{
  const int W = 160, H = 100;
  auto maps = [&](bool damaged) {
    std::vector<blend::Projector> P{wall(-0.25, W, H), wall(0.25, W, H)};
    if(damaged)
      for(int c = 0; c < 3; c++)
      {
        P[0].lum[(30 * W + 40) * 3 + c] = 0.f;
        P[0].lum[(60 * W + 20) * 3 + c] = float(kNaN);
        P[1].lum[(30 * W + 100) * 3 + c] = 0.002f;
        P[1].black[(70 * W + 120) * 3 + c] = 0.4f;
      }
    blend::Options opt;
    opt.luminanceUniformity = true;
    opt.blackCompensation = true;
    opt.maxLogSlope = 0.;
    return blend::compute(P, opt);
  };
  const auto clean = maps(false), dusty = maps(true);
  REQUIRE(clean.status.starts_with("Done"));
  REQUIRE(dusty.status.starts_with("Done"));
  for(int i = 0; i < 2; i++)
    for(int k : {50 * W + 80, 10 * W + 150, 90 * W + 10})
    {
      CHECK(clean.alpha[i][k] > 0.1f);
      CHECK(dusty.alpha[i][k] == Approx(clean.alpha[i][k]).epsilon(0.02));
      CHECK(dusty.beta[i][k] == Approx(clean.beta[i][k]).margin(0.005));
    }
}

TEST_CASE("Blend: a point is found on a map of uneven density", "[blend][hardening]")
{
  // Pixels 2 mm apart in front, growing to 20 cm along a grazing side wall.
  blend::Projector p = wall(0., 256, 128, 0.002);
  for(int v = 0; v < 128; v++)
    for(int u = 200; u < 256; u++)
    {
      float* q = p.xyz.data() + (std::size_t(v) * 256 + u) * 4;
      const double t = u - 199;
      q[0] = float((199 - 128) * 0.002);
      q[2] = float(-2. + 0.002 * t * t);
      q[1] = float((64 - v) * 0.002 * (1. + 0.05 * t));
    }
  const blend::Reprojector r(p);
  int missed = 0, wrong = 0;
  for(int v = 2; v < 126; v += 3)
    for(int u = 2; u < 254; u += 3)
    {
      // At the crease itself the map has no derivative to follow.
      if(std::abs(u - 200) < 5)
        continue;
      blend::Vec2 px;
      if(!r.find(p.point(v * 256 + u), px))
        missed++;
      else
        wrong += (px - blend::Vec2(u, v)).norm() > 0.6;
    }
  CHECK(missed == 0);
  CHECK(wrong == 0);
  blend::Vec2 px;
  CHECK_FALSE(r.find({3., 3., 3.}, px));
}

TEST_CASE("Blend: with no slope allowed each lit area takes its extremum", "[blend][hardening]")
{
  const int W = 40, H = 20;
  auto p = wall(0., W, H);
  for(int y = 0; y < H; y++)
    p.xyz[(std::size_t(y) * W + 20) * 4 + 3] = 0.f;
  const std::vector<blend::Projector> P{p};
  const std::vector<std::vector<blend::detail::Link>> links(1);
  for(bool upper : {false, true})
  {
    std::vector<std::vector<float>> f(1, std::vector<float>(W * H, 0.5f));
    f[0][5 * W + 5] = upper ? 0.9f : 0.1f;
    f[0][5 * W + 30] = upper ? 0.7f : 0.3f;
    blend::detail::constrainSlope(f, P, links, 0., {}, upper);
    CHECK(f[0][19 * W] == (upper ? 0.9f : 0.1f));
    CHECK(f[0][19 * W + 39] == (upper ? 0.7f : 0.3f));
  }
}

TEST_CASE("Blend: one projector alone keeps its light", "[blend][hardening]")
{
  std::vector<blend::Projector> P{wall(0., 32, 32)};
  blend::Options opt;
  opt.luminanceUniformity = true;
  for(bool perChannel : {false, true})
  {
    opt.perChannel = perChannel;
    const auto r = blend::compute(P, opt);
    REQUIRE(r.status == "Done");
    CHECK(r.whiteTarget == Approx(0.51f).epsilon(0.01));
    CHECK(r.alpha[0][(16 * 32 + 16) * r.channels] == Approx(1.f).epsilon(0.01));
  }

  for(std::size_t i = 3; i < P[0].xyz.size(); i += 4)
    P[0].xyz[i] = 0.f;
  CHECK(blend::compute(P, opt).whiteTarget == 0.f);
}

TEST_CASE("Blend: a link holds in both directions", "[blend][hardening]")
{
  const std::vector<blend::Projector> P{wall(0., 40, 20), wall(0., 20, 10, 0.01)};
  std::vector<std::vector<blend::detail::Link>> links(2);
  const uint32_t fine = 10 * 40 + 20, coarse = 5 * 20 + 10;
  links[0].push_back({fine, coarse, 1});
  for(bool upper : {false, true})
    for(int dark : {0, 1})
    {
      std::vector<std::vector<float>> f{
          std::vector<float>(40 * 20, 0.5f), std::vector<float>(20 * 10, 0.5f)};
      f[dark][dark ? coarse : fine] = upper ? 0.8f : 0.2f;
      blend::detail::constrainSlope(f, P, links, 2., {}, upper);
      CHECK(f[0][fine] == Approx(upper ? 0.8f : 0.2f));
      CHECK(f[1][coarse] == Approx(upper ? 0.8f : 0.2f));
    }
}

TEST_CASE("Blend: links do not carry a dark spot along half a pixel of offset", "[blend][hardening]")
{
  // The second projector's pixels are half a pixel to the right of the first's:
  // each point is as near to two pixels of the other.
  const int W = 200, H = 40;
  auto target = [&](double shift) {
    std::vector<blend::Projector> P{wall(0., W, H), wall(shift, W, H)};
    for(int c = 0; c < 3; c++)
      P[0].lum[(20 * W + 100) * 3 + c] = 0.45f;
    blend::Options opt;
    opt.luminanceUniformity = true;
    opt.maxLogSlope = 0.5;
    const auto r = blend::compute(P, opt);
    double sum = 0.;
    for(int i = 0; i < 2; i++)
      for(float a : r.alpha[i])
        sum += a;
    return sum / (W * H);
  };
  const double aligned = target(0.), offset = target(0.0025);
  INFO("mean " << aligned << " aligned, " << offset << " offset");
  CHECK(offset > 0.98 * aligned);
}

TEST_CASE("Blend: an area cut off by unlit pixels is filled from the rest", "[blend][hardening]")
{
  // Columns: measured, not measured, unlit, not measured
  const int W = 60, H = 20;
  std::vector<blend::Projector> P{wall(0., W, H)};
  for(int y = 0; y < H; y++)
    for(int x = 10; x < W; x++)
    {
      const std::size_t k = std::size_t(y) * W + x;
      if(x >= 30 && x < 34)
        P[0].xyz[k * 4 + 3] = 0.f;
      for(int c = 0; c < 3; c++)
        P[0].lum[k * 3 + c] = 0.f;
    }
  blend::Options opt;
  opt.luminanceUniformity = true;
  opt.maxLogSlope = 0.;
  const auto r = blend::compute(P, opt);
  REQUIRE(r.status == "Done");
  CHECK(r.whiteTarget == Approx(0.51f).epsilon(0.01));
}

TEST_CASE("Blend: projectors without a common colour are refused", "[blend][hardening]")
{
  const int W = 64, H = 48;
  std::vector<blend::Projector> P{wall(-0.1, W, H), wall(0.1, W, H)};
  for(int i = 0; i < 2; i++)
    for(std::size_t k = 0; k < P[i].lum.size(); k++)
      P[i].lum[k] = int(k % 3) == i ? 0.5f : 0.f;
  blend::Options opt;
  opt.luminanceUniformity = true;
  for(bool perChannel : {false, true})
  {
    opt.perChannel = perChannel;
    CHECK(blend::compute(P, opt).status.starts_with("Failed"));
  }

  // Yellow and cyan share the green
  for(std::size_t k = 0; k < P[0].lum.size(); k++)
  {
    P[0].lum[k] = k % 3 == 2 ? 0.f : 0.5f;
    P[1].lum[k] = k % 3 == 0 ? 0.f : 0.5f;
  }
  for(bool perChannel : {false, true})
  {
    opt.perChannel = perChannel;
    const auto r = blend::compute(P, opt);
    CHECK(r.status == "Done");
    CHECK(r.whiteTarget > 0.01f);
    CHECK(ossia::safe_isfinite(r.whiteTarget));
    for(const auto& alpha : r.alpha)
      for(float a : alpha)
        REQUIRE(ossia::safe_isfinite(a));
  }
}

TEST_CASE("a bracket that ignores the exposure gives no response", "[photometric][hardening]")
{
  const std::vector<double> lnDt{std::log(1.), std::log(2.), std::log(4.), std::log(8.)};
  std::mt19937 rng{4};
  std::uniform_int_distribution<int> noise(-1, 1);
  std::vector<int> same, noisy, real;
  for(int i = 0; i < 200; i++)
    for(double t : lnDt)
    {
      same.push_back(40 + i % 50);
      noisy.push_back(40 + i % 50 + noise(rng));
      real.push_back(std::clamp(
          int(std::lround(255. * std::pow(std::exp(t) * (i + 1) / 800., 1. / 2.2))), 0, 255));
    }
  CHECK(ph::solveCameraResponse(same, 200, lnDt, 256, 50.).empty());
  CHECK(ph::solveCameraResponse(noisy, 200, lnDt, 256, 50.).empty());
  CHECK(ph::solveCameraResponse(real, 200, lnDt, 256, 50.).size() == 256);
}

TEST_CASE("procam::solve: wrong pairs do not hide the relief", "[procam][hardening]")
{
  // A shallow corner, a quarter of the pixels decoded wrong
  namespace procam = score::gfx::procam;
  procam::Model truth;
  truth.fx = truth.fy = 900.;
  truth.cx = 320.;
  truth.cy = 200.;
  truth.t = {0., 0., 3.};
  std::mt19937 rng{8};
  std::uniform_real_distribution<double> u(-1., 1.);
  std::normal_distribution<double> g(0., 0.001);
  std::vector<procam::Vec3> X;
  std::vector<procam::Vec2> x;
  for(int i = 0; i < 800; i++)
  {
    const double a = 0.9 * u(rng), b = 0.6 * u(rng);
    const procam::Vec3 P(a, b, -0.35 * std::abs(a));
    procam::Vec2 p;
    REQUIRE(truth.project(P, p));
    X.push_back(P + procam::Vec3(g(rng), g(rng), g(rng)));
    if(i % 4 == 0)
      p = {320. + 320. * u(rng), 200. + 200. * u(rng)};
    x.push_back(p);
  }
  procam::Options opt;
  opt.ransac = true;
  opt.ransacThreshold = 4.;
  const auto r = procam::solve(X, x, opt);
  INFO(r.error);
  REQUIRE(r.ok);
  CHECK(r.model.fx == Approx(truth.fx).epsilon(0.02));
  CHECK((r.model.position() - truth.position()).norm() < 0.05);
}

TEST_CASE("viewer frustum: a large map that repeats its points", "[offaxis][hardening]")
{
  namespace oa = score::gfx::offaxis;
  const int W = 2560, H = 1440;
  std::vector<float> xyz(std::size_t(W) * H * 4);
  for(int v = 0; v < H; v++)
    for(int u = 0; u < W; u++)
    {
      float* p = xyz.data() + (std::size_t(v) * W + u) * 4;
      p[0] = float((u / 2 - W / 4) * 0.002);
      p[1] = float((H / 4 - v / 2) * 0.002);
      p[2] = -2.f;
      p[3] = 1.f;
    }
  const auto f = oa::fitViewerFrustum(xyz, W, H, oa::Vec3::Zero(), 0.01, 1.);
  INFO(f.error);
  REQUIRE(f.ok);
  CHECK(f.width == Approx(W / 2).epsilon(0.02));
  CHECK(f.height == Approx(H / 2).epsilon(0.02));
}

TEST_CASE("planes: a line is no plane, and a plane keeps its inliers", "[planes][hardening]")
{
  namespace planes = score::gfx::planes;
  std::vector<Eigen::Vector3d> line;
  std::vector<int> all;
  for(int i = 0; i < 200; i++)
  {
    line.emplace_back(0.3 + 0.01 * i, 1.7 - 0.02 * i, 0.1 + 0.005 * i);
    all.push_back(i);
  }
  planes::Plane p;
  CHECK_FALSE(planes::fitPlane(line, {0, 1, 2}, p));
  CHECK_FALSE(planes::fitPlane(line, all, p));
  CHECK(planes::fitPlanes(line, Eigen::Vector3d::Zero(), {}).empty());

  std::mt19937 rng{6};
  std::uniform_real_distribution<double> u(-1., 1.);
  for(uint32_t seed = 0; seed < 20; seed++)
  {
    std::vector<Eigen::Vector3d> cloud;
    for(int i = 0; i < 120; i++)
      cloud.emplace_back(u(rng), u(rng), 0.05 * u(rng));
    planes::Options opt;
    opt.minInliers = 60;
    opt.seed = seed;
    for(const auto& q : planes::fitPlanes(cloud, {0., 0., 5.}, opt))
      CHECK(q.inliers >= opt.minInliers);
  }
}

TEST_CASE("An exception in a blend thread reaches the caller", "[blend][hardening]")
{
  CHECK_THROWS_AS(
      blend::detail::parallelFor(8, 4, [](int i) {
        if(i == 5)
          throw std::bad_alloc{};
      }),
      std::bad_alloc);
}

TEST_CASE("Blend threads: every row once, nested loops in place", "[blend][hardening]")
{
  for(int n : {0, 1, 15, 16, 17, 100})
  {
    std::vector<int> seen(n, 0);
    blend::detail::parallelRows(n, 4, [&](int from, int to) {
      for(int y = from; y < to; y++)
        seen[y]++;
    });
    CHECK(seen == std::vector<int>(n, 1));
  }

  std::vector<int> outside(4, 0);
  blend::detail::parallelFor(4, 4, [&](int i) {
    const auto id = std::this_thread::get_id();
    blend::detail::parallelFor(
        8, 0, [&](int) { outside[i] += std::this_thread::get_id() != id; });
  });
  CHECK(outside == std::vector<int>(4, 0));
  CHECK_FALSE(blend::detail::inParallelFor());
}
