// The projector calibration dialog on a real document and its devices: the
// options it restores, and what a recompute assigns to the outputs.
#include "WindowedOutputCommon.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/WindowDevice.hpp>
#include <Threedim/CalibrationWizard.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <score_test/Document.hpp>

#include <core/document/Document.hpp>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace score::test;
using namespace score::test::gfx;
using Threedim::CalibrationPostProcess;
using Threedim::CalibrationWizard;

namespace
{
void addWindows(
    const score::DocumentContext& doc, const QString& name, const QString& second,
    bool fullscreen = false)
{
  Gfx::WindowSettings ws;
  ws.mode = Gfx::WindowMode::MultiWindow;
  ws.canvas.projection = Gfx::CanvasProjection::Equirectangular;
  for(int i = 0; i < 2; i++)
  {
    Gfx::OutputMapping m;
    m.windowPosition = {20 + i * 110, 40};
    m.windowSize = {96, 64};
    m.fullscreen = fullscreen;
    m.screenIndex = fullscreen ? 0 : m.screenIndex;
    ws.outputs.push_back(m);
  }
  ws.outputs[1].maps.calibration = second;
  Device::DeviceSettings s;
  s.name = name;
  s.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
  s.deviceSpecificSettings = QVariant::fromValue(ws);
  CommandDispatcher<> disp{doc.commandStack};
  disp.submit(new Explorer::Command::LoadDevice{
      doc.plugin<Explorer::DeviceDocumentPlugin>(), std::move(s)});
}

Gfx::WindowSettings settingsOf(const score::DocumentContext& doc, const QString& name)
{
  auto* d = doc.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(name);
  return d ? d->settings().deviceSpecificSettings.value<Gfx::WindowSettings>()
           : Gfx::WindowSettings{};
}

std::shared_ptr<const Threedim::StructuredLightCore::Result> viewerResult(double x0)
{
  constexpr int W = 48, H = 32;
  auto r = std::make_shared<Threedim::StructuredLightCore::Result>();
  r->ok = true;
  r->mode = Threedim::StructuredLightCore::ViewerCamera;
  r->width = W;
  r->height = H;
  r->camWidth = 640;
  r->camHeight = 480;
  const auto k = Threedim::CameraLens::intrinsicsFromFov(
      Threedim::CameraLens::Pinhole, 60., r->camWidth, r->camHeight);
  for(int i = 0; i < 4; i++)
    r->cameraIntrinsics[i] = float(k[i]);
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      const double dx = x0 + x * 0.01, dy = 0.16 - y * 0.01;
      const double l = std::sqrt(dx * dx + dy * dy + 1.);
      for(double v : {dx / l, dy / l, -1. / l, 1.})
        r->xyz.push_back(float(v));
    }
  return r;
}

QComboBox* deviceBox(CalibrationWizard& w)
{
  for(auto* c : w.findChildren<QComboBox*>())
    if(c->findText("Projectors A") >= 0)
      return c;
  return nullptr;
}

QLineEdit* outputsEdit(CalibrationWizard& w)
{
  for(auto* e : w.findChildren<QLineEdit*>())
    if(e->placeholderText() == "all")
      return e;
  return nullptr;
}
}

TEST_CASE(
    "The calibration dialog restores its options and assigns project files",
    "[threedim][calibrationwizard][gui]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString set = dir.filePath("calibration/room");
  {
    CalibrationPostProcess::Options o;
    o.names = {set, set + "_p1"};
    o.viewer = true;
    REQUIRE(CalibrationPostProcess::run({viewerResult(-0.4), viewerResult(-0.1)}, o).ok);
  }

  bool presents = false;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    presents = can_present();
    if(!presents)
      return;
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    doc->metadata().setFileName(dir.filePath("show.score"));
    const auto& dctx = doc->context();
    addWindows(dctx, "Projectors A", {});
    addWindows(dctx, "Projectors B", "<PROJECT>:calibration/room_p1.json");
    pump_until([] { return false; }, 300);

    {
      CalibrationWizard w{*doc};
      w.show();
      for(auto* b : w.findChildren<QPushButton*>())
        CHECK_FALSE(b->autoDefault());
      auto* box = deviceBox(w);
      REQUIRE(box);
      box->setCurrentText("Projectors B");
      outputsEdit(w)->setText("2");
      w.close();
    }
    {
      CalibrationWizard w{*doc};
      w.show();
      CHECK(deviceBox(w)->currentText() == "Projectors B");
      CHECK(outputsEdit(w)->text() == "2");
      outputsEdit(w)->setText("1");
      w.detach();
      w.close();
    }

    CalibrationWizard w{*doc};
    CHECK(deviceBox(w)->currentText() == "Projectors B");
    CHECK(outputsEdit(w)->text() == "1");
    REQUIRE(w.start(true));
    pump_until([&] { return !w.busy(); }, 60000);
    const QString log = w.findChild<QPlainTextEdit*>()->toPlainText();
    INFO(log.toStdString());
    REQUIRE_FALSE(w.busy());
    const auto ws = settingsOf(dctx, "Projectors B");
    REQUIRE(ws.outputs.size() == 2);
    CHECK(ws.outputs[0].maps.calibration == "<PROJECT>:calibration/room.json");
    CHECK(ws.outputs[0].maps.warp == "<PROJECT>:calibration/room.warp.pfm");
    CHECK(ws.outputs[0].maps.alpha == "<PROJECT>:calibration/room.alpha.pfm");
    CHECK(ws.outputs[1].maps.calibration == "<PROJECT>:calibration/room_p1.json");
    CHECK(QFile::exists(set + "_p1.alpha.pfm"));
    CHECK(settingsOf(dctx, "Projectors A").outputs[0].maps.calibration.isEmpty());

    // Nothing of that name: the outputs are left as they are.
    for(auto* e : w.findChildren<QLineEdit*>())
      if(e->text() == "calibration/room")
        e->setText("calibration/other");
    CHECK_FALSE(w.start(true));
    CHECK(settingsOf(dctx, "Projectors B").outputs[0].maps.calibration
          == "<PROJECT>:calibration/room.json");

    // The dialog would be filmed over the patterns of a fullscreen output.
    const auto text = [&] { return w.findChild<QPlainTextEdit*>()->toPlainText(); };
    CHECK_FALSE(w.start());
    CHECK_FALSE(text().contains("is on the screen of a fullscreen output"));
    addWindows(dctx, "Projectors C", {}, true);
    pump_until([] { return false; }, 300);
    deviceBox(w)->setCurrentText("Projectors C");
    CHECK_FALSE(w.start());
    CHECK_FALSE(text().contains("is on the screen of a fullscreen output"));
    w.show();
    CHECK_FALSE(w.start());
    CHECK(text().contains("is on the screen of a fullscreen output"));
  });
  if(!presents)
    SKIP("no windowing system able to expose a native window");
}
