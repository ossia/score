// The Buffering row of the GStreamer and libav device dialogs: what it sets is
// saved with the device, and a file, which is read at the engine's pace, has
// none to choose.

#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Audio/BridgeSettings.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QApplication>
#include <QLineEdit>
#include <QTemporaryFile>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

namespace
{
using namespace std::literals;
using Key = UuidKey<Device::ProtocolFactory>;

Audio::BridgeSettings fixed()
{
  Audio::BridgeSettings b;
  b.mode = ossia::audio_bridge_mode::fixed;
  b.latencyMs = 47.;
  b.quality = ossia::audio_bridge_quality::best;
  return b;
}

Audio::BridgeSettingsWidget* bufferingRow(QWidget& w)
{
  Audio::BridgeSettingsWidget* found{};
  int n = 0;
  for(auto c : w.findChildren<QWidget*>())
    if(auto b = dynamic_cast<Audio::BridgeSettingsWidget*>(c))
    {
      found = b;
      n++;
    }
  return n == 1 ? found : nullptr;
}

QByteArray json(const Device::DeviceSettings& s)
{
  JSONReader r;
  r.readFrom(s);
  return r.toByteArray();
}

//! The buffering a device's saved settings have, and that DataStream keeps it
QString savedBuffering(const Device::DeviceSettings& s)
{
  Device::DeviceSettings ds;
  {
    const auto bytes = DataStreamReader::marshall(s);
    DataStream::Deserializer d{bytes};
    d.writeTo(ds);
  }
  CHECK(json(ds) == json(s));
  const auto doc = readJson(json(s));
  if(auto it = doc.FindMember("AudioBuffering"); it != doc.MemberEnd() && it->value.IsString())
    return QString::fromUtf8(it->value.GetString());
  return {};
}
}

TEST_CASE("the Buffering row of the GStreamer and libav dialogs is saved", "[audio][bridge][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto gst = protocols.get(Key::fromString("2c644357-16a4-4c25-9e27-8e5c4a9a647d"s));
    auto lav = protocols.get(Key::fromString("8b3e4f2a-1d5c-4e7b-a9f3-6c2d8e4b1a7f"s));
    REQUIRE(lav);

    if(gst)
    {
      std::unique_ptr<Device::ProtocolSettingsWidget> w{gst->makeSettingsWidget()};
      w->setSettings(gst->defaultSettings());
      auto row = bufferingRow(*w);
      REQUIRE(row);
      CHECK(row->settings() == Audio::BridgeSettings{});
      row->setSettings(fixed());
      CHECK(Audio::BridgeSettings::fromString(savedBuffering(w->getSettings())) == fixed());
    }

    std::unique_ptr<Device::ProtocolSettingsWidget> w{lav->makeSettingsWidget()};
    w->setSettings(lav->defaultSettings());
    auto row = bufferingRow(*w);
    REQUIRE(row);
    QLineEdit* path{};
    for(auto e : w->findChildren<QLineEdit*>())
      if(e->placeholderText().startsWith("rtsp://"))
        path = e;
    REQUIRE(path);
    path->setText("rtsp://camera.local/stream");
    w->show();
    QApplication::processEvents();
    CHECK(row->isVisible());
    row->setSettings(fixed());
    CHECK(Audio::BridgeSettings::fromString(savedBuffering(w->getSettings())) == fixed());

    // A file
    QTemporaryFile file;
    REQUIRE(file.open());
    path->setText(file.fileName());
    QApplication::processEvents();
    CHECK_FALSE(row->isVisible());
    path->setText("srt://0.0.0.0:9000");
    QApplication::processEvents();
    CHECK(row->isVisible());
  });
}
