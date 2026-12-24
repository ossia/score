// Photometric maps of the multi-window output: RGB alpha / beta maps (a grey
// map broadcasts, as before), the measured projector response replacing the
// 2.2 encode, and the radiometric compensation matrix. Read back from the
// presented swap chain of a real window; SKIPs without a windowing system.
//
// Content is tests/gfx/corpus/isf-gradient-x.fs: red = x, green = blue = 0.2.

#include "MultiWindowTestCommon.hpp"

#include <Gfx/Graph/FloatImageIO.hpp>
#include <Gfx/Graph/PhotometricMaps.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cmath>
#include <limits>

using namespace score::test;
using namespace score::test::gfx;

using namespace score::test::gfx::multiwindow;

namespace
{
Gfx::OutputMapping undithered()
{
  auto m = single();
  m.quality.dither = Gfx::OutputDither::Off;
  return m;
}

void writeMap(const QString& path, int w, int h, std::vector<float> rgbOrGrey)
{
  score::gfx::FloatImage img;
  img.width = w;
  img.height = h;
  img.channels = int(rgbOrGrey.size());
  for(int i = 0; i < w * h; i++)
    img.data.insert(img.data.end(), rgbOrGrey.begin(), rgbOrGrey.end());
  REQUIRE(score::gfx::writePFM(path, img));
}

void writeResponse(const QString& path, double codeGamma, double mixGain = 0.)
{
  QJsonArray inv;
  for(int c = 0; c < 3; c++)
  {
    QJsonArray a;
    for(int i = 0; i < 256; i++)
      a.append(std::pow(i / 255., codeGamma));
    inv.append(a);
  }
  QJsonObject o;
  o["type"] = "projectorResponse";
  o["inverse"] = inv;
  if(mixGain > 0.)
  {
    QJsonArray shown;
    for(int b = 0; b < 2; b++)
      for(int g = 0; g < 2; g++)
        for(int r = 0; r < 2; r++)
          shown.append(QJsonArray{mixGain * r, mixGain * g, mixGain * b});
    o["mixing"] = QJsonObject{
        {"axis", QJsonArray{QJsonArray{0., 1.}, QJsonArray{0., 1.}, QJsonArray{0., 1.}}},
        {"shown", shown}};
  }
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(QJsonDocument(o).toJson());
}

double lin(double v)
{
  return std::pow(v, 2.2);
}
double enc(double v)
{
  return std::pow(std::clamp(v, 0., 1.), 1. / 2.2);
}
}

TEST_CASE("multi-window RGB alpha and beta maps; a grey map broadcasts", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeMap(dir.filePath("grey.alpha.pfm"), 32, 16, {0.5f});
  writeMap(dir.filePath("rgbgrey.alpha.pfm"), 32, 16, {0.5f, 0.5f, 0.5f});
  writeMap(dir.filePath("rgb.alpha.pfm"), 32, 16, {1.f, 0.5f, 0.25f});
  writeMap(dir.filePath("rgb.beta.pfm"), 8, 8, {0.f, 0.02f, 0.05f});

  auto m = undithered();
  m.color.linearBlend = true;
  m.maps.alpha = dir.filePath("grey.alpha.pfm");

  Frame grey, rgbGrey, rgb;
  bool ok[3]{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) {
    ok[0] = grab(rig, grey);
    auto maps = m.maps;
    maps.alpha = dir.filePath("rgbgrey.alpha.pfm");
    setMaps(rig, 0, maps);
    ok[1] = grab(rig, rgbGrey);
    maps.alpha = dir.filePath("rgb.alpha.pfm");
    maps.beta = dir.filePath("rgb.beta.pfm");
    setMaps(rig, 0, maps);
    ok[2] = grab(rig, rgb);
  });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok[0]);
  REQUIRE(ok[1]);
  REQUIRE(ok[2]);

  int maxDiff = 0;
  for(double x : {0.1, 0.3, 0.5, 0.7, 0.9})
    for(int c = 0; c < 3; c++)
      maxDiff = std::max(maxDiff, std::abs(grey.at(x, 0.5)[c] - rgbGrey.at(x, 0.5)[c]));
  INFO("grey Pf vs grey PF max difference " << maxDiff);
  CHECK(maxDiff == 0);
  CHECK(std::abs(grey.at(0.5, 0.5)[1] - u8(enc(lin(0.2) * 0.5))) <= 3);

  const auto p = rgb.at(0.75, 0.5);
  INFO("RGB alpha: " << p[0] << " " << p[1] << " " << p[2]);
  CHECK(std::abs(p[0] - u8(enc(lin(0.75) * 1.0))) <= 3);
  CHECK(std::abs(p[1] - u8(enc(lin(0.2) * 0.5 + 0.02))) <= 3);
  CHECK(std::abs(p[2] - u8(enc(lin(0.2) * 0.25 + 0.05))) <= 3);
}

TEST_CASE("multi-window maps are the right way up", "[gfx][window][multiwindow][photometric][warp]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  constexpr int W = 16, H = 8;
  // Top left, top right, bottom left, bottom right.
  const float q[4]{0.2f, 0.4f, 0.6f, 0.8f};
  const float v[4]{0.9f, 0.3f, 0.7f, 0.1f};
  auto image = [&](int channels, auto&& value) {
    score::gfx::FloatImage img;
    img.width = W;
    img.height = H;
    img.channels = channels;
    for(int y = 0; y < H; y++)
      for(int x = 0; x < W; x++)
        for(int c = 0; c < channels; c++)
          img.data.push_back(value(y / (H / 2) * 2 + x / (W / 2), c));
    return img;
  };
  REQUIRE(score::gfx::writePFM(
      dir.filePath("q.pfm"), image(1, [&](int k, int) { return q[k]; })));
  REQUIRE(score::gfx::writePFM(dir.filePath("w.xyz.pfm"), image(3, [&](int k, int c) {
            return c == 0 ? q[k] : c == 1 ? v[k] : 0.f;
          })));
  score::gfx::CompensationMaps comp;
  comp.width = W;
  comp.height = H;
  for(int r = 0; r < 3; r++)
    comp.rows[r] = image(4, [&](int k, int c) { return c == r ? q[k] : 0.f; });
  REQUIRE(score::gfx::writeCompensation(dir.filePath("c"), comp, {}));

  Frame alpha, beta, compensation, warp;
  Outcome o;
  auto render = [&](const char* name, const QByteArray& colour, auto&& set, Frame& out) {
    auto m = undithered();
    set(m.maps);
    bool ok{};
    o = runRig(
        api, m, [&](MultiWindowRig& rig, Outcome&) { ok = grab(rig, out); },
        writeShader(dir.filePath(name), colour));
    return o.skipped || ok;
  };
  const QString grey = dir.filePath("q.pfm");
  const QByteArray white = "vec4(1.0)", black = "vec4(vec3(0.0), 1.0)";
  REQUIRE(render("w.fs", white, [&](auto& m) { m.alpha = grey; }, alpha));
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  INFO("backend: " << o.backend);
  REQUIRE(render("k.fs", black, [&](auto& m) { m.beta = grey; }, beta));
  REQUIRE(render(
      "w.fs", white, [&](auto& m) { m.compensation = dir.filePath("c.comp.json"); },
      compensation));
  REQUIRE(render(
      "uv.fs", "vec4(isf_FragNormCoord, 0.0, 1.0)",
      [&](auto& m) { m.warp = dir.filePath("w.xyz.pfm"); }, warp));
  for(int k = 0; k < 4; k++)
  {
    const int x = k % 2 ? 120 : 8;
    const int y = k / 2 ? 60 : 4;
    INFO("corner " << k);
    CHECK(std::abs(alpha.top(x, y)[0] - u8(enc(q[k]))) <= 2);
    CHECK(std::abs(beta.top(x, y)[0] - u8(enc(q[k]))) <= 2);
    CHECK(std::abs(compensation.top(x, y)[0] - u8(enc(q[k]))) <= 2);
    CHECK(std::abs(warp.top(x, y)[0] - u8(q[k])) <= 2);
    CHECK(std::abs(warp.top(x, y)[1] - u8(1. - v[k])) <= 2);
  }
}

TEST_CASE("multi-window measured response replaces the 2.2 encode", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeResponse(dir.filePath("p22.response.json"), 1. / 2.2);
  writeResponse(dir.filePath("p18.response.json"), 1. / 1.8);
  {
    QFile cube{dir.filePath("lin.cube")};
    REQUIRE(cube.open(QIODevice::WriteOnly));
    cube.write("LUT_1D_SIZE 2\n0 0 0\n1 1 1\n");
  }

  auto m = undithered();
  Frame none, p22, p18, linear;
  bool ok[4]{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) {
    ok[0] = grab(rig, none);
    auto maps = m.maps;
    maps.response = dir.filePath("p22.response.json");
    setMaps(rig, 0, maps);
    ok[1] = grab(rig, p22);
    maps.response = dir.filePath("p18.response.json");
    setMaps(rig, 0, maps);
    ok[2] = grab(rig, p18);
    maps.response = dir.filePath("lin.cube");
    setMaps(rig, 0, maps);
    ok[3] = grab(rig, linear);
  });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  for(bool b : ok)
    REQUIRE(b);
  for(double x : {0.25, 0.5, 0.75})
  {
    const double r = (std::floor(x * 128) + 0.5) / 128.;
    INFO("x " << x);
    CHECK(std::abs(none.at(x, 0.5)[0] - u8(r)) <= 3);
    CHECK(std::abs(p22.at(x, 0.5)[0] - u8(r)) <= 3);
    CHECK(std::abs(p18.at(x, 0.5)[0] - u8(std::pow(lin(r), 1. / 1.8))) <= 3);
    CHECK(std::abs(linear.at(x, 0.5)[0] - u8(lin(r))) <= 3);
  }
}

TEST_CASE("multi-window blend and response on an sRGB swap chain", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeMap(dir.filePath("half.pfm"), 8, 8, {0.5f});
  writeResponse(dir.filePath("p18.response.json"), 1. / 1.8);

  auto m = undithered();
  Frame whole, half, response;
  bool ok[3]{}, encodes{};
  auto o = runRig(
      api, m,
      [&](MultiWindowRig& rig, Outcome&) {
    ok[0] = grab(rig, whole);
    encodes = rig.node->encodesSrgb(rig.node->windowOutputs()[0]);
    auto maps = m.maps;
    maps.alpha = dir.filePath("half.pfm");
    setMaps(rig, 0, maps);
    ok[1] = grab(rig, half);
    maps.response = dir.filePath("p18.response.json");
    setMaps(rig, 0, maps);
    ok[2] = grab(rig, response);
      },
      QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-gradient-x.fs"),
      [](score::gfx::MultiWindowNode& n) { n.setSwapchainFlag(Gfx::SwapchainFlag::sRGB); });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  for(bool b : ok)
    REQUIRE(b);
  auto light = [&](int code) {
    const double v = code / 255.;
    if(!encodes)
      return lin(v);
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  for(double x : {0.25, 0.5, 0.75})
  {
    INFO("x " << x);
    // The canvas is linear light: half of it is half of the light.
    CHECK(
        light(half.at(x, 0.5)[0])
        == Catch::Approx(0.5 * light(whole.at(x, 0.5)[0])).margin(0.008));
    // The projector gets the codes of the response, not an encoding of them.
    const double r = (std::floor(x * 128) + 0.5) / 128.;
    const double canvas = encodes ? r : lin(r);
    CHECK(std::abs(response.at(x, 0.5)[0] - u8(std::pow(0.5 * canvas, 1. / 1.8))) <= 3);
  }
}

TEST_CASE("multi-window radiometric compensation matrix", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  score::gfx::CompensationMaps comp;
  comp.width = 16;
  comp.height = 8;
  const float rows[3][4] = {{0.f, 1.f, 0.f, 0.f}, {1.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.5f, 0.1f}};
  for(int k = 0; k < 3; k++)
  {
    auto& r = comp.rows[k];
    r.width = 16;
    r.height = 8;
    r.channels = 4;
    for(int i = 0; i < 16 * 8; i++)
      r.data.insert(r.data.end(), rows[k], rows[k] + 4);
  }
  for(int y = 0; y < 8; y++)
    comp.rows[1].row(y)[3 * 4] = std::numeric_limits<float>::quiet_NaN();
  REQUIRE(score::gfx::writeCompensation(dir.filePath("swap"), comp, {}));
  const auto back = score::gfx::loadCompensation(dir.filePath("swap.comp.json"));
  REQUIRE(back.valid());
  CHECK(back.rows[2].data[3] == 0.1f);
  REQUIRE(QFile::copy(dir.filePath("swap.comp.json"), dir.filePath("swap.scaled.json")));
  const auto renamed = score::gfx::loadCompensation(dir.filePath("swap.scaled.json"));
  REQUIRE(renamed.valid());
  CHECK(renamed.rows[2].data[3] == 0.1f);

  auto m = undithered();
  m.maps.compensation = dir.filePath("swap.comp.json");
  Frame f;
  bool ok{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) { ok = grab(rig, f); });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok);
  const double r = (std::floor(0.75 * 128) + 0.5) / 128.;
  const auto p = f.at(0.75, 0.5);
  INFO("compensated: " << p[0] << " " << p[1] << " " << p[2]);
  CHECK(std::abs(p[0] - u8(0.2)) <= 3);
  CHECK(std::abs(p[1] - u8(r)) <= 3);
  CHECK(std::abs(p[2] - u8(enc(0.5 * lin(0.2) + 0.1))) <= 3);
  // The damaged column is not corrected.
  CHECK(std::abs(f.px(28, 32)[0] - u8(28.5 / 128.)) <= 2);
}

TEST_CASE("multi-window compensation keeps the hue of out-of-range colours", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  score::gfx::CompensationMaps comp;
  comp.width = 16;
  comp.height = 8;
  const float rows[3][4] = {{4.f, 0.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}, {0.f, 0.f, 1.f, 0.f}};
  for(int k = 0; k < 3; k++)
  {
    auto& r = comp.rows[k];
    r.width = 16;
    r.height = 8;
    r.channels = 4;
    for(int i = 0; i < 16 * 8; i++)
      r.data.insert(r.data.end(), rows[k], rows[k] + 4);
  }
  REQUIRE(score::gfx::writeCompensation(dir.filePath("gain"), comp, {}));

  auto m = undithered();
  m.maps.compensation = dir.filePath("gain.comp.json");
  Frame f;
  bool ok{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) { ok = grab(rig, f); });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok);
  for(double x : {0.25, 0.75})
  {
    const double r = (std::floor(x * 128) + 0.5) / 128.;
    const double red = 4. * lin(r);
    const double k = red > 1. ? 1. / red : 1.;
    const auto p = f.at(x, 0.5);
    INFO("x " << x << ": " << p[0] << " " << p[1] << " " << p[2]);
    CHECK(std::abs(p[0] - u8(enc(red * k))) <= 3);
    CHECK(std::abs(p[1] - u8(enc(lin(0.2) * k))) <= 3);
    CHECK(std::abs(p[2] - u8(enc(lin(0.2) * k))) <= 3);
  }
}

TEST_CASE("multi-window compensation inverts the projector colour mixing", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeResponse(dir.filePath("half.response.json"), 1. / 2.2, 0.5);
  const auto table = score::gfx::loadResponseTable(dir.filePath("half.response.json"));
  REQUIRE(table.mixing.valid());

  score::gfx::CompensationMaps comp;
  comp.width = 16;
  comp.height = 8;
  for(int k = 0; k < 3; k++)
  {
    auto& r = comp.rows[k];
    r.width = 16;
    r.height = 8;
    r.channels = 4;
    for(int i = 0; i < 16 * 8; i++)
      for(int j = 0; j < 4; j++)
        r.data.push_back(j == k ? 1.f : 0.f);
  }
  REQUIRE(score::gfx::writeCompensation(dir.filePath("id"), comp, {}));

  auto m = undithered();
  m.maps.response = dir.filePath("half.response.json");
  m.maps.compensation = dir.filePath("id.comp.json");
  Frame f;
  bool ok{};
  int rowsWithComp{}, rowsWithout{}, rowsBack{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) {
    ok = grab(rig, f);
    const auto& wo = rig.node->windowOutputs()[0];
    rowsWithComp = wo.responseMap ? wo.responseMap->height : 0;
    auto maps = m.maps;
    maps.compensation.clear();
    setMaps(rig, 0, maps);
    rowsWithout = wo.responseMap ? wo.responseMap->height : 0;
    setMaps(rig, 0, m.maps);
    rowsBack = wo.responseMap ? wo.responseMap->height : 0;
  });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok);
  // The mixing table is only packed when a compensation map can use it.
  CHECK(rowsWithComp > 1);
  CHECK(rowsWithout == 1);
  CHECK(rowsBack == rowsWithComp);
  for(double x : {0.25, 0.75})
  {
    const double r = (std::floor(x * 128) + 0.5) / 128.;
    const double l[3] = {2. * lin(r), 2. * lin(0.2), 2. * lin(0.2)};
    const double k = std::max(1., l[0]);
    const auto p = f.at(x, 0.5);
    INFO("x " << x << ": " << p[0] << " " << p[1] << " " << p[2]);
    for(int c = 0; c < 3; c++)
      CHECK(std::abs(p[c] - u8(enc(l[c] / k))) <= 4);
  }
}

TEST_CASE("multi-window response of a large 1D cube is resampled", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const int N = 65536;
  {
    QByteArray cube = "LUT_1D_SIZE 65536\n";
    cube.reserve(N * 30);
    for(int i = 0; i < N; i++)
    {
      const QByteArray v = QByteArray::number(enc(double(i) / (N - 1)), 'f', 6);
      cube += v + ' ' + v + ' ' + v + '\n';
    }
    QFile f{dir.filePath("big.cube")};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(cube);
  }
  auto m = undithered();
  m.maps.response = dir.filePath("big.cube");
  Frame f;
  bool ok{};
  int width{}, height{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) {
    const auto& wo = rig.node->windowOutputs()[0];
    width = wo.responseMap ? wo.responseMap->width : 0;
    height = wo.responseMap ? wo.responseMap->height : 0;
    ok = grab(rig, f);
  });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok);
  CHECK(width >= 2);
  CHECK(width <= 4096);
  CHECK(height == 1);
  const double r = (std::floor(0.75 * 128) + 0.5) / 128.;
  CHECK(std::abs(f.at(0.75, 0.5)[0] - u8(r)) <= 3);
}

TEST_CASE("multi-window response keeps the dark codes", "[gfx][window][multiwindow][photometric]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const bool mixing = GENERATE(false, true);
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  score::gfx::ProjectorResponseFile r;
  if(mixing)
  {
    for(auto& a : r.mixing.axis)
      a = {0., 1.};
    for(int k = 0; k < 8; k++)
      r.mixing.shown.push_back({double(k & 1), double((k >> 1) & 1), double(k >> 2)});
  }
  REQUIRE(score::gfx::writeProjectorResponse(dir.filePath("p"), r));

  score::gfx::CompensationMaps comp;
  comp.width = 8;
  comp.height = 4;
  for(int k = 0; k < 3; k++)
  {
    auto& row = comp.rows[k];
    row.width = 8;
    row.height = 4;
    row.channels = 4;
    for(int i = 0; i < 8 * 4 * 4; i++)
      row.data.push_back(i % 4 == k ? 1.f : 0.f);
  }
  REQUIRE(score::gfx::writeCompensation(dir.filePath("id"), comp, {}));

  auto m = undithered();
  m.maps.response = dir.filePath("p.response.json");
  if(mixing)
    m.maps.compensation = dir.filePath("id.comp.json");
  Frame f;
  bool ok{};
  int rows{};
  auto o = runRig(api, m, [&](MultiWindowRig& rig, Outcome&) {
    ok = grab(rig, f);
    const auto& map = rig.node->windowOutputs()[0].responseMap;
    rows = map ? map->height : 0;
  });
  if(o.skipped)
    SKIP(o.backend << ": " << o.skipReason);
  REQUIRE(o.error.empty());
  INFO("backend: " << o.backend);
  REQUIRE(ok);
  CHECK((rows > 1) == mixing);
  // A 2.2 projector: every code comes back as it is.
  for(int x : mixing ? std::vector<int>{8, 12, 20} : std::vector<int>{2, 3, 4, 5, 6, 8, 12})
  {
    const int want = u8((x + 0.5) / 128.);
    INFO("code " << want << ": " << f.px(x, 32)[0]);
    CHECK(std::abs(f.px(x, 32)[0] - want) <= 1);
  }
}

TEST_CASE("projector response files load with their colour mixing", "[gfx][photometric]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  writeResponse(dir.filePath("plain.response.json"), 1. / 2.2);
  writeResponse(dir.filePath("mixed.response.json"), 1. / 2.2, 0.5);
  const auto plain = score::gfx::loadResponseTable(dir.filePath("plain.response.json"));
  const auto mixed = score::gfx::loadResponseTable(dir.filePath("mixed.response.json"));
  REQUIRE(plain.valid());
  REQUIRE(mixed.valid());
  CHECK(plain.size == 256);
  CHECK_FALSE(plain.mixing.valid());
  CHECK(mixed.mixing.valid());
  CHECK(plain.inverse[255 * 3] == Catch::Approx(1.f));
}
