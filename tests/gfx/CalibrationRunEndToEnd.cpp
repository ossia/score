// The projector calibration tool end to end, with no process and no playing:
// CalibrationRun shows the patterns on a multi-window node's windows, a fake
// camera films those windows, and the calibrations and blend maps come out;
// then the outputs render a canvas through them, and what lands on the wall is
// compared to what the camera should see there.

#include "MultiWindowTestCommon.hpp"

#include <score_test/Document.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/Graph/FloatImageIO.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RowOrder.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Threedim/CalibrationFiles.hpp>
#include <Threedim/CalibrationRun.hpp>

#include <core/document/Document.hpp>

#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

using namespace score::test;
using namespace score::test::gfx;
using namespace score::test::gfx::multiwindow;

namespace
{
constexpr int Outputs = 3;
constexpr int PW = 96, PH = 64;
constexpr int CW = 360, CH = 100;
//! Camera pixels an output covers, and from one output to the next: three
//! projectors side by side on one wall, overlapping by 45 camera pixels.
constexpr int Panel = 150, Step = 105;

//! Films the calibration images of the windows, whose lights add up.
struct FakeCameraNode final : score::gfx::ProcessNode
{
  score::gfx::MultiWindowNode* windows{};
  //! Stops delivering new images, as a camera that froze.
  bool frozen{};
  FakeCameraNode() { output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}}); }

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override
  {
    struct Renderer final : score::gfx::NodeRenderer
    {
      using NodeRenderer::NodeRenderer;
      QRhiTexture* m_tex{};
      std::vector<float> m_img, m_up;
      int m_tick{};

      void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch&) override
      {
        m_tex = r.state.rhi->newTexture(QRhiTexture::RGBA32F, QSize{CW, CH}, 1);
        m_tex->create();
        m_img.assign(std::size_t(CW) * CH * 4, 0.f);
        m_up = m_img;
        m_initialized = true;
      }
      void update(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*) override
      {
        const auto& self = static_cast<const FakeCameraNode&>(node);
        const auto* w = self.windows;
        if(!w || self.frozen)
          return;
        m_tick++;
        const auto& outs = w->windowOutputs();
        for(int y = 0; y < CH; y++)
          for(int x = 0; x < CW; x++)
          {
            float v = 0.02f + 0.001f * float((x * 7 + y * 13 + m_tick) % 5);
            for(int k = 0; k < int(outs.size()) && w->calibrating(); k++)
              if(const auto& img = outs[k].calibration;
                 img && img->width > 0 && x >= k * Step && x < k * Step + Panel)
              {
                const int u = (x - k * Step) * img->width / Panel;
                const int t = y * img->height / CH;
                v += 0.8f * img->rgba[(std::size_t(t) * img->width + u) * 4] / 255.f;
              }
            float* p = &m_img[(std::size_t(y) * CW + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 1.f;
          }
        const float* src = m_img.data();
        if(score::gfx::uploadReversesRows(*r.state.rhi))
        {
          for(int y = 0; y < CH; y++)
            std::memcpy(
                &m_up[std::size_t(y) * CW * 4], &m_img[std::size_t(CH - 1 - y) * CW * 4],
                CW * 4 * sizeof(float));
          src = m_up.data();
        }
        res.uploadTexture(
            m_tex, QRhiTextureUploadDescription{
                       {0, 0, QRhiTextureSubresourceUploadDescription{
                                  src, quint32(m_img.size() * sizeof(float))}}});
      }
      QRhiTexture* textureForOutput(const score::gfx::Port&) override { return m_tex; }
      void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
      void release(score::gfx::RenderList&) override
      {
        delete m_tex;
        m_tex = nullptr;
      }
    };
    return new Renderer{*this};
  }
};

//! The canvas around the camera's axis, 90 degrees across and 22.5 high: red
//! grows to the right, green to the top.
constexpr double ZoomX = 4., ZoomY = 8.;
const char* const canvasShader = R"_(/*{ "ISFVSN": "2.0", "INPUTS": [] }*/
void main()
{
    vec2 c = (isf_FragNormCoord.xy - 0.5) * vec2(4.0, 8.0) + 0.5;
    gl_FragColor = vec4(clamp(c, 0.0, 1.0), 0.5, 1.0);
}
)_";

//! What the canvas shows in the direction of a camera pixel.
std::array<double, 2> truth(double x, double y)
{
  const auto K = Threedim::CameraLens::intrinsicsFromFov(
      Threedim::CameraLens::Pinhole, 60., CW, CH);
  const double dx = (x - K[2]) / K[0], dy = -(y - K[3]) / K[1];
  const double lon = std::atan2(dx, 1.), lat = std::atan2(dy, std::hypot(dx, 1.));
  return {lon / (2. * M_PI) * ZoomX + 0.5, lat / M_PI * ZoomY + 0.5};
}

//! The camera pixel under the centre of an output's pixel.
std::array<double, 2> cameraPixel(int k, int x, int y)
{
  return {k * Step + (x + 0.5) * Panel / PW - 0.5, (y + 0.5) * CH / PH - 0.5};
}

//! Renders the outputs as assigned and compares the light on the wall with the canvas.
void checkWall(
    const Gfx::WindowSettings& ws, const QString& shader, const char* through)
{
  INFO("through the " << through << " maps");
  std::vector<Frame> frames(Outputs);
  bool grabbed = true;
  std::string skip, error;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    MultiWindowRig rig;
    if(!rig.build(score::gfx::OpenGL, ws.outputs, shader, QSize{2048, 1024}))
    {
      skip = rig.skipReason();
      error = rig.error();
      return;
    }
    rig.node->setCanvasLayout({Gfx::CanvasProjection::Equirectangular});
    pump_until([&] { return !rig.node->mapsLoading(); }, 10000);
    for(int k = 0; k < Outputs; k++)
      grabbed &= grab(rig, frames[k], k);
  });
  REQUIRE(error.empty());
  if(!skip.empty())
    SKIP(skip);
  REQUIRE(grabbed);

  const auto light = [&](int k, int x, int y, int channel) {
    return std::pow(frames[k].top(x, y)[channel] / 255., 2.2);
  };
  // Along a line of camera pixels, the light of the outputs that reach each.
  const auto at = [&](int k, double cx, double cy, int channel) {
    const double fx = (cx + 0.5 - k * Step) * PW / Panel - 0.5;
    const int x = std::clamp(int(std::floor(fx)), 0, PW - 2);
    const int y = std::clamp(int(std::lround((cy + 0.5) * PH / CH - 0.5)), 0, PH - 1);
    const double t = std::clamp(fx - x, 0., 1.);
    return (1. - t) * light(k, x, y, channel) + t * light(k, x + 1, y, channel);
  };

  int alone = 0, blended = 0;
  double worst = 0., worstSum = 0.;
  for(int k = 0; k < Outputs; k++)
    for(int y = 6; y < PH - 6; y += 5)
      for(int x = 4; x < PW - 4; x += 3)
      {
        const auto [cx, cy] = cameraPixel(k, x, y);
        // Where another output reaches, its light is counted below.
        if((k > 0 && cx < k * Step - Step + Panel + 2)
           || (k + 1 < Outputs && cx > (k + 1) * Step - 2))
          continue;
        const auto t = truth(cx, cy);
        const auto p = frames[k].top(x, y);
        for(int c = 0; c < 2; c++)
          worst = std::max(worst, std::abs(p[c] / 255. - t[c]));
        alone++;
      }
  double least = 1.;
  for(int k = 0; k + 1 < Outputs; k++)
    for(double cx = (k + 1) * Step + 3; cx < k * Step + Panel - 3; cx += 3)
      for(double cy = 10; cy < CH - 10; cy += 9)
      {
        const auto t = truth(cx, cy);
        const int channel = t[0] > t[1] ? 0 : 1;
        const double a = at(k, cx, cy, channel), b = at(k + 1, cx, cy, channel);
        const double full = std::pow(t[channel], 2.2);
        worstSum = std::max(worstSum, std::abs((a + b) / full - 1.));
        least = std::min(least, std::min(a, b) / full);
        blended++;
      }
  INFO("off by " << worst << " over " << alone << " pixels, overlap off by " << worstSum
                 << " over " << blended << ", least share " << least);
  CHECK(alone > 200);
  CHECK(blended > 100);
  // A projector pixel is 0.011 of the red range, 0.015 of the green one.
  CHECK(worst < 0.02);
  CHECK(worstSum < 0.12);
  CHECK(least < 0.3);
}
}

TEST_CASE(
    "CalibrationRun calibrates every output of a multi-window node without a process",
    "[threedim][calibrationwizard][gui]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("hall");

  std::vector<Gfx::OutputMapping> mappings;
  for(int i = 0; i < Outputs; i++)
  {
    Gfx::OutputMapping m;
    m.sourceRect = QRectF{0, 0, 1, 1};
    m.windowPosition = {20 + i * 110, 40};
    m.windowSize = {PW, PH};
    // Not part of what the camera films: the calibration must turn it off.
    m.rotation = i == 1 ? 180 : 0;
    m.mirrorX = i == 2;
    mappings.push_back(m);
  }

  std::string skip, failure;
  bool loggedCamera = false;
  int onePlane = 0;
  int meetRoom = 0;
  Gfx::WindowSettings assigned;
  QStringList kept;
  bool recomputed = false, recomputeDone = false;
  bool done = false, clearedAfter = false, calibratingDuring = false;
  int resultsOk = 0;
  std::vector<float> coverage;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    MultiWindowRig rig;
    if(!rig.build(score::gfx::OpenGL, mappings))
    {
      skip = rig.skipped() ? rig.skipReason() : rig.error();
      return;
    }
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& g = doc->context().plugin<Gfx::DocumentPlugin>().context;
    auto cam = std::make_unique<FakeCameraNode>();
    cam->windows = rig.node.get();
    const int32_t camId = g.register_node(std::move(cam));

    Gfx::WindowSettings ws;
    ws.mode = Gfx::WindowMode::MultiWindow;
    ws.outputs = mappings;
    ws.inputWidth = PW;
    ws.inputHeight = PH;
    ws.canvas.projection = Gfx::CanvasProjection::Equirectangular;

    {
      Threedim::CalibrationRun::Setup setup;
      setup.gfx = &g;
      auto* node = rig.node.get();
      setup.display = Threedim::CalibrationRun::multiWindow([node] { return node; });
      setup.camera = [camId] { return std::optional{Gfx::port_index{camId, 0}}; };
      setup.plan = Threedim::planCalibration(ws, base);
      setup.settings.mode = Threedim::StructuredLightSession::ViewerCamera;
      setup.settings.settleMs = 60;
      setup.settings.frames = 1;
      setup.post.blend = true;
      setup.post.projection = Gfx::CanvasProjection::Equirectangular;
      setup.post.sourceRects.assign(Outputs, QRectF{0, 0, 1, 1});
      setup.post.completePlanes = true;
      setup.post.geometry = Threedim::CalibrationPostProcess::Geometry::Box;
      setup.post.box = {5.f, 5.f, 5.f, 5.f, 3.f, 3.f};
      Threedim::CalibrationRun run{std::move(setup)};

      const auto now = [] { return double(QDateTime::currentMSecsSinceEpoch()); };
      REQUIRE(run.start(now()));
      const auto deadline = now() + 240000.;
      while(run.running() && now() < deadline)
      {
        rig.render(1);
        g.updateGraph();
        for(auto* out : g.outputs())
        {
          out->render();
          if(auto rs = out->renderState(); rs && rs->rhi)
            rs->rhi->finish();
        }
        run.tick(now());
        calibratingDuring |= rig.node->calibrating();
        if(run.state() == Threedim::CalibrationRun::State::Blending)
          std::this_thread::sleep_for(std::chrono::milliseconds{5});
      }
      done = run.state() == Threedim::CalibrationRun::State::Done;
      failure = run.status().toStdString();
      for(const auto& l : run.takeLog())
      {
        failure += " | " + l.toStdString();
        loggedCamera |= l == QStringLiteral("Camera: 360x100");
        onePlane += l.contains(QStringLiteral(": 1 plane(s)"));
        meetRoom += l.contains(QStringLiteral("100.0% of the directions meet the room"));
      }
      for(const auto& r : run.session().results())
      {
        resultsOk += r && r->ok;
        coverage.push_back(r ? r->coverage : 0.f);
      }
      clearedAfter = !rig.node->calibrating();
      assigned = Threedim::assignCalibrations(ws, run.setup().plan.names, 0);
      for(auto& o : assigned.outputs)
        for(QString* f : {&o.maps.points, &o.maps.warp, &o.maps.alpha})
        {
          // The recompute below replaces the files.
          const QString copy = *f + QStringLiteral(".kept.pfm");
          QFile::copy(*f, copy);
          QFile::copy(
              score::gfx::validMapPath(*f), score::gfx::validMapPath(copy));
          kept.push_back(copy);
        }

      auto again = run.setup();
      again.post.box = {7.f, 5.f, 5.f, 5.f, 3.f, 3.f};
      Threedim::CalibrationRun re{std::move(again)};
      const double t0 = now();
      recomputed = re.recompute(t0);
      while(re.running() && now() < t0 + 120000.)
      {
        re.tick(now());
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
      }
      recomputeDone = re.state() == Threedim::CalibrationRun::State::Done;
    }
    g.unregister_node(camId);
    g.updateGraph();
  });

  if(!skip.empty())
    SKIP(skip);
  INFO(failure);
  CHECK(calibratingDuring);
  CHECK(loggedCamera);
  CHECK(onePlane == Outputs);
  CHECK(meetRoom == Outputs);
  REQUIRE(done);
  CHECK(clearedAfter);
  CHECK(resultsOk == Outputs);
  for(float c : coverage)
    CHECK(c > 80.f);
  for(const QString& n : QStringList{base, base + "_p1", base + "_p2"})
  {
    INFO(n.toStdString());
    CHECK(QFile::exists(n + ".json"));
    CHECK(QFile::exists(n + ".xyz.pfm"));
    CHECK(QFile::exists(n + ".alpha.pfm"));
    CHECK(QFile::exists(n + ".warp.pfm"));
    CHECK(QFile::exists(n + ".warp.valid.pfm"));
    CHECK(QFile::exists(n + ".measured.xyz.pfm"));
    CHECK(QFile::exists(n + ".points.pfm"));
    CHECK_FALSE(QFile::exists(n + ".beta.pfm"));
    CHECK_FALSE(Threedim::loadCalibration(n + ".json").screen);
    QFile j{n + ".json"};
    REQUIRE(j.open(QIODevice::ReadOnly));
    CHECK(j.readAll().contains("\"display\": \"projector\""));
  }
  REQUIRE(assigned.outputs.size() == std::size_t(Outputs));
  CHECK(assigned.outputs[0].maps.warp == base + ".warp.pfm");
  CHECK(assigned.outputs[2].maps.warp == base + "_p2.warp.pfm");
  CHECK(assigned.outputs[1].maps.alpha == base + "_p1.alpha.pfm");
  CHECK(assigned.outputs[1].maps.points == base + "_p1.points.pfm");
  CHECK(recomputed);
  CHECK(recomputeDone);
  {
    const auto pts = score::gfx::loadFloatImageRGBA(base + "_p1.points.pfm");
    REQUIRE(pts.width == PW);
    const float* c = &pts.data[(std::size_t(PH / 2) * PW + PW / 2) * 4];
    CHECK(c[3] == 1.f);
    CHECK(std::abs(c[2] + 7.f) < 1e-3f);
  }

  const QString shader = dir.filePath("canvas.fs");
  {
    QFile f{shader};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(canvasShader);
  }
  REQUIRE(kept.size() == 3 * Outputs);
  auto shown = assigned;
  for(int k = 0; k < Outputs; k++)
  {
    auto& maps = shown.outputs[k].maps;
    maps = {};
    maps.points = kept[3 * k];
    maps.alpha = kept[3 * k + 2];
  }
  checkWall(shown, shader, "points");
  for(int k = 0; k < Outputs; k++)
  {
    shown.outputs[k].maps.points.clear();
    shown.outputs[k].maps.warp = kept[3 * k + 1];
  }
  checkWall(shown, shader, "warp");
}
