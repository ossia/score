#include <Gfx/Window/CalibrationSet.hpp>
#include <Threedim/CalibrationFiles.hpp>
#include <Threedim/CalibrationPostProcess.hpp>
#include <Threedim/ProjectorBlend.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <thread>

using namespace Threedim;
using PP = CalibrationPostProcess;

namespace
{
constexpr int W = 48, H = 32;

//! A viewer camera's map of a projector: directions from the camera at the
//! origin, centred on `centre`, about 40 by 27 degrees.
std::shared_ptr<const StructuredLightCore::Result> viewerResult(std::array<double, 3> centre)
{
  auto r = std::make_shared<StructuredLightCore::Result>();
  r->ok = true;
  r->mode = StructuredLightCore::ViewerCamera;
  r->width = W;
  r->height = H;
  r->camWidth = 640;
  r->camHeight = 480;
  r->cameraIntrinsics = {500.f, 500.f, 320.f, 240.f};
  r->status = "decoded";
  const double l = std::sqrt(centre[0] * centre[0] + centre[1] * centre[1] + centre[2] * centre[2]);
  for(auto& c : centre)
    c /= l;
  const std::array<double, 3> up0{0, 1, 0};
  std::array<double, 3> right{
      centre[1] * up0[2] - centre[2] * up0[1], centre[2] * up0[0] - centre[0] * up0[2],
      centre[0] * up0[1] - centre[1] * up0[0]};
  double rl = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
  if(rl < 1e-6)
  {
    right = {1, 0, 0};
    rl = 1;
  }
  for(auto& c : right)
    c /= rl;
  const std::array<double, 3> up{
      right[1] * centre[2] - right[2] * centre[1], right[2] * centre[0] - right[0] * centre[2],
      right[0] * centre[1] - right[1] * centre[0]};
  r->xyz.assign(std::size_t(W) * H * 4, 0.f);
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      const double u = (x + 0.5 - W / 2.) / 65., v = (y + 0.5 - H / 2.) / 65.;
      std::array<double, 3> d;
      for(int c = 0; c < 3; c++)
        d[c] = centre[c] + u * right[c] - v * up[c];
      const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      float* q = &r->xyz[(std::size_t(y) * W + x) * 4];
      for(int c = 0; c < 3; c++)
        q[c] = float(d[c] / n);
      q[3] = 1.f;
    }
  return r;
}

std::shared_ptr<const StructuredLightCore::Result> depthResult(float x0)
{
  auto r = std::make_shared<StructuredLightCore::Result>();
  r->ok = true;
  r->mode = StructuredLightCore::DepthCamera;
  r->width = W;
  r->height = H;
  r->status = "decoded";
  r->xyz.assign(std::size_t(W) * H * 4, 0.f);
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      float* q = &r->xyz[(std::size_t(y) * W + x) * 4];
      q[0] = x0 + x * 0.02f;
      q[1] = 1.f - y * 0.02f;
      q[2] = -2.f;
      q[3] = 1.f;
    }
  return r;
}

QStringList listed(const QString& base)
{
  QStringList out;
  for(const auto& f : readJsonFile(base + ".json").value("files").toArray())
    out.push_back(f.toString());
  return out;
}
}

TEST_CASE("The post-capture pipeline saves the results and their display", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("set/room"), dir.filePath("set/room_p1")};
  o.outputs = {0, 1};
  o.screens = true;
  o.blend = true;
  const auto out = PP::run({depthResult(-0.5f), depthResult(0.3f)}, o);
  INFO(out.log.join('\n').toStdString());
  REQUIRE(out.ok);
  for(const auto& n : o.names)
  {
    const auto c = loadCalibration(n + ".json");
    REQUIRE(c.ok());
    CHECK(c.screen);
    CHECK(c.json.value("display").toString() == "screen");
    CHECK(listed(n).contains(QFileInfo{n}.fileName() + ".points.pfm"));
    CHECK_FALSE(QFile::exists(n + ".blend.json"));
  }
  CHECK_FALSE(out.log.join('\n').contains("Projector Blend Maps"));
}

TEST_CASE("Projector Blend Maps leaves the screens out", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("wall")};
  o.screens = true;
  REQUIRE(PP::run({depthResult(0.f)}, o).ok);
  ProjectorBlendMaps::Job job;
  job.paths = {dir.filePath("wall.json").toStdString()};
  const auto r = ProjectorBlendMaps::run(job);
  INFO(r.status);
  CHECK_FALSE(r.ok);
  CHECK(r.status.find("1 screen(s) left out") != std::string::npos);
}

TEST_CASE("A recompute takes out the products it no longer makes", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("front")};
  o.viewer = true;
  o.geometry = PP::Geometry::Box;
  o.box = {3.f, 3.f, 3.f, 3.f, 1.5f, 2.f};
  o.projection = Gfx::CanvasProjection::Equirectangular;
  const auto first = PP::run({viewerResult({0, 0, -1})}, o);
  INFO(first.log.join('\n').toStdString());
  REQUIRE(first.ok);
  const QString base = o.names[0];
  CHECK(listed(base).contains("front.points.pfm"));
  CHECK(listed(base).contains("front.warp.pfm"));
  CHECK(QFile::exists(base + ".measured.xyz.pfm"));
  CHECK(QFile::exists(base + ".measured.json"));

  QStringList log;
  const auto saved = PP::load(o, log);
  REQUIRE(saved.size() == 1);
  REQUIRE(saved[0]);
  o.geometry = PP::Geometry::Directions;
  o.projection = Gfx::CanvasProjection::None;
  const auto again = PP::run(saved, o);
  INFO(again.log.join('\n').toStdString());
  REQUIRE(again.ok);
  CHECK_FALSE(listed(base).contains("front.points.pfm"));
  CHECK_FALSE(QFile::exists(base + ".points.pfm"));
  CHECK_FALSE(listed(base).contains("front.warp.pfm"));
  CHECK_FALSE(QFile::exists(base + ".warp.pfm"));
  CHECK(loadCalibration(base + ".json").ok());
}

TEST_CASE("A floor output gets a points map, not a warp round the pole", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("floor")};
  o.viewer = true;
  o.geometry = PP::Geometry::Box;
  o.box = {3.f, 3.f, 3.f, 3.f, 1.5f, 2.f};
  o.projection = Gfx::CanvasProjection::Equirectangular;
  o.cameraRotation = {-90.f, 0.f, 0.f};
  const auto out = PP::run({viewerResult({0, 0, -1})}, o);
  const QString log = out.log.join('\n');
  INFO(log.toStdString());
  REQUIRE(out.ok);
  CHECK(log.contains("pole"));
  CHECK(listed(o.names[0]).contains("floor.points.pfm"));
  CHECK_FALSE(QFile::exists(o.names[0] + ".warp.pfm"));
}

TEST_CASE("A cancelled post-capture pipeline stops before the maps", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("front")};
  o.viewer = true;
  o.geometry = PP::Geometry::Box;
  o.box = {3.f, 3.f, 3.f, 3.f, 1.5f, 2.f};
  std::atomic_bool cancel{true};
  const auto out = PP::run({viewerResult({0, 0, -1})}, o, &cancel);
  CHECK_FALSE(out.ok);
  CHECK(out.status == "Aborted");
  CHECK_FALSE(QFile::exists(o.names[0] + ".points.pfm"));
  CHECK_FALSE(QFile::exists(o.names[0] + ".json"));
}

TEST_CASE("A turned viewer camera is aligned to an earlier run", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("earlier")};
  o.viewer = true;
  REQUIRE(PP::run({viewerResult({0, 0, -1})}, o).ok);

  o.names = {dir.filePath("now")};
  o.anchors = {{0, dir.filePath("earlier.json")}};
  const auto out = PP::run({viewerResult({0.2, 0, -1})}, o);
  const QString log = out.log.join('\n');
  INFO(log.toStdString());
  REQUIRE(out.ok);
  CHECK(log.contains("Aligned to the earlier calibration of output(s) 1"));
}

namespace
{
constexpr std::size_t middle = (std::size_t(H / 2) * W + W / 2) * 4;

//! Degrees to the right of the reference camera's axis.
double yaw(const std::vector<float>& xyz)
{
  return std::atan2(xyz[middle], -xyz[middle + 2]) * 180. / 3.14159265358979;
}
double yaw(const QString& base)
{
  const auto c = loadCalibration(base + ".json");
  REQUIRE(c.ok());
  return yaw(c.xyz);
}

std::shared_ptr<const StructuredLightCore::Result> viewerAt(double degrees)
{
  const double a = degrees * 3.14159265358979 / 180.;
  return viewerResult({std::sin(a), 0, -std::cos(a)});
}

QByteArray contents(const QString& path)
{
  QFile f{path};
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

void write(const QString& path, const QByteArray& bytes)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(bytes);
}

QStringList everything(const QString& folder)
{
  return QDir{folder}.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
}
}

TEST_CASE("A run is aligned to the calibration it replaces", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room"), dir.filePath("room_p1")};
  o.viewer = true;
  o.cameraIntrinsics = {500.f, 500.f, 320.f, 240.f};
  REQUIRE(PP::run({viewerAt(0.), viewerAt(25.)}, o).ok);
  const double before = yaw(o.names[0]), before1 = yaw(o.names[1]);

  o.anchors = {{0, o.names[0] + ".json"}};
  const auto out = PP::run({viewerAt(10.), viewerAt(35.)}, o);
  INFO(out.log.join('\n').toStdString());
  REQUIRE(out.ok);
  CHECK(std::abs(yaw(o.names[0]) - before) < 0.05);
  CHECK(std::abs(yaw(o.names[1]) - before1) < 0.05);

  QStringList log;
  const auto measured = PP::load(o, log);
  REQUIRE(measured[0]);
  CHECK(std::abs(yaw(measured[0]->xyz) - before - 10.) < 0.05);
}

TEST_CASE("Another lens changes the saved directions", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("dome")};
  o.viewer = true;
  o.cameraIntrinsics = {500.f, 500.f, 320.f, 240.f};
  REQUIRE(PP::run({viewerAt(10.)}, o).ok);
  const double before = std::tan(yaw(o.names[0]) * 3.14159265358979 / 180.);
  o.cameraIntrinsics = {1000.f, 500.f, 320.f, 240.f};
  QStringList log;
  REQUIRE(PP::run(PP::load(o, log), o).ok);
  const double after = std::tan(yaw(o.names[0]) * 3.14159265358979 / 180.);
  CHECK(std::abs(after - before / 2.) < 1e-3);
  REQUIRE(PP::run(PP::load(o, log), o).ok);
  CHECK(std::abs(std::tan(yaw(o.names[0]) * 3.14159265358979 / 180.) - after) < 1e-3);
}

TEST_CASE("A recompute with nothing measured changes nothing", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room"), dir.filePath("room_p1")};
  o.viewer = true;
  QStringList log;
  const auto out = PP::run(PP::load(o, log), o);
  CHECK_FALSE(out.ok);
  CHECK(out.written.empty());
  CHECK(log.size() == 2);
  CHECK(everything(dir.path()).isEmpty());
}

TEST_CASE("Only the outputs that were measured are written", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room"), dir.filePath("room_p1"), dir.filePath("room_p2")};
  o.blend = true;
  o.blendCalibrations
      = {o.names[0] + ".json", o.names[1] + ".json", o.names[2] + ".json",
         dir.filePath("gone.json")};
  const auto out = PP::run({depthResult(-0.5f), nullptr, depthResult(0.3f)}, o);
  INFO(out.log.join('\n').toStdString());
  REQUIRE(out.ok);
  CHECK(out.status == "Done");
  CHECK(out.written == std::vector<int>{0, 2});
  CHECK(QFile::exists(o.names[0] + ".alpha.pfm"));
  CHECK(QFile::exists(o.names[2] + ".alpha.pfm"));
  CHECK_FALSE(QFile::exists(o.names[1] + ".json"));
  CHECK(out.log.join('\n').contains("gone has no map"));
}

TEST_CASE("The blend reaches the outputs of an earlier run", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room")};
  REQUIRE(PP::run({depthResult(-0.5f)}, o).ok);
  const auto json = contents(o.names[0] + ".json");
  const auto xyz = contents(o.names[0] + ".xyz.pfm");
  o.names = {dir.filePath("room_p1")};
  o.blend = true;
  o.blendCalibrations = {dir.filePath("room.json"), dir.filePath("room_p1.json")};
  REQUIRE(PP::run({depthResult(0.3f)}, o).ok);
  CHECK(Gfx::calibrationListing(dir.filePath("room"))->contains("room.alpha.pfm"));
  CHECK(Gfx::calibrationListing(dir.filePath("room_p1"))->contains("room_p1.alpha.pfm"));
  CHECK(contents(dir.filePath("room.json")) == json);
  CHECK(contents(dir.filePath("room.xyz.pfm")) == xyz);
}

TEST_CASE("A folder that cannot be written fails the run", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  // A file where the folder should be: also refused to root.
  write(dir.filePath("taken"), "x");
  PP::Options o;
  o.names = {dir.filePath("taken/room")};
  const auto out = PP::run({depthResult(0.f)}, o);
  CHECK_FALSE(out.ok);
  CHECK(out.status.contains("Cannot write"));
}

TEST_CASE("A cancelled run leaves the calibration it would have replaced", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("front")};
  o.viewer = true;
  o.geometry = PP::Geometry::Box;
  o.box = {3.f, 3.f, 3.f, 3.f, 1.5f, 2.f};
  o.projection = Gfx::CanvasProjection::Equirectangular;
  o.blend = true;
  REQUIRE(PP::run({viewerAt(0.)}, o).ok);
  const auto files = everything(dir.path());
  std::vector<QByteArray> before;
  for(const auto& f : files)
    before.push_back(contents(dir.filePath(f)));

  // Cancelled after each step in turn.
  for(int step = 0;; step++)
  {
    std::atomic_bool cancel{};
    std::atomic<float> progress{};
    std::atomic_bool finished{};
    PP::Outcome out;
    std::thread job{[&] {
      out = PP::run({viewerAt(20.)}, o, &cancel, &progress);
      finished = true;
    }};
    while(!finished && progress < 0.125f * step)
      std::this_thread::yield();
    cancel = true;
    job.join();
    if(out.ok)
      break;
    INFO("step " << step);
    REQUIRE(step < 20);
    CHECK(everything(dir.path()) == files);
    for(int i = 0; i < files.size(); i++)
      CHECK(contents(dir.filePath(files[i])) == before[i]);
  }
}

TEST_CASE("A recompute never uses the measurement of another run", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options viewer;
  viewer.names = {dir.filePath("room")};
  viewer.viewer = true;
  REQUIRE(PP::run({viewerAt(0.)}, viewer).ok);
  PP::Options depth;
  depth.names = viewer.names;
  REQUIRE(PP::run({depthResult(0.f)}, depth).ok);
  CHECK_FALSE(QFile::exists(viewer.names[0] + ".measured.xyz.pfm"));

  QStringList log;
  const auto r = PP::load(depth, log);
  REQUIRE(r[0]);
  CHECK(r[0]->xyz[2] == -2.f);
  CHECK(log.isEmpty());
  CHECK_FALSE(PP::load(viewer, log)[0]);
  CHECK(log.join(' ').contains("measured with a depth camera"));

  // Saved again by a process, which knows nothing of the measurement.
  REQUIRE(PP::run({viewerAt(0.)}, viewer).ok);
  REQUIRE(StructuredLightCore::saveFile(viewer.names[0] + ".json", *viewerAt(20.)));
  REQUIRE(QFile::exists(viewer.names[0] + ".measured.xyz.pfm"));
  const auto again = PP::load(viewer, log);
  REQUIRE(again[0]);
  CHECK(std::abs(yaw(again[0]->xyz) - yaw(viewerAt(20.)->xyz)) < 0.05);
}

TEST_CASE("A recompute keeps the photometric files", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  auto r = std::make_shared<StructuredLightCore::Result>(*viewerAt(0.));
  r->response.emplace();
  for(auto& c : r->response->channels)
    c = {{0., 0.5, 1.}, {0., 0.25, 1.}, {0., 0.25, 1.}};
  r->latencyMs = 123.;
  PP::Options o;
  o.names = {dir.filePath("room")};
  o.viewer = true;
  o.completePlanes = true;
  o.planeThresholdArcmin = 60.;
  const auto out = PP::run({r}, o);
  INFO(out.log.join('\n').toStdString());
  REQUIRE(out.ok);
  CHECK(out.log.join('\n').contains("plane(s)"));
  const auto before = listed(o.names[0]);
  REQUIRE(before.contains("room.response.json"));

  QStringList log;
  REQUIRE(PP::run(PP::load(o, log), o).ok);
  CHECK(listed(o.names[0]) == before);
  Gfx::OutputMaps maps;
  Gfx::applyCalibration(maps, o.names[0] + ".json");
  CHECK(maps.response == o.names[0] + ".response.json");
  CHECK(QFile::exists(maps.response));
  CHECK(readJsonFile(o.names[0] + ".json")["sequence"].toObject()["cameraLatencyMs"].toDouble()
        == 123.);
}

TEST_CASE("A map the calibration did not write is left alone", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room")};
  write(dir.filePath("room.warp.pfm"), "mine");
  REQUIRE(PP::run({depthResult(0.f)}, o).ok);
  QStringList log;
  REQUIRE(PP::run(PP::load(o, log), o).ok);
  CHECK(contents(dir.filePath("room.warp.pfm")) == "mine");
}

TEST_CASE("The blend maps name the run of their calibration", "[threedim][calibration][post]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  PP::Options o;
  o.names = {dir.filePath("room"), dir.filePath("room_p1")};
  o.blend = true;
  auto runOf = [](const QString& path) { return readJsonFile(path)["run"].toString(); };
  REQUIRE(PP::run({depthResult(-0.5f), depthResult(0.3f)}, o).ok);
  const auto first = runOf(o.names[0] + ".json");
  CHECK_FALSE(first.isEmpty());
  CHECK(first == runOf(o.names[0] + ".blend.json"));
  CHECK(runOf(o.names[1] + ".json") == runOf(o.names[1] + ".blend.json"));
  CHECK(first != runOf(o.names[1] + ".json"));

  QStringList log;
  REQUIRE(PP::run(PP::load(o, log), o).ok);
  CHECK(runOf(o.names[0] + ".json") != first);
  CHECK(runOf(o.names[0] + ".json") == runOf(o.names[0] + ".blend.json"));
}
