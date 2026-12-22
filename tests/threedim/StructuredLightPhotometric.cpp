// Structured Light Calibration photometric phases on a simulated bench: an
// 8-bit camera with a non-power response whose exposure follows the Camera
// exposure outlet, a projector with a different gamma per channel and primary
// crosstalk, on a pink striped fabric. The run recovers the camera response,
// the projector response, and the surface compensation; the saved files then
// drive a simulated compensated projection. A camera response that does not
// rise with the codes is rejected.

#include <Gfx/Calibration/ProjectorModel.hpp>
#include <Gfx/Graph/PhotometricMaps.hpp>
#include <Gfx/Window/CalibrationSet.hpp>
#include <Threedim/StructuredLightCore.hpp>
#include <Threedim/StructuredLightSession.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <utility>
#include <vector>

using Threedim::StructuredLightSession;
namespace procam = score::gfx::procam;
namespace ph = score::gfx::photometric;
namespace sl = Threedim::sl;
using Core = Threedim::StructuredLightCore;

namespace
{
constexpr int PW = 320, PH = 200;
constexpr int CW = 400, CH = 240;
constexpr float captureExposure = 100.f;
const double projGamma[3] = {2.0, 2.4, 2.2};
const double ambient[3] = {0.01, 0.01, 0.015};
bool dimMixtures = false;

//! A picture mode that boosts the primaries, acting on the input codes:
//! mixtures are dimmed, white to 0.6.
void mixLight(const Eigen::Vector3d& code, Eigen::Vector3d& light)
{
  if(dimMixtures && code.maxCoeff() > 0.)
    light *= 1. - 0.4 * code.minCoeff() / code.maxCoeff();
}

double cameraCurve(int c, double x)
{
  x = std::clamp(x, 0., 1.);
  const double a = 0.55 + 0.05 * c;
  return a * std::pow(x, 0.4) + (1. - a) * std::pow(x, 1.6);
}

double projectorLight(int c, double code)
{
  return 0.97 * std::pow(code, projGamma[c]) + 0.03 * code;
}

procam::Model projector()
{
  procam::Model m;
  m.fx = m.fy = 300.;
  m.cx = 159.5;
  m.cy = 99.5;
  const Eigen::Matrix3d flip = Eigen::Vector3d(1., -1., -1.).asDiagonal();
  m.R = flip.transpose();
  m.t = -m.R * Eigen::Vector3d(0., 1.2, 0.);
  return m;
}

bool hit(const Eigen::Vector3d& o, const Eigen::Vector3d& d, Eigen::Vector3d& p)
{
  double best = 1e9;
  if(d.z() < 0.)
    best = (-2. - o.z()) / d.z();
  if(d.y() < 0.)
    best = std::min(best, (0.75 - o.y()) / d.y());
  if(best > 1e8)
    return false;
  p = o + best * d;
  return true;
}

Eigen::Vector3d fabric(const Eigen::Vector3d& p)
{
  Eigen::Vector3d r(0.95, 0.62, 0.70);
  if(int(std::floor(p.x() / 0.12)) % 2)
    r *= 0.7;
  if(p.x() > 0.3 && p.y() > 1.3)
    r = Eigen::Vector3d(0.55, 0.65, 0.9);
  return r;
}

struct Bench
{
  procam::Model proj = projector();
  Eigen::Matrix3d mix;
  Eigen::Matrix4d worldFromCamera = Eigen::Matrix4d::Identity();
  double fx = 260., fy = 260., cx = 199.5, cy = 119.5;
  std::vector<Eigen::Vector3d> world;
  std::vector<uint8_t> has;
  std::vector<float> image, positions;
  float exposure{captureExposure};
  float minExposure{0.f}, maxExposure{1e6f};
  bool readsBack{};
  bool ignoreExposure{};

  Bench()
  {
    mix << 0.80, 0.10, 0.02, 0.12, 0.85, 0.08, 0.03, 0.10, 0.75;
    const Eigen::Matrix3d flip = Eigen::Vector3d(1., -1., -1.).asDiagonal();
    worldFromCamera.topLeftCorner<3, 3>() = flip;
    worldFromCamera.topRightCorner<3, 1>() = Eigen::Vector3d(0., 1.3, 0.3);
    world.resize(CW * CH);
    has.assign(CW * CH, 0);
    image.assign(CW * CH * 4, 0.f);
    positions.assign(CW * CH * 4, 0.f);
    const Eigen::Vector3d o = worldFromCamera.topRightCorner<3, 1>();
    for(int y = 0; y < CH; y++)
      for(int x = 0; x < CW; x++)
      {
        const Eigen::Vector3d d = flip * Eigen::Vector3d((x - cx) / fx, (y - cy) / fy, 1.);
        Eigen::Vector3d p;
        if(!hit(o, d, p))
          continue;
        const int i = y * CW + x;
        world[i] = p;
        has[i] = 1;
        const Eigen::Vector3d pc = flip * (p - o);
        positions[i * 4 + 0] = float(pc.x());
        positions[i * 4 + 1] = float(pc.y());
        positions[i * 4 + 2] = float(pc.z());
        positions[i * 4 + 3] = 1.f;
      }
  }

  double vignette(double u, double v) const
  {
    const double dx = (u - proj.cx) / PW, dy = (v - proj.cy) / PH;
    return 1. - 0.5 * (dx * dx + dy * dy);
  }

  //! Linear light the camera sees at pixel i for projector light `light` (rgb).
  Eigen::Vector3d seen(int i, const Eigen::Vector3d& light, double u, double v) const
  {
    return Eigen::Vector3d(ambient[0], ambient[1], ambient[2])
           + 0.8 * vignette(u, v) * fabric(world[i]).cwiseProduct(mix * light);
  }

  void render(const uint8_t* pattern, int pw, int ph)
  {
    const double e = ignoreExposure ? 1. : exposure / captureExposure;
    for(int i = 0; i < CW * CH; i++)
    {
      Eigen::Vector3d L(ambient[0], ambient[1], ambient[2]);
      Eigen::Vector2d px;
      if(has[i] && pattern && proj.project(world[i], px))
      {
        const int u = int(std::floor(px.x() + 0.5)), v = int(std::floor(px.y() + 0.5));
        if(u >= 0 && v >= 0 && u < pw && v < ph)
        {
          const uint8_t* q = pattern + (std::size_t(v) * pw + u) * 4;
          Eigen::Vector3d light;
          for(int c = 0; c < 3; c++)
            light[c] = projectorLight(c, q[c] / 255.);
          mixLight(Eigen::Vector3d(q[0], q[1], q[2]) / 255., light);
          L = seen(i, light, u, v);
        }
      }
      for(int c = 0; c < 3; c++)
        image[i * 4 + c] = std::round(255.f * float(cameraCurve(c, L[c] * e))) / 255.f;
      image[i * 4 + 3] = 1.f;
    }
  }
};

bool run(
    StructuredLightSession& session, const StructuredLightSession::Settings& s,
    const StructuredLightSession::Run& r, Bench& b, int* exposureChanges)
{
  double now = 1000.;
  StructuredLightSession::Events ev;
  auto apply = [&] {
    if(ev.exposure)
    {
      b.exposure = *ev.exposure;
      (*exposureChanges)++;
    }
  };
  if(!session.start(s, r, now, ev))
    return false;
  apply();
  int shownVersion = -1;
  float shownExposure = -1.f;
  const auto applied = [&] { return std::clamp(b.exposure, b.minExposure, b.maxExposure); };
  for(int i = 0; i < 60000 && session.running(); i++)
  {
    const auto& d = session.image(0);
    if(d.version != shownVersion || b.exposure != shownExposure)
    {
      const float asked = std::exchange(b.exposure, applied());
      b.render(d.rgba.data(), d.width, d.height);
      b.exposure = asked;
      shownVersion = d.version;
      shownExposure = b.exposure;
    }
    StructuredLightSession::Frame f;
    if(b.readsBack)
      f.exposure = applied();
    if(session.wantsCamera())
      f.camera = {b.image.data(), CW, CH};
    if(session.wantsPositions())
    {
      f.positions = b.positions.data();
      f.positionsWidth = CW;
      f.positionsHeight = CH;
    }
    now += 16.7;
    ev = {};
    session.tick(s, now, f, ev);
    apply();
    if(ev.done)
      return true;
  }
  return false;
}

StructuredLightSession::Settings settings(const Bench& b)
{
  StructuredLightSession::Settings s;
  s.projectorWidth = PW;
  s.projectorHeight = PH;
  s.mode = StructuredLightSession::DepthCamera;
  s.worldFromCamera = procam::toColumnMajor(b.worldFromCamera);
  s.cameraIntrinsics = {float(b.fx), float(b.fy), float(b.cx), float(b.cy)};
  s.settleMs = 50;
  s.frames = 1;
  s.holeRadius = 4;
  s.surface = StructuredLightSession::RawMeasured;
  s.responseLevels = 8;
  s.compensation = true;
  s.exposureSettleMs = 100;
  s.captureExposure = captureExposure;
  return s;
}

std::vector<float> bracket()
{
  return {12.5f, 25.f, 50.f, 100.f, 200.f, 400.f, 800.f};
}

void tickOnce(StructuredLightSession& session, const StructuredLightSession::Settings& s)
{
  StructuredLightSession::Events ev;
  session.tick(s, 1e9, {}, ev);
}
}

TEST_CASE("Structured light: camera response, projector response and compensation", "[threedim][structuredlight][photometric]")
{
  Bench b;
  StructuredLightSession session;
  auto s = settings(b);
  s.cameraGamma = 2.2f;
  QTemporaryDir autoDir;
  StructuredLightSession::Run run_;
  run_.exposures = bracket();
  run_.autoSave = autoDir.filePath("auto");

  int changes = 0;
  REQUIRE(run(session, s, run_, b, &changes));
  tickOnce(session, s);
  INFO(session.status());
  for(const char* f : {"auto.json", "auto.xyz.pfm", "auto.response.json", "auto.comp.json",
                       "auto.crf.json"})
    CHECK(QFile::exists(autoDir.filePath(f)));
  CHECK(b.exposure == captureExposure);
  CHECK(changes >= 8);

  REQUIRE(session.results().size() == 1);
  const auto* r = session.results()[0].get();
  REQUIRE(r->crf);
  REQUIRE(r->response);

  // Camera response: radiance ratios against the true curve.
  double crfErr = 0.;
  for(int c = 0; c < 3; c++)
    for(double v = 0.1; v <= 0.9; v += 0.05)
    {
      auto inv = [&](double t) {
        double lo = 0., hi = 1.;
        for(int it = 0; it < 60; it++)
          (cameraCurve(c, 0.5 * (lo + hi)) < t ? lo : hi) = 0.5 * (lo + hi);
        return 0.5 * (lo + hi);
      };
      const double truth = inv(v) / inv(0.5);
      const double est = r->crf->linear(c, v) / r->crf->linear(c, 0.5);
      crfErr = std::max(crfErr, std::abs(est / truth - 1.));
    }
  INFO("camera response: max radiance ratio error " << crfErr);
  CHECK(crfErr < 0.06);

  // Projector response through the recovered camera response.
  double respErr = 0.;
  for(int c = 0; c < 3; c++)
    for(int i = 0; i <= 20; i++)
    {
      const double t = i / 20.;
      respErr = std::max(
          respErr, std::abs((*r->response).channels[c](t) - projectorLight(c, t)));
    }
  const auto g = session.measuredGamma();
  INFO("measured gamma " << g[0] << " " << g[1] << " " << g[2] << ", max response error "
                         << respErr << ", additivity " << r->response->additivityError);
  CHECK(std::abs(g[0] - 2.0) < 0.2);
  CHECK(std::abs(g[1] - 2.4) < 0.2);
  CHECK(std::abs(g[2] - 2.2) < 0.2);
  CHECK(respErr < 0.04);
  CHECK(r->compScale > 0.f);

  QTemporaryDir dir;
  session.save(dir.filePath("room"));
  tickOnce(session, s);
  INFO(session.status());
  for(const char* f : {"room.crf.json", "room.response.json", "room.response.cube",
                       "room.comp.json", "room.comp0.pfm", "room.compoffset.pfm"})
    CHECK(QFile::exists(dir.filePath(f)));

  const auto table = score::gfx::loadResponseTable(dir.filePath("room.response.json"));
  const auto cube = score::gfx::loadResponseTable(dir.filePath("room.response.cube"));
  const auto comp = score::gfx::loadCompensation(dir.filePath("room.comp.json"));
  REQUIRE(table.valid());
  REQUIRE(cube.valid());
  REQUIRE(comp.valid());
  CHECK(cube.size == table.size);
  CHECK(cube.inverse[512 * 3 + 1] == Catch::Approx(table.inverse[512 * 3 + 1]).margin(1e-5));
  auto encode = [&](int c, double t) {
    const double f = std::clamp(t, 0., 1.) * (table.size - 1);
    const int i0 = std::min(int(f), table.size - 2);
    const double a = f - i0;
    return table.inverse[i0 * 3 + c] * (1. - a) + table.inverse[(i0 + 1) * 3 + c] * a;
  };

  // A compensated projection as the multi-window output computes it:
  // code = encode(M c + o), against the same content projected as is
  // (code = c ^ (1 / 2.2) of the linear content c).
  struct Sample
  {
    Eigen::Vector3d before, after, target;
  };
  std::vector<Sample> samples;
  const Eigen::Matrix4d Wp = b.proj.worldFromLocal();
  for(int v = 10; v < PH - 10; v += 3)
    for(int u = 10; u < PW - 10; u += 3)
    {
      Eigen::Vector3d X;
      if(!hit(
             Wp.topRightCorner<3, 1>(),
             Wp.topLeftCorner<3, 3>()
                 * Eigen::Vector3d((u - b.proj.cx) / b.proj.fx, (v - b.proj.cy) / b.proj.fy, 1.),
             X))
        continue;
      Eigen::Vector2d cpx;
      const Eigen::Matrix4d Cw = b.worldFromCamera.inverse();
      const Eigen::Vector3d xc = (Cw * X.homogeneous()).head<3>();
      if(xc.z() <= 0.)
        continue;
      const int cxp = int(std::lround(b.fx * xc.x() / xc.z() + b.cx));
      const int cyp = int(std::lround(b.fy * xc.y() / xc.z() + b.cy));
      if(cxp < 0 || cyp < 0 || cxp >= CW || cyp >= CH)
        continue;
      const int ci = cyp * CW + cxp;
      if(!b.has[ci] || (b.world[ci] - X).norm() > 0.01)
        continue;
      const Eigen::Vector3d c(
          0.2 + 0.6 * u / double(PW), 0.2 + 0.6 * v / double(PH), 0.5 + 0.3 * std::sin(u * 0.05));
      const std::size_t k = std::size_t(v) * PW + u;
      Eigen::Vector3d p;
      for(int a = 0; a < 3; a++)
      {
        const float* row = comp.rows[a].data.data() + k * 4;
        p[a] = std::clamp(row[0] * c[0] + row[1] * c[1] + row[2] * c[2] + row[3], 0., 1.);
      }
      Eigen::Vector3d lightAfter, lightBefore;
      for(int a = 0; a < 3; a++)
      {
        lightAfter[a] = projectorLight(a, encode(a, p[a]));
        lightBefore[a] = projectorLight(a, std::pow(c[a], 1. / 2.2));
      }
      samples.push_back({b.seen(ci, lightBefore, u, v), b.seen(ci, lightAfter, u, v), c});
    }
  REQUIRE(samples.size() > 1000);
  auto score = [&](bool after, double& psnr, double& dE) {
    Eigen::Vector3d num = Eigen::Vector3d::Zero(), den = Eigen::Vector3d::Zero();
    for(auto& s : samples)
    {
      const Eigen::Vector3d img = (after ? s.after : s.before)
                                  - Eigen::Vector3d(ambient[0], ambient[1], ambient[2]);
      num += img.cwiseProduct(s.target);
      den += img.cwiseProduct(img);
    }
    const Eigen::Vector3d gain = num.cwiseQuotient(den);
    std::vector<double> a, t;
    dE = 0.;
    for(auto& s : samples)
    {
      const Eigen::Vector3d img = ((after ? s.after : s.before)
                                   - Eigen::Vector3d(ambient[0], ambient[1], ambient[2]))
                                      .cwiseProduct(gain);
      for(int c = 0; c < 3; c++)
      {
        a.push_back(std::pow(std::clamp(img[c], 0., 1.), 1. / 2.2));
        t.push_back(std::pow(std::clamp(s.target[c], 0., 1.), 1. / 2.2));
      }
      dE += ph::deltaE76({img[0], img[1], img[2]}, {s.target[0], s.target[1], s.target[2]});
    }
    psnr = ph::psnr(a, t);
    dE /= samples.size();
  };
  double p0, e0, p1, e1;
  score(false, p0, e0);
  score(true, p1, e1);
  INFO("on " << samples.size() << " projector pixels, compensation white " << r->compScale);
  INFO("uncompensated: PSNR " << p0 << " dB, mean dE76 " << e0);
  INFO("compensated through the saved files: PSNR " << p1 << " dB, mean dE76 " << e1);
  CHECK(p1 > p0 + 8.);
  CHECK(e1 < 3.);

  // The saved camera response is loaded back and linearises the same way.
  QFile crfFile{dir.filePath("room.crf.json")};
  REQUIRE(crfFile.open(QIODevice::ReadOnly));
  const auto crf = StructuredLightSession::decodeCameraResponse(crfFile.readAll());
  REQUIRE(crf);
  const auto listing = Gfx::calibrationListing(dir.filePath("room"));
  REQUIRE(listing);
  for(const char* f : {"room.crf.json", "room.response.json", "room.response.cube",
                       "room.comp.json", "room.comp0.pfm", "room.compoffset.pfm"})
    CHECK(listing->contains(f));

  StructuredLightSession reader;
  reader.load(dir.filePath("room.json"));
  tickOnce(reader, s);
  REQUIRE(reader.results().size() == 1);
  REQUIRE(reader.results()[0]->crf);
  CHECK(reader.results()[0]->crf->linear(1, 0.3) == Catch::Approx(r->crf->linear(1, 0.3)).epsilon(1e-6));
  CHECK(crf->linear(1, 0.3) == Catch::Approx(r->crf->linear(1, 0.3)).epsilon(1e-6));
}

TEST_CASE("The camera response uses the exposures the camera applied", "[threedim][structuredlight][photometric]")
{
  auto error = [](bool readsBack, StructuredLightSession& session) {
    Bench b;
    b.minExposure = 50.f;
    b.maxExposure = 400.f;
    b.readsBack = readsBack;
    auto s = settings(b);
    s.cameraGamma = 2.2f;
    s.responseLevels = 0;
    s.compensation = false;
    StructuredLightSession::Run r;
    r.exposures = bracket();
    int changes = 0;
    REQUIRE(run(session, s, r, b, &changes));
    const auto& res = *session.results()[0];
    if(!res.crf)
      return 1e9;
    double lo = 0., hi = 1.;
    const auto inv = [&](double v) {
      lo = 0., hi = 1.;
      for(int it = 0; it < 60; it++)
        (cameraCurve(1, 0.5 * (lo + hi)) < v ? lo : hi) = 0.5 * (lo + hi);
      return 0.5 * (lo + hi);
    };
    double worst = 0.;
    for(double v = 0.2; v <= 0.9; v += 0.1)
      worst = std::max(
          worst, std::abs(res.crf->linear(1, v) / res.crf->linear(1, 0.5) / (inv(v) / inv(0.5))
                          - 1.));
    return worst;
  };
  StructuredLightSession asked, applied;
  const double wrong = error(false, asked), right = error(true, applied);
  INFO("error with the exposures asked for " << wrong << ", applied " << right);
  CHECK(right < 0.1);
  CHECK(right < 0.5 * wrong);
  CHECK(applied.results()[0]->crfExposures == std::vector<float>{50.f, 100.f, 200.f, 400.f});
}

TEST_CASE("Structured light: projector colour mixing", "[threedim][structuredlight][photometric]")
{
  dimMixtures = true;
  struct Reset
  {
    ~Reset() { dimMixtures = false; }
  } reset;
  Bench b;
  StructuredLightSession session;
  const auto s = settings(b);
  StructuredLightSession::Run run_;
  run_.exposures = bracket();

  int changes = 0;
  REQUIRE(run(session, s, run_, b, &changes));
  INFO(session.status());
  REQUIRE(session.results().size() == 1);
  const auto* r = session.results()[0].get();
  REQUIRE(r->response);
  const auto& mx = r->response->mixing;
  REQUIRE(mx.valid());
  const auto white = mx.forward({1., 1., 1.});
  for(int c = 0; c < 3; c++)
    CHECK(white[c] == Catch::Approx(0.6).margin(0.05));
  CHECK(r->response->mixErrorModel < 0.03);
  CHECK(r->response->mixErrorAdditive > 3. * r->response->mixErrorModel);

  QTemporaryDir dir;
  session.save(dir.filePath("mix"));
  tickOnce(session, s);
  const auto table = score::gfx::loadResponseTable(dir.filePath("mix.response.json"));
  REQUIRE(table.valid());
  REQUIRE(table.mixing.valid());
  const auto comp = score::gfx::loadCompensation(dir.filePath("mix.comp.json"));
  REQUIRE(comp.valid());

  auto encode = [&](int c, double t) {
    const double f = std::clamp(t, 0., 1.) * (table.size - 1);
    const int i0 = std::min(int(f), table.size - 2);
    const double a = f - i0;
    return table.inverse[i0 * 3 + c] * (1. - a) + table.inverse[(i0 + 1) * 3 + c] * a;
  };
  // As the output stage computes it: e = M c, l = mixing table (e), code =
  // encode(l). The light reaching the surface, through the primaries'
  // crosstalk, must be proportional to the content per channel.
  const std::size_t k = std::size_t(PH / 2) * PW + PW / 2;
  auto shown = [&](const Eigen::Vector3d& c) {
    std::array<double, 3> e;
    for(int a = 0; a < 3; a++)
    {
      const float* row = comp.rows[a].data.data() + k * 4;
      e[a] = row[0] * c[0] + row[1] * c[1] + row[2] * c[2] + row[3];
    }
    const auto l = table.mixing(e);
    Eigen::Vector3d code, light;
    for(int a = 0; a < 3; a++)
    {
      code[a] = std::round(255. * encode(a, l[a])) / 255.;
      light[a] = projectorLight(a, code[a]);
    }
    mixLight(code, light);
    return Eigen::Vector3d(b.mix * light);
  };
  const Eigen::Vector3d full = shown(Eigen::Vector3d::Ones());
  for(const Eigen::Vector3d c :
      {Eigen::Vector3d(0.5, 0.5, 0.5), Eigen::Vector3d(1., 0.5, 0.2), Eigen::Vector3d(0.3, 0.8, 0.6),
       Eigen::Vector3d(1., 1., 0.3)})
  {
    const Eigen::Vector3d got = shown(c).cwiseQuotient(full);
    INFO("content " << c.transpose() << " shown " << got.transpose());
    CHECK((got - c).cwiseAbs().maxCoeff() < 0.05);
  }
}

TEST_CASE("A camera response that does not rise with the codes is rejected", "[threedim][structuredlight][photometric]")
{
  SECTION("recovered from a bracket the camera ignored")
  {
    Bench b;
    StructuredLightSession session;
    auto s = settings(b);
    s.cameraGamma = 2.2f;
    StructuredLightSession::Run run_;
    run_.exposures = bracket();
    s.mixLevels = 0;
    int changes = 0;
    b.ignoreExposure = true;
    REQUIRE(run(session, s, run_, b, &changes));
    const auto& r = *session.results()[0];
    INFO(r.status);
    CHECK_FALSE(r.crf);
    CHECK(r.status.find("camera response rejected") != std::string::npos);
  }
  SECTION("loaded from a file")
  {
    QTemporaryDir dir;
    score::gfx::photometric::CameraResponse flat;
    flat.levels = 256;
    for(int c = 0; c < 3; c++)
      flat.g[c].assign(256, 0.);
    QFile f{dir.filePath("flat.crf.json")};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(StructuredLightSession::encodeCameraResponse(flat, {}));
    f.close();

    Bench b;
    StructuredLightSession session;
    auto s = settings(b);
    s.responseLevels = 0;
    s.compensation = false;
    StructuredLightSession::Run run_;
    run_.cameraResponse = dir.filePath("flat.crf.json");
    int changes = 0;
    REQUIRE(run(session, s, run_, b, &changes));
    const auto& r = *session.results()[0];
    INFO(r.status);
    CHECK_FALSE(r.crf);
    CHECK(r.status.find("rejected") != std::string::npos);
  }
}

TEST_CASE("Compensation: a bounded white gradient and a flattened black", "[threedim][structuredlight][photometric]")
{
  StructuredLightSession::Result r;
  r.width = 64;
  r.height = 16;
  const std::size_t n = 64 * 16;
  r.compInverse.assign(n * 9, 0.f);
  for(std::size_t i = 0; i < n; i++)
    r.compInverse[i * 9] = r.compInverse[i * 9 + 4] = r.compInverse[i * 9 + 8] = 1.f;
  r.compValid.assign(n, 1);
  r.compWhite.assign(n, 0.f);
  r.compBlack.assign(n * 3, 0.f);
  for(std::size_t i = 0; i < n; i++)
  {
    const int x = int(i % 64);
    r.compWhite[i] = x < 32 ? 1.f : 2.f;
    for(int c = 0; c < 3; c++)
      r.compBlack[i * 3 + c] = x < 32 ? 0.01f : 0.03f;
  }
  r.compScale = 1.f;
  r.compStrength = 1.f;

  const auto flat = StructuredLightSession::compensationScale(r);
  CHECK(*std::min_element(flat.begin(), flat.end()) == 1.f);
  CHECK(*std::max_element(flat.begin(), flat.end()) == 1.f);

  r.compGradient = 0.01f;
  const auto scale = StructuredLightSession::compensationScale(r);
  double steepest = 0.;
  for(int x = 0; x + 1 < 64; x++)
    steepest = std::max(
        steepest, std::abs(std::log(double(scale[8 * 64 + x + 1])) - std::log(double(scale[8 * 64 + x]))));
  CHECK(steepest <= 0.01 * 1.5);
  CHECK(scale[8 * 64 + 63] > 1.1f);
  CHECK(scale[8 * 64 + 63] <= 2.f);
  for(int x = 0; x < 64; x++)
    CHECK(scale[8 * 64 + x] <= r.compWhite[8 * 64 + x] + 1e-4f);

  r.compGradient = 0.f;
  r.compBlackOn = true;
  const auto maps = StructuredLightSession::compensationMaps(r);
  REQUIRE(maps.valid());
  CHECK(maps.rows[0].data[(8 * 64 + 2) * 4 + 3] == Catch::Approx(0.02f));
  CHECK(maps.rows[1].data[(8 * 64 + 50) * 4 + 3] == Catch::Approx(0.f).margin(1e-6));
  CHECK(maps.rows[2].data[(8 * 64 + 2) * 4 + 2] == Catch::Approx(1.f));
}

TEST_CASE("Photometric frames that clip are not fitted", "[threedim][structuredlight][photometric]")
{
  Bench b;
  StructuredLightSession session;
  auto s = settings(b);
  s.cameraGamma = 2.2f;
  s.level = 0.3f;
  s.responseLevels = 2;
  s.mixLevels = 0;
  s.captureExposure = 5.f * captureExposure;
  int changes = 0;
  REQUIRE(run(session, s, {}, b, &changes));
  const auto& r = *session.results()[0];
  INFO(r.status);
  CHECK(r.ok);
  CHECK_FALSE(r.response);
  CHECK(r.compInverse.empty());
  CHECK(r.status.find("projector response not measured") != std::string::npos);
  CHECK(r.status.find("compensation not measured") != std::string::npos);
}

namespace
{
//! A projector pixel's light to the camera, constant over the image but for
//! the ambient light on its left and right halves.
Core::Result compensated(const Eigen::Matrix3d& V, const std::array<double, 2>& ambientLight)
{
  Core::Result r;
  r.ok = true;
  r.width = 32;
  r.height = 8;
  const Eigen::Vector3d white = V * Eigen::Vector3d::Ones();
  for(int c = 0; c < 3; c++)
    r.compTarget[c] = white[c] / white.maxCoeff();
  Eigen::Matrix3d M;
  ph::compensationMatrix(V, r.compTarget, M);
  for(int i = 0; i < 32 * 8; i++)
  {
    for(int a = 0; a < 3; a++)
      for(int c = 0; c < 3; c++)
        r.compInverse.push_back(float(M(a, c)));
    for(int c = 0; c < 3; c++)
      r.compBlack.push_back(float(ambientLight[i % 32 < 16 ? 0 : 1]));
  }
  r.compValid.assign(32 * 8, 1);
  r.compScale = float(ph::maxWhiteScale(M));
  r.compBlackOn = true;
  return r;
}

//! The camera's view of the content c at pixel i, projected through the maps.
Eigen::Vector3d
shownThrough(const Core::Result& r, const Eigen::Matrix3d& V, int i, double c, bool& clips)
{
  const auto maps = Core::compensationMaps(r);
  Eigen::Vector3d p;
  for(int a = 0; a < 3; a++)
  {
    const float* row = maps.rows[a].data.data() + i * 4;
    p[a] = (row[0] + row[1] + row[2]) * c + row[3];
  }
  clips = p.maxCoeff() > 1. + 1e-5;
  return V * p + Eigen::Vector3d::Constant(r.compBlack[i * 3]);
}
}

TEST_CASE("Compensation: two projectors show one white and one black", "[threedim][structuredlight][photometric]")
{
  Eigen::Matrix3d V;
  V << 0.60, 0.08, 0.02, 0.06, 0.55, 0.05, 0.02, 0.06, 0.45;
  const Eigen::Matrix3d warm = Eigen::Vector3d(1., 0.8, 0.5).asDiagonal() * V;
  std::vector<Core::Result> run{compensated(V, {0.02, 0.06}), compensated(warm, {0.03, 0.01})};
  Core::commonCompensation(run);
  CHECK(run[0].compScale == run[1].compScale);
  CHECK(run[0].compScale > 0.f);
  bool clips{};
  const Eigen::Vector3d white = shownThrough(run[0], V, 0, 1., clips);
  const Eigen::Vector3d black = shownThrough(run[0], V, 0, 0., clips);
  for(int c = 0; c < 3; c++)
    CHECK(black[c] == Catch::Approx(0.06).margin(1e-4));
  for(int k = 0; k < 2; k++)
    for(int i : {0, 31})
    {
      const auto& Vk = k ? warm : V;
      INFO("projector " << k << " pixel " << i);
      CHECK((shownThrough(run[k], Vk, i, 1., clips) - white).norm() < 1e-4);
      CHECK_FALSE(clips);
      CHECK((shownThrough(run[k], Vk, i, 0., clips) - black).norm() < 1e-4);
    }
}

TEST_CASE("Compensation: a gradient keeps the pixels asked for in gamut", "[threedim][structuredlight][photometric]")
{
  Core::Result r;
  r.width = r.height = 64;
  r.compInverse.assign(64 * 64 * 9, 0.f);
  r.compValid.assign(64 * 64, 1);
  for(int i = 0; i < 64 * 64; i++)
    r.compWhite.push_back(i % 5 < 2 ? 1.f : 2.f);
  r.compScale = 1.f;
  r.compGamut = 0.85f;
  r.compGradient = 0.01f;
  const auto scale = Core::compensationScale(r);
  int out = 0;
  for(int i = 0; i < 64 * 64; i++)
    out += scale[i] > r.compWhite[i] + 1e-4f;
  CHECK(out < 64 * 64 * 15 / 100);
}

namespace
{
//! Core::compute on point-sampled frames of a scene, given as the distance
//! along a ray to its first surface (< 0: none).
struct Scene
{
  std::function<double(const Eigen::Vector3d&, const Eigen::Vector3d&)> cast;
  procam::Model proj;
  Eigen::Vector3d camera{0.6, 0.1, 0.};
  double f = 260.;
  //! At 3 m, growing with z^2.
  double depthNoise = 0.002;
  int frames = 5;
  //! Share of the pixels measured up to 50 cm away on each axis.
  double moved = 0.;
  //! One pixel in `spacing` along each axis has a depth.
  int spacing = 1;

  Scene()
  {
    proj.fx = proj.fy = 450.;
    proj.cx = 159.5;
    proj.cy = 99.5;
    proj.R = Eigen::Vector3d(1., -1., -1.).asDiagonal();
  }

  Core::Job job() const
  {
    std::mt19937 rng{11};
    std::normal_distribution<double> g(0., 1.);
    std::uniform_real_distribution<double> u01(0., 1.);
    const Eigen::Matrix3d flip = Eigen::Vector3d(1., -1., -1.).asDiagonal();
    Core::Job j;
    j.seq = sl::GraySequence::make(PW, PH, 1);
    j.seq.enablePhase(4, 0, 1.f);
    j.decoder.reset(CW, CH, j.seq);
    Eigen::Matrix4d M = Eigen::Matrix4d::Identity();
    M.topLeftCorner<3, 3>() = flip;
    M.topRightCorner<3, 1>() = camera;
    j.worldFromCamera = procam::toColumnMajor(M);
    j.cameraIntrinsics = {float(f), float(f), (CW - 1) * 0.5f, (CH - 1) * 0.5f};
    j.minSignal = 0.1f;
    j.minBits = 4;
    j.holeRadius = 6;
    j.depthJump = 0.1f;
    j.surface = Core::Planes;
    j.positionFrames = frames;
    const std::size_t n = std::size_t(CW) * CH;
    j.positions.assign(n * 3, 0.f);
    j.positionCount.assign(n, 0);
    j.zMin.assign(n, 1e9f);
    j.zMax.assign(n, -1e9f);
    std::vector<Eigen::Vector2d> seen(n, {-1., -1.});
    for(std::size_t i = 0; i < n; i++)
    {
      const Eigen::Vector3d ray(
          (double(i % CW) - (CW - 1) * 0.5) / f, (double(i / CW) - (CH - 1) * 0.5) / f, 1.);
      const double t = cast(camera, flip * ray);
      if(t < 0. || i % CW % spacing != 0 || i / CW % spacing != 0)
        continue;
      const Eigen::Vector3d X = camera + t * (flip * ray);
      Eigen::Vector2d px;
      const Eigen::Vector3d o = proj.position();
      if(proj.project(X, px) && cast(o, X - o) > 1. - 1e-4)
        seen[i] = px;
      Eigen::Vector3d off = Eigen::Vector3d::Zero();
      if(u01(rng) < moved)
        off = {u01(rng) - 0.5, u01(rng) - 0.5, u01(rng) - 0.5};
      for(int k = 0; k < frames; k++)
      {
        const double z = t + depthNoise * (t / 3.) * (t / 3.) * g(rng);
        for(int c = 0; c < 3; c++)
          j.positions[i * 3 + c] += float(ray[c] * z + off[c]);
        j.positionCount[i]++;
        j.zMin[i] = std::min(j.zMin[i], float(z));
        j.zMax[i] = std::max(j.zMax[i], float(z));
      }
    }
    std::vector<float> lum(n);
    for(int k = 0; k < j.seq.count(); k++)
    {
      for(std::size_t i = 0; i < n; i++)
      {
        const int u = int(std::lround(seen[i].x())), v = int(std::lround(seen[i].y()));
        lum[i] = 0.05f;
        if(u >= 0 && v >= 0 && u < PW && v < PH)
          lum[i] += 0.8f
                    * (j.seq.isPhase(k)
                           ? float(0.5 + 0.5 * std::cos(phase(j.seq, k, seen[i])))
                           : j.seq.value(k, u, v));
      }
      j.decoder.add(k, lum);
    }
    return j;
  }

  static double phase(const sl::GraySequence& s, int k, const Eigen::Vector2d& p)
  {
    const int step = k - s.grayCount();
    const double x = step < s.phaseSteps ? p.x() : p.y();
    return 2. * M_PI * (x / s.period - double(step % s.phaseSteps) / s.phaseSteps);
  }

  //! Share of the covered projector pixels further than 5 cm from the scene.
  double off(const Core::Result& r, int* covered = nullptr) const
  {
    int n = 0, bad = 0;
    const Eigen::Vector3d o = proj.position();
    for(int v = 0; v < PH; v++)
      for(int u = 0; u < PW; u++)
      {
        const float* p = r.xyz.data() + (std::size_t(v) * PW + u) * 4;
        const Eigen::Vector3d d
            = proj.R.transpose()
              * Eigen::Vector3d((u - proj.cx) / proj.fx, (v - proj.cy) / proj.fy, 1.);
        const double t = cast(o, d);
        if(p[3] <= 0.f || t < 0.)
          continue;
        n++;
        bad += (Eigen::Vector3d(p[0], p[1], p[2]) - (o + t * d)).norm() > 0.05;
      }
    if(covered)
      *covered = n;
    return n ? double(bad) / n : 1.;
  }
};

double toWall(const Eigen::Vector3d& o, const Eigen::Vector3d& d, double z)
{
  const double t = (z - o.z()) / d.z();
  return t > 0. ? t : -1.;
}
}

TEST_CASE("Structured light: the plane surface on convex and free-standing shapes", "[threedim][structuredlight][depth]")
{
  Scene s;
  SECTION("the outer corner of a building")
  {
    // |x| + z = -2: the edge x = 0 is nearest.
    s.camera = {0.25, 0.1, 0.};
    s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) {
      double best = -1.;
      for(double side : {-1., 1.})
        if(const double den = d.z() + side * d.x(); std::abs(den) > 1e-9)
        {
          const double t = (-2. - o.z() - side * o.x()) / den;
          if(t > 0. && side * (o.x() + t * d.x()) >= 0. && (best < 0. || t < best))
            best = t;
        }
      return best;
    };
  }
  SECTION("a screen in front of a wall")
  {
    s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) {
      const double t = toWall(o, d, -2.);
      return t > 0. && std::abs(o.x() + t * d.x()) < 0.35 ? t : toWall(o, d, -2.5);
    };
  }
  const auto r = Core::compute(s.job());
  INFO(r.status);
  REQUIRE(r.ok);
  CHECK(r.planes.size() == 2);
  CHECK(r.rms > 0.f);
  int covered = 0;
  const double off = s.off(r, &covered);
  INFO("covered " << covered << ", off " << off);
  CHECK(covered > PW * PH / 2);
  CHECK(off < 0.1);
}

TEST_CASE("Structured light: a flat wall keeps its map without a projector pose", "[threedim][structuredlight][depth]")
{
  Scene s;
  s.depthNoise = 0.005;
  s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) { return toWall(o, d, -2.5); };
  auto job = s.job();
  auto locked = job;
  const auto r = Core::compute(std::move(job));
  INFO(r.status);
  CHECK(r.ok);
  CHECK(r.intrinsics[0] == 0.f);
  CHECK(r.status.find("one plane") != std::string::npos);
  CHECK(s.off(r) < 0.01);

  locked.lockK = true;
  locked.lockedK = {float(s.proj.fx), float(s.proj.fy), float(s.proj.cx), float(s.proj.cy)};
  const auto l = Core::compute(std::move(locked));
  INFO(l.status);
  REQUIRE(l.intrinsics[0] > 0.f);
  CHECK(std::hypot(l.pose[12], l.pose[13], l.pose[14]) < 0.02);
}

TEST_CASE("Structured light: noisy depth is averaged, not dropped", "[threedim][structuredlight][depth]")
{
  Scene s;
  s.depthNoise = 0.01;
  s.frames = 33;
  s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) { return toWall(o, d, -5.); };
  auto job = s.job();
  job.surface = Core::RawMeasured;
  for(std::size_t i = 0; i < job.positionCount.size(); i += 2)
  {
    for(int c = 0; c < 3; c++)
      job.positions[i * 3 + c] *= 30.f / 33.f;
    job.positionCount[i] = 30;
  }
  const auto r = Core::compute(std::move(job));
  INFO(r.status);
  REQUIRE(r.ok);
  CHECK(r.status.find("left out") == std::string::npos);

  auto flicker = s.job();
  for(std::size_t i = 0; i < flicker.zMax.size(); i += 3)
    flicker.zMax[i] += 0.5f;
  const auto f = Core::compute(std::move(flicker));
  INFO(f.status);
  CHECK(f.status.find("33% of the decoded pixels left out") != std::string::npos);
}

TEST_CASE("Structured light: a projector few points agree on is not solved", "[threedim][structuredlight][depth]")
{
  Scene s;
  s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) {
    const double t = toWall(o, d, -2.5);
    return o.x() + t * d.x() < 0.2 ? t : toWall(o, d, -3.2);
  };
  s.spacing = 3;
  for(const auto& [moved, ok] : {std::pair{0.1, true}, {0.6, true}, {0.9, false}})
  {
    s.moved = moved;
    const auto r = Core::compute(s.job());
    INFO(moved << ": " << r.status);
    CHECK((r.intrinsics[0] > 0.f) == ok);
    CHECK((r.status.find("Warning: only") != std::string::npos) == (moved == 0.6));
  }
}

TEST_CASE("Structured light: viewer camera intrinsics of another frame size", "[threedim][structuredlight][viewer]")
{
  Scene s;
  s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) { return toWall(o, d, -2.5); };
  const auto job = s.job();
  auto with = [&](double scaleX, double scaleY) {
    auto j = job;
    j.mode = Core::ViewerCamera;
    j.cameraIntrinsics
        = {float(s.f), float(s.f), float((CW * scaleX - 1.) * 0.5), float((CH * scaleY - 1.) * 0.5)};
    return Core::compute(std::move(j));
  };
  for(double ratio : {0.5, 1.25, 1.5, 2.})
  {
    const auto r = with(ratio, ratio);
    INFO(ratio << ": " << r.status);
    CHECK_FALSE(r.ok);
    CHECK(r.status.find("400 x 240") != std::string::npos);
  }
  const auto shifted = with(1.3, 1.);
  INFO(shifted.status);
  CHECK(shifted.ok);
  CHECK(shifted.status.find("Warning: the camera's optical centre") != std::string::npos);
  const auto good = with(1.05, 0.95);
  CHECK(good.ok);
  CHECK(good.status.find("Warning") == std::string::npos);
}

TEST_CASE("Structured light: pixels past the lens model are left out", "[threedim][structuredlight][viewer]")
{
  Scene s;
  s.cast = [](const Eigen::Vector3d& o, const Eigen::Vector3d& d) { return toWall(o, d, -1.); };
  s.camera = {0., 0., 0.6};
  s.proj.fx = s.proj.fy = 100.;
  auto j = s.job();
  j.mode = Core::ViewerCamera;
  j.lens.model = Threedim::CameraLens::Distorted;
  j.lens.k = {-0.5, 0., 0., 0., 0.};
  const auto r = Core::compute(std::move(j));
  INFO(r.status);
  REQUIRE(r.ok);
  CHECK(r.status.find("outside what the lens model covers") != std::string::npos);
}

TEST_CASE("Saving a result again drops what it no longer has", "[threedim][structuredlight][files]")
{
  Core::Result r;
  r.ok = true;
  r.width = r.height = 4;
  r.xyz.assign(4 * 4 * 4, 1.f);
  r.lum.assign(4 * 4 * 4, 0.5f);
  r.black.assign(4 * 4 * 4, 0.1f);
  r.cameraIntrinsics = {100.f, 100.f, 50.f, 40.f};
  r.camWidth = 100;
  r.camHeight = 80;
  r.planes = {{0.f, 0.f, 1.f, 2.f}};
  QTemporaryDir dir;
  const QString path = dir.filePath("room");
  REQUIRE(Core::saveFile(path, r));
  auto back = Core::loadFile(path);
  CHECK(back.planes.size() == 1);
  CHECK(back.cameraIntrinsics[0] == 100.f);
  CHECK_FALSE(back.lum.empty());

  r.planes.clear();
  r.lum.clear();
  r.black.clear();
  r.cameraIntrinsics = {};
  REQUIRE(Core::saveFile(path, r));
  back = Core::loadFile(path);
  CHECK(back.ok);
  CHECK(back.planes.empty());
  CHECK(back.cameraIntrinsics[0] == 0.f);
  QFile json{path + ".json"};
  REQUIRE(json.open(QIODevice::ReadOnly));
  CHECK_FALSE(json.readAll().contains("\"photometric\""));
}
