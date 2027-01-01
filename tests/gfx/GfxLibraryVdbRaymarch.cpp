// The library's volume shaders (presets/volumes/) draw volume files, loaded
// as the Asset Loader loads them and published by the Scene Preprocessor, on
// every backend. The shaders find the grids they read by their name in the
// tables the preprocessor publishes (scene_volumes, scene_volume_grids):
//   - tests/threedim/vdb-fog.vdb, a ball of fog with a density and a vector
//     grid `v` holding (i, j, k): every shader has to show the ball, with
//     nothing in the corners; vdb_grid_colors, which colours the ball by `v`,
//     has to show where i and j are zero: a grid no smoke renderer asks for
//     is read, at the right voxels;
//   - a file made by hand whose temperature has another transform than its
//     density (smaller voxels, inside the cube of smoke): vdb_raymarch has to
//     glow in the middle of the cube and not at its sides, which it only
//     does when it reads each grid through its own transform.
//
// With SCORE_TEST_GRAB_DIR set, each picture is also written there as
// <shader>-<backend>.png; with SCORE_TEST_VDB_FILE, that file is drawn
// instead of the fixture, without a check of its picture; with
// SCORE_TEST_VDB_TIME=n (and SCORE_TEST_VDB_SIZE=pixels), n more frames are
// drawn and the time of one is printed.
//
// Skips without SCORE_TEST_LIBRARY_ROOT (see GfxUserLibrary.hpp).
#include <score_test/Gfx.hpp>

#include "GfxSceneSource.hpp"
#include "GfxUserLibrary.hpp"

#include "../threedim/VdbHandMade.hpp"

#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <Threedim/Vdb/SceneFromVolume.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

using namespace score::test::gfx;
using scene::StaticSceneNode;

namespace
{
constexpr int kSize = 256;
constexpr auto kShaders = "presets/volumes/vdb_raymarch.frag";

// The file that is drawn: the fixture, or SCORE_TEST_VDB_FILE (to look at a
// real file through the same path; the content of the picture is then not
// checked).
QString volumeFile()
{
  const QString other = qEnvironmentVariable("SCORE_TEST_VDB_FILE");
  return other.isEmpty() ? QStringLiteral(THREEDIM_TEST_DIR) + QStringLiteral("/vdb-fog.vdb")
                         : other;
}
bool isFixture()
{
  return qEnvironmentVariableIsEmpty("SCORE_TEST_VDB_FILE");
}

QByteArray volumeBytes()
{
  QFile f(volumeFile());
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

// The volume of a file, and a camera that looks at the middle of its box
// down -Z, from far enough to see all of it.
std::shared_ptr<ossia::scene_state> fogScene(std::string_view bytes, bool nano)
{
  auto st = Threedim::vdb::loadVolumeScene(bytes, "volume", nano);
  if(!st || !st->roots || st->roots->empty() || !st->roots->front()->children)
    return {};
  const auto* volume
      = ossia::get_if<ossia::volume_component_ptr>(&st->roots->front()->children->front());
  if(!volume || !*volume)
    return {};

  ossia::scene_transform tr;
  float radius = 0.f;
  for(int c = 0; c < 3; c++)
  {
    const float lo = (*volume)->bounds_min[c], hi = (*volume)->bounds_max[c];
    tr.translation[c] = 0.5f * (lo + hi);
    radius += 0.25f * (hi - lo) * (hi - lo);
  }
  tr.translation[2] += 2.2f * std::sqrt(radius);
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(tr);
  auto lens = std::make_shared<ossia::camera_component>();
  lens->zfar = 100000.f;
  children->push_back(ossia::camera_component_ptr(std::move(lens)));
  auto camera = std::make_shared<ossia::scene_node>();
  camera->id = ossia::scene_node_id{0xCA3E7A01ull};
  camera->name = "camera";
  camera->children = std::move(children);

  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>(*st->roots);
  roots->push_back(camera);
  st->active_camera_id = camera->id;
  st->roots = std::move(roots);
  return st;
}

struct Result
{
  bool skipped = false;
  std::string err;
  ReadbackImage img;
  // Of one frame, when SCORE_TEST_VDB_TIME asked for it.
  double ms = 0.;
};

Result draw(
    score::gfx::GraphicsApi api, const QString& vs, const QString& fs, std::string_view bytes,
    bool nano = false)
{
  Result r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    library::RootGuard root{ctx};
    auto st = fogScene(bytes, nano);
    if(!st)
    {
      r.err = "the volume file could not be loaded";
      return;
    }
    GfxPipeline p;
    const int hn = p.addNode(std::make_unique<StaticSceneNode>(std::move(st)));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(vs, fs);
    if(hn < 0 || flat < 0 || raster < 0)
    {
      r.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int timed = qEnvironmentVariableIntValue("SCORE_TEST_VDB_TIME");
    const int size = timed > 0 ? std::max(qEnvironmentVariableIntValue("SCORE_TEST_VDB_SIZE"), kSize)
                               : kSize;
    const int sink = p.addSink({size, size});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      r.skipped = p.skipped();
      r.err = r.skipped ? std::string{} : p.error();
      return;
    }
    p.render(4);
    r.img = p.readback(sink);
    if(timed > 0)
    {
      // The readback ends the last frame: the frames are all drawn by then.
      QElapsedTimer clock;
      clock.start();
      p.render(timed);
      r.img = p.readback(sink);
      r.ms = double(clock.nsecsElapsed()) / 1.0e6 / timed;
    }
  });
  return r;
}

// How far the pixel is from black, the background of the shaders.
int lit(const ReadbackImage& img, int x, int y)
{
  const auto px = img.at(x, y);
  return int(px[0]) + int(px[1]) + int(px[2]);
}

void grab(const ReadbackImage& img, const QString& name, score::gfx::GraphicsApi api)
{
  const char* out = std::getenv("SCORE_TEST_GRAB_DIR");
  if(!out || !*out)
    return;
  const QImage picture(
      reinterpret_cast<const uchar*>(img.bytes.constData()), img.width, img.height,
      img.width * 4, QImage::Format_RGBA8888);
  CHECK(picture.save(
      QString::fromUtf8(out) + "/" + name + "-" + QString::fromUtf8(backend_name(api)) + ".png"));
}
}

TEST_CASE("the library's volume shaders draw a volume file", "[gfx][library][volumes]")
{
  const QString dir = library::dir_of(kShaders);
  if(dir.isEmpty())
    SKIP(library::skip_reason(kShaders));

  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const auto shaders = QDir{dir}.entryList({"*.frag"}, QDir::Files, QDir::Name);
  REQUIRE(shaders.size() >= 1);
  for(const QString& name : shaders)
  {
    CAPTURE(name.toStdString());
    const QString fs = QDir{dir}.filePath(name);
    const QString vs = QDir{dir}.filePath(QFileInfo{name}.completeBaseName() + ".vert");
    REQUIRE(QFileInfo::exists(vs));

    const QByteArray bytes = volumeBytes();
    REQUIRE(!bytes.isEmpty());
    const Result r = draw(
        api, vs, fs, std::string_view(bytes.constData(), std::size_t(bytes.size())),
        volumeFile().endsWith(".nvdb"));
    if(r.skipped)
      SKIP("backend unavailable");
    INFO("error: " << r.err);
    REQUIRE(r.err.empty());
    REQUIRE(r.img.valid());
    grab(r.img, QFileInfo{name}.completeBaseName(), api);
    if(r.ms > 0.)
      WARN(name.toStdString() << " on " << backend_name(api) << ": " << r.ms << " ms per frame at "
                              << r.img.width << "x" << r.img.height);

    // The ball is in the middle of the picture, and nothing is in its corners.
    const int centre = lit(r.img, kSize / 2, kSize / 2);
    const int corner = lit(r.img, 4, 4) + lit(r.img, kSize - 5, 4) + lit(r.img, 4, kSize - 5)
                       + lit(r.img, kSize - 5, kSize - 5);
    INFO("centre=" << centre << " corners=" << corner);
    if(!isFixture())
      continue;
    CHECK(centre > 30);
    CHECK(corner == 0);

    // Coloured by `v` = (i, j, k): red is |i|, green |j|, blue |k|, and k is
    // never zero in the ball. Where j is zero the ball is magenta, where i
    // is zero it is cyan; a shader that did not get the vector grid, or read
    // it elsewhere, shows neither.
    if(name == "vdb_grid_colors.frag")
    {
      int magenta = 0, cyan = 0;
      for(int y = 0; y < kSize; y++)
        for(int x = 0; x < kSize; x++)
        {
          const auto px = r.img.at(x, y);
          magenta += px[0] > 200 && px[1] < 60 && px[2] > 200;
          cyan += px[0] < 60 && px[1] > 200 && px[2] > 200;
        }
      INFO("magenta=" << magenta << " cyan=" << cyan);
      CHECK(magenta > 100);
      CHECK(cyan > 100);
    }
  }
}

TEST_CASE(
    "vdb_raymarch reads a temperature through its own transform", "[gfx][library][volumes]")
{
  const QString fs = library::find(kShaders);
  if(fs.isEmpty())
    SKIP(library::skip_reason(kShaders));
  const QString vs = QFileInfo{fs}.absolutePath() + "/vdb_raymarch.vert";

  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  // A cube of smoke from 0 to 8, voxels of 1. Its temperature: the same
  // number of voxels, half as large, from 2 to 6: the middle of the cube.
  // Two grids this shader does not ask for are there too, before and
  // between the two it reads.
  using vdb_hand_made::Grid;
  const std::string bytes = vdb_hand_made::file({
      Grid{.name = "vel", .components = 3, .cls = "staggered", .value = 0.25f},
      Grid{.name = "density", .value = 0.25f},
      Grid{.name = "my grid #2", .cls = "", .value = 7.f},
      Grid{.name = "temperature", .scale = 0.5, .translate = {2.0, 2.0, 2.0}, .value = 900.f},
  });
  const Result r = draw(api, vs, fs, bytes);
  if(r.skipped)
    SKIP("backend unavailable");
  INFO("error: " << r.err);
  REQUIRE(r.err.empty());
  REQUIRE(r.img.valid());
  grab(r.img, "vdb_raymarch-own-transform", api);

  // The glow is where red is far above blue; the smoke is grey.
  int glow = 0, smoke = 0, gx0 = kSize, gx1 = -1, sx0 = kSize, sx1 = -1;
  for(int y = 0; y < kSize; y++)
    for(int x = 0; x < kSize; x++)
    {
      const auto px = r.img.at(x, y);
      if(int(px[0]) + int(px[1]) + int(px[2]) < 12)
        continue;
      if(int(px[0]) > int(px[2]) + 40)
      {
        glow++;
        gx0 = std::min(gx0, x);
        gx1 = std::max(gx1, x);
      }
      else
      {
        smoke++;
      }
      sx0 = std::min(sx0, x);
      sx1 = std::max(sx1, x);
    }
  INFO("glow=" << glow << " smoke=" << smoke << " glow x " << gx0 << ".." << gx1
               << " cube x " << sx0 << ".." << sx1);
  // Both are there, and the glow is narrower than the cube, inside it.
  CHECK(glow > 50);
  CHECK(smoke > 50);
  CHECK(gx0 > sx0 + 2);
  CHECK(gx1 < sx1 - 2);
  CHECK(gx1 - gx0 < (sx1 - sx0) * 3 / 4);
}
