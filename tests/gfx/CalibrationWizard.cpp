// The projector calibration dialog on a real document and its devices: the
// options it restores, and what a recompute assigns to the outputs.
#include "WindowedOutputCommon.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Device/Protocol/ProtocolList.hpp>
#include <Gfx/CameraDevice.hpp>
#include <Gfx/GfxInputDevice.hpp>
#include <Gfx/WindowDevice.hpp>
#include <Threedim/CalibrationWizard.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <score_test/Document.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QLabel>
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

template <typename T>
T* field(CalibrationWizard& w, const QString& label)
{
  for(auto* form : w.findChildren<QFormLayout*>())
    for(int i = 0; i < form->rowCount(); i++)
      if(auto* l = form->itemAt(i, QFormLayout::LabelRole))
        if(auto* t = qobject_cast<QLabel*>(l->widget()); t && t->text() == label)
          return qobject_cast<T*>(form->itemAt(i, QFormLayout::FieldRole)->widget());
  return nullptr;
}

// Not QVariant::fromValue: the stream operators it wants are not exported.
Device::DeviceSettings absentCamera(const score::GUIApplicationContext& ctx)
{
  const Device::ProtocolFactory* factory
      = ctx.interfaces<Device::ProtocolFactoryList>().get(
          Gfx::CameraProtocolFactory::static_concreteKey());
  REQUIRE(factory);
  Device::DeviceSettings s = factory->defaultSettings();
  auto& c = *static_cast<Gfx::CameraSettings*>(s.deviceSpecificSettings.data());
  c.input = "v4l2";
  c.device = "/dev/video-absent";
  c.size = {640, 480};
  c.fps = 15.;
  s.name = "Cam";
  return s;
}

Gfx::video_texture_input_protocol*
cameraStream(const score::DocumentContext& doc, const QString& name)
{
  auto* d = doc.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(name);
  auto* od = d ? d->getDevice() : nullptr;
  return od ? dynamic_cast<Gfx::video_texture_input_protocol*>(&od->get_protocol())
            : nullptr;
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

TEST_CASE(
    "The camera rate of the calibration dialog lasts for the run only",
    "[threedim][calibrationwizard][gui]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  bool presents = false;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    presents = can_present();
    if(!presents)
      return;
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    doc->metadata().setFileName(dir.filePath("rate.score"));
    const auto& dctx = doc->context();
    addWindows(dctx, "Projectors A", {});
    {
      auto s = absentCamera(ctx);
      CHECK(Gfx::cameraDeviceRate(s.deviceSpecificSettings) == 15.);
      CHECK(Gfx::cameraDeviceRates(s.deviceSpecificSettings).empty());
      CommandDispatcher<> disp{dctx.commandStack};
      disp.submit(new Explorer::Command::LoadDevice{
          dctx.plugin<Explorer::DeviceDocumentPlugin>(), std::move(s)});
    }
    pump_until([] { return false; }, 300);
    REQUIRE(cameraStream(dctx, "Cam"));

    const auto commands = doc->commandStack().currentIndex();
    const auto rate = [&] { return cameraStream(dctx, "Cam")->streamRate(); };
    const auto unchanged = [&] {
      CHECK(rate() == 0.);
      CHECK_FALSE(cameraStream(dctx, "Cam")->streamOpen());
      CHECK(doc->commandStack().currentIndex() == commands);
      const auto& s = dctx.plugin<Explorer::DeviceDocumentPlugin>()
                          .list()
                          .findDevice("Cam")
                          ->settings()
                          .deviceSpecificSettings;
      CHECK(static_cast<const Gfx::CameraSettings*>(s.constData())->fps == 15.);
    };
    const auto pick = [&](CalibrationWizard& w) {
      field<QComboBox>(w, "Camera")->setCurrentText("Cam:/");
      auto* box = field<QComboBox>(w, "Camera rate");
      REQUIRE(box);
      box->addItem("30", 30.);
      box->setCurrentIndex(box->count() - 1);
      REQUIRE(w.start());
      pump_until([&] { return rate() == 30.; }, 6000);
      CHECK(rate() == 30.);
      CHECK(w.busy());
    };

    {
      CalibrationWizard w{*doc};
      field<QComboBox>(w, "Camera")->setCurrentText("Cam:/");
      auto* box = field<QComboBox>(w, "Camera rate");
      REQUIRE(box);
      REQUIRE(box->count() == 1);
      CHECK(box->currentText().contains("15"));
      field<QComboBox>(w, "Camera")->setCurrentText("Nothing:/");
      CHECK(box->count() == 1);
      CHECK_FALSE(box->currentText().contains("15"));
      field<QComboBox>(w, "Camera")->setCurrentText("Cam:/");

      const auto info = [&] {
        for(auto* l : w.findChildren<QLabel*>())
          if(l->text().contains("patterns each, about"))
            return l->text().section("about ", 1).section(' ', 0, 0).toInt();
        return -1;
      };
      const int slow = info();
      box->addItem("60", 60.);
      box->setCurrentIndex(1);
      CHECK(slow > 0);
      CHECK(info() > 0);
      CHECK(info() < slow);
    }
    {
      CalibrationWizard w{*doc};
      pick(w);
      w.abort();
      CHECK_FALSE(w.busy());
      unchanged();

      pick(w);
      pump_until([&] { return !w.busy(); }, 60000);
      CHECK_FALSE(w.busy());
      unchanged();

      pick(w);
      w.done(0);
      unchanged();
    }
    {
      CalibrationWizard w{*doc};
      pick(w);
    }
    unchanged();
    {
      CalibrationWizard w{*doc};
      pick(w);
      w.detach();
      unchanged();
    }
  });
  if(!presents)
    SKIP("no windowing system able to expose a native window");
}
