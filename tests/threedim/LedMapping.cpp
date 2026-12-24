// LED walls (flat and cabinet XYZ maps), LED discovery by binary blinking on a
// simulated camera with blur, noise and a depth camera, their workers run in
// place.

#include <Gfx/Calibration/LedMapping.hpp>
#include <Gfx/Calibration/OffAxis.hpp>
#include <Threedim/LedDiscovery.hpp>
#include <Threedim/LedWall.hpp>
#include <Threedim/CalibrationFiles.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

namespace led = score::gfx::led;
using Catch::Approx;

namespace
{
template <typename T>
void inPlace(T& obj)
{
  obj.worker.request = [](auto shared, uint64_t id, auto job) {
    T::worker::work(std::move(shared), id, std::move(job));
  };
}
}

TEST_CASE("LED wall: flat wall from its corners", "[led]")
{
  Threedim::LedWallMap w{};
  inPlace(w);
  w.inputs.mode.value = Threedim::LedWallMap::Flat;
  w.inputs.size.value = {64, 36};
  w.inputs.tl.value = {-2.f, 2.25f, -3.f};
  w.inputs.tr.value = {2.f, 2.25f, -3.f};
  w.inputs.bl.value = {-2.f, 0.f, -3.f};
  w.inputs.br.value = {2.f, 0.f, -3.f};
  w();
  INFO(w.outputs.status.value);
  REQUIRE(w.outputs.xyz.texture.width == 64);
  const float* p = w.outputs.xyz.texture.bytes;
  // Pixel (0, 0) centre: 1/128 of the width in from the left, 1/72 down from the top.
  CHECK(p[0] == Approx(-2. + 4. / 128.));
  CHECK(p[1] == Approx(2.25 - 2.25 / 72.));
  CHECK(p[2] == Approx(-3.));
  CHECK(p[3] == 1.f);
  const float* q = p + (35 * 64 + 63) * 4;
  CHECK(q[0] == Approx(2. - 4. / 128.));
  CHECK(q[1] == Approx(2.25 / 72.));
  CHECK(w.outputs.pa.value.x == Approx(-2.f));
  CHECK(w.outputs.pa.value.y == Approx(0.f).margin(1e-6));
  CHECK(w.outputs.pc.value.y == Approx(2.25f));
  CHECK(w.outputs.pb.value.x == Approx(2.f));
  REQUIRE(w.built());
  CHECK(w.built()->map.size() == 64 * 36 * 4);
}

TEST_CASE("LED wall: curved wall of cabinets with gaps", "[led]")
{
  QTemporaryDir dir;
  const QString path = dir.filePath("cabinets.csv");
  {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("# x, y, w, h, TL, TR, BL, BR\n");
    f.write("x,y,w,h,tlx,tly,tlz,trx,try,trz,blx,bly,blz,brx,bry,brz\n");
    // Four 32 x 32 cabinets on an arc of radius 3, a 4 px gap after the second.
    for(int i = 0; i < 4; i++)
    {
      const double a0 = -0.4 + 0.2 * i, a1 = a0 + 0.2;
      const int x = i * 32 + (i >= 2 ? 4 : 0);
      char line[400];
      std::snprintf(
          line, sizeof(line), "%d, %d, 32, 32, %f,1,%f, %f,1,%f, %f,0,%f, %f,0,%f\n", x, 0,
          3 * std::sin(a0), -3 * std::cos(a0), 3 * std::sin(a1), -3 * std::cos(a1),
          3 * std::sin(a0), -3 * std::cos(a0), 3 * std::sin(a1), -3 * std::cos(a1));
      f.write(line);
    }
  }
  std::string err;
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  const auto text = f.readAll().toStdString();
  const auto mods = led::parseModules(text, &err);
  REQUIRE(mods.size() == 4);
  const auto sz = led::rasterSize(mods);
  CHECK(sz[0] == 132);
  CHECK(sz[1] == 32);

  Threedim::LedWallMap w{};
  inPlace(w);
  w.inputs.mode.value = Threedim::LedWallMap::Cabinets;
  Threedim::LedWallMap::ins::csv_t::process({.bytes = text, .filename = "not-read.csv"})(w);
  w();
  INFO(w.outputs.status.value);
  REQUIRE(w.outputs.xyz.texture.width == 132);
  const float* m = w.outputs.xyz.texture.bytes;
  int gap = 0, lit = 0;
  double maxRadiusErr = 0.;
  for(int y = 0; y < 32; y++)
    for(int x = 0; x < 132; x++)
    {
      const float* p = m + (y * 132 + x) * 4;
      if(x >= 64 && x < 68)
      {
        gap += p[3] == 0.f;
        continue;
      }
      lit += p[3] > 0.f;
      // Chords of the arc: within the sagitta of 3 (1 - cos 0.1).
      maxRadiusErr = std::max(maxRadiusErr, 3. - std::hypot(p[0], p[2]));
    }
  CHECK(gap == 4 * 32);
  CHECK(lit == 128 * 32);
  CHECK(maxRadiusErr <= 3. * (1. - std::cos(0.1)) + 1e-5);
  CHECK(w.outputs.screens.value.size() == 4 * 9);

  // The bounding screen lies in the plane of the cabinets, along their rows.
  const auto& s = w.outputs;
  CHECK(s.pa.value.y == Approx(0.f).margin(1e-4));
  CHECK(s.pc.value.y == Approx(1.f).margin(1e-4));
  CHECK(s.pa.value.x < -1.1f);
  CHECK(s.pb.value.x > 1.1f);

  // A curved wall's tight frustum from a viewer comes from its XYZ map.
  const std::vector<float> map(m, m + 132 * 32 * 4);
  const score::gfx::offaxis::Vec3 eye(0., 0.5, 0.);
  const auto vf = score::gfx::offaxis::fitViewerFrustum(map, 132, 32, eye, 0.01, 1.);
  REQUIRE(vf.ok);
  CHECK_FALSE(vf.planar);
  const auto f2 = score::gfx::offaxis::kooima(vf.pa, vf.pb, vf.pc, eye);
  const Eigen::Matrix4d PV = f2.projection(0.1, 100.) * f2.view(eye);
  double worst = 0.;
  for(int i = 0; i < 132 * 32; i++)
  {
    const float* p = m + i * 4;
    if(p[3] <= 0.f)
      continue;
    const Eigen::Vector4d c = PV * Eigen::Vector4d(p[0], p[1], p[2], 1.);
    worst = std::max({worst, std::abs(c.x() / c.w()), std::abs(c.y() / c.w())});
  }
  CHECK(worst <= 1. + 1e-9);
  CHECK(worst > 0.99);
}

namespace
{
// Simulated LED fixture seen by a camera: Gaussian spots, noise, ambient.
struct LedBench
{
  int W = 320, H = 240, N = 300;
  std::vector<double> lu, lv, gain;
  std::vector<Eigen::Vector3d> world;
  std::vector<float> image, positions;
  std::mt19937 rng{7};

  LedBench()
  {
    std::uniform_real_distribution<double> u(10., 310.), v(10., 230.), g(0.3, 1.);
    // A random 3D strip in front of a camera at the origin looking along +z (OpenCV).
    for(int i = 0; i < N; i++)
    {
      double x, y;
      bool ok;
      do
      {
        x = u(rng);
        y = v(rng);
        ok = true;
        for(int j = 0; j < i && ok; j++)
          ok = std::hypot(x - lu[j], y - lv[j]) > 6.;
      } while(!ok);
      lu.push_back(x);
      lv.push_back(y);
      gain.push_back(g(rng));
      const double z = 2. + 0.5 * std::sin(i * 0.1);
      world.emplace_back((x - 159.5) / 250. * z, (y - 119.5) / 250. * z, z);
    }
    image.assign(W * H * 4, 0.f);
    positions.assign(W * H * 4, 0.f);
    for(int i = 0; i < N; i++)
      for(int y = int(lv[i]) - 2; y <= int(lv[i]) + 2; y++)
        for(int x = int(lu[i]) - 2; x <= int(lu[i]) + 2; x++)
        {
          float* p = positions.data() + (y * W + x) * 4;
          p[0] = float(world[i].x());
          p[1] = float(world[i].y());
          p[2] = float(world[i].z());
          p[3] = 1.f;
        }
  }
  void render(const std::vector<float>& values)
  {
    std::normal_distribution<float> noise(0.f, 0.01f);
    std::vector<float> lum(W * H, 0.03f);
    for(int i = 0; i < N && i < int(values.size()); i++)
    {
      if(values[i] <= 0.f)
        continue;
      for(int y = int(lv[i]) - 4; y <= int(lv[i]) + 4; y++)
        for(int x = int(lu[i]) - 4; x <= int(lu[i]) + 4; x++)
        {
          if(x < 0 || y < 0 || x >= W || y >= H)
            continue;
          const double r2 = std::pow(x - lu[i], 2) + std::pow(y - lv[i], 2);
          lum[y * W + x] += float(values[i] * gain[i] * std::exp(-r2 / (2. * 1.2 * 1.2)));
        }
    }
    for(int i = 0; i < W * H; i++)
    {
      const float l = std::clamp(lum[i] + noise(rng), 0.f, 1.f);
      image[i * 4] = image[i * 4 + 1] = image[i * 4 + 2] = l;
      image[i * 4 + 3] = 1.f;
    }
  }
};
}

TEST_CASE("LED discovery: binary blink decode on a noisy camera", "[led]")
{
  CHECK(led::BlinkCode::make(300).bits == 9);
  CHECK(led::BlinkCode::make(300).frames() == 20);
  CHECK(led::BlinkCode::make(1).bits == 1);

  LedBench b;
  Threedim::LedDiscovery d{};
  inPlace(d);
  d.inputs.count.value = b.N;
  d.inputs.settle.value = 50;
  d.inputs.frames.value = 2;
  d.inputs.min_signal.value = 0.08f;
  d.inputs.min_pixels.value = 2;
  d.inputs.world_from_camera.value = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  d.inputs.camera.texture.bytes = nullptr;
  d.inputs.positions.texture.bytes = nullptr;
  double now = 0.;
  d.tick(now);
  d.inputs.start.value = halp::impulse_type{};
  bool done = false;
  for(int i = 0; i < 5000 && !done; i++)
  {
    b.render(d.values());
    d.inputs.camera.texture.bytes = d.inputs.camera.request_readback ? b.image.data() : nullptr;
    d.inputs.camera.texture.width = b.W;
    d.inputs.camera.texture.height = b.H;
    d.inputs.positions.texture.bytes
        = d.inputs.positions.request_readback ? b.positions.data() : nullptr;
    d.inputs.positions.texture.width = b.W;
    d.inputs.positions.texture.height = b.H;
    now += 16.7;
    d.tick(now);
    d.inputs.start.value.reset();
    done = bool(d.outputs.done.value);
  }
  INFO(d.outputs.status.value);
  REQUIRE(done);
  int found = 0;
  double maxErr = 0., sumErr = 0., maxWorld = 0.;
  for(const auto& l : d.leds())
  {
    if(!l.found)
      continue;
    found++;
    const double e = std::hypot(l.u - b.lu[l.index], l.v - b.lv[l.index]);
    maxErr = std::max(maxErr, e);
    sumErr += e;
    if(l.hasWorld)
      maxWorld = std::max(
          maxWorld, (Eigen::Vector3d(l.x, l.y, l.z) - b.world[l.index]).norm());
  }
  INFO("found " << found << " / " << b.N << ", position error mean " << sumErr / found
                << " px, max " << maxErr << " px, world max " << maxWorld << " m");
  CHECK(found >= b.N * 0.98);
  CHECK(maxErr < 0.5);
  CHECK(sumErr / found < 0.2);
  CHECK(maxWorld < 1e-4);
  REQUIRE(d.outputs.uv.value);
  CHECK(d.outputs.uv.value->size() == std::size_t(b.N) * 4);
  REQUIRE(d.outputs.world.value);
  CHECK(d.outputs.world.value->size() == std::size_t(b.N) * 4);
  CHECK(d.colours().size() == std::size_t(b.N) * 3);
  d.tick(now + 16.7);
  CHECK_FALSE(d.outputs.uv.value);
  CHECK_FALSE(d.outputs.values.value);

  QTemporaryDir dir;
  const auto csv = dir.filePath("leds.csv").toStdString();
  REQUIRE(Threedim::LedDiscovery::writeCsv(csv, d.leds()));
  QFile f{QString::fromStdString(csv)};
  REQUIRE(f.open(QIODevice::ReadOnly));
  CHECK(f.readAll().count('\n') == b.N + 1);
}

TEST_CASE("LED discovery: large fixtures and an aborted run", "[led]")
{
  Threedim::LedDiscovery d{};
  inPlace(d);
  d.inputs.count.value = 20000;
  d.inputs.settle.value = 0;
  d.inputs.frames.value = 1;
  d.tick(0.);
  CHECK(d.outputs.pattern.texture.width == Threedim::LedDiscovery::patternWidth);
  CHECK(d.outputs.pattern.texture.height == 5);
  REQUIRE(d.outputs.values.value);
  CHECK(d.outputs.values.value->size() == 20000);
  d.tick(16.);
  CHECK_FALSE(d.outputs.values.value);

  std::vector<float> image(8 * 8 * 4, 0.5f), other(4 * 4 * 4, 0.5f);
  d.inputs.start.value = halp::impulse_type{};
  d.tick(100.);
  d.inputs.start.value.reset();
  REQUIRE(d.running());
  CHECK(d.inputs.camera.request_readback);
  d.inputs.camera.texture.bytes = image.data();
  d.inputs.camera.texture.width = 8;
  d.inputs.camera.texture.height = 8;
  d.tick(200.);
  d.inputs.camera.texture.bytes = other.data();
  d.inputs.camera.texture.width = 4;
  d.inputs.camera.texture.height = 4;
  for(double t = 300.; t < 1000. && d.running(); t += 50.)
    d.tick(t);
  CHECK_FALSE(d.running());
  CHECK(d.outputs.status.value.rfind("Aborted", 0) == 0);
  CHECK_FALSE(d.inputs.camera.request_readback);
  CHECK_FALSE(d.inputs.positions.request_readback);
  CHECK(d.values()[0] == d.values()[1]);
}

TEST_CASE("LED wall: saved as a calibration, once for every renderer", "[led]")
{
  QTemporaryDir dir;
  auto shared = std::make_shared<Threedim::LedWallMap::Shared>();
  Threedim::LedWallMap a{}, b{};
  int requests = 0;
  for(auto* w : {&a, &b})
  {
    w->node_state = shared;
    w->worker.request = [&requests](auto s, uint64_t id, auto job) {
      requests++;
      Threedim::LedWallMap::worker::work(std::move(s), id, std::move(job));
    };
    w->inputs.mode.value = Threedim::LedWallMap::Flat;
    w->inputs.size.value = {16, 8};
    w->inputs.tl.value = {-2.f, 2.25f, -3.f};
    w->inputs.tr.value = {2.f, 2.25f, -3.f};
    w->inputs.bl.value = {-2.f, 0.f, -3.f};
    w->inputs.br.value = {2.f, 0.f, -3.f};
    w->inputs.save_path.value = dir.filePath("wall.xyz.pfm").toStdString();
  }
  a();
  b();
  CHECK(requests == 1);
  CHECK(b.outputs.xyz.texture.width == 16);

  for(auto* w : {&a, &b})
    w->inputs.save.value = halp::impulse_type{};
  a();
  b();
  CHECK(requests == 2);
  INFO(b.outputs.status.value);
  CHECK(b.outputs.status.value.starts_with("Saved"));
  const auto c = Threedim::loadCalibration(dir.filePath("wall"));
  REQUIRE(c.ok());
  CHECK(c.width == 16);
  CHECK(c.xyz == a.built()->map);
  CHECK(c.json["mode"].toString() == "led");
}

TEST_CASE("LED discovery runs once for every renderer of its node", "[led]")
{
  QTemporaryDir dir;
  auto shared = std::make_shared<Threedim::LedDiscovery::Shared>();
  Threedim::LedDiscovery a{}, b{};
  for(auto* d : {&a, &b})
  {
    d->node_state = shared;
    inPlace(*d);
    d->inputs.count.value = 10;
    d->inputs.settle.value = 0;
    d->inputs.frames.value = 1;
    d->inputs.start.value = halp::impulse_type{};
  }
  CHECK(a.inputs.world_from_camera.value == score::gfx::procam::openCvToWorld);
  a.tick(0.);
  b.tick(0.);
  CHECK(a.inputs.camera.request_readback);
  CHECK_FALSE(b.inputs.camera.request_readback);
  REQUIRE(a.outputs.values.value);
  REQUIRE(b.outputs.values.value);
  CHECK(*a.outputs.values.value == *b.outputs.values.value);
  CHECK(a.outputs.status.value == b.outputs.status.value);
  for(auto* d : {&a, &b})
    d->inputs.start.value.reset();

  std::vector<float> dark(4 * 4 * 4, 0.f);
  a.inputs.camera.texture.bytes = dark.data();
  a.inputs.camera.texture.width = 4;
  a.inputs.camera.texture.height = 4;
  double t = 0.;
  int done = 0;
  for(int i = 0; i < 100 && !b.outputs.uv.value; i++)
  {
    t += 40.;
    a.tick(t);
    b.tick(t);
    done += bool(a.outputs.done.value) + bool(b.outputs.done.value);
  }
  CHECK(done == 1);
  REQUIRE(b.outputs.uv.value);
  CHECK(b.outputs.uv.value->size() == 40);

  const std::string csv = dir.filePath("leds.csv").toStdString();
  for(auto* d : {&a, &b})
  {
    d->inputs.csv.value = csv;
    d->inputs.save.value = halp::impulse_type{};
  }
  a.tick(t + 40.);
  b.tick(t + 40.);
  a.inputs.save.value.reset();
  b.inputs.save.value.reset();
  a.tick(t + 80.);
  b.tick(t + 80.);
  CHECK(b.outputs.status.value == "Saved " + csv);

  // A renderer made anew during a second discovery shows the first one's result
  // and goes on with the second.
  a.inputs.start.value = halp::impulse_type{};
  a.tick(t + 120.);
  a.inputs.start.value.reset();
  REQUIRE(a.running());
  a.node_state.reset();
  shared->decodes.release(&a);
  Threedim::LedDiscovery rebuilt{};
  rebuilt.node_state = shared;
  inPlace(rebuilt);
  rebuilt.inputs.count.value = 10;
  rebuilt.inputs.settle.value = 0;
  rebuilt.inputs.frames.value = 1;
  rebuilt.tick(t + 121.);
  CHECK_FALSE(rebuilt.outputs.done.value);
  CHECK(rebuilt.outputs.uv.value);
  CHECK(rebuilt.outputs.progress.value < 1.f);
  CHECK(rebuilt.outputs.status.value.starts_with("Frame"));
  QFile f{QString::fromStdString(csv)};
  REQUIRE(f.open(QIODevice::ReadOnly));
  CHECK(f.readAll().count('\n') == 11);
}

TEST_CASE("LED discovery fails when the camera delivers no frame", "[led]")
{
  Threedim::LedDiscovery d{};
  inPlace(d);
  d.inputs.count.value = 4;
  d.inputs.settle.value = 50;
  d.inputs.timeout.value = 500;
  d.inputs.start.value = halp::impulse_type{};
  d.tick(0.);
  d.inputs.start.value.reset();
  CHECK_FALSE(d.inputs.camera.request_readback);
  d.tick(60.);
  CHECK(d.inputs.camera.request_readback);
  for(double t = 60.; t < 2000. && d.running(); t += 30.)
    d.tick(t);
  CHECK_FALSE(d.running());
  CHECK(d.outputs.status.value.starts_with("Failed: no camera frame"));
  CHECK_FALSE(d.inputs.camera.request_readback);
}

TEST_CASE("LED wall: one save at a time, done even when the score stops", "[led]")
{
  using Wall = Threedim::LedWallMap;
  QTemporaryDir dir;
  Wall w{};
  std::function<void()> queued;
  std::shared_ptr<const Wall::Job> last;
  int requests = 0;
  w.worker.request = [&](auto s, uint64_t id, auto job) {
    requests++;
    last = job;
    queued = [s, id, job] {
      if(Wall::worker::must_run(s, id, job))
        Wall::worker::work(s, id, job);
    };
  };
  w.inputs.size.value = {8, 4};
  w.inputs.save_path.value = dir.filePath("wall.xyz.pfm").toStdString();
  w();
  queued();
  w();
  REQUIRE(requests == 1);
  w.inputs.save.value = halp::impulse_type{};
  w();
  w();
  CHECK(requests == 2);
  CHECK(w.outputs.status.value == "Failed: the previous save is not done");

  CHECK(Wall::worker::must_run({}, 1, last));
  CHECK_FALSE(Wall::worker::must_run({}, 1, std::make_shared<const Wall::Job>(Wall::BuildJob{})));
  w.node_state.reset();
  queued();
  CHECK(Threedim::loadCalibration(dir.filePath("wall")).ok());
}

TEST_CASE("LED discovery decodes with the count it started with", "[led]")
{
  LedBench b;
  Threedim::LedDiscovery d{};
  inPlace(d);
  d.inputs.count.value = b.N;
  d.inputs.settle.value = 0;
  d.inputs.frames.value = 1;
  d.inputs.min_signal.value = 0.08f;
  d.inputs.min_pixels.value = 2;
  d.inputs.start.value = halp::impulse_type{};
  double now = 0.;
  std::optional<std::vector<float>> uv;
  for(int i = 0; i < 5000 && !uv; i++)
  {
    b.render(d.values());
    d.inputs.camera.texture.bytes = d.inputs.camera.request_readback ? b.image.data() : nullptr;
    d.inputs.camera.texture.width = b.W;
    d.inputs.camera.texture.height = b.H;
    now += 40.;
    d.tick(now);
    d.inputs.start.value.reset();
    if(i == 10)
    {
      REQUIRE(d.running());
      d.inputs.count.value = 20;
      d.inputs.level.value = 0.f;
    }
    uv = d.outputs.uv.value;
  }
  INFO(d.outputs.status.value);
  REQUIRE(uv);
  CHECK(uv->size() == std::size_t(b.N) * 4);
  int found = 0;
  for(const auto& l : d.leds())
    found += l.found;
  CHECK(found >= b.N * 0.98);
  d.tick(now + 40.);
  CHECK(d.values().size() == 20);
}
